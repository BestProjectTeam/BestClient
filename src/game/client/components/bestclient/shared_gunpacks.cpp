/* Copyright © 2026 BestProject Team */
#include "shared_gunpacks.h"

#include <base/hash.h>
#include <base/io.h>
#include <base/net.h>
#include <base/secure.h>
#include <base/str.h>
#include <base/time.h>
#include <base/windows.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/http.h>
#include <engine/image.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace
{
	constexpr unsigned MAX_PNG_SIZE = 3 * 1024 * 1024;
	constexpr int MAX_PRESENCE_SIZE = 32 * 1024;
	constexpr const char *STOCK_KEY = "stock";
	constexpr int MAX_CACHE_ENTRIES = 8;
	constexpr size_t MAX_CACHE_BYTES = 24 * 1024 * 1024;
	constexpr int64_t POLL_INTERVAL = 4 * time_freq();
	constexpr int64_t ASSOCIATION_LIFETIME = 12 * time_freq();
	constexpr int64_t RETRY_DELAY = 30 * time_freq();
	constexpr int64_t RECENT_DRAW = 2 * time_freq();
	constexpr int64_t SCAN_INTERVAL = time_freq() / 10;
	constexpr int64_t TEXTURE_UPLOAD_INTERVAL = time_freq() / 60;

	constexpr int HOOK_HEAD_TEXTURE = NUM_WEAPONS;
	constexpr int HOOK_CHAIN_TEXTURE = NUM_WEAPONS + 1;
	constexpr int FIRST_CURSOR_TEXTURE = NUM_WEAPONS + 2;
	constexpr int NUM_PACK_TEXTURES = FIRST_CURSOR_TEXTURE + NUM_WEAPONS;

	using CPackTextures = std::array<IGraphics::CTextureHandle, NUM_PACK_TEXTURES>;

	const CDataSprite &PackSprite(int Index)
	{
		if(Index < NUM_WEAPONS)
			return *g_pData->m_Weapons.m_aId[Index].m_pSpriteBody;
		if(Index >= FIRST_CURSOR_TEXTURE)
			return *g_pData->m_Weapons.m_aId[Index - FIRST_CURSOR_TEXTURE].m_pSpriteCursor;
		return g_pData->m_aSprites[Index == HOOK_HEAD_TEXTURE ? SPRITE_HOOK_HEAD : SPRITE_HOOK_CHAIN];
	}

	IGraphics::CTextureHandle TextureOr(IGraphics::CTextureHandle Texture, IGraphics::CTextureHandle Fallback)
	{
		return Texture.IsValid() && !Texture.IsNullTexture() ? Texture : Fallback;
	}

	bool IsLocal(const CGameClient &Game, int ClientId)
	{
		return ClientId == Game.m_Snap.m_LocalClientId || ClientId == Game.m_aLocalIds[0] ||
		       (Game.Client()->DummyConnected() && ClientId == Game.m_aLocalIds[1]);
	}

	bool IsLowerHex(std::string_view Value)
	{
		return std::all_of(Value.begin(), Value.end(), [](char C) { return (C >= '0' && C <= '9') || (C >= 'a' && C <= 'f'); });
	}

	std::string NormalizeEndpoint(std::string_view Value)
	{
#if defined(CONF_PLATFORM_EMSCRIPTEN)
		return {};
#else
		if(Value.size() > 180)
			return {};
		if(!Value.empty() && Value.back() == '/')
			Value.remove_suffix(1);
		const bool Loopback = Value.compare(0, 7, "http://") == 0;
		if(!Loopback && Value.compare(0, 8, "https://") != 0)
			return {};
		std::string_view Host = Value.substr(Loopback ? 7 : 8);
		std::string_view Port;
		if(!Host.empty() && Host.front() == '[')
		{
			const auto End = Host.find(']');
			if(End == std::string_view::npos)
				return {};
			Port = Host.substr(End + 1);
			Host = Host.substr(0, End + 1);
			const std::string Address(Host);
			NETADDR NetAddr;
			if(net_addr_from_str(&NetAddr, Address.c_str()) != 0 || NetAddr.type != NETTYPE_IPV6)
				return {};
		}
		else
		{
			const auto Colon = Host.find(':');
			if(Colon != std::string_view::npos)
			{
				Port = Host.substr(Colon);
				Host = Host.substr(0, Colon);
			}
			if(Host.empty() || !std::all_of(Host.begin(), Host.end(), [](char C) {
				   return (C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') || (C >= '0' && C <= '9') || C == '.' || C == '-';
			   }))
				return {};
		}
		if(Loopback && Host != "127.0.0.1" && Host != "[::1]")
			return {};
		if(!Port.empty())
		{
			if(Port.front() != ':' || Port.size() < 2 || Port.size() > 6)
				return {};
			unsigned Number = 0;
			for(char C : Port.substr(1))
			{
				if(C < '0' || C > '9')
					return {};
				Number = Number * 10 + C - '0';
			}
			if(Number == 0 || Number > 65535)
				return {};
		}
		return std::string(Value);
#endif
	}

	std::string NewSession()
	{
		unsigned char aRandom[16];
		secure_random_fill(aRandom, sizeof(aRandom));
		constexpr char aHex[] = "0123456789abcdef";
		std::string Token;
		for(unsigned char Byte : aRandom)
		{
			Token += aHex[Byte >> 4];
			Token += aHex[Byte & 15];
		}
		return Token;
	}

	uint32_t ReadU32(const uint8_t *pData)
	{
		return (uint32_t(pData[0]) << 24) | (uint32_t(pData[1]) << 16) | (uint32_t(pData[2]) << 8) | pData[3];
	}

	bool DecodeAtlas(const uint8_t *pData, size_t Size, CImageInfo &Image, std::vector<uint8_t> *pFilteredPng = nullptr)
	{
		constexpr uint8_t aSignature[] = {137, 80, 78, 71, 13, 10, 26, 10};
		if(Size < 45 || Size > MAX_PNG_SIZE || std::memcmp(pData, aSignature, sizeof(aSignature)) != 0 ||
			ReadU32(pData + 8) != 13 || std::memcmp(pData + 12, "IHDR", 4) != 0)
			return false;

		const uint32_t Width = ReadU32(pData + 16);
		const uint32_t Height = ReadU32(pData + 20);
		if(Width == 0 || Width > 4096 || Width % 32 != 0 || Height == 0 || Height > 2048 || Height % 16 != 0)
			return false;

		std::vector<uint8_t> vFiltered(pData, pData + sizeof(aSignature) + 25);
		vFiltered.reserve(Size);
		bool HasImageData = false;
		bool HasEnd = false;
		for(size_t Offset = sizeof(aSignature) + 25; Size - Offset >= 12;)
		{
			const size_t ChunkSize = ReadU32(pData + Offset);
			if(ChunkSize > Size - Offset - 12)
				return false;
			const size_t Next = Offset + ChunkSize + 12;
			const std::string_view Type(reinterpret_cast<const char *>(pData + Offset + 4), 4);
			if(Type == "IHDR")
				return false;
			if(Type == "IDAT")
				HasImageData = true;
			if(Type == "IEND")
			{
				if(ChunkSize != 0 || Next != Size || ReadU32(pData + Offset + 8) != 0xae426082)
					return false;
				HasEnd = true;
			}
			if(Type == "IDAT" || Type == "PLTE" || Type == "IEND" || Type == "tRNS")
				vFiltered.insert(vFiltered.end(), pData + Offset, pData + Next);
			else if((Type[0] & 32) == 0)
				return false;
			Offset = Next;
		}
		if(!HasImageData || !HasEnd)
			return false;

		CByteBufferReader Reader(vFiltered.data(), vFiltered.size());
		int PngliteIncompatible = 0;
		if(!CImageLoader::LoadPng(Reader, "shared gunpack", Image, PngliteIncompatible))
			return false;
		if(pFilteredPng)
			*pFilteredPng = std::move(vFiltered);
		return true;
	}

	std::vector<uint8_t> ReadPngBytes(IOHANDLE File)
	{
		if(!File)
			return {};
		const int64_t Length = io_length(File);
		if(Length <= 0 || Length > MAX_PNG_SIZE)
		{
			io_close(File);
			return {};
		}
		std::vector<uint8_t> vPng(Length);
		const bool Complete = io_read(File, vPng.data(), Length) == Length;
		unsigned char ExtraByte;
		const bool AtEnd = io_read(File, &ExtraByte, 1) == 0;
		io_close(File);
		if(!Complete || !AtEnd)
			return {};
		return vPng;
	}

	class CReadLocalAtlasJob : public IJob
	{
		IStorage *m_pStorage;
		std::string m_Path;

		void Run() override
		{
			auto vPng = ReadPngBytes(m_pStorage->OpenFile(m_Path.c_str(), IOFLAG_READ, IStorage::TYPE_ALL));
			CImageInfo Image;
			if(!DecodeAtlas(vPng.data(), vPng.size(), Image) || Image.m_Format != CImageInfo::FORMAT_RGBA)
				return;
			sha256_str(sha256(vPng.data(), vPng.size()), m_aHash, sizeof(m_aHash));
			m_vPng = std::move(vPng);
		}

	public:
		CReadLocalAtlasJob(IStorage *pStorage, std::string_view Path) :
			m_pStorage(pStorage), m_Path(Path) {}

		char m_aHash[SHA256_MAXSTRSIZE] = {};
		std::vector<uint8_t> m_vPng;
	};

	class CSaveGunpackJob : public IJob
	{
		IStorage *m_pStorage;
		std::shared_ptr<IHttpRequest> m_pDownload;

		bool HasSameContents(const char *pPath, const uint8_t *pData, size_t Size) const
		{
			IOHANDLE File = m_pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL);
			if(!File)
				return false;
			bool Matches = io_length(File) == static_cast<int64_t>(Size);
			for(size_t Offset = 0; Matches && Offset < Size;)
			{
				uint8_t aBuffer[4096];
				const size_t ChunkSize = std::min(sizeof(aBuffer), Size - Offset);
				Matches = io_read(File, aBuffer, ChunkSize) == ChunkSize && std::memcmp(aBuffer, pData + Offset, ChunkSize) == 0;
				Offset += ChunkSize;
			}
			io_close(File);
			return Matches;
		}

		std::string Save(const uint8_t *pData, size_t Size) const
		{
			if(Size > MAX_PNG_SIZE || !m_pStorage->CreateFolder("assets", IStorage::TYPE_SAVE) || !m_pStorage->CreateFolder("assets/game", IStorage::TYPE_SAVE))
				return {};
			char aHash[SHA256_MAXSTRSIZE];
			sha256_str(sha256(pData, Size), aHash, sizeof(aHash));
			const std::string Base = std::string("shared-") + std::string(aHash, 32);
			std::string SavedName;
			std::string Temp;
			char aTemp[IO_MAX_PATH_LENGTH];
			for(int Attempt = 0; Attempt < 8; ++Attempt)
			{
				const std::string Name = Attempt == 0 ? Base : Base + '-' + std::to_string(Attempt);
				const std::string Stem = "assets/game/" + Name;
				const std::string Path = Stem + ".png";
				if(m_pStorage->FolderExists(Stem.c_str(), IStorage::TYPE_ALL))
					continue;
				if(m_pStorage->FileExists(Path.c_str(), IStorage::TYPE_ALL))
				{
					if(HasSameContents(Path.c_str(), pData, Size))
					{
						SavedName = Name;
						break;
					}
					continue;
				}
				if(Temp.empty())
				{
					std::string Candidate = "assets/game/.shared-" + NewSession() + ".tmp";
					m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, Candidate.c_str(), aTemp, sizeof(aTemp));
#if defined(CONF_FAMILY_WINDOWS)
					IOHANDLE File = _wfopen(windows_utf8_to_wide(aTemp).c_str(), L"wbx");
#else
					IOHANDLE File = std::fopen(aTemp, "wbx");
#endif
					if(!File)
						break;
					Temp = std::move(Candidate);
					const bool Complete = io_write(File, pData, Size) == Size && io_sync(File) == 0;
					if(io_close(File) != 0 || !Complete)
						break;
				}
				char aPath[IO_MAX_PATH_LENGTH];
				m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, Path.c_str(), aPath, sizeof(aPath));
#if defined(CONF_FAMILY_WINDOWS)
				const bool Published = MoveFileW(windows_utf8_to_wide(aTemp).c_str(), windows_utf8_to_wide(aPath).c_str()) != 0;
				if(Published)
					Temp.clear();
#else
				const bool Published = link(aTemp, aPath) == 0;
#endif
				if(Published || HasSameContents(Path.c_str(), pData, Size))
				{
					SavedName = Name;
					break;
				}
				if(!m_pStorage->FileExists(Path.c_str(), IStorage::TYPE_SAVE) && !m_pStorage->FolderExists(Path.c_str(), IStorage::TYPE_SAVE))
					break;
			}
			if(!Temp.empty())
				m_pStorage->RemoveFile(Temp.c_str(), IStorage::TYPE_SAVE);
			return SavedName;
		}

		void Run() override
		{
			unsigned char *pData;
			size_t Size;
			m_pDownload->Result(&pData, &Size);
			CImageInfo Image;
			std::vector<uint8_t> vPng;
			if(!DecodeAtlas(pData, Size, Image, &vPng))
				return;
			m_pDownload.reset();
			if(Image.m_Format == CImageInfo::FORMAT_RGBA)
				m_Name = Save(vPng.data(), vPng.size());
			else
			{
				ConvertToRgba(Image);
				CByteBufferWriter Writer;
				if(CImageLoader::SavePng(Writer, Image))
					m_Name = Save(Writer.Data(), Writer.Size());
			}
		}

	public:
		CSaveGunpackJob(IStorage *pStorage, std::shared_ptr<IHttpRequest> pDownload) :
			m_pStorage(pStorage), m_pDownload(std::move(pDownload)) {}

		std::string m_Name;
	};

	class CPrepareAtlasJob : public IJob
	{
		std::shared_ptr<IHttpRequest> m_pRequest;
		IStorage *m_pStockStorage = nullptr;

		void Run() override
		{
			CImageInfo Atlas;
			if(m_pRequest)
			{
				unsigned char *pData;
				size_t Size;
				m_pRequest->Result(&pData, &Size);
				m_Success = DecodeAtlas(pData, Size, Atlas);
				m_pRequest.reset();
			}
			else
			{
				const char *pName = g_pData->m_aImages[IMAGE_GAME].m_pFilename;
				char aResource[IO_MAX_PATH_LENGTH];
				char aPath[IO_MAX_PATH_LENGTH] = {};
				str_format(aResource, sizeof(aResource), "data/%s", pName);
				m_pStockStorage->GetBinaryPathAbsolute(aResource, aPath, sizeof(aPath));
				IOHANDLE File = aPath[0] ? m_pStockStorage->OpenFile(aPath, IOFLAG_READ, IStorage::TYPE_ABSOLUTE) : nullptr;
				if(!File)
					File = m_pStockStorage->OpenFile(pName, IOFLAG_READ, IStorage::TYPE_ALL);
				const auto vPng = ReadPngBytes(File);
				m_Success = DecodeAtlas(vPng.data(), vPng.size(), Atlas);
			}
			if(!m_Success)
				return;
			ConvertToRgba(Atlas);
			for(int Index = 0; Index < NUM_PACK_TEXTURES; ++Index)
			{
				const auto &Sprite = PackSprite(Index);
				const size_t GridX = Atlas.m_Width / Sprite.m_pSet->m_Gridx;
				const size_t GridY = Atlas.m_Height / Sprite.m_pSet->m_Gridy;
				CImageInfo &Image = m_aImages[Index];
				Image.m_Format = CImageInfo::FORMAT_RGBA;
				Image.m_Width = GridX * Sprite.m_W;
				Image.m_Height = GridY * Sprite.m_H;
				Image.Allocate();
				Image.CopyRectFrom(Atlas, GridX * Sprite.m_X, GridY * Sprite.m_Y, Image.m_Width, Image.m_Height, 0, 0);
				const size_t MaxWidth = 1024 / Sprite.m_pSet->m_Gridx * Sprite.m_W;
				const size_t MaxHeight = 512 / Sprite.m_pSet->m_Gridy * Sprite.m_H;
				if(Image.m_Width > MaxWidth || Image.m_Height > MaxHeight)
					ResizeImage(Image, std::min(Image.m_Width, MaxWidth), std::min(Image.m_Height, MaxHeight));
				if(!m_pStockStorage)
				{
					const size_t Size = Image.DataSize();
					size_t Alpha = 3;
					while(Alpha < Size && Image.m_pData[Alpha] == 0)
						Alpha += 4;
					if(Alpha >= Size)
						Image.Free();
				}
			}
		}

	public:
		explicit CPrepareAtlasJob(std::shared_ptr<IHttpRequest> pRequest) :
			m_pRequest(std::move(pRequest)) {}

		explicit CPrepareAtlasJob(IStorage *pStockStorage) :
			m_pStockStorage(pStockStorage) {}

		std::array<CImageInfo, NUM_PACK_TEXTURES> m_aImages;
		bool m_Success = false;
	};

	size_t TextureCharge(const std::array<CImageInfo, NUM_PACK_TEXTURES> &aImages)
	{
		const auto Round = [](size_t Value) {
			size_t Result = 1;
			while(Result < Value)
				Result *= 2;
			return Result;
		};
		size_t Total = 0;
		for(const auto &Image : aImages)
			if(Image.m_pData)
				Total += Round(Image.m_Width) * Round(Image.m_Height) * 4 * 2;
		return Total;
	}

	std::shared_ptr<IHttpRequest> RunRequest(CGameClient &Game, const std::string &Endpoint, std::unique_ptr<IHttpRequest> pRequest, int MaxSize)
	{
		pRequest->Timeout(CTimeout{2000, 5000, 0, 0});
		pRequest->MaxResponseSize(MaxSize);
		pRequest->LogProgress(HTTPLOG::NONE);
		const bool Loopback = Endpoint.compare(0, 7, "http://") == 0;
		pRequest->AllowHttp(Loopback);
		pRequest->DirectConnection(Loopback);
		pRequest->FollowRedirects(false);
		pRequest->FailOnErrorStatus(false);
		std::shared_ptr<IHttpRequest> pShared(std::move(pRequest));
		Game.Http()->Run(pShared);
		return pShared;
	}

	int Status(const IHttpRequest &Request)
	{
		return Request.State() == EHttpState::DONE ? Request.StatusCode() : 0;
	}

	std::shared_ptr<IHttpRequest> DownloadPack(CGameClient &Game, const std::string &Endpoint, const std::string &Hash)
	{
		SHA256_DIGEST Digest;
		if(sha256_from_str(&Digest, Hash.c_str()) != 0)
			return nullptr;
		auto pRequest = HttpGet((Endpoint + "/v1/packs/" + Hash).c_str());
		pRequest->ExpectSha256(Digest);
		return RunRequest(Game, Endpoint, std::move(pRequest), MAX_PNG_SIZE);
	}

	bool IsShallowJson(const unsigned char *pData, size_t Size)
	{
		int Depth = 0;
		bool Quoted = false;
		for(size_t Index = 0; Index < Size; ++Index)
		{
			const unsigned char Ch = pData[Index];
			if(Quoted && Ch == '\\')
			{
				++Index;
				continue;
			}
			if(Ch == '"')
				Quoted = !Quoted;
			if(Quoted)
				continue;
			if(Ch == '[' || Ch == '{')
			{
				if(++Depth > 3)
					return false;
			}
			else if(Ch == ']' || Ch == '}')
			{
				if(--Depth < 0)
					return false;
			}
		}
		return !Quoted && Depth == 0;
	}
}

