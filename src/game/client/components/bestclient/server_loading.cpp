#include "server_loading.h"

#include <base/math.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/font_icons.h>
#include <engine/map.h>
#include <engine/shared/config.h>

#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace
{
	const ColorRGBA WARNING(1.0f, 0.816f, 0.537f, 1.0f);
	const ColorRGBA ERROR_COLOR(1.0f, 0.588f, 0.541f, 1.0f);
	const ColorRGBA KICK_COLOR(1.0f, 0.682f, 0.435f, 1.0f);

	double NowSeconds()
	{
		return std::chrono::duration<double>(time_get_nanoseconds()).count();
	}

	float Ease(double Value)
	{
		const float T = std::clamp((float)Value, 0.0f, 1.0f);
		return T * T * (3.0f - 2.0f * T);
	}

	void DrawArc(IGraphics *pGraphics, vec2 Center, float Scale, float Angle, float Length, ColorRGBA Color)
	{
		const int Segments = std::max(1, (int)std::ceil(128.0f * Length));
		const float Step = 2.0f * pi * Length / Segments;
		const float Radius = 52.0f * Scale;
		const float HalfWidth = 2.25f * Scale;
		pGraphics->SetColor(Color);
		vec2 Direction = direction(Angle);
		const vec2 Start = Center + Direction * Radius;
		for(int i = 1; i <= Segments; ++i)
		{
			const vec2 Next = direction(Angle + Step * i);
			const IGraphics::CFreeformItem Part(Center + Direction * (Radius - HalfWidth), Center + Next * (Radius - HalfWidth),
				Center + Direction * (Radius + HalfWidth), Center + Next * (Radius + HalfWidth));
			pGraphics->QuadsDrawFreeform(&Part, 1);
			Direction = Next;
		}
		if(Length < 1.0f)
		{
			const vec2 End = Center + Direction * Radius;
			pGraphics->DrawCircle(Start.x, Start.y, HalfWidth, 16);
			pGraphics->DrawCircle(End.x, End.y, HalfWidth, 16);
		}
	}

	IGraphics::CTextureHandle BlurFrame(IGraphics *pGraphics, const CImageInfo &Image)
	{
		CImageInfo Small;
		Small.m_Height = std::min<size_t>(150, Image.m_Height);
		Small.m_Width = std::max<size_t>(1, Image.m_Width * Small.m_Height / Image.m_Height);
		Small.m_Format = CImageInfo::FORMAT_RGBA;
		Small.Allocate();
		for(size_t y = 0; y < Small.m_Height; ++y)
		{
			for(size_t x = 0; x < Small.m_Width; ++x)
			{
				int aSum[3] = {};
				for(int j = -1; j <= 1; ++j)
				{
					const size_t Y = std::clamp((int)y + j, 0, (int)Small.m_Height - 1);
					const size_t SrcY = (2 * Y + 1) * Image.m_Height / (2 * Small.m_Height);
					for(int i = -1; i <= 1; ++i)
					{
						const size_t X = std::clamp((int)x + i, 0, (int)Small.m_Width - 1);
						const size_t SrcX = (2 * X + 1) * Image.m_Width / (2 * Small.m_Width);
						const uint8_t *pPixel = Image.m_pData + (SrcY * Image.m_Width + SrcX) * 4;
						const int Weight = (i == 0 ? 2 : 1) * (j == 0 ? 2 : 1);
						for(int c = 0; c < 3; ++c)
							aSum[c] += Weight * pPixel[c];
					}
				}
				uint8_t *pDest = Small.m_pData + (y * Small.m_Width + x) * 4;
				for(int c = 0; c < 3; ++c)
					pDest[c] = aSum[c] / 16;
				pDest[3] = 255;
			}
		}
		return pGraphics->LoadTextureRawMove(Small, 0, "server loading background");
	}
}

bool CServerLoading::Enabled()
{
	return g_Config.m_BcAnimations && g_Config.m_BcServerLoading;
}

