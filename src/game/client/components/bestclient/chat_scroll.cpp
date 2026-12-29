/* Copyright © 2026 BestProject Team */
#include "chat_scroll.h"

#include <base/str.h>
#include <base/vmath.h>

#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/bestclient/scroll_bar.h>
#include <game/client/components/chat.h>
#include <game/client/components/tclient/colored_parts.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace
{
	constexpr float CHAT_WHEEL_SCROLL_UNIT = 40.0f;
}

float CChatScroll::LineHeight(const CChat &Chat, int LineIndex, int OffsetType, float FontSize, float RealMsgPaddingY)
{
	const CChat::CLine &Line = Chat.m_aLines[((Chat.m_CurrentLine - LineIndex) + CChat::MAX_LINES) % CChat::MAX_LINES];
	float LineH = Line.m_aYOffset[OffsetType];
	if(LineH < 0.0f)
		LineH = FontSize + RealMsgPaddingY;
	return LineH;
}

float CChatScroll::MaxScrollOffset(const CChat &Chat, float Y, float HeightLimit, int OffsetType, float FontSize, float RealMsgPaddingY)
{
	float TotalHeight = 0.0f;
	for(int i = 0; i < CChat::MAX_LINES; i++)
	{
		const CChat::CLine &Line = Chat.m_aLines[((Chat.m_CurrentLine - i) + CChat::MAX_LINES) % CChat::MAX_LINES];
		if(!Line.m_Initialized)
			break;
		if(Line.m_BcSavesChat && Line.m_aText[0] == '\0')
			continue;
		TotalHeight += LineHeight(Chat, i, OffsetType, FontSize, RealMsgPaddingY);
	}

	return std::max(0.0f, TotalHeight - std::max(0.0f, Y - HeightLimit));
}

void CChatScroll::Reset(CChat &Chat)
{
	Chat.m_BacklogScrollOffset = 0.0f;
	Chat.m_BacklogScrollOffsetChange = 0.0f;
	Chat.m_ChatMaxScrollOffset = 0.0f;
	Chat.m_ScrollAnchorIndex = -1;
	Chat.m_ScrollAnchorEvicted = false;
	Chat.m_ScrollbarDragging = false;
	Chat.m_ScrollbarDragOffset = 0.0f;
	Chat.m_ActionLineIndex = -1;
	Chat.m_PrevModeActive = false;
}

void CChatScroll::OnDisableMode(CChat &Chat)
{
	Chat.m_ScrollAnchorIndex = -1;
	Chat.m_ScrollAnchorEvicted = false;
	Chat.m_BacklogScrollOffset = 0.0f;
	Chat.m_BacklogScrollOffsetChange = 0.0f;
	Chat.m_ScrollbarDragging = false;
	Chat.m_ActionLineIndex = -1;
}

void CChatScroll::OnLineAdded(CChat &Chat)
{
	if(Chat.m_ActionLineIndex == Chat.m_CurrentLine)
		Chat.m_ActionLineIndex = -1;

	if(Chat.m_ScrollAnchorIndex == Chat.m_CurrentLine)
		Chat.m_ScrollAnchorEvicted = true;
}

void CChatScroll::SaveAnchor(CChat &Chat, float ViewportHeight, int OffsetType, float FontSize, float RealMsgPaddingY)
{
	Chat.m_ScrollAnchorIndex = -1;
	Chat.m_ScrollAnchorEvicted = false;

	if(Chat.m_BacklogScrollOffset <= 0.0f)
		return;

	float Distance = Chat.m_BacklogScrollOffset + ViewportHeight;
	for(int i = 0; i < CChat::MAX_LINES; i++)
	{
		const int Index = (Chat.m_CurrentLine - i + CChat::MAX_LINES) % CChat::MAX_LINES;
		const CChat::CLine &Line = Chat.m_aLines[Index];
		if(!Line.m_Initialized)
			break;
		if(Line.m_BcSavesChat && Line.m_aText[0] == '\0')
			continue;

		const float LineH = LineHeight(Chat, i, OffsetType, FontSize, RealMsgPaddingY);
		if(LineH <= 0.0f)
			continue;

		Chat.m_ScrollAnchorIndex = Index;
		Chat.m_ScrollAnchorFraction = Distance / LineH;
		if(Distance <= LineH)
			break;
		Distance -= LineH;
	}
}

