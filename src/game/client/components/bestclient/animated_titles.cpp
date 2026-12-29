#include "animated_titles.h"

#include "gradient.h"
#include "shared_service.h"

#include <base/hash.h>
#include <base/net.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/http.h>
#include <engine/shared/bestclient_indicator_protocol.h>
#include <engine/shared/config.h>
#include <engine/shared/json.h>

#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>

namespace
{
	constexpr int MAX_REPLY = 96 * 1024;
	constexpr int MAX_TITLE_BYTES = 512;
	constexpr int MAX_TITLE_CHARS = 128;
	constexpr int64_t POLL = 4 * time_freq();
	constexpr int64_t DEBOUNCE = 6 * time_freq() / 10;

	struct STitle
	{
		std::string m_Text;
		int m_Mode = 0;
		int m_Speed = 0;
		int m_Count = 0;
		std::array<unsigned, 4> m_aColors{};

		bool operator==(const STitle &) const = default;
	};

	STitle LocalTitle()
	{
		STitle Title;
		Title.m_Text = g_Config.m_BcTitleText;
		Title.m_Mode = std::clamp(g_Config.m_BcTitleAnimation, 0, 4);
		Title.m_Speed = std::clamp(g_Config.m_BcTitleSpeed, 1, 100);
		Title.m_Count = Title.m_Mode < 2 ? 1 : Title.m_Mode == 2 ? 0 :
									   std::clamp(g_Config.m_BcTitleColorCount, 2, 4);
		Title.m_aColors = {g_Config.m_BcTitleColor1, g_Config.m_BcTitleColor2, g_Config.m_BcTitleColor3, g_Config.m_BcTitleColor4};
		for(auto &Color : Title.m_aColors)
			Color = color_cast<ColorRGBA>(ColorHSLA(Color)).Pack(false);
		return Title;
	}

	bool ValidText(const std::string &Text)
	{
		if(Text.empty() || Text.size() > MAX_TITLE_BYTES || Text.find('\0') != std::string::npos || !str_utf8_check(Text.c_str()))
			return false;
		const char *p = Text.c_str();
		int Count = 0;
		bool Visible = false;
		while(*p)
		{
			const int C = str_utf8_decode(&p);
			if(++Count > MAX_TITLE_CHARS || C < 32 || (C >= 127 && C <= 159) || (C != ' ' && str_utf8_isspace(C)) ||
				(C >= 0x200b && C <= 0x200f) || (C >= 0x2028 && C <= 0x202f) || (C >= 0x2060 && C <= 0x206f) || C == 0x061c)
				return false;
			Visible |= C != ' ';
		}
		return Visible;
	}

	std::string Proof(const char *pSecret, const std::string &Message)
	{
		const auto Digest = BestClientIndicator::ComputeHmacSha256(pSecret, reinterpret_cast<const uint8_t *>(Message.data()), static_cast<int>(Message.size()));
		char aHex[SHA256_MAXSTRSIZE];
		sha256_str(Digest, aHex, sizeof(aHex));
		return aHex;
	}

	std::string Quote(const std::string &Text)
	{
		char aEscaped[MAX_TITLE_BYTES * 6 + 1];
		EscapeJson(aEscaped, sizeof(aEscaped), Text.c_str());
		return "\"" + std::string(aEscaped) + "\"";
	}

	std::string String(const json_value *pObject, const char *pField, size_t Limit)
	{
		const auto *pValue = json_object_get(pObject, pField);
		if(pValue->type != json_string || pValue->u.string.length > Limit)
			return {};
		return std::string(pValue->u.string.ptr, pValue->u.string.length);
	}

	int Number(const json_value *pValue, int Max)
	{
		return pValue->type == json_integer && pValue->u.integer >= 0 && pValue->u.integer <= Max ? static_cast<int>(pValue->u.integer) : -1;
	}