class CSharedGunpacks::CImpl
{
public:
	struct SPeer
	{
		std::string m_Name;
		std::string m_Hash;
		int64_t m_LastDraw = 0;
		bool m_AtRequest = false;
	};

	struct SCachedPack
	{
		CPackTextures m_aTextures;
		size_t m_Bytes;
		int64_t m_LastUsed;
	};

	std::array<SPeer, MAX_CLIENTS> m_aPeers;
	std::map<std::string, SCachedPack> m_Cache;
	std::map<std::string, int64_t> m_Retry;
	CPackTextures m_aStockTextures;
	bool m_StockReady = false;
	bool m_UsesStockLocally = false;
	int64_t m_NextStockRetry = 0;
	size_t m_CacheBytes = 0;
	int64_t m_NextRemoteScan = 0;
	int m_NextSlot = 0;

	std::string m_ConfigEndpoint;
	std::string m_Endpoint;
	std::string m_Room;
	std::string m_Session;
	int64_t m_Expires = 0;
	int64_t m_NextPresence = 0;
	std::shared_ptr<IHttpRequest> m_pPresence;
	bool m_PresenceValid = false;
	bool m_PresenceSent = false;
	std::shared_ptr<IHttpRequest> m_pLeave;

	std::string m_LocalPath;
	std::string m_LocalHash;
	std::vector<uint8_t> m_vLocalPng;
	std::shared_ptr<CReadLocalAtlasJob> m_pLocalRead;
	std::shared_ptr<IHttpRequest> m_pUpload;
	bool m_LocalReadValid = false;
	bool m_LocalReadAttempted = false;
	bool m_UploadValid = false;
	bool m_Uploading = false;
	bool m_LocalConfirmed = false;
	int64_t m_NextUpload = 0;

