/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_HUD_EDITOR_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_HUD_EDITOR_H

#include <game/client/component.h>
#include <game/client/components/hud_layout.h>
#include <game/client/ui.h>

class CHudEditor : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnRender() override;
	bool OnInput(const IInput::CEvent &Event) override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
	void OnStateChange(int NewState, int OldState) override;

	void Activate();
	void Deactivate();
	bool IsActive() const { return m_Active; }

private:
	static constexpr int MAX_MODULE_VISUALS = 24;

	struct SModuleVisual
	{
		HudLayout::EModule m_Module = HudLayout::MODULE_SCORE;
		CUIRect m_Rect{};
		bool m_UsesBottomAnchor = false;
		bool m_Editable = false;
		bool m_Enabled = true;
		bool m_IsFallbackPreview = false;
	};

	struct SResetAnim
	{
		HudLayout::EModule m_Module = HudLayout::MODULE_COUNT;
		CUIRect m_StartRect{};
		CUIRect m_TargetRect{};
		int m_StartScale = 100;
		int m_TargetScale = 100;
		int m_Kind = 0;
		float m_Phase = 0.0f;
	};

	static CUi::EPopupMenuFunctionResult PopupModuleSettings(void *pContext, CUIRect View, bool Active);

	bool m_Active = false;
	bool m_MouseDownLast = false;
	bool m_RightMouseDownLast = false;
	bool m_Dragging = false;
	bool m_Rotating = false;
	double m_RotationOffset = 0.0;
	int m_PlayerMode = -1;
	bool m_PlayerEnabled = false;
	bool m_PressedOnReset = false;
	HudLayout::EModule m_PressedModule = HudLayout::MODULE_COUNT;
	HudLayout::EModule m_HoveredModule = HudLayout::MODULE_COUNT;
	HudLayout::EModule m_SelectedModule = HudLayout::MODULE_COUNT;
	HudLayout::EModule m_ResizingModule = HudLayout::MODULE_COUNT;
	int m_ResizeCorner = -1;
	CUIRect m_ResizeAnchorRect{};
	int m_ResizeStartScale = 100;
	vec2 m_DragMouseOffset = vec2(0.0f, 0.0f);
	vec2 m_PressMousePos = vec2(0.0f, 0.0f);
	SPopupMenuId m_SettingsPopupId;
	bool m_PopupGrowFromRight = false;
	float m_PopupRevealPhase = 0.0f;
	bool m_SuppressCloseAnim = false;
	bool m_PopupClosing = false;
	float m_PopupClosePhase = 0.0f;
	CUIRect m_LastPopupOuterRect{};
	SResetAnim m_aResetAnims[MAX_MODULE_VISUALS];
	int m_ResetAnimCount = 0;
	CButtonContainer m_ToggleModuleButton;
	CButtonContainer m_OpacitySlider;
	CButtonContainer m_ResetPositionButton;
	CButtonContainer m_ResetScaleButton;
	CButtonContainer m_ResetSettingsButton;

	SModuleVisual GetModuleVisual(HudLayout::EModule Module) const;
	CUIRect GetFallbackModuleRect(HudLayout::EModule Module) const;
	float HudWidth() const;
	float HudHeight() const;
	bool IsEditableModule(HudLayout::EModule Module) const;
	bool IsModuleEnabled(HudLayout::EModule Module) const;
	void RenderModulePreview(const SModuleVisual &Visual) const;
	void CollectModuleVisuals(SModuleVisual *pOut, int &Count) const;
	HudLayout::EModule HitTestModule(vec2 MousePos) const;
	HudLayout::EModule HitTestResizeHandle(vec2 MousePos, int &OutCorner) const;
	void UpdateDragging(vec2 MousePos);
	void UpdateResizing(vec2 MousePos);
	void StartResetAnimation(HudLayout::EModule Module, int Kind);
	void CancelResetAnimation(HudLayout::EModule Module);
	SResetAnim *FindOrAddResetAnim(HudLayout::EModule Module);
	void UpdateResetAnimation();
	void RenderOverlay(vec2 MousePos);
	void RenderModuleOutline(const SModuleVisual &Visual, bool Hovered, bool Selected) const;
	void RenderResizeHandles(const SModuleVisual &Visual, int HoveredCorner) const;
	void RenderClosingPopupFrame() const;
	void RenderModuleLabel(const SModuleVisual &Visual) const;
	void OpenModuleSettings(const SModuleVisual &Visual);
	void ApplyDraggedPosition(HudLayout::EModule Module, const CUIRect &Rect);
	CUIRect SnapRect(const CUIRect &Rect, HudLayout::EModule DraggedModule) const;
};

#endif
