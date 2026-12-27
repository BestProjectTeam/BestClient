#include "nameplates.h"

#include <base/str.h>
#include <base/time.h>

#include <engine/font_icons.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol7.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/animstate.h>
#include <game/client/components/bestclient/demo_tee_editor.h> // bestclient
#include <game/client/components/bestclient/gradient.h> // bestclient
#include <game/client/components/bestclient/version.h> // bestclient
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>

#include <memory>
#include <vector>

enum class EHookStrongWeakState
{
	WEAK,
	NEUTRAL,
	STRONG
};

class CNamePlateData
{
public:
	bool m_Local; // TClient
	bool m_InGame;
	ColorRGBA m_Color;
	bool m_ShowName;
	char m_aName[std::max((size_t)MAX_NAME_LENGTH, (size_t)protocol7::MAX_NAME_ARRAY_SIZE) + 12]; // bestclient
	bool m_ShowFriendMark;
	bool m_ShowClientId;
	int m_ClientId;
	float m_FontSizeClientId;
	bool m_ClientIdSeparateLine;
	float m_FontSize;
	bool m_ShowClan;
	char m_aClan[std::max((size_t)MAX_CLAN_LENGTH, (size_t)protocol7::MAX_CLAN_ARRAY_SIZE)];
	float m_FontSizeClan;
	bool m_ShowDirection;
	bool m_DirLeft;
	bool m_DirJump;
	bool m_DirRight;
	float m_FontSizeDirection;
	bool m_ShowHookStrongWeak;
	EHookStrongWeakState m_HookStrongWeakState;
	bool m_ShowHookStrongWeakId;
	int m_HookStrongWeakId;
	float m_FontSizeHookStrongWeak;
	// bestclient
	bool m_ShowBClientIndicator;
	float m_FontSizeBClientIndicator;
	int m_ClientIndicatorImage;
	bool m_ShowBClientVersion;
	float m_FontSizeBClientVersion;
	char m_aBClientVersion[32];
	bool m_ShowVoiceTalking;
	bool m_ShowTeeCoords;
	int m_TeeCoordX100;
	float m_FontSizeTeeCoords;
	// bestclient
};

// Part Types

static constexpr float DEFAULT_PADDING = 5.0f;

class CNamePlatePart
{
protected:
	vec2 m_Size = vec2(0.0f, 0.0f);
	vec2 m_Padding = vec2(DEFAULT_PADDING, DEFAULT_PADDING);
	bool m_NewLine = false; // Whether this part is a new line (doesn't do anything else)
	bool m_Visible = true; // Whether this part is visible
	bool m_ShiftOnInvis = false; // Whether when not visible will still take up space
	CNamePlatePart(CGameClient &This) {}

public:
	virtual void Update(CGameClient &This, const CNamePlateData &Data) {}
	virtual void Reset(CGameClient &This) {}
	virtual void Render(CGameClient &This, vec2 Pos) const {}
	vec2 Size() const { return m_Size; }
	vec2 Padding() const { return m_Padding; }
	bool NewLine() const { return m_NewLine; }
	bool Visible() const { return m_Visible; }
	bool ShiftOnInvis() const { return m_ShiftOnInvis; }
	CNamePlatePart() = delete;
	virtual ~CNamePlatePart() = default;
};

using PartsVector = std::vector<std::unique_ptr<CNamePlatePart>>;

class CNamePlatePartText : public CNamePlatePart
{
protected:
	STextContainerIndex m_TextContainerIndex;
	virtual bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) = 0;
	virtual void UpdateText(CGameClient &This, const CNamePlateData &Data) = 0;
	// bestclient
	virtual bool SoftUpdate() const { return false; }
	virtual void FinishLayout() {}
	// bestclient
	ColorRGBA m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	CNamePlatePartText(CGameClient &This) :
		CNamePlatePart(This)
	{
		Reset(This);
	}

public:
	void Update(CGameClient &This, const CNamePlateData &Data) override
	{
		if(!UpdateNeeded(This, Data) && m_TextContainerIndex.Valid())
			return;

		// Set flags
		unsigned int Flags = ETextRenderFlags::TEXT_RENDER_FLAG_NO_FIRST_CHARACTER_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_LAST_CHARACTER_ADVANCE;
		if(Data.m_InGame)
			Flags |= ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT; // Prevent jittering from rounding
		This.TextRender()->SetRenderFlags(Flags);

		if(Data.m_InGame)
		{
			// Create text at standard zoom
			CScreenRect ScreenRect = This.Graphics()->GetScreen();
			This.Graphics()->MapScreenToInterface(This.m_Camera.m_Center.x, This.m_Camera.m_Center.y);
			// bestclient
			if(!SoftUpdate())
				This.TextRender()->DeleteTextContainer(m_TextContainerIndex);
			// bestclient
			UpdateText(This, Data);
			This.Graphics()->MapScreen(ScreenRect);
		}
		else
		{
			UpdateText(This, Data);
		}

		This.TextRender()->SetRenderFlags(0);

		if(!m_TextContainerIndex.Valid())
		{
			m_Visible = false;
			return;
		}

		const STextBoundingBox Container = This.TextRender()->GetBoundingBoxTextContainer(m_TextContainerIndex);
		m_Size = vec2(Container.m_W, Container.m_H);
		// bestclient
		FinishLayout();
		// bestclient
	}
	void Reset(CGameClient &This) override
	{
		This.TextRender()->DeleteTextContainer(m_TextContainerIndex);
	}
	void Render(CGameClient &This, vec2 Pos) const override
	{
		if(!m_TextContainerIndex.Valid())
			return;

		ColorRGBA OutlineColor, Color;
		Color = m_Color;
		OutlineColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f * m_Color.a);
		This.TextRender()->RenderTextContainer(m_TextContainerIndex,
			Color, OutlineColor,
			Pos.x - Size().x / 2.0f, Pos.y - Size().y / 2.0f);
	}
};

class CNamePlatePartIcon : public CNamePlatePart
{
protected:
	IGraphics::CTextureHandle m_Texture;
	float m_Rotation = 0.0f;
	ColorRGBA m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	CNamePlatePartIcon(CGameClient &This) :
		CNamePlatePart(This) {}

public:
	void Render(CGameClient &This, vec2 Pos) const override
	{
		IGraphics::CQuadItem QuadItem(Pos.x - Size().x / 2.0f, Pos.y - Size().y / 2.0f, Size().x, Size().y);
		This.Graphics()->TextureSet(m_Texture);
		This.Graphics()->QuadsBegin();
		This.Graphics()->SetColor(m_Color);
		This.Graphics()->QuadsSetRotation(m_Rotation);
		This.Graphics()->QuadsDrawTL(&QuadItem, 1);
		This.Graphics()->QuadsEnd();
		This.Graphics()->QuadsSetRotation(0.0f);
	}
};

class CNamePlatePartSprite : public CNamePlatePart
{
protected:
	IGraphics::CTextureHandle m_Texture;
	int m_Sprite = -1;
	int m_SpriteFlags = 0;
	float m_Rotation = 0.0f;
	ColorRGBA m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	CNamePlatePartSprite(CGameClient &This) :
		CNamePlatePart(This) {}

public:
	void Render(CGameClient &This, vec2 Pos) const override
	{
		This.Graphics()->TextureSet(m_Texture);
		This.Graphics()->QuadsSetRotation(m_Rotation);
		This.Graphics()->QuadsBegin();
		This.Graphics()->SetColor(m_Color);
		This.Graphics()->SelectSprite(m_Sprite, m_SpriteFlags);
		This.Graphics()->DrawSprite(Pos.x, Pos.y, Size().x, Size().y);
		This.Graphics()->QuadsEnd();
		This.Graphics()->QuadsSetRotation(0.0f);
	}
};

// Part Definitions

class CNamePlatePartNewLine : public CNamePlatePart
{
public:
	CNamePlatePartNewLine(CGameClient &This) :
		CNamePlatePart(This)
	{
		m_NewLine = true;
	}
};

enum Direction
{
	DIRECTION_LEFT,
	DIRECTION_UP,
	DIRECTION_RIGHT
};

