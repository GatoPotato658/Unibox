#include "NavEngine.h"
#include "PathFunnel.h"
#include "Hazards.h"
#include "BotUtils.h"
#include "Objectives.h"
#include "NavBotConfig.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <limits>
#include <unordered_map>
#include <unordered_set>

static float GetPathLowerBound(const CNavArea& tFrom, const CNavArea& tTo)
{
	const float flDx = tFrom.m_vSeCorner.x < tTo.m_vNwCorner.x
		? tTo.m_vNwCorner.x - tFrom.m_vSeCorner.x
		: tTo.m_vSeCorner.x < tFrom.m_vNwCorner.x ? tFrom.m_vNwCorner.x - tTo.m_vSeCorner.x : 0.f;
	const float flDy = tFrom.m_vSeCorner.y < tTo.m_vNwCorner.y
		? tTo.m_vNwCorner.y - tFrom.m_vSeCorner.y
		: tTo.m_vSeCorner.y < tFrom.m_vNwCorner.y ? tFrom.m_vNwCorner.y - tTo.m_vSeCorner.y : 0.f;
	const float flDz = tFrom.m_flMaxZ < tTo.m_flMinZ
		? tTo.m_flMinZ - tFrom.m_flMaxZ
		: tTo.m_flMaxZ < tFrom.m_flMinZ ? tFrom.m_flMinZ - tTo.m_flMaxZ : 0.f;
	return std::sqrt(flDx * flDx + flDy * flDy) + flDz;
}

static uint64_t MixRouteHash(uint64_t uValue)
{
	uValue ^= uValue >> 30;
	uValue *= 0xbf58476d1ce4e5b9ull;
	uValue ^= uValue >> 27;
	uValue *= 0x94d049bb133111ebull;
	return uValue ^ (uValue >> 31);
}

static float GetRouteVariation(uint64_t uSeed, uint32_t uFrom, uint32_t uTo)
{
	if (!uSeed)
		return 0.f;

	const uint64_t uHash = MixRouteHash(uSeed ^ (uint64_t(uFrom) << 32) ^ uTo);
	return static_cast<float>(uHash & 0xffffu) / 65535.f;
}

Vector GetSafePointOnArea(const CNavArea* pArea, const Vector& vPos)
{
	if (!pArea) return vPos;

	constexpr float flMargin = HALF_PLAYER_WIDTH + 2.0f;
	auto Inset = [flMargin](float flValue, float flMin, float flMax)
		{
			if (flMax - flMin <= flMargin * 2.0f)
				return (flMin + flMax) * 0.5f;
			return std::clamp(flValue, flMin + flMargin, flMax - flMargin);
		};

	const float flX = Inset(vPos.x, pArea->m_vNwCorner.x, pArea->m_vSeCorner.x);
	const float flY = Inset(vPos.y, pArea->m_vNwCorner.y, pArea->m_vSeCorner.y);
	return { flX, flY, pArea->GetZ(flX, flY) };
}

bool CMap::CanFallToNavArea(const Vector& vPos, const CNavArea& tArea)
{
	auto pLocal = H::Entities.GetLocal();
	if (!pLocal)
		return false;

	const float flNearestX = std::clamp(vPos.x, tArea.m_vNwCorner.x, tArea.m_vSeCorner.x);
	const float flNearestY = std::clamp(vPos.y, tArea.m_vNwCorner.y, tArea.m_vSeCorner.y);
	const float flAreaZ = tArea.GetZ(flNearestX, flNearestY);
	const float flDelta = vPos.z - flAreaZ;
	if (flDelta < -PLAYER_STEP_HEIGHT)
		return false;

	Vector vStart = vPos;
	vStart.z += 2.0f;
	const Vector vEnd(flNearestX, flNearestY, flAreaZ + 2.0f);
	CGameTrace trace{};
	CTraceFilterNavigation filter(pLocal);
	SDK::TraceHull(vStart, vEnd, pLocal->m_vecMins(), pLocal->m_vecMaxs(), MASK_PLAYERSOLID, &filter, &trace);
	return !trace.startsolid && !trace.allsolid
		&& (trace.fraction >= 1.0f || (std::fabs(trace.endpos.z - vEnd.z) <= PLAYER_STEP_HEIGHT
			&& trace.endpos.DistTo2DSqr(vEnd) <= HALF_PLAYER_WIDTH * HALF_PLAYER_WIDTH));
}

static float GetNearestAreaScore(const CNavArea& tArea, const Vector& vPos, bool bLocalOrigin)
{
	const float flNearestX = std::clamp(vPos.x, tArea.m_vNwCorner.x, tArea.m_vSeCorner.x);
	const float flNearestY = std::clamp(vPos.y, tArea.m_vNwCorner.y, tArea.m_vSeCorner.y);
	const float flNearestZ = tArea.GetZ(flNearestX, flNearestY);
	const float flVerticalToSurface = std::fabs(flNearestZ - vPos.z);
	const float flVerticalOutside = tArea.GetVerticalOutside(vPos);

	const float flDx = flNearestX - vPos.x;
	const float flDy = flNearestY - vPos.y;
	const float flPlanarDistSqr = flDx * flDx + flDy * flDy;

	const bool bOverlappingStrict = tArea.IsOverlapping(vPos);
	const bool bOverlapping = bLocalOrigin ? tArea.IsOverlapping(vPos, HALF_PLAYER_WIDTH) : bOverlappingStrict;
	const bool bTightOverlap = bOverlappingStrict && flVerticalOutside <= 24.0f && flVerticalToSurface <= 45.0f;

	float flScore = flPlanarDistSqr + (flVerticalToSurface * flVerticalToSurface * 6.0f) + (flVerticalOutside * flVerticalOutside * (bLocalOrigin ? 18.0f : 10.0f));
	if (bOverlapping) flScore *= bLocalOrigin ? 0.45f : 0.7f;
	if (bTightOverlap) flScore *= 0.15f;
	else if (bLocalOrigin && bOverlapping && flVerticalOutside > PLAYER_JUMP_HEIGHT)
		flScore += flVerticalOutside * flVerticalOutside * 8.0f;

	if (bLocalOrigin)
	{
		const float flDelta = vPos.z - flNearestZ;
		if (flDelta < -PLAYER_STEP_HEIGHT)
			flScore += flDelta * flDelta * 28.0f;
		else if (flDelta < -6.0f)
			flScore += flDelta * flDelta * 10.0f;
	}

	return flScore;
}

int CMap::Solve(CNavArea* pStart, CNavArea* pEnd, const SolveContext& tCtx, std::vector<CNavArea*>& vOutPath, float* pflCost)
{
	vOutPath.clear();

	if (!IsAreaValid(pStart) || !IsAreaValid(pEnd)) return 2;

	if (pStart == pEnd)
	{
		vOutPath.push_back(pStart);
		if (pflCost) *pflCost = 0.f;
		return 3;
	}

	if (m_vPathNodes.size() != m_navfile.m_vAreas.size())
		m_vPathNodes.assign(m_navfile.m_vAreas.size(), {});

	m_iQueryId++;

	const size_t uStartIdx = GetAreaIndex(pStart);
	const size_t uEndIdx = GetAreaIndex(pEnd);
	constexpr uint32_t uSpawnFlags = TF_NAV_SPAWN_ROOM_ANY;
	const bool bSkipSpawn = !(pStart->m_iTFAttributeFlags & uSpawnFlags) && !(pEnd->m_iTFAttributeFlags & uSpawnFlags);

	PathNode_t& tStart = m_vPathNodes[uStartIdx];
	tStart.m_g = 0.f;
	tStart.m_f = GetPathLowerBound(*pStart, *pEnd);
	tStart.m_pParent = nullptr;
	tStart.m_iQueryId = m_iQueryId;

	using NodePair = std::pair<float, size_t>;
	std::priority_queue<NodePair, std::vector<NodePair>, std::greater<NodePair>> openSet;
	openSet.push({ tStart.m_f, uStartIdx });

	std::vector<AdjacentEntry> vNeighbors;
	vNeighbors.reserve(8);

	while (!openSet.empty())
	{
		const auto [flCurrentF, uCurrentIdx] = openSet.top();
		openSet.pop();

		if (tCtx.m_pCancel && tCtx.m_pCancel->load(std::memory_order_relaxed))
			return 2;

		PathNode_t& tCurrent = m_vPathNodes[uCurrentIdx];
		if (flCurrentF > tCurrent.m_f) continue;

		if (uCurrentIdx == uEndIdx)
		{
			if (pflCost) *pflCost = tCurrent.m_g;
			for (CNavArea* p = pEnd; p; p = m_vPathNodes[GetAreaIndex(p)].m_pParent)
				vOutPath.push_back(p);
			std::reverse(vOutPath.begin(), vOutPath.end());
			return 0;
		}

		CNavArea* pCurrentArea = &m_navfile.m_vAreas[uCurrentIdx];
		vNeighbors.clear();
		GetAdjacent(pCurrentArea, tCtx, bSkipSpawn, vNeighbors);

		for (const auto& tEdge : vNeighbors)
		{
			CNavArea* pNextArea = tEdge.m_pArea;
			const size_t uNextIdx = GetAreaIndex(pNextArea);
			PathNode_t& tNext = m_vPathNodes[uNextIdx];

			if (tNext.m_iQueryId != m_iQueryId)
			{
				tNext.m_g = std::numeric_limits<float>::max();
				tNext.m_f = std::numeric_limits<float>::max();
				tNext.m_pParent = nullptr;
				tNext.m_iQueryId = m_iQueryId;
			}

			const float flTentativeG = tCurrent.m_g + tEdge.m_flCost;
			if (flTentativeG < tNext.m_g)
			{
				tNext.m_pParent = pCurrentArea;
				tNext.m_g = flTentativeG;
				tNext.m_f = flTentativeG + GetPathLowerBound(*pNextArea, *pEnd);
				openSet.push({ tNext.m_f, uNextIdx });
			}
		}
	}

	return 1;
}

void CMap::SolveCostField(CNavArea* pStart, const SolveContext& tCtx, std::vector<float>& vOutCost, float flMaxCost, const std::vector<CNavArea*>* pTargets)
{
	constexpr float flUnreached = std::numeric_limits<float>::max();
	vOutCost.assign(m_navfile.m_vAreas.size(), flUnreached);
	if (!IsAreaValid(pStart))
		return;

	const bool bSkipSpawn = !(pStart->m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_ANY);

	std::vector<size_t> vTargets;
	if (pTargets)
	{
		vTargets.reserve(pTargets->size());
		for (CNavArea* pTarget : *pTargets)
			if (IsAreaValid(pTarget))
				vTargets.push_back(GetAreaIndex(pTarget));
		std::sort(vTargets.begin(), vTargets.end());
		vTargets.erase(std::unique(vTargets.begin(), vTargets.end()), vTargets.end());
		if (vTargets.empty())
			return;
	}
	size_t nTargetsLeft = vTargets.size();

	using NodePair = std::pair<float, size_t>;
	std::priority_queue<NodePair, std::vector<NodePair>, std::greater<NodePair>> qOpen;
	const size_t uStartIdx = GetAreaIndex(pStart);
	vOutCost[uStartIdx] = 0.f;
	qOpen.push({ 0.f, uStartIdx });

	std::vector<AdjacentEntry> vNeighbors;
	vNeighbors.reserve(8);

	while (!qOpen.empty())
	{
		const auto [flCost, uIdx] = qOpen.top();
		qOpen.pop();
		if (flCost > vOutCost[uIdx])
			continue;

		if (tCtx.m_pCancel && tCtx.m_pCancel->load(std::memory_order_relaxed))
			return;

		if (pTargets && std::binary_search(vTargets.begin(), vTargets.end(), uIdx) && --nTargetsLeft == 0)
			return;

		vNeighbors.clear();
		GetAdjacent(&m_navfile.m_vAreas[uIdx], tCtx, bSkipSpawn, vNeighbors);
		for (const auto& tEdge : vNeighbors)
		{
			const float flNext = flCost + tEdge.m_flCost;
			if (flNext > flMaxCost)
				continue;

			const size_t uNextIdx = GetAreaIndex(tEdge.m_pArea);
			if (flNext < vOutCost[uNextIdx])
			{
				vOutCost[uNextIdx] = flNext;
				qOpen.push({ flNext, uNextIdx });
			}
		}
	}
}