void CServerLoading::Reset()
{
	IGraphics *pGraphics = m_Menus.Graphics();
	pGraphics->UnloadTexture(&m_Background);
	pGraphics->UnloadTexture(&m_Foreground);
	m_Captured = false;
	m_Opened = m_Changed = m_LastUpdate = 0;
	m_ChangeStart = 0;
	m_FromGame = false;
	m_OldMap.clear();
	m_Previous = {};
	m_Current = {};
	m_Angle = 0;
	m_Arc = 0.25f;
	m_Spin = 1;
	m_Color = m_Current.m_Color;
}

void CServerLoading::OnStateChange(int NewState, int OldState)
{
	if(NewState == IClient::STATE_CONNECTING)
	{
		m_Demo = false;
		m_Server.clear();
		m_ChangeStart = 0;
	}
	if(NewState == IClient::STATE_LOADING && OldState == IClient::STATE_OFFLINE)
		m_Demo = true;
	if(!Enabled() || m_Demo || NewState >= IClient::STATE_ONLINE)
	{
		Reset();
		return;
	}

	IClient *pClient = m_Menus.Client();
	if(OldState == IClient::STATE_ONLINE)
	{
		m_Server = pClient->ServerInfo().m_aName;
		if(NewState == IClient::STATE_LOADING)
		{
			Reset();
			m_FromGame = true;
			m_ChangeStart = NowSeconds();
			m_OldMap = m_Menus.GameClient()->Map()->BaseName();
		}
	}
	if(NewState == IClient::STATE_OFFLINE)
	{
		m_ChangeStart = 0;
		if(!pClient->ErrorString()[0])
			Reset();
		else if(OldState == IClient::STATE_ONLINE)
			m_FromGame = true;
	}
}

CServerLoading::CFrame CServerLoading::Connection() const
{
	IClient *pClient = m_Menus.Client();
	CFrame Frame;
	Frame.m_Step = EStep::CONNECT;
	Frame.m_pIcon = "\uF0C1";
	Frame.m_Title = Localize("Connecting to");
	Frame.m_Detail = pClient->ConnectAddressString();
	if(time_get() - pClient->StateStartTime() <= time_freq())
		return Frame;

	Frame.m_Extra = Frame.m_Detail;
	switch(pClient->UdpConnectivity(pClient->ConnectNetTypes()))
	{
	case IClient::EConnectivity::UNKNOWN:
		Frame.m_Extra.clear();
		break;
	case IClient::EConnectivity::CHECKING:
		Frame.m_Step = EStep::CHECK;
		Frame.m_pIcon = "\uF1EB";
		Frame.m_Detail = Localize("Trying to determine UDP connectivity…");
		break;
	case IClient::EConnectivity::REACHABLE:
		Frame.m_Step = EStep::WAIT;
		Frame.m_Color = WARNING;
		Frame.m_pIcon = "\uF017";
		Frame.m_Detail = Localize("No answer from server yet.");
		break;
	case IClient::EConnectivity::UNREACHABLE:
		Frame.m_Step = EStep::FILTERED;
		Frame.m_Color = ERROR_COLOR;
		Frame.m_pIcon = FontIcon::BAN;
		Frame.m_Detail = Localize("UDP seems to be filtered.");
		break;
	case IClient::EConnectivity::DIFFERING_UDP_TCP_IP_ADDRESSES:
		Frame.m_Step = EStep::DIFFERENT_IP;
		Frame.m_Color = WARNING;
		Frame.m_pIcon = FontIcon::TRIANGLE_EXCLAMATION;
		Frame.m_Detail = Localize("UDP and TCP IP addresses seem to be different. Try disabling VPN, proxy or network accelerators.");
		break;
	}
	if(Frame.m_Step != EStep::CHECK && Frame.m_Step != EStep::CONNECT)
		Frame.m_Progress = 1;
	return Frame;
}

