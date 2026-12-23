/* Copyright © 2026 BestProject Team */
#include "media_decoder.h"

#include <base/bytes.h>
#include <base/dbg.h>
#include <base/io.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/time.h>
#include <base/types.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/jobs.h>

#include <algorithm>
#include <cctype>

#if defined(CONF_VIDEORECORDER)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}
#endif

namespace
{
	constexpr int MEDIA_FPS_CAP = 120;
	constexpr int MEDIA_MIN_FRAME_MS = (1000 + MEDIA_FPS_CAP - 1) / MEDIA_FPS_CAP;
	constexpr int MEDIA_DEFAULT_FRAME_MS = 50;
	constexpr int MEDIA_MAX_FRAME_MS = 10000;
	constexpr int MEDIA_MAX_DIMENSION = 4096;

	bool IsPngSignature(const unsigned char *pData, size_t DataSize)
	{
		static const unsigned char s_aPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
		return pData != nullptr && DataSize >= 8 && mem_comp(pData, s_aPngSig, 8) == 0;
	}

	bool Cancelled(const SMediaDecodeLimits &Limits)
	{
		return Limits.m_pJob && Limits.m_pJob->State() == IJob::STATE_ABORTED;
	}

	bool ValidSize(int64_t Width, int64_t Height)
	{
		return Width > 0 && Height > 0 && Width <= MEDIA_MAX_DIMENSION && Height <= MEDIA_MAX_DIMENSION;
	}

	bool ValidPngHeader(const unsigned char *pData, size_t DataSize)
	{
		return DataSize >= 33 && bytes_be_to_uint(pData + 8) == 13 && mem_comp(pData + 12, "IHDR", 4) == 0 &&
		       ValidSize(bytes_be_to_uint(pData + 16), bytes_be_to_uint(pData + 20));
	}

#if defined(CONF_VIDEORECORDER)
	struct SImageFormat
	{
		const char *m_pName;
		AVCodecID m_Codec;
	};

	SImageFormat IdentifyFormat(const uint8_t *pData, size_t Size)
	{
		if(Size >= 6 && (mem_comp(pData, "GIF87a", 6) == 0 || mem_comp(pData, "GIF89a", 6) == 0))
			return {"gif", AV_CODEC_ID_GIF};
		if(Size >= 3 && pData[0] == 0xff && pData[1] == 0xd8 && pData[2] == 0xff)
			return {"jpeg_pipe", AV_CODEC_ID_MJPEG};
		if(Size >= 12 && mem_comp(pData, "RIFF", 4) == 0 && mem_comp(pData + 8, "WEBP", 4) == 0)
			return {"webp_pipe", AV_CODEC_ID_WEBP};
		if(Size >= 2 && mem_comp(pData, "BM", 2) == 0)
			return {"bmp_pipe", AV_CODEC_ID_BMP};
		if(Size >= 12 && (mem_comp(pData + 4, "ftypavif", 8) == 0 || mem_comp(pData + 4, "ftypavis", 8) == 0))
			return {"mov", AV_CODEC_ID_AV1};
		if(IsPngSignature(pData, Size) && ValidPngHeader(pData, Size))
		{
			for(size_t Pos = 33; Pos <= Size - 12;)
			{
				const size_t Length = bytes_be_to_uint(pData + Pos);
				if(Length > Size - Pos - 12 || mem_comp(pData + Pos + 4, "IDAT", 4) == 0)
					break;
				if(mem_comp(pData + Pos + 4, "acTL", 4) == 0)
					return {"apng", AV_CODEC_ID_APNG};
				Pos += Length + 12;
			}
			return {"png_pipe", AV_CODEC_ID_PNG};
		}
		return {nullptr, AV_CODEC_ID_NONE};
	}

	class CFfmpegDecoder
	{
		const uint8_t *m_pData;
		const size_t m_Size;
		const SMediaDecodeLimits &m_Limits;
		size_t m_Pos = 0;
		AVIOContext *m_pIo = nullptr;

		static int Interrupt(void *pOpaque)
		{
			return Cancelled(static_cast<CFfmpegDecoder *>(pOpaque)->m_Limits) ? 1 : 0;
		}

