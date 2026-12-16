/* Copyright © 2026 BestProject Team */
#include "animated_skin.h"

#include "media_decoder.h"

#include <base/fs.h>
#include <base/io.h>
#include <base/str.h>

#include <engine/client.h>
#include <engine/external/json-parser/json.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/config.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/storage.h>

#include <game/client/render.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#if defined(CONF_VIDEORECORDER)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}
#endif

namespace
{
	using namespace std::chrono_literals;
	constexpr size_t MAX_FILE_BYTES = 32 * 1024 * 1024;
	constexpr size_t MAX_SETTINGS_BYTES = 64 * 1024;
	constexpr size_t MAX_FILES = 128;
	constexpr int MAX_FRAME_SIDE = 256;
	constexpr int MAX_SOURCE_SIDE = 4096;
	constexpr int MAX_SOURCE_PIXELS = 4096 * 1024;
	constexpr int MIN_FRAME_MS = 34;
	constexpr char SETTINGS_PATH[] = "BestClient/animated_skins/placements.json";
	constexpr char TEMP_SETTINGS_PATH[] = "BestClient/animated_skins/placements.tmp";

	bool ValidFilename(const char *pName)
	{
		if(!pName[0] || pName[0] == '.' || str_length(pName) >= static_cast<int>(sizeof(g_Config.m_BcAnimatedSkinFile)) || !str_utf8_check(pName))
			return false;
		for(const auto *p = reinterpret_cast<const unsigned char *>(pName); *p; ++p)
			if(*p < 32 || *p == 127 || std::strchr("/\\:*?\"<>|", *p))
				return false;
		const auto Ext = MediaDecoder::ExtractExtensionLower(pName);
		return Ext == "png" || Ext == "jpg" || Ext == "jpeg" || Ext == "gif" || Ext == "mp4";
	}

	bool ReadBounded(IStorage &Storage, const char *pPath, size_t Limit, std::vector<uint8_t> &vBytes)
	{
		IOHANDLE File = Storage.OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const int64_t Length = io_length(File);
		if(Length > 0 && static_cast<uint64_t>(Length) <= Limit)
			vBytes.resize(static_cast<size_t>(Length));
		const bool Read = !vBytes.empty() && io_read(File, vBytes.data(), vBytes.size()) == vBytes.size();
		io_close(File);
		return Read;
	}

	bool ValidSize(int64_t Width, int64_t Height)
	{
		return Width > 0 && Height > 0 && Width <= MAX_SOURCE_SIDE && Height <= MAX_SOURCE_SIDE && Width * Height <= MAX_SOURCE_PIXELS;
	}

	void LimitSize(int &Width, int &Height)
	{
		const int Longest = std::max(Width, Height);
		if(Longest > MAX_FRAME_SIDE)
		{
			Width = std::max(1, Width * MAX_FRAME_SIDE / Longest);
			Height = std::max(1, Height * MAX_FRAME_SIDE / Longest);
		}
	}

	SAnimatedSkinMask InsetMask(const SAnimatedSkinMask &Source, int WidthPercent)
	{
		constexpr int Side = SAnimatedSkinMask::SIDE;
		const int Radius = round_to_int(Side * static_cast<float>(WidthPercent) / 100.0f);
		if(Radius <= 0)
			return Source;

		SAnimatedSkinMask Horizontal, Result;
		for(int y = 0; y < Side; ++y)
		{
			const auto *pRow = Source.m_aAlpha.data() + y * Side;
			for(int x = Radius; x < Side - Radius; ++x)
				Horizontal.m_aAlpha[y * Side + x] = *std::min_element(pRow + x - Radius, pRow + x + Radius + 1);
		}
		for(int y = Radius; y < Side - Radius; ++y)
			for(int x = Radius; x < Side - Radius; ++x)
			{
				uint8_t Alpha = Horizontal.m_aAlpha[y * Side + x];
				for(int Dy = -Radius; Alpha != 0 && Dy <= Radius; ++Dy)
					Alpha = std::min(Alpha, Horizontal.m_aAlpha[(y + Dy) * Side + x]);
				Result.m_aAlpha[y * Side + x] = Alpha;
			}
		return Result;
	}

