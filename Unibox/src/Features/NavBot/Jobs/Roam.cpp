#include "NavBotJobs.h"
#include "../Hazards.h"
#include "../Objectives.h"

static std::pair<CBaseEntity*, float> FindClosestThreatToArea(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CNavArea* pArea)
{
	if (!pLocal || !pWeapon || !pArea)
		return { nullptr, FLT_MAX };

	CBaseEntity* pClosestEnemy = nullptr;
	float flBestDist = FLT_MAX;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
	{
		if (F::BotUtils.ShouldTarget(pLocal, pWeapon, pEntity->entindex()) != ShouldTargetEnum::Target)
			continue;

		Vector vEnemyOrigin = {};
		if (!F::BotUtils.GetDormantOrigin(pEntity->entindex(), &vEnemyOrigin))
			continue;

		const float flDist = vEnemyOrigin.DistTo(pArea->m_vCenter);
		if (flDist >= flBestDist)
			continue;

		flBestDist = flDist;
		pClosestEnemy = pEntity;
	}

	return { pClosestEnemy, flBestDist };
}

static constexpr float kEngineerRoamEnemyClearance = 600.f;
static constexpr float kEngineerRoamEscapeTolerance = 16.f;

static float GetEngineerRoamHazardCost(CNavArea* pArea)
{
	const auto pHazard = F::Hazards.GetHazard(pArea);
	if (!pHazard)
		return 0.f;

	int iBlacklist = 0;
	switch (pHazard->m_eKind)
	{
	case HazardKind::EnemyNormal:
	case HazardKind::EnemyDormant:
	case HazardKind::EnemyInvuln:
	case HazardKind::Boss:
		iBlacklist = Vars::Misc::Movement::NavBot::BlacklistEnum::Players;
		break;
	case HazardKind::Sentry:
	case HazardKind::SentryMedium:
	case HazardKind::SentryLow:
		iBlacklist = Vars::Misc::Movement::NavBot::BlacklistEnum::Sentries;
		break;
	case HazardKind::Sticky:
		iBlacklist = Vars::Misc::Movement::NavBot::BlacklistEnum::Stickies;
		break;
	default:
		return 0.f;
	}
	if (!NavJobUtils::HasBlacklist(iBlacklist))
		return 0.f;
	if (pHazard->m_ePolicy != HazardPolicy::SoftCost)
		return std::numeric_limits<float>::infinity();
	return pHazard->m_flCost;
}

static float GetEngineerRoamEnemyDistance(CNavArea* pArea, const std::vector<Vector>& vEnemies)
{
	float flClosest = FLT_MAX;
	for (const auto& vEnemy : vEnemies)
		flClosest = std::min(flClosest, pArea->GetNearestPoint(Vector2D(vEnemy.x, vEnemy.y)).DistTo(vEnemy));
	return flClosest;
}

static bool IsSafeEngineerRoamSegment(const Vector& vFrom, const Vector& vTo,
	const Vector& vLocalOrigin, const std::vector<Vector>& vEnemies)
{
	const Vector vDelta = vTo - vFrom;
	const float flLengthSqr = vDelta.LengthSqr();
	for (const auto& vEnemy : vEnemies)
	{
		const float flT = flLengthSqr > 0.001f ? std::clamp((vEnemy - vFrom).Dot(vDelta) / flLengthSqr, 0.f, 1.f) : 0.f;
		const float flMinDistance = std::min(kEngineerRoamEnemyClearance,
			std::max(vLocalOrigin.DistTo(vEnemy) - kEngineerRoamEscapeTolerance, 0.f));
		if ((vFrom + vDelta * flT).DistTo(vEnemy) < flMinDistance)
			return false;
	}
	return true;
}

static bool IsSafeEngineerRoamPath(const std::vector<CNavArea*>& vPath, CNavArea* pLocalArea,
	const Vector& vLocalOrigin, const std::vector<Vector>& vEnemies, bool bCheckInitialSegment)
{
	const float flStartingHazard = GetEngineerRoamHazardCost(pLocalArea);
	bool bClearOfHazard = flStartingHazard <= 0.f;
	bool bLeftLocalArea = false;
	for (auto pArea : vPath)
	{
		if (!pArea)
			return false;
		if (pArea == pLocalArea)
			continue;

		if (!bLeftLocalArea && bCheckInitialSegment)
		{
			const auto tPoints = F::NavEngine.GetNavMap()->DeterminePoints(pLocalArea, pArea);
			if (!IsSafeEngineerRoamSegment(vLocalOrigin, tPoints.m_vCenter, vLocalOrigin, vEnemies))
				return false;
		}
		bLeftLocalArea = true;

		const float flHazard = GetEngineerRoamHazardCost(pArea);
		if (!std::isfinite(flHazard) || (flHazard > 0.f && (bClearOfHazard || flHazard > flStartingHazard)))
			return false;
		if (flHazard <= 0.f)
			bClearOfHazard = true;

		for (const auto& vEnemy : vEnemies)
		{
			const float flMinDistance = std::min(kEngineerRoamEnemyClearance,
				std::max(vLocalOrigin.DistTo(vEnemy) - kEngineerRoamEscapeTolerance, 0.f));
			if (pArea->GetNearestPoint(Vector2D(vEnemy.x, vEnemy.y)).DistTo(vEnemy) < flMinDistance)
				return false;
		}
	}
	return true;
}

