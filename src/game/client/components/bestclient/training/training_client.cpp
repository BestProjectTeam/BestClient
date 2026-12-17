/* Copyright © 2026 BestProject Team */
#include "training_client.h"

#include <base/fs.h>
#include <base/net.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/uuid_manager.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/localization.h>

#include <cstdlib>
#include <iterator>
#include <sstream>

void CTrainingClient::OnInit()
{
	m_Host.OnInterfacesInit(GameClient());
	m_Preview.OnInterfacesInit(GameClient());
}

bool CTrainingClient::Active() const
{
	if(!m_Connecting && !m_Online)
		return false;
	const NETADDR &Address = Client()->ServerAddress();
	return ServerBrowser()->m_TrainingPort && Address.port == ServerBrowser()->m_TrainingPort &&
	       (Address.type & NETTYPE_IPV4) && Address.ip[0] == 127 && Address.ip[1] == 0 && Address.ip[2] == 0 && Address.ip[3] == 1;
}

bool CTrainingClient::ConnectingToTraining() const
{
	return m_Connecting && Client()->State() == IClient::STATE_CONNECTING &&
	       !m_ConnectAddress.empty() && m_ConnectAddress == Client()->ConnectAddressString();
}

void CTrainingClient::Start()
{
	if(Waiting())
		return;
	m_Error.clear();
	const bool Reuse = !m_OldMap && m_File.Path()[0] && m_Prepared == m_Scene &&
			   Storage()->FileExists(m_File.Path(), IStorage::TYPE_SAVE) && Storage()->FileExists(m_File.m_Part.c_str(), IStorage::TYPE_SAVE);
	if(!Reuse)
	{
		if(const char *pError = m_Map.Prepare(Storage(), m_Scene, m_NextFile, m_vNextNumbers))
		{
			m_Error = pError;
			return;
		}
	}
	if(m_Online && Active())
	{
		m_Summary = false;
		if(Reuse)
		{
			const auto *pInfo = GameClient()->m_Snap.m_pLocalInfo;
			if(pInfo && pInfo->m_Team == TEAM_SPECTATORS)
				GameClient()->SendSwitchTeam(TEAM_GAME);
			else
				GameClient()->SendKill();
		}
		else
		{
			char aName[UUID_MAXSTRSIZE], aMessage[64];
			fs_split_file_extension(fs_filename(m_NextFile.Path()), aName, sizeof(aName));
			str_format(aMessage, sizeof(aMessage), "BCR1 %s", aName);
			CNetMsg_Cl_Say Msg;
			Msg.m_Team = 0;
			Msg.m_pMessage = aMessage;
			Client()->SendPackMsgActive(&Msg, MSGFLAG_VITAL | MSGFLAG_NORECORD);
			m_Reloading = true;
			m_Deadline = time_get() + time_freq() * 25;
		}
		GameClient()->m_Menus.SetActive(false);
		return;
	}
	if(!Reuse)
	{
		m_File.Swap(m_NextFile);
		m_vNumbers.swap(m_vNextNumbers);
		m_Prepared = m_Scene;
	}
	char aMap[UUID_MAXSTRSIZE], aSession[UUID_MAXSTRSIZE];
	fs_split_file_extension(fs_filename(m_File.Path()), aMap, sizeof(aMap));
	FormatUuid(RandomUuid(), aSession, sizeof(aSession));
	m_PortFile = std::string("maps/traning/tmp/") + aSession + ".port";
	GameClient()->m_LocalServer.CancelConnect();
	if(!m_Host.RunTraining({"--bc-training-v1", aMap, aSession}))
	{
		m_Error = "Could not start the training server";
		return;
	}
	m_Starting = true;
	m_NextRead = 0;
	m_Deadline = time_get() + time_freq() * 25;
}

void CTrainingClient::OnMapLoad()
{
	if(!m_Reloading || !Active())
		return;
	m_Reloading = false;
	m_WasConnected = false;
	m_Attempt = 0;
	m_Start = m_End = m_Contact = m_Dummy = m_Freeze = -1;
	m_Finish = 0;
	m_NoticeUntil = 0;
	m_Deadline = time_get() + time_freq() * 25;
	m_Prepared = m_Scene;
	m_File.Swap(m_NextFile);
	m_vNumbers.swap(m_vNextNumbers);
	CTrainingFile Old;
	Old.Swap(m_NextFile);
	m_OldMap.reset();
}