void CChatScroll::RestoreAnchor(CChat &Chat, float ViewportHeight, float MaxScroll, int OffsetType, float FontSize, float RealMsgPaddingY)
{
	if(Chat.m_ScrollAnchorIndex < 0 || Chat.m_BacklogScrollOffset <= 0.0f)
		return;

	if(!Chat.m_ScrollAnchorEvicted)
	{
		float Distance = 0.0f;
		for(int i = 0; i < CChat::MAX_LINES; i++)
		{
			const int Index = (Chat.m_CurrentLine - i + CChat::MAX_LINES) % CChat::MAX_LINES;
			const CChat::CLine &Line = Chat.m_aLines[Index];
			if(!Line.m_Initialized)
				break;

			const float LineH = Line.m_BcSavesChat && Line.m_aText[0] == '\0' ? 0.0f : LineHeight(Chat, i, OffsetType, FontSize, RealMsgPaddingY);
			if(Index == Chat.m_ScrollAnchorIndex)
			{
				const float Offset = Distance + Chat.m_ScrollAnchorFraction * LineH - ViewportHeight;
				if(std::abs(Offset - Chat.m_BacklogScrollOffset) > 0.001f || MaxScroll != Chat.m_ChatMaxScrollOffset)
					Chat.m_BacklogScrollOffset = std::clamp(Offset, 0.0f, MaxScroll);
				return;
			}
			Distance += LineH;
		}
	}

	Chat.m_BacklogScrollOffset = MaxScroll;
}

bool CChatScroll::OnInput(CChat &Chat, const IInput::CEvent &Event)
{
	if(Chat.BcGameClient()->Ui()->IsPopupOpen())
		return false;

	if(Chat.m_Mode != CChat::MODE_NONE)
		Chat.BcGameClient()->Ui()->m_AutoScroll.Request(Event);

	if(Chat.m_Mode != CChat::MODE_NONE || Chat.m_Show)
	{
		if(Event.m_Flags & IInput::FLAG_PRESS)
		{
			if(Event.m_Key == KEY_MOUSE_WHEEL_UP)
			{
				Chat.m_BacklogScrollOffsetChange += CHAT_WHEEL_SCROLL_UNIT;
				Chat.m_ActionLineIndex = -1;
				return true;
			}
			if(Event.m_Key == KEY_MOUSE_WHEEL_DOWN)
			{
				Chat.m_BacklogScrollOffsetChange -= CHAT_WHEEL_SCROLL_UNIT;
				Chat.m_ActionLineIndex = -1;
				return true;
			}
		}
	}

	return false;
}

vec2 CChatScroll::MousePos(CChat &Chat)
{
	CGameClient *pClient = Chat.BcGameClient();
	const float Height = 300.0f;
	const float Width = Height * pClient->Graphics()->ScreenAspect();
	const vec2 WindowSize(std::max(1.0f, (float)pClient->Graphics()->WindowWidth()), std::max(1.0f, (float)pClient->Graphics()->WindowHeight()));
	const vec2 UiMousePos = pClient->Ui()->UpdatedMousePos() * vec2(pClient->Ui()->Screen()->w, pClient->Ui()->Screen()->h) / WindowSize;
	const vec2 UiToChatScale(Width / pClient->Ui()->Screen()->w, Height / pClient->Ui()->Screen()->h);
	return UiMousePos * UiToChatScale;
}