bool CNavBotRoam::GetDefendTarget(CTFPlayer* pLocal, Vector& vOut)
{
	const int iEnemyTeam = NavRuntime::GetEnemyTeam(pLocal);
	const Vector vLocalOrigin = pLocal->GetAbsOrigin();

	F::NavBotCapture.m_bOverwriteCapture = false;
	if (F::GameObjectiveController.m_bVSH)
		return F::VSHController.GetGatherPoint(pLocal, vOut);

	switch (F::GameObjectiveController.m_eGameMode)
	{
	case TF_GAMETYPE_CP:
	{
		std::pair<int, Vector> tInfo;
		if (!F::CPController.GetClosestControlPointInfo(vLocalOrigin, iEnemyTeam, tInfo, true))
			return false;
		vOut = tInfo.second;
		return true;
	}
	case TF_GAMETYPE_ESCORT:
		if (F::GameObjectiveController.m_bTugOfWar)
			return F::PLController.GetClosestPayloadPos(vLocalOrigin, pLocal->m_iTeamNum(), vOut);
		if (F::GameObjectiveController.m_bPayloadHybrid)
		{
			std::pair<int, Vector> tInfo;
			if (F::CPController.GetClosestControlPointInfo(vLocalOrigin, iEnemyTeam, tInfo, true))
			{
				vOut = tInfo.second;
				return true;
			}
		}
		return F::PLController.GetClosestPayloadPos(vLocalOrigin, iEnemyTeam, vOut);
	case TF_GAMETYPE_CTF:
		return F::GameObjectiveController.m_bHaarp && F::NavBotCapture.GetCtfGoal(pLocal, pLocal->m_iTeamNum(), iEnemyTeam, vOut);
	default:
		return false;
	}
}

bool CNavBotRoam::RunDefend(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, const Vector& vTarget)
{
	const Vector vLocalOrigin = pLocal->GetAbsOrigin();
	auto pClosestNav = F::NavEngine.FindClosestNavArea(vTarget);
	if (!pClosestNav)
		return false;

	constexpr float kMaxDefendSpotOffset = 550.f;
	if (m_pDefendSpotArea && F::NavEngine.IsPathingFor(PriorityListEnum::Patrol)
		&& m_pDefendSpotArea->m_vCenter.DistToSqr(vTarget) <= kMaxDefendSpotOffset * kMaxDefendSpotOffset
		&& F::NavEngine.m_vLastDestination.DistToSqr(m_pDefendSpotArea->m_vCenter) <= 128.f * 128.f
		&& m_pDefendSpotArea->m_vCenter.DistTo(vLocalOrigin) > 250.f)
	{
		m_bDefending = true;
		return true;
	}

	const auto [pClosestEnemy, flBestDist] = FindClosestThreatToArea(pLocal, pWeapon, pClosestNav);

	Vector vVischeckPoint = {};
	const bool bVischeck = pClosestEnemy && flBestDist <= 900.f;
	if (bVischeck)
	{
		if (!F::BotUtils.GetDormantOrigin(pClosestEnemy->entindex(), &vVischeckPoint))
			vVischeckPoint = pClosestEnemy->GetAbsOrigin();
		vVischeckPoint.z += PLAYER_CROUCHED_JUMP_HEIGHT;
	}

	CNavArea* pDefendArea = pClosestNav;
	if (bVischeck)
	{
		std::pair<CNavArea*, int> tHidingSpot;
		if (NavAreaUtils::FindClosestHidingSpot(pClosestNav, vVischeckPoint, 2, tHidingSpot, true)
			&& tHidingSpot.first
			&& tHidingSpot.first->m_vCenter.DistToSqr(vTarget) <= kMaxDefendSpotOffset * kMaxDefendSpotOffset)
		{
			pDefendArea = tHidingSpot.first;
		}
	}

	if (pDefendArea->m_vCenter.DistTo(vLocalOrigin) <= 250.f)
	{
		F::NavEngine.CancelPath();
		m_pDefendSpotArea = nullptr;
		m_bDefending = true;
		return true;
	}

	if (!F::NavEngine.NavTo(pDefendArea->m_vCenter, PriorityListEnum::Patrol))
		return false;

	m_pDefendSpotArea = pDefendArea;
	m_bDefending = true;
	return true;
}

