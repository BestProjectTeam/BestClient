/* Copyright © 2026 BestProject Team */
#include "asset_catalog.h"

#include "better_preview.h"

#include <base/hash.h>
#include <base/io.h>
#include <base/secure.h>
#include <base/str.h>
#include <base/time.h>
#include <base/windows.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/http.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <generated/client_data.h>

#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <compare>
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
	constexpr char HOST[] = "https://teedata.net";
	constexpr int PAGE_SIZE = 100;
	constexpr size_t MAX_REQUEST_URL_LENGTH = 255;
	constexpr int MAX_PAGES = 25;
	constexpr int MAX_INDEX_BYTES = 1024 * 1024;
	constexpr int MAX_THUMB_BYTES = 1024 * 1024;
	constexpr int MAX_ASSET_BYTES = 8 * 1024 * 1024;
	constexpr int MAX_PREVIEWS = 72;
	constexpr int MAX_INSTALLS = 2;
	constexpr int MAX_INSTALL_QUEUE = 8;
	constexpr int64_t PREVIEW_RETRY_DELAY = 30 * time_freq();

	enum ECategory
	{
		GAME,
		EMOTICONS,
		PARTICLES,
		ENTITIES,
		NUM_CATEGORIES,
	};

	struct SCategory
	{
		const char *m_pApi;
		const char *m_pRemote;
		const char *m_pLocal;
		const char *m_pLabel;
	};

	constexpr SCategory aCategories[] = {
		{"gameskin", "gameskins", "game", "Game"},
		{"emoticon", "emoticons", "emoticons", "Emoji"},
		{"particle", "particles", "particles", "Particles"},
		{"entity", "entities", "entities", "Entities"},
	};

	struct SKey
	{
		int m_Category = 0;
		int64_t m_Id = 0;
		auto operator<=>(const SKey &) const = default;
	};

	struct SAsset
	{
		SKey m_Key;
		int64_t m_AuthorId = 0;
		std::string m_Name;
		std::string m_Author;
		std::string m_SearchName;
		std::string m_SearchAuthor;
		std::string m_FileUrl;
		std::string m_ThumbUrl;
		std::string m_Created;
		std::string m_Checksum;
		MD5_DIGEST m_Digest{};
		int64_t m_Downloads = 0;
		int m_Width = 0;
		int m_Height = 0;
		int m_Size = 0;
		bool m_Installed = false;

		std::string FileName() const
		{
			return "teedata-" + std::to_string(m_Key.m_Id) + '-' + m_Checksum.substr(0, 16);
		}

		std::string Folder() const
		{
			return std::string("assets/") + aCategories[m_Key.m_Category].m_pLocal;
		}

		std::string RelativePath() const
		{
			return Folder() + '/' + FileName() + ".png";
		}

		std::string ReceiptPath() const
		{
			return Folder() + "/." + FileName() + ".sha256";
		}
	};

	std::string DisplayString(const json_value *pString, size_t MaxBytes)
	{
		if(pString->type != json_string || pString->u.string.length > MaxBytes)
			return {};
		std::string Text;
		const char *pCur = pString->u.string.ptr;
		while(*pCur)
		{
			const char *pStart = pCur;
			const int Code = str_utf8_decode(&pCur);
			if(Code >= 0x20 && Code != 0x7F)
				Text.append(pStart, pCur - pStart);
		}
		return Text;
	}

	std::string Normalize(std::string_view Text)
	{
		std::string Result;
		bool Separator = false;
		for(const char *pCur = Text.data(); pCur != Text.data() + Text.size() && *pCur;)
		{
			const int Code = str_utf8_decode(&pCur);
			const bool AsciiWord = (Code >= 'a' && Code <= 'z') || (Code >= 'A' && Code <= 'Z') || (Code >= '0' && Code <= '9');
			if(!AsciiWord && (Code < 0x80 || str_utf8_isspace(Code) || (Code >= 0x2010 && Code <= 0x2027)))
			{
				Separator = !Result.empty();
				continue;
			}
			if(Separator)
				Result.push_back(' ');
			Separator = false;
			char aBytes[4];
			const int Length = str_utf8_encode(aBytes, str_utf8_tolower_codepoint(Code));
			Result.append(aBytes, Length);
		}
		return Result;
	}

	std::vector<std::string_view> Tokens(std::string_view Text)
	{
		std::vector<std::string_view> vTokens;
		while(!Text.empty())
		{
			const size_t End = Text.find(' ');
			vTokens.push_back(Text.substr(0, End));
			if(End == std::string_view::npos)
				break;
			Text.remove_prefix(End + 1);
		}
		return vTokens;
	}

	bool CloseToken(std::string_view A, std::string_view B)
	{
		if(A.size() < 4 || A.size() > B.size() + 1 || B.size() > A.size() + 1)
			return false;
		if(A.size() > B.size())
			std::swap(A, B);
		while(!A.empty() && A.front() == B.front())
		{
			A.remove_prefix(1);
			B.remove_prefix(1);
		}
		if(A.empty())
			return true;
		if(A.size() < B.size())
			return A == B.substr(1);
		return A.substr(1) == B.substr(1) ||
		       (A.size() > 1 && A[0] == B[1] && A[1] == B[0] && A.substr(2) == B.substr(2));
	}

	int Score(const SAsset &Asset, std::string_view Query, const std::vector<std::string_view> &vQuery)
	{
		if(Query.empty())
			return 0;
		const std::string_view Name = Asset.m_SearchName;
		const std::string_view Author = Asset.m_SearchAuthor;
		if(Name == Query)
			return 10000;
		if(Author == Query)
			return 9500;
		if(Name.starts_with(Query))
			return 9000;
		if(Author.starts_with(Query))
			return 8500;
		if(Name.find(Query) != std::string_view::npos)
			return 8000;
		if(Author.find(Query) != std::string_view::npos)
			return 7500;
		const auto vName = Tokens(Name);
		const auto vAuthor = Tokens(Author);
		int Total = 0;
		for(std::string_view Token : vQuery)
		{
			int Best = 0;
			for(std::string_view Part : vName)
				Best = std::max(Best, Part == Token ? 90 : Part.starts_with(Token)            ? 75 :
								   Part.find(Token) != std::string_view::npos ? 55 :
								   CloseToken(Token, Part)                    ? 15 :
														0);
			for(std::string_view Part : vAuthor)
				Best = std::max(Best, Part == Token ? 85 : Part.starts_with(Token)            ? 70 :
								   Part.find(Token) != std::string_view::npos ? 50 :
								   CloseToken(Token, Part)                    ? 10 :
														0);
			if(!Best)
				return -1;
			Total += Best;
		}
		return Total;
	}

	std::string AssetUrl(std::string_view Path, int Category)
	{
		const std::string Prefix = std::string("/") + aCategories[Category].m_pRemote + '/';
		if(Path.size() > 560 || !Path.starts_with(Prefix) || !Path.ends_with(".png"))
			return {};
		std::string_view Remaining = Path.substr(1);
		std::string Url = std::string(HOST) + "/databasev2";
		while(!Remaining.empty())
		{
			const size_t Slash = Remaining.find('/');
			const std::string_view Segment = Remaining.substr(0, Slash);
			if(Segment.empty() || Segment == "." || Segment == "..")
				return {};
			std::string Encoded;
			for(unsigned char C : Segment)
			{
				if(C <= 0x20 && C != ' ')
					return {};
				if(C == 0x7F || C == '\\' || C == '%' || C == '?' || C == '#')
					return {};
				if((C >= '0' && C <= '9') || (C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') || C == '-' || C == '_' || C == '.' || C == '~')
					Encoded.push_back(C);
				else
				{
					constexpr char aHex[] = "0123456789ABCDEF";
					Encoded.push_back('%');
					Encoded.push_back(aHex[C >> 4]);
					Encoded.push_back(aHex[C & 0x0F]);
				}
			}
			Url += '/' + Encoded;
			if(Slash == std::string_view::npos)
				break;
			Remaining.remove_prefix(Slash + 1);
		}
		return Url.size() <= MAX_REQUEST_URL_LENGTH ? Url : std::string();
	}

	std::shared_ptr<IHttpRequest> Request(IHttp &Http, const char *pUrl, int MaxBytes, HTTPLOG Log = HTTPLOG::NONE)
	{
		auto pGet = HttpGet(pUrl);
		pGet->Timeout(CTimeout{3500, 15000, 500, 5});
		pGet->MaxResponseSize(MaxBytes);
		pGet->LogProgress(Log);
		pGet->AllowHttp(false);
		pGet->FollowRedirects(false);
		std::shared_ptr<IHttpRequest> pRequest(std::move(pGet));
		Http.Run(pRequest);
		return pRequest;
	}

	bool HttpOk(const IHttpRequest &Request)
	{
		return Request.State() == EHttpState::DONE && Request.StatusCode() == 200;
	}

	bool FileMatches(IStorage &Storage, const SAsset &Asset, const SHA256_DIGEST &Digest)
	{
		IOHANDLE File = Storage.OpenFile(Asset.RelativePath().c_str(), IOFLAG_READ, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const int64_t Size = io_length(File);
		bool Same = Size > 0 && Size <= MAX_ASSET_BYTES;
		if(Same)
		{
			std::vector<uint8_t> vBytes(Size);
			Same = io_read(File, vBytes.data(), vBytes.size()) == vBytes.size() && sha256(vBytes.data(), vBytes.size()) == Digest;
		}
		io_close(File);
		return Same;
	}

	bool ReadReceipt(IStorage &Storage, const SAsset &Asset, SHA256_DIGEST &Digest)
	{
		IOHANDLE File = Storage.OpenFile(Asset.ReceiptPath().c_str(), IOFLAG_READ, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		char aDigest[SHA256_MAXSTRSIZE] = {};
		const bool Complete = io_length(File) == SHA256_MAXSTRSIZE - 1 && io_read(File, aDigest, SHA256_MAXSTRSIZE - 1) == SHA256_MAXSTRSIZE - 1;
		io_close(File);
		return Complete && sha256_from_str(&Digest, aDigest) == 0;
	}

	bool CheckInstalled(IStorage &Storage, const SAsset &Asset)
	{
		SHA256_DIGEST Digest;
		return ReadReceipt(Storage, Asset, Digest) && FileMatches(Storage, Asset, Digest);
	}

	class CCheckInstalledJob : public IJob
	{
		IStorage &m_Storage;

		void Run() override
		{
			m_Valid = CheckInstalled(m_Storage, m_Asset);
		}

	public:
		const SAsset m_Asset;
		bool m_Valid = false;

		CCheckInstalledJob(IStorage &Storage, const SAsset &Asset) :
			m_Storage(Storage),
			m_Asset(Asset)
		{
			Abortable(true);
		}
	};

	bool ShallowJson(const uint8_t *pData, size_t Size)
	{
		int Depth = 0;
		bool Quoted = false;
		for(size_t i = 0; i < Size; ++i)
		{
			const char C = pData[i];
			if(Quoted && C == '\\')
				++i;
			else if(C == '"')
				Quoted = !Quoted;
			else if(!Quoted && (C == '[' || C == '{') && ++Depth > 16)
				return false;
			else if(!Quoted && (C == ']' || C == '}') && --Depth < 0)
				return false;
		}
		return !Quoted && Depth == 0;
	}

	int64_t JsonInt(const json_value *pNode, int64_t Fallback = 0)
	{
		return pNode->type == json_integer ? pNode->u.integer : Fallback;
	}

	std::string_view JsonString(const json_value *pNode)
	{
		return pNode->type == json_string ? std::string_view(pNode->u.string.ptr, pNode->u.string.length) : std::string_view();
	}

	class CIndexJob : public IJob
	{
		IStorage &m_Storage;
		int m_Category;
		std::shared_ptr<IHttpRequest> m_pRequest;

		void Run() override
		{
			unsigned char *pData;
			size_t Size;
			m_pRequest->Result(&pData, &Size);
			if(Size == 0 || !ShallowJson(pData, Size))
				return;
			json_settings Settings{};
			Settings.max_memory = 8 * 1024 * 1024;
			char aError[json_error_max];
			std::unique_ptr<json_value, decltype(&json_value_free)> pJson(JsonParseEx(&Settings, reinterpret_cast<const char *>(pData), Size, aError), json_value_free);
			if(!pJson || pJson->type != json_object)
				return;
			const json_value *pResult = json_object_get(pJson.get(), "result");
			const json_value *pItems = json_object_get(pResult, "items");
			const int64_t Total = JsonInt(json_object_get(pResult, "totalCount"), -1);
			if(pItems->type != json_array || json_array_length(pItems) > PAGE_SIZE || Total < 0)
				return;
			m_Total = Total;
			m_Count = json_array_length(pItems);
			for(int i = 0; i < m_Count; ++i)
			{
				const json_value *pItem = json_array_get(pItems, i);
				if(JsonString(json_object_get(pItem, "status")) != "accepted")
					continue;
				SAsset Asset;
				Asset.m_Key = {m_Category, JsonInt(json_object_get(pItem, "id"))};
				Asset.m_Name = DisplayString(json_object_get(pItem, "name"), 180);
				const json_value *pAuthor = json_object_get(pItem, "author");
				Asset.m_AuthorId = JsonInt(json_object_get(pAuthor, "id"));
				Asset.m_Author = DisplayString(json_object_get(pAuthor, "name"), 120);
				Asset.m_Created = DisplayString(json_object_get(pItem, "created_at"), 40);
				Asset.m_Downloads = JsonInt(json_object_get(json_object_get(pItem, "_count"), "downloads"));
				const auto File = JsonString(json_object_get(pItem, "file_path"));
				Asset.m_FileUrl = AssetUrl(File, m_Category);
				Asset.m_ThumbUrl = AssetUrl(JsonString(json_object_get(pItem, "thumbnail_path")), m_Category);
				const auto Checksum = JsonString(json_object_get(pItem, "checksum"));
				const int64_t Bytes = JsonInt(json_object_get(pItem, "size"));
				const int64_t Width = JsonInt(json_object_get(pItem, "width"));
				const int64_t Height = JsonInt(json_object_get(pItem, "height"));
				if(Asset.m_Key.m_Id <= 0 || Asset.m_Name.empty() || Asset.m_FileUrl.empty() ||
					Checksum.size() != MD5_MAXSTRSIZE - 1 ||
					!std::all_of(Checksum.begin(), Checksum.end(), [](char C) { return (C >= '0' && C <= '9') || (C >= 'a' && C <= 'f'); }) ||
					Bytes <= 0 || Bytes > MAX_ASSET_BYTES || Width <= 0 || Width > 4096 || Height <= 0 || Height > 4096 || Width * Height > 8 * 1024 * 1024)
					continue;
				Asset.m_Checksum = Checksum;
				if(md5_from_str(&Asset.m_Digest, Asset.m_Checksum.c_str()) != 0)
					continue;
				Asset.m_Size = Bytes;
				Asset.m_Width = Width;
				Asset.m_Height = Height;
				Asset.m_SearchName = Normalize(Asset.m_Name);
				Asset.m_SearchAuthor = Normalize(Asset.m_Author);
				Asset.m_Installed = CheckInstalled(m_Storage, Asset);
				m_vAssets.push_back(std::move(Asset));
			}
		}

	public:
		CIndexJob(IStorage &Storage, int Category, std::shared_ptr<IHttpRequest> pRequest) :
			m_Storage(Storage),
			m_Category(Category),
			m_pRequest(std::move(pRequest))
		{
			Abortable(true);
		}
		int64_t m_Total = -1;
		int m_Count = 0;
		std::vector<SAsset> m_vAssets;
	};

	uint32_t ReadU32(const uint8_t *pData)
	{
		return (uint32_t(pData[0]) << 24) | (uint32_t(pData[1]) << 16) | (uint32_t(pData[2]) << 8) | pData[3];
	}

	bool CheckSpriteLayout(const SAsset &Asset, const CImageInfo &Image)
	{
		if(Image.m_Width != static_cast<unsigned>(Asset.m_Width) || Image.m_Height != static_cast<unsigned>(Asset.m_Height) || Image.m_Format != CImageInfo::FORMAT_RGBA)
			return false;
		if(Asset.m_Key.m_Category == ENTITIES)
			return Image.m_Width % 16 == 0 && Image.m_Height % 16 == 0;
		const int Sprite = Asset.m_Key.m_Category == GAME      ? SPRITE_HEALTH_FULL :
				   Asset.m_Key.m_Category == EMOTICONS ? SPRITE_OOP :
									 SPRITE_PART_SLICE;
		const auto &Set = *g_pData->m_aSprites[Sprite].m_pSet;
		return Image.m_Width % Set.m_Gridx == 0 && Image.m_Height % Set.m_Gridy == 0;
	}

	bool DecodePng(const uint8_t *pData, size_t Size, CImageInfo &Image, std::vector<uint8_t> *pFiltered = nullptr)
	{
		constexpr uint8_t aSignature[] = {137, 80, 78, 71, 13, 10, 26, 10};
		if(Size < 45 || Size > MAX_ASSET_BYTES || std::memcmp(pData, aSignature, sizeof(aSignature)) != 0 ||
			ReadU32(pData + 8) != 13 || std::memcmp(pData + 12, "IHDR", 4) != 0)
			return false;
		const uint32_t Width = ReadU32(pData + 16);
		const uint32_t Height = ReadU32(pData + 20);
		if(Width == 0 || Width > 4096 || Height == 0 || Height > 4096 || uint64_t(Width) * Height > 8 * 1024 * 1024)
			return false;
		std::vector<uint8_t> vFiltered(pData, pData + 33);
		bool HasEnd = false;
		bool HasData = false;
		for(size_t Offset = 33; Size - Offset >= 12;)
		{
			const size_t Count = ReadU32(pData + Offset);
			if(Count > Size - Offset - 12)
				return false;
			const std::string_view Type(reinterpret_cast<const char *>(pData + Offset + 4), 4);
			const size_t Next = Offset + Count + 12;
			if(Type == "IDAT")
				HasData = true;
			if(Type == "IEND")
			{
				if(Count != 0 || Next != Size || ReadU32(pData + Offset + 8) != 0xae426082)
					return false;
				HasEnd = true;
			}
			if(Type == "IDAT" || Type == "PLTE" || Type == "IEND" || Type == "tRNS")
				vFiltered.insert(vFiltered.end(), pData + Offset, pData + Next);
			else if((Type[0] & 32) == 0)
				return false;
			Offset = Next;
		}
		if(!HasEnd || !HasData)
			return false;
		CByteBufferReader Reader(vFiltered.data(), vFiltered.size());
		int Incompatible = 0;
		if(!CImageLoader::LoadPng(Reader, "TeeData asset", Image, Incompatible))
			return false;
		if(pFiltered)
			*pFiltered = std::move(vFiltered);
		return true;
	}

	enum class EInstall
	{
		NONE,
		QUEUED,
		DOWNLOADING,
		VALIDATING,
		INSTALLED,
		CANCELLED,
		FAILED,
		INVALID,
		CONFLICT,
	};

	bool PublishFile(IStorage &Storage, const std::string &Folder, const std::string &RelPath, const void *pBytes, size_t Size, const std::atomic<bool> &Cancelled)
	{
		char aToken[25];
		secure_random_password(aToken, sizeof(aToken), 24);
		const std::string Temp = Folder + "/.teedata-" + aToken + ".tmp";
		char aTemp[IO_MAX_PATH_LENGTH], aDest[IO_MAX_PATH_LENGTH];
		Storage.GetCompletePath(IStorage::TYPE_SAVE, Temp.c_str(), aTemp, sizeof(aTemp));
		Storage.GetCompletePath(IStorage::TYPE_SAVE, RelPath.c_str(), aDest, sizeof(aDest));
#if defined(CONF_FAMILY_WINDOWS)
		IOHANDLE File = _wfopen(windows_utf8_to_wide(aTemp).c_str(), L"wbx");
#else
		IOHANDLE File = std::fopen(aTemp, "wbx");
#endif
		if(!File)
			return false;
		const bool Written = io_write(File, pBytes, Size) == Size && io_sync(File) == 0;
		const bool Closed = io_close(File) == 0;
		bool Published = false;
		if(Written && Closed && !Cancelled)
		{
#if defined(CONF_FAMILY_WINDOWS)
			if(MoveFileW(windows_utf8_to_wide(aTemp).c_str(), windows_utf8_to_wide(aDest).c_str()))
				return true;
#else
			Published = link(aTemp, aDest) == 0;
#endif
		}
		Storage.RemoveFile(Temp.c_str(), IStorage::TYPE_SAVE);
		return Published;
	}

	EInstall SaveAsset(IStorage &Storage, const SAsset &Asset, const std::vector<uint8_t> &vPng, const std::atomic<bool> &Cancelled)
	{
		if(Cancelled)
			return EInstall::CANCELLED;
		const std::string Folder = Asset.Folder();
		const std::string RelPath = Asset.RelativePath();
		const std::string ReceiptPath = Asset.ReceiptPath();
		if(Storage.FolderExists((Folder + '/' + Asset.FileName()).c_str(), IStorage::TYPE_ALL))
			return EInstall::CONFLICT;
		const SHA256_DIGEST Digest = sha256(vPng.data(), vPng.size());
		const bool HasReceipt = Storage.FileExists(ReceiptPath.c_str(), IStorage::TYPE_SAVE);
		const bool HasAsset = Storage.FileExists(RelPath.c_str(), IStorage::TYPE_ALL);
		SHA256_DIGEST StoredDigest;
		if((HasReceipt && (!ReadReceipt(Storage, Asset, StoredDigest) || StoredDigest != Digest)) ||
			(HasAsset && !FileMatches(Storage, Asset, Digest)))
			return EInstall::CONFLICT;
		if(!Storage.CreateFolder("assets", IStorage::TYPE_SAVE) || !Storage.CreateFolder(Folder.c_str(), IStorage::TYPE_SAVE))
			return EInstall::FAILED;
		bool WroteReceipt = false;
		if(!HasReceipt)
		{
			char aDigest[SHA256_MAXSTRSIZE];
			sha256_str(Digest, aDigest, sizeof(aDigest));
			WroteReceipt = PublishFile(Storage, Folder, ReceiptPath, aDigest, sizeof(aDigest) - 1, Cancelled);
			if(!WroteReceipt && (!ReadReceipt(Storage, Asset, StoredDigest) || StoredDigest != Digest))
			{
				if(Cancelled)
					return EInstall::CANCELLED;
				return Storage.FileExists(ReceiptPath.c_str(), IStorage::TYPE_SAVE) ? EInstall::CONFLICT : EInstall::FAILED;
			}
		}
		if(HasAsset || PublishFile(Storage, Folder, RelPath, vPng.data(), vPng.size(), Cancelled) || FileMatches(Storage, Asset, Digest))
			return EInstall::INSTALLED;
		if(Cancelled)
			return EInstall::CANCELLED;
		return Storage.FileExists(RelPath.c_str(), IStorage::TYPE_ALL) ? EInstall::CONFLICT : EInstall::FAILED;
	}

	class CImageJob : public IJob
	{
		IStorage &m_Storage;
		const SAsset m_Asset;
		std::shared_ptr<IHttpRequest> m_pRequest;
		const bool m_Install;
		const bool m_Detail;

		void Run() override
		{
			if(m_Cancelled)
				return;
			unsigned char *pData;
			size_t Size;
			m_pRequest->Result(&pData, &Size);
			if(m_Install && (Size != static_cast<size_t>(m_Asset.m_Size) || md5(pData, Size) != m_Asset.m_Digest))
				return;
			CImageInfo Image;
			std::vector<uint8_t> vFiltered;
			if(!DecodePng(pData, Size, Image, m_Install ? &vFiltered : nullptr))
				return;
			if(m_Install)
			{
				if(CheckSpriteLayout(m_Asset, Image))
					m_Result = SaveAsset(m_Storage, m_Asset, vFiltered, m_Cancelled);
			}
			else
			{
				if(m_Detail && (Size != static_cast<size_t>(m_Asset.m_Size) || md5(pData, Size) != m_Asset.m_Digest || !CheckSpriteLayout(m_Asset, Image)))
					return;
				ConvertToRgba(Image);
				const size_t MaxDimension = m_Detail ? 768 : 256;
				const size_t Longest = std::max(Image.m_Width, Image.m_Height);
				if(Longest > MaxDimension)
					ResizeImage(Image, std::max<size_t>(1, Image.m_Width * MaxDimension / Longest), std::max<size_t>(1, Image.m_Height * MaxDimension / Longest));
				m_Image = std::move(Image);
			}
		}

	public:
		CImageJob(IStorage &Storage, const SAsset &Asset, std::shared_ptr<IHttpRequest> pRequest, bool Install, bool Detail) :
			m_Storage(Storage),
			m_Asset(Asset),
			m_pRequest(std::move(pRequest)),
			m_Install(Install),
			m_Detail(Detail)
		{
			Abortable(true);
		}

		bool Abort() override
		{
			m_Cancelled = true;
			return IJob::Abort();
		}

		std::atomic<bool> m_Cancelled{false};
		EInstall m_Result = EInstall::INVALID;
		CImageInfo m_Image;
	};
}

class CAssetCatalog::CImpl
{
	enum ESort
	{
		RELEVANCE,
		NEWEST,
		POPULAR,
		NAME,
	};

	struct SView
	{
		CLineInputBuffered<120> m_Search;
		CListBox m_List;
		CScrollRegion m_SortScroll;
		CScrollRegion m_InstalledScroll;
		CUi::SDropDownState m_SortState;
		CUi::SDropDownState m_InstalledState;
		CButtonContainer m_ClearAuthor;
		int m_Sort = RELEVANCE;
		int m_InstalledFilter = 0;
		int64_t m_AuthorId = 0;
		std::string m_AuthorName;
		int m_Version = -1;
		SKey m_Selected;
		std::vector<const SAsset *> m_vMatches;

		SView()
		{
			m_SortState.m_SelectionPopupContext.m_pScrollRegion = &m_SortScroll;
			m_InstalledState.m_SelectionPopupContext.m_pScrollRegion = &m_InstalledScroll;
		}
	};

	struct SInstall
	{
		SAsset m_Asset;
		EInstall m_State = EInstall::NONE;
		int m_InstalledInCycle = -1;
		std::shared_ptr<IHttpRequest> m_pRequest;
		std::shared_ptr<CImageJob> m_pJob;
	};

	struct SPreviewKey
	{
		SKey m_Key;
		bool m_Detail = false;
		auto operator<=>(const SPreviewKey &) const = default;
	};

	struct SPreview
	{
		std::string m_Url;
		std::string m_Checksum;
		IGraphics::CTextureHandle m_Texture;
		size_t m_Width = 0;
		size_t m_Height = 0;
		size_t m_Charge = 0;
		int64_t m_LastSeen = 0;
		int64_t m_ExpireFailure = 0;
	};

	std::array<std::map<int64_t, SAsset>, NUM_CATEGORIES> m_aAssets;
	std::array<SView, NUM_CATEGORIES> m_aViews;
	std::array<CButtonContainer, NUM_CATEGORIES> m_aCategoryButtons;
	CButtonContainer m_RefreshButton;
	CButtonContainer m_InstallActionButton;
	CButtonContainer m_ApplyButton;
	int m_Tab = ENTITIES;
	int m_IndexVersion = 0;
	bool m_Started = false;
	std::array<bool, NUM_CATEGORIES> m_aIndexPending{};
	std::array<bool, NUM_CATEGORIES> m_aIndexAttempted{};
	std::array<bool, NUM_CATEGORIES> m_aIndexPartial{};
	int m_IndexCategory = -1;
	int m_IndexPage = 1;
	int m_IndexCycle = 0;
	std::map<int64_t, SAsset> m_Staged;
	std::shared_ptr<IHttpRequest> m_pIndexRequest;
	std::shared_ptr<CIndexJob> m_pIndexJob;

	std::map<SKey, SInstall> m_Installs;
	std::vector<SKey> m_vInstallQueue;
	std::shared_ptr<CCheckInstalledJob> m_pApplyJob;
	std::string m_PreviousSelection;

	int64_t m_LastRender = -time_freq();
	std::vector<SPreviewKey> m_vWanted;
	std::map<SPreviewKey, SPreview> m_Previews;
	SPreviewKey m_ActivePreview;
	SAsset m_ActivePreviewAsset;
	std::shared_ptr<IHttpRequest> m_pPreviewRequest;
	std::shared_ptr<CImageJob> m_pPreviewJob;
	size_t m_PreviewBytes = 0;

	SAsset *Find(SKey Key)
	{
		auto &Category = m_aAssets[Key.m_Category];
		const auto It = Category.find(Key.m_Id);
		return It == Category.end() ? nullptr : &It->second;
	}

	void RequestIndex(int Category, bool Force = false)
	{
		m_Started = true;
		if(Category != m_IndexCategory && (Force || !m_aIndexAttempted[Category]))
			m_aIndexPending[Category] = true;
	}

	void FinishCategory(bool Complete)
	{
		auto &Assets = m_aAssets[m_IndexCategory];
		if(Complete || !m_Staged.empty())
		{
			for(auto &[Id, Asset] : m_Staged)
			{
				const auto Install = m_Installs.find(Asset.m_Key);
				if(Install != m_Installs.end() && Install->second.m_State == EInstall::INSTALLED && Install->second.m_InstalledInCycle == m_IndexCycle && Install->second.m_Asset.m_Checksum == Asset.m_Checksum)
					Asset.m_Installed = true;
			}
			if(Complete)
				Assets = std::move(m_Staged);
			else
				for(auto &[Id, Asset] : m_Staged)
					Assets.insert_or_assign(Id, std::move(Asset));
			++m_IndexVersion;
		}
		m_Staged.clear();
		m_aIndexPartial[m_IndexCategory] = !Complete;
		m_IndexPage = 1;
		m_IndexCategory = -1;
	}

	void UpdateIndex(CGameClient &Game)
	{
		if(m_IndexCategory == -1)
		{
			if(m_aIndexPending[m_Tab])
				m_IndexCategory = m_Tab;
			else
			{
				const auto Pending = std::find(m_aIndexPending.begin(), m_aIndexPending.end(), true);
				if(Pending == m_aIndexPending.end())
					return;
				m_IndexCategory = Pending - m_aIndexPending.begin();
			}
			m_aIndexPending[m_IndexCategory] = false;
			m_aIndexAttempted[m_IndexCategory] = true;
			++m_IndexCycle;
		}
		if(m_pIndexRequest && m_pIndexRequest->Done())
		{
			if(HttpOk(*m_pIndexRequest))
			{
				m_pIndexJob = std::make_shared<CIndexJob>(*Game.Storage(), m_IndexCategory, m_pIndexRequest);
				Game.Engine()->AddJob(m_pIndexJob);
			}
			else
				FinishCategory(false);
			m_pIndexRequest.reset();
		}
		if(m_pIndexJob && m_pIndexJob->Done())
		{
			if(m_pIndexJob->State() != IJob::STATE_DONE || m_pIndexJob->m_Total < 0)
				FinishCategory(false);
			else
			{
				for(auto &Asset : m_pIndexJob->m_vAssets)
					m_Staged.insert_or_assign(Asset.m_Key.m_Id, std::move(Asset));
				if((m_IndexPage - 1) * PAGE_SIZE + m_pIndexJob->m_Count >= m_pIndexJob->m_Total)
					FinishCategory(true);
				else if(m_pIndexJob->m_Count < PAGE_SIZE || m_IndexPage == MAX_PAGES)
					FinishCategory(false);
				else
					++m_IndexPage;
			}
			m_pIndexJob.reset();
		}
		if(m_IndexCategory >= 0 && !m_pIndexRequest && !m_pIndexJob)
		{
			char aUrl[256];
			str_format(aUrl, sizeof(aUrl), "%s/api/%s/read?page=%d&limit=%d&sort=name&status=accepted", HOST, aCategories[m_IndexCategory].m_pApi, m_IndexPage, PAGE_SIZE);
			m_pIndexRequest = Request(*Game.Http(), aUrl, MAX_INDEX_BYTES, HTTPLOG::FAILURE);
		}
	}

	void QueueInstall(const SAsset &Asset)
	{
		auto &Install = m_Installs[Asset.m_Key];
		if(Asset.m_Installed || m_vInstallQueue.size() >= MAX_INSTALL_QUEUE || Install.m_State == EInstall::QUEUED || Install.m_pRequest || Install.m_pJob)
			return;
		Install.m_Asset = Asset;
		Install.m_State = EInstall::QUEUED;
		m_vInstallQueue.push_back(Asset.m_Key);
	}

	void Cancel(SInstall &Install)
	{
		std::erase(m_vInstallQueue, Install.m_Asset.m_Key);
		if(Install.m_pRequest)
			Install.m_pRequest->Abort();
		if(Install.m_pJob)
			Install.m_pJob->m_Cancelled = true;
		Install.m_State = EInstall::CANCELLED;
	}

	void UpdateInstalls(CMenus &Menus, CGameClient &Game)
	{
		int Active = 0;
		for(auto &[Key, Install] : m_Installs)
		{
			if(Install.m_pRequest && Install.m_pRequest->Done())
			{
				if(Install.m_State == EInstall::DOWNLOADING)
				{
					if(HttpOk(*Install.m_pRequest))
					{
						Install.m_pJob = std::make_shared<CImageJob>(*Game.Storage(), Install.m_Asset, Install.m_pRequest, true, false);
						Game.Engine()->AddJob(Install.m_pJob);
						Install.m_State = EInstall::VALIDATING;
					}
					else
						Install.m_State = EInstall::FAILED;
				}
				Install.m_pRequest.reset();
			}
			if(Install.m_pJob && Install.m_pJob->Done())
			{
				const bool Finished = Install.m_pJob->State() == IJob::STATE_DONE;
				if(Install.m_State != EInstall::CANCELLED || (Finished && Install.m_pJob->m_Result == EInstall::INSTALLED))
					Install.m_State = Finished ? Install.m_pJob->m_Result : EInstall::FAILED;
				Install.m_pJob.reset();
				if(Install.m_State == EInstall::INSTALLED)
				{
					Install.m_InstalledInCycle = Key.m_Category == m_IndexCategory ? m_IndexCycle : -1;
					SAsset *pAsset = Find(Key);
					if(pAsset && pAsset->m_Checksum == Install.m_Asset.m_Checksum)
					{
						pAsset->m_Installed = true;
						++m_IndexVersion;
					}
					Menus.RefreshCatalogAssetList(aCategories[Key.m_Category].m_pLocal);
				}
			}
			Active += Install.m_pRequest || Install.m_pJob;
		}
		while(Active < MAX_INSTALLS && !m_vInstallQueue.empty())
		{
			auto &Install = m_Installs.at(m_vInstallQueue.front());
			m_vInstallQueue.erase(m_vInstallQueue.begin());
			Install.m_State = EInstall::DOWNLOADING;
			Install.m_pRequest = Request(*Game.Http(), Install.m_Asset.m_FileUrl.c_str(), MAX_ASSET_BYTES);
			++Active;
		}
	}

	static const std::string &PreviewUrl(const SAsset &Asset, bool Detail)
	{
		return Detail ? Asset.m_FileUrl : Asset.m_ThumbUrl;
	}

	void RetirePreview(IGraphics &Graphics, const SPreviewKey &Key)
	{
		auto It = m_Previews.find(Key);
		if(It == m_Previews.end())
			return;
		if(It->second.m_Texture.IsValid() && !It->second.m_Texture.IsNullTexture())
			Graphics.UnloadTexture(&It->second.m_Texture);
		m_PreviewBytes -= It->second.m_Charge;
		m_Previews.erase(It);
	}

	bool IsPreviewWanted(int64_t Now)
	{
		const auto *pAsset = Find(m_ActivePreview.m_Key);
		return pAsset && pAsset->m_Checksum == m_ActivePreviewAsset.m_Checksum &&
		       PreviewUrl(*pAsset, m_ActivePreview.m_Detail) == PreviewUrl(m_ActivePreviewAsset, m_ActivePreview.m_Detail) &&
		       Now - m_LastRender < time_freq() / 4 &&
		       std::find(m_vWanted.begin(), m_vWanted.end(), m_ActivePreview) != m_vWanted.end();
	}

	void SavePreview(IGraphics &Graphics, CImageInfo *pImage, int64_t Now)
	{
		constexpr size_t MAX_TEXTURE_BYTES = 24 * 1024 * 1024;
		const size_t Charge = pImage ? pImage->DataSize() * 2 : 0;
		RetirePreview(Graphics, m_ActivePreview);
		while(!m_Previews.empty() && (m_Previews.size() >= MAX_PREVIEWS || m_PreviewBytes + Charge > MAX_TEXTURE_BYTES))
		{
			const auto Oldest = std::min_element(m_Previews.begin(), m_Previews.end(), [](const auto &A, const auto &B) {
				return A.second.m_LastSeen < B.second.m_LastSeen;
			});
			RetirePreview(Graphics, Oldest->first);
		}
		auto &Preview = m_Previews[m_ActivePreview];
		Preview.m_Url = PreviewUrl(m_ActivePreviewAsset, m_ActivePreview.m_Detail);
		Preview.m_Checksum = m_ActivePreviewAsset.m_Checksum;
		Preview.m_LastSeen = Now;
		Preview.m_ExpireFailure = Now + PREVIEW_RETRY_DELAY;
		if(pImage)
		{
			Preview.m_Width = pImage->m_Width;
			Preview.m_Height = pImage->m_Height;
			Preview.m_Texture = Graphics.LoadTextureRawMove(*pImage, 0, "TeeData preview");
			Preview.m_Charge = Charge;
			m_PreviewBytes += Charge;
		}
	}

	void UpdatePreviews(CGameClient &Game, int64_t Now)
	{
		if(m_pPreviewRequest && !m_pPreviewRequest->Done() && !m_pPreviewRequest->IsAbortRequested() && !IsPreviewWanted(Now))
			m_pPreviewRequest->Abort();
		if(m_pPreviewRequest && m_pPreviewRequest->Done())
		{
			if(IsPreviewWanted(Now))
			{
				if(HttpOk(*m_pPreviewRequest))
				{
					m_pPreviewJob = std::make_shared<CImageJob>(*Game.Storage(), m_ActivePreviewAsset, m_pPreviewRequest, false, m_ActivePreview.m_Detail);
					Game.Engine()->AddJob(m_pPreviewJob);
				}
				else if(m_pPreviewRequest->State() != EHttpState::ABORTED && !m_pPreviewRequest->IsAbortRequested())
					SavePreview(*Game.Graphics(), nullptr, Now);
			}
			m_pPreviewRequest.reset();
		}
		if(m_pPreviewJob && m_pPreviewJob->Done())
		{
			if(IsPreviewWanted(Now))
			{
				auto *pImage = m_pPreviewJob->State() == IJob::STATE_DONE && m_pPreviewJob->m_Image.m_pData ? &m_pPreviewJob->m_Image : nullptr;
				SavePreview(*Game.Graphics(), pImage, Now);
			}
			m_pPreviewJob.reset();
		}
		if(m_pPreviewJob || m_pPreviewRequest || Now - m_LastRender >= time_freq() / 4)
			return;
		for(const SPreviewKey &Wanted : m_vWanted)
		{
			const auto *pAsset = Find(Wanted.m_Key);
			if(!pAsset)
				continue;
			const auto &Url = PreviewUrl(*pAsset, Wanted.m_Detail);
			const auto It = m_Previews.find(Wanted);
			if(Url.empty() || (It != m_Previews.end() && It->second.m_Url == Url && It->second.m_Checksum == pAsset->m_Checksum &&
						  ((It->second.m_Texture.IsValid() && !It->second.m_Texture.IsNullTexture()) || Now < It->second.m_ExpireFailure)))
				continue;
			m_ActivePreview = Wanted;
			m_ActivePreviewAsset = *pAsset;
			m_pPreviewRequest = Request(*Game.Http(), Url.c_str(), Wanted.m_Detail ? MAX_ASSET_BYTES : MAX_THUMB_BYTES);
			break;
		}
	}

	void Rebuild(SView &State)
	{
		const std::string Query = Normalize(State.m_Search.GetString());
		const auto vQuery = Tokens(Query);
		std::vector<std::pair<const SAsset *, int>> vRanked;
		for(const auto &[Id, Asset] : m_aAssets[m_Tab])
		{
			if((State.m_InstalledFilter == 1 && !Asset.m_Installed) || (State.m_InstalledFilter == 2 && Asset.m_Installed) || (State.m_AuthorId && State.m_AuthorId != Asset.m_AuthorId))
				continue;
			const int Rank = Score(Asset, Query, vQuery);
			if(Rank >= 0)
				vRanked.emplace_back(&Asset, Rank);
		}
		std::sort(vRanked.begin(), vRanked.end(), [&](const auto &A, const auto &B) {
			if(State.m_Sort == RELEVANCE && A.second != B.second)
				return A.second > B.second;
			if(State.m_Sort == NEWEST && A.first->m_Created != B.first->m_Created)
				return A.first->m_Created > B.first->m_Created;
			if(State.m_Sort == POPULAR && A.first->m_Downloads != B.first->m_Downloads)
				return A.first->m_Downloads > B.first->m_Downloads;
			if(A.first->m_SearchName != B.first->m_SearchName)
				return A.first->m_SearchName < B.first->m_SearchName;
			return A.first->m_Key < B.first->m_Key;
		});
		State.m_vMatches.clear();
		for(const auto &Entry : vRanked)
			State.m_vMatches.push_back(Entry.first);
		State.m_Version = m_IndexVersion;
	}

	const SPreview *Preview(const SAsset &Asset, bool Detail, int64_t Now)
	{
		const SPreviewKey Key{Asset.m_Key, Detail};
		m_vWanted.push_back(Key);
		const auto It = m_Previews.find(Key);
		if(It == m_Previews.end() || It->second.m_Url != PreviewUrl(Asset, Detail) || It->second.m_Checksum != Asset.m_Checksum || !It->second.m_Texture.IsValid() || It->second.m_Texture.IsNullTexture())
			return nullptr;
		It->second.m_LastSeen = Now;
		return &It->second;
	}

	void DrawTexture(IGraphics &Graphics, const SPreview &Preview, CUIRect Rect)
	{
		const float Scale = std::min(Rect.w / Preview.m_Width, Rect.h / Preview.m_Height);
		const float Width = Preview.m_Width * Scale;
		const float Height = Preview.m_Height * Scale;
		Graphics.TextureSet(Preview.m_Texture);
		Graphics.QuadsBegin();
		Graphics.SetColor(1, 1, 1, 1);
		const IGraphics::CQuadItem Quad(Rect.x + (Rect.w - Width) * 0.5f, Rect.y + (Rect.h - Height) * 0.5f, Width, Height);
		Graphics.QuadsDrawTL(&Quad, 1);
		Graphics.QuadsEnd();
	}

	static const char *CurrentSelection(int Category)
	{
		const char *apConfig[] = {g_Config.m_ClAssetGame, g_Config.m_ClAssetEmoticons, g_Config.m_ClAssetParticles, g_Config.m_ClAssetsEntities};
		return apConfig[Category];
	}

	static bool IsConfigured(const SAsset &Asset)
	{
		return Asset.FileName() == CurrentSelection(Asset.m_Key.m_Category);
	}

	void RequestApply(CGameClient &Game, const SAsset &Asset)
	{
		if(m_pApplyJob || !Asset.m_Installed)
			return;
		m_PreviousSelection = CurrentSelection(Asset.m_Key.m_Category);
		m_pApplyJob = std::make_shared<CCheckInstalledJob>(*Game.Storage(), Asset);
		Game.Engine()->AddJob(m_pApplyJob);
	}

	bool ApplySelection(CGameClient &Game, int Category, const std::string &Name)
	{
		switch(Category)
		{
		case GAME:
			str_copy(g_Config.m_ClAssetGame, Name.c_str());
			Game.LoadGameSkin(g_Config.m_ClAssetGame);
			return Game.m_GameSkin.m_Loaded;
		case EMOTICONS:
			str_copy(g_Config.m_ClAssetEmoticons, Name.c_str());
			Game.LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
			return Game.m_EmoticonsSkin.m_Loaded;
		case PARTICLES:
			str_copy(g_Config.m_ClAssetParticles, Name.c_str());
			Game.LoadParticlesSkin(g_Config.m_ClAssetParticles);
			return Game.m_ParticlesSkin.m_Loaded;
		case ENTITIES:
			str_copy(g_Config.m_ClAssetsEntities, Name.c_str());
			Game.m_MapImages.ChangeEntitiesPath(g_Config.m_ClAssetsEntities);
			return true;
		}
		return false;
	}

	void UpdateApply(CGameClient &Game)
	{
		if(!m_pApplyJob || !m_pApplyJob->Done())
			return;
		SAsset *pAsset = Find(m_pApplyJob->m_Asset.m_Key);
		if(pAsset && pAsset->m_Checksum == m_pApplyJob->m_Asset.m_Checksum && m_pApplyJob->State() == IJob::STATE_DONE)
		{
			const int Category = pAsset->m_Key.m_Category;
			if(!m_pApplyJob->m_Valid || !Game.Storage()->FileExists(pAsset->RelativePath().c_str(), IStorage::TYPE_SAVE))
			{
				pAsset->m_Installed = false;
				auto &Install = m_Installs[pAsset->m_Key];
				Install.m_Asset = *pAsset;
				Install.m_State = EInstall::CONFLICT;
				++m_IndexVersion;
			}
			else if(m_PreviousSelection == CurrentSelection(Category))
			{
				if(!ApplySelection(Game, Category, pAsset->FileName()) || !Game.Storage()->FileExists(pAsset->RelativePath().c_str(), IStorage::TYPE_SAVE))
				{
					ApplySelection(Game, Category, m_PreviousSelection);
					Game.Echo(BcLocalize("Could not apply this asset"));
				}
			}
		}
		m_pApplyJob.reset();
	}

	static const char *StatusLabel(EInstall State)
	{
		switch(State)
		{
		case EInstall::QUEUED:
			return BcLocalize("Queued");
		case EInstall::DOWNLOADING:
			return BcLocalize("Downloading");
		case EInstall::VALIDATING:
			return BcLocalize("Checking file");
		case EInstall::INSTALLED:
			return BcLocalize("Installed");
		case EInstall::CANCELLED:
			return BcLocalize("Cancelled");
		case EInstall::FAILED:
			return BcLocalize("Download failed");
		case EInstall::INVALID:
			return BcLocalize("Invalid or incompatible PNG");
		case EInstall::CONFLICT:
			return BcLocalize("A local file already uses this name");
		default:
			return "";
		}
	}

	void Label(CUi &Ui, const CUIRect &Rect, const char *pText, float Size, ETextAlignment Align = TEXTALIGN_ML)
	{
		SLabelProperties Props;
		Props.m_MaxWidth = Rect.w;
		Props.m_StopAtEnd = true;
		Props.m_EllipsisAtEnd = true;
		Ui.DoLabel(&Rect, pText, Size, Align, Props);
	}

	void RenderDetails(CMenus &Menus, const SAsset &Asset, CUIRect Box, int64_t Now)
	{
		CUi &Ui = *Menus.Ui();
		IGraphics &Graphics = *Menus.Graphics();
		Box.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.21f), IGraphics::CORNER_ALL, 7.0f);
		Box.Margin(9.0f, &Box);
		CUIRect Row;
		Box.HSplitTop(22.0f, &Row, &Box);
		Label(Ui, Row, Asset.m_Name.c_str(), 16.0f);
		Box.HSplitTop(5.0f, nullptr, &Box);
		Box.HSplitBottom(22.0f, &Box, &Row);
		CUIRect InstallButton = Row, ApplyButton;
		if(Asset.m_Installed)
		{
			ApplyButton = Row;
			const bool Applying = m_pApplyJob && m_pApplyJob->m_Asset.m_Key == Asset.m_Key;
			if(!IsConfigured(Asset) && Menus.DoButton_Menu(&m_ApplyButton, Applying ? BcLocalize("Checking file") : BcLocalize("Apply"), 0, &ApplyButton) && !m_pApplyJob)
				RequestApply(*Menus.GameClient(), Asset);
		}
		const auto It = m_Installs.find(Asset.m_Key);
		const EInstall Transfer = It == m_Installs.end() || It->second.m_Asset.m_Checksum != Asset.m_Checksum ? EInstall::NONE : It->second.m_State;
		const EInstall Status = Asset.m_Installed ? EInstall::INSTALLED : Transfer;
		const bool Cancelable = Transfer == EInstall::QUEUED || Transfer == EInstall::VALIDATING || Transfer == EInstall::DOWNLOADING;
		if(!Asset.m_Installed)
		{
			const char *pAction = Cancelable ? BcLocalize("Cancel") : Transfer == EInstall::NONE ? BcLocalize("Install") :
													       BcLocalize("Retry");
			if(Menus.DoButton_Menu(&m_InstallActionButton, pAction, 0, &InstallButton))
			{
				if(Cancelable)
					Cancel(It->second);
				else
					QueueInstall(Asset);
			}
		}
		Box.HSplitBottom(21.0f, &Box, &Row);
		char aStatus[160];
		if(Status == EInstall::DOWNLOADING && It->second.m_pRequest)
			str_format(aStatus, sizeof(aStatus), "%s %d%%", StatusLabel(Status), std::clamp(It->second.m_pRequest->Progress(), 0, 100));
		else
			str_copy(aStatus, Asset.m_Installed && IsConfigured(Asset) ? BcLocalize("Applied") : StatusLabel(Status));
		Label(Ui, Row, aStatus, 11.0f, TEXTALIGN_MC);
		if(Box.h <= 16.0f)
			return;
		const auto *pDetail = Preview(Asset, true, Now);
		if(Asset.m_Key.m_Category == GAME)
		{
			if(pDetail)
				BestClientBetterPreview::RenderGunpack(&Graphics, pDetail->m_Texture, Box);
		}
		else if(Asset.m_Key.m_Category == ENTITIES)
		{
			if(pDetail)
				BestClientBetterPreview::RenderEntities(&Graphics, pDetail->m_Texture, Box, Box.w);
		}
		else if(const auto *pImage = pDetail ? pDetail : Preview(Asset, false, Now))
			DrawTexture(Graphics, *pImage, Box);
	}

public:
	void Render(CMenus &Menus, CUIRect View)
	{
		const int64_t Now = time_get();
		m_LastRender = Now;
		m_vWanted.clear();
		if(!m_Started)
			RequestIndex(m_Tab);
		CUi &Ui = *Menus.Ui();
		CUIRect Categories, Controls, Status, Button;
		View.HSplitTop(8.0f, nullptr, &View);
		View.HSplitTop(20.0f, &Categories, &View);
		constexpr int aOrder[] = {ENTITIES, GAME, EMOTICONS, PARTICLES};
		for(int i = 0; i < NUM_CATEGORIES; ++i)
		{
			const int Category = aOrder[i];
			Categories.VSplitLeft(Categories.w / (NUM_CATEGORIES - i), &Button, &Categories);
			const int Corners = i == 0 ? IGraphics::CORNER_L : i == NUM_CATEGORIES - 1 ? IGraphics::CORNER_R :
												     IGraphics::CORNER_NONE;
			if(Menus.DoButton_MenuTab(&m_aCategoryButtons[Category], BcLocalize(aCategories[Category].m_pLabel), m_Tab == Category, &Button, Corners, nullptr, nullptr, nullptr, nullptr, 4.0f))
			{
				m_Tab = Category;
				RequestIndex(m_Tab);
			}
		}

		SView &State = m_aViews[m_Tab];
		View.HSplitTop(6.0f, nullptr, &View);
		View.HSplitTop(20.0f, &Controls, &View);
		Controls.VSplitRight(std::min(78.0f, View.w * 0.16f), &Controls, &Button);
		if(Menus.DoButton_Menu(&m_RefreshButton, BcLocalize("Refresh"), 0, &Button))
			RequestIndex(m_Tab, true);
		Controls.VSplitRight(4.0f, &Controls, nullptr);
		Controls.VSplitRight(std::min(102.0f, View.w * 0.20f), &Controls, &Button);
		const char *apInstalled[] = {BcLocalize("All"), BcLocalize("Installed"), BcLocalize("Not installed")};
		const int InstalledFilter = Ui.DoDropDown(&Button, State.m_InstalledFilter, apInstalled, std::size(apInstalled), State.m_InstalledState);
		if(InstalledFilter != State.m_InstalledFilter)
		{
			State.m_InstalledFilter = InstalledFilter;
			State.m_Version = -1;
			State.m_List.Reset();
		}
		Controls.VSplitRight(4.0f, &Controls, nullptr);
		Controls.VSplitRight(std::min(106.0f, View.w * 0.22f), &Controls, &Button);
		const char *apSort[] = {BcLocalize("Relevance"), BcLocalize("Newest"), BcLocalize("Popular"), BcLocalize("Name A-Z")};
		const int Sort = Ui.DoDropDown(&Button, State.m_Sort, apSort, std::size(apSort), State.m_SortState);
		if(Sort != State.m_Sort)
		{
			State.m_Sort = Sort;
			State.m_Version = -1;
			State.m_List.Reset();
		}
		Controls.VSplitRight(4.0f, &Controls, nullptr);
		if(Ui.DoEditBox_Search(&State.m_Search, &Controls, 13.0f, !Ui.IsPopupOpen()))
		{
			State.m_Version = -1;
			State.m_List.Reset();
		}
		if(State.m_AuthorId)
		{
			View.HSplitTop(4.0f, nullptr, &View);
			View.HSplitTop(17.0f, &Button, &View);
			Button.VSplitLeft(std::min(200.0f, Button.w), &Button, nullptr);
			char aLabel[160];
			str_format(aLabel, sizeof(aLabel), "%s: %s ×", BcLocalize("Author"), State.m_AuthorName.c_str());
			if(Menus.DoButton_Menu(&State.m_ClearAuthor, aLabel, 1, &Button))
			{
				State.m_AuthorId = 0;
				State.m_AuthorName.clear();
				State.m_Version = -1;
				State.m_List.Reset();
			}
		}

		if(State.m_Version != m_IndexVersion)
			Rebuild(State);
		View.HSplitTop(21.0f, &Status, &View);
		View.HSplitBottom(5.0f, &View, nullptr);
		const bool IsLoading = m_IndexCategory == m_Tab || m_aIndexPending[m_Tab];
		const bool IsPartial = m_aIndexPartial[m_Tab];
		char aStatus[220];
		str_format(aStatus, sizeof(aStatus), "%s · %d%s%s", "TeeData", static_cast<int>(State.m_vMatches.size()),
			IsLoading ? " · " : IsPartial ? " · " :
							"",
			IsLoading ? BcLocalize("Loading catalog") : IsPartial ? BcLocalize("Catalog incomplete. Try Refresh.") :
										"");
		Label(Ui, Status, aStatus, 11.0f);

		int Selected = -1;
		for(size_t i = 0; i < State.m_vMatches.size(); ++i)
			if(State.m_vMatches[i]->m_Key == State.m_Selected)
			{
				Selected = i;
				break;
			}
		if(State.m_vMatches.empty())
		{
			const char *pEmpty = IsLoading ? BcLocalize("Loading catalog") :
					     IsPartial ? BcLocalize("Catalog incomplete. Try Refresh.") :
							 BcLocalize("No assets found");
			Label(Ui, View, pEmpty, 16.0f, TEXTALIGN_MC);
			return;
		}
		if(Selected < 0)
			Selected = 0;

		CUIRect Grid, Details;
		View.VSplitRight(std::clamp(View.w * 0.31f, 142.0f, 260.0f), &Grid, &Details);
		Grid.VSplitRight(7.0f, &Grid, nullptr);
		RenderDetails(Menus, *State.m_vMatches[Selected], Details, Now);
		State.m_List.SetActive(!Ui.IsPopupOpen() && CLineInput::GetActiveInput() != &State.m_Search);
		State.m_List.DoStart(79.0f, State.m_vMatches.size(), std::clamp(static_cast<int>(Grid.w / 122.0f), 1, 8), 1, Selected, &Grid, false);
		for(const SAsset *pAsset : State.m_vMatches)
		{
			const auto Item = State.m_List.DoNextItem(pAsset);
			if(!Item.m_Visible)
				continue;
			CUIRect Card, Title, Author;
			Item.m_Rect.Margin(3.0f, &Card);
			Card.Draw(ColorRGBA(0.04f, 0.06f, 0.09f, 0.68f), IGraphics::CORNER_ALL, 5.0f);
			Card.Margin(4.0f, &Card);
			Card.HSplitBottom(13.0f, &Card, &Author);
			Card.HSplitBottom(15.0f, &Card, &Title);
			const auto *pImage = Preview(*pAsset, false, Now);
			if(pImage)
				DrawTexture(*Menus.Graphics(), *pImage, Card);
			else
				Label(Ui, Card, BcLocalize(aCategories[pAsset->m_Key.m_Category].m_pLabel), 10.0f, TEXTALIGN_MC);
			Label(Ui, Title, pAsset->m_Name.c_str(), 11.5f, TEXTALIGN_MC);
			const auto Install = m_Installs.find(pAsset->m_Key);
			const bool HasTransfer = Install != m_Installs.end() && Install->second.m_Asset.m_Checksum == pAsset->m_Checksum &&
						 (Install->second.m_pRequest || Install->second.m_pJob || Install->second.m_State == EInstall::QUEUED);
			if(pAsset->m_Installed || HasTransfer)
			{
				CUIRect Badge;
				Card.HSplitTop(12.0f, &Badge, nullptr);
				Badge.VSplitRight(std::min(78.0f, Badge.w), nullptr, &Badge);
				Badge.Draw(ColorRGBA(0.02f, 0.02f, 0.02f, 0.8f), IGraphics::CORNER_ALL, 3.0f);
				Badge.VMargin(3.0f, &Badge);
				Label(Ui, Badge, pAsset->m_Installed ? BcLocalize("Installed") : StatusLabel(Install->second.m_State), 8.0f, TEXTALIGN_MC);
			}
			const bool HasAuthor = pAsset->m_AuthorId > 0 && !pAsset->m_Author.empty();
			if(HasAuthor && Ui.DoButtonLogic(&pAsset->m_Author, 0, &Author, BUTTONFLAG_LEFT))
			{
				State.m_AuthorId = pAsset->m_AuthorId;
				State.m_AuthorName = pAsset->m_Author;
				State.m_Search.Clear();
				State.m_Version = -1;
			}
			if(HasAuthor && Ui.HotItem() == &pAsset->m_Author)
				Author.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.13f), IGraphics::CORNER_ALL, 3.0f);
			Label(Ui, Author, HasAuthor ? pAsset->m_Author.c_str() : BcLocalize("Unknown author"), 9.0f, TEXTALIGN_MC);
		}
		const int NewSelected = State.m_List.DoEnd();
		if(NewSelected >= 0)
			State.m_Selected = State.m_vMatches[NewSelected]->m_Key;
	}

	void Update(CMenus &Menus)
	{
		if(!m_Started)
			return;
		CGameClient &Game = *Menus.GameClient();
		UpdateIndex(Game);
		UpdateInstalls(Menus, Game);
		UpdateApply(Game);
		UpdatePreviews(Game, time_get());
	}

	void Shutdown(IGraphics &Graphics)
	{
		if(m_pIndexRequest)
			m_pIndexRequest->Abort();
		if(m_pPreviewRequest)
			m_pPreviewRequest->Abort();
		for(auto &[Key, Install] : m_Installs)
			Cancel(Install);
		while(!m_Previews.empty())
			RetirePreview(Graphics, m_Previews.begin()->first);
	}
};

CAssetCatalog::CAssetCatalog() :
	m_pImpl(std::make_unique<CImpl>())
{
}

CAssetCatalog::~CAssetCatalog() = default;

void CAssetCatalog::Update(CMenus &Menus)
{
	m_pImpl->Update(Menus);
}

void CAssetCatalog::Render(CMenus &Menus, CUIRect View)
{
	m_pImpl->Render(Menus, View);
}

void CAssetCatalog::Shutdown(CMenus &Menus)
{
	m_pImpl->Shutdown(*Menus.Graphics());
}
