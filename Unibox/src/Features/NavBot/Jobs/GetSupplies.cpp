#include "NavBotJobs.h"

#include <algorithm>

static void SortSuppliesByDistance(std::vector<SupplyData_t>& vSupplies, const Vector& vLocalOrigin)
{
	std::sort(vSupplies.begin(), vSupplies.end(), [&](const SupplyData_t& a, const SupplyData_t& b) -> bool
		{
			return a.m_vOrigin.DistToSqr(vLocalOrigin) < b.m_vOrigin.DistToSqr(vLocalOrigin);
		});
}

static PriorityListEnum::PriorityListEnum GetSupplyPriority(int iFlags)
{
	if (iFlags & GetSupplyEnum::Health)
		return iFlags & GetSupplyEnum::LowPrio ? PriorityListEnum::LowPrioGetHealth : PriorityListEnum::GetHealth;

	return PriorityListEnum::GetAmmo;
}

static int GetSupplyAmount(CTFPlayer* pLocal, bool bAmmo)
{
	if (!bAmmo)
		return pLocal->m_iHealth();

	int iAmount = pLocal->m_iClass() == TF_CLASS_ENGINEER ? pLocal->m_iMetalCount() : 0;
	for (int iSlot : { SLOT_PRIMARY, SLOT_SECONDARY })
		if (G::AmmoInSlot[iSlot].m_bUsesAmmo)
			iAmount += G::AmmoInSlot[iSlot].m_iReserve;
	return iAmount;
}

static float GetDispenserPenalty(CTFPlayer* pLocal, const SupplyData_t& tSupply, bool bAmmo)
{
	if (!tSupply.m_bDispenser || !pLocal)
		return 0.f;

	if (!bAmmo)
	{
		const float flHealRate = tSupply.m_iDispenserLevel >= 3 ? 20.f : tSupply.m_iDispenserLevel == 2 ? 15.f : 10.f;
		const float flMissingHp = static_cast<float>(std::max(0, pLocal->GetMaxHealth() - pLocal->m_iHealth()));
		return 450.f + (flMissingHp / flHealRate) * 300.f;
	}

	float flPenalty = tSupply.m_iDispenserLevel >= 3 ? 750.f : tSupply.m_iDispenserLevel == 2 ? 1050.f : 1400.f;
	if (pLocal->m_iClass() == TF_CLASS_ENGINEER && pLocal->m_iMetalCount() < pLocal->GetMaxAmmo(3) && tSupply.m_iDispenserMetal < 40)
		flPenalty += 1800.f;
	return flPenalty;
}

static SupplyData_t* SelectClosestByPath(CTFPlayer* pLocal, const Vector& vLocalOrigin, std::vector<SupplyData_t>& vSupplies, bool bAmmo)
{
	constexpr size_t kMaxCandidates = 10;
	std::vector<SupplyData_t*> vCandidates;
	std::vector<CNavArea*> vTargets;
	for (auto& tSupply : vSupplies)
	{
		if (tSupply.m_flRespawnTime > 0.f)
			continue;

		auto pArea = F::NavEngine.FindClosestNavArea(tSupply.m_vOrigin, false);
		if (!pArea)
			continue;

		vCandidates.push_back(&tSupply);
		vTargets.push_back(pArea);
		if (vCandidates.size() >= kMaxCandidates)
			break;
	}

	if (vCandidates.size() <= 1)
		return vCandidates.empty() ? nullptr : vCandidates.front();

	CNavArea* pLocalArea = F::NavEngine.GetLocalNavArea(vLocalOrigin);
	if (!pLocalArea)
		pLocalArea = F::NavEngine.GetPathStartArea(pLocal, vLocalOrigin);

	std::vector<float> vField;
	if (!pLocalArea || !F::NavEngine.GetPathCostField(pLocalArea, vField, 6500.f, &vTargets))
		return vCandidates.front();

	SupplyData_t* pBest = nullptr;
	float flBestCost = FLT_MAX;
	for (size_t i = 0; i < vCandidates.size(); i++)
	{
		const float flPathCost = F::NavEngine.GetFieldCost(vField, vTargets[i]);
		if (!std::isfinite(flPathCost) || flPathCost >= FLT_MAX * 0.5f)
			continue;

		const float flCost = std::max(flPathCost, vCandidates[i]->m_vOrigin.DistTo(vLocalOrigin))
			+ GetDispenserPenalty(pLocal, *vCandidates[i], bAmmo);
		if (flCost < flBestCost)
		{
			flBestCost = flCost;
			pBest = vCandidates[i];
		}
	}
	return pBest;
}