void CTrainingClient::Stop()
{
	if(!Busy())
		return;
	if(m_Connecting || m_Online)
	{
		g_Config.m_ClDummyCopyMoves = m_Copy;
		g_Config.m_ClDummyHammer = m_Hammer;
	}
	m_Starting = m_Connecting = m_Online = m_Summary = m_WasConnected = m_Reloading = false;
	CTrainingFile Pending;
	Pending.Swap(m_NextFile);
	if(m_OldMap)
	{
		m_OldMap.reset();
		ClearMap();
	}
	m_Attempt = m_Finish = 0;
	m_Contact = m_Freeze = m_Start = m_End = m_Dummy = m_TimeoutAttempt = -1;
	m_NoticeUntil = 0;
	ServerBrowser()->m_TrainingPort = 0;
	m_Host.KillServer();
	if(!m_PortFile.empty() && Storage()->FileExists(m_PortFile.c_str(), IStorage::TYPE_SAVE))
		Storage()->RemoveFile(m_PortFile.c_str(), IStorage::TYPE_SAVE);
	m_PortFile.clear();
	m_ConnectAddress.clear();
	m_RconPassword.clear();
	Client()->SetReconnectTime(0);
	GameClient()->m_Menus.ForceRefreshLanPage();
}

void CTrainingClient::Leave()
{
	const bool Disconnect = Active() || ConnectingToTraining();
	if(Disconnect)
		Client()->Disconnect();
	Stop();
	m_Return = true;
}

void CTrainingClient::Fail(const char *pReason)
{
	m_Error = pReason;
	Leave();
}

void CTrainingClient::OnShutdown()
{
	Stop();
	m_Preview.Shutdown();
	CTrainingFile Empty;
	m_PreviewFile.Swap(Empty);
	m_PreviewHash.reset();
	ClearMap();
}

void CTrainingClient::ClearMap()
{
	if(m_Online)
	{
		if(!m_OldMap)
			m_OldMap.emplace(std::move(m_Map));
		return;
	}
	m_Prepared = {};
	m_vNumbers.clear();
	CTrainingFile Empty;
	m_File.Swap(Empty);
}

void CTrainingClient::OnUpdate()
{
	auto &Menus = GameClient()->m_Menus;
	if(m_Return)
	{
		m_Return = false;
		Menus.ReturnToTraining();
	}
	if(!Busy())
		return;
	if(!m_Host.IsServerRunning())
	{
		Fail("Training server stopped");
		return;
	}
	if(Waiting() && time_get() > m_Deadline)
	{
		Fail("Training server did not respond");
		return;
	}
	if(m_Starting)
	{
		if(Client()->State() != IClient::STATE_OFFLINE && Client()->State() != IClient::STATE_ONLINE)
		{
			Stop();
			return;
		}
		if(time_get() < m_NextRead)
			return;
		m_NextRead = time_get() + time_freq() / 10;
		char *pData = Storage()->ReadFileStr(m_PortFile.c_str(), IStorage::TYPE_SAVE);
		if(!pData)
			return;
		std::istringstream Input(pData);
		free(pData);
		Storage()->RemoveFile(m_PortFile.c_str(), IStorage::TYPE_SAVE);
		std::string Version, Password;
		int Port;
		if(!(Input >> Version >> Port >> Password >> m_RconPassword) || Version != "BC2" || Port < 20000 || Port > 60010 || Password.size() != 24 || m_RconPassword.size() != 24)
		{
			Fail("Incompatible training server");
			return;
		}
		m_Starting = false;
		m_Connecting = true;
		m_Copy = g_Config.m_ClDummyCopyMoves;
		m_Hammer = g_Config.m_ClDummyHammer;
		GameClient()->m_FastPractice.Disable();
		ServerBrowser()->m_TrainingPort = Port;
		Menus.ForceRefreshLanPage();
		char aAddress[40];
		str_format(aAddress, sizeof(aAddress), "127.0.0.1:%d", Port);
		m_ConnectAddress = aAddress;
		Client()->Connect(aAddress, Password.c_str());
		m_Deadline = time_get() + time_freq() * 25;
		return;
	}
	if(ConnectingToTraining())
		return;
	if(Client()->State() == IClient::STATE_OFFLINE)
	{
		if(m_Connecting && Client()->ErrorString()[0])
			Fail(Client()->ErrorString());
		else
			Leave();
		return;
	}
	if(!Active())
	{
		Stop();
		return;
	}
	if(m_Reloading || Client()->State() != IClient::STATE_ONLINE)
		return;
	if(!m_Online)
	{
		m_Deadline = time_get() + time_freq() * 25;
		Client()->RconAuth("", m_RconPassword.c_str(), false);
		m_RconPassword.clear();
	}
	m_Online = true;
	m_Connecting = false;
	g_Config.m_ClDummy = g_Config.m_ClDummyHammer = g_Config.m_ClDummyCopyMoves = 0;
	if(m_Prepared.m_Dummy)
	{
		if(Client()->DummyConnected())
			m_WasConnected = true;
		else if(m_WasConnected)
			Fail("Training dummy disconnected");
		else if(!Client()->DummyConnecting() && !Client()->DummyConnectingDelayed())
			Client()->DummyConnect();
	}
}

