/* Copyright © 2026 BestProject Team */
#ifndef GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_EDITOR_H
#define GAME_CLIENT_COMPONENTS_BESTCLIENT_TRAINING_TRAINING_EDITOR_H

#include "training_map.h"

#include <base/vmath.h>

#include <algorithm>
#include <cmath>
#include <compare>
#include <set>

class CTrainingEditor
{
public:
	enum ETool
	{
		PLAYER,
		DUMMY,
		DOOR,
		PLATFORM,
		FINISH,
		NONE
	};

	struct SObject
	{
		ETool m_Type = NONE;
		int m_Id = 0;
		auto operator<=>(const SObject &) const = default;
	};

	struct SGesture
	{
		bool m_Active = false;
		STrainingPoint m_Start;
		SObject m_Hit;
		int m_Edges = 0;
		bool m_Line = false;
	};

private:
	std::set<SObject> m_Selected;
	SObject m_SelectionAnchor;

public:
	ETool m_Tool = PLAYER;
	SGesture m_Drag;
	std::optional<STrainingDoor> m_Pending;
	std::vector<STrainingScene> m_vUndo;
	std::vector<STrainingScene> m_vRedo;
	std::optional<STrainingScene> m_Saved;

	size_t SelectionCount() const { return m_Selected.size(); }
	SObject SingleSelection() const { return m_Selected.size() == 1 ? *m_Selected.begin() : SObject{}; }
	bool IsSelected(SObject Obj) const { return m_Selected.contains(Obj); }

	void Select(SObject Obj)
	{
		m_Selected.clear();
		if(Obj.m_Type != NONE)
			m_Selected.insert(Obj);
		m_SelectionAnchor = Obj;
	}

	void SelectFromList(SObject Obj, const std::vector<SObject> &vOrder, bool Range, bool Toggle)
	{
		if(Range)
		{
			const auto Anchor = std::find(vOrder.begin(), vOrder.end(), m_SelectionAnchor);
			const auto End = std::find(vOrder.begin(), vOrder.end(), Obj);
			if(Anchor != vOrder.end() && End != vOrder.end())
			{
				if(!Toggle)
					m_Selected.clear();
				m_Selected.insert(std::min(Anchor, End), std::max(Anchor, End) + 1);
				return;
			}
		}
		if(Toggle)
		{
			if(!m_Selected.erase(Obj))
				m_Selected.insert(Obj);
			m_SelectionAnchor = Obj;
		}
		else
			Select(Obj);
	}

	static vec2 Center(STrainingPoint P) { return vec2(P.m_X + 0.5f, P.m_Y + 0.5f); }

	static vec2 End(const STrainingDoor &Door)
	{
		return Center(Door.m_Start) + vec2(std::sin(pi / 4 * Door.m_Direction), std::cos(pi / 4 * Door.m_Direction)) * Door.m_Length;
	}

	static STrainingRect Between(STrainingPoint A, STrainingPoint B)
	{
		return {std::min(A.m_X, B.m_X), std::min(A.m_Y, B.m_Y), 1 + std::abs(A.m_X - B.m_X), 1 + std::abs(A.m_Y - B.m_Y)};
	}

	static int Edges(vec2 Pos, STrainingRect Rect, float Radius)
	{
		const float X = Pos.x - Rect.m_X;
		const float Y = Pos.y - Rect.m_Y;
		if(X < -Radius || Y < -Radius || X > Rect.m_Width + Radius || Y > Rect.m_Height + Radius)
			return 0;
		const float LimitX = std::min(Rect.m_Width * 0.34f, Radius);
		const float LimitY = std::min(Rect.m_Height * 0.34f, Radius);
		return (X < LimitX ? 1 : X > Rect.m_Width - LimitX ? 2 :
								     0) |
		       (Y < LimitY ? 4 : Y > Rect.m_Height - LimitY ? 8 :
								      0);
	}

