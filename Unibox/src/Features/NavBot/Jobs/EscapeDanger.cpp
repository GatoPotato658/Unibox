#include "NavBotJobs.h"
#include "../NavBotCore.h"
#include "../NavBotConfig.h"
#include "../Hazards.h"
#include "../Objectives.h"
#include "../WorldTracker.h"

static bool IsHighDanger(const Hazard_t& tHazard)
{
	return tHazard.m_ePolicy != HazardPolicy::SoftCost
		|| tHazard.m_eKind == HazardKind::Sentry
		|| tHazard.m_eKind == HazardKind::Sticky
		|| tHazard.m_eKind == HazardKind::EnemyInvuln
		|| tHazard.m_eKind == HazardKind::Boss;
}

static bool IsMediumDanger(const Hazard_t& tHazard)
{
	return tHazard.m_eKind == HazardKind::SentryMedium || tHazard.m_eKind == HazardKind::EnemyNormal;
}

static bool CanUseEscapeArea(const Hazard_t* pHazard, bool bLowHealth)
{
	if (!pHazard)
		return true;
	if (IsHighDanger(*pHazard))
		return false;
	if (pHazard->m_eKind == HazardKind::SentryMedium)
		return false;
	if (pHazard->m_eKind == HazardKind::EnemyNormal)
		return !bLowHealth;
	return true;
}

static bool IsEscapePathSafe(CNavArea* pFrom, CNavArea* pTo, bool bLowHealth)
{
	if (!pFrom || !pTo)
		return false;

	std::vector<CNavArea*> vAreas;
	if (!F::NavEngine.GetPathAreas(pFrom, pTo, vAreas) || vAreas.empty())
		return false;

	for (size_t i = 1; i < vAreas.size(); i++)
	{
		const Hazard_t* pHazard = F::Hazards.GetHazard(vAreas[i]);
		if (!pHazard)
			continue;
		if ((pHazard->m_eKind != HazardKind::Boss && !CanUseEscapeArea(pHazard, bLowHealth)) || !std::isfinite(F::Hazards.GetCost(vAreas[i])))
			return false;
	}
	return true;
}

static float GetMedicUberFraction(CTFPlayer* pLocal)
{
	if (!pLocal || pLocal->m_iClass() != TF_CLASS_MEDIC)
		return 0.f;

	auto pMedigun = pLocal->GetWeaponInSlot(SLOT_SECONDARY);
	if (!pMedigun || pMedigun->GetWeaponID() != TF_WEAPON_MEDIGUN)
		return 0.f;

	return pMedigun->As<CWeaponMedigun>()->m_flChargeLevel();
}

const Hazard_t* CNavBotDanger::GetHazardAhead(CTFPlayer* pLocal) const
{
	if (!pLocal || !F::NavEngine.IsPathing())
		return nullptr;
	const auto& vCrumbs = F::NavEngine.GetCrumbs();
	if (vCrumbs.size() < 2)
		return nullptr;
	const Vector vLocalOrigin = pLocal->GetAbsOrigin();
	const Hazard_t* pWorst = nullptr;
	int iWorstRank = 0;
	size_t nChecked = 0;
	for (const auto& tCrumb : vCrumbs)
	{
		if (nChecked >= 6)
			break;
		if (!tCrumb.m_pNavArea)
			continue;
		Vector vDelta = tCrumb.m_vPos - vLocalOrigin; vDelta.z = 0.f;
		if (vDelta.LengthSqr() > 1000.f * 1000.f)
			break;
		++nChecked;
		const Hazard_t* pHazard = F::Hazards.GetHazard(tCrumb.m_pNavArea);
		if (!pHazard || !std::isfinite(F::Hazards.GetCost(tCrumb.m_pNavArea)))
			continue;
		if (F::Hazards.IsIgnored(*pHazard))
			continue;
		const int iRank = IsHighDanger(*pHazard) ? 3 : IsMediumDanger(*pHazard) ? 2
			: pHazard->m_eKind == HazardKind::SentryLow ? 1 : 0;
		if (iRank > iWorstRank)
		{
			iWorstRank = iRank;
			pWorst = pHazard;
			if (iWorstRank >= 3)
				break;
		}
	}
	return iWorstRank > 0 ? pWorst : nullptr;
}