CServerLoading::CFrame CServerLoading::Loading(double Now, const char *pMessage)
{
	IClient *pClient = m_Menus.Client();
	CFrame Frame;
	const int Total = pClient->MapDownloadTotalsize();
	const char *pName = pClient->LoadingMapName();
	if(m_ChangeStart > 0 && Now - m_ChangeStart < (Total > 0 ? 0.35 : 0.95))
	{
		Frame.m_Step = EStep::CHANGE;
		Frame.m_pIcon = "\uF362";
		Frame.m_Title = Now - m_ChangeStart < 0.35 && !m_OldMap.empty() ? m_OldMap : pName;
		Frame.m_Detail = BcLocalize("Changing map");
		Frame.m_Extra = m_Server;
		return Frame;
	}

	if(Total > 0 && !pMessage)
	{
		const int Amount = std::clamp(pClient->MapDownloadAmount(), 0, Total);
		const int64_t Time = time_get();
		const double Elapsed = (Time - m_Menus.m_DownloadLastCheckTime) / (double)time_freq();
		if(Amount < m_Menus.m_DownloadLastCheckSize)
		{
			m_Menus.m_DownloadLastCheckTime = Time;
			m_Menus.m_DownloadLastCheckSize = Amount;
			m_Menus.m_DownloadSpeed = 0;
		}
		else if(Elapsed >= 0.25)
		{
			const float Rate = (Amount - m_Menus.m_DownloadLastCheckSize) / Elapsed;
			m_Menus.m_DownloadSpeed = m_Menus.m_DownloadSpeed > 0 ? mix(m_Menus.m_DownloadSpeed, Rate, 0.35f) : Rate;
			m_Menus.m_DownloadLastCheckTime = Time;
			m_Menus.m_DownloadLastCheckSize = Amount;
		}
		Frame.m_Step = EStep::DOWNLOAD;
		Frame.m_Title = pClient->MapDownloadName();
		Frame.m_Progress = (float)Amount / Total;
		const float Speed = m_Menus.m_DownloadSpeed;
		char aBuffer[192];
		str_format(aBuffer, sizeof(aBuffer), Localize("%d/%d KiB (%.1f KiB/s)"), Amount / 1024, Total / 1024, Speed / 1024.0f);
		Frame.m_Detail = aBuffer;
		if(Speed >= 1.0f)
		{
			const int Seconds = std::max(1, (int)std::ceil((Total - Amount) / Speed));
			if(Seconds >= 60)
				str_format(aBuffer, sizeof(aBuffer), Seconds / 60 == 1 ? Localize("%i minute left") : Localize("%i minutes left"), Seconds / 60);
			else
				str_format(aBuffer, sizeof(aBuffer), Seconds == 1 ? Localize("%i second left") : Localize("%i seconds left"), Seconds);
			Frame.m_Extra = aBuffer;
		}
		return Frame;
	}

	Frame.m_Title = Localize("Connected");
	switch(pClient->LoadingStateDetail())
	{
	case IClient::ELoadingStateDetail::INITIAL:
		Frame.m_Step = EStep::INFO;
		Frame.m_pIcon = "\uF05A";
		Frame.m_Detail = Localize("Getting game info");
		break;
	case IClient::ELoadingStateDetail::LOADING_MAP:
		Frame.m_Step = EStep::DISK;
		Frame.m_pIcon = "\uF0A0";
		Frame.m_Detail = Localize("Loading map file from storage");
		Frame.m_Extra = pName;
		break;
	case IClient::ELoadingStateDetail::SENDING_READY:
		Frame.m_Step = EStep::JOIN;
		Frame.m_pIcon = "\uF2F6";
		Frame.m_Detail = Localize("Requesting to join the game");
		break;
	case IClient::ELoadingStateDetail::GETTING_READY:
		Frame.m_Step = EStep::SEND;
		Frame.m_pIcon = "\uF1D8";
		Frame.m_Detail = Localize("Sending initial client info");
		break;
	case IClient::ELoadingStateDetail::LOADING_DEMO:
		break;
	}
	if(pMessage && pMessage[0])
		Frame.m_Detail = pMessage;
	return Frame;
}