	bool DecodePng(const std::vector<uint8_t> &vBytes, CImageInfo &Image)
	{
		constexpr uint8_t aPng[] = {137, 'P', 'N', 'G', 13, 10, 26, 10};
		if(vBytes.size() < 24 || std::memcmp(vBytes.data(), aPng, sizeof(aPng)) != 0 || std::memcmp(vBytes.data() + 12, "IHDR", 4) != 0)
			return false;
		auto ReadU32 = [&](size_t Offset) {
			return (uint32_t(vBytes[Offset]) << 24) | (uint32_t(vBytes[Offset + 1]) << 16) | (uint32_t(vBytes[Offset + 2]) << 8) | vBytes[Offset + 3];
		};
		CByteBufferReader Reader(vBytes.data(), vBytes.size());
		int Compatibility = 0;
		if(!ValidSize(ReadU32(16), ReadU32(20)) ||
			!CImageLoader::LoadPng(Reader, "animated skin", Image, Compatibility) ||
			!ValidSize(Image.m_Width, Image.m_Height))
			return false;
		int Width = Image.m_Width, Height = Image.m_Height;
		LimitSize(Width, Height);
		if(Image.m_Format == CImageInfo::FORMAT_R || Width == 1 || Height == 1)
		{
			CImageInfo Rgba;
			Rgba.m_Width = Width;
			Rgba.m_Height = Height;
			Rgba.m_Format = CImageInfo::FORMAT_RGBA;
			Rgba.Allocate();
			if(!Rgba.m_pData || !Image.m_pData)
				return false;
			for(int y = 0; y < Height; ++y)
				for(int x = 0; x < Width; ++x)
				{
					const size_t X = (2 * x + 1) * Image.m_Width / (2 * Width);
					const size_t Y = (2 * y + 1) * Image.m_Height / (2 * Height);
					auto *pPixel = Rgba.m_pData + 4 * (y * Width + x);
					if(Image.m_Format == CImageInfo::FORMAT_R)
					{
						pPixel[0] = pPixel[1] = pPixel[2] = Image.m_pData[Y * Image.m_Width + X];
						pPixel[3] = 255;
						continue;
					}
					const auto Color = Image.PixelColor(X, Y);
					pPixel[0] = round_to_int(Color.r * 255.0f);
					pPixel[1] = round_to_int(Color.g * 255.0f);
					pPixel[2] = round_to_int(Color.b * 255.0f);
					pPixel[3] = round_to_int(Color.a * 255.0f);
				}
			Image.Free();
			Image = std::move(Rgba);
		}
		else
		{
			ConvertToRgba(Image);
			if(static_cast<size_t>(Width) != Image.m_Width || static_cast<size_t>(Height) != Image.m_Height)
				ResizeImage(Image, Width, Height);
		}
		return Image.m_pData != nullptr;
	}

#if defined(CONF_VIDEORECORDER)
	class CClipDecoder
	{
		const std::vector<uint8_t> &m_vBytes;
		const std::atomic<bool> &m_Cancel;
		const std::string &m_Ext;
		size_t m_Pos = 0;
		AVIOContext *m_pIo = nullptr;
		AVFormatContext *m_pFormat = nullptr;
		AVCodecContext *m_pCodec = nullptr;
		SwsContext *m_pSws = nullptr;
		AVPacket *m_pPacket = nullptr;
		AVFrame *m_pFrame = nullptr;
		int m_Stream = -1;
		int m_DefaultFrameMs = MIN_FRAME_MS;
		bool m_Flushing = false;
		bool m_PacketPending = false;
		std::vector<uint8_t> m_vConvertBuffer;

		static int Read(void *pOpaque, uint8_t *pBuffer, int Size)
		{
			auto &Decoder = *static_cast<CClipDecoder *>(pOpaque);
			if(Decoder.m_Cancel.load())
				return AVERROR_EXIT;
			const size_t ReadSize = std::min(static_cast<size_t>(Size), Decoder.m_vBytes.size() - Decoder.m_Pos);
			if(ReadSize == 0)
				return AVERROR_EOF;
			std::memcpy(pBuffer, Decoder.m_vBytes.data() + Decoder.m_Pos, ReadSize);
			Decoder.m_Pos += ReadSize;
			return ReadSize;
		}

		static int64_t Seek(void *pOpaque, int64_t Offset, int Whence)
		{
			auto &Decoder = *static_cast<CClipDecoder *>(pOpaque);
			const int64_t Size = Decoder.m_vBytes.size();
			if(Whence == AVSEEK_SIZE)
				return Size;
			Whence &= ~AVSEEK_FORCE;
			if(Whence != SEEK_SET && Whence != SEEK_CUR && Whence != SEEK_END)
				return AVERROR(EINVAL);
			const int64_t Base = Whence == SEEK_CUR ? static_cast<int64_t>(Decoder.m_Pos) : Whence == SEEK_END ? Size :
															     0;
			if(Offset < -Base || Offset > Size - Base)
				return AVERROR(EINVAL);
			Decoder.m_Pos = Base + Offset;
			return Decoder.m_Pos;
		}

	public:
		CClipDecoder(const std::vector<uint8_t> &vBytes, const std::atomic<bool> &Cancel, const std::string &Ext) :
			m_vBytes(vBytes), m_Cancel(Cancel), m_Ext(Ext)
		{
		}