bool CNavBotDanger::EvaluateDanger(CTFPlayer* pLocal, DangerEval_t& tOut) const
{
	tOut = {};
	if (!pLocal || !NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::EscapeDanger))
		return false;

	if (pLocal->IsInvulnerable())
		return false;

	if (NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::DontEscapeDangerIntel) && F::GameObjectiveController.m_eGameMode == TF_GAMETYPE_CTF)
	{
		const int iEnemyTeam = NavRuntime::GetEnemyTeam(pLocal);
		if (F::FlagController.GetCarrier(iEnemyTeam) == pLocal->entindex())
			return false;
	}

	if (F::NavEngine.m_eCurrentPriority > PriorityListEnum::EscapeDanger
		|| F::NavEngine.m_eCurrentPriority == PriorityListEnum::MeleeAttack
		|| F::NavEngine.m_eCurrentPriority == PriorityListEnum::RunSafeReload)
		return false;

	auto pLocalArea = F::NavEngine.GetLocalNavArea();
	if (!pLocalArea || NavJobUtils::IsSpawnArea(pLocalArea))
		return false;

	const auto& tClass = F::NavBotCore.m_tSelectedConfig;
	const auto tPers = NavBotConfig::GetPersonality();
	const float flHealth = NavJobUtils::GetHealthFraction(pLocal);
	const bool bVSHBoss = F::VSHController.IsBossLocal();
	const bool bStealthedSpy = NavBotConfig::IsStealthedSpy(pLocal);

	float flRetreatHp = bVSHBoss ? 0.f : std::clamp(tClass.m_flBaseRetreatHp * tPers.m_flRetreatHpMult, 0.14f, 0.88f);
	if (GetMedicUberFraction(pLocal) >= 0.60f)
		flRetreatHp = std::min(flRetreatHp + 0.16f, 0.92f);

	const Vector vLocalOrigin = pLocal->GetAbsOrigin();
	const int iLocalTeam = pLocal->m_iTeamNum();
	const int iLocalIdx = pLocal->entindex();
	int iEnemiesNear = 0;
	int iFriendliesNear = 0;
	Vector vClosestEnemyOrigin = {};
	float flClosestEnemyDistSqr = FLT_MAX;
	for (const auto& tPl : F::WorldTracker.GetPlayers())
	{
		if (!tPl.IsValid() || tPl.m_iEntIndex == iLocalIdx || tPl.m_eSource != TrackSourceEnum::Live)
			continue;

		const float flDistSqr = tPl.m_vOrigin.DistToSqr(vLocalOrigin);
		if (flDistSqr > 650.f * 650.f)
			continue;

		if (tPl.m_iTeam == iLocalTeam)
		{
			iFriendliesNear++;
		}
		else if (tPl.m_iTeam == TF_TEAM_RED || tPl.m_iTeam == TF_TEAM_BLUE)
		{
			iEnemiesNear++;
			if (flDistSqr < flClosestEnemyDistSqr)
			{
				flClosestEnemyDistSqr = flDistSqr;
				vClosestEnemyOrigin = tPl.m_vOrigin;
			}
		}
	}

	const bool bOutnumbered = !bVSHBoss && iEnemiesNear >= iFriendliesNear + tPers.m_iOutnumberTolerance
		&& !(pLocal->m_iClass() == TF_CLASS_HEAVY && flHealth >= 0.75f);
	if (bOutnumbered)
		flRetreatHp = std::min(flRetreatHp + 0.15f, 0.88f);

	tOut.m_flRetreatHp = flRetreatHp;
	tOut.m_bOutnumbered = bOutnumbered;

	const Hazard_t* pLocalHazard = F::Hazards.GetHazard(pLocalArea);
	if (pLocalHazard && F::Hazards.IsIgnored(*pLocalHazard))
		pLocalHazard = nullptr;

	const Hazard_t* pAheadHazard = nullptr;
	if (!pLocalHazard)
	{
		const bool bRespectAhead = F::NavEngine.m_eCurrentPriority != PriorityListEnum::Capture
			|| NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::SafeCapping);
		if (bRespectAhead)
		{
			const Hazard_t* pAhead = GetHazardAhead(pLocal);
			if (pAhead && pAhead->m_eKind != HazardKind::None && pAhead->m_eKind != HazardKind::EnemyDormant)
				pAheadHazard = pAhead;
		}
	}

	const Hazard_t* pEffective = pLocalHazard ? pLocalHazard : pAheadHazard;
	tOut.m_pHazard = pEffective;

	const float flHighHpThreshold = bVSHBoss ? 0.30f : (tPers.m_bIgnoreMediumDangerUnlessCritical ? 0.55f : 1.01f);
	float flScore = 0.f;

	if (pEffective)
	{
		tOut.m_vThreatOrigin = pEffective->m_vOrigin;
		switch (pEffective->m_eKind)
		{
		case HazardKind::Sentry:
		case HazardKind::Sticky:
		case HazardKind::EnemyInvuln:
			if (flHealth < flHighHpThreshold)
			{
				flScore = 1700.f;
				tOut.m_bHighDanger = true;
			}
			break;
		case HazardKind::Boss:
			flScore = 1750.f;
			tOut.m_bHighDanger = true;
			break;
		case HazardKind::SentryMedium:
			if (flHealth < flRetreatHp || (!tPers.m_bIgnoreMediumDangerUnlessCritical && flHealth < 0.72f))
				flScore = 1480.f;
			break;
		case HazardKind::EnemyNormal:
			if (bStealthedSpy && flHealth >= 0.50f)
				break;
			if (tPers.m_bIgnoreMediumDangerUnlessCritical)
			{
				if (flHealth < 0.28f)
					flScore = 1350.f;
			}
			else if (flHealth < flRetreatHp)
			{
				flScore = 1380.f + (flRetreatHp - flHealth) * 450.f;
			}
			break;
		case HazardKind::SentryLow:
			if (pAheadHazard && flHealth < flRetreatHp * 0.85f)
				flScore = 1300.f;
			break;
		default:
			break;
		}
	}
	else if (bOutnumbered && !bStealthedSpy && !vClosestEnemyOrigin.IsZero())
	{
		const float flOutnumHp = tPers.m_bIgnoreMediumDangerUnlessCritical ? 0.30f : flRetreatHp;
		if (flHealth < flOutnumHp)
		{
			tOut.m_vThreatOrigin = vClosestEnemyOrigin;
			flScore = 1360.f + (flOutnumHp - flHealth) * 400.f;
		}
	}

	if (flScore > 0.f)
	{
		tOut.m_bShouldEscape = true;
		tOut.m_flScore = flScore * tPers.m_flEscapeScoreScale;
	}
	return tOut.m_bShouldEscape;
}