class CNamePlatePartDirection : public CNamePlatePartIcon
{
private:
	int m_Direction;

public:
	CNamePlatePartDirection(CGameClient &This, Direction Dir) :
		CNamePlatePartIcon(This)
	{
		m_Texture = This.ArrowTexture(); // bestclient
		m_Direction = Dir;
		switch(m_Direction)
		{
		case DIRECTION_LEFT:
			m_Rotation = pi;
			break;
		case DIRECTION_UP:
			m_Rotation = pi / -2.0f;
			break;
		case DIRECTION_RIGHT:
			m_Rotation = 0.0f;
			break;
		}
	}
	void Update(CGameClient &This, const CNamePlateData &Data) override
	{
		if(!Data.m_ShowDirection)
		{
			m_ShiftOnInvis = false;
			m_Visible = false;
			return;
		}
		m_ShiftOnInvis = true; // Only shift (horizontally) the other parts if directions as a whole is visible
		m_Size = vec2(Data.m_FontSizeDirection, Data.m_FontSizeDirection);
		m_Padding.y = m_Size.y / 2.0f;
		switch(m_Direction)
		{
		case DIRECTION_LEFT:
			m_Visible = Data.m_DirLeft;
			break;
		case DIRECTION_UP:
			m_Visible = Data.m_DirJump;
			break;
		case DIRECTION_RIGHT:
			m_Visible = Data.m_DirRight;
			break;
		}
		m_Color.a = Data.m_Color.a;
	}
};

class CNamePlatePartClientId : public CNamePlatePartText
{
private:
	int m_ClientId = -1;
	static_assert(MAX_CLIENTS <= 999, "Make this buffer bigger");
	char m_aText[5] = "";
	float m_FontSize = -INFINITY;
	bool m_ClientIdSeparateLine = false;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_ShowClientId && (Data.m_ClientIdSeparateLine == m_ClientIdSeparateLine);
		if(!m_Visible)
			return false;
		m_Color = Data.m_Color;
		return m_FontSize != Data.m_FontSizeClientId || m_ClientId != Data.m_ClientId;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeClientId;
		m_ClientId = Data.m_ClientId;
		if(m_ClientIdSeparateLine)
			str_format(m_aText, sizeof(m_aText), "%d", m_ClientId);
		else
			str_format(m_aText, sizeof(m_aText), "%d:", m_ClientId);
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, m_aText);
	}

public:
	CNamePlatePartClientId(CGameClient &This, bool ClientIdSeparateLine) :
		CNamePlatePartText(This)
	{
		m_ClientIdSeparateLine = ClientIdSeparateLine;
	}
};

class CNamePlatePartFriendMark : public CNamePlatePartText
{
private:
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_ShowFriendMark;
		if(!m_Visible)
			return false;
		m_Color.a = Data.m_Color.a;
		return m_FontSize != Data.m_FontSize;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSize;
		CTextCursor Cursor;
		This.TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		Cursor.m_FontSize = m_FontSize;
		This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, FontIcon::HEART);
		This.TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	}

public:
	CNamePlatePartFriendMark(CGameClient &This) :
		CNamePlatePartText(This)
	{
		m_Color = ColorRGBA(1.0f, 0.0f, 0.0f);
	}
};

class CNamePlatePartName : public CNamePlatePartText
{
private:
	char m_aText[std::max((size_t)MAX_NAME_LENGTH, (size_t)protocol7::MAX_NAME_ARRAY_SIZE)] = "";
	float m_FontSize = -INFINITY;
	// bestclient
	bool m_Gradient = false;
	unsigned m_StyleRevision = 0;
	double m_LastStyleUpdate = -1.0;
	float m_LastPhase = -1.0f;
	// bestclient

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_ShowName;
		if(!m_Visible)
			return false;
		m_Color = Data.m_Color;
		// TClient
		if(g_Config.m_TcWarList)
		{
			if(This.m_WarList.GetWarData(Data.m_ClientId).m_WarName)
				m_Color = This.m_WarList.GetNameplateColor(Data.m_ClientId).WithAlpha(Data.m_Color.a);
			else if(This.m_WarList.GetWarData(Data.m_ClientId).m_WarClan)
				m_Color = This.m_WarList.GetClanColor(Data.m_ClientId).WithAlpha(Data.m_Color.a);
		}
		// bestclient
		const bool HasWarColor = g_Config.m_TcWarList && (This.m_WarList.GetWarData(Data.m_ClientId).m_WarName || This.m_WarList.GetWarData(Data.m_ClientId).m_WarClan);
		const CBcNickStyle *pStyle = Data.m_InGame && !HasWarColor ? This.m_BcGradient.NickStyle(Data.m_ClientId) : nullptr;
		const unsigned Revision = pStyle ? pStyle->m_Revision : 0;
		const bool UseGradient = pStyle || (!HasWarColor && g_Config.m_BcNameplateGradient && (!Data.m_InGame || CBcGradient::AppliesTo(Data.m_ClientId, &This)));
		const bool NeedsUpdate = !m_TextContainerIndex.Valid() || m_FontSize != Data.m_FontSize || str_comp(m_aText, Data.m_aName) != 0 ||
					 m_StyleRevision != Revision || m_Gradient != UseGradient;
		m_StyleRevision = Revision;
		m_Gradient = UseGradient;
		if(!UseGradient)
			return NeedsUpdate;

		const double Now = This.Client()->GlobalTime();
		if(pStyle && !NeedsUpdate && Now - m_LastStyleUpdate < 1.0 / 30.0)
			return false;

		const float Phase = pStyle ? pStyle->Phase(This.m_BcGradient.NickStyleTime()) : CBcGradient::AnimatePhase(Now);
		const float PhaseDiff = absolute(Phase - m_LastPhase);
		if(!NeedsUpdate && m_LastPhase >= 0.0f && std::min(PhaseDiff, 1.0f - PhaseDiff) < 0.015f)
			return false;

		m_LastStyleUpdate = Now;
		m_LastPhase = Phase;
		return true;
		// bestclient
	}
	// bestclient
	bool SoftUpdate() const override { return m_Gradient; }
	void Reset(CGameClient &This) override
	{
		CNamePlatePartText::Reset(This);
		m_Gradient = false;
		m_StyleRevision = 0;
		m_LastStyleUpdate = -1.0;
		m_LastPhase = -1.0f;
	}
	// bestclient
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSize;
		str_copy(m_aText, Data.m_aName);
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		// bestclient
		if(m_Gradient)
		{
			const CBcNickStyle *pStyle = m_StyleRevision ? This.m_BcGradient.NickStyle(Data.m_ClientId) : nullptr;
			Cursor.m_vColorSplits = pStyle ? CBcGradient::BuildNickStyleSplits(m_aText, *pStyle, m_LastPhase) :
							CBcGradient::BuildAnimatedTextSplits(m_aText, Data.m_ClientId, &This, m_LastPhase);
			if(m_TextContainerIndex.Valid())
				This.TextRender()->RecreateTextContainerSoft(m_TextContainerIndex, &Cursor, m_aText);
			else
				This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, m_aText);
		}
		else
		{
			m_LastPhase = -1.0f;
			This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, m_aText);
		}
		// bestclient
	}
	// bestclient
	void Render(CGameClient &This, vec2 Pos) const override
	{
		if(!m_TextContainerIndex.Valid())
			return;

		ColorRGBA OutlineColor(0.0f, 0.0f, 0.0f, 0.5f * m_Color.a);
		ColorRGBA Color;
		if(m_Gradient)
			Color = ColorRGBA(1.0f, 1.0f, 1.0f, m_Color.a);
		else
			Color = m_Color;
		This.TextRender()->RenderTextContainer(m_TextContainerIndex,
			Color, OutlineColor,
			Pos.x - Size().x / 2.0f, Pos.y - Size().y / 2.0f);
	}
	// bestclient

public:
	CNamePlatePartName(CGameClient &This) :
		CNamePlatePartText(This) {}
};