static bool HasSupplyAt(const std::vector<SupplyData_t>& vSupplies, const Vector& vOrigin, float flRadius = 32.f)
{
	for (const auto& tSupply : vSupplies)
		if (tSupply.m_vOrigin.DistToSqr(vOrigin) <= flRadius * flRadius)
			return true;
	return false;
}

static bool IsLivePickupSuppressedAt(uint8_t uGroup, const Vector& vOrigin, bool* pbVisibleAvailable = nullptr)
{
	if (pbVisibleAvailable)
		*pbVisibleAvailable = false;

	for (auto pEntity : H::Entities.GetGroup(uGroup))
	{
		if (!pEntity || pEntity->IsDormant())
			continue;

		if (pEntity->GetAbsOrigin().DistToSqr(vOrigin) > 32.f * 32.f)
			continue;

		const bool bHidden = (pEntity->m_fEffects() & EF_NODRAW) != 0;
		if (!bHidden && pbVisibleAvailable)
			*pbVisibleAvailable = true;
		return bHidden;
	}
	return false;
}

bool CNavBotSupplies::GetSuppliesData(CTFPlayer* pLocal, bool bAmmo)
{
	auto& vCache = bAmmo ? m_vCachedAmmoOrigins : m_vCachedHealthOrigins;
	const uint8_t uGroup = bAmmo ? EntityEnum::PickupAmmo : EntityEnum::PickupHealth;

	for (auto pEntity : H::Entities.GetGroup(uGroup))
	{
		if (!pEntity || pEntity->IsDormant() || (pEntity->m_fEffects() & EF_NODRAW))
			continue;

		const Vector vOrigin = pEntity->GetAbsOrigin();
		if (HasSupplyAt(vCache, vOrigin))
			continue;

		SupplyData_t tData;
		tData.m_vOrigin = vOrigin;
		m_vTempMain.emplace_back(tData);
	}

	for (auto& tCached : vCache)
	{
		bool bVisibleAvailable = false;
		if (IsLivePickupSuppressedAt(uGroup, tCached.m_vOrigin, &bVisibleAvailable))
			continue;

		if (bVisibleAvailable)
			tCached.m_flRespawnTime = 0.f;

		if (tCached.m_flRespawnTime <= 0.f)
			m_vTempMain.emplace_back(tCached);
	}

	if (m_vTempMain.empty())
		return false;

	SortSuppliesByDistance(m_vTempMain, pLocal->GetAbsOrigin());
	return true;
}