bool CTrainingClient::Receive(const char *pText)
{
	if(m_Reloading && Active() && str_comp(pText, "BCR1 failed") == 0)
	{
		m_Reloading = false;
		CTrainingFile Pending;
		Pending.Swap(m_NextFile);
		m_Error = "Could not load training map";
		m_Return = true;
		return true;
	}
	if(!Active() || !str_startswith(pText, "BCT1 "))
		return false;
	std::istringstream Input(pText + 5);
	int Attempt, Start, Contact, Freeze, End, Finish, Opened, Dummy, Timeout;
	if(!(Input >> Attempt >> Start >> Contact >> Freeze >> End >> Finish >> Opened >> Dummy >> Timeout) ||
		Attempt < m_Attempt || Attempt < 1 || Dummy < -1 || Dummy >= MAX_CLIENTS)
		return true;
	if(Attempt != m_Attempt)
		m_Summary = false;
	if(End >= 0 && (Attempt != m_Attempt || m_End < 0))
		m_Summary = true;
	if(Timeout && Attempt != m_TimeoutAttempt)
	{
		m_NoticeUntil = time_get() + 2 * time_freq();
		m_TimeoutAttempt = Attempt;
	}
	m_Attempt = Attempt;
	m_Start = Start;
	m_Contact = Contact;
	m_Freeze = Freeze;
	m_End = End;
	m_Finish = Finish;
	m_Dummy = Dummy;
	return true;
}

int CTrainingClient::Elapsed() const
{
	return m_Start < 0 ? 0 : std::max(0, (m_End < 0 ? Client()->GameTick(0) : m_End) - m_Start);
}

int CTrainingClient::SecondsLeft(int Id) const
{
	if(!Active() || Id != m_Dummy || !m_Prepared.m_Dummy || !m_Prepared.m_Dummy->m_Timed || m_Contact >= 0)
		return -1;
	return std::max(0, m_Prepared.m_Dummy->m_Seconds - Elapsed() / Client()->GameTickSpeed());
}

void CTrainingClient::Predict(CGameWorld &World) const
{
	if(!Active() || !m_Prepared.m_Dummy || m_Dummy < 0)
		return;
	auto *pChr = World.GetCharacterById(m_Dummy);
	if(!pChr)
		return;
	auto Core = pChr->GetCore();
	Core.m_TrainingOwner = GameClient()->m_aLocalIds[0];
	Core.m_TrainingHeld = m_Prepared.m_Dummy->m_Hold && m_Contact < 0;
	if(Core.m_TrainingHeld)
	{
		const auto Pos = m_Prepared.m_Dummy->m_Position;
		Core.m_Pos = vec2(Pos.m_X * 32 + 16, Pos.m_Y * 32 + 16);
		Core.m_Vel = vec2(0, 0);
	}
	pChr->SetCore(Core);
}

namespace
{
	ColorRGBA PairColor(int Rgb)
	{
		return ColorRGBA(((Rgb >> 16) & 255) / 255.0f, ((Rgb >> 8) & 255) / 255.0f, (Rgb & 255) / 255.0f, 1);
	}
}