	void Begin(const STrainingScene &Scene, vec2 Pos, bool Area, float Radius = 0.28f, bool HasArea = true)
	{
		const STrainingPoint P{(int)std::floor(Pos.x), (int)std::floor(Pos.y)};
		m_Drag = {true, P, {}, 0, false};
		if(Area)
		{
			if(HasArea)
				m_Drag.m_Edges = Edges(Pos, Scene.m_Area, Radius);
			return;
		}
		if(m_Pending)
			return;
		const auto Selected = SingleSelection();
		auto Hit = [&](SObject Object, STrainingRect Rect, bool Handles) {
			if(!Rect.m_Width)
				return false;
			const int Sides = Edges(Pos, Rect, Radius);
			if(Handles ? Object != Selected || !Sides : !Rect.Contains(P))
				return false;
			m_Drag.m_Hit = Object;
			m_Drag.m_Edges = Sides;
			return true;
		};
		for(bool Handles : {true, false})
		{
			if(!Handles)
			{
				if(Scene.m_Player == P)
				{
					m_Drag.m_Hit = {PLAYER};
					break;
				}
				if(Scene.m_Dummy && Scene.m_Dummy->m_Position == P)
				{
					m_Drag.m_Hit = {DUMMY};
					break;
				}
			}
			for(const auto &Door : Scene.m_vDoors)
			{
				const SObject Pair{DOOR, Door.m_Id};
				if(Handles && Pair != Selected)
					continue;
				const vec2 A = Center(Door.m_Start), B = End(Door);
				const float T = std::clamp(dot(Pos - A, B - A) / dot(B - A, B - A), 0.0f, 1.0f);
				if(distance(Pos, A + (B - A) * T) < std::max(0.48f, Radius) && (!Handles || std::min(distance(Pos, A), distance(Pos, B)) < std::max(0.65f, Radius)))
				{
					m_Drag.m_Line = true;
					m_Drag.m_Hit = Pair;
					m_Drag.m_Edges = T < 0.5f ? 1 : 2;
					return;
				}
				if(Hit(Pair, Door.m_Zone, Handles))
					return;
			}
			if(Hit({FINISH}, Scene.m_Finish, Handles))
				return;
			for(const auto &Platform : Scene.m_vPlatforms)
				if(Hit({PLATFORM, Platform.m_Id}, Platform.m_Rect, Handles))
					return;
		}
	}

	static void Snap(STrainingDoor &Door, vec2 Target)
	{
		const vec2 Delta = Target - Center(Door.m_Start);
		Door.m_Direction = (round_to_int(std::atan2(Delta.x, Delta.y) * 4 / pi) + 8) % 8;
		Door.m_Length = std::max(1, round_to_int(length(Delta)));
	}

	template<typename T>
	static int NextId(const std::vector<T> &vObjects)
	{
		int Id = 1;
		while(std::any_of(vObjects.begin(), vObjects.end(), [&](const auto &Object) { return Object.m_Id == Id; }))
			++Id;
		return Id;
	}