	bool ReadTitle(const json_value *pPlayer, STitle &Title)
	{
		Title.m_Text = String(pPlayer, "title", MAX_TITLE_BYTES);
		Title.m_Mode = Number(json_object_get(pPlayer, "animation"), 4);
		Title.m_Speed = Number(json_object_get(pPlayer, "speed"), 100);
		const auto *pColors = json_object_get(pPlayer, "colors");
		if(!ValidText(Title.m_Text) || Title.m_Mode < 0 || Title.m_Speed < 1 || pColors->type != json_array)
			return false;
		Title.m_Count = json_array_length(pColors);
		if(Title.m_Count > 4 || (Title.m_Mode < 2 ? Title.m_Count != 1 : Title.m_Mode == 2 ? Title.m_Count != 0 :
												     Title.m_Count < 2))
			return false;
		for(int i = 0; i < Title.m_Count; ++i)
		{
			const int Color = Number(json_array_get(pColors, i), 0xffffff);
			if(Color < 0)
				return false;
			Title.m_aColors[i] = Color;
		}
		return true;
	}

	void Draw(CGameClient &Game, const STitle &Title, float X, float Y, float Size, float Width, float Alpha)
	{
		if(Title.m_Text.empty() || Width < Size)
			return;
		CTextCursor Cursor;
		Cursor.SetPosition(vec2(X, Y));
		Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
		Cursor.m_MaxLines = 1;
		Cursor.m_FontSize = Size;
		Cursor.m_LineWidth = Width;
		const float Phase = static_cast<float>(std::fmod(std::abs(Game.Client()->GlobalTime()) * Title.m_Speed / 100.0, 1.0));
		const char *pStart = Title.m_Text.c_str();
		const char *p = pStart;
		size_t Bytes, Characters;
		str_utf8_stats(pStart, Title.m_Text.size() + 1, MAX_TITLE_CHARS, &Bytes, &Characters);
		const int Length = static_cast<int>(Characters);
		for(int i = 0; i < Length; ++i)
		{
			ColorRGBA Color(Title.m_aColors[0]);
			if(Title.m_Mode == 1)
			{
				const float Light = 0.72f + 0.28f * std::sin(Phase * 2.0f * pi);
				Color = ColorRGBA(Color.r * Light, Color.g * Light, Color.b * Light);
			}
			else if(Title.m_Mode == 2)
				Color = CBcGradient::SampleRainbow(Phase);
			else if(Title.m_Mode >= 3 && Title.m_Count >= 2)
			{
				const float T = i / static_cast<float>(std::max(Length - 1, 1));
				const float Position = Title.m_Mode == 3 ? Phase + T * 0.75f : 0.5f + 0.5f * std::sin((T - Phase) * 2.0f * pi);
				const float Scaled = Position * Title.m_Count;
				const int Index = static_cast<int>(Scaled) % Title.m_Count;
				const ColorRGBA A(Title.m_aColors[Index]);
				const ColorRGBA B(Title.m_aColors[(Index + 1) % Title.m_Count]);
				const float Fraction = Scaled - std::floor(Scaled);
				Color = ColorRGBA(mix(A.r, B.r, Fraction), mix(A.g, B.g, Fraction), mix(A.b, B.b, Fraction));
			}
			const char *pBefore = p;
			str_utf8_decode(&p);
			Cursor.m_vColorSplits.emplace_back(static_cast<int>(pBefore - pStart), static_cast<int>(p - pBefore), Color.WithAlpha(Alpha));
		}
		Game.TextRender()->TextEx(&Cursor, pStart);
	}
}

class CAnimatedTitles::CImpl
{
public:
	struct SPeer
	{
		std::string m_Name;
		STitle m_Title;
		bool m_Present = false;
		char m_aTooltip[MAX_TITLE_BYTES + 1] = {};
	};

	enum class EStatus
	{
		EMPTY,
		PENDING,
		OK,
		LINKS,
		FORBIDDEN,
		INVALID,
		RATE_LIMITED,
		UNAVAILABLE
	};

	std::array<SPeer, MAX_CLIENTS> m_aPeers{};
	STitle m_Local;
	std::string m_ConfigEndpoint;
	std::string m_Endpoint;
	std::string m_Room;
	std::string m_Session;
	std::shared_ptr<IHttpRequest> m_pRequest;
	std::shared_ptr<IHttpRequest> m_pLeave;
	EStatus m_Status = EStatus::EMPTY;
	int64_t m_Next = 0;
	int64_t m_Expires = 0;
	int64_t m_PreviewUntil = 0;
	bool m_Stale = false;
	bool m_Published = false;
	bool m_Developer = false;
	SHA256_DIGEST m_SecretId{};
	std::string m_SigningKey;