bool CTrainingClient::DoorColor(int Number, vec2 From, vec2 To, ColorRGBA &Color) const
{
	if(!Active() || !Number)
		return false;
	const auto It = std::find(m_vNumbers.begin(), m_vNumbers.end(), Number);
	if(It == m_vNumbers.end())
		return false;
	const auto &Door = m_Prepared.m_vDoors[It - m_vNumbers.begin()];
	const vec2 Base(Door.m_Start.m_X * 32 + 16, Door.m_Start.m_Y * 32 + 16);
	const vec2 End = Base + vec2(std::sin(pi / 4 * Door.m_Direction), std::cos(pi / 4 * Door.m_Direction)) * (Door.m_Length * 32);
	if(!((distance(Base, To) < 2 && distance(End, From) < 2) || (distance(Base, From) < 2 && distance(End, To) < 2)))
		return false;
	Color = PairColor(Door.m_Color);
	return true;
}

void CTrainingClient::RenderPreview(const CTrainingMap &Map, const STrainingScene &Scene, const CUIRect &View, vec2 Origin, float Scale)
{
	if(m_PreviewHash != Map.m_Hash)
	{
		m_Preview.Clear();
		CTrainingFile Source;
		m_HasDesign = Map.m_HasDesignTiles && Source.WriteSource(Storage(), Map.m_vSource) && m_Preview.LoadLocal(Map.Name(), Source.Path());
		m_PreviewFile.Swap(Source);
		m_PreviewHash = Map.m_Hash;
	}
	if(m_HasDesign)
	{
		const vec2 Center(View.x + View.w * 0.5f, View.y + View.h * 0.5f);
		m_Preview.RenderLocal(View, (Center - Origin) * (32.0f / Scale), Scale);
	}
	RenderTiles(Map, Scene, View, Origin, Scale, !m_HasDesign);
}

void CTrainingClient::RenderTiles(const CTrainingMap &Map, const STrainingScene &Scene, CUIRect View, vec2 Origin, float Scale, bool Preview, float Alpha)
{
	const auto Texture = GameClient()->m_MapImages.EntitiesForMod(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH, MAP_IMAGE_MOD_TYPE_DDNET, true);
	if(!Texture.IsValid())
		return;
	const int Left = std::max(0, (int)std::floor((View.x - Origin.x) / Scale));
	const int Right = std::min(Map.Width(), (int)std::ceil((View.x + View.w - Origin.x) / Scale));
	const int Top = std::max(0, (int)std::floor((View.y - Origin.y) / Scale));
	const int Bottom = std::min(Map.Height(), (int)std::ceil((View.y + View.h - Origin.y) / Scale));
	const bool Arrays = Graphics()->HasTextureArraysSupport();
	Graphics()->TextureSet(Texture);
	if(Arrays)
		Graphics()->QuadsTex3DBegin();
	else
		Graphics()->QuadsBegin();
	auto Tile = [&](int X, int Y, int Index, float Padding, int Flags = 0, int Step = 1) {
		if(!Index)
			return;
		const float Inset = Scale * Padding;
		IGraphics::CQuadItem Quad(Origin.x + X * Scale + Inset, Origin.y + Y * Scale + Inset, Scale * Step - Inset * 2, Scale * Step - Inset * 2);
		const float U = Arrays ? 0.0f : (Index % 16) / 16.0f + 0.001f;
		const float V = Arrays ? 0.0f : (Index / 16) / 16.0f + 0.001f;
		const float Size = Arrays ? 1.0f : 0.0605f;
		vec2 aUv[] = {{U, V}, {U + Size, V}, {U + Size, V + Size}, {U, V + Size}};
		if(Flags & TILEFLAG_XFLIP)
		{
			std::swap(aUv[0], aUv[1]);
			std::swap(aUv[2], aUv[3]);
		}
		if(Flags & TILEFLAG_YFLIP)
		{
			std::swap(aUv[0], aUv[3]);
			std::swap(aUv[1], aUv[2]);
		}
		if(Flags & TILEFLAG_ROTATE)
			std::rotate(aUv, aUv + 3, aUv + 4);
		Graphics()->QuadsSetSubsetFree(aUv[0].x, aUv[0].y, aUv[1].x, aUv[1].y, aUv[2].x, aUv[2].y, aUv[3].x, aUv[3].y, Arrays ? Index : -1);
		if(Arrays)
			Graphics()->QuadsTex3DDrawTL(&Quad, 1);
		else
			Graphics()->QuadsDrawTL(&Quad, 1);
	};
	const ColorRGBA White(1, 1, 1, 1);
	Graphics()->SetColor(White);
	if(Preview)
	{
		const int Step = std::max(1, (int)std::ceil(std::sqrt(std::max(0.0f, float(Bottom - Top) * (Right - Left)) / 220000.0f)));
		for(int Y = Top; Y < Bottom; Y += Step)
			for(int X = Left; X < Right; X += Step)
			{
				Tile(X, Y, Map.GameTile(X, Y), 0, Map.TileFlags(X, Y, false), Step);
				Tile(X, Y, Map.FrontTile(X, Y), 0, Map.TileFlags(X, Y, true), Step);
				Tile(X, Y, Map.ExtraTile(X, Y), 0, 0, Step);
			}
	}
	auto Fill = [&](STrainingRect Rect, int Index, ColorRGBA Color) {
		Graphics()->SetColor(Color.WithAlpha(Alpha));
		for(int Y = std::max(Top, Rect.m_Y); Y < std::min(Bottom, Rect.m_Y + Rect.m_Height); ++Y)
			for(int X = std::max(Left, Rect.m_X); X < std::min(Right, Rect.m_X + Rect.m_Width); ++X)
			{
				const bool RealFreeze = Map.GameTile(X, Y) == TILE_FREEZE || Map.FrontTile(X, Y) == TILE_FREEZE;
				Tile(X, Y, Index, RealFreeze && Index == TILE_FREEZE ? 0.16f : 0);
			}
	};
	for(const auto &Platform : Scene.m_vPlatforms)
		Fill(Platform.m_Rect, TILE_SOLID, White);
	for(const auto &Door : Scene.m_vDoors)
		Fill(Door.m_Zone, TILE_FREEZE, PairColor(Door.m_Color));
	Fill(Scene.m_Finish, TILE_FINISH, White);
	if(Arrays)
		Graphics()->QuadsTex3DEnd();
	else
		Graphics()->QuadsEnd();
	Graphics()->TextureClear();
}

