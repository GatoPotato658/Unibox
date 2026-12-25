#include "OffscreenArrows.h"

#include "../Groups/Groups.h"

#ifndef TEXTMODE
#include "../../ImGui/IndicatorPanel.h"
#endif

void COffscreenArrows::CacheArrowTo(DrawCache_t& tDrawCache, const Vec3& vFromPos, const Vec3& vToPos, Color_t tColor, int iOffset, float flMaxDistance)
{
	tColor.a *= Math::RemapVal(vFromPos.DistTo(vToPos), flMaxDistance, flMaxDistance * 0.9f, 0.f, 1.f);
	if (!tColor.a)
		return;

	Vec2 vCenter = { H::Draw.m_nScreenW / 2.f, H::Draw.m_nScreenH / 2.f };
	Vec3 vScreen;
	if (SDK::W2S(vToPos, vScreen, true) && vCenter.x > 0.f && vCenter.y > 0.f)
	{
		float flNormDist = hypotf((vScreen.x - vCenter.x) / vCenter.x, (vScreen.y - vCenter.y) / vCenter.y);
		tColor.a *= std::clamp((flNormDist - 0.8f) / 0.2f, 0.f, 1.f);
		if (!tColor.a)
			return;
	}

	Vec3 vAngle = Math::VectorAngles({ vCenter.x - vScreen.x, vCenter.y - vScreen.y, 0 });
	const float flDeg = Math::Deg2Rad(vAngle.y);
	const float flCos = cos(flDeg);
	const float flSin = sin(flDeg);

	float flOffset = -iOffset;
	float flScale = H::Draw.IndicatorScale(25);

	Vec2 vPos = { flOffset * flCos, flOffset * flSin };
	if (fabs(vPos.x) > vCenter.x - flScale || fabs(vPos.y) > vCenter.y - flScale)
	{
		Vec2 a = { -(vCenter.x - flScale) / vPos.x, -(vCenter.y - flScale) / vPos.y };
		Vec2 b = { (vCenter.x - flScale) / vPos.x, (vCenter.y - flScale) / vPos.y };
		Vec2 c = { std::min(a.x, b.x), std::min(a.y, b.y) };
		vPos *= fabsf(std::max(c.x, c.y));
	}
	vPos += vCenter;

	Vec2 v1 = { 0, -flScale / 2 },
		v2 = { 0, flScale / 2 },
		v3 = { -flScale * sqrt(3.f) / 2, 0 };
	std::array<Vec2, 3> aVertices = {
		Vec2(vPos.x + v1.x * flCos - v1.y * flSin, vPos.y + v1.y * flCos + v1.x * flSin),
		Vec2(vPos.x + v2.x * flCos - v2.y * flSin, vPos.y + v2.y * flCos + v2.x * flSin),
		Vec2(vPos.x + v3.x * flCos - v3.y * flSin, vPos.y + v3.y * flCos + v3.x * flSin)
	};
	tDrawCache.m_vArrows.push_back({ aVertices, tColor });
}

void COffscreenArrows::Store()
{
	m_mCache.clear();
	if (!F::Groups.GroupsActive())
		return;

	auto pGroups = F::Groups.GetGroup(false);
	for (auto& [pEntity, pGroup] : *pGroups)
	{
		if (!pGroup->m_bOffscreenArrows
			|| pEntity->entindex() == I::EngineClient->GetLocalPlayer())
			continue;

		ArrowCache_t& tCache = m_mCache[pEntity];
		tCache.m_tColor = F::Groups.GetColor(pEntity, pGroup);
		tCache.m_iOffset = pGroup->m_iOffscreenArrowsOffset;
		tCache.m_flMaxDistance = pGroup->m_flOffscreenArrowsMaxDistance;
	}
}

void COffscreenArrows::CacheDrawInfo(CTFPlayer* pLocal)
{
	DrawCache_t tDrawCache = {};
	if (pLocal && !m_mCache.empty())
	{
		Vec3 vLocalPos = pLocal->GetEyePosition();
		for (auto& [pEntity, tCache] : m_mCache)
			CacheArrowTo(tDrawCache, vLocalPos, pEntity->GetCenter(), tCache.m_tColor, tCache.m_iOffset, tCache.m_flMaxDistance);
	}
	m_tDrawCache.Set(std::move(tDrawCache));
}

#ifndef TEXTMODE
void COffscreenArrows::Draw(ImDrawList* pDrawList)
{
	if (!pDrawList)
		return;

	const auto pCache = m_tDrawCache.Get();
	for (const DrawArrow_t& tArrow : pCache->m_vArrows)
	{
		const auto& [v1, v2, v3] = tArrow.m_aVertices;
		pDrawList->AddTriangleFilled({ v1.x, v1.y }, { v2.x, v2.y }, { v3.x, v3.y }, ColorToU32(tArrow.m_tColor));
	}
}
#endif