	std::shared_ptr<IHttpRequest> m_pDownload;
	std::shared_ptr<CPrepareAtlasJob> m_pPrepare;
	std::string m_TransferHash;
	SCachedPack m_StagedPack = {};
	int m_StagedTexture = 0;
	int64_t m_NextTextureUpload = 0;
	std::vector<IGraphics::CTextureHandle> m_vRetired;
	int64_t m_NextTextureRelease = 0;

	bool CanDrawSharedPack(const CGameClient &Game, int ClientId) const
	{
		return !m_Session.empty() && Game.Client()->State() == IClient::STATE_ONLINE &&
		       ClientId >= 0 && ClientId < MAX_CLIENTS && !IsLocal(Game, ClientId);
	}

	const CPackTextures *FindDrawnPack(int ClientId)
	{
		auto &Peer = m_aPeers[ClientId];
		const int64_t Now = time_get();
		Peer.m_LastDraw = Now;
		if(Now >= m_Expires || Peer.m_Hash.empty())
			return nullptr;
		const auto Cached = m_Cache.find(Peer.m_Hash);
		if(Cached == m_Cache.end())
			return nullptr;
		Cached->second.m_LastUsed = Now;
		return &Cached->second.m_aTextures;
	}

	IGraphics::CTextureHandle DrawnTexture(const CPackTextures *pPack, int Index, IGraphics::CTextureHandle Local) const
	{
		const auto Stock = m_StockReady ? TextureOr(m_aStockTextures[Index], Local) : Local;
		return pPack ? TextureOr((*pPack)[Index], Stock) : Stock;
	}