void CTrainingClient::RenderWorld()
{
	const auto Screen = Graphics()->GetScreen();
	RenderTiles(m_OldMap ? *m_OldMap : m_Map, m_Prepared, {Screen.m_TopLeft.x, Screen.m_TopLeft.y, Screen.Width(), Screen.Height()}, vec2(0, 0), 32, false);
	for(const auto &Door : m_Prepared.m_vDoors)
	{
		const auto &Zone = Door.m_Zone;
		const CUIRect Rect{32.0f * Zone.m_X, 32.0f * Zone.m_Y, 32.0f * Zone.m_Width, 32.0f * Zone.m_Height};
		if(Rect.x > Screen.m_BottomRight.x || Rect.y > Screen.m_BottomRight.y || Rect.x + Rect.w < Screen.m_TopLeft.x || Rect.y + Rect.h < Screen.m_TopLeft.y)
			continue;
		Rect.Draw(PairColor(Door.m_Color).WithAlpha(0.20f), 0, 0);
	}
}

void CTrainingClient::FormatTimer(char *pBuffer, int Size) const
{
	const int Seconds = Elapsed() / Client()->GameTickSpeed();
	str_format(pBuffer, Size, "%02d:%02d", Seconds / 60, Seconds % 60);
}

void CTrainingClient::RenderTimer()
{
	if(GameClient()->m_Snap.m_SpecInfo.m_Active)
		return;

	const auto &MusicPlayer = GameClient()->m_MusicPlayer;
	char aTimer[32] = "";
	char aFinish[256] = "";
	char aNotice[256] = "";
	if(!MusicPlayer.HudReservation().m_ShowsGameTimer)
		FormatTimer(aTimer, sizeof(aTimer));
	if(m_Prepared.m_FinishBoth)
		str_format(aFinish, sizeof(aFinish), "%s [%c]   %s [%c]", BcLocalize("Player"), m_Finish & 1 ? '+' : ' ', BcLocalize("Dummy"), m_Finish & 2 ? '+' : ' ');
	if(m_Freeze >= 0)
		str_format(aNotice, sizeof(aNotice), "%s  %d", BcLocalize("Retry"), std::max(0, m_Prepared.m_RetrySeconds - (Client()->GameTick(0) - m_Freeze) / Client()->GameTickSpeed()));
	else if(m_NoticeUntil > time_get())
		str_copy(aNotice, BcLocalize("Missed the dummy"));

	if(!aTimer[0] && !aFinish[0] && !aNotice[0])
		return;

	struct SLine
	{
		const char *m_pText;
		float m_Size;
		float m_Y;
		float m_Width = 0.0f;
	};
	SLine aLines[] = {{aTimer, 10, 2}, {aFinish, 6, 14}, {aNotice, 8, 23}};
	const CScreenRect Screen = Graphics()->GetScreen();
	float Width = 0.0f;
	float Top = Screen.Height();
	float Bottom = 0.0f;
	for(auto &Line : aLines)
	{
		if(!Line.m_pText[0])
			continue;
		Line.m_Width = TextRender()->TextWidth(Line.m_Size, Line.m_pText);
		Width = std::max(Width, Line.m_Width);
		Top = std::min(Top, Line.m_Y);
		Bottom = std::max(Bottom, Line.m_Y + Line.m_Size);
	}
	const CUIRect Rect = {(Screen.Width() - Width) * 0.5f, Top, Width, Bottom - Top};
	const vec2 Offset = MusicPlayer.GetHudPushOffsetForRect(Rect, Screen.Width(), Screen.Height());
	const float Half = Screen.Width() * 0.5f + Offset.x;
	for(const auto &Line : aLines)
	{
		if(Line.m_pText[0])
			TextRender()->Text(Half - Line.m_Width * 0.5f, Line.m_Y + Offset.y, Line.m_Size, Line.m_pText);
	}
}

