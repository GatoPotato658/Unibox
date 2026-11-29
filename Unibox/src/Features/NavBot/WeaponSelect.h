#pragma once
#include "../../SDK/Definitions/Enums/Weapons.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace WeaponSelect
{
	constexpr float kMeleeZLimit = 80.f;
	constexpr float kMeleeLeaveScale = 1.3f;
	constexpr float kEmptyMeleeRange = 300.f;
	constexpr float kPunchRange = 400.f;
	constexpr float kBackstabRange = 250.f;
	constexpr float kStealthStabRange = 1000.f;
	constexpr float kFinisherHealth = 90.f;
	constexpr float kFinisherMinRange = 120.f;
	constexpr float kEngageNear = 650.f;
	constexpr float kEngageFar = 1100.f;
	constexpr float kRangeFar = 2400.f;
	constexpr float kIdleReadiness = 0.92f;
	constexpr float kEngagedReadiness = 0.08f;
	constexpr float kStickiness = 0.12f;
	constexpr float kRangeFloor = 0.04f;
	constexpr float kAirblastRange = 700.f;
	constexpr float kAirblastPenalty = 0.45f;

	struct Slot_t
	{
		bool m_bPresent = false;
		bool m_bUsesAmmo = false;
		int m_iWeaponID = TF_WEAPON_NONE;
		int m_iDefIndex = -1;
		int m_iClip = 0;
		int m_iMaxClip = 0;
		int m_iReserve = 0;
	};

	struct Context_t
	{
		int m_iClass = 0;
		int m_iCurrentSlot = -1;
		Slot_t m_aSlots[SLOT_MELEE + 1] = {};

		bool m_bHasEnemy = false;
		float m_flDist = FLT_MAX;
		float m_flDistZ = 0.f;
		int m_iEnemyHealth = 0;
		bool m_bEnemyAirblasts = false;
		bool m_bPunchTarget = false;

		bool m_bMeleeOnly = false;
		bool m_bMeleeLocked = false;
		bool m_bSpinning = false;
		bool m_bMedigunActive = false;
		bool m_bBackstabReady = false;
		bool m_bKnifeLethal = false;
		bool m_bStealthed = false;
		bool m_bBehindTarget = false;
	};

	struct Profile_t
	{
		float m_flPower;
		float m_flMin;
		float m_flMax;
		float m_flMargin;
		float m_flNearFloor;
		bool m_bProjectile;
	};

	struct ClassMelee_t
	{
		float m_flEnter;
		bool m_bEager;
	};

	inline const Profile_t* GetProfile(const Slot_t& tSlot)
	{
		if (!tSlot.m_bPresent || tSlot.m_iDefIndex == Soldier_m_RocketJumper || tSlot.m_iDefIndex == Demoman_s_StickyJumper)
			return nullptr;

		static constexpr Profile_t tScatter = { 1.00f, 0.f, 450.f, 450.f, 1.f, false };
		static constexpr Profile_t tShortstop = { 0.90f, 0.f, 600.f, 500.f, 1.f, false };
		static constexpr Profile_t tShotgun = { 0.75f, 0.f, 500.f, 350.f, 1.f, false };
		static constexpr Profile_t tFrontier = { 0.80f, 0.f, 500.f, 350.f, 1.f, false };
		static constexpr Profile_t tRescue = { 0.60f, 0.f, 800.f, 500.f, 1.f, true };
		static constexpr Profile_t tSMG = { 0.60f, 0.f, 700.f, 500.f, 1.f, false };
		static constexpr Profile_t tPistol = { 0.50f, 0.f, 1000.f, 800.f, 1.f, false };
		static constexpr Profile_t tRevolver = { 0.85f, 0.f, 1100.f, 800.f, 1.f, false };
		static constexpr Profile_t tMinigun = { 1.00f, 0.f, 900.f, 600.f, 1.f, false };
		static constexpr Profile_t tFlame = { 1.00f, 0.f, 300.f, 250.f, 1.f, false };
		static constexpr Profile_t tDragon = { 0.95f, 0.f, 400.f, 250.f, 1.f, false };
		static constexpr Profile_t tSyringe = { 0.80f, 0.f, 750.f, 500.f, 1.f, true };
		static constexpr Profile_t tCrossbow = { 0.70f, 150.f, 2000.f, 800.f, 0.5f, true };
		static constexpr Profile_t tSniper = { 1.00f, 450.f, 4000.f, 2000.f, 0.3f, false };
		static constexpr Profile_t tBow = { 1.00f, 400.f, 3000.f, 2000.f, 0.3f, true };
		static constexpr Profile_t tRocket = { 1.00f, 220.f, 1500.f, 900.f, 0.35f, true };
		static constexpr Profile_t tMangler = { 0.95f, 220.f, 1500.f, 900.f, 0.35f, true };
		static constexpr Profile_t tGrenade = { 0.90f, 250.f, 1100.f, 500.f, 0.12f, true };
		static constexpr Profile_t tSticky = { 0.85f, 350.f, 1500.f, 600.f, 0.10f, true };
		static constexpr Profile_t tFlare = { 0.60f, 200.f, 1400.f, 700.f, 0.4f, true };
		static constexpr Profile_t tPomson = { 0.90f, 0.f, 600.f, 400.f, 1.f, true };
		static constexpr Profile_t tBison = { 0.80f, 0.f, 1000.f, 600.f, 1.f, true };
		static constexpr Profile_t tCleaver = { 0.45f, 150.f, 900.f, 500.f, 0.3f, true };
		static constexpr Profile_t tShortCircuit = { 0.40f, 0.f, 450.f, 250.f, 1.f, true };

		switch (tSlot.m_iWeaponID)
		{
		case TF_WEAPON_SCATTERGUN:
		case TF_WEAPON_SODA_POPPER:
		case TF_WEAPON_PEP_BRAWLER_BLASTER: return &tScatter;
		case TF_WEAPON_HANDGUN_SCOUT_PRIMARY: return &tShortstop;
		case TF_WEAPON_SHOTGUN_PRIMARY:
		case TF_WEAPON_SHOTGUN_SOLDIER:
		case TF_WEAPON_SHOTGUN_HWG:
		case TF_WEAPON_SHOTGUN_PYRO: return &tShotgun;
		case TF_WEAPON_SENTRY_REVENGE: return &tFrontier;
		case TF_WEAPON_SHOTGUN_BUILDING_RESCUE: return &tRescue;
		case TF_WEAPON_SMG:
		case TF_WEAPON_CHARGED_SMG: return &tSMG;
		case TF_WEAPON_PISTOL:
		case TF_WEAPON_PISTOL_SCOUT:
		case TF_WEAPON_HANDGUN_SCOUT_SECONDARY: return &tPistol;
		case TF_WEAPON_REVOLVER: return &tRevolver;
		case TF_WEAPON_MINIGUN: return &tMinigun;
		case TF_WEAPON_FLAMETHROWER: return &tFlame;
		case TF_WEAPON_FLAME_BALL: return &tDragon;
		case TF_WEAPON_SYRINGEGUN_MEDIC: return &tSyringe;
		case TF_WEAPON_CROSSBOW: return &tCrossbow;
		case TF_WEAPON_SNIPERRIFLE:
		case TF_WEAPON_SNIPERRIFLE_DECAP:
		case TF_WEAPON_SNIPERRIFLE_CLASSIC: return &tSniper;
		case TF_WEAPON_COMPOUND_BOW: return &tBow;
		case TF_WEAPON_ROCKETLAUNCHER:
		case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT: return &tRocket;
		case TF_WEAPON_PARTICLE_CANNON: return &tMangler;
		case TF_WEAPON_GRENADELAUNCHER:
		case TF_WEAPON_CANNON: return &tGrenade;
		case TF_WEAPON_PIPEBOMBLAUNCHER: return &tSticky;
		case TF_WEAPON_FLAREGUN:
		case TF_WEAPON_FLAREGUN_REVENGE: return &tFlare;
		case TF_WEAPON_DRG_POMSON: return &tPomson;
		case TF_WEAPON_RAYGUN: return &tBison;
		case TF_WEAPON_CLEAVER: return &tCleaver;
		case TF_WEAPON_MECHANICAL_ARM: return &tShortCircuit;
		default: return nullptr;
		}
	}

	inline ClassMelee_t GetClassMelee(int iClass)
	{
		switch (iClass)
		{
		case TF_CLASS_SCOUT: return { 175.f, true };
		case TF_CLASS_SOLDIER: return { 185.f, true };
		case TF_CLASS_DEMOMAN: return { 185.f, true };
		case TF_CLASS_HEAVY: return { 175.f, true };
		case TF_CLASS_ENGINEER: return { 185.f, true };
		case TF_CLASS_MEDIC: return { 250.f, true };
		case TF_CLASS_SNIPER: return { 200.f, true };
		default: return { 0.f, false };
		}
	}

	inline bool IsUsable(const Slot_t& tSlot)
	{
		return !tSlot.m_bUsesAmmo || tSlot.m_iClip > 0 || tSlot.m_iReserve > 0;
	}

	inline bool IsLoaded(const Slot_t& tSlot)
	{
		if (!tSlot.m_bUsesAmmo)
			return true;
		if (tSlot.m_iMaxClip < 0)
			return tSlot.m_iReserve > 0;
		if (tSlot.m_iDefIndex == Soldier_m_TheBeggarsBazooka)
			return tSlot.m_iClip > 0 || tSlot.m_iReserve > 0;
		return tSlot.m_iClip > 0;
	}

	inline float GetRangeFactor(const Profile_t& tProfile, float flDist)
	{
		if (flDist < tProfile.m_flMin)
			return tProfile.m_flNearFloor + (1.f - tProfile.m_flNearFloor) * (flDist / tProfile.m_flMin);
		if (flDist <= tProfile.m_flMax)
			return 1.f;
		return std::max(kRangeFloor, 1.f - (flDist - tProfile.m_flMax) / tProfile.m_flMargin);
	}

	inline float GetEngagement(const Context_t& tCtx)
	{
		if (!tCtx.m_bHasEnemy)
			return 0.f;
		return std::clamp((kEngageFar - tCtx.m_flDist) / (kEngageFar - kEngageNear), 0.f, 1.f);
	}

	inline float GetRangeWeight(const Context_t& tCtx)
	{
		if (!tCtx.m_bHasEnemy)
			return 0.f;
		return std::clamp((kRangeFar - tCtx.m_flDist) / (kRangeFar - kEngageFar), 0.f, 1.f);
	}

	inline float GetScore(const Context_t& tCtx, int iSlot, const Profile_t& tProfile)
	{
		const Slot_t& tSlot = tCtx.m_aSlots[iSlot];
		const float flEngagement = GetEngagement(tCtx);
		const float flRange = 1.f + (GetRangeFactor(tProfile, tCtx.m_flDist) - 1.f) * GetRangeWeight(tCtx);
		const float flReadiness = IsLoaded(tSlot) ? 1.f : kIdleReadiness + (kEngagedReadiness - kIdleReadiness) * flEngagement;

		float flScore = tProfile.m_flPower * flRange * flReadiness;
		if (tProfile.m_bProjectile && tCtx.m_bEnemyAirblasts && tCtx.m_flDist < kAirblastRange)
			flScore *= kAirblastPenalty;
		if (iSlot == tCtx.m_iCurrentSlot)
			flScore += kStickiness * flEngagement;
		return flScore;
	}

	inline bool WantsMelee(const Context_t& tCtx, const Profile_t* const (&aProfiles)[SLOT_MELEE], bool bAnyLoaded)
	{
		const bool bCurrentMelee = tCtx.m_iCurrentSlot == SLOT_MELEE;
		const float flScale = bCurrentMelee ? kMeleeLeaveScale : 1.f;
		const float flDist = tCtx.m_flDist;

		if (!bAnyLoaded && flDist <= kEmptyMeleeRange * flScale)
			return true;

		if (tCtx.m_bPunchTarget && flDist < kPunchRange * flScale)
			return true;

		if (tCtx.m_iClass == TF_CLASS_SPY)
		{
			if (flDist <= kBackstabRange * flScale && (tCtx.m_bBackstabReady || tCtx.m_bKnifeLethal))
				return true;
			return (tCtx.m_bStealthed || tCtx.m_bBehindTarget) && flDist <= kStealthStabRange * flScale;
		}

		const ClassMelee_t tClassMelee = GetClassMelee(tCtx.m_iClass);
		if (!tClassMelee.m_bEager || flDist > tClassMelee.m_flEnter * flScale)
			return false;

		if (tCtx.m_iClass == TF_CLASS_HEAVY && tCtx.m_bSpinning)
			return false;

		if (tCtx.m_iClass == TF_CLASS_SOLDIER && tCtx.m_iEnemyHealth <= kFinisherHealth && flDist > kFinisherMinRange)
		{
			const Profile_t* pSecondary = aProfiles[SLOT_SECONDARY];
			if (pSecondary && pSecondary->m_flMin == 0.f && pSecondary->m_flMax >= tCtx.m_flDist && IsLoaded(tCtx.m_aSlots[SLOT_SECONDARY]))
				return false;
		}

		return true;
	}

	inline int Select(const Context_t& tCtx)
	{
		const bool bHasMelee = tCtx.m_aSlots[SLOT_MELEE].m_bPresent;

		if (tCtx.m_bMeleeOnly)
			return bHasMelee ? SLOT_MELEE : -1;
		if (tCtx.m_bMeleeLocked && tCtx.m_iCurrentSlot == SLOT_MELEE)
			return SLOT_MELEE;

		const Profile_t* aProfiles[SLOT_MELEE] = {};
		bool bAnyUsable = false;
		bool bAnyLoaded = false;
		for (int iSlot = SLOT_PRIMARY; iSlot < SLOT_MELEE; iSlot++)
		{
			const Slot_t& tSlot = tCtx.m_aSlots[iSlot];
			const Profile_t* pProfile = GetProfile(tSlot);
			if (!pProfile || !IsUsable(tSlot))
				continue;

			aProfiles[iSlot] = pProfile;
			bAnyUsable = true;
			bAnyLoaded |= IsLoaded(tSlot);
		}

		if (tCtx.m_bMedigunActive && tCtx.m_aSlots[SLOT_SECONDARY].m_bPresent)
			return SLOT_SECONDARY;

		if (!bAnyUsable)
			return bHasMelee ? SLOT_MELEE : -1;

		if (tCtx.m_bSpinning && tCtx.m_iCurrentSlot == SLOT_PRIMARY && aProfiles[SLOT_PRIMARY])
			return SLOT_PRIMARY;

		const bool bMeleeReachable = bHasMelee && tCtx.m_bHasEnemy && std::fabs(tCtx.m_flDistZ) <= kMeleeZLimit;
		if (bMeleeReachable && WantsMelee(tCtx, aProfiles, bAnyLoaded))
			return SLOT_MELEE;

		int iBest = -1;
		float flBest = -FLT_MAX;
		for (int iSlot = SLOT_PRIMARY; iSlot < SLOT_MELEE; iSlot++)
		{
			if (!aProfiles[iSlot])
				continue;

			const float flScore = GetScore(tCtx, iSlot, *aProfiles[iSlot]);
			if (flScore > flBest)
			{
				flBest = flScore;
				iBest = iSlot;
			}
		}
		return iBest;
	}
}