		~CClipDecoder()
		{
			av_packet_free(&m_pPacket);
			av_frame_free(&m_pFrame);
			sws_freeContext(m_pSws);
			avcodec_free_context(&m_pCodec);
			avformat_close_input(&m_pFormat);
			if(m_pIo)
				av_freep(&m_pIo->buffer);
			avio_context_free(&m_pIo);
		}

		bool Open()
		{
			const bool Gif = m_Ext == "gif";
			const bool Mp4 = m_Ext == "mp4";
			const char *pFormatName = Gif ? "gif" : Mp4 ? "mov" :
								      "jpeg_pipe";
#if LIBAVFORMAT_VERSION_MAJOR >= 59
			const auto *pFormat = av_find_input_format(pFormatName);
#else
			auto *pFormat = av_find_input_format(pFormatName);
#endif
			if(!pFormat)
				return false;
			auto *pBuffer = static_cast<uint8_t *>(av_malloc(8192));
			if(!pBuffer)
				return false;
			m_pIo = avio_alloc_context(pBuffer, 8192, 0, this, Read, nullptr, Seek);
			if(!m_pIo)
			{
				av_free(pBuffer);
				return false;
			}
			m_pFormat = avformat_alloc_context();
			if(!m_pFormat)
				return false;
			m_pFormat->pb = m_pIo;
			m_pFormat->flags |= AVFMT_FLAG_CUSTOM_IO;
			m_pFormat->io_open = [](AVFormatContext *, AVIOContext **, const char *, int, AVDictionary **) { return AVERROR(EACCES); };
			m_pFormat->interrupt_callback = {[](void *pOpaque) { return static_cast<const std::atomic<bool> *>(pOpaque)->load() ? 1 : 0; }, const_cast<std::atomic<bool> *>(&m_Cancel)};
			m_pFormat->max_streams = 8;
			const AVCodecID Codec = Gif ? AV_CODEC_ID_GIF : Mp4 ? AV_CODEC_ID_H264 :
									      AV_CODEC_ID_MJPEG;
			AVDictionary *pOptions = nullptr;
			av_dict_set(&pOptions, "format_whitelist", pFormat->name, 0);
			av_dict_set(&pOptions, "codec_whitelist", Gif ? "gif" : Mp4 ? "h264" :
										      "mjpeg",
				0);
			if(Gif)
				av_dict_set(&pOptions, "ignore_loop", "1", 0);
			if(Mp4)
				av_dict_set(&pOptions, "enable_drefs", "0", 0);
			const int OpenResult = avformat_open_input(&m_pFormat, nullptr, pFormat, &pOptions);
			av_dict_free(&pOptions);
			if(OpenResult < 0)
				return false;
			if(Mp4 && m_pFormat->duration > 60 * int64_t(AV_TIME_BASE))
				return false;

			for(unsigned i = 0; i < m_pFormat->nb_streams; ++i)
			{
				const auto *pStream = m_pFormat->streams[i];
				if(pStream->codecpar->codec_id == Codec && !(pStream->disposition & AV_DISPOSITION_ATTACHED_PIC))
				{
					m_Stream = i;
					break;
				}
			}
			if(m_Stream < 0)
				return false;
			const AVStream *pStream = m_pFormat->streams[m_Stream];
			const auto *pDecoder = avcodec_find_decoder(Codec);
			m_pCodec = pDecoder ? avcodec_alloc_context3(pDecoder) : nullptr;
			if(!m_pCodec || avcodec_parameters_to_context(m_pCodec, pStream->codecpar) < 0)
				return false;
			if((m_pCodec->width || m_pCodec->height) && !ValidSize(m_pCodec->width, m_pCodec->height))
				return false;
			m_pCodec->max_pixels = MAX_SOURCE_PIXELS;
			m_pCodec->thread_count = 1;
			m_pCodec->err_recognition = AV_EF_EXPLODE;
			if(avcodec_open2(m_pCodec, pDecoder, nullptr) < 0)
				return false;
			const double Fps = av_q2d(pStream->avg_frame_rate);
			if(Fps > 0.0)
				m_DefaultFrameMs = static_cast<int>(std::clamp(1000.0 / Fps, double(MIN_FRAME_MS), 1000.0));
			m_pPacket = av_packet_alloc();
			m_pFrame = av_frame_alloc();
			return m_pPacket && m_pFrame;
		}