bool CNavBotDanger::EscapeDanger(CTFPlayer* pLocal)
{
	DangerEval_t tEval{};
	if (!EvaluateDanger(pLocal, tEval))
	{
		if (F::NavEngine.m_eCurrentPriority == PriorityListEnum::EscapeDanger)
		{
			m_pEscapeTargetArea = nullptr;
			m_sDangerStatus = L"";
			F::NavEngine.CancelPath();
		}
		return false;
	}

	auto pLocalArea = F::NavEngine.GetLocalNavArea();
	if (!pLocalArea)
		return false;

	const bool bActiveEscapeJob = F::NavEngine.m_eCurrentPriority == PriorityListEnum::EscapeDanger;
	if (bActiveEscapeJob && F::NavEngine.IsPathing() && !m_tEscapeRepath.Run(0.30f))
		return true;

	const float flHealth = NavJobUtils::GetHealthFraction(pLocal);
	const bool bLowHealth = flHealth < tEval.m_flRetreatHp;
	const Vector vLocalOrigin = pLocal->GetAbsOrigin();

	if (bActiveEscapeJob && m_pEscapeTargetArea && CanUseEscapeArea(F::Hazards.GetHazard(m_pEscapeTargetArea), bLowHealth))
	{
		if (F::NavEngine.IsPathing())
			return true;

		if (F::NavEngine.NavTo(m_pEscapeTargetArea->m_vCenter, PriorityListEnum::EscapeDanger))
			return true;

		if (!m_tEscapeRefresh.Run(0.75f))
			return true;
	}

	Vector vThreatOrigin = tEval.m_vThreatOrigin;
	if (vThreatOrigin.IsZero() && F::BotUtils.m_tClosestEnemy.m_pPlayer)
		vThreatOrigin = F::BotUtils.m_tClosestEnemy.m_vOrigin;
	const bool bHasThreat = !vThreatOrigin.IsZero();
	const float flLocalThreatDist = bHasThreat ? vLocalOrigin.DistTo(vThreatOrigin) : 0.f;
	const Vector vThreatEye = vThreatOrigin + Vector(0.f, 0.f, PLAYER_CROUCHED_JUMP_HEIGHT);

	Vector vHealthAnchor = {};
	bool bHasHealthAnchor = false;
	if (flHealth < 0.65f)
	{
		float flBestHealthDistSqr = 1200.f * 1200.f;
		const float flNow = I::GlobalVars ? I::GlobalVars->curtime : 0.f;
		for (const auto& tSup : F::WorldTracker.GetSupplies())
		{
			if (!tSup.m_bHealth || !tSup.IsAvailable(flNow))
				continue;
			const float flDistSqr = tSup.m_vOrigin.DistToSqr(vLocalOrigin);
			if (flDistSqr < flBestHealthDistSqr)
			{
				flBestHealthDistSqr = flDistSqr;
				vHealthAnchor = tSup.m_vOrigin;
				bHasHealthAnchor = true;
			}
		}
	}

	Vector vFriendlyAnchor = {};
	bool bHasFriendlyAnchor = false;
	{
		float flBestFriendDistSqr = 1400.f * 1400.f;
		const int iLocalTeam = pLocal->m_iTeamNum();
		const int iLocalIdx = pLocal->entindex();
		for (const auto& tPl : F::WorldTracker.GetPlayers())
		{
			if (!tPl.IsValid() || tPl.m_iEntIndex == iLocalIdx || tPl.m_iTeam != iLocalTeam || tPl.m_eSource != TrackSourceEnum::Live)
				continue;
			const float flDistSqr = tPl.m_vOrigin.DistToSqr(vLocalOrigin);
			if (flDistSqr > 150.f * 150.f && flDistSqr < flBestFriendDistSqr)
			{
				flBestFriendDistSqr = flDistSqr;
				vFriendlyAnchor = tPl.m_vOrigin;
				bHasFriendlyAnchor = true;
			}
		}
		if (!bHasFriendlyAnchor)
			bHasFriendlyAnchor = ObjectiveUtils::GetTeamSpawnCenter(iLocalTeam, vFriendlyAnchor);
	}

	std::vector<CNavArea*> vAreaPointers;
	F::NavEngine.GetNavMap()->CollectAreasAround(vLocalOrigin, 950.f, vAreaPointers);

	std::vector<NavAreaScore_t> vSafeAreas;
	vSafeAreas.reserve(vAreaPointers.size());
	for (auto* pArea : vAreaPointers)
	{
		if (!pArea || pArea == pLocalArea)
			continue;
		if (!CanUseEscapeArea(F::Hazards.GetHazard(pArea), bLowHealth))
			continue;

		const float flDistToLocal = pArea->m_vCenter.DistTo(vLocalOrigin);
		if (flDistToLocal < 140.f)
			continue;

		float flScore = flDistToLocal * 0.45f;
		if (bHasThreat)
		{
			const float flDistToThreat = pArea->m_vCenter.DistTo(vThreatOrigin);
			const float flGain = std::clamp(flDistToThreat - flLocalThreatDist, -450.f, 600.f);
			flScore -= flGain * 0.65f;
		}
		if (bHasHealthAnchor)
			flScore += pArea->m_vCenter.DistTo(vHealthAnchor) * 0.22f;
		if (bHasFriendlyAnchor)
			flScore += pArea->m_vCenter.DistTo(vFriendlyAnchor) * 0.14f;

		vSafeAreas.push_back({ pArea, flScore });
	}

	std::sort(vSafeAreas.begin(), vSafeAreas.end(), [](const NavAreaScore_t& a, const NavAreaScore_t& b) -> bool
		{
			return a.m_flScore < b.m_flScore;
		});

	const size_t nCostCandidates = std::min<size_t>(vSafeAreas.size(), 14);
	std::vector<CNavArea*> vTargets;
	vTargets.reserve(nCostCandidates);
	for (size_t i = 0; i < nCostCandidates; ++i)
		vTargets.push_back(vSafeAreas[i].m_pArea);

	std::vector<float> vCosts;
	const bool bHasCosts = !vTargets.empty() && F::NavEngine.GetPathCostField(pLocalArea, vCosts, 3200.f, &vTargets);

	std::vector<NavAreaScore_t> vRanked;
	vRanked.reserve(nCostCandidates);
	for (size_t i = 0; i < nCostCandidates; ++i)
	{
		CNavArea* pArea = vSafeAreas[i].m_pArea;
		const float flPathCost = bHasCosts ? F::NavEngine.GetFieldCost(vCosts, pArea) : 0.f;
		if (bHasCosts && (!std::isfinite(flPathCost) || flPathCost >= FLT_MAX))
			continue;

		float flScore = flPathCost * 0.65f + vSafeAreas[i].m_flScore;
		if (bHasThreat && !F::NavEngine.IsVectorVisibleNavigation(vThreatEye, pArea->m_vCenter + Vector(0.f, 0.f, PLAYER_CROUCHED_JUMP_HEIGHT)))
			flScore -= 280.f;

		vRanked.push_back({ pArea, flScore });
	}

	std::sort(vRanked.begin(), vRanked.end(), [](const NavAreaScore_t& a, const NavAreaScore_t& b) -> bool
		{
			return a.m_flScore < b.m_flScore;
		});

	const float flMinClearance = std::max(140.f, F::NavBotCore.m_tSelectedConfig.m_flMinFullDanger * 1.15f);
	const int iLocalTeam = pLocal->m_iTeamNum();
	const int iLocalIdx = pLocal->entindex();
	int iPathChecks = 0;
	int iNavAttempts = 0;
	auto TryArea = [&](CNavArea* pArea) -> bool
		{
			if (!pArea || iNavAttempts >= 8)
				return false;

			for (const auto& tPl : F::WorldTracker.GetPlayers())
			{
				if (!tPl.IsValid() || tPl.m_iEntIndex == iLocalIdx || tPl.m_iTeam == iLocalTeam || tPl.m_eSource != TrackSourceEnum::Live)
					continue;
				if (tPl.m_iTeam != TF_TEAM_RED && tPl.m_iTeam != TF_TEAM_BLUE)
					continue;
				if (tPl.m_vOrigin.DistTo(pArea->m_vCenter) < flMinClearance)
					return false;
			}

			if (iPathChecks < 4)
			{
				iPathChecks++;
				if (!IsEscapePathSafe(pLocalArea, pArea, bLowHealth))
					return false;
			}

			iNavAttempts++;
			if (!F::NavEngine.NavTo(pArea->m_vCenter, PriorityListEnum::EscapeDanger))
				return false;

			m_pEscapeTargetArea = pArea;
			m_tEscapeRefresh.Update();
			m_sDangerStatus = tEval.m_bHighDanger ? L"Evade" : tEval.m_bOutnumbered ? L"Peel" : L"Retreat";
			return true;
		};

	for (const auto& tAreaScore : vRanked)
	{
		if (TryArea(tAreaScore.m_pArea))
			return true;
	}

	m_sDangerStatus = L"Cover";
	std::pair<CNavArea*, int> tHidingSpot{};
	if (bHasThreat && NavAreaUtils::FindClosestHidingSpot(pLocalArea, vThreatEye, 3, tHidingSpot) && tHidingSpot.first
		&& tHidingSpot.first->m_vCenter.DistToSqr(vLocalOrigin) <= 750.f * 750.f
		&& IsEscapePathSafe(pLocalArea, tHidingSpot.first, bLowHealth))
	{
		if (F::NavEngine.NavTo(tHidingSpot.first->m_vCenter, PriorityListEnum::EscapeDanger))
		{
			m_pEscapeTargetArea = tHidingSpot.first;
			m_tEscapeRefresh.Update();
			return true;
		}
	}

	return false;
}