std::string CChatScroll::BuildPlainTextLine(CChat &Chat, int LineIndex)
{
	const CChat::CLine &Line = Chat.m_aLines[LineIndex];
	if(Line.m_BcCopyAsLoad)
	{
		const char *pSep = nullptr;
		for(const char *pScan = Line.m_aText; (pScan = str_find(pScan, ": ")) != nullptr; pScan += 2)
			pSep = pScan;
		if(pSep && pSep[2] != '\0')
		{
			char aBuf[MAX_CHAT_LENGTH];
			str_format(aBuf, sizeof(aBuf), "/load %s", pSep + 2);
			return aBuf;
		}
	}

	CGameClient *pClient = Chat.BcGameClient();
	char aClientId[16] = "";
	if(g_Config.m_ClShowIds && Line.m_ClientId >= 0 && Line.m_aName[0] != '\0')
		pClient->FormatClientId(Line.m_ClientId, aClientId, EClientIdFormat::INDENT_AUTO);

	char aCount[12] = "";
	if(Line.m_TimesRepeated > 0)
	{
		if(Line.m_ClientId < 0)
			str_format(aCount, sizeof(aCount), "[%d] ", Line.m_TimesRepeated + 1);
		else
			str_format(aCount, sizeof(aCount), " [%d]", Line.m_TimesRepeated + 1);
	}

	bool TextHiddenByStreamer = false;
	const char *pText = Line.m_aText;
	if(g_Config.m_ClStreamerMode && Line.m_ClientId == CChat::SERVER_MSG)
	{
		if(str_startswith(Line.m_aText, "Team save in progress. You'll be able to load with '/load ") && str_endswith(Line.m_aText, "'"))
		{
			TextHiddenByStreamer = true;
			pText = "Team save in progress. You'll be able to load with '/load *** *** ***'";
		}
		else if(str_startswith(Line.m_aText, "Team save in progress. You'll be able to load with '/load") && str_endswith(Line.m_aText, "if it fails"))
		{
			TextHiddenByStreamer = true;
			pText = "Team save in progress. You'll be able to load with '/load *** *** ***' if save is successful or with '/load *** *** ***' if it fails";
		}
		else if(str_startswith(Line.m_aText, "Team successfully saved by ") && str_endswith(Line.m_aText, " to continue"))
		{
			TextHiddenByStreamer = true;
			pText = "Team successfully saved by ***. Use '/load *** *** ***' to continue";
		}
	}

	const CColoredParts ColoredParts(pText, Line.m_ClientId == CChat::CLIENT_MSG);
	pText = ColoredParts.Text();

	const char *pTranslatedError = nullptr;
	const char *pTranslatedText = nullptr;
	if(Line.m_pTranslateResponse != nullptr && Line.m_pTranslateResponse->m_Shown && Line.m_pTranslateResponse->m_Text[0])
	{
		if(TextHiddenByStreamer)
			pTranslatedError = TCLocalize("Translated text hidden due to streamer mode");
		else if(Line.m_pTranslateResponse->m_Error)
			pTranslatedError = Line.m_pTranslateResponse->m_Text;
		else
			pTranslatedText = Line.m_pTranslateResponse->m_Text;
	}

	std::string Result;
	if(Line.m_ClientId >= 0 && Line.m_aName[0] != '\0' && Line.m_Friend && g_Config.m_ClMessageFriend)
		Result += "♥ ";
	Result += aClientId;
	Result += Line.m_aName;
	if(Line.m_TimesRepeated > 0)
		Result += aCount;
	if(Line.m_ClientId >= 0 && Line.m_aName[0] != '\0')
		Result += ": ";
	if(pTranslatedText)
	{
		Result += pTranslatedText;
	}
	else if(pTranslatedError)
	{
		Result += pText;
		Result += "\n";
		Result += pTranslatedError;
	}
	else
	{
		Result += pText;
	}
	return Result;
}

