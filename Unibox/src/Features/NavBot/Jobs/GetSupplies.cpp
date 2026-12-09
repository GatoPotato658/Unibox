#include "NavBotJobs.h"
#include "../WorldTracker.h"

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
	const bool bLowPrio = (iFlags & GetSupplyEnum::LowPrio) != 0;
	if (iFlags & GetSupplyEnum::Health)
		return bLowPrio ? PriorityListEnum::LowPrioGetHealth : PriorityListEnum::GetHealth;

	return bLowPrio ? PriorityListEnum::LowPrioGetAmmo : PriorityListEnum::GetAmmo;
}

static size_t GetSupplyCooldownIndex(bool bIsAmmo, bool bLowPrio)
{
	return (bIsAmmo ? 2u : 0u) + (bLowPrio ? 1u : 0u);
}

static bool IsSniperRifle(int iWeaponID)
{
	return iWeaponID == TF_WEAPON_SNIPERRIFLE
		|| iWeaponID == TF_WEAPON_SNIPERRIFLE_CLASSIC
		|| iWeaponID == TF_WEAPON_SNIPERRIFLE_DECAP;
}

static bool IsPickupAmmoWeapon(int iSlot)
{
	if ((iSlot != SLOT_PRIMARY && iSlot != SLOT_SECONDARY) || !G::HasWeaponForSlot[iSlot])
		return false;

	const auto& tAmmo = G::AmmoInSlot[iSlot];
	if (!tAmmo.m_bUsesAmmo || tAmmo.m_iMaxReserve <= 0)
		return false;

	const int iWeaponID = G::SavedWepIds[iSlot];
	const int iDefIndex = G::SavedDefIndexes[iSlot];
	if (iWeaponID == TF_WEAPON_CLEAVER
		|| iDefIndex == Soldier_m_RocketJumper
		|| iDefIndex == Demoman_s_StickyJumper)
		return false;

	return true;
}

static bool HasInfinitePrimaryWeapon()
{
	if (!G::HasWeaponForSlot[SLOT_PRIMARY])
		return false;

	const int iWeaponID = G::SavedWepIds[SLOT_PRIMARY];
	return iWeaponID == TF_WEAPON_PARTICLE_CANNON || iWeaponID == TF_WEAPON_DRG_POMSON;
}

static float GetWeaponAmmoFraction(int iSlot, int& iTotalOut, int& iMaxTotalOut)
{
	const auto& tAmmo = G::AmmoInSlot[iSlot];
	const int iReserve = std::max(0, tAmmo.m_iReserve);
	if (tAmmo.m_iMaxClip > 0)
	{
		iTotalOut = std::max(0, tAmmo.m_iClip) + iReserve;
		iMaxTotalOut = tAmmo.m_iMaxClip + tAmmo.m_iMaxReserve;
	}
	else
	{
		iTotalOut = iReserve;
		iMaxTotalOut = tAmmo.m_iMaxReserve;
	}

	return iMaxTotalOut > 0 ? std::clamp(static_cast<float>(iTotalOut) / static_cast<float>(iMaxTotalOut), 0.f, 1.f) : 1.f;
}

static void GetHealthThresholds(float& flStart, float& flResume, float& flLowStart, float& flNearbyStart, float& flLowResume)
{
	switch (Vars::Misc::Movement::NavBot::Personality.Value)
	{
	case Vars::Misc::Movement::NavBot::PersonalityEnum::Yolo:
		flStart = 0.40f;
		flResume = 0.72f;
		flLowStart = 0.68f;
		flNearbyStart = 0.76f;
		flLowResume = 0.82f;
		break;
	case Vars::Misc::Movement::NavBot::PersonalityEnum::Cautious:
		flStart = 0.58f;
		flResume = 0.84f;
		flLowStart = 0.78f;
		flNearbyStart = 0.85f;
		flLowResume = 0.90f;
		break;
	default:
		flStart = NavJobTuning::HEALTH_START;
		flResume = NavJobTuning::HEALTH_RESUME;
		flLowStart = NavJobTuning::HEALTH_START_LOW_PRIO;
		flNearbyStart = NavJobTuning::HEALTH_START_NEARBY;
		flLowResume = NavJobTuning::HEALTH_RESUME_LOW_PRIO;
		break;
	}
}

