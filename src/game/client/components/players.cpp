/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "players.h"

#include <base/color.h>
#include <base/dbg.h>
#include <base/math.h>
#include <base/str.h>

#include <engine/client/enums.h>
#include <engine/demo.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <generated/client_data.h>
#include <generated/client_data7.h>
#include <generated/protocol.h>

#include <game/client/animstate.h>
#include <game/client/components/bestclient/bestclient.h> // bestclient
#include <game/client/components/bestclient/demo_tee_editor.h> // bestclient
#include <game/client/components/bestclient/jelly_tee.h> // bestclient
#include <game/client/components/controls.h>
#include <game/client/components/effects.h>
#include <game/client/components/flow.h>
#include <game/client/components/skins.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>

// TClient
#include <game/client/components/tclient/rainbow.h>
#include <game/client/prediction/entities/character.h>

static float CalculateHandAngle(vec2 Dir, float AngleOffset)
{
	const float Angle = angle(Dir);
	if(Dir.x < 0.0f)
	{
		return Angle - AngleOffset;
	}
	else
	{
		return Angle + AngleOffset;
	}
}

static vec2 CalculateHandPosition(vec2 CenterPos, vec2 Dir, vec2 PostRotOffset)
{
	vec2 DirY = vec2(-Dir.y, Dir.x);
	if(Dir.x < 0.0f)
	{
		DirY = -DirY;
	}
	return CenterPos + Dir + Dir * PostRotOffset.x + DirY * PostRotOffset.y;
}

void CPlayers::RenderHand(const CTeeRenderInfo *pInfo, vec2 CenterPos, vec2 Dir, float AngleOffset, vec2 PostRotOffset, float Alpha)
{
	const vec2 HandPos = CalculateHandPosition(CenterPos, Dir, PostRotOffset);
	const float HandAngle = CalculateHandAngle(Dir, AngleOffset);
	if(pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_HANDS).IsValid())
	{
		RenderHand7(pInfo, HandPos, HandAngle, Alpha);
	}
	else
	{
		RenderHand6(pInfo, HandPos, HandAngle, Alpha);
	}
}

void CPlayers::RenderHand7(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha)
{
	// in-game hand size is 15 when tee size is 64
	const float BaseSize = 15.0f * (pInfo->m_Size / 64.0f);
	IGraphics::CQuadItem QuadOutline(HandPos.x, HandPos.y, 2 * BaseSize, 2 * BaseSize);
	IGraphics::CQuadItem QuadHand = QuadOutline;

	Graphics()->TextureSet(pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_HANDS));
	Graphics()->QuadsBegin();
	Graphics()->SetColor(pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_HANDS].WithAlpha(Alpha));
	Graphics()->QuadsSetRotation(HandAngle);
	Graphics()->SelectSprite7(client_data7::SPRITE_TEE_HAND_OUTLINE);
	Graphics()->QuadsDraw(&QuadOutline, 1);
	Graphics()->SelectSprite7(client_data7::SPRITE_TEE_HAND);
	Graphics()->QuadsDraw(&QuadHand, 1);
	Graphics()->QuadsEnd();
	if(pInfo->m_EnchantmentTime >= 0.0f) // bestclient
		BestClientDrawGlint(Graphics(), HandPos, vec2(2 * BaseSize, 2 * BaseSize), HandAngle, pInfo->m_EnchantmentTime, Alpha, 0, &client_data7::g_pData->m_aSprites[client_data7::SPRITE_TEE_HAND]); // bestclient
}

void CPlayers::RenderHand6(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha)
{
	const CSkin::CSkinTextures *pSkinTextures = pInfo->m_CustomColoredSkin ? &pInfo->m_ColorableRenderSkin : &pInfo->m_OriginalRenderSkin;

	if(!g_Config.m_TcRainbowTees) // TClient
		Graphics()->SetColor(pInfo->m_ColorBody.WithAlpha(Alpha));
	Graphics()->QuadsSetRotation(HandAngle);
	Graphics()->TextureSet(pSkinTextures->m_HandsOutline);
	// bestclient
	const float HandScale = pInfo->m_Size / 64.0f;
	Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, NUM_WEAPONS * 2, HandPos.x, HandPos.y, HandScale, HandScale);
	Graphics()->TextureSet(pSkinTextures->m_Hands);
	Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, NUM_WEAPONS * 2 + 1, HandPos.x, HandPos.y, HandScale, HandScale);
	if(pInfo->m_EnchantmentTime >= 0.0f)
		BestClientDrawGlint(Graphics(), HandPos, vec2(20.0f, 20.0f) * HandScale, HandAngle, pInfo->m_EnchantmentTime, Alpha);
	// bestclient
}

float CPlayers::GetPlayerTargetAngle(
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	int ClientId,
	float Intra)
{
	// bestclient
	if(GameClient()->m_FastPractice.IsPracticeParticipant(ClientId) &&
		(GameClient()->m_FastPractice.Spectating() || ClientId != GameClient()->m_FastPractice.ControlledPracticeId()))
		return pPlayerChar->m_Angle / 256.0f;
	// bestclient
	if(GameClient()->PredictDummy() && GameClient()->m_aLocalIds[!g_Config.m_ClDummy] == ClientId)
	{
		const CNetObj_PlayerInput &Input = g_Config.m_ClDummyHammer ? GameClient()->m_HammerInput : GameClient()->m_DummyInput;
		return angle(vec2(Input.m_TargetX, Input.m_TargetY));
	}

	// with dummy copy, use the same angle as local player
	if((GameClient()->m_Snap.m_LocalClientId == ClientId || (GameClient()->PredictDummy() && g_Config.m_ClDummyCopyMoves && GameClient()->m_aLocalIds[!g_Config.m_ClDummy] == ClientId)) &&
		!GameClient()->ViewSpecInfo().m_Active && Client()->State() != IClient::STATE_DEMOPLAYBACK) // bestclient
	{
		// TClient
		vec2 Direction = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
		if(g_Config.m_TcScaleMouseDistance)
		{
			const int MaxDistance = g_Config.m_ClDyncam ? g_Config.m_ClDyncamMaxDistance : g_Config.m_ClMouseMaxDistance;
			if(MaxDistance > 5 && MaxDistance < 1000) // Don't scale if angle bind or reduces precision
				Direction *= 1000.0f / (float)MaxDistance;
		}
		Direction.x = (int)Direction.x;
		Direction.y = (int)Direction.y;

		return angle(Direction);
	}

	// using unpredicted angle when rendering other players in-game
	if(ClientId >= 0)
		Intra = Client()->IntraGameTick(g_Config.m_ClDummy);

	if(ClientId >= 0 && GameClient()->m_Snap.m_aCharacters[ClientId].m_HasExtendedDisplayInfo)
	{
		const CNetObj_DDNetCharacter *pExtendedData = &GameClient()->m_Snap.m_aCharacters[ClientId].m_ExtendedData;
		const CNetObj_DDNetCharacter *pPrevExtendedData = GameClient()->m_Snap.m_aCharacters[ClientId].m_pPrevExtendedData;
		if(pPrevExtendedData)
		{
			float MixX = mix((float)pPrevExtendedData->m_TargetX, (float)pExtendedData->m_TargetX, Intra);
			float MixY = mix((float)pPrevExtendedData->m_TargetY, (float)pExtendedData->m_TargetY, Intra);
			return angle(vec2(MixX, MixY));
		}
		else
		{
			return angle(vec2(pExtendedData->m_TargetX, pExtendedData->m_TargetY));
		}
	}
	else
	{
		// If the player moves their weapon through top, then change
		// the end angle by 2*Pi, so that the mix function will use the
		// short path and not the long one.
		if(pPlayerChar->m_Angle > (256.0f * pi) && pPrevChar->m_Angle < 0)
		{
			return mix((float)pPrevChar->m_Angle, (float)(pPlayerChar->m_Angle - 256.0f * 2 * pi), Intra) / 256.0f;
		}
		else if(pPlayerChar->m_Angle < 0 && pPrevChar->m_Angle > (256.0f * pi))
		{
			return mix((float)pPrevChar->m_Angle, (float)(pPlayerChar->m_Angle + 256.0f * 2 * pi), Intra) / 256.0f;
		}
		else
		{
			return mix((float)pPrevChar->m_Angle, (float)pPlayerChar->m_Angle, Intra) / 256.0f;
		}
	}
}