CServerLoading::CFrame CServerLoading::Disconnected() const
{
	IClient *pClient = m_Menus.Client();
	const char *pReason = pClient->ErrorString();
	CFrame Frame;
	Frame.m_Progress = 1;
	Frame.m_Step = EStep::DISCONNECTED;
	Frame.m_Title = Localize("Disconnected");
	Frame.m_pIcon = "\uF127";
	Frame.m_Color = ERROR_COLOR;
	Frame.m_Detail = pReason;
	Frame.m_Extra = m_Server.empty() ? pClient->ConnectAddressString() : m_Server;
	if(pClient->MapLoadingError())
	{
		Frame.m_Step = EStep::MAP_ERROR;
		Frame.m_Title = BcLocalize("Map loading failed");
		Frame.m_pIcon = FontIcon::MAP;
		Frame.m_Extra = pClient->LoadingMapName();
	}
	else if(str_find_nocase(pReason, "kicked by vote"))
	{
		Frame.m_Step = EStep::VOTE;
		Frame.m_pIcon = "\uF772";
		Frame.m_Title = BcLocalize("Kicked by vote");
		Frame.m_Color = KICK_COLOR;
	}
	else if(str_startswith_nocase(pReason, "kicked") || str_find_nocase(pReason, "was kicked") || str_find_nocase(pReason, "been kicked"))
	{
		Frame.m_Step = EStep::KICK;
		Frame.m_pIcon = "\uF506";
		Frame.m_Title = BcLocalize("Kicked");
		Frame.m_Color = KICK_COLOR;
	}
	else if(str_find_nocase(pReason, "banned") || str_startswith_nocase(pReason, "ban:"))
	{
		Frame.m_Step = EStep::BAN;
		Frame.m_pIcon = FontIcon::BAN;
		Frame.m_Title = BcLocalize("Banned");
	}
	else if(m_Menus.m_Popup == CMenus::POPUP_PASSWORD)
	{
		Frame.m_Step = EStep::PASSWORD;
		Frame.m_pIcon = FontIcon::LOCK;
		Frame.m_Title = Localize("Password incorrect");
		Frame.m_Color = WARNING;
		Frame.m_Detail = pClient->ConnectAddressString();
		Frame.m_Extra.clear();
	}
	else if(str_find_nocase(pReason, "server shutdown") || str_find_nocase(pReason, "server shutting down"))
	{
		Frame.m_Step = EStep::SHUTDOWN;
		Frame.m_pIcon = FontIcon::POWER_OFF;
		Frame.m_Title = BcLocalize("Server shutdown");
		Frame.m_Color = ColorRGBA(0.706f, 0.745f, 0.792f, 1.0f);
	}
	else if(str_find_nocase(pReason, "server is full") || str_find_nocase(pReason, "server full") || str_find_nocase(pReason, "reserved slot"))
	{
		Frame.m_Step = EStep::FULL;
		Frame.m_pIcon = FontIcon::ICON_USERS;
		Frame.m_Title = BcLocalize("Server is full");
		Frame.m_Color = ColorRGBA(1.0f, 0.863f, 0.463f, 1.0f);
	}

	if(pClient->ReconnectTime() > 0)
	{
		const int64_t Remaining = std::max<int64_t>(0, pClient->ReconnectTime() - time_get());
		const int64_t Total = std::max<int64_t>(1, pClient->ReconnectTime() - pClient->StateStartTime());
		Frame.m_Progress = std::clamp((float)Remaining / Total, 0.0f, 1.0f);
		char aTime[128];
		str_format(aTime, sizeof(aTime), Localize("Reconnect in %d sec"), (int)((Remaining + time_freq() - 1) / time_freq()));
		Frame.m_Extra = aTime;
		if(Frame.m_Step == EStep::DISCONNECTED)
		{
			Frame.m_Step = EStep::RETRY;
			Frame.m_Color = WARNING;
			Frame.m_pIcon = FontIcon::ARROW_ROTATE_RIGHT;
		}
	}
	return Frame;
}