static void GetAmmoThresholds(float& flStart, float& flResume, float& flLowStart, float& flLowResume)
{
	switch (Vars::Misc::Movement::NavBot::Personality.Value)
	{
	case Vars::Misc::Movement::NavBot::PersonalityEnum::Yolo:
		flStart = 0.24f;
		flResume = 0.50f;
		flLowStart = 0.48f;
		flLowResume = 0.65f;
		break;
	case Vars::Misc::Movement::NavBot::PersonalityEnum::Cautious:
		flStart = 0.35f;
		flResume = 0.62f;
		flLowStart = 0.60f;
		flLowResume = 0.75f;
		break;
	default:
		flStart = NavJobTuning::AMMO_START;
		flResume = NavJobTuning::AMMO_RESUME;
		flLowStart = NavJobTuning::AMMO_START_LOW_PRIO;
		flLowResume = NavJobTuning::AMMO_RESUME_LOW_PRIO;
		break;
	}
}

static bool IsHazardousSupplyArea(CNavArea* pArea)
{
	const Hazard_t* pHazard = pArea ? F::Hazards.GetHazard(pArea) : nullptr;
	if (!pHazard)
		return false;

	return pHazard->m_eKind == HazardKind::Sentry
		|| pHazard->m_eKind == HazardKind::Sticky
		|| pHazard->m_eKind == HazardKind::EnemyInvuln
		|| pHazard->m_eKind == HazardKind::Boss;
}