class CNamePlatePartClan : public CNamePlatePartText
{
private:
	char m_aText[std::max((size_t)MAX_CLAN_LENGTH, (size_t)protocol7::MAX_CLAN_ARRAY_SIZE)] = "";
	float m_FontSize = -INFINITY;
	// bestclient
	bool m_Gradient = false;
	float m_LastPhase = -1.0f;
	// bestclient

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_ShowClan;
		if(!m_Visible && Data.m_aClan[0] != '\0')
			return false;
		m_Color = Data.m_Color;
		// TClient
		if(This.m_WarList.GetWarData(Data.m_ClientId).m_WarClan)
			m_Color = This.m_WarList.GetClanColor(Data.m_ClientId).WithAlpha(Data.m_Color.a);
		// bestclient
		bool NeedsUpdate = m_FontSize != Data.m_FontSizeClan || str_comp(m_aText, Data.m_aClan) != 0;
		bool UseGradient = false;
		const bool HasWarClanColor = g_Config.m_TcWarList && This.m_WarList.GetWarData(Data.m_ClientId).m_WarClan;
		if(!HasWarClanColor && g_Config.m_BcNameplateGradientClan && (!Data.m_InGame || CBcGradient::AppliesTo(Data.m_ClientId, &This)))
		{
			UseGradient = true;
			if(g_Config.m_BcNameplateGradientAnimateSpeed != 0)
			{
				const float Phase = CBcGradient::AnimatePhase(This.Client()->GlobalTime());
				float PhaseDiff = absolute(Phase - m_LastPhase);
				if(PhaseDiff > 0.5f)
					PhaseDiff = 1.0f - PhaseDiff;
				if(m_LastPhase < 0.0f || PhaseDiff >= 0.015f)
					NeedsUpdate = true;
			}
			else if(m_LastPhase < 0.0f)
			{
				NeedsUpdate = true;
			}
		}
		if(m_Gradient != UseGradient)
		{
			NeedsUpdate = true;
			m_LastPhase = -1.0f;
		}
		m_Gradient = UseGradient;
		return NeedsUpdate;
		// bestclient
	}
	// bestclient
	bool SoftUpdate() const override { return m_Gradient; }
	void Reset(CGameClient &This) override
	{
		CNamePlatePartText::Reset(This);
		m_LastPhase = -1.0f;
	}
	// bestclient
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeClan;
		str_copy(m_aText, Data.m_aClan);
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		// bestclient
		if(m_Gradient)
		{
			const float Phase = CBcGradient::AnimatePhase(This.Client()->GlobalTime());
			m_LastPhase = Phase;
			Cursor.m_vColorSplits = CBcGradient::BuildAnimatedTextSplits(m_aText, Data.m_ClientId, &This, Phase);
			if(m_TextContainerIndex.Valid())
				This.TextRender()->RecreateTextContainerSoft(m_TextContainerIndex, &Cursor, m_aText);
			else
				This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, m_aText);
		}
		else
		{
			m_LastPhase = -1.0f;
			This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, m_aText);
		}
		// bestclient
	}
	// bestclient
	void Render(CGameClient &This, vec2 Pos) const override
	{
		if(!m_TextContainerIndex.Valid())
			return;

		ColorRGBA OutlineColor(0.0f, 0.0f, 0.0f, 0.5f * m_Color.a);
		ColorRGBA Color;
		if(m_Gradient)
			Color = ColorRGBA(1.0f, 1.0f, 1.0f, m_Color.a);
		else
			Color = m_Color;
		This.TextRender()->RenderTextContainer(m_TextContainerIndex,
			Color, OutlineColor,
			Pos.x - Size().x / 2.0f, Pos.y - Size().y / 2.0f);
	}
	// bestclient

public:
	CNamePlatePartClan(CGameClient &This) :
		CNamePlatePartText(This) {}
};

class CNamePlatePartHookStrongWeak : public CNamePlatePartSprite
{
protected:
	void Update(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_ShowHookStrongWeak;
		if(!m_Visible)
			return;
		m_Size = vec2(Data.m_FontSizeHookStrongWeak + DEFAULT_PADDING, Data.m_FontSizeHookStrongWeak + DEFAULT_PADDING);
		switch(Data.m_HookStrongWeakState)
		{
		case EHookStrongWeakState::STRONG:
			m_Sprite = SPRITE_HOOK_STRONG;
			m_Color = color_cast<ColorRGBA>(ColorHSLA(6401973));
			break;
		case EHookStrongWeakState::NEUTRAL:
			m_Sprite = SPRITE_HOOK_ICON;
			m_Color = ColorRGBA(1.0f, 1.0f, 1.0f);
			break;
		case EHookStrongWeakState::WEAK:
			m_Sprite = SPRITE_HOOK_WEAK;
			m_Color = color_cast<ColorRGBA>(ColorHSLA(41131));
			break;
		}
		m_Color.a = Data.m_Color.a;
	}

public:
	CNamePlatePartHookStrongWeak(CGameClient &This) :
		CNamePlatePartSprite(This)
	{
		m_Texture = g_pData->m_aImages[IMAGE_STRONGWEAK].m_Id;
		m_Padding = vec2(0.0f, 0.0f);
	}
};

class CNamePlatePartHookStrongWeakId : public CNamePlatePartText
{
private:
	int m_StrongWeakId = -1;
	static_assert(MAX_CLIENTS <= 999, "Make this buffer bigger");
	char m_aText[4] = "";
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_ShowHookStrongWeakId;
		if(!m_Visible)
			return false;
		switch(Data.m_HookStrongWeakState)
		{
		case EHookStrongWeakState::STRONG:
			m_Color = color_cast<ColorRGBA>(ColorHSLA(6401973));
			break;
		case EHookStrongWeakState::NEUTRAL:
			m_Color = ColorRGBA(1.0f, 1.0f, 1.0f);
			break;
		case EHookStrongWeakState::WEAK:
			m_Color = color_cast<ColorRGBA>(ColorHSLA(41131));
			break;
		}
		m_Color.a = Data.m_Color.a;
		return m_FontSize != Data.m_FontSizeHookStrongWeak || m_StrongWeakId != Data.m_HookStrongWeakId;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeHookStrongWeak;
		m_StrongWeakId = Data.m_HookStrongWeakId;
		str_format(m_aText, sizeof(m_aText), "%d", m_StrongWeakId);
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, m_aText);
	}

public:
	CNamePlatePartHookStrongWeakId(CGameClient &This) :
		CNamePlatePartText(This) {}
};

// ***** TClient Parts *****

class CNamePlatePartCountry : public CNamePlatePart
{
protected:
	static constexpr float FLAG_WIDTH = 128.0f;
	static constexpr float FLAG_HEIGHT = 64.0f;
	static constexpr float FLAG_RATIO = FLAG_HEIGHT / FLAG_WIDTH;
	const CCountryFlags::CCountryFlag *m_pCountryFlag = nullptr;
	float m_Alpha = 1.0f;

public:
	friend class CGameClient;
	void Update(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = true;
		if(g_Config.m_TcNameplateCountry == 0)
		{
			m_Visible = false;
			return;
		}
		if(Data.m_InGame)
		{
			// Check for us and dummy, Data.m_Local only does current char
			for(const auto Id : This.m_aLocalIds)
			{
				if(Id == Data.m_ClientId)
				{
					m_Visible = false;
					return;
				}
			}
			m_pCountryFlag = &This.m_CountryFlags.GetByCountryCode(This.m_aClients[Data.m_ClientId].m_Country);
		}
		else
		{
			if(Data.m_ClientId == 0)
				m_pCountryFlag = &This.m_CountryFlags.GetByCountryCode(g_Config.m_PlayerCountry);
			else
				m_pCountryFlag = &This.m_CountryFlags.GetByCountryCode(g_Config.m_ClDummyCountry);
		}
		// Do not show default flags
		if(m_pCountryFlag == &This.m_CountryFlags.GetByCountryCode(0))
		{
			m_Visible = false;
			return;
		}
		m_Alpha = Data.m_Color.a;
		m_Size = vec2(Data.m_FontSize / FLAG_RATIO, Data.m_FontSize);
	}
	void Render(CGameClient &This, vec2 Pos) const override
	{
		if(!m_pCountryFlag)
			return;
		This.m_CountryFlags.Render(*m_pCountryFlag, ColorRGBA(1.0f, 1.0f, 1.0f, m_Alpha),
			Pos.x - m_Size.x / 2.0f, Pos.y - m_Size.y / 2.0f,
			m_Size.x, m_Size.y);
	}
	CNamePlatePartCountry(CGameClient &This) :
		CNamePlatePart(This) {}
};