static float GetSurvivableDropHeight(CTFPlayer* pLocal)
{
	const int iMaxHealth = pLocal->GetMaxHealth();
	if (iMaxHealth <= 0)
		return PLAYER_DEATH_DROP_HEIGHT;

	const float flLethalSpeed = 5000.f * static_cast<float>(pLocal->m_iHealth()) / static_cast<float>(iMaxHealth);
	const float flHeight = flLethalSpeed * flLethalSpeed / (2.f * TFGame::GRAVITY);
	return std::clamp(flHeight, TFGame::MAX_SAFE_DROP_HEIGHT, PLAYER_DEATH_DROP_HEIGHT);
}

SolveContext CMap::BuildSolveContext(bool bIgnoreTraces)
{
	SolveContext tCtx{};
	auto pLocal = H::Entities.GetLocal();
	tCtx.m_iTeam = pLocal ? pLocal->m_iTeamNum() : 0;
	tCtx.m_iTickcount = NavRuntime::CurrentTick();
	tCtx.m_flTickInterval = I::GlobalVars ? I::GlobalVars->interval_per_tick : (1.0f / 66.0f);
	tCtx.m_iVischeckCacheSeconds = std::min(Vars::Misc::Movement::NavEngine::VischeckCacheTime.Value, 45);
	tCtx.m_bIgnoreTraces = bIgnoreTraces;
	tCtx.m_flVariation = Vars::Misc::Movement::NavBot::Enabled.Value
		? std::clamp(Vars::Misc::Movement::NavBot::MovementVariation.Value / 100.f, 0.f, 1.f)
		: 0.f;
	tCtx.m_uRouteSeed = GetRouteSeed(pLocal);
	tCtx.m_flHazardScale = NavBotConfig::GetPersonality().m_flHazardScale;
	if (pLocal)
	{
		auto pWeaponEntity = pLocal->m_hActiveWeapon().Get();
		tCtx.m_bCanJump = NavRuntime::CanUseNavJump(pLocal, pWeaponEntity ? pWeaponEntity->As<CTFWeaponBase>() : nullptr);
		tCtx.m_flRunSpeed = std::clamp(pLocal->m_flMaxspeed(), 200.f, 520.f);
		tCtx.m_flDeathDropHeight = GetSurvivableDropHeight(pLocal);
	}
	tCtx.m_tPolicy = NavPolicy::Snapshot(tCtx.m_iTeam);
	F::Hazards.SnapshotCosts(tCtx.m_mHazardCosts);
	return tCtx;
}

uint64_t CMap::GetRouteSeed(CTFPlayer* pLocal)
{
	uint32_t uAccountID = I::SteamUser ? I::SteamUser->GetSteamID().GetAccountID() : 0;
	if (!uAccountID && I::EngineClient)
	{
		player_info_t tInfo{};
		if (I::EngineClient->GetPlayerInfo(I::EngineClient->GetLocalPlayer(), &tInfo))
			uAccountID = tInfo.friendsID;
	}
	if (!uAccountID)
		uAccountID = H::Entities.GetLocalAccountID();

	uint64_t uSeed = uAccountID;
	if (!uSeed && pLocal)
		uSeed = static_cast<uint64_t>(pLocal->entindex()) * 0x9e3779b97f4a7c15ull;
	if (!uSeed)
		uSeed = 0x6a09e667f3bcc909ull;
	return MixRouteHash(uSeed);
}

bool CMap::IsLink(CNavArea* pFrom, CNavArea* pTo, const PathEdge_t& tEdge, float flRunSpeed) const
{
	const float flRise = tEdge.m_tPoints.m_vCenterNext.z - tEdge.m_tPoints.m_vCenter.z;
	const float flGap = (tEdge.m_tPoints.m_vCenterNext - tEdge.m_tPoints.m_vCenter).Length2D();
	return tEdge.m_tDropdown.m_bRequiresDrop || tEdge.m_tDropdown.m_bRequiresJump || (pTo->m_iAttributeFlags & NAV_MESH_JUMP) != 0
		|| (flRise > PLAYER_STEP_HEIGHT + 1.f && flRise <= PLAYER_JUMP_HEIGHT + 1.f)
		|| (flGap > PLAYER_STEP_HEIGHT * 2.f && !m_setWalkableBridges.contains(AreaPair_t(pFrom, pTo)) && TFGame::CanJumpAcross(flGap, flRise, flRunSpeed));
}

std::vector<CMap::PathEdge_t> CMap::BuildPathEdges(const Vector& vStart, const Vector& vEnd, const std::vector<CNavArea*>& vAreas, float flRunSpeed)
{
	constexpr float flPortalMargin = HALF_PLAYER_WIDTH + 2.f;
	constexpr float flMaxPortalGap = 2.f;
	const size_t nCount = vAreas.size() - 1;
	std::vector<PathEdge_t> vEdges(nCount);
	std::vector<PathFunnel::Portal_t> vPortals(nCount);

	auto ToPoint = [](const Vector& vPos) { return PathFunnel::Point_t{ vPos.x, vPos.y }; };
	auto ToRect = [](const CNavArea* pArea)
		{
			return PathFunnel::Rect_t{ { pArea->m_vNwCorner.x, pArea->m_vNwCorner.y }, { pArea->m_vSeCorner.x, pArea->m_vSeCorner.y } };
		};
	auto IsLevel = [](const CNavArea* pFrom, const CNavArea* pTo, const PathFunnel::Point_t& vPoint)
		{
			return std::fabs(pFrom->GetNearestPoint(Vector2D(vPoint.x, vPoint.y)).z - pTo->GetNearestPoint(Vector2D(vPoint.x, vPoint.y)).z) <= PLAYER_STEP_HEIGHT;
		};

	for (size_t i = 0; i < nCount; ++i)
	{
		CNavArea* pFrom = vAreas[i];
		CNavArea* pTo = vAreas[i + 1];
		PathEdge_t& tEdge = vEdges[i];
		const auto it = m_mVischeckCache.find(AreaPair_t(pFrom, pTo));
		if (it != m_mVischeckCache.end() && it->second.m_bHasPoints)
		{
			tEdge.m_tPoints = it->second.m_tPoints;
			tEdge.m_tDropdown = it->second.m_tDropdown;
		}
		else
		{
			tEdge.m_tPoints = DeterminePoints(pFrom, pTo);
			tEdge.m_tDropdown = HandleDropdown(pFrom, pTo, tEdge.m_tPoints);
		}
		tEdge.m_bLink = IsLink(pFrom, pTo, tEdge, flRunSpeed);
		tEdge.m_bStraight = !tEdge.m_bLink && PathFunnel::FindPortal(ToRect(pFrom), ToRect(pTo), flPortalMargin, flMaxPortalGap, vPortals[i])
			&& IsLevel(pFrom, pTo, vPortals[i].m_vLeft) && IsLevel(pFrom, pTo, vPortals[i].m_vRight);
	}

	auto PullPart = [&](size_t nFirst, size_t nLast, const Vector& vFrom, const Vector& vTo)
		{
			if (nFirst >= nLast)
				return;

			float flOldLength = 0.f;
			Vector vPrevious = vFrom;
			for (size_t i = nFirst; i < nLast; ++i)
			{
				const Vector vExit = GetSafePointOnArea(vAreas[i], vEdges[i].m_tPoints.m_vCenter);
				const Vector vEntry = GetSafePointOnArea(vAreas[i + 1], vEdges[i].m_tPoints.m_vCenterNext);
				flOldLength += (vExit - vPrevious).Length2D() + (vEntry - vExit).Length2D();
				vPrevious = vEntry;
			}
			flOldLength += (vTo - vPrevious).Length2D();

			const auto vCrossings = PathFunnel::PullTight(ToPoint(vFrom), ToPoint(vTo), std::vector<PathFunnel::Portal_t>(vPortals.begin() + nFirst, vPortals.begin() + nLast));
			float flLength = 0.f;
			PathFunnel::Point_t vPosition = ToPoint(vFrom);
			for (const auto& vCrossing : vCrossings)
			{
				flLength += std::hypot(vCrossing.x - vPosition.x, vCrossing.y - vPosition.y);
				vPosition = vCrossing;
			}
			flLength += std::hypot(vTo.x - vPosition.x, vTo.y - vPosition.y);

			for (size_t i = nFirst; i < nLast; ++i)
			{
				if (flLength > flOldLength)
				{
					vEdges[i].m_bStraight = false;
					continue;
				}
				const Vector2D vCrossing(vCrossings[i - nFirst].x, vCrossings[i - nFirst].y);
				vEdges[i].m_tPoints.m_vCenter = vAreas[i]->GetNearestPoint(vCrossing);
				vEdges[i].m_tPoints.m_vCenterNext = vAreas[i + 1]->GetNearestPoint(vCrossing);
			}
		};

	size_t nFirst = 0;
	Vector vPosition = vStart;
	for (size_t i = 0; i < nCount; ++i)
	{
		if (vEdges[i].m_bStraight)
			continue;
		PullPart(nFirst, i, vPosition, GetSafePointOnArea(vAreas[i], vEdges[i].m_tPoints.m_vCenter));
		vPosition = vEdges[i].m_tDropdown.m_bRequiresDrop ? vEdges[i].m_tDropdown.m_vLanding : GetSafePointOnArea(vAreas[i + 1], vEdges[i].m_tPoints.m_vCenterNext);
		nFirst = i + 1;
	}
	PullPart(nFirst, nCount, vPosition, vEnd);
	return vEdges;
}