bool CNavBotSupplies::GetDispensersData(CTFPlayer* pLocal)
{
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::BuildingTeam))
	{
		if (pEntity->GetClassID() != ETFClassID::CObjectDispenser)
			continue;

		auto pDispenser = pEntity->As<CObjectDispenser>();
		if (pDispenser->m_bPlacing() || pDispenser->m_bCarried() || pDispenser->m_bHasSapper() || pDispenser->m_bBuilding()
			|| pDispenser->IsDisabled() || (pDispenser->entindex() == m_iFailedDispenserIdx && I::GlobalVars->curtime < m_flFailedDispenserUntil))
			continue;

		Vector vOrigin;
		if (!F::BotUtils.GetDormantOrigin(pDispenser->entindex(), &vOrigin))
			continue;

		auto pClosestArea = F::NavEngine.FindClosestNavArea(vOrigin, false);
		if (!pClosestArea)
			continue;

		Vector vNearestPoint = pClosestArea->GetNearestPoint(Vec2(vOrigin.x, vOrigin.y));
		if (vNearestPoint.DistTo(vOrigin) > 300.f ||
			vOrigin.z - vNearestPoint.z > PLAYER_CROUCHED_JUMP_HEIGHT)
			continue;

		SupplyData_t tData;
		tData.m_bDispenser = true;
		tData.m_vOrigin = vOrigin;
		tData.m_iDispenserIdx = pDispenser->entindex();
		tData.m_iDispenserLevel = std::clamp(pDispenser->m_iUpgradeLevel(), 1, 3);
		tData.m_iDispenserMetal = pDispenser->m_iAmmoMetal();
		m_vTempDispensers.emplace_back(tData);
	}

	if (m_vTempDispensers.empty())
		return false;

	SortSuppliesByDistance(m_vTempDispensers, pLocal->GetAbsOrigin());
	return true;
}

bool CNavBotSupplies::GetRememberedDispenser(CTFPlayer* pLocal, SupplyData_t& tOut) const
{
	if (!m_bHasRememberedDispenser || m_iRememberedDispenserIdx <= 0)
		return false;

	auto pEntity = I::ClientEntityList->GetClientEntity(m_iRememberedDispenserIdx);
	if (!pEntity || pEntity->IsDormant() || pEntity->GetClassID() != ETFClassID::CObjectDispenser)
		return false;

	auto pDispenser = pEntity->As<CObjectDispenser>();
	if (pDispenser->m_iTeamNum() != pLocal->m_iTeamNum()
		|| pDispenser->m_bPlacing() || pDispenser->m_bCarried() || pDispenser->m_bBuilding() || pDispenser->m_bHasSapper() || pDispenser->IsDisabled())
		return false;

	const Vector vOrigin = pDispenser->GetAbsOrigin();
	if (vOrigin.DistTo(m_vRememberedDispenser) > 64.f)
		return false;

	tOut = {};
	tOut.m_bDispenser = true;
	tOut.m_iDispenserIdx = m_iRememberedDispenserIdx;
	tOut.m_iDispenserLevel = std::clamp(pDispenser->m_iUpgradeLevel(), 1, 3);
	tOut.m_iDispenserMetal = pDispenser->m_iAmmoMetal();
	tOut.m_vOrigin = vOrigin;
	return true;
}

bool CNavBotSupplies::ShouldSearchHealth(CTFPlayer* pLocal, bool bLowPrio)
{
	if (!NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::SearchHealth))
		return false;

	if (F::NavEngine.m_eCurrentPriority > PriorityListEnum::GetHealth)
		return false;

	const float flHealthPercent = NavJobUtils::GetHealthFraction(pLocal);
	const bool bAlreadyGettingHealth = F::NavEngine.m_eCurrentPriority == PriorityListEnum::GetHealth
		|| F::NavEngine.m_eCurrentPriority == PriorityListEnum::LowPrioGetHealth
		|| IsSupplyActive(PriorityListEnum::GetHealth) || IsSupplyActive(PriorityListEnum::LowPrioGetHealth);

	if (bAlreadyGettingHealth)
		return flHealthPercent < (bLowPrio ? NavJobTuning::HEALTH_RESUME_LOW_PRIO : NavJobTuning::HEALTH_RESUME);

	if (NavJobUtils::IsBeingHealed(pLocal))
		return false;

	if (flHealthPercent < NavJobTuning::HEALTH_START)
		return true;

	return bLowPrio && F::NavEngine.m_eCurrentPriority <= PriorityListEnum::Patrol
		&& (flHealthPercent <= NavJobTuning::HEALTH_START_LOW_PRIO || (flHealthPercent < 1.f && HasNearbyHealthPickup(pLocal)));
}