void CPlayers::RenderHookCollLine(
	const CScreenRect &ScreenRect,
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	int ClientId)
{
	// TClient
	if(ClientId >= 0 && GameClient()->m_aClients[ClientId].m_IsVolleyBall)
		return;

	CNetObj_Character Prev;
	CNetObj_Character Player;
	Prev = *pPrevChar;
	Player = *pPlayerChar;

	dbg_assert(in_range(ClientId, MAX_CLIENTS - 1), "invalid client id (%d)", ClientId);

	if(!GameClient()->m_GameInfo.m_AllowHookColl)
		return;

	bool Local = GameClient()->m_Snap.m_LocalClientId == ClientId;

#if defined(CONF_VIDEORECORDER)
	if(IVideo::Current() && !g_Config.m_ClVideoShowHookCollOther && !Local)
		return;
#endif

	bool Aim = (Player.m_PlayerFlags & PLAYERFLAG_AIM);
	if(!Client()->ServerCapAnyPlayerFlag())
	{
		for(int i = 0; i < NUM_DUMMIES; i++)
		{
			if(ClientId == GameClient()->m_aLocalIds[i])
			{
				Aim = GameClient()->m_Controls.m_aShowHookColl[i];
				break;
			}
		}
	}

	if(GameClient()->PredictDummy() && g_Config.m_ClDummyCopyMoves && GameClient()->m_aLocalIds[!g_Config.m_ClDummy] == ClientId)
		Aim = false; // don't use unpredicted with copy moves

	bool AlwaysRenderHookColl = (Local ? g_Config.m_ClShowHookCollOwn : g_Config.m_ClShowHookCollOther) == 2;
	bool RenderHookCollPlayer = Aim && (Local ? g_Config.m_ClShowHookCollOwn : g_Config.m_ClShowHookCollOther) > 0;
	if(Local && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		RenderHookCollPlayer = GameClient()->m_Controls.m_aShowHookColl[g_Config.m_ClDummy] && g_Config.m_ClShowHookCollOwn > 0;

	if(GameClient()->PredictDummy() && g_Config.m_ClDummyCopyMoves &&
		GameClient()->m_aLocalIds[!g_Config.m_ClDummy] == ClientId && GameClient()->m_Controls.m_aShowHookColl[g_Config.m_ClDummy] &&
		Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		RenderHookCollPlayer = g_Config.m_ClShowHookCollOther > 0;
	}

	if(!AlwaysRenderHookColl && !RenderHookCollPlayer)
		return;

	float Intra = GameClient()->m_aClients[ClientId].m_IsPredicted ? Client()->PredIntraGameTick(g_Config.m_ClDummy) : Client()->IntraGameTick(g_Config.m_ClDummy);
	float Angle = GetPlayerTargetAngle(&Prev, &Player, ClientId, Intra);

	vec2 Position = GameClient()->m_aClients[ClientId].m_RenderPos;
	vec2 Direction = direction(Angle);

	// bestclient
	if(!GameClient()->OptimizerAllowRenderPos(Position))
		return;
	// bestclient

	// When the other player isn't predicted, we don't know their tunes.
	// Use our own tunes instead. This is wrong, but a good heuristic.
	// bestclient
	const int CoreId = GameClient()->m_aClients[ClientId].m_IsPredicted ? ClientId : GameClient()->m_aLocalIds[g_Config.m_ClDummy];
	if(!in_range(CoreId, MAX_CLIENTS - 1))
		return;
	const CCharacterCore &PlayerCore = GameClient()->m_aClients[CoreId].m_Predicted;
	// bestclient
	float HookLength = PlayerCore.m_Tuning.m_HookLength;
	float HookFireSpeed = PlayerCore.m_Tuning.m_HookFireSpeed;

	// Check, if the player is outside the screen-rect
	// If the map contains hook teleports, we are out of luck since we don't know if it will enter the screen at any point.
	if(!Collision()->HasHookTeleIns())
	{
		const float MaxHookReach = HookLength + HookFireSpeed;

		if(Position.x < ScreenRect.m_TopLeft.x - (Direction.x >= 0 ? MaxHookReach : 0) ||
			Position.x > ScreenRect.m_BottomRight.x + (Direction.x <= 0 ? MaxHookReach : 0) ||
			Position.y < ScreenRect.m_TopLeft.y - (Direction.y >= 0 ? MaxHookReach : 0) ||
			Position.y > ScreenRect.m_BottomRight.y + (Direction.y <= 0 ? MaxHookReach : 0))
		{
			return;
		}
	}

	static constexpr float HOOK_START_DISTANCE = CCharacterCore::PhysicalSize() * 1.5f;

	// janky physics
	if(HookLength < HOOK_START_DISTANCE || HookFireSpeed <= 0.0f)
		return;

	vec2 QuantizedDirection = Direction;
	vec2 StartOffset = Direction * HOOK_START_DISTANCE;
	vec2 BasePos = Position;
	vec2 LineStartPos = BasePos + StartOffset;
	vec2 SegmentStartPos = LineStartPos;

	ColorRGBA HookCollColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorNoColl));
	std::vector<IGraphics::CLineItem> vLineSegments;

	const int MaxHookTicks = 5 * Client()->GameTickSpeed(); // calculating above 5 seconds is very expensive and unlikely to happen

	auto AddHookPlayerSegment = [&](const vec2 &StartPos, const vec2 &EndPos, const vec2 &HookablePlayerPosition, const vec2 &HitPos) {
		HookCollColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorTeeColl));

		// stop hookline at player circle so it looks better
		vec2 aIntersections[2];
		int NumIntersections = intersect_line_circle(StartPos, EndPos, HookablePlayerPosition, CCharacterCore::PhysicalSize() * 1.45f / 2.0f, aIntersections);
		if(NumIntersections == 2)
		{
			if(distance(Position, aIntersections[0]) < distance(Position, aIntersections[1]))
				vLineSegments.emplace_back(StartPos, aIntersections[0]);
			else
				vLineSegments.emplace_back(StartPos, aIntersections[1]);
		}
		else if(NumIntersections == 1)
		{
			vLineSegments.emplace_back(StartPos, aIntersections[0]);
		}
		else
		{
			vLineSegments.emplace_back(StartPos, HitPos);
		}
	};

	// simulate the hook into the future
	int HookTick;
	bool HookEnteredTelehook = false;
	std::optional<IGraphics::CLineItem> HookTipLineSegment;
	for(HookTick = 0; HookTick < MaxHookTicks; ++HookTick)
	{
		int Tele;
		vec2 HitPos, IntersectedPlayerPosition;
		vec2 SegmentEndPos = SegmentStartPos + QuantizedDirection * HookFireSpeed;

		// check if a hook would enter retracting state in this tick
		if(distance(BasePos, SegmentEndPos) > HookLength)
		{
			// check if the retracting hook hits a player
			if(!HookEnteredTelehook)
			{
				vec2 RetractingHookEndPos = BasePos + normalize(SegmentEndPos - BasePos) * HookLength;
				// you can't hook a player, if the hook is behind solids, however you miss the solids as well
				int Hit = Collision()->IntersectLineTeleHook(SegmentStartPos, RetractingHookEndPos, &HitPos, nullptr, &Tele);

				if(GameClient()->IntersectCharacter(SegmentStartPos, HitPos, RetractingHookEndPos, ClientId, &IntersectedPlayerPosition) != -1)
				{
					AddHookPlayerSegment(LineStartPos, SegmentEndPos, IntersectedPlayerPosition, RetractingHookEndPos);
					break;
				}

				// Retracting hooks don't go through hook teleporters
				if(Hit && Hit != TILE_TELEINHOOK)
				{
					// The hook misses the player, but also misses the solid
					vLineSegments.emplace_back(LineStartPos, SegmentStartPos);

					// The player hook misses due to a solid
					HookTipLineSegment = IGraphics::CLineItem(SegmentStartPos, HitPos);
					break;
				}

				// we are missing the player, the solid hookline stopped already, but we want this extra line segment
				// the player-hooking-hook is only longer, if we didn't go through a tele hook
				HookTipLineSegment = IGraphics::CLineItem(SegmentStartPos, RetractingHookEndPos);
			}

			// the line is too long here, and the hook retracts, use old position
			vLineSegments.emplace_back(LineStartPos, SegmentStartPos);
			break;
		}

		// check for map collisions
		int Hit = Collision()->IntersectLineTeleHook(SegmentStartPos, SegmentEndPos, &HitPos, nullptr, &Tele);

		// check if we intersect a player
		if(GameClient()->IntersectCharacter(SegmentStartPos, HitPos, SegmentEndPos, ClientId, &IntersectedPlayerPosition) != -1)
		{
			AddHookPlayerSegment(LineStartPos, HitPos, IntersectedPlayerPosition, SegmentEndPos);
			break;
		}

		// we hit nothing, continue calculating segments
		if(!Hit)
		{
			SegmentStartPos = SegmentEndPos;
			SegmentStartPos.x = round_to_int(SegmentStartPos.x);
			SegmentStartPos.y = round_to_int(SegmentStartPos.y);

			// direction is always the same after the first tick quantization
			if(HookTick == 0)
			{
				QuantizedDirection.x = round_to_int(QuantizedDirection.x * 256.0f) / 256.0f;
				QuantizedDirection.y = round_to_int(QuantizedDirection.y * 256.0f) / 256.0f;
			}
			continue;
		}

		// we hit a solid / hook stopper
		if(Hit != TILE_TELEINHOOK)
		{
			if(Hit != TILE_NOHOOK)
				HookCollColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorHookableColl));
			vLineSegments.emplace_back(LineStartPos, HitPos);
			break;
		}

		// we are hitting TILE_TELEINHOOK
		vLineSegments.emplace_back(LineStartPos, HitPos);
		HookEnteredTelehook = true;

		// check tele outs
		const std::vector<vec2> &vTeleOuts = Collision()->TeleOuts(Tele - 1);
		if(vTeleOuts.empty())
		{
			// the hook gets stuck, this is a feature or a bug
			HookCollColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorHookableColl));
			break;
		}
		else if(vTeleOuts.size() > 1)
		{
			// we don't know which teleout the hook takes, just invert the color
			HookCollColor = color_invert(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorTeeColl)));
			break;
		}

		// go through one teleout, update positions and continue
		BasePos = vTeleOuts[0];
		LineStartPos = BasePos; // make the line start in the teleporter to prevent a gap
		SegmentStartPos = BasePos + Direction * HOOK_START_DISTANCE;
		SegmentStartPos.x = round_to_int(SegmentStartPos.x);
		SegmentStartPos.y = round_to_int(SegmentStartPos.y);

		// direction is always the same after the first tick quantization
		if(HookTick == 0)
		{
			QuantizedDirection.x = round_to_int(QuantizedDirection.x * 256.0f) / 256.0f;
			QuantizedDirection.y = round_to_int(QuantizedDirection.y * 256.0f) / 256.0f;
		}
	}

	// The hook line is too expensive to calculate and didn't hit anything before, just set a straight line
	if(HookTick >= MaxHookTicks && vLineSegments.empty())
	{
		// we simply don't know if we hit anything or not
		HookCollColor = color_invert(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollColorTeeColl)));
		vLineSegments.emplace_back(LineStartPos, BasePos + QuantizedDirection * HookLength);
	}

	// add a line from the player to the start position to prevent a visual gap
	vLineSegments.emplace_back(Position, Position + StartOffset);

	if(AlwaysRenderHookColl && RenderHookCollPlayer)
	{
		// invert the hook coll colors when using cl_show_hook_coll_always and +showhookcoll is pressed
		HookCollColor = color_invert(HookCollColor);
	}

	// Render hook coll line
	const int HookCollSize = Local ? g_Config.m_ClHookCollSize : g_Config.m_ClHookCollSizeOther;

	float Alpha = GameClient()->m_FastPractice.IsOtherTeamForRender(ClientId) ? g_Config.m_ClShowOthersAlpha / 100.0f : 1.0f; // bestclient
	Alpha *= (float)g_Config.m_ClHookCollAlpha / 100;
	// bestclient
	if(ClientId >= 0 && GameClient()->m_FastPractice.Enabled() && !GameClient()->ViewSpecInfo().m_Active && !GameClient()->m_FastPractice.IsPracticeParticipant(ClientId)) // bestclient
		Alpha = std::min(Alpha, 0.5f);
	// bestclient
	if(Alpha <= 0.0f)
		return;
	ColorRGBA HookCollTipColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClHookCollTipColor, true));

	Graphics()->TextureClear();
	if(HookCollSize > 0)
	{
		std::vector<IGraphics::CFreeformItem> vLineQuadSegments;
		vLineQuadSegments.reserve(vLineSegments.size());

		float LineWidth = 0.5f + (float)(HookCollSize - 1) * 0.25f;
		const vec2 PerpToAngle = normalize(vec2(Direction.y, -Direction.x)) * GameClient()->m_Camera.m_Zoom;

		auto ConvertLineSegments = [&](const IGraphics::CLineItem &LineSegment) {
			vec2 DrawInitPos(LineSegment.m_X0, LineSegment.m_Y0);
			vec2 DrawFinishPos(LineSegment.m_X1, LineSegment.m_Y1);
			vec2 Pos0 = DrawFinishPos + PerpToAngle * -LineWidth;
			vec2 Pos1 = DrawFinishPos + PerpToAngle * LineWidth;
			vec2 Pos2 = DrawInitPos + PerpToAngle * -LineWidth;
			vec2 Pos3 = DrawInitPos + PerpToAngle * LineWidth;
			vLineQuadSegments.emplace_back(Pos0.x, Pos0.y, Pos1.x, Pos1.y, Pos2.x, Pos2.y, Pos3.x, Pos3.y);
		};

		for(const auto &LineSegment : vLineSegments)
		{
			ConvertLineSegments(LineSegment);
		}

		vLineSegments.clear();

		Graphics()->QuadsBegin();
		Graphics()->SetColor(HookCollColor.WithAlpha(Alpha));
		Graphics()->QuadsDrawFreeform(vLineQuadSegments.data(), vLineQuadSegments.size());
		if(HookTipLineSegment.has_value() && HookCollTipColor.a > 0.0f && !g_Config.m_TcRevertHookLine /*TClient*/)
		{
			vLineQuadSegments.clear();
			ConvertLineSegments(HookTipLineSegment.value());
			Graphics()->SetColor(HookCollTipColor.WithMultipliedAlpha(Alpha));
			Graphics()->QuadsDrawFreeform(vLineQuadSegments.data(), vLineQuadSegments.size());
		}
		Graphics()->QuadsEnd();
	}
	else
	{
		Graphics()->LinesBegin();
		Graphics()->SetColor(HookCollColor.WithAlpha(Alpha));
		Graphics()->LinesDraw(vLineSegments.data(), vLineSegments.size());
		if(HookTipLineSegment.has_value() && HookCollTipColor.a > 0.0f && !g_Config.m_TcRevertHookLine /*TClient*/)
		{
			Graphics()->SetColor(HookCollTipColor.WithMultipliedAlpha(Alpha));
			Graphics()->LinesDraw(&HookTipLineSegment.value(), 1);
		}
		Graphics()->LinesEnd();
	}
}