void CChatScroll::MeasureHeights(CChat &Chat, float TextBegin, float FontSize, float LineWidth, float RealMsgPaddingY, float RealMsgPaddingTee, int OffsetType, bool IsScoreBoardOpen, bool ForceRecreate)
{
	CGameClient *pClient = Chat.BcGameClient();
	ITextRender *pTextRender = pClient->TextRender();

	for(int i = 0; i < CChat::MAX_LINES; i++)
	{
		CChat::CLine &Line = Chat.m_aLines[((Chat.m_CurrentLine - i) + CChat::MAX_LINES) % CChat::MAX_LINES];
		if(!Line.m_Initialized)
			break;
		if(Line.m_BcSavesChat && Line.m_aText[0] == '\0')
		{
			Line.m_aYOffset[0] = 0.0f;
			Line.m_aYOffset[1] = 0.0f;
			continue;
		}
		if(Line.m_GroupText.m_Membership)
		{
			const auto &Gradient = pClient->m_BcGradient;
			const auto *pGroup = Line.m_GroupText.m_Membership == Gradient.Membership(Line.m_ClientId) ? Gradient.Group(Line.m_ClientId, CBcNickGroup::CHAT) : nullptr;
			const bool Labels = pGroup && g_Config.m_BcServerGroupPrefixes && (!pGroup->m_Prefix.empty() || !pGroup->m_Suffix.empty());
			if(Line.m_GroupText.m_GroupRevision != (pGroup ? pGroup->m_Revision : 0) || Line.m_GroupText.m_Labels != Labels)
			{
				if(Gradient.UpdateEventText(Line.m_GroupText, Line.m_ClientId, CBcNickGroup::CHAT, Line.m_aName))
				{
					pTextRender->DeleteTextContainer(Line.m_TextContainerIndex);
					Line.m_aYOffset[0] = -1.0f;
					Line.m_aYOffset[1] = -1.0f;
				}
			}
		}
		if(Line.m_aYOffset[OffsetType] >= 0.0f && !ForceRecreate)
			continue;

		if(ForceRecreate)
		{
			pTextRender->DeleteTextContainer(Line.m_TextContainerIndex);
			Line.m_aYOffset[0] = -1.0f;
			Line.m_aYOffset[1] = -1.0f;
		}

		char aClientId[16] = "";
		if(g_Config.m_ClShowIds && Line.m_ClientId >= 0 && Line.m_aName[0] != '\0')
			pClient->FormatClientId(Line.m_ClientId, aClientId, EClientIdFormat::INDENT_AUTO);

		char aCount[12];
		if(Line.m_ClientId < 0)
			str_format(aCount, sizeof(aCount), "[%d] ", Line.m_TimesRepeated + 1);
		else
			str_format(aCount, sizeof(aCount), " [%d]", Line.m_TimesRepeated + 1);

		const char *pText = Line.m_aText;
		if(g_Config.m_ClStreamerMode && Line.m_ClientId == CChat::SERVER_MSG)
		{
			if(str_startswith(Line.m_aText, "Team save in progress. You'll be able to load with '/load ") && str_endswith(Line.m_aText, "'"))
				pText = "Team save in progress. You'll be able to load with '/load *** *** ***'";
			else if(str_startswith(Line.m_aText, "Team save in progress. You'll be able to load with '/load") && str_endswith(Line.m_aText, "if it fails"))
				pText = "Team save in progress. You'll be able to load with '/load *** *** ***' if save is successful or with '/load *** *** ***' if it fails";
			else if(str_startswith(Line.m_aText, "Team successfully saved by ") && str_endswith(Line.m_aText, " to continue"))
				pText = "Team successfully saved by ***. Use '/load *** *** ***' to continue";
		}

		const bool TextHiddenByStreamer = pText != Line.m_aText;
		const CColoredParts ColoredParts(pText, Line.m_ClientId == CChat::CLIENT_MSG);
		pText = ColoredParts.Text();

		const char *pTranslatedError = nullptr;
		const char *pTranslatedText = nullptr;
		if(Line.m_pTranslateResponse != nullptr && Line.m_pTranslateResponse->m_Shown && Line.m_pTranslateResponse->m_Text[0])
		{
			if(TextHiddenByStreamer)
				pTranslatedError = TCLocalize("Translated text hidden due to streamer mode");
			else if(Line.m_pTranslateResponse->m_Error)
				pTranslatedError = Line.m_pTranslateResponse->m_Text;
			else
				pTranslatedText = Line.m_pTranslateResponse->m_Text;
		}

		CTextCursor MeasureCursor;
		MeasureCursor.SetPosition(vec2(TextBegin, 0.0f));
		MeasureCursor.m_FontSize = FontSize;
		MeasureCursor.m_Flags = 0;
		MeasureCursor.m_LineWidth = LineWidth;
		if(Line.m_ClientId >= 0 && Line.m_aName[0] != '\0')
		{
			MeasureCursor.m_X += RealMsgPaddingTee;
			if(Line.m_Friend && g_Config.m_ClMessageFriend)
				pTextRender->TextEx(&MeasureCursor, "♥ ");
		}
		pTextRender->TextEx(&MeasureCursor, aClientId);
		pTextRender->TextEx(&MeasureCursor, Line.m_GroupText.Active() ? Line.m_GroupText.m_Text.c_str() : Line.m_aName);
		if(Line.m_TimesRepeated > 0)
			pTextRender->TextEx(&MeasureCursor, aCount);
		if(Line.m_ClientId >= 0 && Line.m_aName[0] != '\0')
			pTextRender->TextEx(&MeasureCursor, ": ");

		CTextCursor AppendCursor = MeasureCursor;
		AppendCursor.m_LongestLineWidth = 0.0f;
		if(!IsScoreBoardOpen && !g_Config.m_ClChatOld)
		{
			AppendCursor.m_StartX = MeasureCursor.m_X;
			AppendCursor.m_LineWidth -= MeasureCursor.m_LongestLineWidth;
		}
		if(pTranslatedText)
		{
			AppendCursor.m_LineCount = 1;
			AppendCursor.m_Y = AppendCursor.m_StartY;
			pTextRender->TextEx(&AppendCursor, pTranslatedText);
		}
		else if(pTranslatedError)
		{
			pTextRender->TextEx(&AppendCursor, pText);
			pTextRender->TextEx(&AppendCursor, "\n");
			AppendCursor.m_FontSize *= 0.8f;
			pTextRender->TextEx(&AppendCursor, pTranslatedError);
			AppendCursor.m_FontSize /= 0.8f;
		}
		else
			pTextRender->TextEx(&AppendCursor, pText);

		Line.m_aYOffset[OffsetType] = AppendCursor.Height() + RealMsgPaddingY;
	}
}