class CNamePlatePartPing : public CNamePlatePart
{
protected:
	float m_Radius = 7.0f;
	ColorRGBA m_Color;

public:
	friend class CGameClient;
	void Update(CGameClient &This, const CNamePlateData &Data) override
	{
		/*
			If in a real game,
				Show other people's pings if in scoreboard
				Or if ping circle and name enabled
			If in preview
				Show ping if ping circle and name enabled
		*/
		m_Radius = Data.m_FontSize / 3.0f;
		m_Size = vec2(m_Radius, m_Radius) * 1.5f;
		m_Visible = Data.m_InGame ? (
						    ((Data.m_ShowName && g_Config.m_TcNameplatePingCircle > 0) ||
							    (This.m_Scoreboard.IsActive() && !This.m_Snap.m_apPlayerInfos[Data.m_ClientId]->m_Local))) :
					    (
						    (Data.m_ShowName && g_Config.m_TcNameplatePingCircle > 0));
		if(!m_Visible)
			return;
		int Ping = Data.m_InGame ? This.m_Snap.m_apPlayerInfos[Data.m_ClientId]->m_Latency : (1 + Data.m_ClientId) * 25;
		m_Color = color_cast<ColorRGBA>(ColorHSLA((float)(300 - std::clamp(Ping, 0, 300)) / 1000.0f, 1.0f, 0.5f, Data.m_Color.a));
	}
	void Render(CGameClient &This, vec2 Pos) const override
	{
		This.Graphics()->TextureClear();
		This.Graphics()->QuadsBegin();
		This.Graphics()->SetColor(m_Color);
		This.Graphics()->DrawCircle(Pos.x, Pos.y, m_Radius, 24);
		This.Graphics()->QuadsEnd();
	}
	CNamePlatePartPing(CGameClient &This) :
		CNamePlatePart(This) {}
};

class CNamePlatePartSkin : public CNamePlatePartText
{
private:
	char m_aText[MAX_SKIN_LENGTH] = "";
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_InGame ? g_Config.m_TcNameplateSkins > (This.m_Snap.m_apPlayerInfos[Data.m_ClientId]->m_Local ? 1 : 0) : g_Config.m_TcNameplateSkins > 0;
		if(!m_Visible)
			return false;
		m_Color = Data.m_Color;
		const char *pSkin = Data.m_InGame ? This.m_aClients[Data.m_ClientId].m_aSkinName : (Data.m_ClientId == 0 ? g_Config.m_ClPlayerSkin : g_Config.m_ClDummySkin);
		return m_FontSize != Data.m_FontSizeClan || str_comp(m_aText, pSkin) != 0;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeClan;
		const char *pSkin = Data.m_InGame ? This.m_aClients[Data.m_ClientId].m_aSkinName : (Data.m_ClientId == 0 ? g_Config.m_ClPlayerSkin : g_Config.m_ClDummySkin);
		str_copy(m_aText, pSkin, sizeof(m_aText));
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, m_aText);
	}

public:
	CNamePlatePartSkin(CGameClient &This) :
		CNamePlatePartText(This) {}
};

class CNamePlatePartReason : public CNamePlatePartText
{
private:
	char m_aText[MAX_WARLIST_REASON_LENGTH] = "";
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_InGame && g_Config.m_TcWarListReason;
		if(!m_Visible)
			return false;
		const char *pReason = This.m_WarList.GetWarData(Data.m_ClientId).m_aReason;
		m_Visible = pReason[0] != '\0' && !This.m_Snap.m_apPlayerInfos[Data.m_ClientId]->m_Local;
		if(!m_Visible)
			return false;
		m_Color = ColorRGBA(0.7f, 0.7f, 0.7f, Data.m_Color.a);
		return m_FontSize != Data.m_FontSizeClan || str_comp(m_aText, pReason) != 0;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeClan;
		const char *pReason = This.m_WarList.GetWarData(Data.m_ClientId).m_aReason;
		str_copy(m_aText, pReason, sizeof(m_aText));
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, m_aText);
	}

public:
	CNamePlatePartReason(CGameClient &This) :
		CNamePlatePartText(This) {}
};

class CNamePlatePartIgnoreMark : public CNamePlatePartText
{
private:
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = (Data.m_InGame && Data.m_ShowName && This.Client()->State() != IClient::STATE_DEMOPLAYBACK && (This.m_aClients[Data.m_ClientId].m_Foe || This.m_aClients[Data.m_ClientId].m_ChatIgnore));
		if(!m_Visible)
			return false;
		m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, Data.m_Color.a);
		return m_FontSize != Data.m_FontSize;
	}
	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSize;
		CTextCursor Cursor;
		This.TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		Cursor.m_FontSize = m_FontSize;
		This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, FontIcon::COMMENT_SLASH);
		This.TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	}

public:
	CNamePlatePartIgnoreMark(CGameClient &This) :
		CNamePlatePartText(This) {}
};

// bestclient
class CNamePlatePartBClientIndicator : public CNamePlatePartIcon
{
protected:
	void Update(CGameClient &This, const CNamePlateData &Data) override
	{
		if(!Data.m_ShowBClientIndicator)
		{
			m_ShiftOnInvis = false;
			m_Visible = false;
			return;
		}
		m_ShiftOnInvis = !g_Config.m_BcClientIndicatorInNamePlateDynamic;
		m_Size = vec2(Data.m_FontSizeBClientIndicator + DEFAULT_PADDING, Data.m_FontSizeBClientIndicator + DEFAULT_PADDING);
		m_Visible = Data.m_ClientIndicatorImage >= 0;
		if(m_Visible)
			m_Texture = g_pData->m_aImages[Data.m_ClientIndicatorImage].m_Id;
		m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, Data.m_Color.a);
	}

	void Render(CGameClient &This, vec2 Pos) const override
	{
		Pos.x += (float)g_Config.m_BcNameplateClientIndicatorOffsetX;
		Pos.y += (float)g_Config.m_BcNameplateClientIndicatorOffsetY;
		CNamePlatePartIcon::Render(This, Pos);
	}

public:
	CNamePlatePartBClientIndicator(CGameClient &This) :
		CNamePlatePartIcon(This)
	{
		m_Texture = g_pData->m_aImages[IMAGE_BCICON].m_Id;
		m_Padding = vec2(0.0f, 0.0f);
	}
};

// bestclient
class CNamePlatePartVoiceTalking : public CNamePlatePartText
{
	float m_FontSize = -INFINITY;

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		(void)This;
		m_Visible = Data.m_ShowVoiceTalking;
		if(!m_Visible)
			return false;
		m_Color = ColorRGBA(0.68f, 1.0f, 0.68f, Data.m_Color.a);
		return m_FontSize != Data.m_FontSize;
	}

	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSize;
		CTextCursor Cursor;
		This.TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		Cursor.m_FontSize = m_FontSize;
		This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, FontIcon::MICROPHONE);
		This.TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	}

	void Render(CGameClient &This, vec2 Pos) const override
	{
		Pos.x += (float)g_Config.m_BcNameplateVoiceOffsetX;
		Pos.y += (float)g_Config.m_BcNameplateVoiceOffsetY;
		CNamePlatePartText::Render(This, Pos);
	}

public:
	CNamePlatePartVoiceTalking(CGameClient &This) :
		CNamePlatePartText(This)
	{
		m_Padding = vec2(0.0f, 0.0f);
	}
};

class CNamePlatePartTeeCoord : public CNamePlatePartText
{
private:
	int m_X100 = -1;
	float m_FontSize = -INFINITY;
	float m_DigitWidth = -1.0f;
	float m_FirstStep = -1.0f;
	float m_LayoutWidth = 0.0f;
	float m_aCharWidth[128];
	char m_aText[16] = "";

	float AdvanceOf(CGameClient &This, char Char)
	{
		const int Index = (unsigned char)Char;
		if(Index >= (int)(sizeof(m_aCharWidth) / sizeof(m_aCharWidth[0])))
			return 0.0f;
		if(m_aCharWidth[Index] < 0.0f)
		{
			char aOne[2] = {Char, '\0'};
			char aTwo[3] = {Char, Char, '\0'};
			const float One = This.TextRender()->TextWidth(m_FontSize, aOne);
			const float Two = This.TextRender()->TextWidth(m_FontSize, aTwo);
			m_aCharWidth[Index] = std::max(0.0f, Two - One);
		}
		return m_aCharWidth[Index];
	}

	float FirstStep(CGameClient &This, char Char)
	{
		if(m_FirstStep >= 0.0f)
			return m_FirstStep;
		const unsigned Flags = This.TextRender()->GetRenderFlags();
		This.TextRender()->SetRenderFlags(Flags | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING);
		char aOne[2] = {Char, '\0'};
		char aTwo[3] = {Char, Char, '\0'};
		m_FirstStep = std::max(0.0f, This.TextRender()->TextWidth(m_FontSize, aTwo) - This.TextRender()->TextWidth(m_FontSize, aOne));
		This.TextRender()->SetRenderFlags(Flags);
		return m_FirstStep;
	}

