/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_GRADIENT_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_GRADIENT_H

#include "nick_style.h"

#include <engine/client/enums.h>
#include <engine/shared/protocol.h>
#include <engine/textrender.h>

#include <game/client/component.h>

#include <optional>
#include <vector>

class CGameClient;
class CUnpacker;
class IDemoRecorder;

struct CBcGroupText
{
	unsigned m_Membership = 0;
	unsigned m_GroupRevision = 0;
	unsigned m_StyleRevision = 0;
	bool m_Labels = false;
	float m_Phase = -1.0f;
	double m_LastUpdate = -1.0;
	std::optional<ColorRGBA> m_BaseColor;
	int m_LeadingLength = 0;
	std::string m_Name;
	std::string m_Text;
	std::vector<STextColorSplit> m_vSplits;

	bool Active() const { return !m_Text.empty(); }
	const char *Apply(CTextCursor &Cursor, const char *pOriginal) const;
};

enum
{
	BC_GRADIENT_MODE_SKIN = 0,
	BC_GRADIENT_MODE_CUSTOM = 1,
	BC_GRADIENT_MODE_RAINBOW = 2,
};

enum
{
	BC_GRADIENT_TARGET_OWN = 0,
	BC_GRADIENT_TARGET_OTHERS = 1,
	BC_GRADIENT_TARGET_ALL = 2,
};

class CBcGradient : public CComponent
{
	ColorRGBA m_aOriginalBody[MAX_CLIENTS];
	ColorRGBA m_aOriginalFeet[MAX_CLIENTS];
	bool m_aHasOriginal[MAX_CLIENTS] = {};
	CBcNickStyles m_aNickStyles[NUM_DUMMIES];
	unsigned m_NextRevision = 0;
	std::vector<unsigned char> m_vDemoState;
	int m_DemoStateSize = 0;
	int m_DemoStateTick = -1;

	int m_LastEverything = -1;
	int m_LastNick = -1;
	int m_LastClan = -1;
	int m_LastTarget = -1;
	int m_LastMode = -1;
	int m_LastColorCount = -1;
	int m_LastAnimateSpeed = -1;
	unsigned m_LastColor1 = 0;
	unsigned m_LastColor2 = 0;
	unsigned m_LastColor3 = 0;
	unsigned m_LastColor4 = 0;

	void RefreshCachedText();

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnInit() override;
	void OnShutdown() override;
	void OnReset() override;
	void OnNewSnapshot() override;
	void OnRender() override;

	void OnDummyDisconnect();
	void ReceiveNickStyle(int Conn, CUnpacker &Unpacker);
	void RecordDemoState(IDemoRecorder &Recorder, int Conn) const;
	void ReceiveDemoState(CUnpacker &Unpacker);
	double NickStyleTime() const;
	const CBcNickStyle *NickStyle(int ClientId) const;
	const CBcNickGroup *Group(int ClientId, int Display) const;
	unsigned Membership(int ClientId) const;
	void ScoreboardOrder(const CNetObj_PlayerInfo **ppPlayers) const;
	bool UpdateGroupText(CBcGroupText &Cache, const CBcNickGroup *pGroup, const char *pName, std::optional<ColorRGBA> Color, const CBcNickStyle *pPersonal = nullptr, bool KeepColor = false, int LeadingLength = 0) const;
	bool UpdateEventText(CBcGroupText &Cache, int ClientId, int Display, const char *pName, std::optional<ColorRGBA> Color = std::nullopt) const;
	static std::vector<STextColorSplit> BuildNickStyleSplits(const char *pText, const CBcNickStyle &Style, float Phase);
	static bool AppliesTo(int ClientId, const CGameClient *pGameClient);
	static float AnimatePhase(double GlobalTime);
	static ColorRGBA SampleRainbow(float Hue);
	static void GetSkinToneColors(int ClientId, const CGameClient *pGameClient, ColorRGBA &Body, ColorRGBA &Feet);
	static void GetAnimatedEndpointColors(int ClientId, const CGameClient *pGameClient, float Phase, ColorRGBA &Color1, ColorRGBA &Color2);
	static std::vector<STextColorSplit> BuildAnimatedColorSplits(const char *pText, const ColorRGBA &Color1, const ColorRGBA &Color2, float Phase);
	static std::vector<STextColorSplit> BuildAnimatedTextSplits(const char *pText, int ClientId, CGameClient *pGameClient, float Phase);
	static void ApplyEverythingGradient(CTextCursor *pCursor, const char *pText, int Length, CGameClient *pGameClient);
};

#endif