	std::string Scope() const
	{
		return "{\"room\":" + Quote(m_Room) + ",\"session\":" + Quote(m_Session);
	}

	std::shared_ptr<IHttpRequest> Post(CGameClient &Game, const char *pPath, const std::string &Body) const
	{
		auto pRequest = HttpPostJson((m_Endpoint + pPath).c_str(), Body.c_str());
		pRequest->HeaderString("X-BC-Titles", "2");
		if(!m_SigningKey.empty() && str_comp(pPath, "/v1/leave") != 0)
		{
			const std::string Stamp = std::to_string(time_timestamp()) + ":" + BestClientService::NewSession();
			const std::string Signature = Proof(m_SigningKey.c_str(), std::string(pPath) + "\n" + Stamp + "\n" + Body);
			pRequest->HeaderString("X-BC-Dev", (Stamp + ":" + Signature).c_str());
		}
		return BestClientService::RunRequest(Game, m_Endpoint, std::move(pRequest), MAX_REPLY);
	}

	void Reset(CGameClient &Game, bool Leave)
	{
		if(m_pRequest)
			m_pRequest->Abort();
		m_pRequest.reset();
		if(Leave && m_Published && (!m_pLeave || m_pLeave->Done()))
			m_pLeave = Post(Game, "/v1/leave", Scope() + "}");
		m_Published = false;
		m_Developer = false;
		m_SecretId = {};
		m_SigningKey.clear();
		m_aPeers = {};
		m_Room.clear();
		m_Session.clear();
		m_Endpoint.clear();
		m_ConfigEndpoint.clear();
		m_Local = {};
		m_Next = m_Expires = 0;
		m_Status = EStatus::EMPTY;
	}

	void Track(CGameClient &Game)
	{
		for(int i = 0; i < MAX_CLIENTS; ++i)
		{
			auto &Peer = m_aPeers[i];
			const char *pName = Game.m_Snap.m_apPlayerInfos[i] ? Game.m_aClients[i].m_aName : "";
			if(Peer.m_Name != pName)
			{
				Peer = {};
				Peer.m_Name = pName;
			}
		}
	}

	std::string Players(CGameClient &Game)
	{
		std::string List;
		if(!ValidText(m_Local.m_Text))
			return List;
		for(int Role = 0; Role < NUM_DUMMIES; ++Role)
		{
			const int Slot = Game.m_aLocalIds[Role];
			if(Slot < 0 || Slot >= MAX_CLIENTS || m_aPeers[Slot].m_Name.empty() ||
				(Role == 1 && (!Game.Client()->DummyConnected() || Slot == Game.m_aLocalIds[0])))
				continue;
			if(!List.empty())
				List += ',';
			List += "{\"slot\":" + std::to_string(Slot) + ",\"name\":" + Quote(m_aPeers[Slot].m_Name) +
				",\"title\":" + Quote(m_Local.m_Text) + ",\"animation\":" + std::to_string(m_Local.m_Mode) +
				",\"speed\":" + std::to_string(m_Local.m_Speed) + ",\"colors\":[";
			for(int i = 0; i < m_Local.m_Count; ++i)
			{
				if(i)
					List += ',';
				List += std::to_string(m_Local.m_aColors[i]);
			}
			List += "]}";
		}
		return List;
	}