	void ClearWidths()
	{
		for(float &Width : m_aCharWidth)
			Width = -1.0f;
		m_DigitWidth = -1.0f;
		m_FirstStep = -1.0f;
	}

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_ShowTeeCoords;
		if(!m_Visible)
			return false;
		m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, Data.m_Color.a);
		return m_FontSize != Data.m_FontSizeTeeCoords || m_X100 != Data.m_TeeCoordX100;
	}

	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		if(m_FontSize != Data.m_FontSizeTeeCoords)
			ClearWidths();
		m_FontSize = Data.m_FontSizeTeeCoords;
		m_X100 = Data.m_TeeCoordX100;
		str_format(m_aText, sizeof(m_aText), "X:%.2f", m_X100 / 100.0f);
		const int Length = str_length(m_aText);

		if(m_DigitWidth < 0.0f)
			m_DigitWidth = AdvanceOf(This, '0');

		CTextCursor ColorCursor;
		CBcGradient::ApplyEverythingGradient(&ColorCursor, m_aText, Length, &This);

		const unsigned OldFlags = This.TextRender()->GetRenderFlags();
		This.TextRender()->SetRenderFlags(OldFlags | ETextRenderFlags::TEXT_RENDER_FLAG_NO_AUTOMATIC_QUAD_UPLOAD);

		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		float Pen = 0.0f;
		for(int i = 0; i < Length; i++)
		{
			const char Char = m_aText[i];
			Cursor.SetPosition(vec2(Pen, 0.0f));
			Cursor.m_vColorSplits.clear();
			if(i < (int)ColorCursor.m_vColorSplits.size())
			{
				const STextColorSplit &Split = ColorCursor.m_vColorSplits[i];
				Cursor.m_vColorSplits.emplace_back(Cursor.m_CharCount, Split.m_Length, Split.m_Color);
			}
			char aChar[2] = {Char, '\0'};
			This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, aChar);
			const float Step = i == 0 ? FirstStep(This, Char) : ((Char >= '0' && Char <= '9') ? m_DigitWidth : AdvanceOf(This, Char));
			Pen += Step;
		}
		m_LayoutWidth = Pen;
		if(m_TextContainerIndex.Valid())
			This.TextRender()->UploadTextContainer(m_TextContainerIndex);
		This.TextRender()->SetRenderFlags(OldFlags);
	}

	void FinishLayout() override
	{
		if(m_LayoutWidth > 0.0f)
			m_Size.x = m_LayoutWidth;
	}

	void Reset(CGameClient &This) override
	{
		CNamePlatePartText::Reset(This);
		ClearWidths();
	}

public:
	CNamePlatePartTeeCoord(CGameClient &This) :
		CNamePlatePartText(This)
	{
		ClearWidths();
	}
};
// bestclient

class CNamePlatePartBClientVersion : public CNamePlatePartText
{
private:
	float m_FontSize = -INFINITY;
	char m_aVersion[32] = "";
	char m_aText[40] = "";

protected:
	bool UpdateNeeded(CGameClient &This, const CNamePlateData &Data) override
	{
		m_Visible = Data.m_ShowBClientVersion;
		if(!m_Visible)
			return false;
		m_Color = Data.m_Color;
		return m_FontSize != Data.m_FontSizeBClientVersion || str_comp(m_aVersion, Data.m_aBClientVersion) != 0;
	}

	void UpdateText(CGameClient &This, const CNamePlateData &Data) override
	{
		m_FontSize = Data.m_FontSizeBClientVersion;
		str_copy(m_aVersion, Data.m_aBClientVersion, sizeof(m_aVersion));
		str_format(m_aText, sizeof(m_aText), "[%s]", Data.m_aBClientVersion);
		CTextCursor Cursor;
		Cursor.m_FontSize = m_FontSize;
		This.TextRender()->CreateOrAppendTextContainer(m_TextContainerIndex, &Cursor, m_aText);
	}

public:
	CNamePlatePartBClientVersion(CGameClient &This) :
		CNamePlatePartText(This) {}
};
// bestclient

class CNamePlate
{
private:
	bool m_Inited = false;
	bool m_InGame = false;
	PartsVector m_vpParts;
	void RenderLine(CGameClient &This,
		vec2 Pos, vec2 Size,
		const PartsVector::iterator &Start, const PartsVector::iterator &End)
	{
		Pos.x -= Size.x / 2.0f;
		for(auto PartIt = Start; PartIt != End; ++PartIt)
		{
			const CNamePlatePart &Part = **PartIt;
			if(Part.Visible())
			{
				Part.Render(This, vec2(
							  Pos.x + (Part.Padding().x + Part.Size().x) / 2.0f,
							  Pos.y - std::max(Size.y, Part.Padding().y + Part.Size().y) / 2.0f));
			}
			if(Part.Visible() || Part.ShiftOnInvis())
				Pos.x += Part.Size().x + Part.Padding().x;
		}
	}
	template<typename PartType, typename... ArgsType>
	void AddPart(CGameClient &This, ArgsType &&...Args)
	{
		m_vpParts.push_back(std::make_unique<PartType>(This, std::forward<ArgsType>(Args)...));
	}
	void Init(CGameClient &This)
	{
		if(m_Inited)
			return;
		m_Inited = true;

		if(m_vpParts.empty())
		{
			AddPart<CNamePlatePartCountry>(This); // TClient
			AddPart<CNamePlatePartPing>(This); // TClient
			AddPart<CNamePlatePartIgnoreMark>(This); // TClient
			AddPart<CNamePlatePartFriendMark>(This);
			AddPart<CNamePlatePartClientId>(This, false);
			// bestclient
			AddPart<CNamePlatePartBClientIndicator>(This);
			AddPart<CNamePlatePartVoiceTalking>(This);
			// bestclient
			AddPart<CNamePlatePartName>(This);
			AddPart<CNamePlatePartNewLine>(This);
			// bestclient
			AddPart<CNamePlatePartTeeCoord>(This);
			AddPart<CNamePlatePartNewLine>(This);
			AddPart<CNamePlatePartBClientVersion>(This);
			AddPart<CNamePlatePartNewLine>(This);
			// bestclient

			AddPart<CNamePlatePartClan>(This);
			AddPart<CNamePlatePartNewLine>(This);

			AddPart<CNamePlatePartReason>(This); // TClient
			AddPart<CNamePlatePartNewLine>(This); // TClient
			AddPart<CNamePlatePartSkin>(This); // TClient
			AddPart<CNamePlatePartNewLine>(This); // TClient

			AddPart<CNamePlatePartClientId>(This, true);
			AddPart<CNamePlatePartNewLine>(This);

			AddPart<CNamePlatePartHookStrongWeak>(This);
			AddPart<CNamePlatePartHookStrongWeakId>(This);
			AddPart<CNamePlatePartNewLine>(This);

			AddPart<CNamePlatePartDirection>(This, DIRECTION_LEFT);
			AddPart<CNamePlatePartDirection>(This, DIRECTION_UP);
			AddPart<CNamePlatePartDirection>(This, DIRECTION_RIGHT);
		}
	}

public:
	// bestclient
	bool IsInited() const { return m_Inited; }
	// bestclient
	CNamePlate() = default;
	CNamePlate(CGameClient &This, const CNamePlateData &Data)
	{
		// Convenience constructor
		Update(This, Data);
	}
	void Reset(CGameClient &This)
	{
		m_Inited = false;
		for(auto &Part : m_vpParts)
			Part->Reset(This);
	}
	void Update(CGameClient &This, const CNamePlateData &Data)
	{
		Init(This);
		m_InGame = Data.m_InGame;
		for(auto &Part : m_vpParts)
			Part->Update(This, Data);
	}
	void Render(CGameClient &This, const vec2 &PositionBottomMiddle)
	{
		dbg_assert(m_Inited, "Tried to render uninited nameplate");
		vec2 Position = PositionBottomMiddle;
		// X: Total width including padding of line, Y: Max height of line parts
		vec2 LineSize = vec2(0.0f, 0.0f);
		bool Empty = true;
		auto Start = m_vpParts.begin();
		for(auto PartIt = m_vpParts.begin(); PartIt != m_vpParts.end(); ++PartIt)
		{
			CNamePlatePart &Part = **PartIt;
			if(Part.NewLine())
			{
				if(!Empty)
				{
					RenderLine(This, Position, LineSize, Start, std::next(PartIt));
					Position.y -= LineSize.y;
				}
				Start = std::next(PartIt);
				LineSize = vec2(0.0f, 0.0f);
			}
			else if(Part.Visible() || Part.ShiftOnInvis())
			{
				Empty = false;
				LineSize.x += Part.Size().x + Part.Padding().x;
				LineSize.y = std::max(LineSize.y, Part.Size().y + Part.Padding().y);
			}
		}
		RenderLine(This, Position, LineSize, Start, m_vpParts.end());
		This.Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	}
	vec2 Size() const
	{
		dbg_assert(m_Inited, "Tried to get size of uninited nameplate");
		// X: Total width including padding of line, Y: Max height of line parts
		vec2 LineSize = vec2(0.0f, 0.0f);
		float WMax = 0.0f;
		float HTotal = 0.0f;
		bool Empty = true;
		for(auto PartIt = m_vpParts.begin(); PartIt != m_vpParts.end(); ++PartIt) // NOLINT(modernize-loop-convert) For consistency with Render
		{
			CNamePlatePart &Part = **PartIt;
			if(Part.NewLine())
			{
				if(!Empty)
				{
					if(LineSize.x > WMax)
						WMax = LineSize.x;
					HTotal += LineSize.y;
				}
				LineSize = vec2(0.0f, 0.0f);
			}
			else if(Part.Visible() || Part.ShiftOnInvis())
			{
				Empty = false;
				LineSize.x += Part.Size().x + Part.Padding().x;
				LineSize.y = std::max(LineSize.y, Part.Size().y + Part.Padding().y);
			}
		}
		if(LineSize.x > WMax)
			WMax = LineSize.x;
		HTotal += LineSize.y;
		return vec2(WMax, HTotal);
	}
};