int CMap::SolveCrumbs(const Vector& vStart, CNavArea* pStartArea, const Vector& vEnd, CNavArea* pEndArea,
	const SolveContext& tCtx, std::vector<CachedPathCrumb_t>& vOutPath, float* pflCost)
{
	vOutPath.clear();
	if (!pStartArea || !pEndArea || !IsAreaValid(pStartArea) || !IsAreaValid(pEndArea)) return 2;

	std::vector<CNavArea*> vAreas;
	float flAreaCost = 0.f;
	const int iResult = Solve(pStartArea, pEndArea, tCtx, vAreas, &flAreaCost);
	if ((iResult != 0 && iResult != 3) || vAreas.empty()) return iResult == 2 ? 2 : 1;
	if (pflCost) *pflCost = flAreaCost;

	auto AppendCrumb = [&vOutPath](CachedPathCrumb_t tCrumb)
		{
			if (!vOutPath.empty() && vOutPath.back().m_vPos.DistToSqr(tCrumb.m_vPos) < 1.f)
			{
				if (tCrumb.m_pNavArea)
					vOutPath.back().m_pNavArea = tCrumb.m_pNavArea;
				vOutPath.back().m_bRequiresCrouch |= tCrumb.m_bRequiresCrouch;
				vOutPath.back().m_bRequiresJump |= tCrumb.m_bRequiresJump;
				if (tCrumb.m_bRequiresJump)
				{
					vOutPath.back().m_pTargetArea = tCrumb.m_pTargetArea;
					vOutPath.back().m_vLanding = tCrumb.m_vLanding;
					vOutPath.back().m_flJumpHeight = tCrumb.m_flJumpHeight;
				}
				if (tCrumb.m_bRequiresDrop)
				{
					vOutPath.back().m_pTargetArea = tCrumb.m_pTargetArea;
					vOutPath.back().m_bRequiresDrop = true;
					vOutPath.back().m_bCompactDrop = tCrumb.m_bCompactDrop;
					vOutPath.back().m_vLanding = tCrumb.m_vLanding;
					vOutPath.back().m_flDropHeight = tCrumb.m_flDropHeight;
					vOutPath.back().m_flApproachDistance = tCrumb.m_flApproachDistance;
					vOutPath.back().m_vApproachDir = tCrumb.m_vApproachDir;
				}
				return;
			}
			vOutPath.push_back(std::move(tCrumb));
		};
	auto AppendAreaSegment = [&](const Vector& vFrom, const Vector& vTo, CNavArea* pArea)
		{
			const Vector vDelta = vTo - vFrom;
			const float flSegmentLen = vDelta.Length();
			const bool bAreaCrouch = (pArea->m_iAttributeFlags & NAV_MESH_CROUCH) != 0;

			const Vector vExtent = pArea->m_vSeCorner - pArea->m_vNwCorner;
			const float flAreaWidth = std::min(std::fabs(vExtent.x), std::fabs(vExtent.y));
			const float flSpacing = std::clamp(flAreaWidth, 32.f, 200.f);

			const int iSteps = std::max(static_cast<int>(std::ceil(flSegmentLen / flSpacing)), 1);
			Vector vApproachDir = vDelta;
			vApproachDir.z = 0.f;
			if (vApproachDir.Normalize() <= 0.01f)
				vApproachDir = {};

			for (int iStep = 1; iStep <= iSteps; ++iStep)
			{
				CachedPathCrumb_t tCrumb{};
				tCrumb.m_pNavArea = pArea;
				tCrumb.m_vPos = vFrom + vDelta * (static_cast<float>(iStep) / iSteps);
				tCrumb.m_vPos.z = pArea->GetZ(tCrumb.m_vPos.x, tCrumb.m_vPos.y);
				tCrumb.m_vApproachDir = vApproachDir;
				tCrumb.m_bRequiresCrouch = bAreaCrouch;
				AppendCrumb(std::move(tCrumb));
			}
		};

	CachedPathCrumb_t tStart{};
	tStart.m_pNavArea = pStartArea;
	tStart.m_vPos = GetSafePointOnArea(pStartArea, vStart);
	AppendCrumb(tStart);
	Vector vAreaEntry = tStart.m_vPos;
	const Vector vGoal = GetSafePointOnArea(pEndArea, vEnd);
	const std::vector<PathEdge_t> vEdges = BuildPathEdges(vAreaEntry, vGoal, vAreas, tCtx.m_flRunSpeed);

	for (size_t i = 0; i + 1 < vAreas.size(); ++i)
	{
		CNavArea* pFrom = vAreas[i];
		CNavArea* pTo = vAreas[i + 1];
		const NavPoints_t& tPoints = vEdges[i].m_tPoints;
		const DropdownHint_t& tDropdown = vEdges[i].m_tDropdown;
		const Vector vExit = vEdges[i].m_bStraight ? tPoints.m_vCenter : GetSafePointOnArea(pFrom, tPoints.m_vCenter);
		const Vector vEntry = vEdges[i].m_bStraight ? tPoints.m_vCenterNext : GetSafePointOnArea(pTo, tPoints.m_vCenterNext);

		if (tDropdown.m_bRequiresDrop)
		{
			AppendAreaSegment(vAreaEntry, vExit, pFrom);

			CachedPathCrumb_t tDrop{};
			tDrop.m_pNavArea = pFrom;
			tDrop.m_pTargetArea = pTo;
			tDrop.m_vPos = tDropdown.m_vAdjustedPos;
			tDrop.m_vLanding = tDropdown.m_vLanding;
			tDrop.m_vApproachDir = tDropdown.m_vApproachDir;
			if (tDrop.m_vApproachDir.Length2DSqr() <= 0.01f)
			{
				tDrop.m_vApproachDir = tDrop.m_vPos - vExit;
				if (tDrop.m_vApproachDir.Normalize2D() <= 0.01f)
					tDrop.m_vApproachDir = {};
			}
			tDrop.m_bRequiresDrop = true;
			tDrop.m_bCompactDrop = tDropdown.m_bCompactDrop;
			tDrop.m_bRequiresCrouch = (pFrom->m_iAttributeFlags & NAV_MESH_CROUCH) != 0
				|| (pTo->m_iAttributeFlags & NAV_MESH_CROUCH) != 0;
			tDrop.m_flDropHeight = tDropdown.m_flDropHeight;
			tDrop.m_flApproachDistance = tDropdown.m_flApproachDistance;
			AppendCrumb(std::move(tDrop));
		}
		else
		{
			AppendAreaSegment(vAreaEntry, vExit, pFrom);

			if (vEdges[i].m_bLink)
			{
				const float flRise = tPoints.m_vCenterNext.z - tPoints.m_vCenter.z;
				const float flGap = (tPoints.m_vCenterNext - tPoints.m_vCenter).Length2D();
				const bool bGapJump = flGap > PLAYER_STEP_HEIGHT * 2.f && !m_setWalkableBridges.contains(AreaPair_t(pFrom, pTo))
					&& TFGame::CanJumpAcross(flGap, flRise, tCtx.m_flRunSpeed);
				CachedPathCrumb_t& tTakeoff = vOutPath.back();
				tTakeoff.m_pNavArea = pFrom;
				tTakeoff.m_pTargetArea = pTo;
				tTakeoff.m_vPos = bGapJump ? tPoints.m_vCenter : vExit;
				tTakeoff.m_vLanding = vEntry;
				tTakeoff.m_bRequiresJump = true;
				tTakeoff.m_flJumpHeight = std::max({ flRise, tDropdown.m_flJumpHeight, 0.f });
				tTakeoff.m_vApproachDir = tTakeoff.m_vLanding - tTakeoff.m_vPos;
				tTakeoff.m_vApproachDir.z = 0.f;
				tTakeoff.m_vApproachDir.Normalize();
			}
		}

		CachedPathCrumb_t tAreaEntry{};
		tAreaEntry.m_pNavArea = pTo;
		tAreaEntry.m_vPos = tDropdown.m_bRequiresDrop ? tDropdown.m_vLanding : vEntry;
		tAreaEntry.m_vApproachDir = tAreaEntry.m_vPos - tPoints.m_vCenter;
		if (tAreaEntry.m_vApproachDir.Normalize2D() <= 0.01f)
			tAreaEntry.m_vApproachDir = {};
		tAreaEntry.m_bRequiresCrouch = (pTo->m_iAttributeFlags & NAV_MESH_CROUCH) != 0;
		AppendCrumb(tAreaEntry);
		vAreaEntry = tAreaEntry.m_vPos;
	}

	AppendAreaSegment(vAreaEntry, vGoal, pEndArea);

	return pStartArea == pEndArea ? 3 : 0;
}