	void RetireTextures(CPackTextures &aTextures)
	{
		for(const auto Texture : aTextures)
			if(Texture.IsValid() && !Texture.IsNullTexture())
				m_vRetired.push_back(Texture);
		aTextures = {};
	}

	void ReleaseTextures(IGraphics &Graphics, int64_t Now, bool All = false)
	{
		if(Now < m_NextTextureRelease && !All)
			return;
		while(!m_vRetired.empty())
		{
			Graphics.UnloadTexture(&m_vRetired.back());
			m_vRetired.pop_back();
			m_NextTextureRelease = Now + TEXTURE_UPLOAD_INTERVAL;
			if(!All)
				break;
		}
	}

	void ResetLocal()
	{
		m_LocalHash.clear();
		std::vector<uint8_t>().swap(m_vLocalPng);
		m_LocalReadValid = false;
		m_LocalReadAttempted = false;
		m_UploadValid = false;
		m_LocalConfirmed = false;
		m_NextUpload = 0;
		if(m_pUpload)
			m_pUpload->Abort();
	}

	std::string ScopeJson() const
	{
		return "{\"room\":\"" + m_Room + "\",\"session\":\"" + m_Session + "\"";
	}

	void EndScope(CGameClient &Game, bool SendLeave = true)
	{
		if(m_Session.empty())
			return;
		if(m_pPresence)
			m_pPresence->Abort();
		if(m_pDownload)
			m_pDownload->Abort();
		if(SendLeave && m_PresenceSent && (!m_pLeave || m_pLeave->Done()))
		{
			const std::string Body = ScopeJson() + "}";
			m_pLeave = RunRequest(Game, m_Endpoint, HttpPostJson((m_Endpoint + "/v1/leave").c_str(), Body.c_str()), MAX_PRESENCE_SIZE);
		}
		m_PresenceValid = false;
		m_PresenceSent = false;
		m_Session.clear();
		m_Room.clear();
		m_TransferHash.clear();
		m_Expires = 0;
		m_NextPresence = 0;
		m_NextSlot = 0;
		m_NextRemoteScan = 0;
		m_aPeers = {};
		RetireTextures(m_aStockTextures);
		m_StockReady = false;
		m_NextStockRetry = 0;
		RetireTextures(m_StagedPack.m_aTextures);
		m_StagedPack = {};
		m_StagedTexture = 0;
		m_NextTextureUpload = 0;
		for(auto &Entry : m_Cache)
			RetireTextures(Entry.second.m_aTextures);
		m_Cache.clear();
		m_Retry.clear();
		m_CacheBytes = 0;
		ResetLocal();
	}