void CServerLoading::DrawBackdrop(const CUIRect &Screen, float Enter)
{
	IGraphics *pGraphics = m_Menus.Graphics();
	if(!m_Captured)
	{
		m_Captured = true;
		const bool Browser = !m_FromGame && m_Current.m_Step == EStep::CONNECT && !m_Menus.m_ShowStart &&
				     m_Menus.m_MenuPage >= CMenus::PAGE_INTERNET && m_Menus.m_MenuPage <= CMenus::PAGE_FAVORITE_COMMUNITY_5;
		const bool PresentedOnly = str_startswith(pGraphics->GetVersionString(), "Vulkan") != nullptr;
		if(Browser || m_FromGame)
		{
			CImageInfo Previous;
			pGraphics->ReadFramebuffer(Previous, true);
			if(Previous.m_pData && Previous.m_Width && Previous.m_Height && Previous.m_Format == CImageInfo::FORMAT_RGBA)
			{
				if(m_FromGame)
					m_Background = BlurFrame(pGraphics, Previous);
				m_Foreground = pGraphics->LoadTextureRawMove(Previous, 0, "server transition");
			}
		}
		if(!m_FromGame && !PresentedOnly)
		{
			CImageInfo Image;
			pGraphics->ReadFramebuffer(Image, false);
			if(Image.m_pData && Image.m_Width && Image.m_Height && Image.m_Format == CImageInfo::FORMAT_RGBA)
				m_Background = BlurFrame(pGraphics, Image);
		}
	}

	const auto DrawTexture = [&](IGraphics::CTextureHandle Texture, float Alpha) {
		if(!Texture.IsValid() || Texture.IsNullTexture() || Alpha <= 0.0f)
			return;
		pGraphics->TextureSet(Texture);
		pGraphics->WrapClamp();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(1.0f, 1.0f, 1.0f, Alpha);
		const IGraphics::CQuadItem Quad(Screen.x, Screen.y, Screen.w, Screen.h);
		pGraphics->QuadsDrawTL(&Quad, 1);
		pGraphics->QuadsEnd();
		pGraphics->WrapNormal();
	};
	const float Fade = m_FromGame ? Enter : Ease((NowSeconds() - m_Opened) / 0.08);
	DrawTexture(m_Background, m_FromGame ? 1.0f : Enter);
	DrawTexture(m_Foreground, 1.0f - Fade);
	if(Fade >= 1.0f && m_Foreground.IsValid())
		pGraphics->UnloadTexture(&m_Foreground);
	pGraphics->TextureClear();
	Screen.Draw(ColorRGBA(1.0f / 255, 6.0f / 255, 13.0f / 255, 0.5333f * Enter), IGraphics::CORNER_NONE, 0);
}

void CServerLoading::Buttons(const CUIRect &Screen, float Scale, float Opacity)
{
	IClient *pClient = m_Menus.Client();
	CUi *pUi = m_Menus.Ui();
	const float Center = Screen.x + Screen.w * 0.5f;
	const float Y = Screen.y + 450 * Scale;
	const bool Password = m_Current.m_Step == EStep::PASSWORD;
	const bool MapError = m_Current.m_Step == EStep::MAP_ERROR;
	const bool Offline = pClient->State() == IClient::STATE_OFFLINE;
	const bool Confirm = Offline && !Password && !pClient->ReconnectTime();
	const auto Button = [&](CButtonContainer *pId, const char *pLabel, float X, float Top, float Width) {
		const CUIRect Rect{Center + X * Scale, Top, Width * Scale, 24 * Scale};
		const float Alpha = pUi->HotItem() == pId ? 0.173f : 0.133f;
		return m_Menus.DoButton_Menu(pId, pLabel, 0, &Rect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, 5 * Scale, 0, ColorRGBA(1, 1, 1, Alpha * Opacity)) != 0;
	};
	static CButtonContainer s_Abort, s_Try;
	if(Password)
	{
		m_Menus.m_PasswordInput.SetEmptyText(Localize("Password"));
		const CUIRect Input{Center - 154 * Scale, Y - 59 * Scale, 190 * Scale, 24 * Scale};
		pUi->DoClearableEditBox(&m_Menus.m_PasswordInput, &Input, 14 * Scale);
		m_Menus.m_PasswordInput.SetEmptyText(nullptr);
	}
	if(Password || MapError)
	{
		const bool Try = Password ? Button(&s_Try, Localize("Try again"), 44, Y - 59 * Scale, 110) : Button(&s_Try, Localize("Try again"), -170, Y, 160);
		if(Try || pUi->ConsumeHotkey(CUi::HOTKEY_ENTER))
		{
			pClient->SetReconnectTime(0);
			m_Menus.m_Popup = CMenus::POPUP_NONE;
			pUi->SetActiveItem(nullptr);
			if(Password)
			{
				char aAddress[NETADDR_MAXSTRSIZE];
				net_addr_str(&pClient->ServerAddress(), aAddress, sizeof(aAddress), true);
				pClient->Connect(aAddress, g_Config.m_Password);
			}
			else
				pClient->Connect(pClient->ConnectAddressString());
			return;
		}
	}
	if(Button(&s_Abort, Confirm ? Localize("Ok") : Localize("Abort"), MapError ? 10 : -80, Y, 160) ||
		pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE) || (Offline && pUi->ConsumeHotkey(CUi::HOTKEY_ENTER)))
	{
		pUi->SetActiveItem(nullptr);
		if(Offline)
		{
			pClient->SetReconnectTime(0);
			m_Menus.m_Popup = CMenus::POPUP_NONE;
		}
		else
		{
			pClient->Disconnect();
			m_Menus.RefreshBrowserTab(true);
		}
		Reset();
	}
}