		static int Read(void *pOpaque, uint8_t *pBuffer, int BufferSize)
		{
			auto &Decoder = *static_cast<CFfmpegDecoder *>(pOpaque);
			if(!pBuffer || BufferSize <= 0)
				return AVERROR(EINVAL);
			if(Interrupt(pOpaque))
				return AVERROR_EXIT;
			if(Decoder.m_Pos >= Decoder.m_Size)
				return AVERROR_EOF;
			const size_t Count = std::min((size_t)BufferSize, Decoder.m_Size - Decoder.m_Pos);
			mem_copy(pBuffer, Decoder.m_pData + Decoder.m_Pos, Count);
			Decoder.m_Pos += Count;
			return (int)Count;
		}

		static int64_t Seek(void *pOpaque, int64_t Offset, int Whence)
		{
			auto &Decoder = *static_cast<CFfmpegDecoder *>(pOpaque);
			const int64_t Size = (int64_t)Decoder.m_Size;
			Whence &= ~AVSEEK_FORCE;
			if(Whence == AVSEEK_SIZE)
				return Size;
			if(Whence != SEEK_SET && Whence != SEEK_CUR && Whence != SEEK_END)
				return AVERROR(EINVAL);
			const int64_t Base = Whence == SEEK_CUR ? (int64_t)Decoder.m_Pos : (Whence == SEEK_END ? Size : 0);
			if(Offset < -Base || Offset > Size - Base)
				return AVERROR(EINVAL);
			Decoder.m_Pos = (size_t)(Base + Offset);
			return Base + Offset;
		}

	public:
		AVFormatContext *m_pFormat = nullptr;
		AVCodecContext *m_pCodec = nullptr;
		AVPacket *m_pPacket = nullptr;
		AVFrame *m_pFrame = nullptr;
		AVFrame *m_pRgba = nullptr;
		SwsContext *m_pSws = nullptr;
		AVStream *m_pStream = nullptr;

		CFfmpegDecoder(const uint8_t *pData, size_t Size, const SMediaDecodeLimits &Limits) :
			m_pData(pData), m_Size(Size), m_Limits(Limits) {}
		CFfmpegDecoder(const CFfmpegDecoder &) = delete;
		CFfmpegDecoder &operator=(const CFfmpegDecoder &) = delete;

		~CFfmpegDecoder()
		{
			av_packet_free(&m_pPacket);
			av_frame_free(&m_pFrame);
			av_frame_free(&m_pRgba);
			sws_freeContext(m_pSws);
			avcodec_free_context(&m_pCodec);
			avformat_close_input(&m_pFormat);
			if(m_pIo)
				av_freep(&m_pIo->buffer);
			avio_context_free(&m_pIo);
		}

		bool Open()
		{
			const auto Format = IdentifyFormat(m_pData, m_Size);
			if(!Format.m_pName)
				return false;
			decltype(av_find_input_format(Format.m_pName)) pInput = av_find_input_format(Format.m_pName);
			decltype(avcodec_find_decoder(Format.m_Codec)) pDecoder = avcodec_find_decoder(Format.m_Codec);
			if(!pInput || !pDecoder)
				return false;

			auto *pBuffer = static_cast<uint8_t *>(av_malloc(4096));
			if(!pBuffer)
				return false;
			m_pIo = avio_alloc_context(pBuffer, 4096, 0, this, Read, nullptr, Seek);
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
			m_pFormat->interrupt_callback = {Interrupt, this};
			m_pFormat->max_streams = 8;
			AVDictionary *pOptions = nullptr;
			const bool OptionsOk = av_dict_set(&pOptions, "format_whitelist", pInput->name, 0) >= 0 &&
					       av_dict_set(&pOptions, "codec_whitelist", pDecoder->name, 0) >= 0 &&
					       (Format.m_Codec != AV_CODEC_ID_GIF || av_dict_set(&pOptions, "ignore_loop", "1", 0) >= 0) &&
					       (Format.m_Codec != AV_CODEC_ID_AV1 || av_dict_set(&pOptions, "enable_drefs", "0", 0) >= 0);
			const bool Opened = OptionsOk && avformat_open_input(&m_pFormat, nullptr, pInput, &pOptions) >= 0;
			av_dict_free(&pOptions);
			if(!Opened || Cancelled(m_Limits))
				return false;
			for(unsigned i = 0; i < m_pFormat->nb_streams; ++i)
			{
				auto *pStream = m_pFormat->streams[i];
				if(pStream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && pStream->codecpar->codec_id == Format.m_Codec && !(pStream->disposition & AV_DISPOSITION_ATTACHED_PIC))
				{
					m_pStream = pStream;
					break;
				}
			}
			if(!m_pStream || m_pStream->time_base.num <= 0 || m_pStream->time_base.den <= 0)
				return false;
			m_pCodec = avcodec_alloc_context3(pDecoder);
			if(!m_pCodec || avcodec_parameters_to_context(m_pCodec, m_pStream->codecpar) < 0)
				return false;
			if((m_pCodec->width || m_pCodec->height) && !ValidSize(m_pCodec->width, m_pCodec->height))
				return false;
			m_pCodec->max_pixels = MEDIA_MAX_DIMENSION * MEDIA_MAX_DIMENSION;
			m_pCodec->thread_count = 1;
			m_pCodec->err_recognition = AV_EF_EXPLODE;
			m_pCodec->pkt_timebase = m_pStream->time_base;
			if(avcodec_open2(m_pCodec, pDecoder, nullptr) < 0)
				return false;
			m_pPacket = av_packet_alloc();
			m_pFrame = av_frame_alloc();
			m_pRgba = av_frame_alloc();
			return m_pPacket && m_pFrame && m_pRgba;
		}
	};
#endif