void CPlayers::RenderHook(
	const CScreenRect &ScreenRect,
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	const CTeeRenderInfo *pRenderInfo,
	int ClientId,
	float Intra)
{
	if(pPlayerChar->m_HookState <= 0)
		return;

	CNetObj_Character Prev;
	CNetObj_Character Player;
	Prev = *pPrevChar;
	Player = *pPlayerChar;

	CTeeRenderInfo RenderInfo = *pRenderInfo;

	if(BestClientShouldEnchant(GameClient(), ClientId)) // bestclient
		RenderInfo.m_EnchantmentTime = Client()->LocalTime(); // bestclient

	// bestclient
	const int TargetId = pPlayerChar->m_HookedPlayer;
	const auto &Practice = GameClient()->m_FastPractice;
	if(TargetId != -1 && (!in_range(TargetId, MAX_CLIENTS - 1) || !GameClient()->ViewCharacter(TargetId).m_Active ||
				     Practice.IsPracticeParticipant(ClientId) != Practice.IsPracticeParticipant(TargetId)))
		return;
	// bestclient

	if(ClientId >= 0)
		Intra = GameClient()->m_aClients[ClientId].m_IsPredicted ? Client()->PredIntraGameTick(g_Config.m_ClDummy) : Client()->IntraGameTick(g_Config.m_ClDummy);

	const bool OtherTeam = Practice.IsOtherTeamForRender(ClientId); // bestclient
	float Alpha = (OtherTeam || ClientId < 0) ? g_Config.m_ClShowOthersAlpha / 100.0f : 1.0f;
	if(ClientId == -2) // ghost
		Alpha = g_Config.m_ClRaceGhostAlpha / 100.0f;
	// bestclient
	if(ClientId >= 0 && GameClient()->m_FastPractice.Enabled() && !GameClient()->ViewSpecInfo().m_Active && !GameClient()->m_FastPractice.IsPracticeParticipant(ClientId)) // bestclient
		Alpha = std::min(Alpha, 0.5f);
	// bestclient

	// bestclient
	RenderInfo.m_Size = BestClientTeeRenderSize(GameClient(), ClientId);
	// bestclient

	vec2 Position;
	if(in_range(ClientId, MAX_CLIENTS - 1))
		Position = GameClient()->m_aClients[ClientId].m_RenderPos;
	else
		Position = mix(vec2(Prev.m_X, Prev.m_Y), vec2(Player.m_X, Player.m_Y), Intra);

	// draw hook
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	if(ClientId < 0)
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 0.5f);

	vec2 Pos = Position;
	vec2 HookPos;

	// bestclient
	if(TargetId == -1)
		HookPos = mix(vec2(Prev.m_HookX, Prev.m_HookY), vec2(Player.m_HookX, Player.m_HookY), Intra);
	else if(!Practice.IsPracticeParticipant(ClientId) && g_Config.m_TcSwapGhosts && Client()->State() != IClient::STATE_DEMOPLAYBACK && GameClient()->m_Snap.m_LocalClientId == ClientId)
		HookPos = GameClient()->GetSmoothPos(TargetId);
	else
		HookPos = GameClient()->m_aClients[TargetId].m_RenderPos;
	// bestclient

	if((Pos.x < ScreenRect.m_TopLeft.x && HookPos.x < ScreenRect.m_TopLeft.x) ||
		(Pos.x > ScreenRect.m_BottomRight.x && HookPos.x > ScreenRect.m_BottomRight.x) ||
		(Pos.y < ScreenRect.m_TopLeft.y && HookPos.y < ScreenRect.m_TopLeft.y) ||
		(Pos.y > ScreenRect.m_BottomRight.y && HookPos.y > ScreenRect.m_BottomRight.y))
		return;

	// bestclient
	const bool Local = GameClient()->m_Snap.m_LocalClientId == ClientId;
	if(!Local && (!GameClient()->OptimizerAllowRenderPos(Pos) || !GameClient()->OptimizerAllowRenderPos(HookPos)))
		return;
	// bestclient

	// bestclient
	if(GameClient()->m_HookRope.RenderRope(ClientId, Pos, HookPos, Player.m_HookState, Alpha))
	{
		RenderHand(&RenderInfo, Position, normalize(HookPos - Pos), -pi / 2, vec2(20, 0) * (RenderInfo.m_Size / 64.0f), Alpha); // bestclient
		return;
	}
	// bestclient

	float d = distance(Pos, HookPos);
	vec2 Dir = normalize(Pos - HookPos);

	const auto HookTextures = GameClient()->m_BestClient.HookTextures(ClientId); // bestclient
	Graphics()->TextureSet(HookTextures.m_Head); // bestclient
	Graphics()->QuadsSetRotation(angle(Dir) + pi);
	// render head
	int QuadOffset = NUM_WEAPONS * 2 + 2;
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);

	// TClient
	bool DontOthers = !g_Config.m_TcRainbowOthers && !Local;
	if(g_Config.m_TcRainbowHook && !DontOthers)
		Graphics()->SetColor(GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(Alpha));

	Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, HookPos.x, HookPos.y);

	// render chain
	++QuadOffset;
	static IGraphics::SRenderSpriteInfo s_aHookChainRenderInfo[1024];
	int HookChainCount = 0;
	for(float f = 24; f < d && HookChainCount < 1024; f += 24, ++HookChainCount)
	{
		vec2 p = HookPos + Dir * f;
		s_aHookChainRenderInfo[HookChainCount].m_Pos[0] = p.x;
		s_aHookChainRenderInfo[HookChainCount].m_Pos[1] = p.y;
		s_aHookChainRenderInfo[HookChainCount].m_Scale = 1;
		s_aHookChainRenderInfo[HookChainCount].m_Rotation = angle(Dir) + pi;
	}
	Graphics()->TextureSet(HookTextures.m_Chain); // bestclient
	Graphics()->RenderQuadContainerAsSpriteMultiple(m_WeaponEmoteQuadContainerIndex, QuadOffset, HookChainCount, s_aHookChainRenderInfo);

	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);

	if(g_Config.m_TcRainbowHook && !DontOthers)
		Graphics()->SetColor(GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(Alpha));

	// bestclient
	GameClient()->m_HookRope.RenderOverlay(ClientId, Pos, HookPos, Player.m_HookState, Alpha);
	// bestclient

	RenderHand(&RenderInfo, Position, normalize(HookPos - Pos), -pi / 2, vec2(20, 0) * (RenderInfo.m_Size / 64.0f), Alpha); // bestclient
}