	bool Apply(CGameClient &Game, int64_t Now)
	{
		if(m_pRequest->State() != EHttpState::DONE || (m_pRequest->StatusCode() != 200 && m_pRequest->StatusCode() != 429))
			return false;
		unsigned char *pData = nullptr;
		size_t Size = 0;
		m_pRequest->Result(&pData, &Size);
		if(!pData || !Size || Size > MAX_REPLY || !BestClientService::IsShallowJson(pData, Size, 4))
			return false;
		json_settings Settings{};
		Settings.max_memory = 512 * 1024;
		char aError[json_error_max];
		std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(JsonParseEx(&Settings, reinterpret_cast<const char *>(pData), Size, aError), json_value_free);
		if(!pRoot || pRoot->type != json_object)
			return false;
		const auto *pDev = json_object_get(pRoot.get(), "developer");
		const bool Developer = pDev->type == json_boolean && json_boolean_get(pDev) && !m_SigningKey.empty();
		if(pRoot->u.object.length != (Developer ? 4u : 3u))
			return false;
		const auto *pPlayers = json_object_get(pRoot.get(), "players");
		const auto *pAccepted = json_object_get(pRoot.get(), "accepted");
		const auto Reason = String(pRoot.get(), "reason", 32);
		if(pPlayers->type != json_array || json_array_length(pPlayers) > MAX_CLIENTS || pAccepted->type != json_boolean ||
			(Reason == "ok") != (json_boolean_get(pAccepted) != 0))
			return false;
		EStatus Status;
		if(Reason == "ok")
			Status = EStatus::OK;
		else if(Reason == "links")
			Status = EStatus::LINKS;
		else if(Reason == "forbidden_content")
			Status = EStatus::FORBIDDEN;
		else if(Reason == "rate_limited")
			Status = EStatus::RATE_LIMITED;
		else if(Reason == "invalid_title")
			Status = EStatus::INVALID;
		else
			return false;
		std::array<STitle, MAX_CLIENTS> aTitles{};
		std::array<bool, MAX_CLIENTS> aSeen{};
		for(int i = 0; i < json_array_length(pPlayers); ++i)
		{
			const auto *pPlayer = json_array_get(pPlayers, i);
			if(pPlayer->type != json_object || pPlayer->u.object.length != 6)
				return false;
			const int Slot = Number(json_object_get(pPlayer, "slot"), MAX_CLIENTS - 1);
			if(Slot < 0 || aSeen[Slot])
				return false;
			aSeen[Slot] = true;
			const auto &Peer = m_aPeers[Slot];
			if(!Peer.m_Present || Peer.m_Name != String(pPlayer, "name", MAX_NAME_LENGTH))
				continue;
			if(!ReadTitle(pPlayer, aTitles[Slot]))
			{
				aTitles[Slot] = {};
				continue;
			}
			if(Slot == Game.m_aLocalIds[0] || (Game.Client()->DummyConnected() && Slot == Game.m_aLocalIds[1]))
			{
				if(Status != EStatus::OK || aTitles[Slot].m_Text != m_Local.m_Text)
					aTitles[Slot] = {};
			}
		}
		for(int i = 0; i < MAX_CLIENTS; ++i)
			m_aPeers[i].m_Title = std::move(aTitles[i]);
		m_Developer = Developer;
		m_Expires = Now + 3 * POLL;
		m_Status = Status;
		if(m_Local.m_Text.empty())
			m_Status = EStatus::EMPTY;
		else if(!ValidText(m_Local.m_Text))
			m_Status = EStatus::INVALID;
		return true;
	}
};

CAnimatedTitles::CAnimatedTitles() :
	m_pImpl(std::make_unique<CImpl>())
{
}

CAnimatedTitles::~CAnimatedTitles() = default;