class CNamePlates::CNamePlatesData
{
public:
	CNamePlate m_aNamePlates[MAX_CLIENTS];
	int m_aLastUpdateTick[MAX_CLIENTS];
	float m_aLastAlpha[MAX_CLIENTS];
	int m_InitedThisFrame = 0;

	CNamePlatesData()
	{
		ResetState();
	}

	void ResetState()
	{
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
		{
			m_aLastUpdateTick[ClientId] = -1;
			m_aLastAlpha[ClientId] = -1.0f;
		}
		m_InitedThisFrame = 0;
	}
};

void CNamePlates::RenderNamePlateGame(vec2 Position, const CNetObj_PlayerInfo *pPlayerInfo, float Alpha)
{
	// bestclient
	if(g_Config.m_ClFocusMode && g_Config.m_ClFocusModeHideNames)
		return;
	if(!GameClient()->OptimizerAllowRenderPos(Position))
		return;
	// bestclient

	// Get screen edges to avoid rendering offscreen
	CScreenRect ScreenRect = Graphics()->GetScreenBounds(); // bestclient

	// Assume that the name plate fits into a 800x800 box placed directly above the tee
	ScreenRect.m_TopLeft.x -= 400;
	ScreenRect.m_BottomRight.x += 400;
	ScreenRect.m_BottomRight.y += 800;
	if(!ScreenRect.Inside(Position))
		return;

	CNamePlateData Data;

	const auto &ClientData = GameClient()->m_aClients[pPlayerInfo->m_ClientId];
	const bool OtherTeam = GameClient()->IsOtherTeam(pPlayerInfo->m_ClientId);

	Data.m_InGame = true;

	Data.m_ShowName = pPlayerInfo->m_Local ? g_Config.m_ClNamePlatesOwn : g_Config.m_ClNamePlates;
	str_copy(Data.m_aName, ClientData.m_aName);
	// bestclient
	const int Countdown = GameClient()->m_Training.SecondsLeft(pPlayerInfo->m_ClientId);
	if(Countdown >= 0)
	{
		str_format(Data.m_aName, sizeof(Data.m_aName), "%s%s%d", Data.m_ShowName ? ClientData.m_aName : "", Data.m_ShowName ? "  " : "", Countdown);
		Data.m_ShowName = true;
	}
	bool DemoTeeClanOverride = false;
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		const SDemoTeeOverride *pDemoTeeOverride = GameClient()->m_DemoTeeEditor.Override(pPlayerInfo->m_ClientId);
		if(pDemoTeeOverride != nullptr && str_comp(pDemoTeeOverride->m_aOriginalName, ClientData.m_aName) == 0)
		{
			str_copy(Data.m_aName, pDemoTeeOverride->m_aName);
			if(str_comp(pDemoTeeOverride->m_aName, pDemoTeeOverride->m_aOriginalName) != 0)
				MarkChangedDemoName(Data.m_aName, sizeof(Data.m_aName));
			str_copy(Data.m_aClan, pDemoTeeOverride->m_aClan);
			DemoTeeClanOverride = true;
		}
	}
	// bestclient
	Data.m_ShowFriendMark = Data.m_ShowName && g_Config.m_ClNamePlatesFriendMark && GameClient()->m_aClients[pPlayerInfo->m_ClientId].m_Friend;
	Data.m_ShowClientId = Data.m_ShowName && (g_Config.m_Debug || g_Config.m_ClNamePlatesIds);
	Data.m_FontSize = 18.0f + 20.0f * g_Config.m_ClNamePlatesSize / 100.0f;

	Data.m_ClientId = pPlayerInfo->m_ClientId;
	Data.m_ClientIdSeparateLine = g_Config.m_ClNamePlatesIdsSeparateLine;
	Data.m_FontSizeClientId = Data.m_ClientIdSeparateLine ? (18.0f + 20.0f * g_Config.m_ClNamePlatesIdsSize / 100.0f) : Data.m_FontSize;

	Data.m_ShowClan = Data.m_ShowName && g_Config.m_ClNamePlatesClan;
	// bestclient
	if(!DemoTeeClanOverride)
		// bestclient
		str_copy(Data.m_aClan, GameClient()->m_aClients[pPlayerInfo->m_ClientId].m_aClan);
	Data.m_FontSizeClan = 18.0f + 20.0f * g_Config.m_ClNamePlatesClanSize / 100.0f;

	Data.m_FontSizeHookStrongWeak = 18.0f + 20.0f * g_Config.m_ClNamePlatesStrongSize / 100.0f;
	Data.m_FontSizeDirection = 18.0f + 20.0f * g_Config.m_ClDirectionSize / 100.0f;
	// bestclient
	Data.m_FontSizeBClientIndicator = 18.0f + 20.0f * g_Config.m_BcClientIndicatorInNamePlateSize / 100.0f;
	// bestclient

	if(g_Config.m_ClNamePlatesAlways == 0)
		Alpha *= std::clamp(1.0f - std::pow(distance(GameClient()->m_Controls.m_aTargetPos[g_Config.m_ClDummy], Position) / 200.0f, 16.0f), 0.0f, 1.0f);
	if(OtherTeam)
		Alpha *= (float)g_Config.m_ClShowOthersAlpha / 100.0f;
	// bestclient
	if(GameClient()->m_FastPractice.Enabled() && !GameClient()->ViewSpecInfo().m_Active && !GameClient()->m_FastPractice.IsPracticeParticipant(pPlayerInfo->m_ClientId)) // bestclient
		Alpha = std::min(Alpha, 0.5f);
	// bestclient

	if(Alpha <= 0.001f)
		return;

	Data.m_Color = ColorRGBA(1.0f, 1.0f, 1.0f);
	if(g_Config.m_ClNamePlatesTeamcolors)
	{
		if(GameClient()->IsTeamPlay())
		{
			if(ClientData.m_Team == TEAM_RED)
				Data.m_Color = ColorRGBA(1.0f, 0.5f, 0.5f);
			else if(ClientData.m_Team == TEAM_BLUE)
				Data.m_Color = ColorRGBA(0.7f, 0.7f, 1.0f);
		}
		else
		{
			const int Team = GameClient()->m_Teams.Team(pPlayerInfo->m_ClientId);
			if(Team)
				Data.m_Color = GameClient()->GetDDTeamColor(Team, 0.75f);
		}
	}
	Data.m_Color.a = Alpha;

	int ShowDirectionConfig = g_Config.m_ClShowDirection;
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current())
		ShowDirectionConfig = g_Config.m_ClVideoShowDirection;
