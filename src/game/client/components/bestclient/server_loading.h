#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_SERVER_LOADING_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_SERVER_LOADING_H

#include <engine/graphics.h>

#include <string>

class CComponent;
class CMenus;
class CUIRect;

class CServerLoading
{
	enum class EStep
	{
		NONE,
		CONNECT,
		CHECK,
		WAIT,
		FILTERED,
		DIFFERENT_IP,
		INFO,
		CHANGE,
		DOWNLOAD,
		DISK,
		JOIN,
		SEND,
		PASSWORD,
		DISCONNECTED,
		RETRY,
		BAN,
		KICK,
		VOTE,
		FULL,
		SHUTDOWN,
		MAP_ERROR
	};

	struct CFrame
	{
		EStep m_Step = EStep::NONE;
		const char *m_pIcon = "";
		ColorRGBA m_Color{0.89f, 0.95f, 1.0f, 1.0f};
		std::string m_Title;
		std::string m_Detail;
		std::string m_Extra;
		float m_Progress = -1.0f;
	};

	CMenus &m_Menus;
	CFrame m_Previous;
	CFrame m_Current;
	IGraphics::CTextureHandle m_Background;
	IGraphics::CTextureHandle m_Foreground;
	std::string m_OldMap;
	std::string m_Server;
	double m_Opened = 0;
	double m_Changed = 0;
	double m_LastUpdate = 0;
	double m_ChangeStart = 0;
	bool m_FromGame = false;
	bool m_Demo = false;
	bool m_Captured = false;
	bool m_Revealing = false;
	bool m_TerrainStarted = false;
	double m_WorldLastUpdate = 0;
	float m_Progress = 0;
	float m_Drift = 0;
	float m_LayerOpacity = 1;
	float m_Angle = 0;
	float m_Arc = 0.25f;
	float m_Spin = 1;
	ColorRGBA m_Color{0.89f, 0.95f, 1.0f, 1.0f};

	static bool Enabled();
	CFrame Connection() const;
	CFrame Loading(double Now, const char *pMessage);
	CFrame Disconnected() const;
	void Draw(CFrame Frame, double Now, bool Interactive);
	void DrawWorldOverlay();
	void StartLayer(float Opacity);
	void FinishLayer();
	float Stage(float From, float To) const;
	void DrawBackdrop(const CUIRect &Screen, float Enter);
	void Buttons(const CUIRect &Screen, float Scale, float Opacity);

public:
	explicit CServerLoading(CMenus &Menus) :
		m_Menus(Menus) {}
	void Reset();
	bool BeginWorldFrame();
	bool Revealing() const { return m_Revealing; }
	void MapGroup(int Parallax, CScreenRect &Screen);
	void PrepareComponent(const CComponent *pComponent);
	void OnStateChange(int NewState, int OldState);
	bool Render(const char *pMessage = nullptr);
};

#endif
