#include "Hazards.h"
#include "BotUtils.h"
#include "NavBotCore.h"
#include "NavEngine.h"
#include "Objectives.h"
#include "WorldTracker.h"

static float GetPlayerDangerRadius(CTFPlayer* pLocal)
{
	if (!pLocal)
		return 320.f;
	return F::NavBotCore.m_tSelectedConfig.m_flEnemyHazardRadius;
}

float CHazards::CostForKind(HazardKind eKind)
{
	switch (eKind)
	{
	case HazardKind::Sentry:         return HAZARD_COST_SENTRY;
	case HazardKind::SentryMedium:   return HAZARD_COST_SENTRY_MEDIUM;
	case HazardKind::SentryLow:      return HAZARD_COST_SENTRY_LOW;
	case HazardKind::EnemyInvuln:    return HAZARD_COST_ENEMY_INVULN;
	case HazardKind::Sticky:         return HAZARD_COST_STICKY;
	case HazardKind::Boss:           return HAZARD_COST_BOSS;
	case HazardKind::EnemyNormal:    return HAZARD_COST_ENEMY_NORMAL;
	case HazardKind::EnemyDormant:   return HAZARD_COST_ENEMY_DORMANT;
	default:                         return 0.f;
	}
}

int CHazards::PriorityForKind(HazardKind eKind)
{
	switch (eKind)
	{
	case HazardKind::Sentry:         return 100;
	case HazardKind::EnemyInvuln:    return 90;
	case HazardKind::Sticky:         return 80;
	case HazardKind::Boss:           return 85;
	case HazardKind::SentryMedium:   return 70;
	case HazardKind::SentryLow:      return 50;
	case HazardKind::EnemyNormal:    return 30;
	case HazardKind::EnemyDormant:   return 20;
	default:                         return 0;
	}
}

void CHazards::RecordHazard(CNavArea* pArea, HazardKind eKind, HazardPolicy ePolicy, float flCost, const Vector& vOrigin, int iExpireTick)
{
	if (!pArea) return;

	auto& tHazard = m_mAreaHazards[pArea];
	if (PriorityForKind(eKind) < PriorityForKind(tHazard.m_eKind))
		return;

	tHazard.m_iLastUpdateTick = m_iLastUpdateTick;
	tHazard.m_eKind = eKind;
	tHazard.m_ePolicy = ePolicy;
	tHazard.m_flCost = std::max(tHazard.m_flCost, flCost);
	tHazard.m_vOrigin = vOrigin;
	if (iExpireTick) tHazard.m_iExpireTick = std::max(tHazard.m_iExpireTick, iExpireTick);
}

void CHazards::Reset()
{
	m_mAreaHazards.clear();
	m_mSentryCoverage.clear();
	m_mStickyCoverage.clear();
	m_flStandingEyeHeight = TFGame::VIEW_HEIGHT_DEFAULT;
	m_iLastUpdateTick = 0;
	m_pStandingHazardArea = nullptr;
	m_bIgnoreSentries = false;
}

float CHazards::GetCost(CNavArea* pArea) const
{
	if (!pArea || pArea == m_pStandingHazardArea) return 0.f;

	auto it = m_mAreaHazards.find(pArea);
	if (it == m_mAreaHazards.end()) return 0.f;

	const auto& tHazard = it->second;
	if (IsIgnored(tHazard))
		return 0.f;

	if (tHazard.m_ePolicy == HazardPolicy::HardBlock || tHazard.m_ePolicy == HazardPolicy::TempForbid)
		return std::numeric_limits<float>::infinity();

	return tHazard.m_flCost;
}

const Hazard_t* CHazards::GetHazard(CNavArea* pArea) const
{
	const auto it = m_mAreaHazards.find(pArea);
	return it != m_mAreaHazards.end() ? &it->second : nullptr;
}