void CChatScroll::UpdateScrollbar(CChat &Chat, float X, float Y, float Width, float Height, float HeightLimit, int OffsetType, float FontSize, float RealMsgPaddingY, bool InteractionActive)
{
	CGameClient *pClient = Chat.BcGameClient();
	const float ViewportHeight = std::max(0.0f, Y - HeightLimit);
	const float MaxScroll = MaxScrollOffset(Chat, Y, HeightLimit, OffsetType, FontSize, RealMsgPaddingY);
	RestoreAnchor(Chat, ViewportHeight, MaxScroll, OffsetType, FontSize, RealMsgPaddingY);
	Chat.m_ChatMaxScrollOffset = MaxScroll;
	const float SmoothScrollTotal = MaxScroll + ViewportHeight;

	if(!InteractionActive)
	{
		if(!Chat.m_ScrollbarDragging)
			pClient->Ui()->DoSmoothScrollLogic(&Chat.m_BacklogScrollOffset, &Chat.m_BacklogScrollOffsetChange, ViewportHeight, SmoothScrollTotal, true);
		Chat.m_ActionLineIndex = -1;
		SaveAnchor(Chat, ViewportHeight, OffsetType, FontSize, RealMsgPaddingY);
		return;
	}

	CUIRect ScrollbarRect;
	ScrollbarRect.x = X - BestClientScrollBar::CHAT.m_Width - BestClientScrollBar::CHAT.m_OuterMargin;
	ScrollbarRect.y = HeightLimit;
	ScrollbarRect.w = BestClientScrollBar::CHAT.m_Width;
	ScrollbarRect.h = ViewportHeight;

	const vec2 ScreenPos = MousePos(Chat);
	CAutoScroll &AutoScroll = pClient->Ui()->m_AutoScroll;
	if(AutoScroll.Wants(&Chat) && MaxScroll > 0.0f && pClient->Ui()->Enabled() && !pClient->m_Menus.IsActive() && !pClient->m_Scoreboard.IsActive())
	{
		const CUIRect Log{ScrollbarRect.x, HeightLimit, X + Chat.ChatWidth() - ScrollbarRect.x, ViewportHeight};
		float Delta;
		if(AutoScroll.Update(*pClient->Ui(), &Chat, !Chat.m_ScrollbarDragging && Log.Inside(ScreenPos), false, pClient->Ui()->UpdatedMousePos(), Height, Delta))
		{
			Chat.m_ActionLineIndex = -1;
			Chat.m_BacklogScrollOffsetChange = 0.0f;
			Chat.m_BacklogScrollOffset = std::clamp(Chat.m_BacklogScrollOffset - Delta, 0.0f, MaxScroll);
		}
	}
	const bool MouseDown = !AutoScroll.Blocked(KEY_MOUSE_1) && pClient->Input()->NativeMousePressed(1);

	BestClientScrollBar::SDragState ScrollState;
	ScrollState.m_Dragging = Chat.m_ScrollbarDragging;
	ScrollState.m_DragOffset = Chat.m_ScrollbarDragOffset;
	const float PrevOffset = Chat.m_BacklogScrollOffset;
	const float NewOffset = BestClientScrollBar::DoVerticalPixels(ScrollState, ScrollbarRect, Chat.m_BacklogScrollOffset, Chat.m_ChatMaxScrollOffset, ScreenPos, MouseDown, BestClientScrollBar::CHAT);
	if(NewOffset != PrevOffset || ScrollState.m_Dragging)
		Chat.m_BacklogScrollOffsetChange = 0.0f;
	if(NewOffset != PrevOffset)
		Chat.m_ActionLineIndex = -1;
	Chat.m_BacklogScrollOffset = NewOffset;
	Chat.m_ScrollbarDragging = ScrollState.m_Dragging;
	Chat.m_ScrollbarDragOffset = ScrollState.m_DragOffset;

	if(!Chat.m_ScrollbarDragging)
		pClient->Ui()->DoSmoothScrollLogic(&Chat.m_BacklogScrollOffset, &Chat.m_BacklogScrollOffsetChange, ViewportHeight, SmoothScrollTotal, true);
	SaveAnchor(Chat, ViewportHeight, OffsetType, FontSize, RealMsgPaddingY);
}