		enum class ERead
		{
			FRAME,
			END,
			ERROR
		};
		ERead Next(CAnimatedSkin::SFrame &Frame)
		{
			while(!m_Cancel.load())
			{
				const int Result = avcodec_receive_frame(m_pCodec, m_pFrame);
				if(Result == 0)
					return Convert(Frame) ? ERead::FRAME : ERead::ERROR;
				if(Result == AVERROR_EOF)
					return ERead::END;
				if(Result != AVERROR(EAGAIN) || m_Flushing)
					return ERead::ERROR;
				if(!m_PacketPending)
				{
					int ReadResult = 0;
					while((ReadResult = av_read_frame(m_pFormat, m_pPacket)) >= 0 && m_pPacket->stream_index != m_Stream)
						av_packet_unref(m_pPacket);
					if(ReadResult < 0)
					{
						if(ReadResult != AVERROR_EOF || avcodec_send_packet(m_pCodec, nullptr) < 0)
							return ERead::ERROR;
						m_Flushing = true;
						continue;
					}
					m_PacketPending = true;
				}
				if(avcodec_send_packet(m_pCodec, m_pPacket) < 0)
					return ERead::ERROR;
				m_PacketPending = false;
				av_packet_unref(m_pPacket);
			}
			return ERead::ERROR;
		}

	private:
		bool Convert(CAnimatedSkin::SFrame &Frame)
		{
			const int SrcW = m_pFrame->width, SrcH = m_pFrame->height;
			if(!ValidSize(SrcW, SrcH))
				return false;
			int Width = SrcW, Height = SrcH;
			LimitSize(Width, Height);
			m_pSws = sws_getCachedContext(m_pSws, SrcW, SrcH, static_cast<AVPixelFormat>(m_pFrame->format), Width, Height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
			if(!m_pSws)
				return false;
			auto &Image = Frame.m_Image;
			Image.m_Width = Width;
			Image.m_Height = Height;
			Image.m_Format = CImageInfo::FORMAT_RGBA;
			const int RowBytes = Width * 4;
			const int Pitch = (RowBytes + 31) & ~31;
			m_vConvertBuffer.resize(static_cast<size_t>(Pitch) * Height + 64);
			uint8_t *apData[4] = {m_vConvertBuffer.data()};
			const int aPitch[4] = {Pitch};
			if(sws_scale(m_pSws, m_pFrame->data, m_pFrame->linesize, 0, SrcH, apData, aPitch) != Height)
				return false;
			Image.Allocate();
			if(!Image.m_pData)
				return false;
			for(int y = 0; y < Height; ++y)
				std::memcpy(Image.m_pData + y * RowBytes, m_vConvertBuffer.data() + y * Pitch, RowBytes);
#if LIBAVUTIL_VERSION_MAJOR >= 58
			const auto Duration = m_pFrame->duration;
#else
			const auto Duration = m_pFrame->pkt_duration;
#endif
			const auto TimeBase = m_pFormat->streams[m_Stream]->time_base;
			Frame.m_DurationMs = Duration > 0 ? static_cast<int>(std::clamp(av_rescale_q(Duration, TimeBase, AVRational{1, 1000}), int64_t(1), int64_t(10000))) : m_DefaultFrameMs;
			return true;
		}
	};
#endif
}

std::shared_ptr<const SAnimatedSkinMask> MakeAnimatedSkinMask(const CImageInfo &Image, int X, int Y, int Width, int Height)
{
	using TMask = SAnimatedSkinMask;
	if(Image.m_Format != CImageInfo::FORMAT_RGBA || !Image.m_pData || X < 0 || Y < 0 || Width <= 0 || Height <= 0 ||
		static_cast<size_t>(X) + Width > Image.m_Width || static_cast<size_t>(Y) + Height > Image.m_Height)
		return nullptr;
	auto pMask = std::make_shared<TMask>();
	for(int y = 0; y < TMask::SIDE; ++y)
		for(int x = 0; x < TMask::SIDE; ++x)
		{
			const size_t SourceX = X + (2 * x + 1) * Width / (2 * TMask::SIDE);
			const size_t SourceY = Y + (2 * y + 1) * Height / (2 * TMask::SIDE);
			pMask->m_aAlpha[y * TMask::SIDE + x] = Image.m_pData[(SourceY * Image.m_Width + SourceX) * 4 + 3];
		}
	return pMask;
}

void DrawAnimatedSkin(IGraphics &Graphics, IGraphics::CTextureHandle Texture, vec2 Center, vec2 Size, float Angle, float Alpha)
{
	Graphics.TextureSet(Texture);
	Graphics.QuadsBegin();
	Graphics.QuadsSetRotation(Angle);
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	Graphics.SetColor(1.0f, 1.0f, 1.0f, Alpha);
	IGraphics::CQuadItem Quad(Center.x, Center.y, Size.x, Size.y);
	Graphics.QuadsDraw(&Quad, 1);
	Graphics.QuadsEnd();
}

CAnimatedSkin::~CAnimatedSkin()
{
	CancelWorker();
	if(m_Thread.joinable())
		m_Thread.join();
}

void CAnimatedSkin::Init(IGraphics *pGraphics, IStorage *pStorage)
{
	m_pGraphics = pGraphics;
	m_pStorage = pStorage;
	m_pStorage->CreateFolder("BestClient", IStorage::TYPE_SAVE);
	LoadPlacements();
}

void CAnimatedSkin::Shutdown()
{
	CancelWorker();
	if(m_Thread.joinable())
		m_Thread.join();
	m_Queue.clear();
	if(m_Dirty)
		SavePlacements();
	ResetFrame();
}

bool CAnimatedSkin::Available(const std::string &Filename)
{
	if(!ValidFilename(Filename.c_str()))
		return false;
	const auto Ext = MediaDecoder::ExtractExtensionLower(Filename.c_str());
	if(Ext == "png")
		return true;
#if defined(CONF_VIDEORECORDER)
	if(Ext == "gif")
		return av_find_input_format("gif") && avcodec_find_decoder(AV_CODEC_ID_GIF);
	if(Ext == "mp4")
		return av_find_input_format("mov") && avcodec_find_decoder(AV_CODEC_ID_H264);
	return av_find_input_format("jpeg_pipe") && avcodec_find_decoder(AV_CODEC_ID_MJPEG);
#else
	return false;
#endif
}

void CAnimatedSkin::RefreshFiles(bool ReloadSelected)
{
	m_pStorage->CreateFolder(MEDIA_DIR, IStorage::TYPE_SAVE);
	m_vFiles.clear();
	m_pStorage->ListDirectory(IStorage::TYPE_SAVE, MEDIA_DIR, [](const char *pName, int IsDir, int Type, void *pUser) {
		auto &vFiles = *static_cast<std::vector<std::string> *>(pUser);
		if(!IsDir && ValidFilename(pName))
			vFiles.emplace_back(pName);
		return vFiles.size() >= MAX_FILES ? 1 : 0; }, &m_vFiles);
	std::sort(m_vFiles.begin(), m_vFiles.end(), [](const auto &Left, const auto &Right) {
		const int Order = str_comp_nocase(Left.c_str(), Right.c_str());
		return Order != 0 ? Order < 0 : Left < Right;
	});
	m_CheckPath |= ReloadSelected;
}

bool CAnimatedSkin::OpenFolder(IClient &Client)
{
	char aPath[IO_MAX_PATH_LENGTH];
	m_pStorage->CreateFolder(MEDIA_DIR, IStorage::TYPE_SAVE);
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, MEDIA_DIR, aPath, sizeof(aPath));
	return Client.ViewFile(aPath);
}