static int GetSupplyAmount(CTFPlayer* pLocal, bool bAmmo)
{
	if (!bAmmo)
		return pLocal->m_iHealth();

	int iAmount = pLocal->m_iClass() == TF_CLASS_ENGINEER ? pLocal->m_iMetalCount() : 0;
	for (int iSlot : { SLOT_PRIMARY, SLOT_SECONDARY })
		if (IsPickupAmmoWeapon(iSlot))
			iAmount += std::max(0, G::AmmoInSlot[iSlot].m_iClip) + std::max(0, G::AmmoInSlot[iSlot].m_iReserve);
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

static SupplyData_t* SelectClosestByPath(CTFPlayer* pLocal, const Vector& vLocalOrigin, std::vector<SupplyData_t>& vSupplies, bool bAmmo, float flMaxPathCost)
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

	if (vCandidates.empty())
		return nullptr;

	CNavArea* pLocalArea = F::NavEngine.GetLocalNavArea(vLocalOrigin);
	if (!pLocalArea)
		pLocalArea = F::NavEngine.GetPathStartArea(pLocal, vLocalOrigin);

	std::vector<float> vField;
	if (!pLocalArea || !F::NavEngine.GetPathCostField(pLocalArea, vField, flMaxPathCost, &vTargets))
		return vCandidates.front()->m_vOrigin.DistTo(vLocalOrigin) <= flMaxPathCost ? vCandidates.front() : nullptr;

	SupplyData_t* pBest = nullptr;
	float flBestCost = FLT_MAX;
	for (size_t i = 0; i < vCandidates.size(); i++)
	{
		const float flPathCost = F::NavEngine.GetFieldCost(vField, vTargets[i]);
		if (!std::isfinite(flPathCost) || flPathCost >= FLT_MAX * 0.5f || flPathCost > flMaxPathCost)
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
	const float flCurTime = I::GlobalVars ? I::GlobalVars->curtime : 0.f;

	for (const auto& tTracked : F::WorldTracker.GetSupplies())
	{
		if (tTracked.m_bHealth == bAmmo || !tTracked.IsAvailable(flCurTime))
			continue;

		SupplyData_t tData;
		tData.m_vOrigin = tTracked.m_vOrigin;
		m_vTempMain.emplace_back(tData);
	}

	for (auto& tCached : vCache)
	{
		bool bVisibleAvailable = false;
		if (IsLivePickupSuppressedAt(uGroup, tCached.m_vOrigin, &bVisibleAvailable))
			continue;

		if (bVisibleAvailable)
			tCached.m_flRespawnTime = 0.f;

		if (tCached.m_flRespawnTime <= 0.f && !HasSupplyAt(m_vTempMain, tCached.m_vOrigin))
			m_vTempMain.emplace_back(tCached);
	}

	if (m_vTempMain.empty())
		return false;

	SortSuppliesByDistance(m_vTempMain, pLocal->GetAbsOrigin());
	return true;
}

bool CNavBotSupplies::GetDispensersData(CTFPlayer* pLocal)
{
	const int iLocalTeam = pLocal->m_iTeamNum();
	const float flCurTime = I::GlobalVars ? I::GlobalVars->curtime : 0.f;

	for (const auto& tBld : F::WorldTracker.GetBuildings())
	{
		if (!tBld.IsValid() || tBld.m_eClassID != ETFClassID::CObjectDispenser || tBld.m_iTeam != iLocalTeam)
			continue;
		if (tBld.m_bPlacing || tBld.m_bCarried || tBld.m_bSapped || tBld.m_bBuilding || tBld.m_bDisabled)
			continue;
		if (tBld.m_iEntIndex == m_iFailedDispenserIdx && flCurTime < m_flFailedDispenserUntil)
			continue;
		if (tBld.m_bDormant && tBld.GetAge(flCurTime) > 15.f)
			continue;

		const Vector& vOrigin = tBld.m_vOrigin;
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
		tData.m_iDispenserIdx = tBld.m_iEntIndex;
		tData.m_iDispenserLevel = tBld.m_iLevel;
		tData.m_iDispenserMetal = tBld.m_iMetal;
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

bool CNavBotSupplies::HasNearbySupply(CTFPlayer* pLocal, bool bAmmo, float flMaxDist) const
{
	if (!pLocal)
		return false;

	const auto& vCache = bAmmo ? m_vCachedAmmoOrigins : m_vCachedHealthOrigins;
	const uint8_t uGroup = bAmmo ? EntityEnum::PickupAmmo : EntityEnum::PickupHealth;
	const Vector vOrigin = pLocal->GetAbsOrigin();
	const float flMaxDistSqr = flMaxDist * flMaxDist;
	const float flCurTime = I::GlobalVars->curtime;

	const auto IsSafeNearbyPoint = [&](const Vector& vPos) -> bool
		{
			if (std::fabs(vPos.z - vOrigin.z) > 180.f || vPos.DistToSqr(vOrigin) > flMaxDistSqr)
				return false;

			return !IsHazardousSupplyArea(F::NavEngine.FindClosestNavArea(vPos, false));
		};

	for (auto pEntity : H::Entities.GetGroup(uGroup))
	{
		if (!pEntity || pEntity->IsDormant() || (pEntity->m_fEffects() & EF_NODRAW))
			continue;

		if (IsSafeNearbyPoint(pEntity->GetAbsOrigin()))
			return true;
	}

	for (const auto& tSupply : vCache)
	{
		if (tSupply.m_flRespawnTime > flCurTime || !IsSafeNearbyPoint(tSupply.m_vOrigin))
			continue;

		if (!IsLivePickupSuppressedAt(uGroup, tSupply.m_vOrigin))
			return true;
	}

	for (auto pEntity : H::Entities.GetGroup(EntityEnum::BuildingTeam))
	{
		if (!pEntity || pEntity->GetClassID() != ETFClassID::CObjectDispenser)
			continue;

		auto pDispenser = pEntity->As<CObjectDispenser>();
		if (pDispenser->m_bPlacing() || pDispenser->m_bCarried() || pDispenser->m_bHasSapper() || pDispenser->m_bBuilding()
			|| pDispenser->IsDisabled() || (pDispenser->entindex() == m_iFailedDispenserIdx && flCurTime < m_flFailedDispenserUntil))
			continue;

		Vector vDispOrigin;
		if (F::BotUtils.GetDormantOrigin(pDispenser->entindex(), &vDispOrigin) && IsSafeNearbyPoint(vDispOrigin))
			return true;
	}

	return false;
}

bool CNavBotSupplies::HasNearbyHealthPickup(CTFPlayer* pLocal, float flMaxDist) const
{
	return HasNearbySupply(pLocal, false, flMaxDist);
}

bool CNavBotSupplies::HasNearbyAmmoPickup(CTFPlayer* pLocal, float flMaxDist) const
{
	return HasNearbySupply(pLocal, true, flMaxDist);
}

bool CNavBotSupplies::IsResupplying(PriorityListEnum::PriorityListEnum ePriority) const
{
	const auto eCurrent = F::NavEngine.m_eCurrentPriority;
	if (eCurrent != ePriority && eCurrent != PriorityListEnum::None)
		return false;

	return m_iHeldDispenserIdx > 0 && m_eHeldSupplyPriority == ePriority
		&& I::GlobalVars->curtime - m_flHeldSupplyUpdate < 0.5f;
}

bool CNavBotSupplies::IsSupplyActive(PriorityListEnum::PriorityListEnum ePriority) const
{
	const auto eCurrent = F::NavEngine.m_eCurrentPriority;
	if (eCurrent != ePriority && eCurrent != PriorityListEnum::None)
		return false;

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

float CNavBotSupplies::GetHealthNeed(CTFPlayer* pLocal, bool bLowPrio) const
{
	if (!pLocal || !NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::SearchHealth))
		return 0.f;

	const auto ePriority = bLowPrio ? PriorityListEnum::LowPrioGetHealth : PriorityListEnum::GetHealth;
	const float flHealth = NavJobUtils::GetHealthFraction(pLocal);
	const bool bActive = F::NavEngine.m_eCurrentPriority == ePriority || IsSupplyActive(ePriority);
	const bool bResupplying = IsResupplying(ePriority);
	const bool bHealing = NavJobUtils::IsBeingHealed(pLocal);
	const bool bDoT = pLocal->InCond(TF_COND_BURNING)
		|| pLocal->InCond(TF_COND_BURNING_PYRO)
		|| pLocal->InCond(TF_COND_BLEEDING);

	float flStart = 0.f, flNormalResume = 0.f, flLowStart = 0.f, flNearbyStart = 0.f, flLowResume = 0.f;
	GetHealthThresholds(flStart, flNormalResume, flLowStart, flNearbyStart, flLowResume);

	if (bLowPrio)
	{
		if (bHealing)
			return 0.f;

		const float flResume = bResupplying ? NavJobTuning::HEALTH_RESUME_DISPENSER : flLowResume;
		if (bActive)
			return flHealth < flResume ? 215.f + (flResume - flHealth) * 180.f : 0.f;

		if (F::NavEngine.m_eCurrentPriority > PriorityListEnum::Patrol)
			return 0.f;

		if (flHealth <= flLowStart && HasNearbySupply(pLocal, false, 1100.f))
			return 225.f + (flLowStart - flHealth) * 260.f;

		if (flHealth <= flNearbyStart && HasNearbySupply(pLocal, false, 320.f))
			return 220.f + (flNearbyStart - flHealth) * 160.f;

		return 0.f;
	}

	if (bHealing && flHealth >= 0.30f)
		return 0.f;

	const float flEffectiveStart = bDoT ? std::min(flStart + 0.18f, 0.72f) : flStart;
	const float flResume = bResupplying ? NavJobTuning::HEALTH_RESUME_DISPENSER : flNormalResume;

	if (bActive)
	{
		if (flHealth < flResume || (bDoT && flHealth < flEffectiveStart))
			return 880.f + std::max(0.f, flResume - flHealth) * 650.f + (bDoT ? 140.f : 0.f);
		return 0.f;
	}

	if (flHealth >= flEffectiveStart)
		return 0.f;

	float flScore = 0.f;
	if (flHealth < 0.25f)
		flScore = 1480.f;
	else if (flHealth < 0.38f)
		flScore = 1220.f + (0.38f - flHealth) * 1200.f;
	else
		flScore = 920.f + (flEffectiveStart - flHealth) * 900.f;

	if (bDoT)
		flScore += 120.f;

	return flScore;
}

bool CNavBotSupplies::ShouldSearchHealth(CTFPlayer* pLocal, bool bLowPrio) const
{
	if (!pLocal || !NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::SearchHealth))
		return false;

	const auto ePriority = bLowPrio ? PriorityListEnum::LowPrioGetHealth : PriorityListEnum::GetHealth;
	if (F::NavEngine.m_eCurrentPriority > ePriority)
		return false;

	return GetHealthNeed(pLocal, bLowPrio) > 0.f;
}

float CNavBotSupplies::GetAmmoNeed(CTFPlayer* pLocal, bool bLowPrio) const
{
	if (!pLocal || !NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::SearchAmmo))
		return 0.f;

	const auto ePriority = bLowPrio ? PriorityListEnum::LowPrioGetAmmo : PriorityListEnum::GetAmmo;
	const bool bActive = F::NavEngine.m_eCurrentPriority == ePriority || IsSupplyActive(ePriority);
	const bool bResupplying = IsResupplying(ePriority);

	if (bLowPrio && !bActive)
	{
		if (F::NavEngine.m_eCurrentPriority > PriorityListEnum::Patrol)
			return 0.f;

		if (!HasNearbySupply(pLocal, true, 450.f))
			return 0.f;
	}

	float flAmmoStart = 0.f, flAmmoResume = 0.f, flAmmoLowStart = 0.f, flAmmoLowResume = 0.f;
	GetAmmoThresholds(flAmmoStart, flAmmoResume, flAmmoLowStart, flAmmoLowResume);

	const int iClass = pLocal->m_iClass();
	const bool bMedic = iClass == TF_CLASS_MEDIC;
	const bool bPrimaryUses = IsPickupAmmoWeapon(SLOT_PRIMARY);
	const bool bSecondaryUses = IsPickupAmmoWeapon(SLOT_SECONDARY);
	const bool bDemoSticky = iClass == TF_CLASS_DEMOMAN && bSecondaryUses && G::SavedWepIds[SLOT_SECONDARY] == TF_WEAPON_PIPEBOMBLAUNCHER;
	const bool bPrimaryIsMain = bPrimaryUses && !bMedic;
	const bool bSecondaryIsMain = bSecondaryUses && (bDemoSticky || (!bPrimaryUses && !HasInfinitePrimaryWeapon()));
	const bool bDualMain = bPrimaryIsMain && bSecondaryIsMain;

	float aFractions[SLOT_SECONDARY + 1] = { 1.f, 1.f };
	int aTotals[SLOT_SECONDARY + 1] = { 0, 0 };
	int aMaxTotals[SLOT_SECONDARY + 1] = { 0, 0 };
	bool bAnyCombatWeaponHasAmmo = bMedic || HasInfinitePrimaryWeapon();

	for (int iSlot : { SLOT_PRIMARY, SLOT_SECONDARY })
	{
		if (!IsPickupAmmoWeapon(iSlot))
			continue;

		aFractions[iSlot] = GetWeaponAmmoFraction(iSlot, aTotals[iSlot], aMaxTotals[iSlot]);
		if (aTotals[iSlot] > 0)
			bAnyCombatWeaponHasAmmo = true;
	}

	if (bLowPrio)
	{
		float flMissingScore = 0.f;
		for (int iSlot : { SLOT_PRIMARY, SLOT_SECONDARY })
		{
			if (!IsPickupAmmoWeapon(iSlot))
				continue;

			const bool bMain = iSlot == SLOT_PRIMARY ? bPrimaryIsMain : bSecondaryIsMain;
			const float flFrac = aFractions[iSlot];
			const int iTotal = aTotals[iSlot];

			if (bMain)
			{
				if (IsSniperRifle(G::SavedWepIds[iSlot]))
				{
					const int iLimit = bActive ? (bResupplying ? 24 : 17) : 13;
					if (bActive ? (iTotal < iLimit) : (iTotal <= iLimit))
						flMissingScore = std::max(flMissingScore, 1.f - flFrac);
				}
				else
				{
					const float flLimit = bActive ? (bResupplying ? NavJobTuning::AMMO_RESUME_DISPENSER : flAmmoLowResume) : flAmmoLowStart;
					if (flFrac < flLimit)
						flMissingScore = std::max(flMissingScore, 1.f - flFrac);
				}
			}
			else
			{
				const float flLimit = bActive
					? (bResupplying ? NavJobTuning::AMMO_RESUME_DISPENSER : NavJobTuning::AMMO_RESUME_SECONDARY_LOW_PRIO)
					: NavJobTuning::AMMO_START_SECONDARY_LOW_PRIO;
				if (flFrac < flLimit)
					flMissingScore = std::max(flMissingScore, (1.f - flFrac) * 0.8f);
			}
		}

		if (iClass == TF_CLASS_ENGINEER && F::NavBotEngineer.IsEngieMode(pLocal))
		{
			const int iMaxMetal = pLocal->GetMaxAmmo(3);
			const int iMetal = pLocal->m_iMetalCount();
			if (iMaxMetal > 0)
			{
				const int iMetalLimit = bActive ? (bResupplying ? iMaxMetal : static_cast<int>(iMaxMetal * 0.80f)) : 140;
				if (iMetal < iMetalLimit)
					flMissingScore = std::max(flMissingScore, 1.f - static_cast<float>(iMetal) / static_cast<float>(iMaxMetal));
			}
		}

		if (flMissingScore <= 0.f)
			return 0.f;

		return bActive ? (215.f + flMissingScore * 60.f) : (220.f + flMissingScore * 80.f);
	}

	float flNeed = 0.f;
	for (int iSlot : { SLOT_PRIMARY, SLOT_SECONDARY })
	{
		if (!IsPickupAmmoWeapon(iSlot))
			continue;

		const bool bMain = iSlot == SLOT_PRIMARY ? bPrimaryIsMain : bSecondaryIsMain;
		const float flFrac = aFractions[iSlot];
		const int iTotal = aTotals[iSlot];
		const auto& tAmmo = G::AmmoInSlot[iSlot];

		if (bMain)
		{
			if (IsSniperRifle(G::SavedWepIds[iSlot]))
			{
				const int iLimit = bActive ? (bResupplying ? 24 : 12) : 5;
				if (bActive ? (iTotal < iLimit) : (iTotal <= iLimit))
					flNeed = std::max(flNeed, iTotal <= 2 ? 740.f : 560.f + (1.f - flFrac) * 160.f);
				continue;
			}

			const bool bOtherMainHealthy = bDualMain && aFractions[iSlot == SLOT_PRIMARY ? SLOT_SECONDARY : SLOT_PRIMARY] >= 0.50f;
			const float flStartLimit = bOtherMainHealthy ? 0.18f : flAmmoStart;
			const float flLimit = bActive ? (bResupplying ? NavJobTuning::AMMO_RESUME_DISPENSER : flAmmoResume) : flStartLimit;
			const bool bSlotCritical = iTotal == 0
				|| flFrac <= 0.15f
				|| (tAmmo.m_iMaxClip > 0 && tAmmo.m_iClip <= tAmmo.m_iMaxClip * 0.25f && tAmmo.m_iReserve <= tAmmo.m_iMaxReserve * 0.15f);

			if (bActive ? (flFrac < flLimit) : (flFrac <= flLimit || (!bOtherMainHealthy && bSlotCritical)))
			{
				if (bOtherMainHealthy)
					flNeed = std::max(flNeed, 500.f + (1.f - flFrac) * 120.f);
				else if (iTotal == 0)
					flNeed = std::max(flNeed, bAnyCombatWeaponHasAmmo ? 700.f : 780.f);
				else if (bSlotCritical)
					flNeed = std::max(flNeed, 660.f + (1.f - flFrac) * 80.f);
				else
					flNeed = std::max(flNeed, 520.f + (1.f - flFrac) * 140.f);
			}
		}
		else if (bMedic && iSlot == SLOT_PRIMARY)
		{
			const float flLimit = bActive ? (bResupplying ? NavJobTuning::AMMO_RESUME_DISPENSER : 0.45f) : 0.12f;
			if (bActive ? (flFrac < flLimit) : (iTotal == 0 || flFrac <= flLimit))
				flNeed = std::max(flNeed, 500.f);
		}
	}

	if (iClass == TF_CLASS_ENGINEER && F::NavBotEngineer.IsEngieMode(pLocal))
	{
		const int iMaxMetal = pLocal->GetMaxAmmo(3);
		const int iMetal = pLocal->m_iMetalCount();
		if (iMaxMetal > 0)
		{
			const int iMetalLimit = bActive ? (bResupplying ? iMaxMetal : static_cast<int>(iMaxMetal * 0.80f)) : 100;
			if (iMetal < iMetalLimit)
				flNeed = std::max(flNeed, 580.f + (1.f - static_cast<float>(iMetal) / static_cast<float>(iMaxMetal)) * 60.f);
		}
	}

	return flNeed;
}

bool CNavBotSupplies::ShouldSearchAmmo(CTFPlayer* pLocal, bool bLowPrio) const
{
	if (!pLocal || !NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::SearchAmmo))
		return false;

	const auto ePriority = bLowPrio ? PriorityListEnum::LowPrioGetAmmo : PriorityListEnum::GetAmmo;
	if (F::NavEngine.m_eCurrentPriority > ePriority)
		return false;

	return GetAmmoNeed(pLocal, bLowPrio) > 0.f;
}