bool CNavBotRoam::Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	auto pMap = F::NavEngine.GetNavMap();
	if (!pMap)
	{
		Reset();
		return false;
	}

	const void* pAreaData = pMap->m_navfile.m_vAreas.data();
	const size_t nAreaCount = pMap->m_navfile.m_vAreas.size();
	if (m_pLastMap != pMap || m_pLastAreaData != pAreaData || m_nLastAreaCount != nAreaCount)
	{
		Reset();
		m_pLastMap = pMap;
		m_pLastAreaData = pAreaData;
		m_nLastAreaCount = nAreaCount;
	}

	if (m_tVisitedAreasClear.Run(60.f) || m_vVisitedAreas.size() > 40)
	{
		m_vVisitedAreas.clear();
		m_iConsecutiveFails = 0;
	}

	if (!m_tRoamTimer.Run(0.5f))
		return F::NavEngine.m_eCurrentPriority == PriorityListEnum::Patrol && (m_bDefending || m_pCurrentTargetArea);

	if (F::NavEngine.m_eCurrentPriority > PriorityListEnum::Patrol)
		return false;

	const Vector vLocalOrigin = pLocal->GetAbsOrigin();
	Vector vObjectiveAnchor = {};
	bool bHasObjectiveAnchor = false;
	const bool bSafeEngineerRoam = F::NavBotEngineer.IsEngieMode(pLocal);

	if (NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::DefendObjectives) && !bSafeEngineerRoam)
	{
		bHasObjectiveAnchor = GetDefendTarget(pLocal, vObjectiveAnchor);
		if (F::NavBotCapture.m_bOverwriteCapture)
		{
			F::NavEngine.CancelPath();
			m_bDefending = true;
			return true;
		}

		if (bHasObjectiveAnchor && RunDefend(pLocal, pWeapon, vObjectiveAnchor))
			return true;
	}

	if (!bHasObjectiveAnchor)
	{
		const auto& tMission = F::MissionBoard.GetMission();
		if (tMission.m_bValid && !tMission.m_vPos.IsZero())
		{
			vObjectiveAnchor = tMission.m_vPos;
			bHasObjectiveAnchor = true;
		}
		else
		{
			bHasObjectiveAnchor = F::VSHController.GetPatrolAnchor(pLocal, vObjectiveAnchor)
				|| F::GameObjectiveController.GetBattleAnchor(pLocal->m_iTeamNum(), vObjectiveAnchor);
		}
	}

	m_bDefending = false;
	m_pDefendSpotArea = nullptr;
	std::vector<Vector> vEnemies;
	CNavArea* pLocalArea = nullptr;
	if (bSafeEngineerRoam)
	{
		for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
		{
			if (!pEntity)
				continue;
			auto pEnemy = pEntity->As<CTFPlayer>();
			if (pEnemy && pEnemy->IsAlive() && !pEnemy->IsDormant())
				vEnemies.push_back(pEnemy->GetAbsOrigin());
		}
		pLocalArea = F::NavEngine.GetPathStartArea(pLocal, vLocalOrigin);
		if (!pLocalArea)
		{
			F::NavEngine.CancelPathIf(PriorityListEnum::Patrol);
			m_pCurrentTargetArea = nullptr;
			return false;
		}
	}

	if (m_pCurrentTargetArea && F::NavEngine.m_eCurrentPriority == PriorityListEnum::Patrol)
	{
		bool bBlacklisted = false;
		{
			std::lock_guard lock(pMap->m_mutex);
			bBlacklisted = pMap->IsAreaBlocked(m_pCurrentTargetArea, I::GlobalVars->tickcount);
		}
		const bool bReached = F::NavEngine.GetLocalNavArea() == m_pCurrentTargetArea;
		const bool bPathTargetsArea = F::NavEngine.m_vLastDestination.DistToSqr(m_pCurrentTargetArea->m_vCenter) <= 128.f * 128.f;
		if (bSafeEngineerRoam)
		{
			std::vector<CNavArea*> vPath;
			Vector vPrevious = vLocalOrigin;
			bool bSafeSegments = true;
			for (const auto& tCrumb : F::NavEngine.GetCrumbs())
			{
				vPath.push_back(tCrumb.m_pNavArea);
				if (!IsSafeEngineerRoamSegment(vPrevious, tCrumb.m_vPos, vLocalOrigin, vEnemies))
					bSafeSegments = false;
				vPrevious = tCrumb.m_vPos;
			}
			const bool bHaveCrumbs = !vPath.empty();
			const bool bPathFound = bHaveCrumbs || bReached
				|| F::NavEngine.GetPathAreas(pLocalArea, m_pCurrentTargetArea, vPath);
			bool bSafeRequestedPath = true;
			if (bHaveCrumbs && !bReached && !bPathTargetsArea)
			{
				std::vector<CNavArea*> vRequestedPath;
				bSafeRequestedPath = F::NavEngine.GetPathAreas(pLocalArea, m_pCurrentTargetArea, vRequestedPath)
					&& IsSafeEngineerRoamPath(vRequestedPath, pLocalArea, vLocalOrigin, vEnemies, true);
			}
			const float flTargetHazard = GetEngineerRoamHazardCost(m_pCurrentTargetArea);
			const bool bUnsafe = bBlacklisted || !bPathFound || !bSafeSegments || !bSafeRequestedPath
				|| !std::isfinite(flTargetHazard) || flTargetHazard > 0.f
				|| GetEngineerRoamEnemyDistance(m_pCurrentTargetArea, vEnemies) < kEngineerRoamEnemyClearance
				|| !IsSafeEngineerRoamPath(vPath, pLocalArea, vLocalOrigin, vEnemies, !bHaveCrumbs);
			if (bUnsafe)
			{
				F::NavEngine.CancelPathIf(PriorityListEnum::Patrol);
				m_pCurrentTargetArea = nullptr;
			}
		}
		if (m_pCurrentTargetArea)
		{
			if (!bBlacklisted && ((F::NavEngine.IsPathing() && bPathTargetsArea)
				|| (!bReached && F::NavEngine.NavTo(m_pCurrentTargetArea->m_vCenter, PriorityListEnum::Patrol))))
				return true;
		}
	}
	m_pCurrentTargetArea = nullptr;
	if (bSafeEngineerRoam)
		F::NavEngine.CancelPathIf(PriorityListEnum::Patrol);

	if (!pLocalArea)
		pLocalArea = F::NavEngine.GetLocalNavArea(vLocalOrigin);
	if (!pLocalArea)
		pLocalArea = F::NavEngine.GetPathStartArea(pLocal, vLocalOrigin);
	if (!pLocalArea)
		return false;

	const float flPreferredPatrolDistance = bSafeEngineerRoam ? 1000.f : 2200.f;
	const float flNearPenaltyStart = bSafeEngineerRoam ? 300.f : 800.f;
	const float flLongPenaltyStart = bSafeEngineerRoam ? 2200.f : 4200.f;
	const float flLongPenaltyCap = bSafeEngineerRoam ? 3000.f : 5600.f;

	struct RoamCandidate_t
	{
		CNavArea* m_pArea = nullptr;
		float m_flDangerCost = 0.f;
	};

	std::vector<RoamCandidate_t> vCandidates;
	{
		const int iNowTick = I::GlobalVars->tickcount;
		std::lock_guard lock(pMap->m_mutex);
		for (auto& tArea : pMap->m_navfile.m_vAreas)
		{
			if (NavJobUtils::IsSpawnArea(&tArea) || pMap->IsPerch(&tArea))
				continue;

			if (pMap->IsAreaBlocked(&tArea, iNowTick))
				continue;

			const float flDangerCost = bSafeEngineerRoam ? GetEngineerRoamHazardCost(&tArea) : F::Hazards.GetCost(&tArea);
			if (std::isfinite(flDangerCost) && (!bSafeEngineerRoam
				|| (&tArea != pLocalArea && flDangerCost <= 0.f
					&& GetEngineerRoamEnemyDistance(&tArea, vEnemies) >= kEngineerRoamEnemyClearance)))
				vCandidates.push_back({ &tArea, flDangerCost });
		}
	}

	if (vCandidates.empty())
		return false;

	std::vector<NavAreaScore_t> vScoredAreas;
	vScoredAreas.reserve(vCandidates.size());
	const float flLocalToObjective = bHasObjectiveAnchor ? vLocalOrigin.DistTo(vObjectiveAnchor) : 0.f;

	for (const auto& tCandidate : vCandidates)
	{
		auto pArea = tCandidate.m_pArea;
		const float flDist = pArea->m_vCenter.DistTo(vLocalOrigin);

		float flObjectiveScore = 0.f;
		if (bHasObjectiveAnchor)
		{
			const float flAreaToObjective = pArea->m_vCenter.DistTo(vObjectiveAnchor);
			flObjectiveScore = std::clamp((flLocalToObjective - flAreaToObjective) / 1200.f, -1.f, 1.f) * 900.f;
		}

		const float flSafetyPenalty = std::clamp(tCandidate.m_flDangerCost, 0.f, 8000.f) * 0.08f;

		const float flDistanceFit = 1.f - std::clamp(std::fabs(flDist - flPreferredPatrolDistance) / flPreferredPatrolDistance, 0.f, 1.f);
		float flDistanceScore = flDistanceFit * 650.f;
		if (flDist < flNearPenaltyStart)
			flDistanceScore -= (1.f - flDist / flNearPenaltyStart) * 450.f;
		if (flDist > flLongPenaltyStart)
			flDistanceScore -= std::clamp((flDist - flLongPenaltyStart) / (flLongPenaltyCap - flLongPenaltyStart), 0.f, 1.f) * 420.f;

		float flVisitedPenalty = 0.f;
		for (auto pVisited : m_vVisitedAreas)
		{
			if (pVisited && pArea->m_vCenter.DistTo(pVisited->m_vCenter) < 750.f)
			{
				flVisitedPenalty = 500.f;
				break;
			}
		}

		vScoredAreas.push_back({ pArea, flObjectiveScore - flSafetyPenalty + flDistanceScore - flVisitedPenalty });
	}

	const auto fScoreGreater = [](const NavAreaScore_t& a, const NavAreaScore_t& b)
		{
			return a.m_flScore > b.m_flScore;
		};
	const size_t uPathCostCandidates = std::min<size_t>(vScoredAreas.size(), 16);
	std::partial_sort(vScoredAreas.begin(), vScoredAreas.begin() + uPathCostCandidates, vScoredAreas.end(), fScoreGreater);
	std::vector<CNavArea*> vCostTargets(uPathCostCandidates, nullptr);
	for (size_t i = 0; i < uPathCostCandidates; i++)
		vCostTargets[i] = vScoredAreas[i].m_pArea;

	std::vector<float> vPathCost;
	F::NavEngine.GetPathCostField(pLocalArea, vPathCost, 12000.f, &vCostTargets);

	for (size_t i = 0; i < uPathCostCandidates; i++)
	{
		const float flPathCost = vCostTargets[i] ? F::NavEngine.GetFieldCost(vPathCost, vCostTargets[i]) : FLT_MAX;
		if (std::isfinite(flPathCost) && flPathCost < FLT_MAX)
			vScoredAreas[i].m_flScore -= flPathCost * 0.12f;
		else
			vScoredAreas[i].m_flScore -= 1200.f;
	}

	if (uPathCostCandidates > 0)
		std::sort(vScoredAreas.begin(), vScoredAreas.end(), fScoreGreater);

	int iAttempts = 0;
	for (const auto& tAreaScore : vScoredAreas)
	{
		if (iAttempts++ >= (bSafeEngineerRoam ? 8 : 41))
			break;

		if (bSafeEngineerRoam)
		{
			std::vector<CNavArea*> vPath;
			if (!F::NavEngine.GetPathAreas(pLocalArea, tAreaScore.m_pArea, vPath)
				|| !IsSafeEngineerRoamPath(vPath, pLocalArea, vLocalOrigin, vEnemies, true))
				continue;
		}

		if (F::NavEngine.NavTo(tAreaScore.m_pArea->m_vCenter, PriorityListEnum::Patrol))
		{
			m_pCurrentTargetArea = tAreaScore.m_pArea;
			m_vVisitedAreas.push_back(tAreaScore.m_pArea);
			m_iConsecutiveFails = 0;
			return true;
		}
	}

	if (++m_iConsecutiveFails >= 3)
	{
		m_vVisitedAreas.clear();
		m_iConsecutiveFails = 0;
	}

	return false;
}

void CNavBotRoam::Reset()
{
	m_pCurrentTargetArea = nullptr;
	m_pDefendSpotArea = nullptr;
	m_pLastMap = nullptr;
	m_pLastAreaData = nullptr;
	m_nLastAreaCount = 0;
	m_iConsecutiveFails = 0;
	m_bDefending = false;
	m_vVisitedAreas.clear();
}