void CAnimatedTitles::OnUpdate(CGameClient &Game)
{
	auto &Impl = *m_pImpl;
	using EStatus = CImpl::EStatus;
	const int64_t Now = time_get();
	const bool Online = Game.Client()->State() == IClient::STATE_ONLINE;
	if(!g_Config.m_BcPrivacyVersion || !g_Config.m_BcTitles || (!Online && Now >= Impl.m_PreviewUntil))
	{
		if(!Impl.m_ConfigEndpoint.empty() || !Impl.m_Room.empty())
			Impl.Reset(Game, true);
		return;
	}

	char aRoom[NETADDR_MAXSTRSIZE] = {};
	if(Online)
	{
		NETADDR Address = Game.Client()->ServerAddress();
		Address.type &= NETTYPE_IPV4 | NETTYPE_IPV6;
		if(Address.port == 0 || (Address.type != NETTYPE_IPV4 && Address.type != NETTYPE_IPV6))
			return;
		net_addr_str(&Address, aRoom, sizeof(aRoom), true);
	}
	if(Impl.m_ConfigEndpoint != g_Config.m_BcTitlesUrl || Impl.m_Room != aRoom)
	{
		Impl.Reset(Game, true);
		Impl.m_Room = aRoom;
		Impl.m_ConfigEndpoint = g_Config.m_BcTitlesUrl;
		Impl.m_Endpoint = BestClientService::NormalizeEndpoint(Impl.m_ConfigEndpoint);
		if(Impl.m_Endpoint.empty())
		{
			Impl.m_Status = EStatus::UNAVAILABLE;
			return;
		}
		if(Online)
		{
			Impl.m_Session = BestClientService::NewSession();
			Impl.Track(Game);
		}
	}
	if(Impl.m_Endpoint.empty())
	{
		Impl.m_Status = EStatus::UNAVAILABLE;
		return;
	}
	const char *pSecret = Impl.m_Endpoint == "https://titles.bestclient.fun" ? g_Config.m_BcClientIndicatorSecretKey : "";
	const auto SecretId = pSecret[0] ? sha256(pSecret, str_length(pSecret)) : SHA256_DIGEST{};
	const bool KeyChanged = sha256_comp(Impl.m_SecretId, SecretId) != 0;
	if(KeyChanged)
	{
		Impl.m_SecretId = SecretId;
		Impl.m_SigningKey = pSecret[0] ? Proof(pSecret, "BestClient/Titles/v1") : "";
		Impl.m_Developer = false;
	}
	const STitle Local = LocalTitle();
	if(KeyChanged || Impl.m_Local != Local)
	{
		Impl.m_Local = Local;
		Impl.m_Stale = true;
		Impl.m_Status = Local.m_Text.empty() ? EStatus::EMPTY : ValidText(Local.m_Text) ? EStatus::PENDING :
												  EStatus::INVALID;
		Impl.m_Next = Now + (Local.m_Text.empty() ? 0 : DEBOUNCE);
		for(int Id : Game.m_aLocalIds)
			if(Id >= 0 && Id < MAX_CLIENTS)
				Impl.m_aPeers[Id].m_Title = {};
	}
	if(Impl.m_Expires && Now >= Impl.m_Expires)
	{
		for(auto &Peer : Impl.m_aPeers)
			Peer.m_Title = {};
		Impl.m_Expires = 0;
		Impl.m_Developer = false;
	}
	if(Impl.m_pRequest && Impl.m_pRequest->Done())
	{
		if(!Impl.m_Stale && !Impl.Apply(Game, Now))
		{
			if(!Local.m_Text.empty() || !Impl.m_SigningKey.empty())
				Impl.m_Status = Impl.m_pRequest->State() == EHttpState::DONE && Impl.m_pRequest->StatusCode() == 429 ? EStatus::RATE_LIMITED : EStatus::UNAVAILABLE;
			Impl.m_Next = Now + 3 * POLL;
		}
		Impl.m_pRequest.reset();
	}
	if(Impl.m_pRequest || Now < Impl.m_Next)
		return;
	if(!Online)
	{
		if(!Local.m_Text.empty() && !ValidText(Local.m_Text))
		{
			Impl.m_Status = EStatus::INVALID;
			return;
		}
		if(Impl.m_SigningKey.empty() && (Local.m_Text.empty() || (Impl.m_Status != EStatus::PENDING && Impl.m_Status != EStatus::UNAVAILABLE && Impl.m_Status != EStatus::RATE_LIMITED)))
			return;
		Impl.m_pRequest = Impl.Post(Game, "/v1/check", "{\"title\":" + Quote(Local.m_Text) + "}");
	}
	else
	{
		const std::string Players = Impl.Players(Game);
		if(ValidText(Local.m_Text) && Players.empty())
			return;
		for(auto &Peer : Impl.m_aPeers)
			Peer.m_Present = !Peer.m_Name.empty();
		Impl.m_Published |= !Players.empty();
		Impl.m_pRequest = Impl.Post(Game, "/v1/presence", Impl.Scope() + ",\"players\":[" + Players + "]}");
	}
	Impl.m_Stale = false;
	Impl.m_Next = Now + (Online ? POLL : 2 * POLL);
}

void CAnimatedTitles::OnNewSnapshot(CGameClient &Game)
{
	if(!m_pImpl->m_Session.empty())
		m_pImpl->Track(Game);
}