void CPlayers::RenderPlayer(
	const CScreenRect &ScreenRect,
	const CNetObj_Character *pPrevChar,
	const CNetObj_Character *pPlayerChar,
	const CTeeRenderInfo *pRenderInfo,
	int ClientId,
	float Intra,
	bool RenderGhost)
{
	CNetObj_Character Prev;
	CNetObj_Character Player;
	Prev = *pPrevChar;
	Player = *pPlayerChar;

	const bool Local = GameClient()->m_Snap.m_LocalClientId == ClientId;
	const bool OtherTeam = GameClient()->m_FastPractice.IsOtherTeamForRender(ClientId); // bestclient
	const bool Spec = GameClient()->ViewSpecInfo().m_Active; // bestclient
	const bool FrozenSwappingHide = ClientId >= 0 && GameClient()->m_aClients[ClientId].m_FreezeEnd > 0 && g_Config.m_TcHideFrozenGhosts && g_Config.m_TcSwapGhosts;

	vec2 Position;
	if(in_range(ClientId, MAX_CLIENTS - 1))
	{
		if(RenderGhost && g_Config.m_TcSwapGhosts)
		{
			Position = GameClient()->GetSmoothPos(ClientId);
		}
		else if(RenderGhost)
		{
			Position = mix(
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_Y),
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_Y),
				Client()->IntraGameTick(g_Config.m_ClDummy));
		}
		else
		{
			Position = GameClient()->m_aClients[ClientId].m_RenderPos;
		}
	}
	else
		Position = mix(vec2(Prev.m_X, Prev.m_Y), vec2(Player.m_X, Player.m_Y), Intra);

	// bestclient
	if(!GameClient()->OptimizerAllowRenderPos(Position))
		return;
	// bestclient

	if(!ScreenRect.Inside(Position))
		return;

	CTeeRenderInfo RenderInfo = *pRenderInfo;
	// bestclient
	const SDemoTeeOverride *pDemoTeeOverride = ClientId >= 0 ? GameClient()->m_DemoTeeEditor.Override(ClientId) : nullptr;
	if(ClientId >= 0 && Client()->State() == IClient::STATE_DEMOPLAYBACK && pDemoTeeOverride != nullptr &&
		pDemoTeeOverride->m_OverrideAppearance &&
		str_comp(pDemoTeeOverride->m_aOriginalName, GameClient()->m_aClients[ClientId].m_aName) == 0)
	{
		if(const CSkin *pSkin = GameClient()->m_Skins.FindLocalSkin(pDemoTeeOverride->m_aSkinName))
			RenderInfo.Apply(pSkin);
		RenderInfo.m_aSixup[g_Config.m_ClDummy].Reset();
		RenderInfo.ApplyColors(pDemoTeeOverride->m_UseCustomColors, pDemoTeeOverride->m_BodyColor, pDemoTeeOverride->m_FeetColor);
	}
	// bestclient

	const bool Paused = GameClient()->IsWorldPaused() || GameClient()->IsDemoPlaybackPaused();
	// float Alpha = (OtherTeam || ClientId < 0) ? g_Config.m_ClShowOthersAlpha / 100.0f : 1.0f;

	float Alpha = 1.0f;
	if(OtherTeam || ClientId < 0)
		Alpha = g_Config.m_ClShowOthersAlpha / 100.0f;
	else if(RenderGhost)
		Alpha = FrozenSwappingHide ? 1.0f : g_Config.m_TcUnpredGhostsAlpha / 100.0f;
	else if(g_Config.m_TcShowOthersGhosts && !Local && !Spec)
		Alpha = g_Config.m_TcPredGhostsAlpha / 100.0f;

	if(!OtherTeam && g_Config.m_TcShowOthersGhosts && !Local && g_Config.m_TcUnpredOthersInFreeze && Client()->m_IsLocalFrozen && !Spec)
		Alpha = 1.0f;

	if(ClientId == -2) // ghost
		Alpha = g_Config.m_ClRaceGhostAlpha / 100.0f;
	// bestclient
	if(ClientId >= 0 && GameClient()->m_FastPractice.Enabled() && !GameClient()->ViewSpecInfo().m_Active && !GameClient()->m_FastPractice.IsPracticeParticipant(ClientId)) // bestclient
		Alpha = std::min(Alpha, 0.5f);
	// bestclient
	// TODO: snd_game_volume_others
	const float Volume = 1.0f;

	// set size
	// bestclient
	RenderInfo.m_Size = BestClientTeeRenderSize(GameClient(), ClientId);
	// bestclient

	if(ClientId >= 0)
		Intra = GameClient()->m_aClients[ClientId].m_IsPredicted ? Client()->PredIntraGameTick(g_Config.m_ClDummy) : Client()->IntraGameTick(g_Config.m_ClDummy);

	static float s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);
	static float s_LastPredIntraTick = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	if(!Paused)
	{
		s_LastGameTickTime = Client()->GameTickTime(g_Config.m_ClDummy);
		s_LastPredIntraTick = Client()->PredIntraGameTick(g_Config.m_ClDummy);
	}

	bool PredictLocalWeapons = false;
	float AttackTime = (Client()->PrevGameTick(g_Config.m_ClDummy) - Player.m_AttackTick) / (float)Client()->GameTickSpeed() + Client()->GameTickTime(g_Config.m_ClDummy);
	float LastAttackTime = (Client()->PrevGameTick(g_Config.m_ClDummy) - Player.m_AttackTick) / (float)Client()->GameTickSpeed() + s_LastGameTickTime;
	if(ClientId >= 0 && GameClient()->m_aClients[ClientId].m_IsPredictedLocal && (GameClient()->AntiPingGunfire() || GameClient()->m_FastPractice.IsPracticeParticipant(ClientId))) // bestclient
	{
		PredictLocalWeapons = true;
		AttackTime = (Client()->PredIntraGameTick(g_Config.m_ClDummy) + (Client()->PredGameTick(g_Config.m_ClDummy) - 1 - Player.m_AttackTick)) / (float)Client()->GameTickSpeed();
		LastAttackTime = (s_LastPredIntraTick + (Client()->PredGameTick(g_Config.m_ClDummy) - 1 - Player.m_AttackTick)) / (float)Client()->GameTickSpeed();
	}
	float AttackTicksPassed = AttackTime * (float)Client()->GameTickSpeed();

	float Angle = GetPlayerTargetAngle(&Prev, &Player, ClientId, Intra);

	vec2 Direction = direction(Angle);
	// bestclient
	const vec2 PrevVel = vec2(Prev.m_VelX / 256.0f, Prev.m_VelY / 256.0f);
	vec2 Vel = mix(PrevVel, vec2(Player.m_VelX / 256.0f, Player.m_VelY / 256.0f), Intra);
	// bestclient

	// TClient: render the ghost as a circle instead of a tee
	if(RenderGhost && g_Config.m_TcRenderGhostAsCircle && !FrozenSwappingHide)
	{
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		Graphics()->SetColor(RenderInfo.m_ColorBody.r, RenderInfo.m_ColorBody.g, RenderInfo.m_ColorBody.b, Alpha);
		Graphics()->DrawCircle(Position.x, Position.y, 22.0f, 24);
		Graphics()->QuadsEnd();
		return;
	}

	GameClient()->m_Flow.Add(Position, Vel * 100.0f, 10.0f);

	// TClient
	if(!RenderGhost && ClientId >= 0 && GameClient()->m_aClients[ClientId].m_IsVolleyBall)
	{
		// Update
		const float Delta = Client()->IntraGameTickSincePrev(g_Config.m_ClDummy);
		auto &ClientData = GameClient()->m_aClients[ClientId];
		ClientData.m_VolleyBallAngle += Vel.x * Delta / 64.0f;
		if(ClientData.m_VolleyBallAngle < 0.0f)
			ClientData.m_VolleyBallAngle += 2.0f * pi;
		else if(ClientData.m_VolleyBallAngle > 2.0f * pi)
			ClientData.m_VolleyBallAngle -= 2.0f * pi;
		// Render
		const CSkin *pSkin = GameClient()->m_Skins.Find(g_Config.m_TcVolleyBallBetterBallSkin);
		if(!pSkin)
			return;
		const float Size = pRenderInfo->m_Size * 1.2f;
		Graphics()->TextureSet(pSkin->m_OriginalSkin.m_BodyOutline);
		Graphics()->QuadsBegin();
		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
		IEngineGraphics::CQuadItem QuadOutline{Position.x, Position.y, Size, Size};
		Graphics()->QuadsSetRotation(ClientData.m_VolleyBallAngle);
		Graphics()->QuadsDraw(&QuadOutline, 1);
		Graphics()->QuadsEnd();
		Graphics()->TextureSet(pSkin->m_OriginalSkin.m_Body);
		Graphics()->QuadsBegin();
		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
		Graphics()->QuadsSetRotation(ClientData.m_VolleyBallAngle);
		IEngineGraphics::CQuadItem Quad{Position.x, Position.y, Size, Size};
		Graphics()->QuadsDraw(&Quad, 1);
		Graphics()->QuadsEnd();
		return;
	}

	// TClient
	if(!RenderGhost && g_Config.m_TcFakeCtfFlags > 0)
		GameClient()->m_TClient.RenderCtfFlag(Position, Alpha);

	RenderInfo.m_GotAirJump = Player.m_Jumped & 2 ? false : true;

	RenderInfo.m_FeetFlipped = false;

	bool Stationary = Player.m_VelX <= 1 && Player.m_VelX >= -1;
	bool InAir = !Collision()->CheckPoint(Player.m_X, Player.m_Y + 16);
	if(g_Config.m_TcAntiPingImproved && !Local)
		InAir = !Collision()->CheckPoint(Position.x, Position.y + 16);
	bool Running = Player.m_VelX >= 5000 || Player.m_VelX <= -5000;
	bool WantOtherDir = (Player.m_Direction == -1 && Vel.x > 0) || (Player.m_Direction == 1 && Vel.x < 0);
	bool Inactive = ClientId >= 0 && (GameClient()->m_aClients[ClientId].m_Afk || GameClient()->m_aClients[ClientId].m_Paused);
	// bestclient
	if(GameClient()->m_FastPractice.IsPracticeParticipant(ClientId))
		Inactive = GameClient()->m_FastPractice.IsPaused(ClientId);
	// bestclient

	// bestclient
	const SJellyTeeDeform JellyDeform = GameClient()->m_JellyTee.GetDeform(ClientId, PrevVel, Vel, Direction, InAir, WantOtherDir, Position);
	// bestclient

	// evaluate animation
	float WalkTime = std::fmod(Position.x, 100.0f) / 100.0f;
	float RunTime = std::fmod(Position.x, 200.0f) / 200.0f;

	// Don't do a moon walk outside the left border
	if(WalkTime < 0.0f)
		WalkTime += 1.0f;
	if(RunTime < 0.0f)
		RunTime += 1.0f;

	CAnimState State;
	State.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.0f);

	if(InAir)
	{
		State.Add(&g_pData->m_aAnimations[ANIM_INAIR], 0.0f, 1.0f); // TODO: some sort of time here
	}
	else if(Stationary)
	{
		if(Inactive)
		{
			State.Add(Direction.x < 0.0f ? &g_pData->m_aAnimations[ANIM_SIT_LEFT] : &g_pData->m_aAnimations[ANIM_SIT_RIGHT], 0.0f, 1.0f); // TODO: some sort of time here
			RenderInfo.m_FeetFlipped = true;
		}
		else
		{
			State.Add(&g_pData->m_aAnimations[ANIM_IDLE], 0.0f, 1.0f); // TODO: some sort of time here
		}
	}
	else if(!WantOtherDir)
	{
		if(Running)
			State.Add(Player.m_VelX < 0 ? &g_pData->m_aAnimations[ANIM_RUN_LEFT] : &g_pData->m_aAnimations[ANIM_RUN_RIGHT], RunTime, 1.0f);
		else
			State.Add(&g_pData->m_aAnimations[ANIM_WALK], WalkTime, 1.0f);
	}

	const float HammerAnimationTimeScale = 5.0f;
	if(Player.m_Weapon == WEAPON_HAMMER)
		State.Add(&g_pData->m_aAnimations[ANIM_HAMMER_SWING], std::clamp(LastAttackTime * HammerAnimationTimeScale, 0.0f, 1.0f), 1.0f);
	if(Player.m_Weapon == WEAPON_NINJA)
		State.Add(&g_pData->m_aAnimations[ANIM_NINJA_SWING], std::clamp(LastAttackTime * 2.0f, 0.0f, 1.0f), 1.0f);

	// do skidding
	if(!InAir && WantOtherDir && length(Vel * 50) > 500.0f)
		GameClient()->m_Effects.SkidTrail(Position, Vel, Player.m_Direction, Alpha, Volume);

	// bestclient
	const float SkinGlintTime = !RenderGhost && BestClientShouldEnchant(GameClient(), ClientId) ? Client()->LocalTime() : -1.0f;
	RenderInfo.m_EnchantmentTime = SkinGlintTime;
	// bestclient

	// draw gun
	if(Player.m_Weapon >= 0)
	{
		if(!(RenderInfo.m_TeeRenderFlags & TEE_NO_WEAPON))
		{
			ColorRGBA WeaponColor(1.0f, 1.0f, 1.0f, Alpha); // bestclient

			// TClient
			const bool DontOthers = !g_Config.m_TcRainbowOthers && !Local;
			if(g_Config.m_TcRainbowWeapon && !DontOthers)
				WeaponColor = GameClient()->m_Rainbow.m_RainbowColor.WithAlpha(Alpha); // bestclient

			if(g_Config.m_TcRenderWeaponsAsGun && (Player.m_Weapon == WEAPON_SHOTGUN || Player.m_Weapon == WEAPON_GRENADE || Player.m_Weapon == WEAPON_LASER))
			{
				if(g_Config.m_TcRenderWeaponsAsGun == 1)
				{
					if(Player.m_Weapon == WEAPON_SHOTGUN)
						WeaponColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClLaserShotgunInnerColor).WithAlpha(Alpha)); // bestclient
					if(Player.m_Weapon == WEAPON_GRENADE)
						WeaponColor = ColorRGBA(0.866666f, 0.372549f, 0.372549f).WithAlpha(Alpha); // bestclient
					if(Player.m_Weapon == WEAPON_LASER)
						WeaponColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClLaserRifleInnerColor).WithAlpha(Alpha)); // bestclient
				}
				Player.m_Weapon = WEAPON_GUN;
			}

			Graphics()->SetColor(WeaponColor); // bestclient

			// normal weapons
			int CurrentWeapon = std::clamp(Player.m_Weapon, 0, NUM_WEAPONS - 1);
			Graphics()->TextureSet(g_Config.m_BcSharedGunpacks ? GameClient()->m_BestClient.HeldWeaponTexture(ClientId, CurrentWeapon, RenderGhost) : GameClient()->m_GameSkin.m_aSpriteWeapons[CurrentWeapon]); // bestclient
			int QuadOffset = CurrentWeapon * 2 + (Direction.x < 0.0f ? 1 : 0);

			float Recoil = 0.0f;
			vec2 WeaponPosition;
			bool IsSit = Inactive && !InAir && Stationary;
			// bestclient
			const float WeaponScale = RenderInfo.m_Size / 64.0f;
			float WeaponAngle = 0.0f;
			const auto DrawWeapon = [&]() {
				Graphics()->QuadsSetRotation(WeaponAngle);
				Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, WeaponPosition.x, WeaponPosition.y, WeaponScale, WeaponScale);
				if(!RenderGhost && BestClientShouldEnchant(GameClient(), ClientId, true))
				{
					const auto &Weapon = g_pData->m_Weapons.m_aId[CurrentWeapon];
					vec2 Size;
					Graphics()->GetSpriteScale(Weapon.m_pSpriteBody, Size.x, Size.y);
					BestClientDrawGlint(Graphics(), WeaponPosition, Size * (Weapon.m_VisualSize * WeaponScale), WeaponAngle, Client()->LocalTime(), Alpha, Direction.x < 0 ? IGraphics::SPRITE_FLAG_FLIP_Y : 0, nullptr, true);
					Graphics()->SetColor(WeaponColor);
				}
			};
			// bestclient

			if(Player.m_Weapon == WEAPON_HAMMER)
			{
				// TODO: Make this less intrusive
				switch(g_Config.m_TcHammerRotatesWithCursor)
				{
				case 0:
				{
					// static position for hammer
					// bestclient
					WeaponPosition = Position + vec2(State.GetAttach()->m_X, State.GetAttach()->m_Y) * WeaponScale;
					WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety * WeaponScale;
					if(Direction.x < 0.0f)
						WeaponPosition.x -= g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx * WeaponScale;
					if(IsSit)
						WeaponPosition.y += 3.0f * WeaponScale;
					// bestclient

					// if active and attack is under way, bash stuffs
					if(!Inactive || LastAttackTime * HammerAnimationTimeScale < 1.0f)
					{
						if(Direction.x < 0.0f)
							WeaponAngle = -pi / 2.0f - State.GetAttach()->m_Angle * pi * 2.0f; // bestclient
						else
							WeaponAngle = -pi / 2.0f + State.GetAttach()->m_Angle * pi * 2.0f; // bestclient
					}
					else
						WeaponAngle = Direction.x < 0.0f ? 100.0f : 500.0f; // bestclient

					DrawWeapon(); // bestclient
					break;
				}
				case 1:
				{
					// bestclient
					WeaponPosition = Position + vec2(State.GetAttach()->m_X, State.GetAttach()->m_Y) * WeaponScale;
					WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety * WeaponScale;
					if(Direction.x < 0.0f)
						WeaponPosition.x -= g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx * WeaponScale;
					if(IsSit)
						WeaponPosition.y += 3.0f * WeaponScale;
					// bestclient

					// set rotation
					float QuadsRotation = -pi / 2.0f;
					QuadsRotation += State.GetAttach()->m_Angle * (Direction.x < 0.0f ? -1.0f : 1.0f) * pi * 2.0f;
					QuadsRotation += Angle;
					if(Direction.x < 0.0f)
						QuadsRotation += pi;

					WeaponAngle = QuadsRotation; // bestclient
					DrawWeapon(); // bestclient
					break;
				}
				case 2:
				{
					// TODO: should be an animation
					Recoil = 0;
					float a = AttackTicksPassed / 5.0f;
					if(a < 1)
						Recoil = std::sin(a * pi);
					// bestclient
					WeaponPosition = Position - Direction * (Recoil * 10.0f - 5.0f) * WeaponScale;
					if(IsSit)
						WeaponPosition.y += 3.0f * WeaponScale;
					// bestclient

					WeaponAngle = Angle + 2 * pi; // bestclient
					DrawWeapon(); // bestclient
					// bestclient
					RenderHand(&RenderInfo,
						Position + (Direction * g_pData->m_Weapons.m_aId[WEAPON_GUN].m_Offsetx - Direction * Recoil * 10.0f + vec2(0.0f, g_pData->m_Weapons.m_aId[WEAPON_GUN].m_Offsety)) * WeaponScale,
						Direction, -3 * pi / 4, vec2(-15, 4) * WeaponScale, Alpha);
					// bestclient
					break;
				}
				break;
				}
			}
			else if(Player.m_Weapon == WEAPON_NINJA)
			{
				WeaponPosition = Position;
				// bestclient
				WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety * WeaponScale;
				if(IsSit)
					WeaponPosition.y += 3.0f * WeaponScale;
				// bestclient

				if(Direction.x < 0.0f)
				{
					WeaponAngle = -pi / 2 - State.GetAttach()->m_Angle * pi * 2.0f; // bestclient
					WeaponPosition.x -= g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx * WeaponScale; // bestclient
					GameClient()->m_Effects.PowerupShine(WeaponPosition + vec2(32.0f, 0.0f) * WeaponScale, vec2(32.0f, 12.0f) * WeaponScale, Alpha); // bestclient
				}
				else
				{
					WeaponAngle = -pi / 2 + State.GetAttach()->m_Angle * pi * 2.0f; // bestclient
					GameClient()->m_Effects.PowerupShine(WeaponPosition - vec2(32.0f, 0.0f) * WeaponScale, vec2(32.0f, 12.0f) * WeaponScale, Alpha); // bestclient
				}
				DrawWeapon(); // bestclient

				// HADOKEN
				if(AttackTime <= 1.0f / 6.0f && g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles)
				{
					int IteX = rand() % g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles;
					static int s_LastIteX = IteX;
					if(Paused)
					{
						IteX = s_LastIteX;
					}
					else
					{
						s_LastIteX = IteX;
					}
					if(g_pData->m_Weapons.m_aId[CurrentWeapon].m_aSpriteMuzzles[IteX])
					{
						vec2 HadokenDirection;
						if(PredictLocalWeapons || ClientId < 0)
							HadokenDirection = vec2(pPlayerChar->m_X, pPlayerChar->m_Y) - vec2(pPrevChar->m_X, pPrevChar->m_Y);
						else
							HadokenDirection = vec2(GameClient()->ViewCharacter(ClientId).m_Cur.m_X, GameClient()->ViewCharacter(ClientId).m_Cur.m_Y) - vec2(GameClient()->ViewCharacter(ClientId).m_Prev.m_X, GameClient()->ViewCharacter(ClientId).m_Prev.m_Y); // bestclient
						float HadokenAngle = 0.0f;
						if(absolute(HadokenDirection.x) > 0.0001f || absolute(HadokenDirection.y) > 0.0001f)
						{
							HadokenDirection = normalize(HadokenDirection);
							HadokenAngle = angle(HadokenDirection);
						}
						else
						{
							HadokenDirection = vec2(1.0f, 0.0f);
						}
						Graphics()->QuadsSetRotation(HadokenAngle);
						QuadOffset = IteX * 2;
						WeaponPosition = Position;
						float OffsetX = g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleoffsetx;
						WeaponPosition -= HadokenDirection * OffsetX * WeaponScale; // bestclient
						Graphics()->TextureSet(GameClient()->m_GameSkin.m_aaSpriteWeaponsMuzzles[CurrentWeapon][IteX]);
						Graphics()->RenderQuadContainerAsSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[CurrentWeapon], QuadOffset, WeaponPosition.x, WeaponPosition.y, WeaponScale, WeaponScale); // bestclient
					}
				}
			}
			else
			{
				// TODO: should be an animation
				Recoil = 0.0f;
				float a = AttackTicksPassed / 5.0f;
				if(a < 1.0f)
					Recoil = std::sin(a * pi);
				// bestclient
				WeaponPosition = Position + Direction * (g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsetx - Recoil * 10.0f) * WeaponScale;
				WeaponPosition.y += g_pData->m_Weapons.m_aId[CurrentWeapon].m_Offsety * WeaponScale;
				if(IsSit)
					WeaponPosition.y += 3.0f * WeaponScale;
				if(Player.m_Weapon == WEAPON_GUN && g_Config.m_ClOldGunPosition)
					WeaponPosition.y -= 8.0f * WeaponScale;
				// bestclient
				WeaponAngle = State.GetAttach()->m_Angle * pi * 2.0f + Angle; // bestclient
				DrawWeapon(); // bestclient
			}

			if(Player.m_Weapon == WEAPON_GUN || Player.m_Weapon == WEAPON_SHOTGUN)
			{
				// check if we're firing stuff
				if(g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles) // prev.attackticks)
				{
					float AlphaMuzzle = 0.0f;
					if(AttackTicksPassed < g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleduration + 3.0f)
					{
						float t = AttackTicksPassed / g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleduration;
						AlphaMuzzle = mix(2.0f, 0.0f, std::clamp(t, 0.0f, 1.0f));
					}

					int IteX = rand() % g_pData->m_Weapons.m_aId[CurrentWeapon].m_NumSpriteMuzzles;
					static int s_LastIteX = IteX;
					if(Paused)
					{
						IteX = s_LastIteX;
					}
					else
					{
						s_LastIteX = IteX;
					}
					if(AlphaMuzzle > 0.0f && g_pData->m_Weapons.m_aId[CurrentWeapon].m_aSpriteMuzzles[IteX])
					{
						float OffsetY = -g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleoffsety;
						QuadOffset = IteX * 2 + (Direction.x < 0.0f ? 1 : 0);
						if(Direction.x < 0.0f)
							OffsetY = -OffsetY;

						vec2 DirectionY(-Direction.y, Direction.x);
						// bestclient
						vec2 MuzzlePos = WeaponPosition + (Direction * g_pData->m_Weapons.m_aId[CurrentWeapon].m_Muzzleoffsetx + DirectionY * OffsetY) * WeaponScale;
						Graphics()->TextureSet(GameClient()->m_GameSkin.m_aaSpriteWeaponsMuzzles[CurrentWeapon][IteX]);
						Graphics()->RenderQuadContainerAsSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[CurrentWeapon], QuadOffset, MuzzlePos.x, MuzzlePos.y, WeaponScale, WeaponScale);
						// bestclient
					}
				}
			}
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
			Graphics()->QuadsSetRotation(0.0f);

			switch(Player.m_Weapon)
			{
			// bestclient
			case WEAPON_GUN: RenderHand(&RenderInfo, WeaponPosition, Direction, -3.0f * pi / 4.0f, vec2(-15.0f, 4.0f) * WeaponScale, Alpha); break;
			case WEAPON_SHOTGUN: RenderHand(&RenderInfo, WeaponPosition, Direction, -pi / 2.0f, vec2(-5.0f, 4.0f) * WeaponScale, Alpha); break;
			case WEAPON_GRENADE:
				RenderHand(&RenderInfo, WeaponPosition, Direction, -pi / 2.0f, vec2(-4.0f, 7.0f) * WeaponScale, Alpha);
				break;
				// bestclient
			}
		}
	}

	// bestclient
	const bool IsPracticeParticipant = ClientId >= 0 && GameClient()->m_FastPractice.Active() && GameClient()->m_FastPractice.IsPracticeParticipant(ClientId);
	// bestclient
	RenderInfo.m_EnchantmentTime = -1.0f; // bestclient
	// render the "shadow" tee
	if(!IsPracticeParticipant && !RenderGhost && (g_Config.m_ClUnpredictedShadow == 3 || (Local && g_Config.m_ClUnpredictedShadow == 1) || (!Local && g_Config.m_ClUnpredictedShadow == 2)))
	{
		vec2 ShadowPosition = Position;
		if(ClientId >= 0)
			ShadowPosition = mix(
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev.m_Y),
				vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_Y),
				Client()->IntraGameTick(g_Config.m_ClDummy));

		RenderTools()->RenderTee(&State, &RenderInfo, Player.m_Emote, Direction, ShadowPosition, g_Config.m_ClUnpredictedShadowAlpha / 100.f, Local, JellyDeform.m_BodyScale, JellyDeform.m_FeetScale, JellyDeform.m_BodyAngle, JellyDeform.m_FeetAngle); // bestclient
	}

	RenderInfo.m_EnchantmentTime = SkinGlintTime; // bestclient
	if(ClientId >= 0 && ClientId == GameClient()->m_aLocalIds[0] && !RenderGhost && Client()->State() == IClient::STATE_ONLINE) // bestclient
		GameClient()->m_BestClient.AnimatedSkin().Attach(RenderInfo); // bestclient
	// bestclient
	if(g_Config.m_BcDeathShatter && !RenderGhost && in_range(ClientId, MAX_CLIENTS - 1))
		GameClient()->m_DeathShatter.Capture(ClientId, RenderInfo, State, JellyDeform, Direction, Player.m_Emote, Alpha);
	// bestclient
	RenderTools()->RenderTee(&State, &RenderInfo, Player.m_Emote, Direction, Position, Alpha, Local, JellyDeform.m_BodyScale, JellyDeform.m_FeetScale, JellyDeform.m_BodyAngle, JellyDeform.m_FeetAngle); // bestclient

	// bestclient
	if(ClientId >= 0 && Client()->State() == IClient::STATE_DEMOPLAYBACK && ClientId == GameClient()->m_DemoTeeEditor.SelectedClientId() &&
		pDemoTeeOverride != nullptr && str_comp(pDemoTeeOverride->m_aOriginalName, GameClient()->m_aClients[ClientId].m_aName) == 0)
	{
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		Graphics()->SetColor(0.42f, 0.64f, 1.0f, 0.32f);
		Graphics()->DrawCircle(Position.x, Position.y, 43.0f, 32);
		Graphics()->QuadsEnd();
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	}
	// bestclient

	// bestclient
	BestClientRenderRealHitbox(Graphics(), GameClient(), ClientId, Position);
	// bestclient

	float TeeAnimScale, TeeBaseSize;
	CRenderTools::GetRenderTeeAnimScaleAndBaseSize(&RenderInfo, TeeAnimScale, TeeBaseSize);
	vec2 BodyPos = Position + vec2(State.GetBody()->m_X, State.GetBody()->m_Y) * TeeAnimScale;
	if(RenderInfo.m_TeeRenderFlags & TEE_EFFECT_FROZEN)
	{
		GameClient()->m_Effects.FreezingFlakes(BodyPos, vec2(32, 32), Alpha);
	}
	if(RenderInfo.m_TeeRenderFlags & TEE_EFFECT_SPARKLE)
	{
		GameClient()->m_Effects.SparkleTrail(BodyPos, Alpha);
	}

	if(ClientId < 0)
		return;

	int QuadOffsetToEmoticon = NUM_WEAPONS * 2 + 2 + 2;
	if((Player.m_PlayerFlags & PLAYERFLAG_CHATTING) && (IsPracticeParticipant || !GameClient()->m_aClients[ClientId].m_Afk)) // bestclient
	{
		int CurEmoticon = (SPRITE_DOTDOT - SPRITE_OOP);
		Graphics()->TextureSet(GameClient()->m_EmoticonsSkin.m_aSpriteEmoticons[CurEmoticon]);
		int QuadOffset = QuadOffsetToEmoticon + CurEmoticon;
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
		Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Position.x + 24.f, Position.y - 40.f);

		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		Graphics()->QuadsSetRotation(0);
	}

	if(g_Config.m_ClAfkEmote && GameClient()->m_aClients[ClientId].m_Afk && ClientId != GameClient()->m_aLocalIds[!g_Config.m_ClDummy] &&
		!(GameClient()->m_FastPractice.Active() && GameClient()->m_FastPractice.IsPracticeParticipant(ClientId))) // bestclient
	{
		int CurEmoticon = (SPRITE_ZZZ - SPRITE_OOP);
		Graphics()->TextureSet(GameClient()->m_EmoticonsSkin.m_aSpriteEmoticons[CurEmoticon]);
		int QuadOffset = QuadOffsetToEmoticon + CurEmoticon;
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
		Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Position.x + 24.f, Position.y - 40.f);

		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		Graphics()->QuadsSetRotation(0);
	}

	if(!IsPracticeParticipant && g_Config.m_ClShowEmotes && !GameClient()->m_aClients[ClientId].m_EmoticonIgnore && GameClient()->m_aClients[ClientId].m_EmoticonStartTick != -1) // bestclient
	{
		float SinceStart = (Client()->GameTick(g_Config.m_ClDummy) - GameClient()->m_aClients[ClientId].m_EmoticonStartTick) + (Client()->IntraGameTickSincePrev(g_Config.m_ClDummy) - GameClient()->m_aClients[ClientId].m_EmoticonStartFraction);
		float FromEnd = (2 * Client()->GameTickSpeed()) - SinceStart;

		if(0 <= SinceStart && FromEnd > 0)
		{
			float a = 1;

			if(FromEnd < Client()->GameTickSpeed() / 5)
				a = FromEnd / (Client()->GameTickSpeed() / 5.0f);

			float h = 1;
			if(SinceStart < Client()->GameTickSpeed() / 10)
				h = SinceStart / (Client()->GameTickSpeed() / 10.0f);

			float Wiggle = 0;
			if(SinceStart < Client()->GameTickSpeed() / 5)
				Wiggle = SinceStart / (Client()->GameTickSpeed() / 5.0f);

			float WiggleAngle = std::sin(2 * pi * Wiggle);

			Graphics()->QuadsSetRotation(pi / 6 * WiggleAngle);

			Graphics()->SetColor(1.0f, 1.0f, 1.0f, a * Alpha);
			// client_datas::emoticon is an offset from the first emoticon
			int QuadOffset = QuadOffsetToEmoticon + GameClient()->m_aClients[ClientId].m_Emoticon;
			Graphics()->TextureSet(GameClient()->m_EmoticonsSkin.m_aSpriteEmoticons[GameClient()->m_aClients[ClientId].m_Emoticon]);
			Graphics()->RenderQuadContainerAsSprite(m_WeaponEmoteQuadContainerIndex, QuadOffset, Position.x, Position.y - 23.f - 32.f * h, 1.f, (64.f * h) / 64.f);

			Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
			Graphics()->QuadsSetRotation(0);
		}
	}
}