CAnimatedSkin::SPlacement CAnimatedSkin::Placement() const
{
	const auto It = m_Placements.find(g_Config.m_BcAnimatedSkinFile);
	return It != m_Placements.end() ? It->second : SPlacement{};
}

void CAnimatedSkin::SetPlacement(SPlacement Placement)
{
	if(!ValidFilename(g_Config.m_BcAnimatedSkinFile) || Placement == this->Placement())
		return;
	if(!m_Placements.contains(g_Config.m_BcAnimatedSkinFile) && m_Placements.size() >= MAX_FILES)
		m_Placements.erase(m_Placements.begin());
	m_Placements[g_Config.m_BcAnimatedSkinFile] = Placement;
	m_Dirty = true;
	m_SaveAfter = std::chrono::steady_clock::now() + 500ms;
}

void CAnimatedSkin::LoadPlacements()
{
	std::vector<uint8_t> vBytes;
	if(!ReadBounded(*m_pStorage, SETTINGS_PATH, MAX_SETTINGS_BYTES, vBytes))
		return;
	json_settings Settings{};
	Settings.max_memory = 256 * 1024;
	char aError[256];
	auto *pRoot = json_parse_ex(&Settings, reinterpret_cast<const char *>(vBytes.data()), vBytes.size(), aError);
	if(!pRoot)
		return;
	for(unsigned i = 0; pRoot->type == json_object && i < pRoot->u.object.length && m_Placements.size() < MAX_FILES; ++i)
	{
		const auto &Entry = pRoot->u.object.values[i];
		const auto &Value = *Entry.value;
		if(!ValidFilename(Entry.name) || Value.type != json_array || (Value.u.array.length != 4 && Value.u.array.length != 5))
			continue;
		auto Read = [&](unsigned Index, int Low, int High, int Default) {
			if(Index >= Value.u.array.length)
				return Default;
			const json_value *pValue = Value.u.array.values[Index];
			return pValue->type == json_integer ? static_cast<int>(std::clamp<int64_t>(pValue->u.integer, Low, High)) : Default;
		};
		m_Placements[Entry.name] = {Read(0, -100, 100, 0), Read(1, -100, 100, 0), Read(2, 10, 300, 100), Read(3, 0, 1, 1), Read(4, 0, MAX_OUTLINE_WIDTH, 0)};
	}
	json_value_free(pRoot);
}