bool CNavBotDanger::GetProjectileThreatRange(CBaseEntity* pEntity, int iLocalTeam, float& flOutRange)
{
	if (!pEntity || pEntity->m_iTeamNum() == iLocalTeam)
		return false;

	const auto iClassId = pEntity->GetClassID();
	if (iClassId == ETFClassID::CTFProjectile_Rocket)
	{
		if (!NavJobUtils::HasBlacklist(Vars::Misc::Movement::NavBot::BlacklistEnum::Projectiles))
			return false;

		flOutRange = Vars::Misc::Movement::NavBot::ProjectileDangerRange.Value;
		return true;
	}

	if (iClassId != ETFClassID::CTFGrenadePipebombProjectile)
		return false;

	switch (pEntity->As<CTFGrenadePipebombProjectile>()->m_iType())
	{
	case TF_GL_MODE_REMOTE_DETONATE:
		if (!NavJobUtils::HasBlacklist(Vars::Misc::Movement::NavBot::BlacklistEnum::Stickies))
			return false;

		flOutRange = Vars::Misc::Movement::NavBot::StickyDangerRange.Value;
		return true;
	case TF_GL_MODE_REGULAR:
		if (!NavJobUtils::HasBlacklist(Vars::Misc::Movement::NavBot::BlacklistEnum::Projectiles))
			return false;

		flOutRange = Vars::Misc::Movement::NavBot::ProjectileDangerRange.Value;
		return true;
	default:
		return false;
	}
}