void CMap::GetAdjacent(CNavArea* pCurrentArea, const SolveContext& tCtx, bool bSkipSpawn, std::vector<AdjacentEntry>& vOut)
{
	if (!pCurrentArea) return;

	const int iTeam = tCtx.m_iTeam;
	const int iNow = tCtx.m_iTickcount;
	const float flTickInterval = tCtx.m_flTickInterval > 0.f ? tCtx.m_flTickInterval : (1.f / 66.f);
	const int iCacheExpiry = iNow + static_cast<int>(static_cast<float>(tCtx.m_iVischeckCacheSeconds) / flTickInterval);

	auto LookupHazard = [&](CNavArea* pArea) -> float
		{
			auto it = tCtx.m_mHazardCosts.find(pArea);
			return it == tCtx.m_mHazardCosts.end() ? 0.f : it->second;
		};
	auto MarkUnreachable = [&](CachedConnection_t& tEntry, const NavPoints_t& tPoints, const DropdownHint_t& tDropdown)
		{
			tEntry.m_iExpireTick = iCacheExpiry;
			tEntry.m_eVischeckState = VischeckStateEnum::NotVisible;
			tEntry.m_bPassable = false;
			tEntry.m_bStuckBlacklist = false;
			tEntry.m_flCachedCost = std::numeric_limits<float>::max();
			tEntry.m_tPoints = tPoints;
			tEntry.m_tDropdown = tDropdown;
			tEntry.m_bHasPoints = true;
			tEntry.m_flReachSpeed = tCtx.m_flRunSpeed;
		};
	auto StuckPenalty = [&](const AreaPair_t& tKey) -> float
		{
			auto itStuck = m_mConnectionStuckTime.find(tKey);
			if (itStuck == m_mConnectionStuckTime.end())
				return 0.f;
			if (itStuck->second.m_iExpireTick != 0 && itStuck->second.m_iExpireTick <= iNow)
			{
				m_mConnectionStuckTime.erase(itStuck);
				return 0.f;
			}
			return std::clamp(static_cast<float>(itStuck->second.m_iTimeStuck) * 120.f, 80.f, 800.f);
		};
	auto RouteVariation = [&](CNavArea* pNextArea, float flBase) -> float
		{
			const uint32_t uFromId = pCurrentArea->m_uId ? pCurrentArea->m_uId : static_cast<uint32_t>(GetAreaIndex(pCurrentArea));
			const uint32_t uToId = pNextArea->m_uId ? pNextArea->m_uId : static_cast<uint32_t>(GetAreaIndex(pNextArea));
			return GetRouteVariation(tCtx.m_uRouteSeed, uFromId, uToId) * std::clamp(flBase * 0.09f, 6.f, 36.f) * tCtx.m_flVariation;
		};

	for (NavConnect_t& tConnection : pCurrentArea->m_vConnections)
	{
		CNavArea* pNextArea = tConnection.m_pArea;
		if (!pNextArea || pNextArea == pCurrentArea || !IsAreaValid(pNextArea))
			continue;

		if (pNextArea->m_flMinZ - pCurrentArea->m_flMaxZ > PLAYER_JUMP_HEIGHT) continue;
		if (pCurrentArea->m_flMinZ - pNextArea->m_flMaxZ > tCtx.m_flDeathDropHeight) continue;
		if (!NavPolicy::IsAreaTraversable(*pNextArea, tCtx.m_tPolicy)) continue;

		const bool bTouchesSpawn = pCurrentArea->m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_ANY
			|| pNextArea->m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_ANY;

		const float flHazard = LookupHazard(pNextArea);
		if (!std::isfinite(flHazard))
			continue;

		if (IsAreaBlocked(pNextArea, iNow))
			continue;

		const auto tKey = AreaPair_t(pCurrentArea, pNextArea);
		CachedConnection_t& tEntry = m_mVischeckCache[tKey];
		const bool bStaleReach = !tEntry.m_bStuckBlacklist && tEntry.m_flReachSpeed > 0.f && tEntry.m_flReachSpeed != tCtx.m_flRunSpeed;
		const bool bValidCache = tEntry.m_iExpireTick != 0 && tEntry.m_iExpireTick > iNow && !bStaleReach;
		const bool bWalkableBridge = m_setWalkableBridges.contains(tKey);

		NavPoints_t tPoints{};
		DropdownHint_t tDropdown{};
		float flBaseCost = std::numeric_limits<float>::max();
		bool bPassable = false;

		if (bValidCache && tEntry.m_eVischeckState == VischeckStateEnum::NotVisible)
		{
			continue;
		}
		else if (bValidCache && tEntry.m_bPassable && tEntry.m_bHasPoints
			&& std::isfinite(tEntry.m_flCachedCost) && tEntry.m_flCachedCost < std::numeric_limits<float>::max())
		{
			tPoints = tEntry.m_tPoints;
			tDropdown = tEntry.m_tDropdown;
			flBaseCost = tEntry.m_flCachedCost;
			bPassable = true;
		}
		else
		{
			tPoints = DeterminePoints(pCurrentArea, pNextArea);
			tDropdown = HandleDropdown(pCurrentArea, pNextArea, tPoints);
			const float flRise = tPoints.m_vCenterNext.z - tPoints.m_vCenter.z;
			const float flGap = (tPoints.m_vCenterNext - tPoints.m_vCenter).Length2D();
			const bool bReachable = tDropdown.m_bRequiresDrop
				? TFGame::CanWalkOffAcross(flGap, -flRise, tCtx.m_flRunSpeed)
				: TFGame::CanJumpAcross(flGap, flRise, tCtx.m_flRunSpeed);
			if (!bReachable && !bWalkableBridge)
			{
				MarkUnreachable(tEntry, tPoints, tDropdown);
				continue;
			}
			if (!tDropdown.m_bRequiresDrop)
			{
				tDropdown.m_bRequiresJump = (pNextArea->m_iAttributeFlags & NAV_MESH_JUMP) != 0
					|| (flRise > PLAYER_STEP_HEIGHT + 1.f && flRise <= PLAYER_JUMP_HEIGHT + 1.f)
					|| (flGap > PLAYER_STEP_HEIGHT * 2.f && !bWalkableBridge);
				tDropdown.m_flJumpHeight = std::max(flRise, 0.f);
				tDropdown.m_vLanding = tPoints.m_vCenterNext;
			}

			const float flUpDelta = tPoints.m_vCenterNext.z - tPoints.m_vCenter.z;

			if (flUpDelta > PLAYER_JUMP_HEIGHT || flUpDelta < -PLAYER_DEATH_DROP_HEIGHT
				|| (-flUpDelta > PLAYER_JUMP_HEIGHT && !tDropdown.m_bRequiresDrop))
			{
				MarkUnreachable(tEntry, tPoints, tDropdown);
				continue;
			}

			NavPoints_t tCostPoints = tPoints;
			tCostPoints.m_vCenter = tDropdown.m_vAdjustedPos;
			bPassable = true;
			flBaseCost = EvaluateConnectionCost(pCurrentArea, pNextArea, tCostPoints, tDropdown, iTeam);

			if (!tCtx.m_bIgnoreTraces)
			{
				tEntry.m_iExpireTick = iCacheExpiry;
				tEntry.m_eVischeckState = tEntry.m_eVischeckState == VischeckStateEnum::Visible
					? VischeckStateEnum::Visible : VischeckStateEnum::NotChecked;
				tEntry.m_bPassable = true;
				tEntry.m_bStuckBlacklist = false;
				tEntry.m_tPoints = tPoints;
				tEntry.m_tDropdown = tDropdown;
				tEntry.m_flCachedCost = flBaseCost;
				tEntry.m_bHasPoints = true;
				tEntry.m_flReachSpeed = tCtx.m_flRunSpeed;
			}
		}

		if (!bPassable || !std::isfinite(flBaseCost) || flBaseCost <= 0.f)
			continue;
		if (tPoints.m_vCenterNext.z - tPoints.m_vCenter.z < -tCtx.m_flDeathDropHeight)
			continue;

		float flFinalCost = std::max(flBaseCost, 1.f);
		if (bSkipSpawn && bTouchesSpawn)
			flFinalCost += 5000.f;

		if (!tCtx.m_bCanJump && (tDropdown.m_bRequiresJump || tPoints.m_vCenterNext.z - tPoints.m_vCenter.z > PLAYER_STEP_HEIGHT))
			flFinalCost += 4000.f;

		flFinalCost += std::clamp(flHazard * 0.75f * tCtx.m_flHazardScale, 0.f, 650.f * tCtx.m_flHazardScale);

		flFinalCost += StuckPenalty(tKey);
		flFinalCost += RouteVariation(pNextArea, flBaseCost);

		if (!std::isfinite(flFinalCost) || flFinalCost <= 0.f)
			continue;

		vOut.push_back({ pNextArea, flFinalCost });
	}
}

NavPoints_t CMap::DeterminePoints(CNavArea* pCurrentArea, CNavArea* pNextArea)
{
	const Vector vCurrentCenter = pCurrentArea->m_vCenter;
	const Vector vNextCenter = pNextArea->m_vCenter;
	Vector vCenterNext = pNextArea->GetNearestPoint(Vector2D(vCurrentCenter.x, vCurrentCenter.y));
	const Vector vCenter = pCurrentArea->GetNearestPoint(Vector2D(vCenterNext.x, vCenterNext.y));
	vCenterNext = pNextArea->GetNearestPoint(Vector2D(vCenter.x, vCenter.y));

	return {
		vCurrentCenter,
		vCenter,
		vCenterNext,
		vNextCenter
	};
}

DropdownHint_t CMap::HandleDropdown(CNavArea* pCurrentArea, CNavArea* pNextArea, NavPoints_t& tPoints)
{
	DropdownHint_t tHint{};
	tHint.m_vAdjustedPos = tPoints.m_vCenter;
	if (!pCurrentArea || !pNextArea)
		return tHint;

	if (tPoints.m_vCenter.z - tPoints.m_vCenterNext.z <= PLAYER_JUMP_HEIGHT)
		return tHint;

	Vector vToTarget = tPoints.m_vCenterNext - tPoints.m_vCenter;
	vToTarget.z = 0.f;
	if (vToTarget.LengthSqr() <= 1.f)
	{
		vToTarget = tPoints.m_vCenter - tPoints.m_vCurrent;
		vToTarget.z = 0.f;
	}

	Vector vDropDir{};
	bool bHaveDrop = false;
	const float flLen = vToTarget.Length();
	if (flLen > 1.f)
	{
		vDropDir = vToTarget / flLen;
		bHaveDrop = true;
	}
	else
	{
		static const std::array<Vector, 4> aDirNormals = { {
			{ 0.f, -1.f, 0.f },
			{ 1.f, 0.f, 0.f },
			{ 0.f, 1.f, 0.f },
			{ -1.f, 0.f, 0.f }
		} };
		for (int iDir = 0; iDir < 4; ++iDir)
		{
			const auto& vDirConns = pCurrentArea->m_vConnectionsDir[iDir];
			if (std::ranges::any_of(vDirConns, [&](const NavConnect_t& tConn) { return tConn.m_pArea == pNextArea; }))
			{
				Vector vEdgePt = tPoints.m_vCurrent;
				if (iDir == 0)
					vEdgePt.y = pCurrentArea->m_vNwCorner.y;
				else if (iDir == 1)
					vEdgePt.x = pCurrentArea->m_vSeCorner.x;
				else if (iDir == 2)
					vEdgePt.y = pCurrentArea->m_vSeCorner.y;
				else
					vEdgePt.x = pCurrentArea->m_vNwCorner.x;

				tPoints.m_vCenter = pCurrentArea->GetNearestPoint(Vector2D(vEdgePt.x, vEdgePt.y));
				const Vector vNextProbe = tPoints.m_vCenter + aDirNormals[iDir] * PLAYER_WIDTH;
				tPoints.m_vCenterNext = pNextArea->GetNearestPoint(Vector2D(vNextProbe.x, vNextProbe.y));
				vDropDir = aDirNormals[iDir];
				bHaveDrop = true;
				break;
			}
		}
	}

	if (!bHaveDrop)
		return tHint;

	const Vector vWideDeparture = tPoints.m_vCenter + vDropDir * PLAYER_WIDTH;
	const float flNextDx = pNextArea->m_vSeCorner.x - pNextArea->m_vNwCorner.x;
	const float flNextDy = pNextArea->m_vSeCorner.y - pNextArea->m_vNwCorner.y;
	const bool bExitsNext = vWideDeparture.x < pNextArea->m_vNwCorner.x || vWideDeparture.x > pNextArea->m_vSeCorner.x
		|| vWideDeparture.y < pNextArea->m_vNwCorner.y || vWideDeparture.y > pNextArea->m_vSeCorner.y;
	const bool bCompactDrop = std::min(flNextDx, flNextDy) <= 160.f || bExitsNext;

	Vector vDeparture{};
	Vector vArrival{};
	if (bCompactDrop)
	{
		const Vector vHoleTarget = GetSafePointOnArea(pNextArea, vWideDeparture);
		if (!pCurrentArea->IsOverlapping(vHoleTarget, -1.f))
		{
			tPoints.m_vCenter = pCurrentArea->GetNearestPoint(Vector2D(vHoleTarget.x, vHoleTarget.y));
			tPoints.m_vCenterNext = pNextArea->GetNearestPoint(Vector2D(tPoints.m_vCenter.x, tPoints.m_vCenter.y));
		}
		vDeparture = { vHoleTarget.x, vHoleTarget.y, tPoints.m_vCenter.z };
		vArrival = vHoleTarget;
		Vector vDir = vDeparture - tPoints.m_vCenter;
		if (vDir.Normalize2D() > 0.001f)
			vDropDir = vDir;
	}
	else
	{
		vDeparture = vWideDeparture;
		vDeparture.z = tPoints.m_vCenter.z;
		vArrival = GetSafePointOnArea(pNextArea, vDeparture);
	}

	tHint.m_bRequiresDrop = true;
	tHint.m_bCompactDrop = bCompactDrop;
	tHint.m_flDropHeight = tPoints.m_vCenter.z - tPoints.m_vCenterNext.z;
	tHint.m_vLanding = vArrival;
	tHint.m_vApproachDir = vDropDir;
	tHint.m_flApproachDistance = PLAYER_WIDTH * 2.0f;
	tHint.m_vAdjustedPos = vDeparture;
	return tHint;
}

bool CMap::IsConnectionBlocked(CNavArea* pFrom, CNavArea* pTo, int iTick) const
{
	const auto it = m_mVischeckCache.find(AreaPair_t(pFrom, pTo));
	if (it == m_mVischeckCache.end())
		return false;

	const auto& tEntry = it->second;
	return tEntry.m_bStuckBlacklist && !tEntry.m_bPassable && tEntry.m_iExpireTick > iTick;
}