void CHazards::SnapshotCosts(std::unordered_map<CNavArea*, float>& mOut) const
{
	mOut.clear();
	mOut.reserve(m_mAreaHazards.size());
	for (const auto& [pArea, tHazard] : m_mAreaHazards)
	{
		if (pArea == m_pStandingHazardArea || IsIgnored(tHazard))
			continue;

		if (tHazard.m_ePolicy == HazardPolicy::HardBlock || tHazard.m_ePolicy == HazardPolicy::TempForbid)
			mOut[pArea] = std::numeric_limits<float>::infinity();
		else
			mOut[pArea] = tHazard.m_flCost;
	}
}

bool CHazards::HasHazard(CNavArea* pArea) const
{
	if (!pArea) return false;
	return m_mAreaHazards.contains(pArea);
}

bool CHazards::HasLethalHazard(CNavArea* pArea) const
{
	if (!pArea) return false;
	const auto it = m_mAreaHazards.find(pArea);
	if (it == m_mAreaHazards.end() || IsIgnored(it->second))
		return false;
	return it->second.m_ePolicy != HazardPolicy::SoftCost || IsLethalHazard(it->second.m_eKind);
}

void CHazards::UpdateBotStanding(CNavArea* pLocalArea)
{
	if (!pLocalArea) { m_pStandingHazardArea = nullptr; return; }
	auto it = m_mAreaHazards.find(pLocalArea);
	m_pStandingHazardArea = it != m_mAreaHazards.end()
		&& it->second.m_ePolicy != HazardPolicy::SoftCost
		&& PriorityForKind(it->second.m_eKind) >= PriorityForKind(HazardKind::SentryMedium)
		? pLocalArea : nullptr;
}

void CHazards::ExpireStale()
{
	const int iNow = I::GlobalVars->tickcount;

	std::erase_if(m_mAreaHazards, [iNow](const auto& e)
		{
			const auto& tHazard = e.second;
			const bool bExpiredByTick = tHazard.m_iExpireTick && tHazard.m_iExpireTick < iNow;
			const bool bStale = std::abs(iNow - tHazard.m_iLastUpdateTick) > TIME_TO_TICKS(2.0f);
			return bExpiredByTick || bStale;
		});
	if (m_pStandingHazardArea && !m_mAreaHazards.contains(m_pStandingHazardArea))
		m_pStandingHazardArea = nullptr;
}

void CHazards::Update(CTFPlayer* pLocal)
{
	if (!pLocal || !F::NavEngine.IsNavMeshLoaded()) return;

	static Timer tUpdate;
	if (!tUpdate.Run(0.1f)) return;

	m_iLastUpdateTick = I::GlobalVars->tickcount;
	ExpireStale();

	m_flPlayerScanRadius = GetPlayerDangerRadius(pLocal);

	if (!F::ZIController.IsZombie())
	{
		UpdatePlayers(pLocal);
		UpdateBoss(pLocal);
		UpdateBuildings(pLocal);
	}
	UpdateProjectiles(pLocal);
}