CChatScroll::SActionFrame CChatScroll::BeginActions(CChat &Chat)
{
	SActionFrame Frame;
	if(!g_Config.m_BcChatMessageActions)
	{
		Chat.m_ActionLineIndex = -1;
		return Frame;
	}

	CGameClient *pClient = Chat.BcGameClient();
	if(pClient->Ui()->IsPopupOpen())
	{
		Chat.m_ActionLineIndex = -1;
		return Frame;
	}
	Frame.m_MousePos = MousePos(Chat);
	const CAutoScroll &AutoScroll = pClient->Ui()->m_AutoScroll;
	Frame.m_LeftClicked = !Chat.m_ScrollbarDragging && Chat.m_TranslateMessageHoverLine < 0 && !AutoScroll.Blocked(KEY_MOUSE_1) && pClient->Input()->KeyPress(KEY_MOUSE_1);
	Frame.m_RightClicked = !Chat.m_ScrollbarDragging && !AutoScroll.Blocked(KEY_MOUSE_2) && pClient->Input()->KeyPress(KEY_MOUSE_2);
	if(Chat.m_Mode != CChat::MODE_NONE && Chat.m_ActionLineIndex >= 0)
	{
		const CChat::CLine &ActionLine = Chat.m_aLines[Chat.m_ActionLineIndex];
		Frame.m_Layout = BestClientChatMessageActions::BuildLayout(Chat.m_ActionMenuPos, Chat.FontSize(), ActionLine.m_aReplyName[0] != '\0');
		Frame.m_LayoutValid = true;
	}
	Frame.m_MouseOverMenu = Frame.m_LayoutValid && BestClientChatMessageActions::PanelContains(Frame.m_Layout, Frame.m_MousePos);
	return Frame;
}