void CAnimatedSkin::SavePlacements()
{
	CJsonStringWriter Writer;
	Writer.BeginObject();
	for(const auto &[Filename, Placement] : m_Placements)
	{
		Writer.WriteAttribute(Filename.c_str());
		Writer.BeginArray();
		Writer.WriteIntValue(Placement.m_X);
		Writer.WriteIntValue(Placement.m_Y);
		Writer.WriteIntValue(Placement.m_Scale);
		Writer.WriteIntValue(Placement.m_Eyes);
		if(Placement.m_OutlineWidth != 0)
			Writer.WriteIntValue(Placement.m_OutlineWidth);
		Writer.EndArray();
	}
	Writer.EndObject();
	const auto Data = Writer.GetOutputString();
	m_pStorage->CreateFolder(MEDIA_DIR, IStorage::TYPE_SAVE);
	IOHANDLE File = m_pStorage->OpenFile(TEMP_SETTINGS_PATH, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(File)
	{
		const bool Written = io_write(File, Data.data(), Data.size()) == Data.size();
		const bool Closed = io_close(File) == 0;
		if(Written && Closed && m_pStorage->RenameFile(TEMP_SETTINGS_PATH, SETTINGS_PATH, IStorage::TYPE_SAVE))
			m_Dirty = false;
	}
	m_SaveAfter = std::chrono::steady_clock::now() + 2s;
}

bool CAnimatedSkin::Queue(SFrame &&Frame)
{
	std::unique_lock Guard(m_QueueMutex);
	m_Wake.wait(Guard, [&] { return m_Cancel.load() || m_Queue.size() < 3; });
	if(m_Cancel.load())
		return false;
	m_Queue.push_back(std::move(Frame));
	return true;
}

void CAnimatedSkin::Run(std::string Filename)
{
	char aPath[IO_MAX_PATH_LENGTH];
	char aAbsolute[IO_MAX_PATH_LENGTH];
	str_format(aPath, sizeof(aPath), "%s/%s", MEDIA_DIR, Filename.c_str());
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, aPath, aAbsolute, sizeof(aAbsolute));
	const bool Loaded = [&] {
		std::vector<uint8_t> vBytes;
		if(!fs_is_file(aAbsolute) || !ReadBounded(*m_pStorage, aPath, MAX_FILE_BYTES, vBytes))
			return false;
		const auto Ext = MediaDecoder::ExtractExtensionLower(Filename.c_str());
		SFrame Frame;
		if(Ext == "png")
		{
			if(!DecodePng(vBytes, Frame.m_Image) || !Queue(std::move(Frame)))
				return false;
			m_WorkerState.store(EWorkerState::STATIC_READY);
			return true;
		}
#if defined(CONF_VIDEORECORDER)
		const bool Animated = Ext == "gif" || Ext == "mp4";
		auto NextFileCheck = std::chrono::steady_clock::now() + 1s;
		while(!m_Cancel.load())
		{
			CClipDecoder Decoder(vBytes, m_Cancel, Ext);
			if(!Decoder.Open())
				return false;
			unsigned Frames = 0;
			int DurationMs = 0;
			for(;;)
			{
				SFrame Next;
				const auto Read = Decoder.Next(Next);
				if(Read == CClipDecoder::ERead::END)
					break;
				if(Read != CClipDecoder::ERead::FRAME)
					return false;
				DurationMs += Next.m_DurationMs;
				if(++Frames > 7200 || DurationMs > 60000)
					return false;
				const auto Now = std::chrono::steady_clock::now();
				if(Now >= NextFileCheck)
				{
					if(!fs_is_file(aAbsolute))
						return false;
					NextFileCheck = Now + 1s;
				}
				if(!Queue(std::move(Next)))
					return false;
				if(!Animated)
				{
					m_WorkerState.store(EWorkerState::STATIC_READY);
					return true;
				}
				m_WorkerState.store(EWorkerState::ACTIVE);
			}
			if(Frames <= 1)
			{
				m_WorkerState.store(Frames ? EWorkerState::STATIC_READY : EWorkerState::FAILED);
				return Frames != 0;
			}
		}
#endif
		return false;
	}();
	if(Loaded && m_WorkerState.load() == EWorkerState::STATIC_READY)
	{
		while(!m_Cancel.load())
		{
			std::unique_lock Guard(m_QueueMutex);
			if(m_Wake.wait_for(Guard, 1s, [&] { return m_Cancel.load(); }))
				break;
			Guard.unlock();
			if(!fs_is_file(aAbsolute))
			{
				m_WorkerState.store(EWorkerState::FAILED);
				break;
			}
		}
	}
	else if(!Loaded && !m_Cancel.load())
		m_WorkerState.store(EWorkerState::FAILED);
	m_Exited.store(true);
}