static bool HasNearbySupplyPickup(CTFPlayer* pLocal, const std::vector<SupplyData_t>& vCache, uint8_t uGroup, float flMaxDist)
{
	if (!pLocal)
		return false;

	const Vector vOrigin = pLocal->GetAbsOrigin();
	const float flMaxDistSqr = flMaxDist * flMaxDist;
	const float flCurTime = I::GlobalVars->curtime;

	for (auto pEntity : H::Entities.GetGroup(uGroup))
	{
		if (!pEntity || pEntity->IsDormant() || (pEntity->m_fEffects() & EF_NODRAW))
			continue;

		if (pEntity->GetAbsOrigin().DistToSqr(vOrigin) <= flMaxDistSqr)
			return true;
	}

	return std::any_of(vCache.begin(), vCache.end(), [&](const SupplyData_t& tSupply)
		{
			if (tSupply.m_flRespawnTime > flCurTime || tSupply.m_vOrigin.DistToSqr(vOrigin) > flMaxDistSqr)
				return false;
			return !IsLivePickupSuppressedAt(uGroup, tSupply.m_vOrigin);
		});
}

bool CNavBotSupplies::HasNearbyHealthPickup(CTFPlayer* pLocal) const
{
	return HasNearbySupplyPickup(pLocal, m_vCachedHealthOrigins, EntityEnum::PickupHealth, 650.f);
}

bool CNavBotSupplies::HasNearbyAmmoPickup(CTFPlayer* pLocal) const
{
	return HasNearbySupplyPickup(pLocal, m_vCachedAmmoOrigins, EntityEnum::PickupAmmo, 650.f);
}

bool CNavBotSupplies::IsResupplying(PriorityListEnum::PriorityListEnum ePriority) const
{
	return m_iHeldDispenserIdx > 0 && m_eHeldSupplyPriority == ePriority
		&& I::GlobalVars->curtime - m_flHeldSupplyUpdate < 0.5f;
}

bool CNavBotSupplies::IsSupplyActive(PriorityListEnum::PriorityListEnum ePriority) const
{
	return m_eActiveSupplyPriority == ePriority && I::GlobalVars->curtime - m_flActiveSupplyUpdate < 0.5f;
}

bool CNavBotSupplies::IsRefillingMetal(CTFPlayer* pLocal) const
{
	if (!pLocal || pLocal->m_iMetalCount() >= pLocal->GetMaxAmmo(3))
		return false;

	if (IsResupplying(PriorityListEnum::GetAmmo))
		return true;

	return IsSupplyActive(PriorityListEnum::GetAmmo) && m_bHasRememberedDispenser
		&& m_vRememberedDispenser.DistTo(pLocal->GetAbsOrigin()) <= 150.f;
}