void CHazards::UpdatePlayers(CTFPlayer* pLocal)
{
	const auto eBlMask = Vars::Misc::Movement::NavBot::Blacklist.Value;
	if (!(eBlMask & Vars::Misc::Movement::NavBot::BlacklistEnum::Players))
		return;

	auto* pMap = F::NavEngine.GetNavMap();
	if (!pMap || F::VSHController.IsBossLocal()) return;

	const bool bStealthedSpy = NavBotConfig::IsStealthedSpy(pLocal);
	const bool bSquishyLocal = pLocal->GetMaxHealth() <= 150;
	const int iLocalTeam = pLocal->m_iTeamNum();
	const int iLocalIdx = pLocal->entindex();
	const float flCurTime = I::GlobalVars ? I::GlobalVars->curtime : 0.f;

	std::vector<CNavArea*> vAreas;
	for (const auto& tTracked : F::WorldTracker.GetPlayers())
	{
		if (!tTracked.IsValid() || tTracked.m_iEntIndex == iLocalIdx || tTracked.m_iTeam == iLocalTeam)
			continue;
		if (tTracked.m_iTeam != TF_TEAM_RED && tTracked.m_iTeam != TF_TEAM_BLUE)
			continue;
		if (F::VSHController.IsBoss(tTracked.m_iEntIndex))
			continue;

		const bool bDormant = tTracked.m_eSource != TrackSourceEnum::Live;
		if (bDormant)
		{
			const float flMaxAge = tTracked.m_eSource == TrackSourceEnum::EventOrSound ? 3.f : 1.8f;
			if (tTracked.GetAge(flCurTime) > flMaxAge)
				continue;
		}

		auto pClientEnt = I::ClientEntityList->GetClientEntity(tTracked.m_iEntIndex);
		auto pPlayer = pClientEnt ? pClientEnt->As<CTFPlayer>() : nullptr;
		const bool bInvulnOrCrit = pPlayer && !bDormant && (pPlayer->IsInvulnerable() || pPlayer->IsCritBoosted());

		if (bStealthedSpy && !bInvulnOrCrit)
			continue;

		HazardKind eKind = bInvulnOrCrit ? HazardKind::EnemyInvuln
			: bDormant ? HazardKind::EnemyDormant
			: HazardKind::EnemyNormal;
		float flBaseScore = CostForKind(eKind);
		float flRadius = bInvulnOrCrit ? 550.f : m_flPlayerScanRadius;

		if (!bDormant && pPlayer)
		{
			const int iEnemyClass = tTracked.m_iClass;
			if (iEnemyClass == TF_CLASS_SNIPER)
				flBaseScore *= 1.6f;
			else if (iEnemyClass == TF_CLASS_HEAVY && pPlayer->InCond(TF_COND_AIMING))
			{
				flBaseScore *= bSquishyLocal ? 1.8f : 1.35f;
				flRadius = std::max(flRadius, bSquishyLocal ? 450.f : 320.f);
			}
			else if (iEnemyClass == TF_CLASS_PYRO && bSquishyLocal)
			{
				flBaseScore *= 1.5f;
				flRadius = std::max(flRadius, 320.f);
			}
			else if (iEnemyClass == TF_CLASS_MEDIC)
			{
				flBaseScore *= 0.6f;
				flRadius *= 0.75f;
			}
		}

		const Vector& vOrigin = tTracked.m_vOrigin;
		const Vector vEye = (!bDormant && pPlayer) ? pPlayer->GetEyePosition() : Vector();
		pMap->CollectAreasAround(vOrigin, flRadius, vAreas);
		for (auto* pArea : vAreas)
		{
			if (!pArea || (!bDormant && pPlayer && !F::NavEngine.IsVectorVisibleNavigation(vEye, pArea->m_vCenter + Vector(0, 0, 40))))
				continue;

			const float flDistFactor = 1.0f - std::clamp(pArea->m_vCenter.DistTo(vOrigin) / flRadius, 0.f, 1.f);
			RecordHazard(pArea, eKind, HazardPolicy::SoftCost, flBaseScore * (0.45f + 0.55f * flDistFactor), vOrigin, 0);
		}
	}
}

static float DistToSegment2D(const Vector& vPoint, const Vector& vFrom, const Vector& vTo)
{
	const Vector2D vSegment(vTo.x - vFrom.x, vTo.y - vFrom.y);
	const Vector2D vDelta(vPoint.x - vFrom.x, vPoint.y - vFrom.y);
	const float flLengthSqr = vSegment.x * vSegment.x + vSegment.y * vSegment.y;
	const float flT = flLengthSqr > 0.001f ? std::clamp((vDelta.x * vSegment.x + vDelta.y * vSegment.y) / flLengthSqr, 0.f, 1.f) : 0.f;
	const float flDx = vDelta.x - vSegment.x * flT;
	const float flDy = vDelta.y - vSegment.y * flT;
	return std::sqrt(flDx * flDx + flDy * flDy);
}