void CServerLoading::Draw(CFrame Frame, double Now, bool Interactive)
{
	IGraphics *pGraphics = m_Menus.Graphics();
	ITextRender *pText = m_Menus.TextRender();
	CUi *pUi = m_Menus.Ui();
	const CUIRect Screen = *pUi->Screen();
	const float Scale = Screen.h / 600.0f;
	const float Center = Screen.x + Screen.w * 0.5f;
	const bool First = m_Opened == 0;
	if(First)
		m_Opened = Now;
	const float Dt = std::clamp((float)(Now - m_LastUpdate), 0.0f, 0.08f);
	m_LastUpdate = Now;
	if(Frame.m_Step != m_Current.m_Step || Frame.m_Title != m_Current.m_Title)
	{
		if(First || Now - m_Changed > 0.125)
		{
			m_Previous = m_Current;
			m_Changed = Now;
		}
	}
	m_Current = std::move(Frame);

	const float Alpha = Ease((Now - m_Opened) / 0.48);
	const float Offset = 12.0f * (1.0f - Alpha);
	const float Age = Now - m_Changed;
	const float Out = 1.0f - Ease(Age / 0.195f);
	const float In = m_Previous.m_Step == EStep::NONE ? 1.0f : Ease((Age - 0.125f) / 0.335f);
	DrawBackdrop(Screen, Alpha);

	const bool Waiting = m_Current.m_Progress < 0;
	const float Blend = 1.0f - std::exp(-Dt * 10);
	m_Spin = mix(m_Spin, Waiting ? 1.0f : 0.0f, Blend);
	m_Angle = std::remainder(m_Angle + m_Spin * Dt * 2.0f * pi / 1.45f, 2.0f * pi);
	if(!Waiting)
		m_Angle *= 1.0f - Blend * (1.0f - m_Spin);
	const float Target = Waiting ? 0.25f : m_Current.m_Progress;
	m_Arc = mix(m_Arc, Target, Blend);
	for(int i = 0; i < 3; ++i)
		m_Color[i] = mix(m_Color[i], m_Current.m_Color[i], Blend);
	const vec2 Dial(Center, Screen.y + (192 + Offset) * Scale);
	float RingAlpha = Alpha;
	if(m_Current.m_Step == EStep::SHUTDOWN)
		RingAlpha *= 1.0f - 0.67f * Ease(Age / 1.3f);
	pGraphics->TextureClear();
	pGraphics->QuadsBegin();
	DrawArc(pGraphics, Dial, Scale, 0, 1, m_Color.WithAlpha(0.15f * RingAlpha));
	DrawArc(pGraphics, Dial, Scale, m_Angle - pi * 0.5f, m_Arc, m_Color.WithAlpha(RingAlpha));
	pGraphics->QuadsEnd();

	const ColorRGBA OldText = pText->GetTextColor();
	const ColorRGBA OldOutline = pText->GetTextOutlineColor();
	auto Label = [&](const std::string &Text, float Y, float Size, float Width, ColorRGBA Color, float Fade, bool Wrap) {
		if(Text.empty() || Fade <= 0.001f)
			return;
		Width = std::min(Width * Scale, Screen.w - 32 * Scale);
		Size *= Scale;
		const float Height = (Wrap ? 54 : 42) * Scale;
		CUIRect Box{Center - Width / 2, Screen.y + (Y + Offset) * Scale - Height / 2, Width, Height};
		SLabelProperties Props;
		if(Wrap)
		{
			Props.m_MaxWidth = Width;
			while(Size > 10 * Scale && pText->TextBoundingBox(Size, Text.c_str(), -1, Width).m_H > Height)
				Size -= Scale;
		}
		pText->TextColor(Color.WithAlpha(Fade));
		pText->TextOutlineColor(0, 0, 0, 0.4f * Fade);
		pUi->DoLabel(&Box, Text.c_str(), Size, TEXTALIGN_MC, Props);
	};
	const ColorRGBA White(1, 1, 1, 1);
	auto DrawIcon = [&](const CFrame &Item, float Fade, float Zoom) {
		if(Item.m_Step == EStep::NONE || Fade <= 0)
			return;
		if(Item.m_Step == EStep::DOWNLOAD)
		{
			char aPercent[16];
			str_format(aPercent, sizeof(aPercent), "%d%%", (int)(Item.m_Progress * 100.0f));
			Label(aPercent, 192, 24 * Zoom, 94, White, Fade, false);
		}
		else
		{
			pText->SetFontPreset(EFontPreset::ICON_FONT);
			Label(Item.m_pIcon, 192, 30 * Zoom, 85, m_Color, Fade, false);
			pText->SetFontPreset(EFontPreset::DEFAULT_FONT);
		}
	};
	if(m_Current.m_pIcon == m_Previous.m_pIcon && m_Current.m_Step == m_Previous.m_Step)
		DrawIcon(m_Current, RingAlpha, 1);
	else
	{
		DrawIcon(m_Previous, Out * RingAlpha, 0.64f + Out * 0.36f);
		DrawIcon(m_Current, In * RingAlpha, 0.68f + In * 0.32f);
	}

	auto Line = [&](const std::string &Old, const std::string &Text, float Y, float Size, ColorRGBA Color, bool Wrap) {
		if(Text == Old)
			Label(Text, Y, Size, 830, Color, Alpha, Wrap);
		else
		{
			Label(Old, Y - 13 * (1 - Out), Size, 830, Color, Alpha * Out, Wrap);
			Label(Text, Y + 14 * (1 - In), Size, 830, Color, Alpha * In, Wrap);
		}
	};
	Line(m_Previous.m_Title, m_Current.m_Title, 304, 30, White, false);
	Line(m_Previous.m_Detail, m_Current.m_Detail, 359, 20, m_Color, true);
	Line(m_Previous.m_Extra, m_Current.m_Extra, 407, 16, ColorRGBA(0.83f, 0.87f, 0.92f, 1), false);
	pText->TextColor(White.WithAlpha(Alpha));
	pText->TextOutlineColor(0, 0, 0, 0.3f * Alpha);
	if(Interactive)
		Buttons(Screen, Scale, Alpha);
	else if(m_Menus.Client()->State() == IClient::STATE_LOADING)
	{
		const CUIRect Abort{Center - 80 * Scale, Screen.y + 450 * Scale, 160 * Scale, 24 * Scale};
		Abort.Draw(ColorRGBA(1, 1, 1, 0.133f * Alpha), IGraphics::CORNER_ALL, 5 * Scale);
		pUi->DoLabel(&Abort, Localize("Abort"), 20 * Scale * CUi::ms_FontmodHeight, TEXTALIGN_MC);
	}
	pText->TextColor(OldText);
	pText->TextOutlineColor(OldOutline);
}

bool CServerLoading::Render(const char *pMessage)
{
	IClient *pClient = m_Menus.Client();
	if(!Enabled() || m_Demo || pClient->State() == IClient::STATE_ONLINE)
	{
		if(m_Captured)
			Reset();
		return false;
	}
	const double Now = NowSeconds();
	if(pClient->State() == IClient::STATE_CONNECTING)
		Draw(Connection(), Now, true);
	else if(pClient->State() == IClient::STATE_LOADING && pClient->LoadingStateDetail() != IClient::ELoadingStateDetail::LOADING_DEMO)
		Draw(Loading(Now, pMessage), Now, pMessage == nullptr);
	else if(pClient->State() == IClient::STATE_OFFLINE && (m_Menus.m_Popup == CMenus::POPUP_PASSWORD || m_Menus.m_Popup == CMenus::POPUP_DISCONNECTED))
		Draw(Disconnected(), Now, true);
	else
	{
		if(m_Captured)
			Reset();
		return false;
	}
	return true;
}