float CNavBotSupplies::GetAmmoNeed(bool bActive, CTFPlayer* pLocal) const
{
	float flNeed = 0.f;
	bool bMissingAnyAmmo = false;
	for (int i = 0; i <= SLOT_PDA2; i++)
	{
		const int iActualSlot = G::SavedWepSlots[i];
		if ((iActualSlot != SLOT_PRIMARY && iActualSlot != SLOT_SECONDARY) || !G::AmmoInSlot[iActualSlot].m_bUsesAmmo)
			continue;

		const int iWeaponID = G::SavedWepIds[iActualSlot];
		const int iReserveAmmo = G::AmmoInSlot[iActualSlot].m_iReserve;
		const int iClip = G::AmmoInSlot[iActualSlot].m_iClip;
		const int iMaxClip = G::AmmoInSlot[iActualSlot].m_iMaxClip;
		const int iMaxReserveAmmo = G::AmmoInSlot[iActualSlot].m_iMaxReserve;
		if (iMaxReserveAmmo > 0 && iReserveAmmo < iMaxReserveAmmo)
			bMissingAnyAmmo = true;

		if (iReserveAmmo <= (bActive ? 10 : 5) &&
			(iWeaponID == TF_WEAPON_SNIPERRIFLE ||
			iWeaponID == TF_WEAPON_SNIPERRIFLE_CLASSIC ||
			iWeaponID == TF_WEAPON_SNIPERRIFLE_DECAP))
		{
			flNeed = std::max(flNeed, 760.f);
			continue;
		}

		if (!iMaxReserveAmmo)
			continue;

		const float flClipThreshold = bActive ? 0.35f : 0.25f;
		const float flReserveCriticalThreshold = bActive ? 0.35f : 0.25f;
		const float flReserveSearchThreshold = bActive ? 1.f : 0.45f;

		if (iMaxClip > 0 &&
			iClip <= iMaxClip * flClipThreshold &&
			iReserveAmmo <= iMaxReserveAmmo * flReserveCriticalThreshold)
		{
			flNeed = std::max(flNeed, 700.f);
			continue;
		}

		if (iReserveAmmo < iMaxReserveAmmo * flReserveSearchThreshold)
		{
			const float flReserveRatio = 1.f - static_cast<float>(iReserveAmmo) / iMaxReserveAmmo;
			flNeed = std::max(flNeed, 520.f + flReserveRatio * 180.f);
		}
	}

	if (pLocal && pLocal->m_iClass() == TF_CLASS_ENGINEER)
	{
		const int iMaxMetal = pLocal->GetMaxAmmo(3);
		const int iMetal = pLocal->m_iMetalCount();
		if (iMaxMetal > 0 && iMetal < iMaxMetal)
		{
			bMissingAnyAmmo = true;
			if (bActive)
				flNeed = std::max(flNeed, 560.f);
			else if (F::NavBotEngineer.IsEngieMode(pLocal) && iMetal < 100)
				flNeed = std::max(flNeed, 600.f);
		}
	}

	if (!bActive && flNeed <= 0.f && bMissingAnyAmmo && pLocal
		&& F::NavEngine.m_eCurrentPriority <= PriorityListEnum::Patrol
		&& HasNearbyAmmoPickup(pLocal))
		flNeed = 290.f;

	return flNeed;
}

bool CNavBotSupplies::ShouldSearchAmmo(CTFPlayer* pLocal)
{
	if (!NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::SearchAmmo))
		return false;

	if (F::NavEngine.m_eCurrentPriority > PriorityListEnum::GetAmmo)
		return false;

	return GetAmmoNeed(F::NavEngine.m_eCurrentPriority == PriorityListEnum::GetAmmo || IsSupplyActive(PriorityListEnum::GetAmmo), pLocal) > 0.f;
}