void CAnimatedSkin::CancelWorker()
{
	{
		std::unique_lock Guard(m_QueueMutex);
		m_Cancel.store(true);
	}
	m_Wake.notify_all();
}

void CAnimatedSkin::ResetFrame()
{
	for(auto &Slot : m_aRenderSlots)
	{
		if(Slot.m_Texture.IsValid())
			m_pGraphics->UnloadTexture(&Slot.m_Texture);
		Slot = {};
	}
	m_Frame.m_Image.Free();
	m_NextFrame = {};
}

void CAnimatedSkin::Update()
{
	const auto Now = std::chrono::steady_clock::now();
	if(m_Dirty && Now >= m_SaveAfter)
		SavePlacements();
	const char *pSelected = g_Config.m_BcAnimatedSkinFile;
	const bool Used = Now - m_LastUse < 500ms;
	const bool Active = g_Config.m_BcAnimatedSkin && Used && pSelected[0];
	const char *pRequest = Active && (m_Request == pSelected || Available(pSelected)) ? pSelected : "";
	if(m_Request != pRequest || m_CheckPath)
	{
		m_Request = pRequest;
		m_CheckPath = false;
		CancelWorker();
		m_WorkerFile.clear();
		ResetFrame();
	}
	if(m_Thread.joinable() && m_Exited.load())
	{
		m_Thread.join();
		if(m_Request.empty())
			m_Queue.clear();
	}
	if(m_Request.empty())
		return;
	if(!m_Thread.joinable() && m_WorkerFile != m_Request)
	{
		{
			std::unique_lock Guard(m_QueueMutex);
			m_Queue.clear();
		}
		m_WorkerFile = m_Request;
		m_Cancel.store(false);
		m_Exited.store(false);
		m_WorkerState.store(EWorkerState::LOADING);
#if defined(__cpp_exceptions)
		try
		{
#endif
			m_Thread = std::thread(&CAnimatedSkin::Run, this, m_WorkerFile);
#if defined(__cpp_exceptions)
		}
		catch(const std::system_error &)
		{
			m_Exited.store(true);
			m_WorkerState.store(EWorkerState::FAILED);
		}
#endif
	}
	if(m_WorkerFile != m_Request)
		return;
	if(m_WorkerState.load() == EWorkerState::FAILED || m_Cancel.load())
	{
		if(m_Frame.m_Image.m_pData)
			ResetFrame();
		return;
	}
	if(Now < m_NextFrame || (m_Frame.m_Image.m_pData && m_WorkerState.load() == EWorkerState::STATIC_READY))
		return;
	std::unique_lock Guard(m_QueueMutex, std::try_to_lock);
	if(!Guard.owns_lock() || m_Queue.empty())
		return;
	if(Now - m_NextFrame > 100ms)
		m_NextFrame = Now;
	while(!m_Queue.empty() && Now >= m_NextFrame)
	{
		m_Frame.m_Image.Free();
		m_Frame = std::move(m_Queue.front());
		m_Queue.pop_front();
		m_NextFrame += std::chrono::milliseconds(m_Frame.m_DurationMs);
	}
	for(auto &Slot : m_aRenderSlots)
		Slot.m_Current = false;
	Guard.unlock();
	m_Wake.notify_one();
}