	int ClampFrameDurationMs(int DurationMs)
	{
		return std::clamp(DurationMs, MEDIA_MIN_FRAME_MS, MEDIA_MAX_FRAME_MS);
	}

	void ClampImageSize(int Width, int Height, int MaxDimension, int &ScaledWidth, int &ScaledHeight)
	{
		ScaledWidth = Width;
		ScaledHeight = Height;
		if(MaxDimension <= 0 || Width <= 0 || Height <= 0 || (Width <= MaxDimension && Height <= MaxDimension))
			return;

		const double Scale = std::min((double)MaxDimension / (double)Width, (double)MaxDimension / (double)Height);
		ScaledWidth = std::max(1, round_to_int((double)Width * Scale));
		ScaledHeight = std::max(1, round_to_int((double)Height * Scale));
	}

	void ClampImageSize(CImageInfo &Image, int MaxDimension)
	{
		int ScaledWidth = 0;
		int ScaledHeight = 0;
		ClampImageSize((int)Image.m_Width, (int)Image.m_Height, MaxDimension, ScaledWidth, ScaledHeight);
		if((size_t)ScaledWidth == Image.m_Width && (size_t)ScaledHeight == Image.m_Height)
			return;
		if(ScaledWidth < 2 || ScaledHeight < 2)
		{
			Image.Free();
			return;
		}
		ResizeImage(Image, ScaledWidth, ScaledHeight);
	}
}

void SMediaDecodedFrames::Free()
{
	m_vFrames.clear();
	m_Animated = false;
	m_Width = 0;
	m_Height = 0;
	m_AnimationStart = 0;
}

size_t SMediaDecodedFrames::MemoryUsage() const
{
	size_t Total = 0;
	for(const auto &Frame : m_vFrames)
		Total += Frame.m_Image.DataSize();
	return Total;
}

namespace MediaDecoder
{
	bool ReadImageFile(IStorage &Storage, const char *pPath, int StorageType, size_t MaxBytes, std::vector<uint8_t> &vData)
	{
		vData.clear();
		IOHANDLE File = Storage.OpenFile(pPath, IOFLAG_READ, StorageType);
		if(!File)
			return false;
		const int64_t Size = io_length(File);
		if(Size > 0 && (uint64_t)Size <= std::min(MaxBytes, MAX_INPUT_BYTES))
			vData.resize((size_t)Size);
		const bool Success = !vData.empty() && io_read(File, vData.data(), (unsigned)vData.size()) == vData.size();
		io_close(File);
		if(!Success)
			vData.clear();
		return Success;
	}