	void TrackPlayers(const CGameClient &Game)
	{
		for(int Slot = 0; Slot < MAX_CLIENTS; ++Slot)
		{
			const std::string_view Name = Game.m_Snap.m_apPlayerInfos[Slot] ? Game.m_aClients[Slot].m_aName : "";
			SPeer &Peer = m_aPeers[Slot];
			if(Peer.m_Name != Name)
			{
				Peer = {};
				Peer.m_Name = Name;
			}
		}
	}

	void ApplyPresence(const IHttpRequest &Request, int64_t Now)
	{
		if(Status(Request) != 200)
			return;

		unsigned char *pData;
		size_t Size;
		Request.Result(&pData, &Size);
		if(!pData || Size == 0 || !IsShallowJson(pData, Size))
			return;
		json_settings Settings{};
		Settings.max_memory = 256 * 1024;
		char aError[json_error_max];
		std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(JsonParseEx(&Settings, reinterpret_cast<const char *>(pData), Size, aError), json_value_free);
		if(!pRoot || pRoot->type != json_object)
			return;
		const json_value *pPlayers = json_object_get(pRoot.get(), "players");
		if(pPlayers->type != json_array || json_array_length(pPlayers) > MAX_CLIENTS)
			return;

		std::array<bool, MAX_CLIENTS> aSeen{};
		for(auto &Peer : m_aPeers)
			Peer.m_Hash.clear();
		for(int Index = 0; Index < json_array_length(pPlayers); ++Index)
		{
			const json_value *pPlayer = json_array_get(pPlayers, Index);
			const json_value *pSlot = json_object_get(pPlayer, "slot");
			if(pSlot->type != json_integer || pSlot->u.integer < 0 || pSlot->u.integer >= MAX_CLIENTS)
				continue;
			const int Slot = pSlot->u.integer;
			SPeer &Peer = m_aPeers[Slot];
			if(aSeen[Slot])
			{
				Peer.m_Hash.clear();
				continue;
			}
			aSeen[Slot] = true;
			if(!Peer.m_AtRequest)
				continue;
			const json_value *pName = json_object_get(pPlayer, "name");
			const json_value *pHash = json_object_get(pPlayer, "hash");
			if(pName->type != json_string || std::string_view(pName->u.string.ptr, pName->u.string.length) != Peer.m_Name ||
				pHash->type != json_string || pHash->u.string.length != SHA256_MAXSTRSIZE - 1)
				continue;
			const std::string_view Hash(pHash->u.string.ptr, pHash->u.string.length);
			if(IsLowerHex(Hash))
				Peer.m_Hash = Hash;
		}
		m_Expires = Now + ASSOCIATION_LIFETIME;
	}

	bool IsLocalPresent(const CGameClient &Game) const
	{
		const int Main = Game.m_aLocalIds[0];
		const int Dummy = Game.m_aLocalIds[1];
		return (Main >= 0 && Main < MAX_CLIENTS && !m_aPeers[Main].m_Name.empty()) ||
		       (Game.Client()->DummyConnected() && Dummy >= 0 && Dummy < MAX_CLIENTS && !m_aPeers[Dummy].m_Name.empty());
	}