bool CMap::HasUsableExit(CNavArea* pArea, int iTick) const
{
	for (const auto& tConnection : pArea->m_vConnections)
	{
		CNavArea* pNextArea = tConnection.m_pArea;
		if (!pNextArea || pNextArea == pArea || !IsAreaValid(pNextArea) || !HasDirectConnection(pArea, pNextArea))
			continue;
		if (IsAreaBlocked(pNextArea, iTick) || IsConnectionBlocked(pArea, pNextArea, iTick))
			continue;
		return true;
	}
	return false;
}

void CMap::ShortenExitBlocks(CNavArea* pArea, int iExpireTick)
{
	auto Shorten = [&](CNavArea* pFrom, CNavArea* pTo)
		{
			const auto it = m_mVischeckCache.find(AreaPair_t(pFrom, pTo));
			if (it != m_mVischeckCache.end() && it->second.m_bStuckBlacklist && it->second.m_iExpireTick > iExpireTick)
				it->second.m_iExpireTick = iExpireTick;
		};

	for (const auto& tConnection : pArea->m_vConnections)
	{
		if (!tConnection.m_pArea)
			continue;
		Shorten(pArea, tConnection.m_pArea);
		Shorten(tConnection.m_pArea, tConnection.m_pArea);
	}
}

void CMap::ClearDynamicBlocks()
{
	std::lock_guard lock(m_mutex);
	std::erase_if(m_mVischeckCache, [](const auto& tPair) { return tPair.second.m_eVischeckState == VischeckStateEnum::NotVisible; });
	m_mConnectionStuckTime.clear();
	m_mAreaStuckTime.clear();
}

bool CMap::HasDirectConnection(CNavArea* pFrom, CNavArea* pTo) const
{
	if (!pFrom || !pTo) return false;
	if (pFrom == pTo) return true;
	for (const auto& tConnection : pFrom->m_vConnections)
	{
		if (tConnection.m_pArea != pTo)
			continue;
		if (pTo->m_flMinZ - pFrom->m_flMaxZ > PLAYER_JUMP_HEIGHT)
			return false;
		if (pFrom->m_flMinZ - pTo->m_flMaxZ > PLAYER_DEATH_DROP_HEIGHT)
			return false;
		return true;
	}
	return false;
}

void CMap::FindPerches()
{
	constexpr float flMaxPerchSurface = 200.f * 200.f;

	auto& vAreas = m_navfile.m_vAreas;
	m_vPerches.assign(vAreas.size(), false);

	std::vector<size_t> vParent(vAreas.size());
	for (size_t i = 0; i < vParent.size(); i++)
		vParent[i] = i;
	auto Find = [&vParent](size_t uIndex)
		{
			while (vParent[uIndex] != uIndex)
				uIndex = vParent[uIndex] = vParent[vParent[uIndex]];
			return uIndex;
		};

	struct Climb_t
	{
		size_t m_uLow;
		size_t m_uHigh;
		bool m_bClimbable;
	};
	std::vector<Climb_t> vClimbs;
	for (size_t i = 0; i < vAreas.size(); i++)
	{
		for (const auto& tConnection : vAreas[i].m_vConnections)
		{
			if (!IsAreaValid(tConnection.m_pArea) || tConnection.m_pArea == &vAreas[i])
				continue;

			const size_t uNext = GetAreaIndex(tConnection.m_pArea);
			const NavPoints_t tPoints = DeterminePoints(&vAreas[i], tConnection.m_pArea);
			const float flRise = tPoints.m_vCenterNext.z - tPoints.m_vCenter.z;
			if (std::fabs(flRise) <= PLAYER_STEP_HEIGHT)
				vParent[Find(i)] = Find(uNext);
			else if (flRise > 0.f)
				vClimbs.push_back({ i, uNext, flRise <= PLAYER_JUMP_HEIGHT });
			else
				vClimbs.push_back({ uNext, i, false });
		}
	}

	std::vector<float> vSurface(vAreas.size(), 0.f);
	for (size_t i = 0; i < vAreas.size(); i++)
		vSurface[Find(i)] += (vAreas[i].m_vSeCorner.x - vAreas[i].m_vNwCorner.x) * (vAreas[i].m_vSeCorner.y - vAreas[i].m_vNwCorner.y);

	std::vector<bool> vRaised(vAreas.size(), false);
	for (const auto& tClimb : vClimbs)
	{
		if (Find(tClimb.m_uLow) != Find(tClimb.m_uHigh) && vSurface[Find(tClimb.m_uHigh)] < flMaxPerchSurface)
			vRaised[Find(tClimb.m_uHigh)] = true;
	}

	for (bool bChanged = true; bChanged;)
	{
		bChanged = false;
		for (const auto& tClimb : vClimbs)
		{
			if (tClimb.m_bClimbable && vRaised[Find(tClimb.m_uLow)] && !vRaised[Find(tClimb.m_uHigh)])
			{
				vRaised[Find(tClimb.m_uLow)] = false;
				bChanged = true;
			}
		}
	}

	for (size_t i = 0; i < vAreas.size(); i++)
		m_vPerches[i] = vRaised[Find(i)];
}

float CMap::EvaluateConnectionCost(CNavArea* pCurrentArea, CNavArea* pNextArea, const NavPoints_t& tPoints, const DropdownHint_t& tDropdown, int iTeam) const
{
	auto HorizontalDistance = [](const Vector& a, const Vector& b)
		{
			Vector d = b - a; d.z = 0.f; return d.Length();
		};

	const float flForward = std::max(HorizontalDistance(tPoints.m_vCurrent, tPoints.m_vNext), 1.f);
	const float flDeviationStart = HorizontalDistance(tPoints.m_vCurrent, tPoints.m_vCenter);
	const float flDeviationEnd = HorizontalDistance(tPoints.m_vCenter, tPoints.m_vNext);
	const float flHeightDiff = tPoints.m_vNext.z - tPoints.m_vCurrent.z;

	float flCost = flForward + flDeviationStart * 0.55f + flDeviationEnd * 0.35f;

	if (flHeightDiff > 0.f)              flCost += flHeightDiff * 2.6f;
	else if (flHeightDiff < -8.f)        flCost += std::abs(flHeightDiff) * 1.15f;

	if (tDropdown.m_bRequiresDrop)
		flCost += tDropdown.m_flDropHeight * 3.25f + tDropdown.m_flApproachDistance * 0.7f;
	else if (tDropdown.m_bRequiresJump)
		flCost += 180.f + tDropdown.m_flJumpHeight * 2.2f;
	else if (tDropdown.m_flApproachDistance > 0.f)
		flCost += tDropdown.m_flApproachDistance * 0.5f;

	constexpr float flPerchCost = 600.f;
	if (IsPerch(pNextArea) && flHeightDiff > PLAYER_STEP_HEIGHT)
		flCost += flPerchCost;

	Vector vIn = tPoints.m_vCenter - tPoints.m_vCurrent;  vIn.z = 0.f;
	Vector vOut = tPoints.m_vNext - tPoints.m_vCenter;    vOut.z = 0.f;
	const float flLenIn = vIn.Length();
	const float flLenOut = vOut.Length();
	if (flLenIn > 1.f && flLenOut > 1.f)
	{
		vIn /= flLenIn;
		vOut /= flLenOut;
		const float flDot = std::clamp(vIn.Dot(vOut), -1.f, 1.f);
		flCost += (1.f - flDot) * 65.f;
	}

	Vector vAreaExtent = pNextArea->m_vSeCorner - pNextArea->m_vNwCorner;
	vAreaExtent.z = 0.f;
	const float flNextAreaSize = vAreaExtent.Length();
	flCost -= std::clamp(flNextAreaSize * 0.008f, 0.f, 8.f);
	if (flNextAreaSize < PLAYER_WIDTH * 1.6f)
		flCost += 75.f;

	const bool bRedSpawn = pNextArea->m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_RED;
	const bool bBlueSpawn = pNextArea->m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_BLUE;
	if (bRedSpawn || bBlueSpawn)
	{
		if (iTeam == TF_TEAM_RED && bBlueSpawn && !bRedSpawn)       flCost += 220.f;
		else if (iTeam == TF_TEAM_BLUE && bRedSpawn && !bBlueSpawn) flCost += 220.f;
		else if (bRedSpawn && bBlueSpawn)                            flCost += 60.f;
		else                                                          flCost += 40.f;
	}

	if (pNextArea->m_iAttributeFlags & NAV_MESH_AVOID)  flCost += 100000.f;
	if (pNextArea->m_iAttributeFlags & NAV_MESH_CROUCH) flCost += flForward * 7.f + 90.f;
	if (pNextArea->m_iAttributeFlags & NAV_MESH_NO_JUMP) flCost += flHeightDiff > 8.f ? 420.f : 80.f;
	if (pNextArea->m_iAttributeFlags & NAV_MESH_STAIRS) flCost += std::max(flHeightDiff, 0.f) * 0.6f;

	const bool bHasReturnPath = HasDirectConnection(pNextArea, pCurrentArea);
	int iForwardExitCount = 0;
	for (const auto& tExit : pNextArea->m_vConnections)
	{
		auto* pExitArea = tExit.m_pArea;
		if (pExitArea && pExitArea != pNextArea && pExitArea != pCurrentArea && IsAreaValid(pExitArea))
			iForwardExitCount++;
	}

	if (iForwardExitCount == 0)
		flCost += bHasReturnPath ? 340.f : 1300.f;
	else if (iForwardExitCount == 1)
		flCost += 150.f;

	if (!bHasReturnPath)
	{
		flCost += 260.f;
		if (tDropdown.m_bRequiresDrop)
			flCost += std::clamp(tDropdown.m_flDropHeight * 4.5f, 180.f, 720.f);
		if (pNextArea->m_iAttributeFlags & NAV_MESH_NO_JUMP)
			flCost += 320.f;
	}

	return std::max({ flCost, GetPathLowerBound(*pCurrentArea, *pNextArea), 1.f });
}

void CMap::CollectAreasAround(const Vector& vOrigin, float flRadius, std::vector<CNavArea*>& vOutAreas)
{
	vOutAreas.clear();

	CNavArea* pSeedArea = FindClosestNavArea(vOrigin, false);
	if (!pSeedArea) return;

	const float flRadiusSqr = flRadius * flRadius;
	const float flExpansionLimit = flRadiusSqr * 4.f;

	std::queue<std::pair<CNavArea*, float>> qAreas;
	std::unordered_set<CNavArea*> setVisited;

	constexpr size_t kMaxVisited = 4096;
	qAreas.emplace(pSeedArea, (pSeedArea->m_vCenter - vOrigin).LengthSqr());
	setVisited.insert(pSeedArea);

	while (!qAreas.empty())
	{
		if (setVisited.size() > kMaxVisited)
			break;

		auto [pArea, flDist] = qAreas.front();
		qAreas.pop();

		if (flDist <= flRadiusSqr) vOutAreas.push_back(pArea);
		if (flDist > flExpansionLimit) continue;

		for (auto& tConnection : pArea->m_vConnections)
		{
			CNavArea* pNextArea = tConnection.m_pArea;
			if (!pNextArea) continue;
			const float flNextDist = (pNextArea->m_vCenter - vOrigin).LengthSqr();
			if (flNextDist > flExpansionLimit) continue;
			if (setVisited.insert(pNextArea).second)
				qAreas.emplace(pNextArea, flNextDist);
		}
	}

	if (vOutAreas.empty())
		vOutAreas.push_back(pSeedArea);
}