void CHazards::UpdateBoss(CTFPlayer* pLocal)
{
	if (!(Vars::Misc::Movement::NavBot::Blacklist.Value & Vars::Misc::Movement::NavBot::BlacklistEnum::Players))
		return;

	auto* pMap = F::NavEngine.GetNavMap();
	if (!pMap) return;

	std::vector<VSHZone_t> vZones;
	F::VSHController.GetBossZones(pLocal, vZones);
	const int iExpireTick = I::GlobalVars->tickcount + TIME_TO_TICKS(0.35f);

	std::vector<CNavArea*> vAreas;
	for (const auto& tZone : vZones)
	{
		const Vector vCenter = tZone.m_bLane ? (tZone.m_vFrom + tZone.m_vTo) * 0.5f : tZone.m_vFrom;
		const float flReach = tZone.m_bLane ? tZone.m_vFrom.DistTo(tZone.m_vTo) * 0.5f + tZone.m_flRadius : tZone.m_flRadius;

		pMap->CollectAreasAround(vCenter, flReach, vAreas);

		for (auto* pArea : vAreas)
		{
			if (!pArea) continue;

			float flCost = tZone.m_bStrict ? HAZARD_COST_BOSS * 2.f : HAZARD_COST_BOSS;
			if (tZone.m_bLane)
			{
				if (DistToSegment2D(pArea->m_vCenter, tZone.m_vFrom, tZone.m_vTo) > tZone.m_flRadius)
					continue;
			}
			else
			{
				const float flDist = pArea->m_vCenter.DistTo(tZone.m_vFrom);
				if (flDist > tZone.m_flRadius || flDist < tZone.m_flInnerRadius)
					continue;

				if (!tZone.m_bStrict && flDist > 350.f
					&& !F::NavEngine.IsVectorVisibleNavigation(tZone.m_vFrom + Vector(0, 0, 60), pArea->m_vCenter + Vector(0, 0, 40)))
					continue;

				flCost *= 0.5f + 0.5f * (1.f - flDist / tZone.m_flRadius);
			}

			RecordHazard(pArea, HazardKind::Boss, HazardPolicy::SoftCost, flCost, tZone.m_vFrom, iExpireTick);
		}
	}
}

bool CHazards::IsPipebombResting(CBaseEntity* pPipebomb)
{
	return pPipebomb->As<CTFGrenadePipebombProjectile>()->m_bTouched() || pPipebomb->GetAbsVelocity().IsZero(1.f);
}

float CHazards::GetSentryRange(CBaseEntity* pBuilding)
{
	if (!pBuilding || pBuilding->GetClassID() != ETFClassID::CObjectSentrygun)
		return TFGame::SENTRY_MAX_RANGE;

	auto pSentry = pBuilding->As<CObjectSentrygun>();
	auto pBuilder = pSentry->m_hBuilder().Get();
	if (!pBuilder || pSentry->m_bDisposableBuilding())
		return TFGame::SENTRY_MAX_RANGE;
	return SDK::AttribHookValue(TFGame::SENTRY_MAX_RANGE, "mult_sentry_range", pBuilder);
}

static bool IsLocalIgnoredBySentry(CTFPlayer* pLocal, CObjectSentrygun* pSentry)
{
	if (pLocal->m_iClass() != TF_CLASS_SPY)
		return false;

	if (pLocal->m_flInvisibility() > TFGame::SENTRY_IGNORE_INVIS || pLocal->InCond(TF_COND_DISGUISED_AS_DISPENSER))
		return true;

	auto pEnemy = pSentry->m_hEnemy().Get();
	if (pEnemy && pEnemy->entindex() == pLocal->entindex())
		return false;

	return pLocal->InCond(TF_COND_DISGUISED) && pLocal->m_nDisguiseTeam() == pSentry->m_iTeamNum();
}

