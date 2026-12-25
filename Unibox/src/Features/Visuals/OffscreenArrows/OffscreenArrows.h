#pragma once
#include "../../../SDK/SDK.h"
#include "../../ImGui/IndicatorCache.h"

#include <array>

#ifndef TEXTMODE
struct ImDrawList;
#endif

struct ArrowCache_t
{
	Color_t m_tColor = {};
	int m_iOffset = 0;
	float m_flMaxDistance = 0.f;
};

class COffscreenArrows
{
private:
	struct DrawArrow_t
	{
		std::array<Vec2, 3> m_aVertices = {};
		Color_t m_tColor = {};
	};

	struct DrawCache_t
	{
		std::vector<DrawArrow_t> m_vArrows = {};
	};

	void CacheArrowTo(DrawCache_t& tDrawCache, const Vec3& vFromPos, const Vec3& vToPos, Color_t tColor, int iOffset, float flMaxDistance);

	std::unordered_map<CBaseEntity*, ArrowCache_t> m_mCache = {};
	CIndicatorCache<DrawCache_t> m_tDrawCache = {};

public:
	void Store();
	void CacheDrawInfo(CTFPlayer* pLocal);
#ifndef TEXTMODE
	void Draw(ImDrawList* pDrawList);
#endif
};

ADD_FEATURE(COffscreenArrows, OffscreenArrows);