CNavArea* CMap::FindClosestNavArea(const Vector& vPos, bool bLocalOrigin)
{
	if (m_navfile.m_vAreas.empty())
		return nullptr;

	static thread_local std::vector<CNavArea*> vCandidates;
	if (!bLocalOrigin)
	{
		CNavArea* pBest = nullptr;
		float flBestScore = FLT_MAX;
		for (const float flRadius : { 256.f, 2048.f, 65536.f })
		{
			m_navfile.QueryOverlapping(vPos, flRadius, vCandidates);
			for (CNavArea* pArea : vCandidates)
			{
				const float flScore = GetNearestAreaScore(*pArea, vPos, false);
				if (flScore < flBestScore)
				{
					flBestScore = flScore;
					pBest = pArea;
				}
			}
			if (flBestScore <= flRadius * flRadius)
				break;
		}
		return pBest;
	}

	m_navfile.QueryOverlapping(vPos, HALF_PLAYER_WIDTH, vCandidates);

	static thread_local std::vector<std::pair<float, CNavArea*>> vScored;
	vScored.clear();
	for (CNavArea* pArea : vCandidates)
	{
		if (pArea->IsOverlapping(vPos, HALF_PLAYER_WIDTH))
			vScored.emplace_back(GetNearestAreaScore(*pArea, vPos, true), pArea);
	}

	constexpr size_t kMaxFallbackTraces = 32;
	const size_t nTraces = std::min(kMaxFallbackTraces, vScored.size());
	std::partial_sort(vScored.begin(), vScored.begin() + nTraces, vScored.end());
	for (size_t i = 0; i < nTraces; ++i)
	{
		if (CanFallToNavArea(vPos, *vScored[i].second))
			return vScored[i].second;
	}

	return nullptr;
}

CNavFile::CNavFile(const char* szLevelname)
{
	Load(szLevelname);
}

void CNavFile::Clear()
{
	m_bOK = false;
	m_vPlaces.clear();
	m_vAreas.clear();
	m_vLadders.clear();
	m_vTailData.clear();
	m_vGrid.clear();
	m_nGridW = 0;
	m_nGridH = 0;
}

bool CNavFile::Load(const char* szLevelname)
{
	Clear();
	if (!szLevelname)
		return false;

	std::error_code tError;
	const uintmax_t uFileSize = std::filesystem::file_size(szLevelname, tError);
	if (tError || uFileSize < 16 || uFileSize > 512ull * 1024ull * 1024ull)
		return false;

	std::ifstream file(szLevelname, std::ios::binary);
	if (!file.is_open())
		return false;

	std::vector<uint8_t> vBuffer(static_cast<size_t>(uFileSize));
	file.read(reinterpret_cast<char*>(vBuffer.data()), static_cast<std::streamsize>(vBuffer.size()));
	if (!file)
		return false;

	return LoadFromMemory(vBuffer.data(), vBuffer.size(), szLevelname);
}

bool CNavFile::LoadFromMemory(const uint8_t* pData, size_t uSize, const char* szName)
{
	Clear();
	if (!pData || uSize < 16 || uSize > 512ull * 1024ull * 1024ull)
		return false;

	m_sMapName = szName ? szName : "";
	size_t uOffset = 0;

	auto CanRead = [&](uint64_t uReadSize)
	{
		return uOffset <= uSize && uReadSize <= static_cast<uint64_t>(uSize - uOffset);
	};
	auto Read = [&](auto& tValue)
	{
		if (!CanRead(sizeof(tValue)))
			return false;
		std::memcpy(&tValue, pData + uOffset, sizeof(tValue));
		uOffset += sizeof(tValue);
		return true;
	};
	auto ReadBytes = [&](char* pOut, size_t uReadSize)
	{
		if (!CanRead(uReadSize))
			return false;
		if (uReadSize > 0)
			std::memcpy(pOut, pData + uOffset, uReadSize);
		uOffset += uReadSize;
		return true;
	};
	auto HasItems = [&](uint64_t uCount, uint64_t uMinimumSize)
	{
		if (uOffset > uSize || !uMinimumSize)
			return false;
		return uCount <= static_cast<uint64_t>(uSize - uOffset) / uMinimumSize;
	};

	uint32_t uMagic = 0;
	if (!Read(uMagic) || uMagic != 0xFEEDFACE)
		return false;

	uint32_t uVersion = 0;
	if (!Read(uVersion) || uVersion < 16)
		return false;

	uint32_t uSubVersion = 0;
	if (!Read(uSubVersion) || uSubVersion > 2)
		return false;

	uint32_t uBspSize = 0;
	unsigned char bAnalyzed = 0;
	if (!Read(uBspSize) || !Read(bAnalyzed))
		return false;

	uint16_t uPlacesCount = 0;
	if (!Read(uPlacesCount) || !HasItems(uPlacesCount, sizeof(uint16_t)))
		return false;
	std::vector<NavPlace_t> vPlaces;
	vPlaces.reserve(uPlacesCount);
	for (uint16_t i = 0; i < uPlacesCount; ++i)
	{
		NavPlace_t tPlace{};
		if (!Read(tPlace.m_uLen) || tPlace.m_uLen > sizeof(tPlace.m_sName) || !ReadBytes(tPlace.m_sName, tPlace.m_uLen))
			return false;
		vPlaces.push_back(tPlace);
	}

	unsigned char bHasUnnamedAreas = 0;
	if (!Read(bHasUnnamedAreas))
		return false;

	uint32_t uAreaCount = 0;
	if (!Read(uAreaCount) || !HasItems(uAreaCount, 107))
		return false;
	std::vector<CNavArea> vAreas;
	vAreas.reserve(uAreaCount);
	for (uint32_t i = 0; i < uAreaCount; ++i)
	{
		CNavArea tArea{};
		if (!Read(tArea.m_uId) || !Read(tArea.m_iAttributeFlags) || !Read(tArea.m_vNwCorner) || !Read(tArea.m_vSeCorner) ||
			!Read(tArea.m_flNeZ) || !Read(tArea.m_flSwZ))
			return false;

		if (!std::isfinite(tArea.m_vNwCorner.x) || !std::isfinite(tArea.m_vNwCorner.y) || !std::isfinite(tArea.m_vNwCorner.z)
			|| !std::isfinite(tArea.m_vSeCorner.x) || !std::isfinite(tArea.m_vSeCorner.y) || !std::isfinite(tArea.m_vSeCorner.z)
			|| !std::isfinite(tArea.m_flNeZ) || !std::isfinite(tArea.m_flSwZ))
			return false;

		tArea.m_vCenter[0] = (tArea.m_vNwCorner[0] + tArea.m_vSeCorner[0]) / 2.0f;
		tArea.m_vCenter[1] = (tArea.m_vNwCorner[1] + tArea.m_vSeCorner[1]) / 2.0f;

		if ((tArea.m_vSeCorner.x - tArea.m_vNwCorner.x) > 0.0f &&
			(tArea.m_vSeCorner.y - tArea.m_vNwCorner.y) > 0.0f)
		{
			tArea.m_flInvDxCorners = 1.0f / (tArea.m_vSeCorner.x - tArea.m_vNwCorner.x);
			tArea.m_flInvDyCorners = 1.0f / (tArea.m_vSeCorner.y - tArea.m_vNwCorner.y);
		}
		else
			tArea.m_flInvDxCorners = tArea.m_flInvDyCorners = 0.0f;

		tArea.m_vCenter[2] = tArea.GetZ(tArea.m_vCenter.x, tArea.m_vCenter.y);
		tArea.m_flMinZ = std::min({ tArea.m_vNwCorner.z, tArea.m_flNeZ, tArea.m_flSwZ, tArea.m_vSeCorner.z }) - PLAYER_STEP_HEIGHT;
		tArea.m_flMaxZ = std::max({ tArea.m_vNwCorner.z, tArea.m_flNeZ, tArea.m_flSwZ, tArea.m_vSeCorner.z }) + PLAYER_STEP_HEIGHT;
		tArea.m_uConnectionCount = 0;

		for (int iDir = 0; iDir < 4; iDir++)
		{
			uint32_t uDirConnectionCount = 0;
			if (!Read(uDirConnectionCount) || !HasItems(uDirConnectionCount, sizeof(uint32_t)))
				return false;
			for (uint32_t j = 0; j < uDirConnectionCount; j++)
			{
				NavConnect_t tConnect{};
				if (!Read(tConnect.m_uId))
					return false;
				if (tConnect.m_uId == tArea.m_uId)
					continue;

				tArea.m_vConnections.push_back(tConnect);
				tArea.m_vConnectionsDir[iDir].push_back(tConnect);
				tArea.m_uConnectionCount++;
			}
		}

		if (!Read(tArea.m_uHidingSpotCount) || !HasItems(tArea.m_uHidingSpotCount, sizeof(uint32_t) + sizeof(Vector) + sizeof(unsigned char)))
			return false;
		for (uint8_t j = 0; j < tArea.m_uHidingSpotCount; j++)
		{
			CHidingSpot tSpot{};
			if (!Read(tSpot.m_uId) || !Read(tSpot.m_vPos) || !Read(tSpot.m_fFlags))
				return false;
			tArea.m_vHidingSpots.push_back(tSpot);
		}

		if (!Read(tArea.m_uEncounterSpotCount) || !HasItems(tArea.m_uEncounterSpotCount, 11))
			return false;

		for (uint32_t j = 0; j < tArea.m_uEncounterSpotCount; j++)
		{
			SpotEncounter_t tSpot{};
			unsigned char iFromDir = 0, iToDir = 0;
			if (!Read(tSpot.m_tFrom.m_uId) || !Read(iFromDir) || !Read(tSpot.m_tTo.m_uId) ||
				!Read(iToDir) || !Read(tSpot.m_uSpotCount) || !HasItems(tSpot.m_uSpotCount, sizeof(uint32_t) + sizeof(unsigned char)))
				return false;
			tSpot.m_iFromDir = iFromDir;
			tSpot.m_iToDir = iToDir;

			for (uint8_t s = 0; s < tSpot.m_uSpotCount; ++s)
			{
				SpotOrder_t tOrder{};
				unsigned char uT = 0;
				if (!Read(tOrder.m_uId) || !Read(uT))
					return false;
				tOrder.flT = static_cast<float>(uT) / 255.f;
				tSpot.m_vSpots.push_back(tOrder);
			}

			tArea.m_vSpotEncounters.push_back(tSpot);
		}

		if (!Read(tArea.m_uIndexType))
			return false;

		for (int iDir = 0; iDir < 2; iDir++)
		{
			if (!Read(tArea.m_uLadderCount) || !HasItems(tArea.m_uLadderCount, sizeof(uint32_t)))
				return false;
			for (uint32_t j = 0; j < tArea.m_uLadderCount; j++)
			{
				uint32_t uLadder = 0;
				if (!Read(uLadder))
					return false;
				tArea.m_vLadders[iDir].push_back(uLadder);
			}
		}

		for (float& j : tArea.m_flEarliestOccupyTime)
			if (!Read(j))
				return false;

		for (float& j : tArea.m_flLightIntensity)
			if (!Read(j))
				return false;

		if (!Read(tArea.m_uVisibleAreaCount) || !HasItems(tArea.m_uVisibleAreaCount, sizeof(uint32_t) + sizeof(unsigned char)))
			return false;
		for (uint32_t j = 0; j < tArea.m_uVisibleAreaCount; ++j)
		{
			AreaBindInfo_t tInfo{};
			if (!Read(tInfo.m_uId) || !Read(tInfo.m_uAttributes))
				return false;
			tArea.m_vPotentiallyVisibleAreas.push_back(tInfo);
		}

		if (!Read(tArea.m_uInheritVisibilityFrom))
			return false;
		if (uSubVersion < 2)
			tArea.m_iTFAttributeFlags = 0;
		else if (!Read(tArea.m_iTFAttributeFlags))
			return false;

		vAreas.push_back(std::move(tArea));
	}

	if (uOffset > uSize)
		return false;
	const size_t nTailSize = uSize - uOffset;
	m_vTailData.resize(nTailSize);
	if (!ReadBytes(m_vTailData.data(), nTailSize))
		return false;

	m_uBspSize = uBspSize;
	m_bAnalyzed = bAnalyzed;
	m_bHasUnnamedAreas = bHasUnnamedAreas;
	m_vPlaces = std::move(vPlaces);
	m_vAreas = std::move(vAreas);

	std::unordered_map<uint32_t, CNavArea*> mAreasById;
	mAreasById.reserve(m_vAreas.size());
	for (auto& tArea : m_vAreas)
		mAreasById.emplace(tArea.m_uId, &tArea);

	auto Resolve = [&](NavConnect_t& tConnect)
	{
		if (const auto it = mAreasById.find(tConnect.m_uId); it != mAreasById.end())
			tConnect.m_pArea = it->second;
	};

	for (auto& tArea : m_vAreas)
	{
		for (auto& tConnection : tArea.m_vConnections)
			Resolve(tConnection);
		for (auto& vDir : tArea.m_vConnectionsDir)
			for (auto& tConnection : vDir)
				Resolve(tConnection);
		for (auto& tBind : tArea.m_vPotentiallyVisibleAreas)
			if (const auto it = mAreasById.find(tBind.m_uId); it != mAreasById.end())
				tBind.m_pArea = it->second;
	}

	{
		size_t uOffset = 0;
		auto ReadTail = [&](auto& tValue) -> bool
			{
				if (uOffset > m_vTailData.size() || sizeof(tValue) > m_vTailData.size() - uOffset)
					return false;
				std::memcpy(&tValue, m_vTailData.data() + uOffset, sizeof(tValue));
				uOffset += sizeof(tValue);
				return true;
			};

		uint32_t uLadderCount = 0;
		if (ReadTail(uLadderCount) && uLadderCount <= (m_vTailData.size() - uOffset) / 60)
		{
			m_vLadders.reserve(uLadderCount);
			for (uint32_t i = 0; i < uLadderCount; ++i)
			{
				NavLadder_t tLadder{};
				uint32_t uDirection = 0;
				uint32_t uTopForward = 0, uTopLeft = 0, uTopRight = 0, uTopBehind = 0, uBottom = 0;
				if (!ReadTail(tLadder.m_uId) || !ReadTail(tLadder.m_flWidth)
					|| !ReadTail(tLadder.m_vTop) || !ReadTail(tLadder.m_vBottom)
					|| !ReadTail(tLadder.m_flLength) || !ReadTail(uDirection)
					|| !ReadTail(uTopForward) || !ReadTail(uTopLeft) || !ReadTail(uTopRight)
					|| !ReadTail(uTopBehind) || !ReadTail(uBottom))
				{
					m_vLadders.clear();
					break;
				}

				tLadder.m_iDirection = std::clamp(static_cast<int>(uDirection), 0, 3);
				switch (tLadder.m_iDirection)
				{
				case 0: tLadder.m_vNormal = { 0.f, -1.f, 0.f }; break;
				case 1: tLadder.m_vNormal = { 1.f, 0.f, 0.f }; break;
				case 2: tLadder.m_vNormal = { 0.f, 1.f, 0.f }; break;
				default: tLadder.m_vNormal = { -1.f, 0.f, 0.f }; break;
				}

				auto FindArea = [&](uint32_t uId) -> CNavArea*
					{
						const auto it = mAreasById.find(uId);
						return it != mAreasById.end() ? it->second : nullptr;
					};
				tLadder.m_pTopForwardArea = FindArea(uTopForward);
				tLadder.m_pTopLeftArea = FindArea(uTopLeft);
				tLadder.m_pTopRightArea = FindArea(uTopRight);
				tLadder.m_pTopBehindArea = FindArea(uTopBehind);
				tLadder.m_pBottomArea = FindArea(uBottom);
				m_vLadders.push_back(tLadder);
			}
		}
	}

	BuildSpatialIndex();
	m_bOK = true;
	return true;
}