bool CNavBotSupplies::GetSupply(CUserCmd* pCmd, CTFPlayer* pLocal, Vector vLocalOrigin, SupplyData_t* pSupplyData, PriorityListEnum::PriorityListEnum ePriority)
{
	const float flDist = pSupplyData->m_vOrigin.DistTo(vLocalOrigin);
	if (!pSupplyData->m_bDispenser)
	{
		if (flDist < 75.0f)
		{
			if (!F::NavEngine.IsPriorityAllowed(ePriority))
				return false;
			CNavArea* pLocalArea = F::NavEngine.GetLocalNavArea(vLocalOrigin);
			if (!pLocalArea)
				return false;

			if (F::NavEngine.IsPathing())
				F::NavEngine.CancelPath();
			F::NavEngine.m_eCurrentPriority = ePriority;

			if (!pSupplyData->m_flRespawnTime && flDist <= 24.f)
			{
				auto& vCache = pSupplyData->m_bHealthCache ? m_vCachedHealthOrigins : m_vCachedAmmoOrigins;
				const int iIndex = pSupplyData->m_iCacheIndex;
				if (iIndex >= 0 && iIndex < static_cast<int>(vCache.size()))
					vCache[iIndex].m_flRespawnTime = I::GlobalVars->curtime + 10.f;
			}

			SDK::WalkTo(pCmd, pLocal, pSupplyData->m_vOrigin);
			return true;
		}
	}
	else if (flDist <= 150.f)
	{
		if (!F::NavEngine.IsPriorityAllowed(ePriority))
			return false;

		if (F::NavEngine.IsPathing())
			F::NavEngine.CancelPath();
		F::NavEngine.m_eCurrentPriority = ePriority;

		const Vector vDelta = vLocalOrigin - pSupplyData->m_vOrigin;
		const float flDist2D = vDelta.Length2D();
		const float flDeltaZ = std::fabs(vDelta.z);
		const bool bInRefillRange = flDist2D <= 58.f && flDeltaZ <= 56.f;
		const float flNow = I::GlobalVars->curtime;
		if (!bInRefillRange)
		{
			if (m_iHeldDispenserIdx != pSupplyData->m_iDispenserIdx || m_eHeldSupplyPriority != ePriority
				|| flDist < m_iHeldSupplyAmount - 4.f)
			{
				m_iHeldDispenserIdx = pSupplyData->m_iDispenserIdx;
				m_eHeldSupplyPriority = ePriority;
				m_iHeldSupplyAmount = static_cast<int>(flDist);
				m_flHeldSupplyProgress = flNow;
			}
			else if (flNow - m_flHeldSupplyProgress > 4.f)
			{
				m_iFailedDispenserIdx = m_iHeldDispenserIdx;
				m_flFailedDispenserUntil = flNow + 5.f;
				m_iHeldDispenserIdx = -1;
				F::NavEngine.CancelPathIf(ePriority);
				return false;
			}
			m_flHeldSupplyUpdate = -FLT_MAX;
			Vector vAway = vDelta;
			vAway.z = 0.f;
			if (vAway.Normalize() < 0.01f)
				vAway = { 1.f, 0.f, 0.f };
			SDK::WalkTo(pCmd, pLocal, pSupplyData->m_vOrigin + vAway * 42.f);
			return true;
		}

		const int iAmount = GetSupplyAmount(pLocal, ePriority == PriorityListEnum::GetAmmo);
		if (m_iHeldDispenserIdx != pSupplyData->m_iDispenserIdx || m_eHeldSupplyPriority != ePriority || !IsResupplying(ePriority))
		{
			m_iHeldDispenserIdx = pSupplyData->m_iDispenserIdx;
			m_eHeldSupplyPriority = ePriority;
			m_iHeldSupplyAmount = iAmount;
			m_flHeldSupplyProgress = flNow;
		}
		else if (iAmount > m_iHeldSupplyAmount)
		{
			m_iHeldSupplyAmount = iAmount;
			m_flHeldSupplyProgress = flNow;
		}
		else if (flNow - m_flHeldSupplyProgress > 8.f)
		{
			m_iFailedDispenserIdx = m_iHeldDispenserIdx;
			m_flFailedDispenserUntil = flNow + 5.f;
			m_iHeldDispenserIdx = -1;
			F::NavEngine.CancelPathIf(ePriority);
			return false;
		}
		m_flHeldSupplyUpdate = flNow;
		pCmd->forwardmove = pCmd->sidemove = 0.f;
		return true;
	}

	return F::NavEngine.NavTo(pSupplyData->m_vOrigin, ePriority);
}

void CNavBotSupplies::UpdateTakenState()
{
	const float flCurTime = I::GlobalVars->curtime;
	for (auto& tHealthData : m_vCachedHealthOrigins)
	{
		if (tHealthData.m_flRespawnTime < flCurTime)
			tHealthData.m_flRespawnTime = 0.f;
	}
	for (auto& tAmmoData : m_vCachedAmmoOrigins)
	{
		if (tAmmoData.m_flRespawnTime < flCurTime)
			tAmmoData.m_flRespawnTime = 0.f;
	}
}