void CHazards::UpdateBuildings(CTFPlayer* pLocal)
{
	const auto eBlMask = Vars::Misc::Movement::NavBot::Blacklist.Value;
	if (!(eBlMask & Vars::Misc::Movement::NavBot::BlacklistEnum::Sentries))
		return;

	auto* pMap = F::NavEngine.GetNavMap();
	if (!pMap) return;

	const float flViewHeight = pLocal->m_vecViewOffset().z;
	if (!(pLocal->m_fFlags() & FL_DUCKING) && flViewHeight > 0.f)
		m_flStandingEyeHeight = flViewHeight;
	const float flTargetEye = m_flStandingEyeHeight;

	const int iNow = I::GlobalVars->tickcount;
	const int iLocalClass = pLocal->m_iClass();
	const float flHealthFrac = pLocal->GetMaxHealth() > 0 ? static_cast<float>(pLocal->m_iHealth()) / static_cast<float>(pLocal->GetMaxHealth()) : 1.f;
	const bool bStrongClass = F::NavBotCore.m_tSelectedConfig.m_bIgnoreLowSentries && flHealthFrac >= 0.65f;

	for (auto pEntity : H::Entities.GetGroup(EntityEnum::BuildingEnemy))
	{
		auto pBuilding = pEntity->As<CBaseObject>();
		if (!pBuilding || pBuilding->m_iHealth() <= 0) continue;
		if (pBuilding->GetClassID() != ETFClassID::CObjectSentrygun) continue;

		auto pSentry = pBuilding->As<CObjectSentrygun>();
		if (!pSentry || pSentry->m_iState() == SENTRY_STATE_INACTIVE) continue;

		const bool bMini = pSentry->m_bMiniBuilding();
		const int iLevel = pSentry->m_iUpgradeLevel();
		if (bStrongClass && (bMini || iLevel == 1))
			continue;

		const int iBullets = pSentry->m_iAmmoShells();
		const int iRockets = pSentry->m_iAmmoRockets();
		if (iBullets == 0 && (iLevel != 3 || iRockets == 0))
			continue;

		if ((!pSentry->m_bCarryDeploy() && pSentry->m_bBuilding()) || pSentry->m_bPlacing() || pSentry->IsDisabled() || pSentry->m_bPlasmaDisable())
			continue;

		if (IsLocalIgnoredBySentry(pLocal, pSentry))
			continue;

		const float flRange = GetSentryRange(pSentry);
		const float flHighRadius = std::min(900.f, flRange);
		const float flLowRadius = flRange + 100.f;

		const Vector vOrigin = pSentry->GetAbsOrigin();
		auto& tCoverage = m_mSentryCoverage[pSentry->entindex()];
		tCoverage.m_iSeenTick = iNow;

		const bool bCacheValid = tCoverage.m_iExpireTick > iNow
			&& tCoverage.m_iExpireTick - iNow <= TIME_TO_TICKS(1.0f)
			&& tCoverage.m_vOrigin.DistToSqr(vOrigin) <= 1.f
			&& tCoverage.m_iLevel == iLevel
			&& tCoverage.m_bMini == bMini
			&& tCoverage.m_iLocalClass == iLocalClass
			&& std::fabs(tCoverage.m_flTargetEye - flTargetEye) <= 1.f
			&& tCoverage.m_flRange == flRange;

		if (!bCacheValid)
		{
			tCoverage.m_vOrigin = vOrigin;
			tCoverage.m_iLevel = iLevel;
			tCoverage.m_bMini = bMini;
			tCoverage.m_iLocalClass = iLocalClass;
			tCoverage.m_flTargetEye = flTargetEye;
			tCoverage.m_flRange = flRange;
			tCoverage.m_iExpireTick = iNow + TIME_TO_TICKS(1.0f);
			tCoverage.m_vAreas.clear();

			const Vector vEyePos = vOrigin + Vector(0, 0, TFGame::SentryEyeOffset(iLevel));

			std::vector<CNavArea*> vAreas;
			pMap->CollectAreasAround(vOrigin, flLowRadius + flTargetEye, vAreas);

			for (auto* pArea : vAreas)
			{
				if (!pArea) continue;
				const Vector vTargetEye = pArea->m_vCenter + Vector(0, 0, flTargetEye);
				const float flDist = vTargetEye.DistTo(vEyePos);
				if (flDist > flLowRadius) continue;

				HazardKind eKind = HazardKind::SentryLow;
				if (flDist <= flHighRadius) eKind = HazardKind::Sentry;
				else if (flDist <= flRange) eKind = HazardKind::SentryMedium;
				else if (bStrongClass) continue;

				if (!F::NavEngine.IsVectorVisibleNavigation(vEyePos, vTargetEye, MASK_SHOT | CONTENTS_GRATE))
					continue;

				tCoverage.m_vAreas.emplace_back(pArea, eKind);
			}
		}

		const float flBaseScore = bMini ? HAZARD_COST_SENTRY * 0.8f : HAZARD_COST_SENTRY;
		for (const auto& [pArea, eKind] : tCoverage.m_vAreas)
		{
			const float flScore = eKind == HazardKind::Sentry ? flBaseScore
				: eKind == HazardKind::SentryMedium ? HAZARD_COST_SENTRY_MEDIUM
				: HAZARD_COST_SENTRY_LOW;
			RecordHazard(pArea, eKind, HazardPolicy::SoftCost, flScore, vOrigin, 0);
		}
	}

	std::erase_if(m_mSentryCoverage, [iNow](const auto& tEntry) { return tEntry.second.m_iSeenTick != iNow; });
}