void CAnimatedSkin::Attach(CTeeRenderInfo &Info, bool Preview)
{
	if(!g_Config.m_BcAnimatedSkin)
		return;
	const auto Now = std::chrono::steady_clock::now();
	m_LastUse = Now;
	const auto &pMask = Info.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY).IsValid() ?
				    Info.m_aSixup[g_Config.m_ClDummy].m_pAnimatedSkinMask :
				    Info.m_pAnimatedSkinMask;
	const auto &Image = m_Frame.m_Image;
	if(!pMask || !Image.m_pData || m_WorkerFile != g_Config.m_BcAnimatedSkinFile ||
		m_Cancel.load() || m_WorkerState.load() == EWorkerState::FAILED)
		return;
	const auto Placement = this->Placement();
	auto &Slot = m_aRenderSlots[Preview ? 1 : 0];
	const auto &Other = m_aRenderSlots[Preview ? 0 : 1];
	if(Other.m_Current && Other.m_Placement == Placement && Other.m_pMask == pMask)
	{
		Info.m_AnimatedSkinTexture = Other.m_Texture;
		Info.m_AnimatedSkinHideEyes = !Placement.m_Eyes;
		return;
	}
	const bool NeedsDraw = !Slot.m_Current || Slot.m_Placement != Placement || pMask != Slot.m_pMask;
	constexpr auto UploadInterval = std::chrono::nanoseconds(1s) / 30;
	if(NeedsDraw && Now - Slot.m_LastUpload >= UploadInterval)
	{
		constexpr int Side = SAnimatedSkinMask::SIDE;
		CImageInfo Composed;
		Composed.m_Width = Composed.m_Height = Side;
		Composed.m_Format = CImageInfo::FORMAT_RGBA;
		Composed.AllocateFillZero();
		if(!Composed.m_pData)
			return;
		if(Placement.m_OutlineWidth != 0 && (pMask != Slot.m_pMask || Placement.m_OutlineWidth != Slot.m_Placement.m_OutlineWidth))
			Slot.m_InsetMask = InsetMask(*pMask, Placement.m_OutlineWidth);
		const auto &aMaskAlpha = Placement.m_OutlineWidth != 0 ? Slot.m_InsetMask.m_aAlpha : pMask->m_aAlpha;
		const float Scale = Side * (Placement.m_Scale / 100.0f) / static_cast<float>(std::max(Image.m_Width, Image.m_Height));
		const float Inverse = 1.0f / Scale;
		const float Left = Side * (0.5f + Placement.m_X / 100.0f) - Scale * Image.m_Width * 0.5f;
		const float Top = Side * (0.5f + Placement.m_Y / 100.0f) - Scale * Image.m_Height * 0.5f;
		std::array<int, Side> aSourceX;
		for(int x = 0; x < Side; ++x)
			aSourceX[x] = static_cast<int>(std::floor((x + 0.5f - Left) * Inverse));
		for(int y = 0; y < Side; ++y)
		{
			const int SourceY = static_cast<int>(std::floor((y + 0.5f - Top) * Inverse));
			if(SourceY < 0 || static_cast<size_t>(SourceY) >= Image.m_Height)
				continue;
			for(int x = 0; x < Side; ++x)
			{
				const int SourceX = aSourceX[x];
				const int Offset = y * Side + x;
				if(SourceX < 0 || static_cast<size_t>(SourceX) >= Image.m_Width || aMaskAlpha[Offset] == 0)
					continue;
				const auto *pPixel = Image.m_pData + 4 * (SourceY * Image.m_Width + SourceX);
				uint8_t *pDest = Composed.m_pData + 4 * Offset;
				std::memcpy(pDest, pPixel, 3);
				pDest[3] = (pPixel[3] * aMaskAlpha[Offset] + 127) / 255;
			}
		}
		if(Slot.m_Texture.IsValid())
		{
			if(!m_pGraphics->UpdateTextureRaw(Slot.m_Texture, 0, 0, Side, Side, Composed.m_pData, true))
				return;
			Composed.m_pData = nullptr;
		}
		else
			Slot.m_Texture = m_pGraphics->LoadTextureRawMove(Composed, IGraphics::TEXLOAD_NO_MIPMAPS, "animated skin");
		if(Slot.m_Texture.IsNullTexture())
			Slot.m_Texture.Invalidate();
		Slot.m_LastUpload = Now - Slot.m_LastUpload >= 2 * UploadInterval ? Now : Slot.m_LastUpload + UploadInterval;
		Slot.m_Placement = Placement;
		Slot.m_pMask = pMask;
		Slot.m_Current = Slot.m_Texture.IsValid();
	}
	const auto &Fallback = Slot.m_Texture.IsValid() && Slot.m_pMask == pMask ? Slot : Other;
	if(Fallback.m_Texture.IsValid() && Fallback.m_pMask == pMask)
	{
		Info.m_AnimatedSkinTexture = Fallback.m_Texture;
		Info.m_AnimatedSkinHideEyes = !Placement.m_Eyes;
	}
}

const char *CAnimatedSkin::Status() const
{
	if(!g_Config.m_BcAnimatedSkinFile[0])
		return "Add a file to the folder and select it.";
	if(!ValidFilename(g_Config.m_BcAnimatedSkinFile))
		return "Cannot open media. Check the file, format and size.";
	if(!Available(g_Config.m_BcAnimatedSkinFile))
		return "This format is unavailable in this build.";
	if(m_WorkerFile != g_Config.m_BcAnimatedSkinFile)
		return "Loading media...";
	switch(m_WorkerState.load())
	{
	case EWorkerState::FAILED: return "Cannot open media. Check the file, format and size.";
	case EWorkerState::STATIC_READY: return "Image ready";
	case EWorkerState::ACTIVE: return "Playing silently";
	case EWorkerState::LOADING: return "Loading media...";
	}
	return "";
}