#endif
	Data.m_DirLeft = Data.m_DirJump = Data.m_DirRight = false;
	switch(ShowDirectionConfig)
	{
	case 0: // Off
		Data.m_ShowDirection = false;
		break;
	case 1: // Others
		Data.m_ShowDirection = !pPlayerInfo->m_Local;
		break;
	case 2: // Everyone
		Data.m_ShowDirection = true;
		break;
	case 3: // Only self
		Data.m_ShowDirection = pPlayerInfo->m_Local;
		break;
	default:
		dbg_assert_failed("ShowDirectionConfig invalid");
	}
	if(Data.m_ShowDirection)
	{
		if(GameClient()->m_FastPractice.IsPaused(pPlayerInfo->m_ClientId)) // bestclient
			Data.m_ShowDirection = false;
		else if(Client()->State() != IClient::STATE_DEMOPLAYBACK && // bestclient
			pPlayerInfo->m_ClientId == GameClient()->m_aLocalIds[!g_Config.m_ClDummy])
		{
			const auto &InputData = GameClient()->m_Controls.m_aInputData[!g_Config.m_ClDummy];
			Data.m_DirLeft = InputData.m_Direction == -1;
			Data.m_DirJump = InputData.m_Jump == 1;
			Data.m_DirRight = InputData.m_Direction == 1;
		}
		else if(Client()->State() != IClient::STATE_DEMOPLAYBACK && pPlayerInfo->m_Local) // Always render local input when not in demo playback
		{
			const auto &InputData = GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy];
			Data.m_DirLeft = InputData.m_Direction == -1;
			Data.m_DirJump = InputData.m_Jump == 1;
			Data.m_DirRight = InputData.m_Direction == 1;
		}
		else
		{
			const auto &Character = GameClient()->ViewCharacter(pPlayerInfo->m_ClientId); // bestclient
			Data.m_DirLeft = Character.m_Cur.m_Direction == -1;
			Data.m_DirJump = Character.m_Cur.m_Jumped & 1;
			Data.m_DirRight = Character.m_Cur.m_Direction == 1;
		}
	}

	Data.m_ShowHookStrongWeak = false;
	Data.m_HookStrongWeakState = EHookStrongWeakState::NEUTRAL;
	Data.m_ShowHookStrongWeakId = false;
	Data.m_HookStrongWeakId = 0;
	// bestclient
	Data.m_ShowBClientIndicator = g_Config.m_BcClientIndicatorInNamePlate &&
				      (!pPlayerInfo->m_Local || g_Config.m_BcClientIndicatorInNamePlateAboveSelf);
	bool IsBestClient = false;
	Data.m_ClientIndicatorImage = Data.m_ShowBClientIndicator ? GameClient()->m_ClientIndicator.PlayerIndicatorImage(pPlayerInfo->m_ClientId, &IsBestClient) : -1;
	Data.m_ShowVoiceTalking = g_Config.m_BcVoiceChatNameplateIcon != 0 &&
				  GameClient()->m_VoiceChat.IsClientTalking(pPlayerInfo->m_ClientId);
	Data.m_ShowBClientVersion = false;
	Data.m_FontSizeBClientVersion = 0.0f;
	Data.m_aBClientVersion[0] = '\0';
	if(g_Config.m_IndicatorVersion && IsBestClient)
	{
		Data.m_ShowBClientVersion = GameClient()->m_ClientIndicator.GetPlayerVersionLabel(pPlayerInfo->m_ClientId, Data.m_aBClientVersion, sizeof(Data.m_aBClientVersion));
		Data.m_FontSizeBClientVersion = std::max(10.0f, Data.m_FontSize * 0.75f);
	}
	Data.m_ShowTeeCoords = g_Config.m_BcShowTeeCoords != 0;
	Data.m_TeeCoordX100 = round_to_int(Position.x / 32.0f * 100.0f);
	Data.m_FontSizeTeeCoords = Data.m_FontSize;
	// bestclient

	const bool Following = (GameClient()->ViewSpecInfo().m_Active && !GameClient()->m_MultiViewActivated && GameClient()->ViewSpecInfo().m_SpectatorId != SPEC_FREEVIEW); // bestclient
	if(GameClient()->m_Snap.m_LocalClientId != -1 || Following)
	{
		const int SelectedId = Following ? GameClient()->ViewSpecInfo().m_SpectatorId : GameClient()->m_Snap.m_LocalClientId; // bestclient
		const CGameClient::CSnapState::CCharacterInfo &Selected = GameClient()->ViewCharacter(SelectedId); // bestclient
		const CGameClient::CSnapState::CCharacterInfo &Other = GameClient()->ViewCharacter(pPlayerInfo->m_ClientId); // bestclient

		if((Selected.m_HasExtendedData || GameClient()->m_aClients[SelectedId].m_SpecCharPresent) && Other.m_HasExtendedData)
		{
			int SelectedStrongWeakId = Selected.m_HasExtendedData ? Selected.m_ExtendedData.m_StrongWeakId : 0;
			Data.m_HookStrongWeakId = Other.m_ExtendedData.m_StrongWeakId;
			Data.m_ShowHookStrongWeakId = g_Config.m_Debug || g_Config.m_ClNamePlatesStrong == 2;
			if(SelectedId == pPlayerInfo->m_ClientId)
			{
				Data.m_ShowHookStrongWeak = Data.m_ShowHookStrongWeakId;
			}
			else
			{
				Data.m_HookStrongWeakState = SelectedStrongWeakId > Other.m_ExtendedData.m_StrongWeakId ? EHookStrongWeakState::STRONG : EHookStrongWeakState::WEAK;
				Data.m_ShowHookStrongWeak = g_Config.m_Debug || g_Config.m_ClNamePlatesStrong > 0;
			}
		}
	}

	// TClient
	if(g_Config.m_TcWarList && g_Config.m_TcWarListShowClan && GameClient()->m_WarList.GetWarData(pPlayerInfo->m_ClientId).m_WarClan)
		Data.m_ShowClan = true;
	Data.m_Local = pPlayerInfo->m_Local;

	// bestclient
	GameClient()->m_FlyingNamePlates.Update(pPlayerInfo->m_ClientId, Position);
	const vec2 RenderPos = GameClient()->m_FlyingNamePlates.GetRenderPos(pPlayerInfo->m_ClientId, Position);
	if(!GameClient()->OptimizerAllowRenderPos(RenderPos))
		return;
	// Check if the nameplate is actually on screen
	const int ClientId = pPlayerInfo->m_ClientId;
	CNamePlate &NamePlate = m_pData->m_aNamePlates[ClientId];
	const int CurTick = Client()->GameTick(g_Config.m_ClDummy);

	// bestclient
	const bool DemoPaused = Client()->State() == IClient::STATE_DEMOPLAYBACK && DemoPlayer()->BaseInfo()->m_Paused;
	const bool NeedsUpdate = DemoPaused || !NamePlate.IsInited() ||
				 (CurTick != m_pData->m_aLastUpdateTick[ClientId]) ||
				 (absolute(Alpha - m_pData->m_aLastAlpha[ClientId]) > 0.05f) ||
				 g_Config.m_BcShowTeeCoords != 0;
	// bestclient

	if(NeedsUpdate)
	{
		if(!NamePlate.IsInited())
		{
			if(m_pData->m_InitedThisFrame >= 4)
				return;
			m_pData->m_InitedThisFrame++;
		}
		m_pData->m_aLastUpdateTick[ClientId] = CurTick;
		m_pData->m_aLastAlpha[ClientId] = Alpha;
		NamePlate.Update(*GameClient(), Data);
	}
	NamePlate.Render(*GameClient(), RenderPos);
	// bestclient
}