inline bool CPlayers::IsPlayerInfoAvailable(int ClientId) const
{
	// bestclient
	if(GameClient()->m_FastPractice.IsPracticeParticipant(ClientId))
		return !GameClient()->m_FastPractice.IsSpecCharacter(ClientId) && GameClient()->m_Snap.m_apPlayerInfos[ClientId] != nullptr;
	// bestclient
	return GameClient()->m_Snap.m_aCharacters[ClientId].m_Active &&
	       GameClient()->m_Snap.m_apPrevPlayerInfos[ClientId] != nullptr &&
	       GameClient()->m_Snap.m_apPlayerInfos[ClientId] != nullptr;
}

void CPlayers::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	// update render info for ninja
	CTeeRenderInfo aRenderInfo[MAX_CLIENTS];
	const bool IsTeamPlay = GameClient()->IsTeamPlay();
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		if(!IsPlayerInfoAvailable(i))
			continue;

		aRenderInfo[i] = GameClient()->m_BestClient.TeeRenderInfoForClient(i); // bestclient
		aRenderInfo[i].m_TeeRenderFlags = 0;

		bool Frozen = false;
		// bestclient
		const bool PracticeParticipant = GameClient()->m_FastPractice.Active() && GameClient()->m_FastPractice.IsPracticeParticipant(i);
		if(PracticeParticipant)
		{
			if(GameClient()->m_aClients[i].m_Predicted.m_LiveFrozen)
				aRenderInfo[i].m_TeeRenderFlags |= TEE_EFFECT_FROZEN;
			if(GameClient()->m_aClients[i].m_Predicted.m_Invincible)
				aRenderInfo[i].m_TeeRenderFlags |= TEE_EFFECT_SPARKLE;

			Frozen = GameClient()->m_FastPractice.ShouldShowPracticeFrozenSkin(i);
			if(Frozen)
				aRenderInfo[i].m_TeeRenderFlags |= TEE_EFFECT_FROZEN | TEE_NO_WEAPON;
		}
		else if(i == GameClient()->m_aLocalIds[0] || i == GameClient()->m_aLocalIds[1])
		// bestclient
		{
			if(GameClient()->m_aClients[i].m_Predicted.m_FreezeEnd != 0)
				aRenderInfo[i].m_TeeRenderFlags |= TEE_EFFECT_FROZEN | TEE_NO_WEAPON;
			if(GameClient()->m_aClients[i].m_Predicted.m_LiveFrozen)
				aRenderInfo[i].m_TeeRenderFlags |= TEE_EFFECT_FROZEN;
			if(GameClient()->m_aClients[i].m_Predicted.m_Invincible)
				aRenderInfo[i].m_TeeRenderFlags |= TEE_EFFECT_SPARKLE;

			Frozen = GameClient()->m_aClients[i].m_Predicted.m_FreezeEnd != 0;
			// bestclient
			if(g_Config.m_BcInputs != BC_INPUTS_OFF)
				Frozen = GameClient()->m_aClients[i].m_RegularPredicted.m_FreezeEnd != 0;
			// bestclient
		}
		else
		{
			if(GameClient()->m_aClients[i].m_FreezeEnd != 0)
				aRenderInfo[i].m_TeeRenderFlags |= TEE_EFFECT_FROZEN | TEE_NO_WEAPON;
			if(GameClient()->m_aClients[i].m_LiveFrozen)
				aRenderInfo[i].m_TeeRenderFlags |= TEE_EFFECT_FROZEN;
			if(GameClient()->m_aClients[i].m_Invincible)
				aRenderInfo[i].m_TeeRenderFlags |= TEE_EFFECT_SPARKLE;

			Frozen = GameClient()->m_Snap.m_aCharacters[i].m_HasExtendedData && GameClient()->m_Snap.m_aCharacters[i].m_ExtendedData.m_FreezeEnd != 0;
		}

		// TClient
		if(g_Config.m_TcFrozenKatana > 0 && Frozen)
		{
			GameClient()->m_aClients[i].m_RenderCur.m_Weapon = WEAPON_NINJA;
			aRenderInfo[i].m_TeeRenderFlags &= ~TEE_NO_WEAPON;
		}

		// bestclient
		if(!GameClient()->m_BestClient.ApplyFrozenSkin(aRenderInfo[i], Frozen) &&
			(GameClient()->m_aClients[i].m_RenderCur.m_Weapon == WEAPON_NINJA || (Frozen && !GameClient()->m_GameInfo.m_NoSkinChangeForFrozen)) && g_Config.m_ClShowNinja)
		// bestclient
		{
			// change the skin for the player to the ninja
			aRenderInfo[i].m_aSixup[g_Config.m_ClDummy].Reset();
			aRenderInfo[i].ApplySkin(NinjaTeeRenderInfo()->TeeRenderInfo());
			aRenderInfo[i].m_CustomColoredSkin = IsTeamPlay;
			if(!IsTeamPlay)
			{
				aRenderInfo[i].m_ColorBody = ColorRGBA(1, 1, 1);
				aRenderInfo[i].m_ColorFeet = ColorRGBA(1, 1, 1);

				// bestclient
				if(g_Config.m_TcColorFreeze && !GameClient()->m_BestClient.UseDefaultFreezeColor(i, Frozen))
				// bestclient
				{
					const CTeeRenderInfo &OriginalInfo = GameClient()->m_aClients[i].m_RenderInfo;
					const CTeeRenderInfo::CSixup &Sixup = OriginalInfo.m_aSixup[g_Config.m_ClDummy];
					aRenderInfo[i].m_CustomColoredSkin = true;

					if(Sixup.PartTexture(protocol7::SKINPART_BODY).IsValid())
					{
						aRenderInfo[i].m_ColorBody = Sixup.m_aUseCustomColors[protocol7::SKINPART_BODY] ? Sixup.m_aColors[protocol7::SKINPART_BODY] : Sixup.m_BloodColor;
						if(g_Config.m_TcColorFreezeFeet)
							aRenderInfo[i].m_ColorFeet = Sixup.m_aColors[protocol7::SKINPART_FEET];
					}
					else
					{
						aRenderInfo[i].m_ColorBody = OriginalInfo.m_CustomColoredSkin ? OriginalInfo.m_ColorBody : OriginalInfo.m_BloodColor;
						if(g_Config.m_TcColorFreezeFeet)
							aRenderInfo[i].m_ColorFeet = OriginalInfo.m_ColorFeet;
					}

					const float Darken = (g_Config.m_TcColorFreezeDarken / 100.0f) * 0.5f + 0.5f;
					aRenderInfo[i].m_ColorBody = ColorRGBA(aRenderInfo[i].m_ColorBody.r * Darken, aRenderInfo[i].m_ColorBody.g * Darken, aRenderInfo[i].m_ColorBody.b * Darken, 1.0);
				}
			}
		}
	}

	// get screen edges to avoid rendering offscreen
	CScreenRect ScreenRect = Graphics()->GetScreenBounds(); // bestclient
	// expand the edges to prevent popping in/out onscreen
	//
	// it is assumed that the tee, all its weapons, and emotes fit into a 200x200 box centered on the tee
	// this may need to be changed or calculated differently in the future
	constexpr float PlayerBorderBuffer = 100.0f;
	ScreenRect.Expand(PlayerBorderBuffer);

	// render everyone else's hook, then our own
	const int LocalClientId = GameClient()->m_Snap.m_LocalClientId;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(ClientId == LocalClientId || !IsPlayerInfoAvailable(ClientId))
		{
			continue;
		}
		RenderHook(ScreenRect, &GameClient()->m_aClients[ClientId].m_RenderPrev, &GameClient()->m_aClients[ClientId].m_RenderCur, &aRenderInfo[ClientId], ClientId);
	}
	if(LocalClientId != -1 && IsPlayerInfoAvailable(LocalClientId))
	{
		const CGameClient::CClientData *pLocalClientData = &GameClient()->m_aClients[LocalClientId];
		RenderHook(ScreenRect, &pLocalClientData->m_RenderPrev, &pLocalClientData->m_RenderCur, &aRenderInfo[LocalClientId], LocalClientId);
	}

	// render spectating players
	for(const auto &Client : GameClient()->m_aClients)
	{
		// bestclient
		const int ClientId = Client.ClientId();
		const bool Practice = GameClient()->m_FastPractice.IsPracticeParticipant(ClientId);
		if(Practice ? !GameClient()->m_FastPractice.IsSpecCharacter(ClientId) : !Client.m_SpecCharPresent)
			continue;
		const vec2 SpecPos = Practice ? Client.m_RenderPos : Client.m_SpecChar;
		// bestclient
		float Alpha = (GameClient()->IsOtherTeam(ClientId) || ClientId < 0) ? g_Config.m_ClShowOthersAlpha / 100.f : 1.f;
		if(ClientId == -2) // ghost
		{
			Alpha = g_Config.m_ClRaceGhostAlpha / 100.f;
		}
		// bestclient
		if(ClientId >= 0 && GameClient()->m_FastPractice.Enabled() && !GameClient()->ViewSpecInfo().m_Active && !GameClient()->m_FastPractice.IsPracticeParticipant(ClientId)) // bestclient
			Alpha = std::min(Alpha, 0.5f);
		// bestclient
		if(!ScreenRect.Inside(SpecPos)) // bestclient
			continue;
		RenderTools()->RenderTee(CAnimState::GetIdle(), &SpectatorTeeRenderInfo()->TeeRenderInfo(), EMOTE_BLINK, vec2(1, 0), SpecPos, Alpha); // bestclient
	}

	// render everyone else's tee, then either our own or the tee we are spectating.
	const int RenderLastId = (GameClient()->ViewSpecInfo().m_SpectatorId != SPEC_FREEVIEW && GameClient()->ViewSpecInfo().m_Active) ? GameClient()->ViewSpecInfo().m_SpectatorId : LocalClientId; // bestclient

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(ClientId == RenderLastId || !IsPlayerInfoAvailable(ClientId))
		{
			continue;
		}

		RenderHookCollLine(ScreenRect, &GameClient()->m_aClients[ClientId].m_RenderPrev, &GameClient()->m_aClients[ClientId].m_RenderCur, ClientId);

		const bool Frozen = GameClient()->m_aClients[ClientId].m_FreezeEnd > 0;
		const bool HideGhost = (g_Config.m_TcHideFrozenGhosts && Frozen && !g_Config.m_TcSwapGhosts) ||
				       (g_Config.m_TcUnpredOthersInFreeze && Client()->m_IsLocalFrozen);
		if(!GameClient()->m_FastPractice.IsPracticeParticipant(ClientId) && g_Config.m_TcShowOthersGhosts && !HideGhost && !GameClient()->ViewSpecInfo().m_Active && Client()->State() != IClient::STATE_DEMOPLAYBACK) // bestclient
		{
			RenderPlayer(ScreenRect, &GameClient()->m_aClients[ClientId].m_RenderPrev, &GameClient()->m_aClients[ClientId].m_RenderCur, &aRenderInfo[ClientId], ClientId, 0.0f, true);
		}
		// bestclient
		GameClient()->m_FlyingNamePlates.RenderRopeGame(GameClient()->m_aClients[ClientId].m_RenderPos, GameClient()->m_Snap.m_apPlayerInfos[ClientId], 1.0f);
		// bestclient
		RenderPlayer(ScreenRect, &GameClient()->m_aClients[ClientId].m_RenderPrev, &GameClient()->m_aClients[ClientId].m_RenderCur, &aRenderInfo[ClientId], ClientId);
	}
	if(RenderLastId != -1 && IsPlayerInfoAvailable(RenderLastId))
	{
		const CGameClient::CClientData *pClientData = &GameClient()->m_aClients[RenderLastId];
		RenderHookCollLine(ScreenRect, &pClientData->m_RenderPrev, &pClientData->m_RenderCur, RenderLastId);
		// bestclient
		GameClient()->m_FlyingNamePlates.RenderRopeGame(pClientData->m_RenderPos, GameClient()->m_Snap.m_apPlayerInfos[RenderLastId], 1.0f);
		// bestclient
		RenderPlayer(ScreenRect, &pClientData->m_RenderPrev, &pClientData->m_RenderCur, &aRenderInfo[RenderLastId], RenderLastId);
	}
}