void CTrainingClient::RenderSummary()
{
	const CScreenRect PreviousScreen = Graphics()->GetScreen();
	Ui()->MapScreen();
	const CUIRect Screen = *Ui()->Screen();
	const float Width = std::min(376.0f, Screen.w * 0.92f);
	const float Padding = std::min(16.0f, Width * 0.08f);
	const ColorRGBA White(0xf6f9fc);
	const ColorRGBA Muted(0xbac9d6);
	const ColorRGBA Accent(0x99efbb);
	auto Label = [&](const CUIRect &Rect, const char *pText, float Size, int Align, ColorRGBA Color) {
		SLabelProperties Props;
		Props.m_MaxWidth = Rect.w;
		Props.m_EllipsisAtEnd = true;
		Props.m_MinimumFontSize = Size * 0.85f;
		Props.SetColor(Color);
		Ui()->DoLabel(&Rect, pText, Size, Align, Props);
	};
	auto FormatTime = [&](char *pBuffer, int Size, int Ticks) {
		const int Speed = std::max(1, Client()->GameTickSpeed());
		str_format(pBuffer, Size, "%02d:%02d.%03d", Ticks / Speed / 60, Ticks / Speed % 60, Ticks % Speed * 1000 / Speed);
	};

	const char *apKeys[] = {"Esc", "R", BcLocalize("Space")};
	const char *apActions[] = {Localize("Close"), BcLocalize("Retry"), BcLocalize("Back to training setup")};
	char aaHelp[std::size(apKeys)][160];
	float aKeyWidths[std::size(apKeys)];
	float aHintWidths[std::size(apKeys)];
	float HintsWidth = 0.0f;
	constexpr float HintSize = 11.0f;
	constexpr float HintGap = 14.0f;
	for(size_t I = 0; I < std::size(apKeys); ++I)
	{
		str_format(aaHelp[I], sizeof(aaHelp[I]), "– %s", apActions[I]);
		aKeyWidths[I] = TextRender()->TextWidth(HintSize, apKeys[I]) + 12;
		aHintWidths[I] = aKeyWidths[I] + 4 + TextRender()->TextWidth(HintSize, aaHelp[I]) + 2;
		HintsWidth += aHintWidths[I] + (I ? HintGap : 0);
	}
	const bool StackHints = HintsWidth > Width - 2 * Padding;
	const bool ShowContact = m_Prepared.m_Dummy && m_Prepared.m_Dummy->m_Timed && m_Contact >= m_Start && m_Start >= 0;
	const float Height = 2 * Padding + 42 + 10 + 62 + 7 + (ShowContact ? 38 : 19) + 8 + 1 + 9 + (StackHints ? 62 : 18);
	CUIRect Panel{(Screen.w - Width) / 2, (Screen.h - Height) / 2, Width, Height};
	Panel.Draw(ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f), IGraphics::CORNER_ALL, 8);
	Panel.Margin(Padding, &Panel);
	auto Row = [&](float Size) {
		CUIRect Result;
		Panel.HSplitTop(Size, &Result, &Panel);
		return Result;
	};

	CUIRect Header = Row(42);
	CUIRect Title, MapName;
	Header.HSplitTop(24, &Title, &MapName);
	Label(Title, BcLocalize("Training complete"), 18, TEXTALIGN_MC, White);
	Label(MapName, (m_OldMap ? *m_OldMap : m_Map).Name(), 12, TEXTALIGN_MC, Muted);

	Row(10);
	CUIRect Score = Row(62);
	Score.HMargin(6, &Score);
	CUIRect ScoreLabel;
	Score.HSplitTop(15, &ScoreLabel, &Score);
	Label(ScoreLabel, Localize("Time"), 11, TEXTALIGN_MC, Muted);
	char aValue[48];
	FormatTime(aValue, sizeof(aValue), Elapsed());
	Label(Score, aValue, 29, TEXTALIGN_MC, Accent);

	auto Stat = [&](const char *pName, const char *pValue) {
		CUIRect Left, Right;
		Row(19).VMargin(6, &Left);
		Left.VSplitRight(std::min(124.0f, Left.w * 0.4f), &Left, &Right);
		Label(Left, pName, 12, TEXTALIGN_ML, Muted);
		Label(Right, pValue, 12, TEXTALIGN_MR, White);
	};
	Row(7);
	str_format(aValue, sizeof(aValue), "%d", m_Attempt);
	Stat(BcLocalize("Attempt"), aValue);
	if(ShowContact)
	{
		FormatTime(aValue, sizeof(aValue), m_Contact - m_Start);
		Stat(BcLocalize("Dummy contact"), aValue);
	}

	Row(8);
	Row(1).Draw(White.WithAlpha(0.12f), 0, 0);
	Row(9);
	CUIRect HintRow = Panel;
	if(!StackHints)
		HintRow.VMargin((Panel.w - HintsWidth) / 2, &HintRow);
	for(size_t I = 0; I < std::size(apKeys); ++I)
	{
		CUIRect Hint, Key;
		if(StackHints)
		{
			Hint = Row(18);
			if(I + 1 < std::size(apKeys))
				Row(4);
		}
		else
		{
			HintRow.VSplitLeft(aHintWidths[I], &Hint, &HintRow);
			if(I + 1 < std::size(apKeys))
				HintRow.VSplitLeft(HintGap, nullptr, &HintRow);
		}
		Hint.VSplitLeft(aKeyWidths[I], &Key, &Hint);
		Key.Draw(White.WithAlpha(0.12f), IGraphics::CORNER_ALL, 3);
		Label(Key, apKeys[I], HintSize, TEXTALIGN_MC, White);
		Hint.VSplitLeft(4, nullptr, &Hint);
		Label(Hint, aaHelp[I], HintSize, TEXTALIGN_ML, Muted);
	}
	Graphics()->MapScreen(PreviousScreen);
}

void CTrainingClient::OnRender()
{
	if(m_Summary && Active() && !GameClient()->m_Snap.m_SpecInfo.m_Active && !GameClient()->m_Menus.IsActive())
		RenderSummary();
}

bool CTrainingClient::OnInput(const IInput::CEvent &Event)
{
	const bool Held = m_SpaceDown;
	if(Event.m_Key == KEY_SPACE)
		m_SpaceDown = !(Event.m_Flags & IInput::FLAG_RELEASE);
	if(!m_Summary || !Active() || GameClient()->m_Snap.m_SpecInfo.m_Active || GameClient()->m_Menus.IsActive() || GameClient()->m_Chat.IsActive() || !(Event.m_Flags & IInput::FLAG_PRESS))
		return false;
	if(Event.m_Key != KEY_ESCAPE && Event.m_Key != KEY_R && Event.m_Key != KEY_SPACE)
		return false;
	if((Event.m_Flags & IInput::FLAG_REPEAT) || (Event.m_Key == KEY_SPACE && Held))
		return true;
	m_Summary = false;
	if(Event.m_Key == KEY_SPACE)
	{
		m_Step = 2;
		m_Return = true;
	}
	else if(Event.m_Key == KEY_R)
		GameClient()->SendKill();
	return true;
}