void CAnimatedTitles::OnStateChange(CGameClient &Game, int NewState)
{
	if(NewState != IClient::STATE_ONLINE)
		m_pImpl->Reset(Game, true);
}

void CAnimatedTitles::OnShutdown(CGameClient &Game)
{
	m_pImpl->Reset(Game, false);
}

bool CAnimatedTitles::IsDeveloper() const
{
	return m_pImpl->m_Developer && g_Config.m_BcClientIndicatorSecretKey[0] != 0;
}

bool CAnimatedTitles::HasError() const
{
	return m_pImpl->m_Status >= CImpl::EStatus::LINKS;
}

const char *CAnimatedTitles::StatusText() const
{
	using EStatus = CImpl::EStatus;
	if(!m_pImpl->m_SigningKey.empty() && !IsDeveloper() && m_pImpl->m_Expires && (m_pImpl->m_Status == EStatus::EMPTY || m_pImpl->m_Status == EStatus::OK))
		return BcLocalize("Developer code not verified.");
	switch(m_pImpl->m_Status)
	{
	case EStatus::PENDING: return BcLocalize("Checking title...");
	case EStatus::OK: return BcLocalize("Title accepted");
	case EStatus::LINKS: return BcLocalize("Links are not allowed.");
	case EStatus::FORBIDDEN: return BcLocalize("This title is not allowed.");
	case EStatus::INVALID: return IsDeveloper() ? BcLocalize("Use 1 to 128 visible characters.") : BcLocalize("Use 1 to 16 visible characters.");
	case EStatus::RATE_LIMITED: return BcLocalize("Too many title updates. Try again in a minute.");
	case EStatus::UNAVAILABLE: return BcLocalize("Title verification unavailable.");
	default: return BcLocalize("Leave empty to only see other titles.");
	}
}

void CAnimatedTitles::Preview(CGameClient &Game, const CUIRect &Row) const
{
	m_pImpl->m_PreviewUntil = time_get() + time_freq();
	auto Title = LocalTitle();
	if(Title.m_Text.empty())
		Title.m_Text = BcLocalize("Your title");
	if(!ValidText(Title.m_Text))
		return;
	const float Width = Game.TextRender()->TextWidth(13.0f, Title.m_Text.c_str());
	Draw(Game, Title, Row.x + std::max(0.0f, (Row.w - Width) / 2), Row.y + (Row.h - 13.0f) / 2, 13.0f, Row.w, 1.0f);
}

CAnimatedTitles::SLayout CAnimatedTitles::Layout(int Slot, float Width, float TextY, float FontSize, float Height) const
{
	if(!g_Config.m_BcTitles || Slot < 0 || Slot >= MAX_CLIENTS || m_pImpl->m_aPeers[Slot].m_Title.m_Text.empty())
		return {Width, TextY, false, false};
	if(Height < FontSize * 1.65f)
		return {Width * 0.6f, TextY, true, true};
	return {Width, TextY - FontSize * 0.32f, false, true};
}

void CAnimatedTitles::Render(CGameClient &Game, int Slot, const SLayout &Layout, const CUIRect &Area, float FontSize, float Alpha, const void *pButtonId) const
{
	if(!Layout.m_Visible || Slot < 0 || Slot >= MAX_CLIENTS)
		return;
	const auto &Peer = m_pImpl->m_aPeers[Slot];
	const float Size = Layout.m_Inline ? FontSize * 0.9f : FontSize * 0.64f;
	const float X = Layout.m_Inline ? Area.x + Layout.m_NameWidth + 2.0f : Area.x;
	const float Y = Layout.m_Inline ? Area.y + (Area.h - Size) / 2 : Layout.m_NameY + FontSize;
	Draw(Game, Peer.m_Title, X, Y, Size, Area.x + Area.w - X, Alpha);
	if(pButtonId && Game.Ui()->MouseHovered(&Area))
	{
		auto &Stored = m_pImpl->m_aPeers[Slot];
		str_copy(Stored.m_aTooltip, Peer.m_Title.m_Text.c_str());
		Game.Ui()->DoToolTip(pButtonId, &Area, Stored.m_aTooltip);
	}
}