bool CNavBotDanger::ThreatensPosition(CBaseEntity* pEntity, int iLocalTeam, const Vector& vPos, float& flOutDist)
{
	float flThreatRange = 0.f;
	if (!GetProjectileThreatRange(pEntity, iLocalTeam, flThreatRange))
		return false;

	flOutDist = pEntity->m_vecOrigin().DistTo(vPos);
	if (flOutDist >= flThreatRange)
		return false;

	return pEntity->GetClassID() != ETFClassID::CTFGrenadePipebombProjectile
		|| !CHazards::IsPipebombResting(pEntity)
		|| F::NavEngine.IsVectorVisibleNavigation(pEntity->m_vecOrigin(), vPos + Vector(0.f, 0.f, TFGame::HULL_HEIGHT * 0.5f), MASK_SHOT & ~CONTENTS_HITBOX);
}

static bool IsPositionSafe(const Vector& vPos, int iLocalTeam)
{
	float flDist = 0.f;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::WorldProjectile))
	{
		if (CNavBotDanger::ThreatensPosition(pEntity, iLocalTeam, vPos, flDist))
			return false;
	}
	return true;
}

bool CNavBotDanger::EscapeProjectiles(CTFPlayer* pLocal)
{
	if (!NavJobUtils::HasBlacklist(Vars::Misc::Movement::NavBot::BlacklistEnum::Stickies | Vars::Misc::Movement::NavBot::BlacklistEnum::Projectiles) || pLocal->IsInvulnerable())
		return false;

	if (F::NavEngine.m_eCurrentPriority > PriorityListEnum::EscapeDanger)
		return false;

	if (IsPositionSafe(pLocal->GetAbsOrigin(), pLocal->m_iTeamNum()))
	{
		m_pProjectileTargetArea = nullptr;
		F::NavEngine.CancelPathIf(PriorityListEnum::EscapeDanger);
		return false;
	}

	const bool bActiveEscapeJob = F::NavEngine.m_eCurrentPriority == PriorityListEnum::EscapeDanger;
	if (bActiveEscapeJob && F::NavEngine.IsPathing() && !m_tProjectileRepath.Run(0.35f))
		return true;

	if (bActiveEscapeJob && m_pProjectileTargetArea &&
		!F::Hazards.HasLethalHazard(m_pProjectileTargetArea) &&
		IsPositionSafe(m_pProjectileTargetArea->m_vCenter, pLocal->m_iTeamNum()))
	{
		if (F::NavEngine.IsPathing())
			return true;

		if (F::NavEngine.NavTo(m_pProjectileTargetArea->m_vCenter, PriorityListEnum::EscapeDanger))
			return true;

		if (!m_tEscapeRefresh.Run(1.f))
			return true;
	}

	auto pLocalArea = F::NavEngine.GetLocalNavArea();

	std::vector<NavAreaScore_t> vSafeAreas;
	std::vector<CNavArea*> vAreaPointers;

	F::NavEngine.GetNavMap()->CollectAreasAround(pLocal->GetAbsOrigin(), 1000.f, vAreaPointers);

	for (auto& pArea : vAreaPointers)
	{
		if (pArea == pLocalArea)
			continue;

		if (F::Hazards.HasLethalHazard(pArea))
			continue;

		if (IsPositionSafe(pArea->m_vCenter, pLocal->m_iTeamNum()))
		{
			float flDist = pArea->m_vCenter.DistTo(pLocal->GetAbsOrigin());
			vSafeAreas.push_back({ pArea, flDist });
		}
	}

	std::sort(vSafeAreas.begin(), vSafeAreas.end(),
		[](const NavAreaScore_t& a, const NavAreaScore_t& b)
		{
			return a.m_flScore < b.m_flScore;
		});

	int iAttempts = 0;
	for (const auto& tAreaScore : vSafeAreas)
	{
		if (iAttempts++ >= 12)
			break;
		if (F::NavEngine.NavTo(tAreaScore.m_pArea->m_vCenter, PriorityListEnum::EscapeDanger))
		{
			m_pProjectileTargetArea = tAreaScore.m_pArea;
			m_tEscapeRefresh.Update();
			return true;
		}
	}

	return false;
}