bool CNavBotSupplies::Run(CUserCmd* pCmd, CTFPlayer* pLocal, int iFlags)
{
	m_vTempMain.clear();
	m_vTempDispensers.clear();
	const bool bLowPrio = iFlags & GetSupplyEnum::LowPrio;
	const bool bShouldForce = iFlags & GetSupplyEnum::Forced;
	const auto ePriority = GetSupplyPriority(iFlags);
	const bool bIsAmmo = ePriority == PriorityListEnum::GetAmmo;
	const float flNow = I::GlobalVars->curtime;

	const auto eCurrentPriority = F::NavEngine.m_eCurrentPriority;
	const bool bActiveHealthJob = eCurrentPriority == PriorityListEnum::GetHealth || eCurrentPriority == PriorityListEnum::LowPrioGetHealth;
	const bool bActiveSupplyJob = (bIsAmmo ? eCurrentPriority == PriorityListEnum::GetAmmo : bActiveHealthJob) || IsSupplyActive(ePriority);

	const float flHealthPercent = NavJobUtils::GetHealthFraction(pLocal);
	const bool bNeedsHealthStill = flHealthPercent < (bLowPrio ? NavJobTuning::HEALTH_RESUME_LOW_PRIO : NavJobTuning::HEALTH_RESUME);
	const bool bCanKeepStickyLock = bIsAmmo || bNeedsHealthStill;

	if (IsSupplyActive(ePriority) && m_bHasRememberedDispenser)
	{
		SupplyData_t tRemembered;
		const bool bStillNeeded = bShouldForce || (bIsAmmo ? GetAmmoNeed(true, pLocal) > 0.f : bNeedsHealthStill);
		if (bStillNeeded && GetRememberedDispenser(pLocal, tRemembered)
			&& tRemembered.m_vOrigin.DistTo(pLocal->GetAbsOrigin()) <= 150.f
			&& GetSupply(pCmd, pLocal, pLocal->GetAbsOrigin(), &tRemembered, ePriority))
		{
			m_eActiveSupplyPriority = ePriority;
			m_flActiveSupplyUpdate = flNow;
			return true;
		}
		if (!bStillNeeded || (m_iFailedDispenserIdx == m_iRememberedDispenserIdx && flNow < m_flFailedDispenserUntil))
		{
			m_iHeldDispenserIdx = -1;
			m_bHasRememberedDispenser = false;
		}
	}

	if (!bShouldForce && !(bIsAmmo ? ShouldSearchAmmo(pLocal) : ShouldSearchHealth(pLocal, bLowPrio)))
	{
		if (!bIsAmmo && m_bHasRememberedDispenser && bNeedsHealthStill && !m_tRememberedDispenser.Check(2.f))
		{
			SupplyData_t tRemembered;
			if (GetRememberedDispenser(pLocal, tRemembered) && GetSupply(pCmd, pLocal, pLocal->GetAbsOrigin(), &tRemembered, ePriority))
			{
				m_eActiveSupplyPriority = ePriority;
				m_flActiveSupplyUpdate = flNow;
				return true;
			}
			m_bHasRememberedDispenser = false;
		}

		if (bActiveSupplyJob && bCanKeepStickyLock && !m_tStickyLock.Check(1.25f))
			return true;

		if (bActiveSupplyJob)
		{
			F::NavEngine.CancelPathIf(ePriority);
			if (m_eActiveSupplyPriority == ePriority)
				m_eActiveSupplyPriority = PriorityListEnum::None;
			m_iHeldDispenserIdx = -1;
			m_bHasRememberedDispenser = false;
		}
		return false;
	}
	m_tStickyLock.Update();

	if (!bShouldForce && !m_tCooldown.Check(1.f))
		return bActiveSupplyJob;

	if (bActiveSupplyJob && F::NavEngine.IsPathingFor(ePriority) && !m_tRepathCooldown.Run(2.f))
	{
		m_eActiveSupplyPriority = ePriority;
		m_flActiveSupplyUpdate = flNow;
		return true;
	}

	UpdateTakenState();
	m_bWasForce = false;
	const bool bGotSupplies = GetSuppliesData(pLocal, bIsAmmo);
	const bool bGotDispensers = GetDispensersData(pLocal);
	if (!bIsAmmo)
	{
		if (!bGotDispensers && m_bHasRememberedDispenser && bNeedsHealthStill && !m_tRememberedDispenser.Check(2.f))
		{
			SupplyData_t tRemembered;
			if (GetRememberedDispenser(pLocal, tRemembered) && GetSupply(pCmd, pLocal, pLocal->GetAbsOrigin(), &tRemembered, ePriority))
			{
				m_eActiveSupplyPriority = ePriority;
				m_flActiveSupplyUpdate = flNow;
				return true;
			}
			m_bHasRememberedDispenser = false;
		}
		else if (m_bHasRememberedDispenser && (m_tRememberedDispenser.Check(2.f) || !bNeedsHealthStill))
			m_bHasRememberedDispenser = false;
	}
	if (!bGotSupplies && !bGotDispensers)
	{
		if (bActiveSupplyJob && bCanKeepStickyLock && !m_tStickyLock.Check(1.25f))
			return true;

		m_tCooldown.Update();
		return false;
	}

	const auto vLocalOrigin = pLocal->GetAbsOrigin();
	if (bGotDispensers)
	{
		m_vTempMain.insert(m_vTempMain.end(), m_vTempDispensers.begin(), m_vTempDispensers.end());
		SortSuppliesByDistance(m_vTempMain, vLocalOrigin);
	}

	SupplyData_t* pBest = SelectClosestByPath(pLocal, vLocalOrigin, m_vTempMain, bIsAmmo);
	if (!pBest)
	{
		m_tCooldown.Update();
		return false;
	}

	if (GetSupply(pCmd, pLocal, vLocalOrigin, pBest, ePriority))
	{
		m_eActiveSupplyPriority = ePriority;
		m_flActiveSupplyUpdate = flNow;
		m_bHasRememberedDispenser = pBest->m_bDispenser;
		if (pBest->m_bDispenser)
		{
			m_vRememberedDispenser = pBest->m_vOrigin;
			m_iRememberedDispenserIdx = pBest->m_iDispenserIdx;
			m_tRememberedDispenser.Update();
		}
		m_bWasForce = bShouldForce;
		m_tStickyLock.Update();
		return true;
	}

	m_tCooldown.Update();
	return false;
}