bool CNavBotSupplies::GetSupply(CUserCmd* pCmd, CTFPlayer* pLocal, Vector vLocalOrigin, SupplyData_t* pSupplyData, PriorityListEnum::PriorityListEnum ePriority)
{
	const float flDist = pSupplyData->m_vOrigin.DistTo(vLocalOrigin);
	if (!pSupplyData->m_bDispenser)
	{
		if (flDist < 75.0f
			&& std::fabs(pSupplyData->m_vOrigin.z - vLocalOrigin.z) <= PLAYER_CROUCHED_JUMP_HEIGHT
			&& F::NavEngine.IsVectorVisibleNavigation(vLocalOrigin + Vector(0.f, 0.f, 18.f), pSupplyData->m_vOrigin + Vector(0.f, 0.f, 18.f)))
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

		const bool bAmmoPriority = ePriority == PriorityListEnum::GetAmmo || ePriority == PriorityListEnum::LowPrioGetAmmo;
		const int iAmount = GetSupplyAmount(pLocal, bAmmoPriority);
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
	const bool bLowPrio = (iFlags & GetSupplyEnum::LowPrio) != 0;
	const bool bShouldForce = (iFlags & GetSupplyEnum::Forced) != 0;
	const auto ePriority = GetSupplyPriority(iFlags);
	const bool bIsAmmo = ePriority == PriorityListEnum::GetAmmo || ePriority == PriorityListEnum::LowPrioGetAmmo;
	const float flNow = I::GlobalVars->curtime;
	Timer& tCooldown = m_aCooldowns[GetSupplyCooldownIndex(bIsAmmo, bLowPrio)];

	const auto eCurrentPriority = F::NavEngine.m_eCurrentPriority;
	const bool bActiveSupplyJob = eCurrentPriority == ePriority || IsSupplyActive(ePriority);

	const auto ClearSupplyState = [&]()
		{
			F::NavEngine.CancelPathIf(ePriority);
			if (m_eActiveSupplyPriority == ePriority)
				m_eActiveSupplyPriority = PriorityListEnum::None;
			if (m_eHeldSupplyPriority == ePriority)
			{
				m_iHeldDispenserIdx = -1;
				m_eHeldSupplyPriority = PriorityListEnum::None;
			}
			m_bHasRememberedDispenser = false;
		};

	if (IsSupplyActive(ePriority) && m_bHasRememberedDispenser)
	{
		SupplyData_t tRemembered;
		const bool bStillNeeded = bShouldForce || (bIsAmmo ? GetAmmoNeed(pLocal, bLowPrio) > 0.f : GetHealthNeed(pLocal, bLowPrio) > 0.f);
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
			if (m_eHeldSupplyPriority == ePriority)
			{
				m_iHeldDispenserIdx = -1;
				m_eHeldSupplyPriority = PriorityListEnum::None;
			}
			m_bHasRememberedDispenser = false;
		}
	}

	if (!bShouldForce && !(bIsAmmo ? ShouldSearchAmmo(pLocal, bLowPrio) : ShouldSearchHealth(pLocal, bLowPrio)))
	{
		if (bActiveSupplyJob)
			ClearSupplyState();
		return false;
	}

	if (!bShouldForce && !tCooldown.Check(1.f))
		return bActiveSupplyJob;

	if (bActiveSupplyJob && F::NavEngine.IsPathingFor(ePriority) && !m_tRepathCooldown.Run(2.f))
	{
		m_eActiveSupplyPriority = ePriority;
		m_flActiveSupplyUpdate = flNow;
		m_tStickyLock.Update();
		return true;
	}

	UpdateTakenState();
	m_bWasForce = false;
	const bool bGotSupplies = GetSuppliesData(pLocal, bIsAmmo);
	const bool bGotDispensers = GetDispensersData(pLocal);
	if (!bGotSupplies && !bGotDispensers)
	{
		if (bActiveSupplyJob && F::NavEngine.IsPathingFor(ePriority) && !m_tStickyLock.Check(1.25f))
			return true;

		if (bActiveSupplyJob)
			ClearSupplyState();
		tCooldown.Update();
		return false;
	}

	const auto vLocalOrigin = pLocal->GetAbsOrigin();
	if (bGotDispensers)
	{
		m_vTempMain.insert(m_vTempMain.end(), m_vTempDispensers.begin(), m_vTempDispensers.end());
		SortSuppliesByDistance(m_vTempMain, vLocalOrigin);
	}

	float flMaxPathCost = 6500.f;
	if (!bShouldForce && bLowPrio)
	{
		if (bIsAmmo)
			flMaxPathCost = 900.f;
		else
		{
			float flStart = 0.f, flResume = 0.f, flLowStart = 0.f, flNearbyStart = 0.f, flLowResume = 0.f;
			GetHealthThresholds(flStart, flResume, flLowStart, flNearbyStart, flLowResume);
			flMaxPathCost = NavJobUtils::GetHealthFraction(pLocal) > flLowStart ? 450.f : 1200.f;
		}
	}

	SupplyData_t* pBest = SelectClosestByPath(pLocal, vLocalOrigin, m_vTempMain, bIsAmmo, flMaxPathCost);
	if (!pBest)
	{
		if (bActiveSupplyJob)
			ClearSupplyState();
		tCooldown.Update();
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
		}
		m_bWasForce = bShouldForce;
		m_tStickyLock.Update();
		return true;
	}

	if (bActiveSupplyJob)
		ClearSupplyState();
	tCooldown.Update();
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
	m_tStickyLock = Timer();
	for (auto& tCooldown : m_aCooldowns)
		tCooldown = Timer();
	m_tRepathCooldown = Timer();
}