void CPlayers::CreateNinjaTeeRenderInfo()
{
	CTeeRenderInfo NinjaTeeRenderInfo;
	NinjaTeeRenderInfo.m_Size = 64.0f;
	CSkinDescriptor NinjaSkinDescriptor;
	NinjaSkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SIX;
	str_copy(NinjaSkinDescriptor.m_aSkinName, "x_ninja");
	m_pNinjaTeeRenderInfo = GameClient()->CreateManagedTeeRenderInfo(NinjaTeeRenderInfo, NinjaSkinDescriptor);
}

void CPlayers::CreateSpectatorTeeRenderInfo()
{
	CTeeRenderInfo SpectatorTeeRenderInfo;
	SpectatorTeeRenderInfo.m_Size = 64.0f;
	CSkinDescriptor SpectatorSkinDescriptor;
	SpectatorSkinDescriptor.m_Flags |= CSkinDescriptor::FLAG_SIX;
	str_copy(SpectatorSkinDescriptor.m_aSkinName, "x_spec");
	m_pSpectatorTeeRenderInfo = GameClient()->CreateManagedTeeRenderInfo(SpectatorTeeRenderInfo, SpectatorSkinDescriptor);
}

void CPlayers::OnInit()
{
	m_WeaponEmoteQuadContainerIndex = Graphics()->CreateQuadContainer(false);

	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	for(int i = 0; i < NUM_WEAPONS; ++i)
	{
		float ScaleX, ScaleY;
		Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[i].m_pSpriteBody, ScaleX, ScaleY);
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleX, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleY);
		Graphics()->QuadsSetSubset(0, 1, 1, 0);
		Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleX, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleY);
	}
	float ScaleX, ScaleY;

	// at the end the hand
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, 20.f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, 20.f);

	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, -12.f, -8.f, 24.f, 16.f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, -12.f, -8.f, 24.f, 16.f);

	for(int i = 0; i < NUM_EMOTICONS; ++i)
	{
		Graphics()->QuadsSetSubset(0, 0, 1, 1);
		Graphics()->QuadContainerAddSprite(m_WeaponEmoteQuadContainerIndex, 64.f);
	}
	Graphics()->QuadContainerUpload(m_WeaponEmoteQuadContainerIndex);

	for(int i = 0; i < NUM_WEAPONS; ++i)
	{
		m_aWeaponSpriteMuzzleQuadContainerIndex[i] = Graphics()->CreateQuadContainer(false);
		for(int n = 0; n < g_pData->m_Weapons.m_aId[i].m_NumSpriteMuzzles; ++n)
		{
			if(g_pData->m_Weapons.m_aId[i].m_aSpriteMuzzles[n])
			{
				if(i == WEAPON_GUN || i == WEAPON_SHOTGUN)
				{
					// TODO: hardcoded for now to get the same particle size as before
					Graphics()->GetSpriteScaleImpl(96, 64, ScaleX, ScaleY);
				}
				else
				{
					Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[i].m_aSpriteMuzzles[n], ScaleX, ScaleY);
				}
			}

			float SWidth = (g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleX) * (4.0f / 3.0f);
			float SHeight = g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleY;

			Graphics()->QuadsSetSubset(0, 0, 1, 1);
			if(WEAPON_NINJA == i)
				Graphics()->QuadContainerAddSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[i], 160.f * ScaleX, 160.f * ScaleY);
			else
				Graphics()->QuadContainerAddSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[i], SWidth, SHeight);

			Graphics()->QuadsSetSubset(0, 1, 1, 0);
			if(WEAPON_NINJA == i)
				Graphics()->QuadContainerAddSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[i], 160.f * ScaleX, 160.f * ScaleY);
			else
				Graphics()->QuadContainerAddSprite(m_aWeaponSpriteMuzzleQuadContainerIndex[i], SWidth, SHeight);
		}
		Graphics()->QuadContainerUpload(m_aWeaponSpriteMuzzleQuadContainerIndex[i]);
	}

	Graphics()->QuadsSetSubset(0.f, 0.f, 1.f, 1.f);
	Graphics()->QuadsSetRotation(0.f);

	CreateNinjaTeeRenderInfo();
	CreateSpectatorTeeRenderInfo();
}