void CChatScroll::NoteLineHover(SActionFrame &Frame, CChat &Chat, int ArrayIndex, float X, float LineW, float LineRenderY, float LineH, bool InteractionActive)
{
	if(!g_Config.m_BcChatMessageActions)
		return;
	const bool InsideLine = !Frame.m_MouseOverMenu && InteractionActive && Chat.m_Mode != CChat::MODE_NONE && !Chat.m_ScrollbarDragging &&
				Frame.m_MousePos.x >= X && Frame.m_MousePos.x <= X + LineW && Frame.m_MousePos.y >= LineRenderY && Frame.m_MousePos.y <= LineRenderY + LineH;
	if(InsideLine)
		Frame.m_HotLineIndex = ArrayIndex;
}

bool CChatScroll::ShouldHighlight(const SActionFrame &Frame, const CChat &Chat, int ArrayIndex)
{
	return g_Config.m_BcChatMessageActions && Chat.m_Mode != CChat::MODE_NONE && (ArrayIndex == Frame.m_HotLineIndex || ArrayIndex == Chat.m_ActionLineIndex);
}

void CChatScroll::DrawHighlight(CChat &Chat, float X, float LineRenderY, float LineW, float LineH, float Blend)
{
	BestClientChatMessageActions::DrawMessageHighlight(Chat.BcGameClient()->Graphics(), X, LineRenderY, LineW, LineH, Chat.MessageRounding(), Blend);
}

void CChatScroll::EndActions(CChat &Chat, SActionFrame &Frame, float ModuleAlpha)
{
	if(!g_Config.m_BcChatMessageActions)
	{
		Chat.m_ActionLineIndex = -1;
		return;
	}

	CGameClient *pClient = Chat.BcGameClient();
	if(Frame.m_LayoutValid)
		BestClientChatMessageActions::Render(pClient->TextRender(), Frame.m_Layout, Frame.m_MousePos, ModuleAlpha);

	if(Chat.m_Mode == CChat::MODE_NONE || Chat.m_ScrollbarDragging)
		return;

	if(Frame.m_RightClicked)
	{
		if(Frame.m_HotLineIndex >= 0)
		{
			if(Chat.m_ActionLineIndex == Frame.m_HotLineIndex)
				Chat.m_ActionLineIndex = -1;
			else
			{
				Chat.m_ActionLineIndex = Frame.m_HotLineIndex;
				Chat.m_ActionMenuPos = Frame.m_MousePos;
			}
		}
		else if(!(Frame.m_LayoutValid && BestClientChatMessageActions::PanelContains(Frame.m_Layout, Frame.m_MousePos)))
		{
			Chat.m_ActionLineIndex = -1;
		}
	}
	else if(Frame.m_LeftClicked && Frame.m_LayoutValid)
	{
		const auto Action = BestClientChatMessageActions::HitTest(Frame.m_Layout, Frame.m_MousePos);
		if(Action == BestClientChatMessageActions::EAction::Copy && Chat.m_ActionLineIndex >= 0)
		{
			const std::string PlainText = BuildPlainTextLine(Chat, Chat.m_ActionLineIndex);
			pClient->Input()->SetClipboardText(PlainText.c_str());
			Chat.m_ActionLineIndex = -1;
		}
		else if(Action == BestClientChatMessageActions::EAction::Reply && Chat.m_ActionLineIndex >= 0)
		{
			const CChat::CLine &Line = Chat.m_aLines[Chat.m_ActionLineIndex];
			if(Line.m_aReplyName[0] != '\0')
			{
				char aPrefix[MAX_NAME_LENGTH + 2];
				str_format(aPrefix, sizeof(aPrefix), "%s: ", Line.m_aReplyName);
				const size_t PrefixLength = str_length(aPrefix);
				if(!str_startswith(Chat.m_Input.GetString(), aPrefix) && Chat.m_Input.GetLength() + PrefixLength < Chat.m_Input.GetMaxSize())
				{
					const size_t CursorOffset = Chat.m_Input.GetCursorOffset();
					Chat.m_Input.Insert(aPrefix, 0);
					Chat.m_Input.SetCursorOffset(PrefixLength + CursorOffset);
				}
			}
			Chat.m_ActionLineIndex = -1;
		}
		else if(!BestClientChatMessageActions::PanelContains(Frame.m_Layout, Frame.m_MousePos))
		{
			Chat.m_ActionLineIndex = -1;
		}
	}
}