	void UpdatePresence(CGameClient &Game, int64_t Now)
	{
		if(m_pPresence && m_pPresence->Done())
		{
			if(m_PresenceValid)
				ApplyPresence(*m_pPresence, Now);
			m_pPresence.reset();
		}
		if(m_pPresence || Now < m_NextPresence || (!m_PresenceSent && !IsLocalPresent(Game)))
			return;

		std::string Body = ScopeJson() + ",\"players\":[";
		bool First = true;
		for(int Role = 0; Role < NUM_DUMMIES; ++Role)
		{
			if(Role == 1 && !Game.Client()->DummyConnected())
				continue;
			const int Slot = Game.m_aLocalIds[Role];
			if(Slot < 0 || Slot >= MAX_CLIENTS || m_aPeers[Slot].m_Name.empty() || (Role == 1 && Slot == Game.m_aLocalIds[0]))
				continue;
			char aEscapedName[MAX_NAME_LENGTH * 6 + 1];
			EscapeJson(aEscapedName, sizeof(aEscapedName), m_aPeers[Slot].m_Name.c_str());
			if(!First)
				Body += ',';
			First = false;
			Body += "{\"slot\":" + std::to_string(Slot) + ",\"name\":\"" + aEscapedName + "\",\"hash\":\"" + (m_LocalConfirmed ? m_LocalHash : "") + "\"}";
		}
		Body += "]}";
		for(auto &Peer : m_aPeers)
			Peer.m_AtRequest = !Peer.m_Name.empty();
		m_PresenceSent = true;
		m_PresenceValid = true;
		m_pPresence = RunRequest(Game, m_Endpoint, HttpPostJson((m_Endpoint + "/v1/presence").c_str(), Body.c_str()), MAX_PRESENCE_SIZE);
		m_NextPresence = Now + POLL_INTERVAL;
	}

	void UpdateLocal(CGameClient &Game, int64_t Now)
	{
		if(m_pLocalRead && m_pLocalRead->Done())
		{
			if(m_LocalReadValid && m_pLocalRead->State() == IJob::STATE_DONE && !m_pLocalRead->m_vPng.empty())
			{
				m_vLocalPng = std::move(m_pLocalRead->m_vPng);
				m_LocalHash = m_pLocalRead->m_aHash;
			}
			m_pLocalRead.reset();
		}
		if(!m_pLocalRead && !m_LocalReadAttempted && !m_LocalPath.empty() && IsLocalPresent(Game))
		{
			m_LocalReadValid = true;
			m_LocalReadAttempted = true;
			m_pLocalRead = std::make_shared<CReadLocalAtlasJob>(Game.Storage(), m_LocalPath);
			Game.Engine()->AddJob(m_pLocalRead);
		}

		if(m_pUpload && m_pUpload->Done())
		{
			const int Code = m_UploadValid ? Status(*m_pUpload) : 0;
			m_pUpload.reset();
			if(m_UploadValid && !m_Uploading && Code == 404)
			{
				if(m_LocalConfirmed)
					m_NextPresence = Now;
				m_LocalConfirmed = false;
				auto pPost = HttpPost((m_Endpoint + "/v1/packs/" + m_LocalHash).c_str(), m_vLocalPng.data(), m_vLocalPng.size());
				pPost->Header("Content-Type: image/png");
				m_pUpload = RunRequest(Game, m_Endpoint, std::move(pPost), MAX_PRESENCE_SIZE);
				m_Uploading = true;
			}
			else if(m_UploadValid)
			{
				const bool Confirmed = Code == 200 || (m_Uploading && Code == 201);
				if(Confirmed && !m_LocalConfirmed)
					m_NextPresence = Now;
				m_LocalConfirmed = m_LocalConfirmed || Confirmed;
				m_NextUpload = Now + (Confirmed ? 300 * time_freq() : RETRY_DELAY);
			}
		}
		if(!m_pUpload && !m_LocalHash.empty() && IsLocalPresent(Game) && Now >= m_NextUpload)
		{
			m_UploadValid = true;
			m_Uploading = false;
			m_pUpload = RunRequest(Game, m_Endpoint, HttpHead((m_Endpoint + "/v1/packs/" + m_LocalHash).c_str()), MAX_PNG_SIZE);
		}
	}

	auto OldestPack()
	{
		return std::min_element(m_Cache.begin(), m_Cache.end(), [](const auto &Left, const auto &Right) {
			return Left.second.m_LastUsed < Right.second.m_LastUsed;
		});
	}

	bool MakeSpace(size_t Charge, int64_t Now)
	{
		if(Charge > MAX_CACHE_BYTES)
			return false;
		while(m_Cache.size() >= MAX_CACHE_ENTRIES || m_CacheBytes + Charge > MAX_CACHE_BYTES)
		{
			const auto Oldest = OldestPack();
			if(Oldest == m_Cache.end() || Now - Oldest->second.m_LastUsed < RECENT_DRAW)
				return false;
			RetireTextures(Oldest->second.m_aTextures);
			m_CacheBytes -= Oldest->second.m_Bytes;
			m_Cache.erase(Oldest);
		}
		return true;
	}

	void MarkFailed(int64_t Now)
	{
		if(m_Retry.size() >= MAX_CLIENTS)
		{
			const auto First = std::min_element(m_Retry.begin(), m_Retry.end(), [](const auto &Left, const auto &Right) {
				return Left.second < Right.second;
			});
			m_Retry.erase(First);
		}
		m_Retry[m_TransferHash] = Now + RETRY_DELAY;
		m_TransferHash.clear();
	}

	void UpdateStagedPack(IGraphics &Graphics, int64_t Now)
	{
		const bool IsStock = m_TransferHash == STOCK_KEY;
		const bool Wanted = IsStock ? !m_UsesStockLocally :
					      Now < m_Expires && std::any_of(m_aPeers.begin(), m_aPeers.end(), [&](const SPeer &Peer) { return Peer.m_Hash == m_TransferHash; });
		if(!Wanted || m_pPrepare->State() != IJob::STATE_DONE || !m_pPrepare->m_Success)
		{
			if(Wanted)
			{
				if(IsStock)
					m_NextStockRetry = Now + RETRY_DELAY;
				else
					MarkFailed(Now);
			}
			m_TransferHash.clear();
			RetireTextures(m_StagedPack.m_aTextures);
		}
		else
		{
			if(Now < m_NextTextureUpload || !m_vRetired.empty())
				return;
			auto &aImages = m_pPrepare->m_aImages;
			if(m_StagedTexture == 0)
			{
				m_StagedPack.m_Bytes = TextureCharge(aImages);
				if(!IsStock && !MakeSpace(m_StagedPack.m_Bytes, Now))
				{
					MarkFailed(Now);
					m_pPrepare.reset();
					return;
				}
				if(!m_vRetired.empty())
					return;
			}
			CImageInfo &Image = aImages[m_StagedTexture];
			if(Image.m_pData)
				m_StagedPack.m_aTextures[m_StagedTexture] = Graphics.LoadTextureRawMove(Image, 0, PackSprite(m_StagedTexture).m_pName);
			++m_StagedTexture;
			m_NextTextureUpload = Now + TEXTURE_UPLOAD_INTERVAL;
			if(m_StagedTexture < NUM_PACK_TEXTURES)
				return;

			if(IsStock)
			{
				m_aStockTextures = m_StagedPack.m_aTextures;
				m_StockReady = true;
			}
			else
			{
				m_StagedPack.m_LastUsed = Now;
				m_CacheBytes += m_StagedPack.m_Bytes;
				m_Cache.emplace(std::move(m_TransferHash), m_StagedPack);
			}
			m_TransferHash.clear();
		}
		m_pPrepare.reset();
		m_StagedPack = {};
		m_StagedTexture = 0;
	}