bool CNavBotDanger::EscapeSpawn(CTFPlayer* pLocal)
{
	if (!Vars::Misc::Movement::NavBot::EscapeSpawn.Value)
	{
		m_iSpawnExitAttempt = 0;
		F::NavEngine.CancelPathIf(PriorityListEnum::EscapeSpawn);
		return false;
	}

	CNavArea* pLocalArea = F::NavEngine.GetLocalNavArea();
	if (!pLocalArea)
		return false;

	if (!NavJobUtils::IsSpawnArea(pLocalArea))
	{
		m_iSpawnExitAttempt = 0;
		F::NavEngine.CancelPathIf(PriorityListEnum::EscapeSpawn);
		return false;
	}

	const bool bActive = F::NavEngine.m_eCurrentPriority == PriorityListEnum::EscapeSpawn;
	if (bActive || !m_tSpawnEscape.Run(2.f))
		return bActive;

	auto vExitAreas = F::NavEngine.GetRespawnRoomExitAreas();
	if (vExitAreas.empty())
		return false;

	const auto vLocalOrigin = pLocal->GetAbsOrigin();
	std::sort(vExitAreas.begin(), vExitAreas.end(), [&](CNavArea* a, CNavArea* b) -> bool
		{
			return a->m_vCenter.DistToSqr(vLocalOrigin) < b->m_vCenter.DistToSqr(vLocalOrigin);
		});

	return F::NavEngine.NavTo(vExitAreas[m_iSpawnExitAttempt++ % vExitAreas.size()]->m_vCenter, PriorityListEnum::EscapeSpawn);
}

void CNavBotDanger::ResetSpawn()
{
	m_iSpawnExitAttempt = 0;
	m_pEscapeTargetArea = nullptr;
	m_pProjectileTargetArea = nullptr;
	m_tEscapeRepath = Timer();
	m_tProjectileRepath = Timer();
	m_tSpawnEscape = Timer();
	m_sDangerStatus.clear();
}