void CHazards::UpdateProjectiles(CTFPlayer* pLocal)
{
	const auto eBlMask = Vars::Misc::Movement::NavBot::Blacklist.Value;
	if (!(eBlMask & Vars::Misc::Movement::NavBot::BlacklistEnum::Stickies))
	{
		m_mStickyCoverage.clear();
		return;
	}

	auto* pMap = F::NavEngine.GetNavMap();
	if (!pMap) return;

	const int iExpireTick = TICKCOUNT_TIMESTAMP(Vars::Misc::Movement::NavEngine::StickyIgnoreTime.Value);
	const float flRadius = static_cast<float>(Vars::Misc::Movement::NavBot::StickyDangerRange.Value);
	const Vector vBodyOffset = { 0.f, 0.f, TFGame::HULL_HEIGHT * 0.5f };
	const int iNow = I::GlobalVars->tickcount;

	std::vector<CNavArea*> vAreas;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::WorldProjectile))
	{
		if (pEntity->GetClassID() != ETFClassID::CTFGrenadePipebombProjectile) continue;
		if (pEntity->m_iTeamNum() == pLocal->m_iTeamNum()) continue;

		auto pPipe = pEntity->As<CTFGrenadePipebombProjectile>();
		if (!pPipe || !pPipe->HasStickyEffects() || pPipe->IsDormant() || !IsPipebombResting(pPipe))
			continue;

		const Vector vOrigin = pPipe->GetAbsOrigin();
		auto& tCoverage = m_mStickyCoverage[pPipe->entindex()];
		tCoverage.m_iSeenTick = iNow;
		if (tCoverage.m_vOrigin.DistToSqr(vOrigin) > 1.f || tCoverage.m_flRadius != flRadius)
		{
			tCoverage.m_vOrigin = vOrigin;
			tCoverage.m_flRadius = flRadius;
			tCoverage.m_vAreas.clear();

			pMap->CollectAreasAround(vOrigin, flRadius, vAreas);
			for (auto* pArea : vAreas)
			{
				if (!pArea)
					continue;

				const Vector vNearest = pArea->GetNearestPoint(Vector2D(vOrigin.x, vOrigin.y));
				if (F::NavEngine.IsVectorVisibleNavigation(vOrigin, vNearest + vBodyOffset, MASK_SHOT & ~CONTENTS_HITBOX)
					|| F::NavEngine.IsVectorVisibleNavigation(vOrigin, pArea->m_vCenter + vBodyOffset, MASK_SHOT & ~CONTENTS_HITBOX))
					tCoverage.m_vAreas.push_back(pArea);
			}
		}

		for (auto* pArea : tCoverage.m_vAreas)
			RecordHazard(pArea, HazardKind::Sticky, HazardPolicy::SoftCost, HAZARD_COST_STICKY, vOrigin, iExpireTick);
	}

	std::erase_if(m_mStickyCoverage, [iNow](const auto& tEntry) { return tEntry.second.m_iSeenTick != iNow; });
}