	SObject Preview(STrainingScene &Scene, STrainingPoint P, bool Area) const
	{
		const auto A = m_Drag.m_Start;
		const auto Rect = Between(A, P);
		if(m_Pending)
		{
			Scene.m_vDoors.push_back(*m_Pending);
			Scene.m_vDoors.back().m_Zone = Rect;
			return {DOOR, m_Pending->m_Id};
		}
		const bool New = m_Drag.m_Hit.m_Type == NONE && (!Area || !m_Drag.m_Edges);
		SObject Obj = New ? SObject{m_Tool} : m_Drag.m_Hit;
		if(!New && A == P)
			return Obj;
		auto Resize = [&](STrainingRect &R) {
			if(New)
			{
				R = Rect;
				return;
			}
			const int Sides = m_Drag.m_Edges;
			STrainingPoint Min{R.m_X, R.m_Y};
			STrainingPoint Max{R.m_X + R.m_Width - 1, R.m_Y + R.m_Height - 1};
			if(!Sides || (Sides & 1))
				Min.m_X += P.m_X - A.m_X;
			if(!Sides || (Sides & 2))
				Max.m_X += P.m_X - A.m_X;
			if(!Sides || (Sides & 4))
				Min.m_Y += P.m_Y - A.m_Y;
			if(!Sides || (Sides & 8))
				Max.m_Y += P.m_Y - A.m_Y;
			R = Between(Min, Max);
		};
		if(Area)
		{
			Resize(Scene.m_Area);
			return {};
		}
		if(Obj.m_Type == PLAYER)
			Scene.m_Player = P;
		else if(Obj.m_Type == DUMMY)
		{
			if(!Scene.m_Dummy)
				Scene.m_Dummy.emplace();
			Scene.m_Dummy->m_Position = P;
		}
		else if(Obj.m_Type == FINISH)
			Resize(Scene.m_Finish);
		else if(Obj.m_Type == PLATFORM)
		{
			if(New)
			{
				Obj.m_Id = NextId(Scene.m_vPlatforms);
				Scene.m_vPlatforms.push_back({Obj.m_Id, Rect});
			}
			for(auto &Platform : Scene.m_vPlatforms)
				if(Platform.m_Id == Obj.m_Id)
					Resize(Platform.m_Rect);
		}
		else if(Obj.m_Type == DOOR)
		{
			if(New)
			{
				Obj.m_Id = NextId(Scene.m_vDoors);
				int Color = 0x49e5bd;
				int Hue = Color;
				while(std::any_of(Scene.m_vDoors.begin(), Scene.m_vDoors.end(), [&](const auto &D) { return D.m_Color == Color; }))
				{
					Hue = (Hue + 0x9e3779) & 0xffffff;
					Color = Hue | 0x404040;
				}
				Scene.m_vDoors.push_back({Obj.m_Id, Color, A, 0, 1, {}, false});
				Snap(Scene.m_vDoors.back(), Center(P));
			}
			else
				for(auto &Door : Scene.m_vDoors)
				{
					if(Door.m_Id != Obj.m_Id)
						continue;
					if(!m_Drag.m_Line)
						Resize(Door.m_Zone);
					else if(m_Drag.m_Edges == 2)
						Snap(Door, Center(P));
					else
					{
						const vec2 Fixed = End(Door);
						Door.m_Start = P;
						Snap(Door, Fixed);
						const vec2 Shift = Fixed - End(Door);
						Door.m_Start.m_X += round_to_int(Shift.x);
						Door.m_Start.m_Y += round_to_int(Shift.y);
					}
				}
		}
		return Obj;
	}

	void Remove(STrainingScene &Scene)
	{
		if(IsSelected({PLAYER}))
			Scene.m_Player = {};
		if(IsSelected({DUMMY}))
			Scene.m_Dummy.reset();
		if(IsSelected({FINISH}))
			Scene.m_Finish = {};
		std::erase_if(Scene.m_vPlatforms, [&](const auto &P) { return IsSelected({PLATFORM, P.m_Id}); });
		std::erase_if(Scene.m_vDoors, [&](const auto &D) { return IsSelected({DOOR, D.m_Id}); });
		Select({});
	}

	void Commit(STrainingScene &Scene, STrainingScene Next)
	{
		if(Scene == Next)
			return;
		if(m_vUndo.size() >= 64)
			m_vUndo.erase(m_vUndo.begin());
		m_vUndo.push_back(std::move(Scene));
		m_vRedo.clear();
		Scene = std::move(Next);
	}

	void History(STrainingScene &Scene, bool Redo)
	{
		auto &vFrom = Redo ? m_vRedo : m_vUndo;
		if(vFrom.empty())
			return;
		(Redo ? m_vUndo : m_vRedo).push_back(std::move(Scene));
		Scene = std::move(vFrom.back());
		vFrom.pop_back();
		Select({});
	}
};

#endif