	void UpdateRemote(CGameClient &Game, int64_t Now)
	{
		if(m_pDownload && m_pDownload->Done())
		{
			if(!m_TransferHash.empty() && Status(*m_pDownload) == 200)
			{
				m_pPrepare = std::make_shared<CPrepareAtlasJob>(m_pDownload);
				Game.Engine()->AddJob(m_pPrepare);
			}
			else if(!m_TransferHash.empty())
				MarkFailed(Now);
			m_pDownload.reset();
		}
		if(m_pPrepare && m_pPrepare->Done())
			UpdateStagedPack(*Game.Graphics(), Now);

		if(!m_pDownload && !m_pPrepare && !m_UsesStockLocally && !m_StockReady && Now >= m_NextStockRetry)
		{
			m_TransferHash = STOCK_KEY;
			m_pPrepare = std::make_shared<CPrepareAtlasJob>(Game.Storage());
			Game.Engine()->AddJob(m_pPrepare);
		}
		if(m_pDownload || m_pPrepare || Now >= m_Expires || Now < m_NextRemoteScan ||
			(m_Cache.size() >= MAX_CACHE_ENTRIES && Now - OldestPack()->second.m_LastUsed < RECENT_DRAW))
			return;
		m_NextRemoteScan = Now + SCAN_INTERVAL;
		for(int Count = 0; Count < MAX_CLIENTS; ++Count)
		{
			const int Slot = m_NextSlot;
			m_NextSlot = (m_NextSlot + 1) % MAX_CLIENTS;
			const SPeer &Peer = m_aPeers[Slot];
			if(Peer.m_Hash.empty() || Peer.m_LastDraw == 0 || Now - Peer.m_LastDraw > RECENT_DRAW ||
				IsLocal(Game, Slot) || m_Cache.count(Peer.m_Hash))
				continue;
			const auto Retry = m_Retry.find(Peer.m_Hash);
			if(Retry != m_Retry.end())
			{
				if(Now < Retry->second)
					continue;
				m_Retry.erase(Retry);
			}
			m_pDownload = DownloadPack(Game, m_Endpoint, Peer.m_Hash);
			if(!m_pDownload)
				continue;
			m_TransferHash = Peer.m_Hash;
			break;
		}
	}

	void ReapInactive()
	{
		if(m_pLeave && m_pLeave->Done())
			m_pLeave.reset();
		if(!m_PresenceValid && m_pPresence && m_pPresence->Done())
			m_pPresence.reset();
		if(!m_UploadValid && m_pUpload && m_pUpload->Done())
			m_pUpload.reset();
		if(!m_LocalReadValid && m_pLocalRead && m_pLocalRead->Done())
			m_pLocalRead.reset();
		if(m_TransferHash.empty())
		{
			if(m_pDownload && m_pDownload->Done())
				m_pDownload.reset();
			if(m_pPrepare && m_pPrepare->Done())
				m_pPrepare.reset();
		}
	}

	std::shared_ptr<IHttpRequest> m_pCopyDownload;
	std::shared_ptr<CSaveGunpackJob> m_pCopySave;
	std::string m_CopyPreviousAsset;

	void UpdateCopy(CGameClient &Game)
	{
		if(m_pCopyDownload && m_pCopyDownload->Done())
		{
			if(Status(*m_pCopyDownload) == 200)
			{
				m_pCopySave = std::make_shared<CSaveGunpackJob>(Game.Storage(), m_pCopyDownload);
				Game.Engine()->AddJob(m_pCopySave);
			}
			else
				Game.Echo(Localize("Could not copy gunpack", "BestClient"));
			m_pCopyDownload.reset();
		}
		if(m_pCopySave && m_pCopySave->State() == IJob::STATE_DONE)
		{
			if(m_pCopySave->m_Name.empty())
				Game.Echo(Localize("Could not copy gunpack", "BestClient"));
			else
			{
				const bool Apply = m_CopyPreviousAsset == g_Config.m_ClAssetGame;
				if(Apply && m_pCopySave->m_Name != g_Config.m_ClAssetGame)
				{
					str_copy(g_Config.m_ClAssetGame, m_pCopySave->m_Name.c_str());
					Game.LoadGameSkin(g_Config.m_ClAssetGame);
				}
				Game.m_Menus.RefreshGameAssets();
				Game.Echo(Apply ? BcLocalize("Gunpack copied and applied") : BcLocalize("Gunpack copied to Assets"));
			}
			m_pCopySave.reset();
		}
	}
};

CSharedGunpacks::CSharedGunpacks() :
	m_pImpl(std::make_unique<CImpl>())
{
}

CSharedGunpacks::~CSharedGunpacks() = default;