void CNavFile::BuildSpatialIndex()
{
	m_vGrid.clear();
	m_nGridW = 0;
	m_nGridH = 0;
	if (m_vAreas.empty())
		return;

	m_flGridMinX = m_vAreas.front().m_vNwCorner.x;
	m_flGridMinY = m_vAreas.front().m_vNwCorner.y;
	float flMaxX = m_vAreas.front().m_vSeCorner.x;
	float flMaxY = m_vAreas.front().m_vSeCorner.y;
	for (const auto& tArea : m_vAreas)
	{
		m_flGridMinX = std::min(m_flGridMinX, tArea.m_vNwCorner.x);
		m_flGridMinY = std::min(m_flGridMinY, tArea.m_vNwCorner.y);
		flMaxX = std::max(flMaxX, tArea.m_vSeCorner.x);
		flMaxY = std::max(flMaxY, tArea.m_vSeCorner.y);
	}

	m_flGridCell = 256.f;
	constexpr int kMaxGridDim = 512;
	m_nGridW = std::clamp(static_cast<int>(std::ceil((flMaxX - m_flGridMinX) / m_flGridCell)), 1, kMaxGridDim);
	m_nGridH = std::clamp(static_cast<int>(std::ceil((flMaxY - m_flGridMinY) / m_flGridCell)), 1, kMaxGridDim);
	m_vGrid.assign(static_cast<size_t>(m_nGridW) * static_cast<size_t>(m_nGridH), {});

	auto ClampCell = [&](int iValue, int iMax) { return std::clamp(iValue, 0, iMax - 1); };

	for (auto& tArea : m_vAreas)
	{
		const int iX0 = ClampCell(static_cast<int>(std::floor((tArea.m_vNwCorner.x - m_flGridMinX) / m_flGridCell)), m_nGridW);
		const int iY0 = ClampCell(static_cast<int>(std::floor((tArea.m_vNwCorner.y - m_flGridMinY) / m_flGridCell)), m_nGridH);
		const int iX1 = ClampCell(static_cast<int>(std::floor((tArea.m_vSeCorner.x - m_flGridMinX) / m_flGridCell)), m_nGridW);
		const int iY1 = ClampCell(static_cast<int>(std::floor((tArea.m_vSeCorner.y - m_flGridMinY) / m_flGridCell)), m_nGridH);
		for (int iY = iY0; iY <= iY1; ++iY)
			for (int iX = iX0; iX <= iX1; ++iX)
				m_vGrid[static_cast<size_t>(iY) * static_cast<size_t>(m_nGridW) + static_cast<size_t>(iX)].push_back(&tArea);
	}
}

void CNavFile::QueryOverlapping(const Vector& vPos, float flRadius, std::vector<CNavArea*>& vOut)
{
	vOut.clear();
	if (m_vGrid.empty() || m_nGridW <= 0 || m_nGridH <= 0)
	{
		vOut.reserve(m_vAreas.size());
		for (auto& tArea : m_vAreas)
			vOut.push_back(&tArea);
		return;
	}

	const float flX0 = vPos.x - flRadius;
	const float flY0 = vPos.y - flRadius;
	const float flX1 = vPos.x + flRadius;
	const float flY1 = vPos.y + flRadius;
	auto Cell = [&](float flValue, float flMin, int iMax)
	{
		return std::clamp(static_cast<int>(std::floor((flValue - flMin) / m_flGridCell)), 0, iMax - 1);
	};

	const int iX0 = Cell(flX0, m_flGridMinX, m_nGridW);
	const int iY0 = Cell(flY0, m_flGridMinY, m_nGridH);
	const int iX1 = Cell(flX1, m_flGridMinX, m_nGridW);
	const int iY1 = Cell(flY1, m_flGridMinY, m_nGridH);

	static thread_local std::unordered_set<const CNavArea*> setVisited;
	setVisited.clear();

	for (int iY = iY0; iY <= iY1; ++iY)
	{
		for (int iX = iX0; iX <= iX1; ++iX)
		{
			for (CNavArea* pArea : m_vGrid[static_cast<size_t>(iY) * static_cast<size_t>(m_nGridW) + static_cast<size_t>(iX)])
			{
				if (setVisited.insert(pArea).second)
					vOut.push_back(pArea);
			}
		}
	}
}