void CNamePlates::RenderNamePlatePreview(vec2 Position, int Dummy)
{
	const float FontSize = 18.0f + 20.0f * g_Config.m_ClNamePlatesSize / 100.0f;
	const float FontSizeClan = 18.0f + 20.0f * g_Config.m_ClNamePlatesClanSize / 100.0f;

	const float FontSizeDirection = 18.0f + 20.0f * g_Config.m_ClDirectionSize / 100.0f;
	const float FontSizeHookStrongWeak = 18.0f + 20.0f * g_Config.m_ClNamePlatesStrongSize / 100.0f;
	// bestclient
	const float FontSizeBClientIndicator = 18.0f + 20.0f * g_Config.m_BcClientIndicatorInNamePlateSize / 100.0f;
	// bestclient

	CNamePlateData Data;

	Data.m_InGame = false;
	Data.m_Color = g_Config.m_ClNamePlatesTeamcolors ? GameClient()->GetDDTeamColor(13, 0.75f) : TextRender()->DefaultTextColor();
	Data.m_Color.a = 1.0f;

	Data.m_ShowName = g_Config.m_ClNamePlates || g_Config.m_ClNamePlatesOwn;
	const char *pName = Dummy == 0 ? Client()->PlayerName() : Client()->DummyName();
	str_copy(Data.m_aName, str_utf8_skip_whitespaces(pName));
	str_utf8_trim_right(Data.m_aName);
	Data.m_FontSize = FontSize;

	Data.m_ShowFriendMark = Data.m_ShowName && g_Config.m_ClNamePlatesFriendMark;

	Data.m_ShowClientId = Data.m_ShowName && (g_Config.m_Debug || g_Config.m_ClNamePlatesIds);
	Data.m_ClientId = Dummy;
	Data.m_ClientIdSeparateLine = g_Config.m_ClNamePlatesIdsSeparateLine;
	Data.m_FontSizeClientId = Data.m_ClientIdSeparateLine ? (18.0f + 20.0f * g_Config.m_ClNamePlatesIdsSize / 100.0f) : Data.m_FontSize;

	Data.m_ShowClan = Data.m_ShowName && g_Config.m_ClNamePlatesClan;
	const char *pClan = Dummy == 0 ? g_Config.m_PlayerClan : g_Config.m_ClDummyClan;
	str_copy(Data.m_aClan, str_utf8_skip_whitespaces(pClan));
	str_utf8_trim_right(Data.m_aClan);
	if(Data.m_aClan[0] == '\0')
		str_copy(Data.m_aClan, "Clan Name");
	Data.m_FontSizeClan = FontSizeClan;

	Data.m_ShowDirection = g_Config.m_ClShowDirection != 0 ? true : false;
	Data.m_DirLeft = Data.m_DirJump = Data.m_DirRight = true;
	Data.m_FontSizeDirection = FontSizeDirection;

	Data.m_FontSizeHookStrongWeak = FontSizeHookStrongWeak;
	Data.m_HookStrongWeakId = Data.m_ClientId;
	Data.m_ShowHookStrongWeakId = g_Config.m_ClNamePlatesStrong == 2;
	if(Dummy == g_Config.m_ClDummy)
	{
		Data.m_HookStrongWeakState = EHookStrongWeakState::NEUTRAL;
		Data.m_ShowHookStrongWeak = Data.m_ShowHookStrongWeakId;
	}
	else
	{
		Data.m_HookStrongWeakState = Data.m_HookStrongWeakId == 2 ? EHookStrongWeakState::STRONG : EHookStrongWeakState::WEAK;
		Data.m_ShowHookStrongWeak = g_Config.m_ClNamePlatesStrong > 0;
	}

	// TClient
	Data.m_Local = false;

	CTeeRenderInfo TeeRenderInfo;
	if(Dummy == 0)
	{
		TeeRenderInfo.Apply(GameClient()->m_Skins.Find(g_Config.m_ClPlayerSkin));
		TeeRenderInfo.ApplyColors(g_Config.m_ClPlayerUseCustomColor, g_Config.m_ClPlayerColorBody, g_Config.m_ClPlayerColorFeet);
	}
	else
	{
		TeeRenderInfo.Apply(GameClient()->m_Skins.Find(g_Config.m_ClDummySkin));
		TeeRenderInfo.ApplyColors(g_Config.m_ClDummyUseCustomColor, g_Config.m_ClDummyColorBody, g_Config.m_ClDummyColorFeet);
	}
	GameClient()->m_BestClient.ApplyClientSideSkinForSlot(TeeRenderInfo, Dummy); // bestclient
	TeeRenderInfo.m_Size = 64.0f;

	// bestclient
	Data.m_ShowBClientIndicator = g_Config.m_BcClientIndicatorInNamePlate &&
				      (Dummy != 0 || g_Config.m_BcClientIndicatorInNamePlateAboveSelf);
	Data.m_FontSizeBClientIndicator = FontSizeBClientIndicator;
	Data.m_ClientIndicatorImage = Data.m_ShowBClientIndicator ? IMAGE_BCICON : -1;
	Data.m_ShowVoiceTalking = g_Config.m_BcVoiceChatNameplateIcon != 0;
	Data.m_ShowBClientVersion = false;
	Data.m_FontSizeBClientVersion = std::max(10.0f, FontSize * 0.75f);
	Data.m_aBClientVersion[0] = '\0';
	if(g_Config.m_IndicatorVersion && Data.m_ShowBClientIndicator)
	{
		Data.m_ShowBClientVersion = true;
		str_copy(Data.m_aBClientVersion, BESTCLIENT_VERSION, sizeof(Data.m_aBClientVersion));
	}
	Data.m_ShowTeeCoords = false;
	Data.m_TeeCoordX100 = 0;
	Data.m_FontSizeTeeCoords = FontSize;
	// bestclient

	CNamePlate NamePlate(*GameClient(), Data);
	Position.y += NamePlate.Size().y / 2.0f;
	Position.y += (float)g_Config.m_ClNamePlatesOffset / 2.0f;
	// tee looking towards cursor, and it is happy when you touch it
	const vec2 DeltaPosition = Ui()->MousePos() - Position;
	const float Distance = length(DeltaPosition);
	const float InteractionDistance = 20.0f;
	const vec2 TeeDirection = Distance < InteractionDistance ? normalize(vec2(DeltaPosition.x, std::max(DeltaPosition.y, 0.5f))) : normalize(DeltaPosition);
	const int TeeEmote = Distance < InteractionDistance ? EMOTE_HAPPY : (Dummy ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes);
	const vec2 TeePos = Position;
	RenderTools()->RenderTee(CAnimState::GetIdle(), &TeeRenderInfo, TeeEmote, TeeDirection, Position);
	Position.y -= (float)g_Config.m_ClNamePlatesOffset;
	// bestclient
	if(g_Config.m_BcFlyingNamePlates)
	{
		const vec2 FlyingPos = GameClient()->m_FlyingNamePlates.PreviewPos(Position, TeeDirection);
		GameClient()->m_FlyingNamePlates.RenderPreviewRope(TeePos, FlyingPos, Data.m_Color);
		NamePlate.Render(*GameClient(), FlyingPos);
	}
	else
	{
		NamePlate.Render(*GameClient(), Position);
	}
	// bestclient
	NamePlate.Reset(*GameClient());
}

void CNamePlates::ResetNamePlates()
{
	for(CNamePlate &NamePlate : m_pData->m_aNamePlates)
		NamePlate.Reset(*GameClient());
	m_pData->ResetState();
	// bestclient
	GameClient()->m_FlyingNamePlates.OnReset();
	// bestclient
}

// bestclient
float CNamePlates::GetNamePlateOffset(int ClientId) const
{
	if(!m_pData || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return 0.0f;

	const CNamePlate &NamePlate = m_pData->m_aNamePlates[ClientId];
	if(!NamePlate.IsInited())
		return 0.0f;

	return NamePlate.Size().y;
}
// bestclient

void CNamePlates::OnRender()
{
	m_pData->m_InitedThisFrame = 0;

	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	int ShowDirection = g_Config.m_ClShowDirection;
#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current())
		ShowDirection = g_Config.m_ClVideoShowDirection;
#endif
	if(!g_Config.m_ClNamePlates && !g_Config.m_ClNamePlatesOwn && ShowDirection == 0 && !GameClient()->m_Training.Active()) // bestclient
		return;

	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		const CNetObj_PlayerInfo *pInfo = GameClient()->m_Snap.m_apPlayerInfos[i];
		if(!pInfo)
			continue;

		// Each player can also have a spectator char whose name plate is displayed independently
		const bool Practice = GameClient()->m_FastPractice.IsPracticeParticipant(i); // bestclient
		if(Practice ? GameClient()->m_FastPractice.IsSpecCharacter(i) : GameClient()->m_aClients[i].m_SpecCharPresent) // bestclient
		{
			const vec2 RenderPos = Practice ? GameClient()->m_aClients[i].m_RenderPos : GameClient()->m_aClients[i].m_SpecChar; // bestclient
			RenderNamePlateGame(RenderPos, pInfo, 0.4f);
		}
		// Only render name plates for active characters
		if(GameClient()->ViewCharacter(i).m_Active) // bestclient
		{
			// TClient
			if(GameClient()->m_aClients[i].m_IsVolleyBall)
				continue;
			// if(g_Config.m_TcRenderNameplateSpec > 0)
			//	continue;
			const vec2 RenderPos = GameClient()->m_aClients[i].m_RenderPos;
			RenderNamePlateGame(RenderPos, pInfo, 1.0f);
		}
	}
}

void CNamePlates::OnWindowResize()
{
	ResetNamePlates();
}

CNamePlates::CNamePlates() :
	m_pData(new CNamePlates::CNamePlatesData()) {}

CNamePlates::~CNamePlates()
{
	delete m_pData;
}