void CNavBotSupplies::AddCachedSupplyOrigin(Vector vOrigin, bool bHealth)
{
	auto& vCache = bHealth ? m_vCachedHealthOrigins : m_vCachedAmmoOrigins;
	if (HasSupplyAt(vCache, vOrigin, 8.f))
		return;

	SupplyData_t tData;
	tData.m_vOrigin = vOrigin;
	tData.m_iCacheIndex = static_cast<int>(vCache.size());
	tData.m_bHealthCache = bHealth;
	vCache.push_back(tData);
}

void CNavBotSupplies::ResetCachedOrigins()
{
	m_vCachedHealthOrigins.clear();
	m_vCachedAmmoOrigins.clear();
}

void CNavBotSupplies::Reset()
{
	m_vTempMain.clear();
	m_vTempDispensers.clear();
	m_bWasForce = false;
	m_bHasRememberedDispenser = false;
	m_iRememberedDispenserIdx = -1;
	m_eHeldSupplyPriority = PriorityListEnum::None;
	m_eActiveSupplyPriority = PriorityListEnum::None;
	m_iHeldDispenserIdx = -1;
	m_iHeldSupplyAmount = 0;
	m_flHeldSupplyUpdate = 0.f;
	m_flActiveSupplyUpdate = 0.f;
	m_flHeldSupplyProgress = 0.f;
	m_iFailedDispenserIdx = -1;
	m_flFailedDispenserUntil = 0.f;
	m_tRememberedDispenser = Timer();
	m_tStickyLock = Timer();
	m_tCooldown = Timer();
	m_tRepathCooldown = Timer();
}