bool CNavFile::Write(const char* szFilename)
{
	if (!m_bOK)
		return false;

	std::filesystem::path tFilePath;
	if (szFilename)
		tFilePath = std::filesystem::path(szFilename);
	else
	{
		const std::string sLevelName = SDK::GetLevelName();
		if (sLevelName.empty() || sLevelName == "None")
			return false;
		tFilePath = std::filesystem::current_path() / "unibox" / "Nav" / (sLevelName + ".nav");
	}
	if (tFilePath.empty())
		return false;
	if (m_vTailData.size() < sizeof(uint32_t))
		return false;

	if (m_vPlaces.size() > (std::numeric_limits<uint16_t>::max)() || m_vAreas.size() > (std::numeric_limits<uint32_t>::max)())
		return false;
	for (const auto& tPlace : m_vPlaces)
		if (tPlace.m_uLen > sizeof(tPlace.m_sName))
			return false;
	for (const auto& tArea : m_vAreas)
	{
		for (const auto& vConnections : tArea.m_vConnectionsDir)
			if (vConnections.size() > (std::numeric_limits<uint32_t>::max)())
				return false;
		if (tArea.m_vHidingSpots.size() > (std::numeric_limits<uint8_t>::max)() ||
			tArea.m_vSpotEncounters.size() > (std::numeric_limits<uint32_t>::max)() ||
			tArea.m_vPotentiallyVisibleAreas.size() > (std::numeric_limits<uint32_t>::max)())
			return false;
		for (const auto& tEncounter : tArea.m_vSpotEncounters)
			if (tEncounter.m_iFromDir < 0 || tEncounter.m_iFromDir > (std::numeric_limits<uint8_t>::max)() ||
				tEncounter.m_iToDir < 0 || tEncounter.m_iToDir > (std::numeric_limits<uint8_t>::max)() ||
				tEncounter.m_vSpots.size() > (std::numeric_limits<uint8_t>::max)())
				return false;
		for (const auto& vLadders : tArea.m_vLadders)
			if (vLadders.size() > (std::numeric_limits<uint32_t>::max)())
				return false;
	}

	std::error_code tError;
	if (!tFilePath.parent_path().empty())
		std::filesystem::create_directories(tFilePath.parent_path(), tError);
	if (tError)
		return false;

	std::filesystem::path tTempPath = tFilePath;
	tTempPath += ".tmp";
	std::ofstream file(tTempPath, std::ios::binary | std::ios::trunc);
	if (!file.is_open())
	{
		SDK::Output("CNavFile::Write", std::format("Couldn't open file {}", tFilePath.string()).c_str(), { 200, 150, 150 }, OUTPUT_CONSOLE | OUTPUT_DEBUG);
		return false;
	}

	uint32_t uMagic = 0xFEEDFACE;
	uint32_t uVersion = 16;
	uint32_t uSubVersion = 2;
	file.write((char*)&uMagic, sizeof(uint32_t));
	file.write((char*)&uVersion, sizeof(uint32_t));
	file.write((char*)&uSubVersion, sizeof(uint32_t));
	file.write((char*)&m_uBspSize, sizeof(uint32_t));
	file.write((char*)&m_bAnalyzed, sizeof(unsigned char));

	uint16_t uPlacesCount = static_cast<uint16_t>(m_vPlaces.size());
	file.write((char*)&uPlacesCount, sizeof(uint16_t));
	for (auto& tPlace : m_vPlaces)
	{
		file.write((char*)&tPlace.m_uLen, sizeof(uint16_t));
		file.write((char*)&tPlace.m_sName, tPlace.m_uLen);
	}

	file.write((char*)&m_bHasUnnamedAreas, sizeof(unsigned char));

	uint32_t uAreaCount = static_cast<uint32_t>(m_vAreas.size());
	file.write((char*)&uAreaCount, sizeof(uint32_t));
	for (auto& tArea : m_vAreas)
	{
		file.write((char*)&tArea.m_uId, sizeof(uint32_t));
		file.write((char*)&tArea.m_iAttributeFlags, sizeof(uint32_t));
		file.write((char*)&tArea.m_vNwCorner, sizeof(Vector));
		file.write((char*)&tArea.m_vSeCorner, sizeof(Vector));
		file.write((char*)&tArea.m_flNeZ, sizeof(float));
		file.write((char*)&tArea.m_flSwZ, sizeof(float));

		for (int iDir = 0; iDir < 4; iDir++)
		{
			uint32_t uConnectionCount = static_cast<uint32_t>(tArea.m_vConnectionsDir[iDir].size());
			file.write((char*)&uConnectionCount, sizeof(uint32_t));
			for (auto& tConnect : tArea.m_vConnectionsDir[iDir])
				file.write((char*)&tConnect.m_uId, sizeof(uint32_t));
		}

		uint8_t uHidingSpotCount = static_cast<uint8_t>(tArea.m_vHidingSpots.size());
		file.write((char*)&uHidingSpotCount, sizeof(uint8_t));
		for (auto& tHidingSpot : tArea.m_vHidingSpots)
		{
			file.write((char*)&tHidingSpot.m_uId, sizeof(uint32_t));
			file.write((char*)&tHidingSpot.m_vPos, sizeof(Vector));
			file.write((char*)&tHidingSpot.m_fFlags, sizeof(unsigned char));
		}

		uint32_t uEncounterSpotCount = static_cast<uint32_t>(tArea.m_vSpotEncounters.size());
		file.write((char*)&uEncounterSpotCount, sizeof(uint32_t));
		for (auto& tEncounterSpot : tArea.m_vSpotEncounters)
		{
			file.write((char*)&tEncounterSpot.m_tFrom.m_uId, sizeof(uint32_t));
			file.write((char*)&tEncounterSpot.m_iFromDir, sizeof(unsigned char));
			file.write((char*)&tEncounterSpot.m_tTo.m_uId, sizeof(uint32_t));
			file.write((char*)&tEncounterSpot.m_iToDir, sizeof(unsigned char));

			uint8_t uSpotCount = static_cast<uint8_t>(tEncounterSpot.m_vSpots.size());
			file.write((char*)&uSpotCount, sizeof(unsigned char));
			for (auto& tOrder : tEncounterSpot.m_vSpots)
			{
				file.write((char*)&tOrder.m_uId, sizeof(uint32_t));
				const unsigned char uT = static_cast<unsigned char>(std::clamp(tOrder.flT, 0.f, 1.f) * 255.f + 0.5f);
				file.write((char*)&uT, sizeof(unsigned char));
			}
		}

		file.write((char*)&tArea.m_uIndexType, sizeof(uint16_t));

		for (int iDir = 0; iDir < 2; iDir++)
		{
			uint32_t uLadderCount = static_cast<uint32_t>(tArea.m_vLadders[iDir].size());
			file.write((char*)&uLadderCount, sizeof(uint32_t));
			for (auto& uLadder : tArea.m_vLadders[iDir])
				file.write((char*)&uLadder, sizeof(uint32_t));
		}

		for (float& j : tArea.m_flEarliestOccupyTime)
			file.write((char*)&j, sizeof(float));

		for (float& j : tArea.m_flLightIntensity)
			file.write((char*)&j, sizeof(float));

		uint32_t uPotentiallyVisibleCount = static_cast<uint32_t>(tArea.m_vPotentiallyVisibleAreas.size());
		file.write((char*)&uPotentiallyVisibleCount, sizeof(uint32_t));
		for (auto& tVisibleArea : tArea.m_vPotentiallyVisibleAreas)
		{
			file.write((char*)&tVisibleArea.m_uId, sizeof(uint32_t));
			file.write((char*)&tVisibleArea.m_uAttributes, sizeof(unsigned char));
		}

		file.write((char*)&tArea.m_uInheritVisibilityFrom, sizeof(uint32_t));
		file.write((char*)&tArea.m_iTFAttributeFlags, sizeof(uint32_t));
	}
	file.write(m_vTailData.data(), static_cast<std::streamsize>(m_vTailData.size()));

	file.flush();
	if (!file)
	{
		file.close();
		std::filesystem::remove(tTempPath, tError);
		return false;
	}
	file.close();
	if (file.fail())
	{
		std::filesystem::remove(tTempPath, tError);
		return false;
	}

	std::filesystem::rename(tTempPath, tFilePath, tError);
	if (tError)
	{
		std::filesystem::remove(tTempPath, tError);
		return false;
	}
	return true;
}

namespace
{
	int s_iRoundState = -1;
	int s_iHighestCapturedPoint = -1;
	uint32_t s_uEpoch = 0;
	bool s_bInSetup = false;
	bool s_bWaitingForPlayers = false;
	bool s_bHaveOwners = false;
	std::array<int, 8> s_aOwners{};

	int RequiredCaptureIndex(const CNavArea& tArea)
	{
		if (tArea.m_iTFAttributeFlags & TF_NAV_WITH_FIFTH_POINT)
			return 4;
		if (tArea.m_iTFAttributeFlags & TF_NAV_WITH_FOURTH_POINT)
			return 3;
		if (tArea.m_iTFAttributeFlags & TF_NAV_WITH_THIRD_POINT)
			return 2;
		if (tArea.m_iTFAttributeFlags & TF_NAV_WITH_SECOND_POINT)
			return 1;
		return 0;
	}

	bool IsPointCaptureBlocked(const CNavArea& tArea, int iHighestCapturedPoint)
	{
		if (tArea.m_iTFAttributeFlags & TF_NAV_BLOCKED_UNTIL_POINT_CAPTURE)
			return iHighestCapturedPoint < RequiredCaptureIndex(tArea);

		if (tArea.m_iTFAttributeFlags & TF_NAV_BLOCKED_AFTER_POINT_CAPTURE)
			return iHighestCapturedPoint >= RequiredCaptureIndex(tArea);

		return false;
	}
}

void NavPolicy::Update()
{
	auto pGameRules = I::TFGameRules();
	const int iRoundState = pGameRules ? pGameRules->m_iRoundState() : -1;
	const bool bInSetup = pGameRules && pGameRules->m_bInSetup();
	const bool bWaitingForPlayers = pGameRules && pGameRules->m_bInWaitingForPlayers();
	if (iRoundState != s_iRoundState || bInSetup != s_bInSetup || bWaitingForPlayers != s_bWaitingForPlayers)
		s_uEpoch++;
	s_bInSetup = bInSetup;
	s_bWaitingForPlayers = bWaitingForPlayers;
	if (iRoundState == GR_STATE_PREROUND && s_iRoundState != iRoundState)
	{
		s_iHighestCapturedPoint = -1;
		s_bHaveOwners = false;
	}
	s_iRoundState = iRoundState;

	auto pObjective = H::Entities.GetObjectiveResource();
	if (!pObjective)
		return;

	const int nPoints = std::clamp(pObjective->m_iNumControlPoints(), 0, 8);
	if (!s_bHaveOwners)
	{
		for (int i = 0; i < nPoints; ++i)
			s_aOwners[i] = pObjective->m_iOwner(i);
		s_bHaveOwners = true;
		return;
	}

	bool bOwnersChanged = false;
	for (int i = 0; i < nPoints; ++i)
	{
		const int iOwner = pObjective->m_iOwner(i);
		if (iOwner != s_aOwners[i])
		{
			bOwnersChanged = true;
			if (iOwner == TF_TEAM_RED || iOwner == TF_TEAM_BLUE)
				s_iHighestCapturedPoint = std::max(s_iHighestCapturedPoint, i);
		}
		s_aOwners[i] = iOwner;
	}
	if (bOwnersChanged)
		s_uEpoch++;
}

void NavPolicy::Reset()
{
	s_iRoundState = -1;
	s_iHighestCapturedPoint = -1;
	s_bHaveOwners = false;
	s_aOwners = {};
	s_uEpoch++;
}

uint32_t NavPolicy::GetEpoch()
{
	return s_uEpoch;
}

NavPolicyState NavPolicy::Snapshot(int iTeam)
{
	NavPolicyState tState{};
	tState.m_iTeam = iTeam;
	tState.m_bIgnoreSetupGates = Vars::Misc::Movement::NavEngine::PathInSetup.Value;
	tState.m_iHighestCapturedPoint = s_iHighestCapturedPoint;

	if (auto pGameRules = I::TFGameRules())
	{
		tState.m_bInSetup = pGameRules->m_bInSetup()
			|| pGameRules->m_iRoundState() == GR_STATE_PREROUND;
		tState.m_bRoundWon = pGameRules->m_iRoundState() == GR_STATE_TEAM_WIN
			|| (F::GameObjectiveController.m_bVSH && !tState.m_bInSetup);
	}

	if (const CNavArea* pLocalArea = F::NavEngine.GetLocalNavArea())
		tState.m_bStartInEnemySpawn = IsEnemySpawn(*pLocalArea, iTeam);

	return tState;
}

bool NavPolicy::IsEnemySpawn(const CNavArea& tArea, int iTeam)
{
	const bool bRed = tArea.m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_RED;
	const bool bBlue = tArea.m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_BLUE;
	if (iTeam == TF_TEAM_RED)
		return bBlue && !bRed;
	if (iTeam == TF_TEAM_BLUE)
		return bRed && !bBlue;
	return false;
}

bool NavPolicy::IsAreaTraversable(const CNavArea& tArea, const NavPolicyState& tState)
{
	if (tArea.IsBlocked(tState.m_iTeam))
		return false;

	if (!tState.m_bIgnoreSetupGates && tState.m_bInSetup)
	{
		if (tState.m_iTeam == TF_TEAM_BLUE && tArea.m_iTFAttributeFlags & TF_NAV_BLUE_SETUP_GATE)
			return false;
		if (tState.m_iTeam == TF_TEAM_RED && tArea.m_iTFAttributeFlags & TF_NAV_RED_SETUP_GATE)
			return false;
	}

	if (IsPointCaptureBlocked(tArea, tState.m_iHighestCapturedPoint))
		return false;

	if (!tState.m_bRoundWon && !tState.m_bStartInEnemySpawn && IsEnemySpawn(tArea, tState.m_iTeam))
		return false;

	return true;
}