void CSharedGunpacks::OnAssetLoaded(CGameClient &Game, const char *pPath, const CImageInfo *pStock)
{
	auto &Impl = *m_pImpl;
	const char *pLocalPath = pPath ? pPath : "";
	if(Impl.m_LocalPath != pLocalPath || (pPath && !Impl.m_Session.empty()))
	{
		Impl.m_LocalPath = pLocalPath;
		Impl.ResetLocal();
		Impl.m_NextPresence = 0;
	}
	Impl.m_UsesStockLocally = !pPath && pStock && Game.m_GameSkin.m_Loaded;
	if(Impl.m_UsesStockLocally)
	{
		Impl.RetireTextures(Impl.m_aStockTextures);
		Impl.m_StockReady = false;
		Impl.m_NextStockRetry = 0;
	}
}

void CSharedGunpacks::OnUpdate(CGameClient &Game)
{
	auto &Impl = *m_pImpl;
	Impl.ReapInactive();
	Impl.UpdateCopy(Game);
	if(!Impl.m_vRetired.empty())
		Impl.ReleaseTextures(*Game.Graphics(), time_get());
	if(!g_Config.m_BcSharedGunpacks || Game.Client()->State() != IClient::STATE_ONLINE)
	{
		Impl.EndScope(Game);
		return;
	}

	if(Impl.m_ConfigEndpoint != g_Config.m_BcSharedGunpacksUrl)
	{
		Impl.EndScope(Game);
		Impl.m_ConfigEndpoint = g_Config.m_BcSharedGunpacksUrl;
		Impl.m_Endpoint = NormalizeEndpoint(Impl.m_ConfigEndpoint);
	}
	if(Impl.m_Endpoint.empty())
		return;

	NETADDR Address = Game.Client()->ServerAddress();
	Address.type &= NETTYPE_IPV4 | NETTYPE_IPV6;
	if(Address.port == 0 || (Address.type != NETTYPE_IPV4 && Address.type != NETTYPE_IPV6))
	{
		Impl.EndScope(Game);
		return;
	}
	char aRoom[NETADDR_MAXSTRSIZE];
	net_addr_str(&Address, aRoom, sizeof(aRoom), true);
	if(Impl.m_Room != aRoom)
	{
		Impl.EndScope(Game);
		Impl.m_Room = aRoom;
		Impl.m_Session = NewSession();
		Impl.TrackPlayers(Game);
	}

	const int64_t Now = time_get();
	Impl.UpdateLocal(Game, Now);
	Impl.UpdatePresence(Game, Now);
	Impl.UpdateRemote(Game, Now);
}

void CSharedGunpacks::OnNewSnapshot(CGameClient &Game)
{
	if(!m_pImpl->m_Session.empty())
		m_pImpl->TrackPlayers(Game);
}

void CSharedGunpacks::OnStateChange(CGameClient &Game, int NewState)
{
	if(NewState != IClient::STATE_ONLINE)
		m_pImpl->EndScope(Game);
}

void CSharedGunpacks::OnShutdown(CGameClient &Game)
{
	if(m_pImpl->m_pCopyDownload)
		m_pImpl->m_pCopyDownload->Abort();
	m_pImpl->EndScope(Game, false);
	m_pImpl->ReapInactive();
	m_pImpl->ReleaseTextures(*Game.Graphics(), time_get(), true);
}

bool CSharedGunpacks::CanCopy(const CGameClient &Game, int ClientId) const
{
	const auto &Impl = *m_pImpl;
	return g_Config.m_BcSharedGunpacks && Game.Client()->State() == IClient::STATE_ONLINE &&
	       Impl.m_ConfigEndpoint == g_Config.m_BcSharedGunpacksUrl && time_get() < Impl.m_Expires &&
	       ClientId >= 0 && ClientId < MAX_CLIENTS && !IsLocal(Game, ClientId) && Game.m_Snap.m_apPlayerInfos[ClientId] &&
	       !Impl.m_aPeers[ClientId].m_Hash.empty() && Impl.m_aPeers[ClientId].m_Name == Game.m_aClients[ClientId].m_aName;
}

void CSharedGunpacks::Copy(CGameClient &Game, int ClientId)
{
	if(!CanCopy(Game, ClientId))
		return;
	auto &Impl = *m_pImpl;
	if(Impl.m_pCopyDownload || Impl.m_pCopySave)
		return;
	Impl.m_CopyPreviousAsset = g_Config.m_ClAssetGame;
	Impl.m_pCopyDownload = DownloadPack(Game, Impl.m_Endpoint, Impl.m_aPeers[ClientId].m_Hash);
}

IGraphics::CTextureHandle CSharedGunpacks::WeaponTexture(const CGameClient &Game, int ClientId, int Weapon, bool Ghost)
{
	auto &Impl = *m_pImpl;
	const auto Local = Game.m_GameSkin.m_aSpriteWeapons[Weapon];
	if(Ghost || !Impl.CanDrawSharedPack(Game, ClientId))
		return Local;
	return Impl.DrawnTexture(Impl.FindDrawnPack(ClientId), Weapon, Local);
}

CSharedGunpacks::SHookTextures CSharedGunpacks::HookTextures(const CGameClient &Game, int ClientId)
{
	auto &Impl = *m_pImpl;
	const SHookTextures Local = {Game.m_GameSkin.m_SpriteHookHead, Game.m_GameSkin.m_SpriteHookChain};
	if(!g_Config.m_BcSharedGunpacks || !Impl.CanDrawSharedPack(Game, ClientId))
		return Local;
	const auto *pPack = Impl.FindDrawnPack(ClientId);
	return {Impl.DrawnTexture(pPack, HOOK_HEAD_TEXTURE, Local.m_Head), Impl.DrawnTexture(pPack, HOOK_CHAIN_TEXTURE, Local.m_Chain)};
}

IGraphics::CTextureHandle CSharedGunpacks::SpectatedCursorTexture(const CGameClient &Game, int ClientId, int Weapon)
{
	auto &Impl = *m_pImpl;
	const auto Local = Game.m_GameSkin.m_aSpriteWeaponCursors[Weapon];
	if(!g_Config.m_BcSharedGunpacks || !Impl.CanDrawSharedPack(Game, ClientId))
		return Local;
	return Impl.DrawnTexture(Impl.FindDrawnPack(ClientId), FIRST_CURSOR_TEXTURE + Weapon, Local);
}