	std::string ExtractExtensionLower(const char *pPath)
	{
		if(pPath == nullptr)
			return {};

		const char *pDot = str_rchr(pPath, '.');
		if(pDot == nullptr || pDot[1] == '\0')
			return {};

		std::string Ext = pDot + 1;
		std::transform(Ext.begin(), Ext.end(), Ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
		return Ext;
	}

	bool IsLikelyAnimatedImageExtension(const std::string &Ext)
	{
		return Ext == "gif" || Ext == "webp" || Ext == "apng" || Ext == "avif";
	}

	bool IsLikelyVideoExtension(const std::string &Ext)
	{
		return Ext == "mp4" || Ext == "webm" || Ext == "mov" || Ext == "m4v" || Ext == "mkv" || Ext == "avi" ||
		       Ext == "gifv" || Ext == "mpg" || Ext == "mpeg" || Ext == "ogv" || Ext == "3gp" || Ext == "3g2";
	}

	void UnloadFrames(IGraphics *pGraphics, std::vector<SMediaFrame> &vFrames)
	{
		if(pGraphics == nullptr)
		{
			vFrames.clear();
			return;
		}

		for(auto &Frame : vFrames)
			pGraphics->UnloadTexture(&Frame.m_Texture);
		vFrames.clear();
	}

	bool UploadFrames(IGraphics *pGraphics, SMediaDecodedFrames &DecodedFrames, std::vector<SMediaFrame> &vFrames, const char *pContextName)
	{
		UnloadFrames(pGraphics, vFrames);
		if(pGraphics == nullptr)
		{
			DecodedFrames.Free();
			return false;
		}

		for(auto &RawFrame : DecodedFrames.m_vFrames)
		{
			SMediaFrame Frame;
			Frame.m_DurationMs = RawFrame.m_DurationMs;
			Frame.m_Texture = pGraphics->LoadTextureRawMove(RawFrame.m_Image, 0, pContextName);
			if(!Frame.m_Texture.IsValid())
			{
				UnloadFrames(pGraphics, vFrames);
				DecodedFrames.Free();
				return false;
			}
			vFrames.push_back(Frame);
		}

		const bool Success = !vFrames.empty();
		DecodedFrames.Free();
		return Success;
	}

	bool GetCurrentFrameTexture(const std::vector<SMediaFrame> &vFrames, bool Animated, int64_t AnimationStart, IGraphics::CTextureHandle &Texture)
	{
		if(vFrames.empty())
			return false;
		if(!Animated || vFrames.size() == 1)
		{
			Texture = vFrames.front().m_Texture;
			return Texture.IsValid();
		}

		int64_t TotalDuration = 0;
		for(const auto &Frame : vFrames)
			TotalDuration += ClampFrameDurationMs(Frame.m_DurationMs);

		if(TotalDuration <= 0)
		{
			Texture = vFrames.front().m_Texture;
			return Texture.IsValid();
		}

		const int64_t ElapsedMs = ((time_get() - AnimationStart) * 1000) / time_freq();
		int64_t Offset = ElapsedMs % TotalDuration;
		for(const auto &Frame : vFrames)
		{
			const int DurationMs = ClampFrameDurationMs(Frame.m_DurationMs);
			if(Offset < DurationMs)
			{
				Texture = Frame.m_Texture;
				return Texture.IsValid();
			}
			Offset -= DurationMs;
		}

		Texture = vFrames.front().m_Texture;
		return Texture.IsValid();
	}

	bool DecodeImageToRgba(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName, CImageInfo &Image)
	{
		Image.Free();
		SMediaDecodedFrames Frames;
		if(!DecodeStaticImageCpu(pGraphics, pData, DataSize, pContextName, Frames, 0))
			return false;
		Image = std::move(Frames.m_vFrames.front().m_Image);
		return true;
	}

#if defined(CONF_VIDEORECORDER)
	bool DecodeImageWithFfmpegCpu(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName, SMediaDecodedFrames &DecodedFrames, const SMediaDecodeLimits &Limits)
	{
		DecodedFrames.Free();
		(void)pGraphics;
		(void)pContextName;

		if(!pData || DataSize == 0 || DataSize > MAX_INPUT_BYTES || Cancelled(Limits))
			return false;
		CFfmpegDecoder Decoder(pData, DataSize, Limits);
		if(!Decoder.Open())
			return false;

		AVStream *pStream = Decoder.m_pStream;
		AVFrame *pFrame = Decoder.m_pFrame;
		AVFrame *pFrameRgba = Decoder.m_pRgba;
		int SrcW = 0;
		int SrcH = 0;
		AVPixelFormat SrcFormat = AV_PIX_FMT_NONE;
		int DstW = 0;
		int DstH = 0;
		int64_t LastValidPts = AV_NOPTS_VALUE;
		bool StopDecode = false;
		bool DecodeAllFrames = Limits.m_DecodeAllFrames;
		int FallbackFrameDurationMs = MEDIA_DEFAULT_FRAME_MS;
		int64_t PacketDurationTsForNextFrame = 0;
		size_t FrameBytes = 0;
		int64_t DecodedTimelineMs = 0;

		auto AddFrame = [&](int DurationMs) {
			if(Cancelled(Limits) || !ValidSize(pFrame->width, pFrame->height) || pFrame->format < 0 || pFrame->format >= AV_PIX_FMT_NB || pFrame->decode_error_flags != 0 || (pFrame->flags & AV_FRAME_FLAG_CORRUPT))
				return false;

			const auto Format = static_cast<AVPixelFormat>(pFrame->format);
			int aLineSizes[4];
			if(av_image_fill_linesizes(aLineSizes, Format, pFrame->width) < 0 || (Format == AV_PIX_FMT_PAL8 && !pFrame->data[1]))
				return false;
			for(int i = 0; i < 4; ++i)
			{
				if(aLineSizes[i] > 0 && (!pFrame->data[i] || absolute((int64_t)pFrame->linesize[i]) < aLineSizes[i]))
					return false;
			}

			if(!Decoder.m_pSws)
			{
				SrcW = pFrame->width;
				SrcH = pFrame->height;
				SrcFormat = Format;
				ClampImageSize(SrcW, SrcH, Limits.m_MaxDimension, DstW, DstH);
				FrameBytes = (size_t)DstW * DstH * 4;
				if(FrameBytes > Limits.m_MaxTotalBytes)
					return false;
				Decoder.m_pSws = sws_getContext(SrcW, SrcH, SrcFormat, DstW, DstH, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
				if(!Decoder.m_pSws)
					return false;
				pFrameRgba->format = AV_PIX_FMT_RGBA;
				pFrameRgba->width = DstW;
				pFrameRgba->height = DstH;
				if(av_frame_get_buffer(pFrameRgba, 32) < 0)
					return false;
			}
			else if(pFrame->width != SrcW || pFrame->height != SrcH || Format != SrcFormat)
				return false;

			auto &vFrames = DecodedFrames.m_vFrames;
			const size_t Count = vFrames.size();
			if(Count >= Limits.m_MaxTotalBytes / FrameBytes || (Limits.m_MaxFrames > 0 && Count >= (size_t)Limits.m_MaxFrames))
			{
				size_t Out = 0;
				for(size_t i = 0; i < Count; i += 2)
				{
					if(Out != i)
					{
						vFrames[Out].m_Image.Free();
						vFrames[Out] = std::move(vFrames[i]);
					}
					const int NextMs = i + 1 < Count ? vFrames[i + 1].m_DurationMs : DurationMs;
					vFrames[Out].m_DurationMs = ClampFrameDurationMs(vFrames[Out].m_DurationMs + NextMs);
					++Out;
				}
				vFrames.resize(Out);
				if(Count % 2 != 0)
					return true;
			}

			if(av_frame_make_writable(pFrameRgba) < 0 || !pFrameRgba->data[0] || pFrameRgba->linesize[0] < DstW * 4)
				return false;
			if(sws_scale(Decoder.m_pSws, pFrame->data, pFrame->linesize, 0, SrcH, pFrameRgba->data, pFrameRgba->linesize) != DstH)
				return false;
			SMediaRawFrame Frame;
			Frame.m_DurationMs = DurationMs;
			Frame.m_Image.m_Width = DstW;
			Frame.m_Image.m_Height = DstH;
			Frame.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
			Frame.m_Image.Allocate();
			if(!Frame.m_Image.m_pData)
				return false;
			for(int y = 0; y < DstH; ++y)
				mem_copy(Frame.m_Image.m_pData + (size_t)y * DstW * 4, pFrameRgba->data[0] + (size_t)y * pFrameRgba->linesize[0], (size_t)DstW * 4);
			vFrames.push_back(std::move(Frame));
			return true;
		};

		auto ConsumeFrame = [&]() {
			int DurationMs = FallbackFrameDurationMs;
			if(DecodeAllFrames)
			{
				const int64_t PacketDurationTs = PacketDurationTsForNextFrame;
				PacketDurationTsForNextFrame = 0;

				const int64_t CurPts = pFrame->best_effort_timestamp;
				int PtsDiffMs = 0;
				if(LastValidPts != AV_NOPTS_VALUE && CurPts > LastValidPts && (LastValidPts >= 0 || CurPts <= INT64_MAX + LastValidPts))
				{
					const int64_t PtsDiffTs = CurPts - LastValidPts;
					const int64_t Rescaled = av_rescale_q(PtsDiffTs, pStream->time_base, AVRational{1, 1000});
					if(Rescaled > 0)
						PtsDiffMs = (int)std::min<int64_t>(Rescaled, MEDIA_MAX_FRAME_MS);
				}

				int PacketDurationMs = 0;
				if(PacketDurationTs > 0)
				{
					const int64_t Rescaled = av_rescale_q(PacketDurationTs, pStream->time_base, AVRational{1, 1000});
					if(Rescaled > 0)
						PacketDurationMs = (int)std::min<int64_t>(Rescaled, MEDIA_MAX_FRAME_MS);
				}

				bool ImplicitTiming = false;
				if(PacketDurationMs > 0)
				{
					DurationMs = PacketDurationMs;
					ImplicitTiming = true;
				}
				else if(PtsDiffMs > 0)
				{
					DurationMs = PtsDiffMs;
					ImplicitTiming = true;
				}

				if(ImplicitTiming)
				{
					constexpr int MaxReasonableImplicitMs = 200;
					if(DurationMs > MaxReasonableImplicitMs)
						DurationMs = FallbackFrameDurationMs;
				}
			}

			{
				constexpr int MaxReasonableFallbackUpdateMs = 200;
				if(DurationMs > 0 && DurationMs <= MaxReasonableFallbackUpdateMs)
					FallbackFrameDurationMs = std::min(FallbackFrameDurationMs, ClampFrameDurationMs(DurationMs));
			}

			{
				constexpr size_t StartupFrameClampCount = 60;
				const size_t FrameIndex = DecodedFrames.m_vFrames.size();
				if(FrameIndex < StartupFrameClampCount && FallbackFrameDurationMs > 0)
				{
					constexpr int MaxStartupFrameMsAbs = 200;
					const int StartupMaxFrameMs = std::min(MaxStartupFrameMsAbs, ClampFrameDurationMs(FallbackFrameDurationMs * 2));
					if(DurationMs > StartupMaxFrameMs)
						DurationMs = StartupMaxFrameMs;
				}
			}

			if(pFrame->best_effort_timestamp != AV_NOPTS_VALUE)
				LastValidPts = pFrame->best_effort_timestamp;
			DurationMs = ClampFrameDurationMs(DurationMs);
			DecodedTimelineMs += DurationMs;
			if(DecodeAllFrames && Limits.m_MaxAnimationDurationMs > 0 && DecodedTimelineMs > Limits.m_MaxAnimationDurationMs && !DecodedFrames.Empty())
			{
				DecodedFrames.m_vFrames.resize(1);
				StopDecode = true;
				return true;
			}
			StopDecode = !DecodeAllFrames;
			return AddFrame(DurationMs);
		};

		{
			AVRational Rate = pStream->avg_frame_rate;
			if(Rate.num <= 0 || Rate.den <= 0)
				Rate = av_guess_frame_rate(Decoder.m_pFormat, pStream, nullptr);
			if(Rate.num <= 0 || Rate.den <= 0)
				Rate = pStream->r_frame_rate;
			if(Rate.num <= 0 || Rate.den <= 0)
				Rate = Decoder.m_pCodec->framerate;
			if(Rate.num > 0 && Rate.den > 0)
			{
				const int64_t Ms = (1000ll * (int64_t)Rate.den) / (int64_t)Rate.num;

				constexpr int64_t MaxReasonableFallbackMs = 200;
				if(Ms > 0 && Ms <= MaxReasonableFallbackMs)
				{
					const int CandidateMs = ClampFrameDurationMs((int)Ms);
					FallbackFrameDurationMs = std::min(FallbackFrameDurationMs, CandidateMs);
				}
			}
		}

		if(DecodeAllFrames && Limits.m_MaxAnimationDurationMs > 0)
		{
			int64_t DurationMs = 0;
			if(pStream->duration > 0)
				DurationMs = av_rescale_q(pStream->duration, pStream->time_base, AVRational{1, 1000});
			else if(Decoder.m_pFormat->duration > 0)
				DurationMs = Decoder.m_pFormat->duration / (AV_TIME_BASE / 1000);

			if(DurationMs > Limits.m_MaxAnimationDurationMs)
				DecodeAllFrames = false;
		}

		auto DrainFrames = [&]() {
			while(!StopDecode && !Cancelled(Limits))
			{
				const int Result = avcodec_receive_frame(Decoder.m_pCodec, pFrame);
				if(Result == AVERROR(EAGAIN) || Result == AVERROR_EOF)
					return true;
				if(Result < 0 || !ConsumeFrame())
					return false;
			}
			return !Cancelled(Limits);
		};

		AVPacket *pPacket = Decoder.m_pPacket;
		bool Success = true;
		while(!StopDecode && !Cancelled(Limits))
		{
			const int Result = av_read_frame(Decoder.m_pFormat, pPacket);
			if(Result < 0)
			{
				Success = Result == AVERROR_EOF && avcodec_send_packet(Decoder.m_pCodec, nullptr) >= 0 && DrainFrames();
				break;
			}
			if(pPacket->stream_index == pStream->index)
			{
				PacketDurationTsForNextFrame = pPacket->duration > 0 ? pPacket->duration : 0;
				Success = avcodec_send_packet(Decoder.m_pCodec, pPacket) >= 0 && DrainFrames();
			}
			av_packet_unref(pPacket);
			if(!Success)
				break;
		}

		if(!Success || Cancelled(Limits) || DecodedFrames.Empty())
		{
			DecodedFrames.Free();
			return false;
		}
		DecodedFrames.m_Width = DstW;
		DecodedFrames.m_Height = DstH;
		DecodedFrames.m_Animated = DecodeAllFrames && DecodedFrames.m_vFrames.size() > 1;
		DecodedFrames.m_AnimationStart = time_get();
		return true;
	}
#else
	bool DecodeImageWithFfmpegCpu(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName, SMediaDecodedFrames &DecodedFrames, const SMediaDecodeLimits &Limits)
	{
		(void)pGraphics;
		(void)pData;
		(void)DataSize;
		(void)pContextName;
		(void)Limits;
		DecodedFrames.Free();
		return false;
	}
#endif

	bool DecodeStaticImageCpu(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName, SMediaDecodedFrames &DecodedFrames, int MaxDimension)
	{
		SMediaDecodeLimits Limits;
		Limits.m_MaxDimension = MaxDimension;
		return DecodeStaticImageCpu(pGraphics, pData, DataSize, pContextName, DecodedFrames, Limits);
	}

	bool DecodeStaticImageCpu(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName, SMediaDecodedFrames &DecodedFrames, const SMediaDecodeLimits &Limits)
	{
		DecodedFrames.Free();
		if(!pData || DataSize == 0 || DataSize > MAX_INPUT_BYTES || Cancelled(Limits))
			return false;
		if(!IsPngSignature(pData, DataSize))
		{
			SMediaDecodeLimits StaticLimits = Limits;
			StaticLimits.m_DecodeAllFrames = false;
			return DecodeImageWithFfmpegCpu(pGraphics, pData, DataSize, pContextName, DecodedFrames, StaticLimits);
		}

		if(!ValidPngHeader(pData, DataSize))
			return false;
		SMediaRawFrame Frame;
		CByteBufferReader Reader(pData, DataSize);
		int PngliteIncompatible;
		if(!CImageLoader::LoadPng(Reader, pContextName, Frame.m_Image, PngliteIncompatible) || Cancelled(Limits))
			return false;
		ClampImageSize(Frame.m_Image, Limits.m_MaxDimension);
		if(!Frame.m_Image.m_pData || Frame.m_Image.DataSize() > Limits.m_MaxTotalBytes || Cancelled(Limits))
			return false;
		DecodedFrames.m_Width = (int)Frame.m_Image.m_Width;
		DecodedFrames.m_Height = (int)Frame.m_Image.m_Height;
		DecodedFrames.m_AnimationStart = time_get();
		DecodedFrames.m_vFrames.push_back(std::move(Frame));
		return true;
	}

	bool DecodeAnimatedImageCpu(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName, SMediaDecodedFrames &DecodedFrames, const SMediaDecodeLimits &Limits)
	{
		SMediaDecodeLimits AnimatedLimits = Limits;
		AnimatedLimits.m_DecodeAllFrames = true;
		if(!DecodeImageWithFfmpegCpu(pGraphics, pData, DataSize, pContextName, DecodedFrames, AnimatedLimits))
			return false;
		DecodedFrames.m_Animated = DecodedFrames.m_vFrames.size() > 1;
		return !DecodedFrames.m_vFrames.empty();
	}

	bool DecodeImageWithFfmpeg(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName, std::vector<SMediaFrame> &vFrames, bool &Animated, int &Width, int &Height, int64_t &AnimationStart, bool DecodeAllFrames, int MaxAnimationDurationMs)
	{
		UnloadFrames(pGraphics, vFrames);
		Animated = false;
		Width = 0;
		Height = 0;
		AnimationStart = 0;

		SMediaDecodedFrames DecodedFrames;
		SMediaDecodeLimits Limits;
		Limits.m_DecodeAllFrames = DecodeAllFrames;
		Limits.m_MaxAnimationDurationMs = MaxAnimationDurationMs;
		if(!DecodeImageWithFfmpegCpu(pGraphics, pData, DataSize, pContextName, DecodedFrames, Limits))
			return false;
		const int DecodedWidth = DecodedFrames.m_Width;
		const int DecodedHeight = DecodedFrames.m_Height;
		if(!UploadFrames(pGraphics, DecodedFrames, vFrames, pContextName))
			return false;

		Animated = DecodeAllFrames && vFrames.size() > 1;
		Width = DecodedWidth;
		Height = DecodedHeight;
		AnimationStart = time_get();
		return true;
	}

	bool DecodeStaticImage(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName, std::vector<SMediaFrame> &vFrames, bool &Animated, int &Width, int &Height, int64_t &AnimationStart)
	{
		UnloadFrames(pGraphics, vFrames);
		Animated = false;
		Width = 0;
		Height = 0;
		AnimationStart = 0;

		SMediaDecodedFrames DecodedFrames;
		if(!DecodeStaticImageCpu(pGraphics, pData, DataSize, pContextName, DecodedFrames, 0))
			return false;
		const int DecodedWidth = DecodedFrames.m_Width;
		const int DecodedHeight = DecodedFrames.m_Height;
		if(!UploadFrames(pGraphics, DecodedFrames, vFrames, pContextName))
			return false;

		Width = DecodedWidth;
		Height = DecodedHeight;
		AnimationStart = time_get();
		return true;
	}

	bool DecodeAnimatedImage(IGraphics *pGraphics, const unsigned char *pData, size_t DataSize, const char *pContextName, std::vector<SMediaFrame> &vFrames, bool &Animated, int &Width, int &Height, int64_t &AnimationStart, int MaxAnimationDurationMs)
	{
		SMediaDecodedFrames DecodedFrames;
		SMediaDecodeLimits Limits;
		Limits.m_DecodeAllFrames = true;
		Limits.m_MaxAnimationDurationMs = MaxAnimationDurationMs;
		if(!DecodeAnimatedImageCpu(pGraphics, pData, DataSize, pContextName, DecodedFrames, Limits))
			return false;
		const int DecodedWidth = DecodedFrames.m_Width;
		const int DecodedHeight = DecodedFrames.m_Height;
		if(!UploadFrames(pGraphics, DecodedFrames, vFrames, pContextName))
			return false;

		Animated = vFrames.size() > 1;
		Width = DecodedWidth;
		Height = DecodedHeight;
		AnimationStart = time_get();
		return !vFrames.empty();
	}
}
