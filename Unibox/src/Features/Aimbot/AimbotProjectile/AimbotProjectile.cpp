#include "AimbotProjectile.h"
#include "SplashCandidateSelection.h"

#include "../Aimbot.h"
#include "../../Ticks/Ticks.h"
#include "../../EnginePrediction/EnginePrediction.h"
#include "../../Simulation/CartSim/CartSim.h"
#include "../../World/World.h"
#include "../AutoAirblast/AutoAirblast.h"
#include "../AutoHeal/AutoHeal.h"
#include "../../NavBot/BotUtils.h"
#include "../../NavBot/Objectives.h"
#include <array>
#include "../../AntiCheatCompatibility/AntiCheatCompatibility.h"
#include <numeric>
#include <random>
#include <unordered_map>

//#define SPLASH_DEBUG1 // trace splash visualization
//#define SPLASH_DEBUG2 // plane splash visualization
//#define SPLASH_DEBUG3 // points visualization
//#define SPLASH_DEBUG4 // test visualization
//#define SPLASH_DEBUG5 // trace/face count

#ifdef SPLASH_DEBUG5
static std::map<std::string, int> s_mTraceCount = {};
#endif
static inline Vec3 GetLastNetworkedOrigin(CBaseEntity* pEntity)
{
	if (pEntity->IsDormant())
		return pEntity->m_vecOrigin();
	if (pEntity->m_iv_vecOrigin().m_LastNetworkedValue)
		return *pEntity->m_iv_vecOrigin().m_LastNetworkedValue;
	return pEntity->m_vecOrigin();
}

static inline float GetLatency()
{
	auto pNetChan = I::EngineClient->GetNetChannelInfo();
	if (!pNetChan)
		return 0.f;

	return pNetChan->GetLatency(FLOW_OUTGOING) + pNetChan->GetTimeSinceLastReceived() + TICKS_TO_TIME(F::Backtrack.GetAnticipatedChoke());
}

static inline int GetTargetServerChoke(CBaseEntity* pEntity)
{
	if (!pEntity || !pEntity->IsPlayer() || pEntity->IsDormant() || !I::ClientState)
		return 0;

	const int iServerTick = I::ClientState->m_ClockDriftMgr.m_nServerTick;
	const float flSimTime = pEntity->m_flSimulationTime();
	if (iServerTick <= 0 || flSimTime <= 0.f)
		return 0;

	const int iDiff = iServerTick - TIME_TO_TICKS(flSimTime);
	if (iDiff <= 0 || iDiff > 24)
		return 0;

	return iDiff;
}

static inline std::vector<Target_t> GetTargets(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	std::vector<Target_t> vTargets;

	const Vec3 vLocalPos = F::Ticks.GetShootPos();
	const Vec3 vLocalAngles = I::EngineClient->GetViewAngles();

	{
		auto eGroup = EntityEnum::Invalid;
		if (Vars::Aimbot::General::Target.Value & Vars::Aimbot::General::TargetEnum::Players)
			eGroup = !SDK::FriendlyFire() || Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Team ? EntityEnum::PlayerEnemy : EntityEnum::PlayerAll;

		bool bHeal = false, bCrossbow = false;
		switch (pWeapon->GetWeaponID())
		{
		case TF_WEAPON_CROSSBOW:
			if (Vars::Aimbot::Healing::AutoArrow.Value)
				eGroup = eGroup != EntityEnum::Invalid ? EntityEnum::PlayerAll : EntityEnum::PlayerTeam;
			bHeal = bCrossbow = true;
			break;
		case TF_WEAPON_LUNCHBOX:
			if (Vars::Aimbot::Healing::AutoSandvich.Value)
				eGroup = EntityEnum::PlayerTeam;
			bHeal = true;
			break;
		}

		int iFunctionFlags = ShouldIgnoreEnum::Dormant | ShouldIgnoreEnum::Ignored;
		if (Vars::Aimbot::Projectile::Modifiers.Value & Vars::Aimbot::Projectile::ModifiersEnum::TargetDormant)
			iFunctionFlags &= ~ShouldIgnoreEnum::Dormant;

		for (auto pEntity : H::Entities.GetGroup(eGroup))
		{
			if (F::AimbotGlobal.ShouldIgnore(pEntity, pLocal, pWeapon, iFunctionFlags))
				continue;

			bool bTeam = pEntity->m_iTeamNum() == pLocal->m_iTeamNum();
			if (bTeam && bHeal)
			{
				if (pEntity->As<CTFPlayer>()->m_iHealth() >= pEntity->As<CTFPlayer>()->GetMaxHealth() || (bCrossbow && pEntity->As<CTFPlayer>()->IsUbered())
					|| Vars::Aimbot::Healing::HealPriority.Value == Vars::Aimbot::Healing::HealPriorityEnum::FriendsOnly && !H::Entities.IsFriend(pEntity->entindex()) && !H::Entities.InParty(pEntity->entindex()))
					continue;
			}

			float flFOVTo; Vec3 vPos, vAngleTo;
			if (!F::AimbotGlobal.PlayerBoneInFOV(pEntity->As<CTFPlayer>(), vLocalPos, vLocalAngles, flFOVTo, vPos, vAngleTo))
				continue;

			float flDistTo = vLocalPos.DistToSqr(vPos);
			int iPriority = F::AimbotGlobal.GetPriority(pEntity->entindex());
			if (bTeam && bHeal)
			{
				iPriority = pEntity->entindex() == F::AutoHeal.m_iTargetIdx ? std::numeric_limits<int>::max() : 0;
				switch (Vars::Aimbot::Healing::HealPriority.Value)
				{
				case Vars::Aimbot::Healing::HealPriorityEnum::PrioritizeFriends:
					if (H::Entities.IsFriend(pEntity->entindex()))
						iPriority = std::numeric_limits<int>::max();
					break;
				case Vars::Aimbot::Healing::HealPriorityEnum::PrioritizeParty:
					if (H::Entities.InParty(pEntity->entindex()))
						iPriority = std::numeric_limits<int>::max();
					break;
				case Vars::Aimbot::Healing::HealPriorityEnum::PrioritizeTeam:
					iPriority = std::numeric_limits<int>::max();
				}
			}
			vTargets.emplace_back(pEntity, TargetEnum::Player, vPos, vAngleTo, flFOVTo, flDistTo, iPriority);
		}

		if (pWeapon->GetWeaponID() == TF_WEAPON_LUNCHBOX)
			return vTargets;
	}

	{
		auto eGroup = EntityEnum::Invalid;
		if (Vars::Aimbot::General::Target.Value & Vars::Aimbot::General::TargetEnum::Building)
			eGroup = EntityEnum::BuildingEnemy;
		if (Vars::Aimbot::AutoEngie::AutoRepair.Value && pWeapon->GetWeaponID() == TF_WEAPON_SHOTGUN_BUILDING_RESCUE)
			eGroup = eGroup != EntityEnum::Invalid ? EntityEnum::BuildingAll : EntityEnum::BuildingTeam;
		for (auto pEntity : H::Entities.GetGroup(eGroup))
		{
			if (F::AimbotGlobal.ShouldIgnore(pEntity, pLocal, pWeapon))
				continue;

			bool bTeam = pEntity->m_iTeamNum() == pLocal->m_iTeamNum();
			if (bTeam && (pEntity->As<CBaseObject>()->m_iHealth() >= pEntity->As<CBaseObject>()->m_iMaxHealth() || pEntity->As<CBaseObject>()->m_bBuilding()))
				continue;

			float flFOVTo; Vec3 vPos, vAngleTo;
			if (!F::AimbotGlobal.EntityCenterInFOV(pEntity, vLocalPos, vLocalAngles, flFOVTo, vPos, vAngleTo))
				continue;

			int iPriority = 0;
			if (bTeam)
			{
				int iOwner = pEntity->As<CBaseObject>()->m_hBuilder().GetEntryIndex();
				switch (Vars::Aimbot::Healing::HealPriority.Value)
				{
				case Vars::Aimbot::Healing::HealPriorityEnum::PrioritizeFriends:
					if (iOwner == I::EngineClient->GetLocalPlayer() || H::Entities.IsFriend(iOwner))
						iPriority = std::numeric_limits<int>::max();
					break;
				case Vars::Aimbot::Healing::HealPriorityEnum::PrioritizeParty:
					if (H::Entities.InParty(iOwner))
						iPriority = std::numeric_limits<int>::max();
					break;
				case Vars::Aimbot::Healing::HealPriorityEnum::PrioritizeTeam:
					iPriority = std::numeric_limits<int>::max();
				}
			}

			float flDistTo = vLocalPos.DistToSqr(vPos);
			vTargets.emplace_back(pEntity, pEntity->IsSentrygun() ? TargetEnum::Sentry : pEntity->IsDispenser() ? TargetEnum::Dispenser : TargetEnum::Teleporter, vPos, vAngleTo, flFOVTo, flDistTo, iPriority);
		}
	}

	if (Vars::Aimbot::General::Target.Value & Vars::Aimbot::General::TargetEnum::Stickies)
	{
		bool bShouldAim = false;
		switch (pWeapon->GetWeaponID())
		{
		case TF_WEAPON_PIPEBOMBLAUNCHER:
			if (SDK::AttribHookValue(0, "stickies_detonate_stickies", pWeapon) == 1)
				bShouldAim = true;
			break;
		case TF_WEAPON_FLAREGUN:
		case TF_WEAPON_FLAREGUN_REVENGE:
			if (pWeapon->As<CTFFlareGun>()->GetFlareGunType() == FLAREGUN_SCORCHSHOT)
				bShouldAim = true;
		}

		if (bShouldAim)
		{
			for (auto pEntity : H::Entities.GetGroup(EntityEnum::WorldProjectile))
			{
				if (F::AimbotGlobal.ShouldIgnore(pEntity, pLocal, pWeapon))
					continue;

				float flFOVTo; Vec3 vPos, vAngleTo;
				if (!F::AimbotGlobal.EntityCenterInFOV(pEntity, vLocalPos, vLocalAngles, flFOVTo, vPos, vAngleTo))
					continue;

				float flDistTo = vLocalPos.DistToSqr(vPos);
				vTargets.emplace_back(pEntity, TargetEnum::Sticky, vPos, vAngleTo, flFOVTo, flDistTo);
			}
		}
	}

	if (Vars::Aimbot::General::Target.Value & Vars::Aimbot::General::TargetEnum::NPCs) // does not predict movement
	{
		for (auto pEntity : H::Entities.GetGroup(EntityEnum::WorldNPC))
		{
			if (F::AimbotGlobal.ShouldIgnore(pEntity, pLocal, pWeapon))
				continue;

			float flFOVTo; Vec3 vPos, vAngleTo;
			if (!F::AimbotGlobal.EntityCenterInFOV(pEntity, vLocalPos, vLocalAngles, flFOVTo, vPos, vAngleTo))
				continue;

			float flDistTo = vLocalPos.DistToSqr(vPos);
			vTargets.emplace_back(pEntity, TargetEnum::NPC, vPos, vAngleTo, flFOVTo, flDistTo);
		}
	}

	return vTargets;
}

static inline std::vector<Target_t> GetPlayers(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	std::vector<Target_t> vTargets;

	const Vec3 vLocalPos = F::Ticks.GetShootPos();
	const Vec3 vLocalAngles = I::EngineClient->GetViewAngles();

	{
		auto eGroupType = EntityEnum::Invalid;
		if (Vars::Aimbot::General::Target.Value & Vars::Aimbot::General::TargetEnum::Players)
			eGroupType = !SDK::FriendlyFire() || Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Team ? EntityEnum::PlayerEnemy : EntityEnum::PlayerAll;

		for (auto pEntity : H::Entities.GetGroup(eGroupType))
		{
			if (F::AimbotGlobal.ShouldIgnore(pEntity, pLocal, pWeapon))
				continue;

			float flFOVTo; Vec3 vPos, vAngleTo;
			if (!F::AimbotGlobal.PlayerBoneInFOV(pEntity->As<CTFPlayer>(), vLocalPos, vLocalAngles, flFOVTo, vPos, vAngleTo))
				continue;

			float flDistTo = vLocalPos.DistTo(vPos);
			int iPriority = F::AimbotGlobal.GetPriority(pEntity->entindex());
			vTargets.emplace_back(pEntity, TargetEnum::Player, vPos, vAngleTo, flFOVTo, flDistTo, iPriority);
		}
	}

	return vTargets;
}

float CAimbotProjectile::GetSplashRadius(CTFWeaponBase* pWeapon, CTFPlayer* pPlayer, float flScale)
{
	float flRadius = 0.f;
	switch (pWeapon->GetWeaponID())
	{
	case TF_WEAPON_ROCKETLAUNCHER:
	case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
	case TF_WEAPON_PARTICLE_CANNON:
	case TF_WEAPON_PIPEBOMBLAUNCHER:
	case TF_WEAPON_LASER_POINTER:
		flRadius = TF_ROCKET_RADIUS;
		break;
	case TF_WEAPON_FLAREGUN:
	case TF_WEAPON_FLAREGUN_REVENGE:
		if (pWeapon->As<CTFFlareGun>()->GetFlareGunType() == FLAREGUN_SCORCHSHOT)
			flRadius = TF_FLARE_DET_RADIUS;
		break;
	case TF_WEAPON_JAR:
	case TF_WEAPON_JAR_MILK:
	case TF_WEAPON_JAR_GAS:
		return JAR_EXPLODE_RADIUS * flScale;
	}
	if (!flRadius)
		return 0.f;

	flRadius = SDK::AttribHookValue(flRadius, "mult_explosion_radius", pWeapon);
	switch (pWeapon->GetWeaponID())
	{
	case TF_WEAPON_ROCKETLAUNCHER:
	case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
	case TF_WEAPON_PARTICLE_CANNON:
		if (pPlayer->InCond(TF_COND_BLASTJUMPING) && SDK::AttribHookValue(1.f, "rocketjump_attackrate_bonus", pWeapon) != 1.f)
			flRadius *= 0.8f;
	}
	return flRadius * flScale;
}

float CAimbotProjectile::GetSplashRadius(CBaseEntity* pProjectile, CTFWeaponBase* pWeapon, CTFPlayer* pPlayer, float flScale)
{
	float flRadius = 0.f;
	switch (pProjectile->GetClassID())
	{
	case ETFClassID::CTFWeaponBaseGrenadeProj:
	case ETFClassID::CTFWeaponBaseMerasmusGrenade:
	case ETFClassID::CTFProjectile_Rocket:
	case ETFClassID::CTFProjectile_SentryRocket:
	case ETFClassID::CTFProjectile_EnergyBall:
		flRadius = TF_ROCKET_RADIUS;
		break;
	case ETFClassID::CTFGrenadePipebombProjectile:
		if (pProjectile->As<CTFGrenadePipebombProjectile>()->HasStickyEffects())
			flRadius = TF_ROCKET_RADIUS;
		break;
	case ETFClassID::CTFProjectile_Flare:
		if (pWeapon && pWeapon->As<CTFFlareGun>()->GetFlareGunType() == FLAREGUN_SCORCHSHOT)
			flRadius = TF_FLARE_DET_RADIUS;
		break;
	case ETFClassID::CTFProjectile_Jar:
	case ETFClassID::CTFProjectile_JarMilk:
	case ETFClassID::CTFProjectile_JarGas:
		return JAR_EXPLODE_RADIUS * flScale;
	}
	if (pPlayer && pWeapon)
	{
		flRadius = SDK::AttribHookValue(flRadius, "mult_explosion_radius", pWeapon);
		switch (pProjectile->GetClassID())
		{
		case ETFClassID::CTFProjectile_Rocket:
		case ETFClassID::CTFProjectile_SentryRocket:
			if (pPlayer->InCond(TF_COND_BLASTJUMPING) && SDK::AttribHookValue(1.f, "rocketjump_attackrate_bonus", pWeapon) != 1.f)
				flRadius *= 0.8f;
		}
	}
	return flRadius * flScale;
}

static inline int ArmTicks(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	if (!(Vars::Aimbot::Projectile::Modifiers.Value & Vars::Aimbot::Projectile::ModifiersEnum::UseArmTime) || pWeapon->GetWeaponID() != TF_WEAPON_PIPEBOMBLAUNCHER)
		return 0;

	static auto tf_grenadelauncher_livetime = H::ConVars.FindVar("tf_grenadelauncher_livetime");
	float flLiveTime = SDK::AttribHookValue(tf_grenadelauncher_livetime->GetFloat(), "sticky_arm_time", pWeapon);
	if (auto pRules = I::TFGameRules(); pRules && pRules->m_bPowerupMode())
	{
		if (pLocal->InCond(TF_COND_RUNE_HASTE))
			flLiveTime *= 0.5f;
		else if (pLocal->InCond(TF_COND_RUNE_KING) || pLocal->InCond(TF_COND_KING_BUFFED))
			flLiveTime *= 0.75f;
	}

	return int(flLiveTime / TICK_INTERVAL) + 1;
}

static inline bool ShouldLob(Info_t& tInfo)
{
	return tInfo.m_flGravity && Vars::Aimbot::Projectile::Modifiers.Value & Vars::Aimbot::Projectile::ModifiersEnum::LobAngles;
}

static inline bool ShouldLob(MoveStorage& tMoveStorage, Info_t& tInfo)
{
	return tInfo.m_bIgnoreTiming && (tMoveStorage.m_bFailed || tMoveStorage.m_pPlayer->IsOnGround());
}

static inline bool AirSplash(CTFWeaponBase* pWeapon, Info_t& tInfo)
{
	if (!(Vars::Aimbot::Projectile::Modifiers.Value & Vars::Aimbot::Projectile::ModifiersEnum::AirSplash) || tInfo.m_pProjectile)
		return false;

	switch (pWeapon->GetWeaponID())
	{
	case TF_WEAPON_PIPEBOMBLAUNCHER:
		return true;
	case TF_WEAPON_FLAREGUN:
		return pWeapon->As<CTFFlareGun>()->GetFlareGunType() == FLAREGUN_DETONATE;
	}

	return false;
}

static inline int GetHitboxPriority(int nHitbox, Target_t& tTarget, Info_t& tInfo, CBaseEntity* pProjectile = nullptr)
{
	if (!F::AimbotGlobal.IsHitboxValid(nHitbox, Vars::Aimbot::Projectile::Hitboxes.Value))
		return -1;

	int iHeadPriority = 0;
	int iBodyPriority = 1;
	int iFeetPriority = 2;

	bool bHeadshot = Vars::Aimbot::Projectile::Hitboxes.Value & Vars::Aimbot::Projectile::HitboxesEnum::Head
		&& tTarget.m_iTargetType == TargetEnum::Player;
	if (bHeadshot)
	{
		if (!pProjectile)
			bHeadshot = tInfo.m_pWeapon->GetWeaponID() == TF_WEAPON_COMPOUND_BOW;
		else
			bHeadshot = pProjectile->GetClassID() == ETFClassID::CTFProjectile_Arrow && pProjectile->As<CTFProjectile_Arrow>()->CanHeadshot();

		if (Vars::Aimbot::Projectile::Hitboxes.Value & Vars::Aimbot::Projectile::HitboxesEnum::BodyaimIfLethal
			&& bHeadshot && !pProjectile && tInfo.m_pWeapon->m_hOwner().GetEntryIndex() == I::EngineClient->GetLocalPlayer())
		{
			auto pBow = tInfo.m_pWeapon->As<CTFPipebombLauncher>();
			const float flChargeBegin = pBow->m_flChargeBeginTime();
			const float flCharge = flChargeBegin > 0.f ? std::min(I::GlobalVars->curtime - flChargeBegin, 1.f) : 0.f;
			const float flChargeMax = pBow->GetChargeMaxTime();
			const float flScale = flChargeMax > 0.f ? std::clamp(flCharge / flChargeMax, 0.f, 1.f) : (flCharge > 0.f ? 1.f : 0.f);
			float flDamage = Math::RemapVal(flScale, 0.f, 1.f, 50.f, 120.f);
			if (tInfo.m_pLocal->IsMiniCritBoosted())
				flDamage *= 1.36f;
			if (flDamage >= tTarget.m_pEntity->As<CTFPlayer>()->m_iHealth())
				bHeadshot = false;

			if (tInfo.m_pLocal->IsCritBoosted())
				bHeadshot = false;
		}
	}
	if (bHeadshot)
		tTarget.m_nAimedHitbox = HITBOX_HEAD;

	if (Vars::Aimbot::Projectile::Hitboxes.Value & Vars::Aimbot::Projectile::HitboxesEnum::Auto)
	{
		bool bLower = Vars::Aimbot::Projectile::Hitboxes.Value & Vars::Aimbot::Projectile::HitboxesEnum::PrioritizeFeet
			&& tTarget.m_iTargetType == TargetEnum::Player && tTarget.m_pEntity->As<CTFPlayer>()->IsOnGround();

		iHeadPriority = bHeadshot ? 0 : 2;
		iBodyPriority = bHeadshot ? -1 : bLower ? 1 : 0;
		iFeetPriority = bHeadshot ? -1 : bLower ? 0 : 1;
	}

	switch (nHitbox)
	{
	case BOUNDS_HEAD: return iHeadPriority;
	case BOUNDS_BODY: return iBodyPriority;
	case BOUNDS_FEET: return iFeetPriority;
	}

	return -1;
};

static TickRecord* GetCurrentRecord(CBaseEntity* pEntity, TickRecord& tRecord)
{
	if (!pEntity || !pEntity->IsPlayer())
		return nullptr;

	auto pPlayer = pEntity->As<CTFPlayer>();
	const float flSimTime = pPlayer->m_flSimulationTime();
	if (auto* pLatest = F::Backtrack.GetLatestRecord(pEntity); pLatest && pLatest->m_flSimTime == flSimTime)
		return pLatest;

	const Vec3 vOldAbsOrigin = pPlayer->GetAbsOrigin();
	const Vec3 vOldAbsAngles = pPlayer->GetAbsAngles();
	const bool bOldSettingUpBones = F::Backtrack.IsSettingUpBones();
	pPlayer->SetAbsOrigin(pPlayer->m_vecOrigin());
	pPlayer->SetAbsAngles(pPlayer->m_angRotation());
	pPlayer->InvalidateBoneCache();

	F::Backtrack.SetSettingUpBones(true);
	const bool bSetup = pPlayer->SetupAimBones(tRecord.m_aBones, MAXSTUDIOBONES, BONE_USED_BY_HITBOX, flSimTime);
	F::Backtrack.SetSettingUpBones(bOldSettingUpBones);

	pPlayer->SetAbsOrigin(vOldAbsOrigin);
	pPlayer->SetAbsAngles(vOldAbsAngles);
	pPlayer->InvalidateBoneCache();
	if (!bSetup)
		return nullptr;

	tRecord.m_flSimTime = flSimTime;
	tRecord.m_vOrigin = pPlayer->m_vecOrigin();
	tRecord.m_vMins = pPlayer->m_vecMins();
	tRecord.m_vMaxs = pPlayer->m_vecMaxs();
	tRecord.m_flModelScale = pPlayer->m_flModelScale();
	return &tRecord;
}

static bool GetHeadOffset(CBaseEntity* pEntity, const TickRecord* pRecord, Vec3& vOffset)
{
	if (!pEntity || !pEntity->IsPlayer() || !pRecord
		|| !std::isfinite(pRecord->m_flModelScale) || pRecord->m_flModelScale <= 0.f)
		return false;

	auto pSet = pEntity->As<CBaseAnimating>()->GetAimHitboxSet();
	if (!pSet || pSet->numhitboxes <= 0)
		return false;

	for (int i = 0; i < pSet->numhitboxes; i++)
	{
		auto pBox = pSet->pHitbox(i);
		if (!pBox || pBox->group != HITGROUP_HEAD || pBox->bone < 0 || pBox->bone >= MAXSTUDIOBONES)
			continue;

		Vec3 vCenter;
		Math::VectorTransform((pBox->bbmin + pBox->bbmax) * 0.5f, pRecord->m_aBones[pBox->bone], vCenter);
		vOffset = vCenter - pRecord->m_vOrigin;
		return std::isfinite(vOffset.x) && std::isfinite(vOffset.y) && std::isfinite(vOffset.z);
	}

	return false;
}

static bool IsHeadshotHitbox(CBaseEntity* pEntity, const TickRecord* pRecord, const Vec3& vRecordOffset, const Vec3& vStart, const Vec3& vEnd, const Vec3& vLaunchForward)
{
	if (!pEntity || !pRecord
		|| !std::isfinite(pRecord->m_flModelScale) || pRecord->m_flModelScale <= 0.f)
		return false;

	auto pSet = pEntity->As<CBaseAnimating>()->GetAimHitboxSet();
	if (!pSet || pSet->numhitboxes <= 0)
		return false;

	const Vec3 vOrigin = vStart + vRecordOffset;
	const Vec3 vDirection = vEnd - vStart;
	const float flLength = vDirection.Length();
	if (!std::isfinite(flLength) || flLength <= 0.000001f)
		return false;

	float flClosest = std::numeric_limits<float>::max();
	const mstudiobbox_t* pClosest = nullptr;
	for (int i = 0; i < pSet->numhitboxes; i++)
	{
		auto pBox = pSet->pHitbox(i);
		if (!pBox || pBox->bone < 0 || pBox->bone >= MAXSTUDIOBONES)
			continue;

		float flDist = 0.f;
		if (!Math::RayToOBB(vOrigin, vDirection, pBox->bbmin, pBox->bbmax, pRecord->m_aBones[pBox->bone], pRecord->m_flModelScale, &flDist)
			|| flDist > flLength + 0.001f || flDist >= flClosest)
			continue;

		flClosest = flDist;
		pClosest = pBox;
	}

	if (!pClosest)
	{
		const Vec3 vFallbackStart = vOrigin + vLaunchForward * 16.f;
		matrix3x4 mBox;
		for (int i = 0; i < pSet->numhitboxes; i++)
		{
			auto pBox = pSet->pHitbox(i);
			if (!pBox || pBox->bone < 0 || pBox->bone >= MAXSTUDIOBONES)
				continue;

			const auto& mBone = pRecord->m_aBones[pBox->bone];
			const Vec3 vBone = { mBone[0][3], mBone[1][3], mBone[2][3] };
			const Vec3 vTrace = vBone - vFallbackStart;
			const float flTraceLength = vTrace.Length();
			if (!std::isfinite(flTraceLength) || flTraceLength <= 0.000001f)
				continue;

			float flDist = flTraceLength;
			Math::MatrixInitialize(mBox, vBone);
			Math::RayToOBB(vFallbackStart, vTrace, pBox->bbmin, pBox->bbmax, mBox, 1.f, &flDist);
			if (flDist > flTraceLength + 0.001f || flDist >= flClosest)
				continue;

			flClosest = flDist;
			pClosest = pBox;
		}
	}

	return pClosest && pClosest->group == HITGROUP_HEAD;
}

Directs_t CAimbotProjectile::GetDirects()
{
	Directs_t mDirects = {};

	if (Vars::Aimbot::Projectile::SplashPrediction.Value == Vars::Aimbot::Projectile::SplashPredictionEnum::Only && m_tInfo.m_flRadius)
		return mDirects;

	auto& tTarget = *m_tInfo.m_pTarget;
	uint8_t iFlags = PointFlagsEnum::Regular;
	if (ShouldLob(m_tInfo) && ShouldLob(m_tMoveStorage, m_tInfo))
		iFlags |= PointFlagsEnum::Lob;

	m_vHeadOffset = {};
	const Vec3 vMins = tTarget.m_pEntity->m_vecMins(), vMaxs = tTarget.m_pEntity->m_vecMaxs();
	for (int i = 0; i < 3; i++)
	{
		int iPriority = GetHitboxPriority(i, tTarget, m_tInfo, m_tInfo.m_pProjectile);
		if (iPriority == -1)
			continue;

		switch (i)
		{
		case BOUNDS_HEAD:
			if (tTarget.m_nAimedHitbox == HITBOX_HEAD)
			{
				auto pRecord = GetCurrentRecord(tTarget.m_pEntity, m_tCurrentRecord);
				if (!pRecord)
					break;

				Vec3 vOff;
				if (!GetHeadOffset(tTarget.m_pEntity, pRecord, vOff))
					break;

				float flLow = 0.f;
				Vec3 vDelta = tTarget.m_vPos + m_tInfo.m_vTargetEye - m_tInfo.m_vLocalEye;
				if (vDelta.z > 0)
				{
					float flXY = vDelta.Length2D();
					if (flXY)
						flLow = Math::RemapVal(vDelta.z / flXY, 0.f, 0.5f, 0.f, 1.f);
					else
						flLow = 1.f;
				}

				const bool bDefaultHuntsman = Vars::Aimbot::Projectile::HuntsmanLerp.Value == 0.f
					&& Vars::Aimbot::Projectile::HuntsmanLerpLow.Value == 0.f
					&& Vars::Aimbot::Projectile::HuntsmanAdd.Value == 0.f
					&& Vars::Aimbot::Projectile::HuntsmanAddLow.Value == 0.f
					&& Vars::Aimbot::Projectile::HuntsmanClamp.Value == 0.f;
				if (bDefaultHuntsman)
				{
					if (flLow > 0.f)
					{
						vOff.z += 2.f * flLow;
						vOff.z = std::min(vOff.z + (vMaxs.z - vOff.z) * (0.25f * flLow), vMaxs.z - 2.f);
					}
				}
				else
				{
					float flLerp = (Vars::Aimbot::Projectile::HuntsmanLerp.Value + (Vars::Aimbot::Projectile::HuntsmanLerpLow.Value - Vars::Aimbot::Projectile::HuntsmanLerp.Value) * flLow) / 100.f;
					float flAdd = Vars::Aimbot::Projectile::HuntsmanAdd.Value + (Vars::Aimbot::Projectile::HuntsmanAddLow.Value - Vars::Aimbot::Projectile::HuntsmanAdd.Value) * flLow;
					vOff.z += flAdd;
					vOff.z = vOff.z + (vMaxs.z - vOff.z) * flLerp;

					if (Vars::Aimbot::Projectile::HuntsmanClamp.Value > 0.f)
					{
						const float flClamp = Vars::Aimbot::Projectile::HuntsmanClamp.Value;
						vOff.x = std::clamp(vOff.x, vMins.x + flClamp, vMaxs.x - flClamp);
						vOff.y = std::clamp(vOff.y, vMins.y + flClamp, vMaxs.y - flClamp);
						vOff.z = std::clamp(vOff.z, vMins.z + flClamp, vMaxs.z - flClamp);
					}
				}
				m_vHeadOffset = vOff;
				tTarget.m_pRecord = pRecord;
				mDirects[iPriority] = { vOff, iFlags, true };
			}
			else
				mDirects[iPriority] = { Vec3(0, 0, vMaxs.z - Vars::Aimbot::Projectile::VerticalShift.Value), iFlags, false };
			break;
		case BOUNDS_BODY:
			mDirects[iPriority] = { Vec3(0, 0, (vMaxs.z - vMins.z) / 2), iFlags, false };
			break;
		case BOUNDS_FEET:
			mDirects[iPriority] = { Vec3(0, 0, vMins.z + Vars::Aimbot::Projectile::VerticalShift.Value), iFlags, false };
			break;
		}
	}

	return mDirects;
}

Splashes_t CAimbotProjectile::GetSplashes()
{
	Splashes_t vSplashes = {};

	if (Vars::Aimbot::Projectile::SplashPrediction.Value == Vars::Aimbot::Projectile::SplashPredictionEnum::Off || !m_tInfo.m_flRadius)
		return vSplashes;

	vSplashes.push_back(PointFlagsEnum::Regular);
	if (ShouldLob(m_tInfo) && ShouldLob(m_tMoveStorage, m_tInfo))
		vSplashes.push_back(PointFlagsEnum::Lob);

	return vSplashes;
}

static inline std::vector<Vec3> ComputePoints(float flRadius, int iSamples)
{
	std::vector<Vec3> vPoints = { { Vec3(0.f, 0.f, -1.f) * flRadius } };
	if (iSamples <= 0)
		return vPoints;

	vPoints.reserve(iSamples + 1);

	float flRotateX = Vars::Aimbot::Projectile::SplashRotateX.Value < 0.f ? SDK::StdRandomFloat(0.f, 360.f) : Vars::Aimbot::Projectile::SplashRotateX.Value;
	float flRotateY = Vars::Aimbot::Projectile::SplashRotateY.Value < 0.f ? SDK::StdRandomFloat(0.f, 360.f) : Vars::Aimbot::Projectile::SplashRotateY.Value;

	float a = Math::PI * (3.f - sqrtf(5.f));
	for (int n = 0; n < iSamples; n++)
	{
		float t = a * n;
		float y = iSamples == 1 ? 0.f : 1 - (n / (iSamples - 1.f)) * 2;
		float r = sqrtf(std::max(0.f, 1.f - y * y));
		float x = cosf(t) * r;
		float z = sinf(t) * r;

		Vec3 vPoint = Vec3(x, y, z) * flRadius;
		vPoint = Math::RotatePoint(vPoint, {}, { flRotateX, flRotateY });

		vPoints.push_back(vPoint);
	}

	return vPoints;
};

#if defined(SPLASH_DEBUG1) || defined(SPLASH_DEBUG2)
static inline void DrawTrace(bool bSuccess, Color_t tColor, CGameTrace& trace)
{
	Vec3 vMins = -Vec3::Get(bSuccess ? 1.f : 0.5f), vMaxs = Vec3::Get(bSuccess ? 1.f : 0.5f);
	Vec3 vAngles = Math::VectorAngles(trace.plane.normal);
	G::BoxStorage.emplace_back(trace.endpos, vMins, vMaxs, vAngles, I::GlobalVars->curtime + 60.f, tColor.Alpha(tColor.a / (bSuccess ? 1 : 10)), Color_t(0, 0, 0, 0));
	G::LineStorage.emplace_back(std::pair<Vec3, Vec3>(trace.startpos, trace.endpos), I::GlobalVars->curtime + 60.f, tColor.Alpha(tColor.a / (bSuccess ? 1 : 10)));
};
#endif

struct SplashRandom_t
{
	std::default_random_engine m_tEngine;

	int Int(int iMin, int iMax) { return std::uniform_int_distribution<int>(iMin, iMax)(m_tEngine); }
	float Float(float flMin = 0.f, float flMax = 1.f) { return std::uniform_real_distribution<float>(flMin, flMax)(m_tEngine); }
	bool Bool() { return Int(0, 1); }
};

struct SplashTrace_t
{
	Setup_t m_tSetup = {};
	CBaseEntity* m_pEntity = nullptr;
};

struct FacePlan_t
{
	int m_iOffset = 0;
	std::vector<int> m_vSamples = {};
};

template <typename FCheckTrace, typename FCheckAir>
static inline void HandleTrace(const Vec3& vPoint, std::vector<SplashTrace_t>& vPoints, const Vec3& vTargetEye, const Info_t& tInfo, FCheckTrace&& fCheckPointTrace, FCheckAir&& fCheckPointAir, CGameTrace& trace, ITraceFilter& filter)
{
	SDK::TraceHull(vTargetEye, vPoint, -tInfo.m_vHull, tInfo.m_vHull, MASK_SOLID, &filter, &trace);
#ifdef SPLASH_DEBUG5
	s_mTraceCount[__FUNCTION__": splash out"]++;
#endif

	if (fCheckPointAir())
		return;

	if (fCheckPointTrace())
#ifndef SPLASH_DEBUG1
		vPoints.push_back({ { trace.endpos }, trace.m_pEnt });
#else
	{
		vPoints.push_back({ { trace.endpos }, trace.m_pEnt });
		DrawTrace(true, Vars::Colors::IndicatorGood.Value, trace);
	}
	else
		DrawTrace(false, Vars::Colors::IndicatorGood.Value, trace);
#endif

	if ((tInfo.m_vLocalEye - vTargetEye).Dot(vTargetEye - vPoint) > 0.f)
		return;

	SDK::Trace(vPoint, vTargetEye, MASK_SHOT, &filter, &trace);
#ifdef SPLASH_DEBUG5
	s_mTraceCount[__FUNCTION__": splash in check"]++;
#endif
#ifdef SPLASH_DEBUG1
	DrawTrace(!trace.DidHit(), Vars::Colors::IndicatorMid.Value, trace);
#endif
	if (trace.DidHit())
		return;

	SDK::TraceHull(vPoint, vTargetEye, -tInfo.m_vHull, tInfo.m_vHull, MASK_SOLID, &filter, &trace);
#ifdef SPLASH_DEBUG5
	s_mTraceCount[__FUNCTION__": splash in"]++;
#endif

	if (fCheckPointTrace())
#ifndef SPLASH_DEBUG1
		vPoints.push_back({ { trace.endpos }, trace.m_pEnt });
#else
	{
		vPoints.push_back({ { trace.endpos }, trace.m_pEnt });
		DrawTrace(true, Vars::Colors::IndicatorBad.Value, trace);
	}
	else
		DrawTrace(false, Vars::Colors::IndicatorBad.Value, trace);
#endif
}

static inline void PlanFace(const Face_t& tFace, FacePlan_t& tPlan, float flDensity, float flRadius, float flCutoff, float& flTotal)
{
	const float flRadius2Sqr = powf(flRadius, 2) * 4;
	const int n = int(tFace.m_vVertices.size());

	tPlan.m_iOffset = 0;
	tPlan.m_vSamples.clear();
	for (int i = 0, o = tPlan.m_iOffset; ++i < n - 1;)
	{
		const Vec3& vVertex1 = tFace.m_vVertices[o], &vVertex2 = tFace.m_vVertices[(o + i) % n], &vVertex3 = tFace.m_vVertices[(o + i + 1) % n];
		const float flArea = (vVertex2 - vVertex1).Cross(vVertex3 - vVertex1).Length() / 2;
		const float flSamples = flDensity * flArea / flRadius2Sqr;
		tPlan.m_vSamples.push_back(std::max(1, flSamples > flCutoff ? int(ceilf(flSamples)) : int(fmodf(flTotal += flSamples, flCutoff) < flSamples)));
	}
}

static constexpr float s_flSplashNearPush = 1.f;
static constexpr float s_flSplashFarPush = 1.f + DIST_EPSILON;

struct SplashBrushPlane_t
{
	Vec3 m_vNormal = {};
	float m_flDistance = 0.f;
};

struct SplashBrush_t
{
	int m_iIndex = -1;
	int m_iContents = 0;
	std::vector<SplashBrushPlane_t> m_vPlanes = {};
};

struct SplashSeamCandidate_t
{
	Setup_t m_tSetup = {};
	float m_flDistance = 0.f;
	bool m_bBlocked = false;
};

struct SplashSeamCell_t
{
	int x = 0, y = 0, z = 0;
	bool operator==(const SplashSeamCell_t& tOther) const
	{
		return x == tOther.x && y == tOther.y && z == tOther.z;
	}
};

struct SplashSeamCellHash_t
{
	size_t operator()(const SplashSeamCell_t& tCell) const
	{
		size_t uHash = std::hash<int>{}(tCell.x);
		uHash ^= std::hash<int>{}(tCell.y) + 0x9E3779B9u + (uHash << 6) + (uHash >> 2);
		uHash ^= std::hash<int>{}(tCell.z) + 0x9E3779B9u + (uHash << 6) + (uHash >> 2);
		return uHash;
	}
};

class CTraceFilterWorldOnly : public ITraceFilter
{
public:
	bool ShouldHitEntity(IHandleEntity*, int) override { return true; }
	TraceType_t GetTraceType() const override { return TRACE_WORLD_ONLY; }
};

class CTraceFilterRadiusDamage : public ITraceFilter
{
public:
	CTraceFilterRadiusDamage(const IHandleEntity* pPassEntity, int iTeam)
		: m_pPassEntity(pPassEntity), m_iTeam(iTeam)
	{
	}

	void SetPassEntity(const IHandleEntity* pPassEntity)
	{
		m_pSkipEntity = pPassEntity;
	}

	bool ShouldHitEntity(IHandleEntity* pHandleEntity, int nContentsMask) override
	{
		if (!pHandleEntity)
			return false;

		auto pEntity = reinterpret_cast<IClientUnknown*>(pHandleEntity)->GetBaseEntity();
		if (pEntity && (pEntity->IsPlayer() || (pEntity->IsCombatItem() && pEntity->m_iTeamNum() == m_iTeam)))
			return false;

		if (!StandardFilterRules(pEntity, nContentsMask))
			return false;
		if (!PassEntityFilter(pHandleEntity, m_pPassEntity) || !PassEntityFilter(pHandleEntity, m_pSkipEntity))
			return false;
		if (!pEntity)
			return false;
		if (!pEntity->ShouldCollide(COLLISION_GROUP_PROJECTILE, nContentsMask))
			return false;
		if (auto pGameRules = I::TFGameRules(); pGameRules && !pGameRules->ShouldCollide(COLLISION_GROUP_PROJECTILE, pEntity->m_CollisionGroup()))
			return false;

		return true;
	}

	TraceType_t GetTraceType() const override
	{
		return TRACE_EVERYTHING;
	}

private:
	static bool StandardFilterRules(CBaseEntity* pEntity, int nContentsMask)
	{
		if (!pEntity)
			return true;

		const int nSolid = pEntity->m_nSolidType();
		const model_t* pModel = pEntity->GetModel();
		if ((!I::ModelInfoClient || I::ModelInfoClient->GetModelType(pModel) != mod_brush || (nSolid != SOLID_BSP && nSolid != SOLID_VPHYSICS))
			&& !(nContentsMask & CONTENTS_MONSTER))
			return false;

		if (!(nContentsMask & CONTENTS_WINDOW) && pEntity->IsTransparent())
			return false;
		if (!(nContentsMask & CONTENTS_MOVEABLE) && pEntity->movetype() == MOVETYPE_PUSH)
			return false;

		return true;
	}

	static bool PassEntityFilter(const IHandleEntity* pTouch, const IHandleEntity* pPass)
	{
		if (!pPass)
			return true;
		if (pTouch == pPass)
			return false;

		auto pTouchEntity = reinterpret_cast<IClientUnknown*>(const_cast<IHandleEntity*>(pTouch))->GetBaseEntity();
		auto pPassEntity = reinterpret_cast<IClientUnknown*>(const_cast<IHandleEntity*>(pPass))->GetBaseEntity();
		if (!pTouchEntity || !pPassEntity)
			return true;
		if (pTouchEntity->GetOwnerEntity() == pPassEntity)
			return false;
		if (pPassEntity->GetOwnerEntity() == pTouchEntity)
			return false;
		return true;
	}

	const IHandleEntity* m_pPassEntity = nullptr;
	const IHandleEntity* m_pSkipEntity = nullptr;
	int m_iTeam = TEAM_UNASSIGNED;
};

static int ClipSplashPolygon(const std::vector<Vec3>& vPolygon, std::vector<Vec3>& vOut, const Vec3& vNormal, float flDistance)
{
	vOut.clear();
	vOut.reserve(vPolygon.size() + 1);
	const int iCount = int(vPolygon.size());
	for (int i = 0; i < iCount; i++)
	{
		const Vec3& vA = vPolygon[(i + iCount - 1) % iCount];
		const Vec3& vB = vPolygon[i];
		const float flA = vNormal.Dot(vA) - flDistance;
		const float flB = vNormal.Dot(vB) - flDistance;
		if ((flA < 0.f && flB > 0.f) || (flA > 0.f && flB < 0.f))
			vOut.push_back(vA + (vB - vA) * (flA / (flA - flB)));
		if (flB <= 0.f)
			vOut.push_back(vB);
	}
	return int(vOut.size());
}

static Vec3 NearestSplashPolygon(const Vec3& vPoint, const Vec3* pVertices, int iCount, const Vec3& vNormal)
{
	const Vec3 vProjected = vPoint - vNormal * (vPoint - pVertices[0]).Dot(vNormal);
	Vec3 vNearest = vProjected;
	float flDistance = FLT_MAX, flSign = 0.f;
	bool bInside = true;
	for (int i = 0; i < iCount; i++)
	{
		const Vec3& vA = pVertices[i];
		const Vec3& vB = pVertices[(i + 1) % iCount];
		const float flSide = (vB - vA).Cross(vProjected - vA).Dot(vNormal);
		if (flSide != 0.f)
		{
			bInside &= flSign == 0.f || flSide * flSign > 0.f;
			flSign = flSide;
		}

		const Vec3 vEdge = vB - vA;
		const float flLengthSqr = vEdge.LengthSqr();
		const float flAlong = flLengthSqr > 0.f ? std::clamp((vProjected - vA).Dot(vEdge) / flLengthSqr, 0.f, 1.f) : 0.f;
		const Vec3 vClosest = vA + vEdge * flAlong;
		const float flGap = vClosest.DistToSqr(vProjected);
		if (flGap < flDistance)
		{
			vNearest = vClosest;
			flDistance = flGap;
		}
	}
	return bInside ? vProjected : vNearest;
}

static bool SplashWorldSolidAt(const Vec3& vPoint, int nMask)
{
	CTraceFilterWorldOnly filter;
	CGameTrace trace = {};
	SDK::Trace(vPoint, vPoint + Vec3(0.f, 0.f, DIST_EPSILON), nMask, &filter, &trace);
	return trace.startsolid;
}

static void AddBrushSeamSplashPoints(const Info_t& tInfo, const Vec3& vOrigin, std::vector<Setup_t>& vOut)
{
	constexpr size_t MAX_SEAM_BRUSHES = 128;
	constexpr size_t MAX_SEAM_FACES = 1024;
	constexpr size_t MAX_SEAM_FACE_PAIRS = 16384;
	constexpr size_t MAX_SEAM_PLANE_TESTS = 65536;
	constexpr size_t MAX_SEAM_CLIP_TESTS = 262144;
	constexpr size_t MAX_SEAM_COVERAGE_TESTS = 1048576;
	constexpr size_t MAX_SEAM_RAW_CANDIDATES = 1024;
	constexpr size_t MAX_SEAM_POINTS = 128;
	constexpr int MAX_SEAM_BRUSH_SIDES = 1024;

	if (!tInfo.m_pTarget || !tInfo.m_pTarget->m_pEntity || tInfo.m_flGravity != 0.f || F::ProjSim.m_bPhysics || F::ProjSim.m_bVPhysics
		|| !tInfo.m_vProjectileHull.IsZero() || tInfo.m_flVelocity <= 0.f || !I::BSPData || I::BSPData->numbrushes <= 0)
		return;

	const int nRadiusMask = MASK_SHOT & ~CONTENTS_HITBOX;
	const float flRadiusSqr = tInfo.m_flRadius * tInfo.m_flRadius;
	if (flRadiusSqr <= 0.f)
		return;

	auto pTarget = tInfo.m_pTarget->m_pEntity;
	const Vec3 vTargetMins = vOrigin + pTarget->m_vecMins();
	const Vec3 vTargetMaxs = vOrigin + pTarget->m_vecMaxs();
	const Vec3 vTargetCenter = (vTargetMins + vTargetMaxs) / 2.f;
	const float flReach = tInfo.m_flRadius + s_flSplashFarPush;
	const Vec3 vExtent = Vec3::Get(flReach);
	const Vec3 vQueryMins = vTargetMins - vExtent;
	const Vec3 vQueryMaxs = vTargetMaxs + vExtent;

	std::vector<int> vBrushIds;
	std::vector<BrushFace_t> vFaces;
	if (!F::World.GetBrushFacesInAABB(vQueryMins, vQueryMaxs, MASK_SOLID | nRadiusMask, vBrushIds, vFaces)
		|| vBrushIds.empty() || vFaces.empty() || vBrushIds.size() > MAX_SEAM_BRUSHES || vFaces.size() > MAX_SEAM_FACES)
		return;

	const auto pBrushArray = I::BSPData->map_brushes.Base();
	const auto pSideArray = I::BSPData->map_brushsides.Base();
	const auto pSurfaceArray = I::BSPData->map_surfaces.Base();
	const int iSurfaceCount = I::BSPData->map_surfaces.Count();
	if (!pBrushArray || I::BSPData->map_brushes.Count() != I::BSPData->numbrushes
		|| (I::BSPData->numbrushsides > 0 && (!pSideArray || I::BSPData->map_brushsides.Count() != I::BSPData->numbrushsides)))
		return;

	std::vector<SplashBrush_t> vBrushes;
	vBrushes.reserve(vBrushIds.size());
	std::vector<Vector4D> vPlaneStorage(MAX_SEAM_BRUSH_SIDES);
	CUtlVector<Vector4D> vPlanes(vPlaneStorage.data(), static_cast<int>(vPlaneStorage.size()));
	for (const int iBrush : vBrushIds)
	{
		if (iBrush < 0 || iBrush >= I::BSPData->numbrushes)
			return;

		auto pBspBrush = &pBrushArray[iBrush];
		SplashBrush_t tBrush = {};
		tBrush.m_iIndex = iBrush;
		tBrush.m_iContents = pBspBrush->contents;
		if (pBspBrush->IsBox())
		{
			vPlanes.RemoveAll();
			int nContents = 0;
			if (!I::EngineTrace->GetBrushInfo(iBrush, &vPlanes, &nContents) || vPlanes.Count() != 6 || nContents != pBspBrush->contents)
				return;
			tBrush.m_iContents = nContents;
			tBrush.m_vPlanes.reserve(vPlanes.Count());
			for (int j = 0; j < vPlanes.Count(); j++)
			{
				const auto& tPlane = vPlanes[j];
				tBrush.m_vPlanes.push_back({ { tPlane.x, tPlane.y, tPlane.z }, tPlane.w });
			}
		}
		else
		{
			const int iFirstSide = pBspBrush->firstbrushside;
			const int iSideCount = pBspBrush->numsides;
			if (!pSideArray || I::BSPData->map_brushsides.Count() != I::BSPData->numbrushsides
				|| iSideCount < 4 || iSideCount > MAX_SEAM_BRUSH_SIDES || iFirstSide < 0 || iFirstSide >= I::BSPData->numbrushsides
				|| iSideCount > I::BSPData->numbrushsides - iFirstSide)
				return;

			tBrush.m_vPlanes.reserve(iSideCount);
			for (int iSide = 0; iSide < iSideCount; iSide++)
			{
				const auto& tSide = pSideArray[iFirstSide + iSide];
				if (tSide.bBevel)
					continue;
				if (!tSide.plane)
					return;
				if (tSide.surfaceIndex != 0xFFFF && (!pSurfaceArray || tSide.surfaceIndex >= iSurfaceCount))
					return;
				const auto& tPlane = *tSide.plane;
				tBrush.m_vPlanes.push_back({ tPlane.normal, tPlane.dist });
			}
		}
		if (tBrush.m_vPlanes.size() < 4)
			return;
		vBrushes.push_back(std::move(tBrush));
	}
	if (vBrushes.empty() || vBrushes.size() != vBrushIds.size())
		return;

	std::vector<SplashSeamCandidate_t> vCandidates;
	vCandidates.reserve(std::min(vFaces.size(), MAX_SEAM_RAW_CANDIDATES));
	const auto fCandidateLess = [](const SplashSeamCandidate_t& a, const SplashSeamCandidate_t& b)
	{
		if (a.m_bBlocked != b.m_bBlocked)
			return !a.m_bBlocked;
		if (a.m_flDistance != b.m_flDistance)
			return a.m_flDistance < b.m_flDistance;

		const auto& vA = a.m_tSetup.m_vPoint;
		const auto& vB = b.m_tSetup.m_vPoint;
		if (vA.x != vB.x) return vA.x < vB.x;
		if (vA.y != vB.y) return vA.y < vB.y;
		if (vA.z != vB.z) return vA.z < vB.z;

		const auto& nA = a.m_tSetup.m_vSeamNormal;
		const auto& nB = b.m_tSetup.m_vSeamNormal;
		if (nA.x != nB.x) return nA.x < nB.x;
		if (nA.y != nB.y) return nA.y < nB.y;
		return nA.z < nB.z;
	};
	bool bCandidateOverflow = false;
	const auto fInsert = [&](const Vec3& vPoint, const Vec3& vNormal, float flDistance, bool bBlocked)
	{
		if (vCandidates.size() >= MAX_SEAM_RAW_CANDIDATES)
		{
			bCandidateOverflow = true;
			return;
		}
		SplashSeamCandidate_t tCandidate = {};
		tCandidate.m_tSetup.m_vPoint = vPoint;
		tCandidate.m_tSetup.m_iType = PointTypeEnum::Geometry;
		tCandidate.m_tSetup.m_bSeam = true;
		tCandidate.m_tSetup.m_bSeamBlocked = bBlocked;
		tCandidate.m_tSetup.m_vSeamNormal = vNormal;
		tCandidate.m_flDistance = flDistance;
		tCandidate.m_bBlocked = bBlocked;
		vCandidates.push_back(tCandidate);
	};

	size_t iCoverageTests = 0;
	bool bCoverageOverflow = false;
	const auto fCovered = [&](const Vec3& vPoint, int iOwner)
	{
		for (const auto& tBrush : vBrushes)
		{
				if (tBrush.m_iIndex == iOwner || !(tBrush.m_iContents & nRadiusMask))
				continue;
			bool bInside = true;
			for (const auto& tPlane : tBrush.m_vPlanes)
			{
					if (++iCoverageTests > MAX_SEAM_COVERAGE_TESTS)
					{
						bCoverageOverflow = true;
						return true;
					}
				if (tPlane.m_vNormal.Dot(vPoint) >= tPlane.m_flDistance)
				{
					bInside = false;
					break;
				}
			}
			if (bInside)
				return true;
		}
		return false;
	};

	size_t iFacePairs = 0;
	size_t iPlaneTests = 0;
	size_t iClipTests = 0;
	for (const auto& tBrushFace : vFaces)
	{
		const auto tOwner = std::find_if(vBrushes.begin(), vBrushes.end(), [&](const SplashBrush_t& tBrush)
			{
				return tBrush.m_iIndex == tBrushFace.m_iBrush;
			});
		const auto& tFace = tBrushFace.m_tFace;
		const int iVertexCount = int(tFace.m_vVertices.size());
		if (tOwner == vBrushes.end() || iVertexCount < 3 || iVertexCount > MAX_SEAM_BRUSH_SIDES)
			return;
		if (!(tOwner->m_iContents & MASK_SOLID) || (tInfo.m_vLocalEye - tFace.m_vVertices[0]).Dot(tFace.m_vNormal) <= 0.f)
			continue;

		std::vector<Vec3> vPolygon, vClipped;
		for (const auto& tWall : vBrushes)
		{
			if (tWall.m_iIndex == tBrushFace.m_iBrush || !(tWall.m_iContents & nRadiusMask))
				continue;
			if (++iFacePairs > MAX_SEAM_FACE_PAIRS)
				return;
			const size_t uPolygonCapacity = tFace.m_vVertices.size() + tWall.m_vPlanes.size() + 1;
			if (vPolygon.capacity() < uPolygonCapacity)
				vPolygon.reserve(uPolygonCapacity);
			if (vClipped.capacity() < uPolygonCapacity)
				vClipped.reserve(uPolygonCapacity);

			for (const auto& tCrossed : tWall.m_vPlanes)
			{
				if (++iPlaneTests > MAX_SEAM_PLANE_TESTS)
					return;
				const float flAgainst = tCrossed.m_vNormal.Dot(tFace.m_vNormal);
				if (flAgainst >= 0.f || flAgainst < -0.99999f)
					continue;

				vPolygon = tFace.m_vVertices;
				int iCount = ClipSplashPolygon(vPolygon, vClipped, -tCrossed.m_vNormal, -tCrossed.m_flDistance);
				if (iCount < 3)
					continue;
				vPolygon.swap(vClipped);
				for (const auto& tPlane : tWall.m_vPlanes)
				{
					if (iCount < 3)
						break;
					if (++iClipTests > MAX_SEAM_CLIP_TESTS)
						return;
					const float flToward = tPlane.m_vNormal.Dot(tFace.m_vNormal);
					const float flPush = flToward > 0.f ? s_flSplashFarPush : s_flSplashNearPush;
					iCount = ClipSplashPolygon(vPolygon, vClipped, tPlane.m_vNormal, tPlane.m_flDistance - flPush * flToward);
					if (iCount >= 3)
						vPolygon.swap(vClipped);
				}
				if (iCount < 3)
					continue;

					Vec3 vArea = {};
				for (int i = 0; i < iCount; i++)
				{
					if (i >= 1 && i + 1 < iCount)
						vArea += (vPolygon[i] - vPolygon[0]).Cross(vPolygon[i + 1] - vPolygon[0]);
				}
					if (vArea.LengthSqr() < 0.00000001f)
					continue;

				Vec3 vPoint = NearestSplashPolygon(vTargetCenter, vPolygon.data(), iCount, tFace.m_vNormal);
				const float flAlong = tCrossed.m_vNormal.Dot(tFace.m_vNormal);
				const Vec3 vAcross = tCrossed.m_vNormal - tFace.m_vNormal * flAlong;
				const float flSlope = vAcross.LengthSqr();
				if (flSlope <= 0.f)
					continue;
				vPoint += vAcross * ((tCrossed.m_flDistance - flAlong * s_flSplashNearPush * 0.5f - tCrossed.m_vNormal.Dot(vPoint)) / flSlope);
				vPoint = NearestSplashPolygon(vPoint, vPolygon.data(), iCount, tFace.m_vNormal);
					if (fCovered(vPoint + tFace.m_vNormal * DIST_EPSILON, tBrushFace.m_iBrush))
					{
						if (bCoverageOverflow)
							return;
						continue;
					}
					if (bCoverageOverflow)
						return;

				const Vec3 vBlast = vPoint + tFace.m_vNormal * s_flSplashNearPush;
				const Vec3 vReach = vPoint + tFace.m_vNormal * s_flSplashFarPush;
				if (vReach.DistToSqr(vReach.Clamp(vTargetMins, vTargetMaxs)) > flRadiusSqr)
					continue;
				if (SplashWorldSolidAt(vPoint + tFace.m_vNormal * DIST_EPSILON, MASK_SOLID)
					|| !SplashWorldSolidAt(vPoint + tFace.m_vNormal * s_flSplashNearPush, nRadiusMask)
					|| !SplashWorldSolidAt(vReach, nRadiusMask))
					continue;

				const Vec3 vAim = vPoint + tFace.m_vNormal * DIST_EPSILON;
				CTraceFilterWorldAndPropsOnly filter;
				CGameTrace trace = {};
				SDK::Trace(vAim, tInfo.m_vLocalEye, MASK_SOLID, &filter, &trace);
					fInsert(vPoint, tFace.m_vNormal, vBlast.DistToSqr(vOrigin), trace.startsolid || trace.fraction < 1.f);
					if (bCandidateOverflow)
						return;
			}
		}
	}

	if (bCandidateOverflow || bCoverageOverflow)
		return;
	std::sort(vCandidates.begin(), vCandidates.end(), fCandidateLess);
	std::vector<SplashSeamCandidate_t> vDeduped;
	vDeduped.reserve(std::min(vCandidates.size(), MAX_SEAM_POINTS));
	std::unordered_map<SplashSeamCell_t, std::vector<size_t>, SplashSeamCellHash_t> mCells;
	mCells.reserve(MAX_SEAM_POINTS);
	for (const auto& tCandidate : vCandidates)
	{
		const auto& vPoint = tCandidate.m_tSetup.m_vPoint;
		const SplashSeamCell_t tCell = {
			int(floorf(vPoint.x / s_flSplashFarPush)),
			int(floorf(vPoint.y / s_flSplashFarPush)),
			int(floorf(vPoint.z / s_flSplashFarPush))
		};
		bool bDuplicate = false;
		for (int x = -1; x <= 1 && !bDuplicate; x++)
			for (int y = -1; y <= 1 && !bDuplicate; y++)
				for (int z = -1; z <= 1 && !bDuplicate; z++)
				{
					const auto it = mCells.find({ tCell.x + x, tCell.y + y, tCell.z + z });
					if (it == mCells.end())
						continue;
					for (const size_t iExisting : it->second)
					{
						const auto& tExisting = vDeduped[iExisting];
						if (tExisting.m_tSetup.m_vPoint.DistToSqr(vPoint) < s_flSplashFarPush * s_flSplashFarPush
							&& tExisting.m_tSetup.m_vSeamNormal.Dot(tCandidate.m_tSetup.m_vSeamNormal) > 0.99999f)
						{
							bDuplicate = true;
							break;
						}
					}
				}
		if (!bDuplicate)
		{
				if (vDeduped.size() >= MAX_SEAM_POINTS)
					return;
			const size_t iCandidate = vDeduped.size();
			vDeduped.push_back(tCandidate);
			mCells[tCell].push_back(iCandidate);
		}
	}

	for (const auto& tCandidate : vDeduped)
		vOut.push_back(tCandidate.m_tSetup);
}

static inline float SplashHullSupport(const Vec3& vNormal, const Vec3& vHull)
{
	return fabsf(vNormal.x) * vHull.x + fabsf(vNormal.y) * vHull.y + fabsf(vNormal.z) * vHull.z;
}

class CTraceFilterProjectileClearance : public CTraceFilterCollideable
{
public:
	CTraceFilterProjectileClearance(const CTraceFilterCollideable& tFilter, CBaseEntity* pTarget)
		: CTraceFilterCollideable(tFilter), m_pTarget(pTarget) {}

	bool ShouldHitEntity(IHandleEntity* pEntity, int nMask) override
	{
		return pEntity != m_pTarget && CTraceFilterCollideable::ShouldHitEntity(pEntity, nMask);
	}

	CBaseEntity* m_pTarget;
};

static constexpr float flClearanceMargin = 0.125f;

static Vec3 FlightTraceHull(const Vec3* pPath, int iTicks, const Vec3& vEnd, const Vec3& vHull)
{
	const Vec3 vStep = (vEnd - pPath[0]) / float(iTicks);
	Vec3 vDeviation = {};
	for (int i = 1; i < iTicks; ++i)
	{
		const Vec3 vDelta = (pPath[i] - pPath[0]) - vStep * float(i);
		vDeviation = vDeviation.Max(vDelta).Max(-vDelta);
	}
	return vHull + vDeviation + Vec3::Get(flClearanceMargin + DIST_EPSILON);
}

static int AdvanceClearFlight(ProjectileInfo& tProjInfo, int iTicks, int nMask, CTraceFilterCollideable& filter)
{
	const auto tStart = F::ProjSim.m_tObj;
	const size_t iStart = tProjInfo.m_vPath.size();
	for (int i = 0; i < iTicks; ++i)
		F::ProjSim.RunTick(tProjInfo);
	const Vec3 vEnd = F::ProjSim.GetOrigin();
	const Vec3 vHull = FlightTraceHull(tProjInfo.m_vPath.data() + iStart, iTicks, vEnd, tProjInfo.m_vHull);
	CGameTrace trace = {};
	SDK::TraceHull(tStart.m_vOrigin, vEnd, -vHull, vHull, nMask, &filter, &trace);
	if (!trace.DidHit())
		return iTicks;

	F::ProjSim.m_tObj = tStart;
	tProjInfo.m_vPath.resize(iStart);
	return 0;
}

static bool TraceProjectileClearance(const Vec3& vStart, const Vec3& vEnd, const Vec3& vHull, int nMask,
	CTraceFilterProjectileClearance& filter, const CGameTrace& impact, bool& bFinished)
{
	const Vec3 vMargin = Vec3::Get(flClearanceMargin);
	const Vec3 vClearanceHull = vHull + vMargin;
	CGameTrace trace = {};
	SDK::TraceHull(vStart, vEnd, -vClearanceHull, vClearanceHull, nMask, &filter, &trace);
	bFinished = trace.DidHit();
	if (!bFinished)
		return true;
	if (!impact.DidHit() || trace.startsolid || trace.allsolid || impact.startsolid || impact.allsolid
		|| trace.m_pEnt != impact.m_pEnt || trace.plane.normal.Dot(impact.plane.normal) < 0.999f)
		return false;
	const float flSeparation = (trace.endpos - impact.endpos).Dot(impact.plane.normal);
	return fabsf(flSeparation - SplashHullSupport(impact.plane.normal, vMargin)) <= 2.f * DIST_EPSILON;
}

static bool IsSplashJar(const Info_t& tInfo)
{
	const int iWeapon = tInfo.m_pWeapon ? tInfo.m_pWeapon->GetWeaponID() : 0;
	if (iWeapon == TF_WEAPON_JAR || iWeapon == TF_WEAPON_JAR_MILK || iWeapon == TF_WEAPON_JAR_GAS)
		return true;
	if (!tInfo.m_pProjectile)
		return false;
	const auto iClass = tInfo.m_pProjectile->GetClassID();
	return iClass == ETFClassID::CTFProjectile_Jar || iClass == ETFClassID::CTFProjectile_JarMilk || iClass == ETFClassID::CTFProjectile_JarGas;
}

template <typename FCheckSurface>
static inline void HandleFace(Face_t& tFace, const FacePlan_t& tPlan, std::vector<SplashTrace_t>& vPoints, float flRadius, const Vec3& vTargetSpot, const Vec3& vTargetCenter, const Vec3& vTargetOrigin, const Info_t& tInfo, FCheckSurface&& fCheckSurface, CGameTrace& trace, CTraceFilterWorldAndPropsOnly& filter)
{
	const float flRadiusSqr = powf(flRadius, 2);
	const int nMask = MASK_SHOT & ~CONTENTS_HITBOX;
	const int iBudget = std::accumulate(tPlan.m_vSamples.begin(), tPlan.m_vSamples.end(), 0);

	std::vector<Vec3> vExpanded;
	const std::vector<Vec3>* pVertices = &tFace.m_vVertices;
	if (tFace.m_iType == FaceTypeEnum::Prop)
	{
		Math::ExpandPolygonFrom(tFace.m_vVertices, vExpanded, tFace.m_vNormal, DIST_EPSILON * 0.5f, &vTargetSpot);
		pVertices = &vExpanded;
	}

	std::vector<Vec3> vCandidates;
	vCandidates.reserve(iBudget);
	auto fCandidate = [&](const Vec3& vPoint)
	{
		if (int(vCandidates.size()) >= iBudget)
			return;
		for (const auto& vExisting : vCandidates)
		{
			if (vPoint.DistToSqr(vExisting) < 0.0625f)
				return;
		}
		vCandidates.push_back(vPoint);
	};

	const Vec3 aGoals[] = { vTargetOrigin, vTargetSpot, vTargetCenter, tInfo.m_vLocalEye };
	for (const auto& vGoal : aGoals)
		fCandidate(Math::ClosestPointOnPolygon(vGoal, *pVertices, tFace.m_vNormal));

	for (int i = 0, n = int(pVertices->size()); i < n && int(vCandidates.size()) < iBudget; i++)
	{
		const Vec3& vVertex1 = (*pVertices)[i], &vVertex2 = (*pVertices)[(i + 1) % n];
		fCandidate(Math::ClosestPointOnLine(vTargetOrigin, vVertex1, vVertex2));
		fCandidate(Math::ClosestPointOnLine(vTargetSpot, vVertex1, vVertex2));
		fCandidate(vVertex1);
	}

	for (int i = 0, n = int(pVertices->size()); ++i < n - 1 && int(vCandidates.size()) < iBudget;)
	{
		const Vec3& vVertex1 = (*pVertices)[0], &vVertex2 = (*pVertices)[i], &vVertex3 = (*pVertices)[i + 1];
		const Vec3 vDir21 = vVertex2 - vVertex1, vDir31 = vVertex3 - vVertex1;
		const int iSamples = i - 1 < int(tPlan.m_vSamples.size()) ? tPlan.m_vSamples[i - 1] : 1;

		for (int s = 0; s < iSamples && int(vCandidates.size()) < iBudget; s++)
		{
			float flU = fmodf((s + 0.5f) * 0.61803399f + i * 0.17320508f, 1.f);
			float flV = fmodf((s + 0.5f) * 0.41421356f + i * 0.26794919f, 1.f);
			if (flU + flV > 1.f)
				flU = 1.f - flU, flV = 1.f - flV;
			fCandidate(vVertex1 + vDir21 * flU + vDir31 * flV);
		}
	}

	const float flSupport = SplashHullSupport(tFace.m_vNormal, tInfo.m_vProjectileHull) + CALC_EPSILON;
	for (const auto& vSurface : vCandidates)
	{
		Vec3 vNormal = tFace.m_vNormal;
		Vec3 vPoint = vSurface + vNormal * flSupport;
		if (vPoint.DistToSqr(vTargetCenter) > flRadiusSqr)
			continue;
		if (!fCheckSurface(vNormal, vPoint))
			continue;

#ifdef SPLASH_DEBUG5
		s_mTraceCount[__FUNCTION__": point contents"]++;
#endif
		if (I::EngineTrace->GetPointContents(vPoint) & MASK_SOLID)
			continue;

		CTraceFilterWorldAndPropsOnly filter2 = filter;
		SDK::Trace(vPoint + vNormal * tInfo.m_flNormalOffset, vTargetSpot, nMask, &filter2, &trace);
		if (trace.startsolid)
		{
			if (trace.m_pEnt && trace.m_pEnt->entindex() != 0)
			{
				filter2.m_pSkip = trace.m_pEnt;
				SDK::Trace(vPoint + vNormal * tInfo.m_flNormalOffset, vTargetSpot, nMask, &filter2, &trace);
			}
			else if (trace.fraction != 1.f)
				continue;
		}
		if (trace.startsolid && (!trace.m_pEnt || trace.m_pEnt->entindex() == 0) && trace.fraction != 1.f)
			continue;
#ifdef SPLASH_DEBUG5
		s_mTraceCount[__FUNCTION__": vispos"]++;
#endif
#ifdef SPLASH_DEBUG2
		DrawTrace(trace.fraction == 1.f, Vars::Colors::IndicatorMisc.Value, trace);
#endif
		if (trace.fraction == 1.f || (IsSplashJar(tInfo) && trace.m_pEnt && trace.m_pEnt->entindex() != 0))
			vPoints.push_back({ { vPoint } });
	}
}

void CAimbotProjectile::SetupSplashPoints(Vec3& vOrigin, std::vector<Setup_t>& vSplashPoints, uint8_t iFlags)
{
	PROJ_ZONE(SplashSetup);

	vSplashPoints.clear();

	m_tInfo.m_pTarget->m_vPos = vOrigin;
	const bool bJar = IsSplashJar(m_tInfo);
	const Vec3 vTargetSpot = bJar ? vOrigin : vOrigin + m_tInfo.m_vTargetEye;
	const Vec3 vTargetCenter = vOrigin + m_tInfo.m_pTarget->m_pEntity->GetOffset() / 2;
	const float flRadius = m_tInfo.m_flRadius + m_tInfo.m_pTarget->m_pEntity->GetSize().Length() / 2;
	const bool bAirSplash = AirSplash(m_tInfo.m_pWeapon, m_tInfo);
	const bool bFace = Vars::Aimbot::Projectile::SplashMode.Value == Vars::Aimbot::Projectile::SplashModeEnum::Face;

	auto fCheckNormal = [&](const Vec3& vNormal, const Vec3& vPoint, const Vec3& vAngle)
		{
			Vec3 vForward, vRight, vUp; Math::AngleVectors(vAngle, &vForward, &vRight, &vUp);
			Vec3 vShootPos = m_tInfo.m_vLocalEye + vForward * m_tInfo.m_vOffset.x + vRight * m_tInfo.m_vOffset.y + vUp * m_tInfo.m_vOffset.z;
			return (vShootPos - vPoint).Dot(vNormal) > 0.f;
		};
	auto fCheckSurface = [&](const Vec3& vNormal, Vec3 vPoint)
		{
			Vec3 vAngle;
			if (!m_tInfo.m_flGravity)
				vAngle = Math::CalcAngle(m_tInfo.m_vLocalEye, vPoint);
			else
			{
				Solution_t tSolution; CalculateAngle(m_tInfo.m_vLocalEye, vPoint, 0, tSolution, iFlags);
				if (tSolution.m_iCalculated == CalculateResultEnum::Bad)
					return false;
				vPoint -= Vec3(0, 0, m_tInfo.m_flGravity * powf(tSolution.m_flTime, 2) / 2);
				vAngle = Vec3(tSolution.m_flPitch, tSolution.m_flYaw);
			}
			return fCheckNormal(vNormal, vPoint, vAngle);
		};

	int iPoints = bFace && !bAirSplash ? 0
		: !m_tInfo.m_flGravity ? Vars::Aimbot::Projectile::SplashPointsDirect.Value : Vars::Aimbot::Projectile::SplashPointsArc.Value;
	const auto vSphere = ComputePoints(flRadius, iPoints);

	std::vector<Face_t> vFaces = {};
	std::vector<FacePlan_t> vPlans = {};
	if (float flDensity = !m_tInfo.m_flGravity ? Vars::Aimbot::Projectile::SplashDensityDirect.Value : Vars::Aimbot::Projectile::SplashDensityArc.Value;
		bFace && flDensity && !m_tInfo.m_bAirOnly)
	{
		Vec3 vMins = vTargetCenter - flRadius, vMaxs = vTargetCenter + flRadius;

		NormalValidCallback fNormalValid = [&](const std::vector<Vec3>& vVertices, const Vec3& vNormal)
			{
				return fCheckSurface(vNormal, std::reduce(vVertices.begin(), vVertices.end()) / vVertices.size());
			};
		CTraceFilterWorldAndPropsOnly filter = {};
		F::World.SetNormalValidCallback(&fNormalValid);
		F::World.GetFacesInAABB(vMins, vMaxs, MASK_SOLID, &filter, FaceTypeEnum::All, true, vFaces);
		F::World.SetNormalValidCallback();
#ifdef SPLASH_DEBUG5
		SDK::Output("Faces", std::format("{}", vFaces.size()).c_str(), {}, OUTPUT_CONSOLE);
#endif

		vPlans.resize(vFaces.size());
		float flCutoff = Vars::Aimbot::Projectile::SplashSamplesCutoff.Value * powf(vFaces.size(), 2), flTotal = 0.f;
		int64_t iSamples = 0;
		for (size_t i = 0; i < vFaces.size(); i++)
		{
			PlanFace(vFaces[i], vPlans[i], flDensity, flRadius, flCutoff, flTotal);
			for (int iCount : vPlans[i].m_vSamples)
				iSamples += iCount;
		}

		const int iBudget = 4 * std::max(m_tInfo.m_iSplashRestrict, Vars::Aimbot::Projectile::SplashRestrictFirst.Value);
		if (iSamples > iBudget)
		{
			int64_t iCarry = std::min(int64_t(SDK::StdRandomFloat() * double(iSamples)), iSamples - 1);
			for (auto& tPlan : vPlans)
			{
				for (int& iCount : tPlan.m_vSamples)
				{
					iCarry += int64_t(iCount) * iBudget;
					iCount = int(iCarry / iSamples);
					iCarry %= iSamples;
				}
			}
		}
	}

	std::vector<size_t> vFaceJobs;
	for (size_t i = 0; i < vPlans.size(); i++)
	{
		const auto& vSamples = vPlans[i].m_vSamples;
		if (std::any_of(vSamples.begin(), vSamples.end(), [](int iCount) { return iCount > 0; }))
			vFaceJobs.push_back(i);
	}

	const int iSphere = int(vSphere.size()), iJobs = iSphere + int(vFaceJobs.size());
	std::vector<SplashTrace_t> vOutput;
	vOutput.reserve(iJobs);

	auto fJob = [&](int iIndex, int)
		{
			CGameTrace trace = {};
			CTraceFilterWorldAndPropsOnly filter = {};

			if (iIndex >= iSphere)
			{
				const size_t iFace = vFaceJobs[iIndex - iSphere];
				HandleFace(vFaces[iFace], vPlans[iFace], vOutput, flRadius, vTargetSpot, vTargetCenter, vOrigin, m_tInfo, fCheckSurface, trace, filter);
				return;
			}

			const Vec3 vPoint = vSphere[iIndex] + vTargetCenter;
			Solution_t tSolution; CalculateAngle(m_tInfo.m_vLocalEye, vPoint, 0, tSolution, iFlags);
			if (tSolution.m_iCalculated == CalculateResultEnum::Bad)
				return;

			auto fCheckPointTrace = [&]()
				{
					if (!trace.m_pEnt || trace.fraction == 1.f || trace.surface.flags & SURF_SKY)
						return false;
					return fCheckSurface(trace.plane.normal, trace.endpos);
				};
			auto fCheckPointAir = [&]()
				{
					if (bAirSplash && !trace.DidHit())
					{
						const int iCount = Vars::Aimbot::Projectile::SplashAirCount.Value;
						if (!iCount)
						{
							SplashRandom_t tRandom = { std::default_random_engine(0x9E3779B9u + uint32_t(iIndex)) };
							vOutput.push_back({ { vSphere[iIndex] * tRandom.Float() + vTargetCenter, PointTypeEnum::Air } });
						}
						else if (iCount == 1)
							vOutput.push_back({ { vSphere[iIndex] * 0.5f + vTargetCenter, PointTypeEnum::Air } });
						else for (int r = 1; r < iCount; ++r)
							vOutput.push_back({ { vSphere[iIndex] * (float(r) / iCount) + vTargetCenter, PointTypeEnum::Air } });
					}
					return m_tInfo.m_bAirOnly || (bFace && iIndex) || !trace.DidHit();
				};

			HandleTrace(vPoint, vOutput, bJar ? vTargetCenter : vTargetSpot, m_tInfo, fCheckPointTrace, fCheckPointAir, trace, filter);
		};

	for (int i = 0; i < iJobs; i++)
		fJob(i, 0);

	vSplashPoints.reserve(vOutput.size());
	for (const auto& tTrace : vOutput)
	{
		if (!tTrace.m_pEntity || tTrace.m_pEntity->entindex() == 0 || tTrace.m_pEntity->GetAbsVelocity().IsZero())
			vSplashPoints.push_back(tTrace.m_tSetup);
	}

	if (vSplashPoints.size() > 1)
		std::shuffle(vSplashPoints.begin() + 1, vSplashPoints.end(), SDK::Random);
	if (!m_tInfo.m_bAirOnly)
		AddBrushSeamSplashPoints(m_tInfo, vOrigin, vSplashPoints);
	PROJ_COUNT_N(SplashSetupPoints, int64_t(vSplashPoints.size()));

#ifdef SPLASH_DEBUG3
	for (auto& tSetup : vSplashPoints)
		G::BoxStorage.emplace_back(tSetup.m_vPoint, Vec3::Get(-1), Vec3::Get(1), Vec3(), I::GlobalVars->curtime + 60.f, Vars::Colors::Local.Value, Color_t(0, 0, 0, 0));
#endif
}

static float SplashRadiusSqr(const Info_t& tInfo, uint8_t iType, int iSimTime)
{
	float flRadius = tInfo.m_flRadius;
	if (iType == PointTypeEnum::Air && tInfo.m_bStickyRadiusRamp)
	{
		static auto tf_grenadelauncher_livetime = H::ConVars.FindVar("tf_grenadelauncher_livetime");
		static auto tf_sticky_radius_ramp_time = H::ConVars.FindVar("tf_sticky_radius_ramp_time");
		static auto tf_sticky_airdet_radius = H::ConVars.FindVar("tf_sticky_airdet_radius");
		const float flLiveTime = tf_grenadelauncher_livetime->GetFloat();
		flRadius *= Math::RemapVal(TICKS_TO_TIME(iSimTime), flLiveTime, flLiveTime + tf_sticky_radius_ramp_time->GetFloat(), tf_sticky_airdet_radius->GetFloat(), 1.f);
	}
	return flRadius * flRadius;
}

static bool ValidateSplashImpact(const Info_t& tInfo, const Vec3& vPosition, const Vec3& vNormal, const Vec3& vTargetOrigin, uint8_t iType, int iSimTime)
{
	const Vec3 vExplosion = iType == PointTypeEnum::Air ? vPosition : vPosition + vNormal * tInfo.m_flNormalOffset;
	const auto& tTarget = *tInfo.m_pTarget;
	auto pEntity = tTarget.m_pEntity;
	const Vec3 vShifted = vExplosion + pEntity->GetAbsOrigin() - vTargetOrigin;
	Vec3 vNearest;
	pEntity->m_Collision()->CalcNearestPoint(vShifted, &vNearest);
	if (vShifted.DistToSqr(vNearest) > SplashRadiusSqr(tInfo, iType, iSimTime))
		return false;

	const bool bJar = IsSplashJar(tInfo);
	if (bJar && tTarget.m_iTargetType != TargetEnum::Player)
		return false;
	const Vec3 vSpot = bJar ? vTargetOrigin : vTargetOrigin + tInfo.m_vTargetEye;
	CTraceFilterRadiusDamage filter(tInfo.m_pProjectile, tInfo.m_pLocal->m_iTeamNum());
	CGameTrace trace = {};
	const int nMask = MASK_SHOT & ~CONTENTS_HITBOX;
	SDK::Trace(vExplosion, vSpot, nMask, &filter, &trace);
	if (trace.startsolid && trace.m_pEnt)
	{
		if (!bJar && trace.m_pEnt->IsCombatItem() && pEntity->m_iTeamNum() == trace.m_pEnt->m_iTeamNum() && pEntity != trace.m_pEnt)
			return false;
		filter.SetPassEntity(trace.m_pEnt);
		SDK::Trace(vExplosion, vSpot, nMask, &filter, &trace);
	}
	return trace.fraction == 1.f || trace.m_pEnt == pEntity || (bJar && trace.m_pEnt && trace.m_pEnt->entindex() != 0);
}

static bool ValidSplashSurface(const Info_t& tInfo, const CGameTrace& trace)
{
	if (trace.startsolid || trace.allsolid || (trace.surface.flags & SURF_SKY))
		return false;
	if (tInfo.m_pProjectile || tInfo.m_pWeapon->GetWeaponID() != TF_WEAPON_PIPEBOMBLAUNCHER)
		return true;
	return trace.m_pEnt && (trace.m_pEnt->entindex() == 0 || trace.m_pEnt->GetClassID() == ETFClassID::CDynamicProp);
}

void CAimbotProjectile::GetSplashPoints(Vec3 vOrigin, const std::vector<Point_t>& vSplashPoints, int iSimTime, uint8_t iFlags, bool bFirst, float flLowestDistance, std::vector<SplashCandidate_t>& vOut, SplashRanking_t* pRanked)
{
	PROJ_ZONE(SplashPoints);

	vOut.clear();

	iSimTime -= m_tInfo.m_iLaunchDelay;
	m_tInfo.m_pTarget->m_vPos = vOrigin;
	const float flRadiusSqr = SplashRadiusSqr(m_tInfo, PointTypeEnum::Geometry, iSimTime);
	const float flRadiusAirSqr = SplashRadiusSqr(m_tInfo, PointTypeEnum::Air, iSimTime);
	bool bLob = iFlags & CalculateFlagsEnum::LobAngle;
	const bool bIgnoreTiming = m_tInfo.m_bIgnoreTiming && bLob;
	int iLimit = !bFirst ? m_tInfo.m_iSplashRestrict : std::max(m_tInfo.m_iSplashRestrict, Vars::Aimbot::Projectile::SplashRestrictFirst.Value);
	const bool bSort = !bIgnoreTiming;
	if (iLimit <= 0 || iSimTime < m_tInfo.m_iArmTime)
		return;
	auto fReachable = [&](const Point_t& tPoint)
	{
		const bool bPersistent = m_tInfo.m_iArmTime && tPoint.m_iType == PointTypeEnum::Geometry;
		return bIgnoreTiming || (bPersistent ? tPoint.m_iFlightTicks <= iSimTime : tPoint.m_iFlightTicks == iSimTime);
	};
	auto fCmp = [&](const SplashCandidate_t& a, const SplashCandidate_t& b)
	{
		const auto& tPointA = vSplashPoints[a.m_iIndex];
		const auto& tPointB = vSplashPoints[b.m_iIndex];
		if (tPointA.m_bSeamBlocked != tPointB.m_bSeamBlocked)
			return !tPointA.m_bSeamBlocked;
		return a.m_flDistSqr != b.m_flDistSqr ? a.m_flDistSqr < b.m_flDistSqr : a.m_iIndex < b.m_iIndex;
	};
	auto& vPool = pRanked ? pRanked->m_vPoints : vOut;
	bool bHasSeams = pRanked && pRanked->m_bHasSeams;
	if (!pRanked || vPool.empty())
	{
		for (int i = 0, n = int(vSplashPoints.size()); i < n; i++)
		{
			const auto& tPoint = vSplashPoints[i];
			if (!pRanked && !fReachable(tPoint))
				continue;
			const Vec3 vPoint = tPoint.m_bSeam ? tPoint.m_vPoint + tPoint.m_vSeamNormal * s_flSplashNearPush : tPoint.m_vPoint;
			const float flDistSqr = vPoint.DistToSqr(vOrigin);
			if (flDistSqr > flLowestDistance)
				continue;
			vPool.push_back({ i, flDistSqr });
			bHasSeams |= tPoint.m_bSeam;
		}
		if (pRanked)
			pRanked->m_bHasSeams = bHasSeams;
		if (pRanked || (bSort && bHasSeams))
			std::sort(vPool.begin(), vPool.end(), fCmp);
	}
	if (pRanked || (bSort && bHasSeams))
	{
		int iRemaining[2] = { iLimit, bHasSeams ? iLimit : 0 };
		size_t iKeep = 0;
		for (const auto& tCandidate : vPool)
		{
			const auto& tPoint = vSplashPoints[tCandidate.m_iIndex];
			int& iBudget = iRemaining[tPoint.m_bSeam];
			if (!iBudget || tCandidate.m_flDistSqr > flLowestDistance || (pRanked && !fReachable(tPoint)))
				continue;
			--iBudget;
			if (!pRanked)
				vOut[iKeep++] = tCandidate;
			else if (!tPoint.m_bStationaryTested)
				vOut.push_back(tCandidate);
			if (!iRemaining[0] && !iRemaining[1])
				break;
		}
		if (!pRanked)
			vOut.resize(iKeep);
	}
	else if (!bHasSeams)
	{
		const size_t iKeep = std::min(vOut.size(), size_t(iLimit));
		if (bSort)
			std::partial_sort(vOut.begin(), vOut.begin() + iKeep, vOut.end(), fCmp);
		vOut.resize(iKeep);
	}
	else
	{
		LimitUnsortedSplashCandidates(vOut, iLimit, iLimit, [&](const SplashCandidate_t& tCandidate)
		{
			return vSplashPoints[tCandidate.m_iIndex].m_bSeam;
		}, fCmp);
	}
	if (vOut.empty())
		return;

	const Vec3 vDelta = m_tInfo.m_pTarget->m_pEntity->GetAbsOrigin() - vOrigin;
	size_t iWrite = 0;
	for (size_t i = 0; i < vOut.size(); i++)
	{
		const auto& tCand = vOut[i];
		const auto& tPoint = vSplashPoints[size_t(tCand.m_iIndex)];
		Vec3 vShifted = tPoint.m_vPoint + vDelta + (tPoint.m_bSeam ? tPoint.m_vSeamNormal * s_flSplashFarPush : Vec3());
		Vec3 vPos = {};
		m_tInfo.m_pTarget->m_pEntity->m_Collision()->CalcNearestPoint(vShifted, &vPos);
		const float flRadiusSqrCheck = tPoint.m_iType == PointTypeEnum::Geometry ? flRadiusSqr
			: bIgnoreTiming ? SplashRadiusSqr(m_tInfo, PointTypeEnum::Air, tPoint.m_iFlightTicks) : flRadiusAirSqr;
		if (vShifted.DistToSqr(vPos) <= flRadiusSqrCheck)
			vOut[iWrite++] = tCand;
	}
	vOut.resize(iWrite);
}

static inline float SafeAABBLine(const Vec3& vMins, const Vec3& vMaxs, const Vec3& vStart, const Vec3& vDir)
{
	float flTMin = -FLT_MAX;
	float flTMax = FLT_MAX;
	for (int i = 0; i < 3; i++)
	{
		if (fabsf(vDir[i]) < 1e-6f)
		{
			if (vStart[i] < vMins[i] || vStart[i] > vMaxs[i])
				return 1.f;
			continue;
		}
		float flA = (vMins[i] - vStart[i]) / vDir[i];
		float flB = (vMaxs[i] - vStart[i]) / vDir[i];
		if (flA > flB)
			std::swap(flA, flB);
		flTMin = std::max(flTMin, flA);
		flTMax = std::min(flTMax, flB);
	}
	if (flTMin > flTMax || flTMin < 0.f)
		return 1.f;
	return std::min(flTMin, 1.f);
}

static inline Vec3 PullPoint(const Vec3& vPoint, Vec3 vLocalPos, Info_t& tInfo, const Vec3& vTargetPos, const Vec3& vMins, const Vec3& vMaxs)
{
	auto fHeightenLocalPos = [&]() -> Vec3
		{
			float flGrav = tInfo.m_flGravity;
			if (!flGrav)
				return vLocalPos;

			Vec3 vDelta = vPoint - vLocalPos;
			float flDist = vDelta.Length2D();
			if (flDist < 1e-4f)
				return vLocalPos;

			float flRoot = powf(tInfo.m_flVelocity, 4) - flGrav * (flGrav * powf(flDist, 2) + 2.f * vDelta.z * powf(tInfo.m_flVelocity, 2));
			if (flRoot < 0.f)
				return vLocalPos;
			float flPitch = atan((powf(tInfo.m_flVelocity, 2) - sqrt(flRoot)) / (flGrav * flDist));
			float flHorizSpeed = cos(flPitch) * tInfo.m_flVelocity;
			if (fabsf(flHorizSpeed) < 1e-4f)
				return vLocalPos;

			float flTime = flDist / flHorizSpeed - tInfo.m_flOffsetTime;
			return vLocalPos + Vec3(0, 0, flGrav * powf(flTime, 2) / 2);
		};

	vLocalPos = fHeightenLocalPos();
	Vec3 vForward, vRight, vUp; Math::AngleVectors(Math::CalcAngle(vLocalPos, vPoint), &vForward, &vRight, &vUp);
	vLocalPos += (vForward * tInfo.m_vOffset.x) + (vRight * tInfo.m_vOffset.y) + (vUp * tInfo.m_vOffset.z);
	return vLocalPos.Lerp(vPoint, SafeAABBLine(vTargetPos + vMins, vTargetPos + vMaxs, vLocalPos, vPoint - vLocalPos));
}



static inline float GetDrag(float flVelocity, ProjectileInfo* pInfo, int iFlags)
{
	if (!(iFlags & CalculateFlagsEnum::AccountDrag) || !pInfo || !F::ProjSim.m_bPhysics)
		return 0.f;

	if (Vars::Aimbot::Projectile::DragOverride.Value)
		return Vars::Aimbot::Projectile::DragOverride.Value;

	const bool bNoSpin = (pInfo->m_uType == FNV1A::Hash32Const("models/weapons/w_models/w_grenade_grenadelauncher.mdl")
		|| pInfo->m_uType == FNV1A::Hash32Const("models/workshop/weapons/c_models/c_quadball/w_quadball_grenade.mdl"))
		&& (pInfo->m_bGrenadeSpinKnown ? pInfo->m_bGrenadeNoSpin
			: pInfo->m_pWeapon && SDK::AttribHookValue(0, "grenade_no_spin", pInfo->m_pWeapon));
	if (!(iFlags & CalculateFlagsEnum::LobAngle))
	{
		switch (pInfo->m_uType)
		{
		case FNV1A::Hash32Const("models/weapons/w_models/w_grenade_grenadelauncher.mdl"):
		case FNV1A::Hash32Const("models/workshop/weapons/c_models/c_quadball/w_quadball_grenade.mdl"):
			if (!bNoSpin)
				return Math::RemapVal(flVelocity, 1217.f, k_flMaxVelocity, 0.120f, 0.200f);
			else
				return Math::RemapVal(flVelocity, 1217.f, k_flMaxVelocity, 0.060f, 0.085f);
		case FNV1A::Hash32Const("models/weapons/w_models/w_cannonball.mdl"):
			return Math::RemapVal(flVelocity, 1454.f, k_flMaxVelocity, 0.385f, 0.530f);
		case FNV1A::Hash32Const("models/weapons/w_models/w_stickybomb.mdl"):
		case FNV1A::Hash32Const("models/workshop/weapons/c_models/c_kingmaker_sticky/w_kingmaker_stickybomb.mdl"):
		case FNV1A::Hash32Const("models/weapons/w_models/w_stickybomb_d.mdl"):
		case FNV1A::Hash32Const("models/weapons/w_models/w_stickybomb2.mdl"):
			return Math::RemapVal(flVelocity, 922.f, k_flMaxVelocity, 0.090f, 0.190f);
		case FNV1A::Hash32Const("models/workshop_partner/weapons/c_models/c_sd_cleaver/c_sd_cleaver.mdl"):
			return 0.310f;
		case FNV1A::Hash32Const("models/weapons/w_models/w_baseball.mdl"):
			return 0.180f;
		case FNV1A::Hash32Const("models/weapons/c_models/c_xms_festive_ornament.mdl"):
			return 0.285f;
		case FNV1A::Hash32Const("models/weapons/c_models/urinejar.mdl"):
		case FNV1A::Hash32Const("models/workshop/weapons/c_models/c_madmilk/c_madmilk.mdl"):
		case FNV1A::Hash32Const("models/weapons/c_models/c_breadmonster/c_breadmonster.mdl"):
		case FNV1A::Hash32Const("models/weapons/c_models/c_breadmonster/c_breadmonster_milk.mdl"):
			return 0.057f;
		case FNV1A::Hash32Const("models/weapons/c_models/c_gascan/c_gascan.mdl"):
			return 0.530f;
		}
		return 0.f;
	}

	if (!(Vars::Aimbot::Projectile::Modifiers.Value & Vars::Aimbot::Projectile::ModifiersEnum::LobAngles))
		return 0.f;

	switch (pInfo->m_uType)
	{
	case FNV1A::Hash32Const("models/weapons/w_models/w_grenade_grenadelauncher.mdl"):
	case FNV1A::Hash32Const("models/workshop/weapons/c_models/c_quadball/w_quadball_grenade.mdl"):
		if (!bNoSpin)
			return Math::RemapVal(flVelocity, 1217.f, k_flMaxVelocity, 0.056f, 0.062f);
		else
			return Math::RemapVal(flVelocity, 1217.f, k_flMaxVelocity, 0.030f, 0.033f);
	case FNV1A::Hash32Const("models/weapons/w_models/w_cannonball.mdl"):
		return Math::RemapVal(flVelocity, 1454.f, k_flMaxVelocity, 0.099f, 0.092f);
	case FNV1A::Hash32Const("models/weapons/w_models/w_stickybomb.mdl"):
	case FNV1A::Hash32Const("models/workshop/weapons/c_models/c_kingmaker_sticky/w_kingmaker_stickybomb.mdl"):
	case FNV1A::Hash32Const("models/weapons/w_models/w_stickybomb_d.mdl"):
	case FNV1A::Hash32Const("models/weapons/w_models/w_stickybomb2.mdl"):
		return Math::RemapVal(flVelocity, 922.f, k_flMaxVelocity, 0.048f, 0.060f);
	case FNV1A::Hash32Const("models/workshop_partner/weapons/c_models/c_sd_cleaver/c_sd_cleaver.mdl"):
		return 0.075f;
	case FNV1A::Hash32Const("models/weapons/w_models/w_baseball.mdl"):
		return 0.057f;
	case FNV1A::Hash32Const("models/weapons/c_models/c_xms_festive_ornament.mdl"):
		return 0.072f;
	case FNV1A::Hash32Const("models/weapons/c_models/urinejar.mdl"):
	case FNV1A::Hash32Const("models/workshop/weapons/c_models/c_madmilk/c_madmilk.mdl"):
	case FNV1A::Hash32Const("models/weapons/c_models/c_breadmonster/c_breadmonster.mdl"):
	case FNV1A::Hash32Const("models/weapons/c_models/c_breadmonster/c_breadmonster_milk.mdl"):
		return 0.030f;
	case FNV1A::Hash32Const("models/weapons/c_models/c_gascan/c_gascan.mdl"):
		return 0.089f;
	}
	return 0.f;
}

bool SolveLaunch(const Vec3& vDelta, float flSpeed, const Vec3& vAdd, float flGravity, bool bLob, Vec3& vOut, float& flTime, float flDrag)
{
	auto fReach = [&](float t) -> float
		{
			return flDrag > 0.f ? logf(1.f + flDrag * flSpeed * t) / flDrag : flSpeed * t;
		};
	auto fError = [&](float t) -> float
		{
			Vec3 vReach = vDelta - vAdd * t + Vec3(0.f, 0.f, flGravity * t * t / 2.f);
			return vReach.LengthSqr() - powf(fReach(t), 2);
		};

	constexpr float flStep = 0.01f, flMax = 6.f;
	float flLow = 0.f, flFlat = -1.f, flLob = -1.f;
	float flLast = fError(flLow);
	for (float t = flStep; t <= flMax; t += flStep)
	{
		float flNow = fError(t);
		if (flLast >= 0.f != flNow >= 0.f)
		{
			float flA = t - flStep, flB = t;
			for (int i = 0; i < 24; i++)
			{
				float flMid = (flA + flB) / 2.f;
				if (fError(flMid) >= 0.f == flLast >= 0.f)
					flA = flMid;
				else
					flB = flMid;
			}
			float flRoot = (flA + flB) / 2.f;
			if (flNow >= 0.f)
				flLob = flRoot;
			else if (flFlat < 0.f)
			{
				flFlat = flRoot;
				if (!bLob)
					break;
			}
		}
		flLast = flNow;
	}

	float flRoot = bLob ? flLob : flFlat;
	if (flRoot <= 0.f)
		return false;

	vOut = (vDelta - vAdd * flRoot + Vec3(0.f, 0.f, flGravity * flRoot * flRoot / 2.f)).Normalized();
	flTime = flRoot;
	return true;
}

static inline bool GetSpecialAngle(const Vec3& vLocalPos, const Vec3& vTargetPos, int iFlags, Info_t& tInfo, float& flPitch, float& flYaw, float& flTime)
{
	const bool bLob = iFlags & CalculateFlagsEnum::LobAngle;
	Vec3 vForward = (vTargetPos - vLocalPos).Normalized();
	for (int i = 0; i < 3; i++)
	{
		const Vec3 vDelta = vTargetPos - (vLocalPos + vForward * tInfo.m_flSpawnDist + Vec3(0.f, 0.f, tInfo.m_flSpawnHeight));
		Vec3 vAim;
		if (!SolveLaunch(vDelta, tInfo.m_flVelocity, tInfo.m_vVelAdd, tInfo.m_flGravity, bLob, vAim, flTime, tInfo.m_flDrag))
			return false;

		if ((vAim * tInfo.m_flVelocity + tInfo.m_vVelAdd).Length() > k_flMaxVelocity)
		{
			Vec3 vLaunch;
			if (!SolveLaunch(vDelta, k_flMaxVelocity, {}, tInfo.m_flGravity, bLob, vLaunch, flTime, tInfo.m_flDrag))
				return false;

			const float flAlong = vLaunch.Dot(tInfo.m_vVelAdd), flRoot = flAlong * flAlong - tInfo.m_vVelAdd.LengthSqr() + powf(tInfo.m_flVelocity, 2);
			if (flRoot < 0.f)
				return false;
			vAim = (vLaunch * (flAlong + sqrtf(flRoot)) - tInfo.m_vVelAdd) / tInfo.m_flVelocity;
		}
		vForward = vAim.Normalized();
	}

	flYaw = Math::Rad2Deg(atan2f(vForward.y, vForward.x));
	flPitch = asinf(std::clamp(vForward.z, -1.f, 1.f));
	return true;
}

bool ProjectileFlightTable_t::Prepare(const ProjectileInfo& tShot, const Info_t& tInfo)
{
	const auto& tSpread = tShot.m_tGrenadeSpread;
	const Key_t tKey = {
		tShot.m_uType, tInfo.m_flVelocity, tInfo.m_vAngFix.x, tShot.m_flGravity, TICK_INTERVAL,
		tSpread.m_flUpRand, tSpread.m_flRightRand, tSpread.m_iAngYawRand, tSpread.m_bValid, tShot.m_bGrenadeNoSpin
	};
	if (m_bValid && m_tKey == tKey)
		return true;

	m_bValid = false;
	CProjectileSimulation tSim;
	ProjectileInfo tSample = tShot;
	tSample.m_vPos = {};
	tSample.m_vPath.clear();
	for (int i = 0; i < Rows; ++i)
	{
		const float flPitch = (i - Rows / 2) * PitchStep;
		tSample.m_vAng = { -flPitch - tKey.m_flPitchFix, 0.f, 0.f };
		if (!tSim.Initialize(tSample) || !tSim.m_bPhysics || tSim.m_bVPhysics)
			return false;

		const float flInvCos = 1.f / cosf(Math::Deg2Rad(flPitch));
		const float flSlope = tanf(Math::Deg2Rad(flPitch));
		for (int n = 1; n <= MaxTicks; ++n)
		{
			tSim.RunTick(tSample, false);
			const Vec3 vPos = tSim.GetOrigin();
			m_aSamples[i][n] = { vPos.x * flInvCos, vPos.x * flSlope - vPos.z };
		}
	}

	m_tKey = tKey;
	m_bValid = true;
	return true;
}

bool ProjectileFlightTable_t::Solve(float flDist, float flHeight, bool bLob, float& flPitch, float& flTime) const
{
	if (!m_bValid || !(flDist > 0.f) || !std::isfinite(flDist) || !std::isfinite(flHeight) || !std::isfinite(flTime))
		return false;

	float flTick = std::min(flTime / TICK_INTERVAL, float(MaxTicks));
	float flAngle = flPitch;
	for (int j = 0; j < 5; ++j)
	{
		if (!(flTick > 0.f && flTick <= MaxTicks) || !std::isfinite(flAngle))
			return false;
		const float flRow = std::clamp(Math::Rad2Deg(flAngle) / PitchStep + Rows / 2, 0.f, float(Rows - 1));
		const int i = std::min(int(flRow), Rows - 2), n = std::min(int(flTick), MaxTicks - 1);
		auto fSample = [&](int k) -> Sample_t
		{
			const auto& a = m_aSamples[i][k];
			const auto& b = m_aSamples[i + 1][k];
			return { Math::Lerp(a.m_flReach, b.m_flReach, flRow - i), Math::Lerp(a.m_flDrop, b.m_flDrop, flRow - i) };
		};
		const auto a = fSample(n), b = fSample(n + 1);
		const float flReachStep = b.m_flReach - a.m_flReach, flDropStep = b.m_flDrop - a.m_flDrop;
		const float flZ = flHeight + a.m_flDrop + (flTick - n) * flDropStep;
		const float flReach = a.m_flReach + (flTick - n) * flReachStep;
		const float flLength = sqrtf(flDist * flDist + flZ * flZ);
		if (!(flLength > 0.f))
			return false;
		const float flRate = flReachStep - flDropStep * flZ / flLength;
		if (!std::isfinite(flRate) || (bLob ? flRate >= 0.f : flRate <= 0.f) || fabsf(flRate) < 1e-5f)
			return false;

		const float flStep = (flLength - flReach) / flRate;
		if (!std::isfinite(flStep))
			return false;
		flTick += flStep;
		flAngle = atan2f(flZ + flStep * flDropStep, flDist);
		if (fabsf(flStep) < 0.05f && flTick > 0.f && flTick <= MaxTicks)
		{
			flPitch = flAngle;
			flTime = flTick * TICK_INTERVAL;
			return true;
		}
	}
	return false;
}

static inline bool GetAngle(const Vec3& vLocalPos, const Vec3& vTargetPos, int iFlags, Info_t& tInfo, float& flPitch, float& flYaw, float& flTime, const ProjectileFlightTable_t* pFlightTable = nullptr)
{
	if (tInfo.m_pSpecial)
		return GetSpecialAngle(vLocalPos, vTargetPos, iFlags, tInfo, flPitch, flYaw, flTime);

	const float flVelocity = tInfo.m_flVelocity;
	const float flGrav = tInfo.m_flGravity;
	const Vec3 vDelta = vTargetPos - vLocalPos;
	const float flDist = vDelta.Length2D();
	const bool bLob = iFlags & CalculateFlagsEnum::LobAngle;
	const float flDrag = (iFlags & CalculateFlagsEnum::AccountDrag) ? (bLob ? tInfo.m_flLobDrag : tInfo.m_flDrag) : 0.f;

	flYaw = Math::Rad2Deg(atan2f(vDelta.y, vDelta.x));

	if (!flGrav)
	{
		flPitch = atan2f(vDelta.z, flDist);
		flTime = vDelta.Length() / flVelocity;
	}
	else if (flDist < 1e-4f)
	{
		const float flDisc = flVelocity * flVelocity - 2.f * flGrav * vDelta.z;
		if (flDisc < 0.f)
			return false;

		if (vDelta.z > 0.f || bLob)
		{
			flPitch = Math::PI * 0.5f;
			flTime = (flVelocity + (bLob ? sqrtf(flDisc) : -sqrtf(flDisc))) / flGrav;
		}
		else
		{
			flPitch = -Math::PI * 0.5f;
			flTime = (-flVelocity + sqrtf(flDisc)) / flGrav;
		}
	}
	else
	{
		const float flV2 = flVelocity * flVelocity;
		const float flRoot = flV2 * flV2 - flGrav * (flGrav * flDist * flDist + 2.f * vDelta.z * flV2);
		if (flRoot < 0.f)
			return false;

		const float flSqrt = sqrtf(flRoot);
		flPitch = atanf((flV2 + (bLob ? flSqrt : -flSqrt)) / (flGrav * flDist));
		const float flCos = cosf(flPitch);
		flTime = fabsf(flCos) > 1e-5f ? flDist / (flVelocity * flCos) : 0.f;

		if (flDrag > 0.f && !(pFlightTable && pFlightTable->Solve(flDist, vDelta.z, bLob, flPitch, flTime)))
		{
			const float flTime0 = flTime;
			const float flX = std::clamp(flDrag * flTime0, 0.f, 4.f);
			const float flScale = flX <= 0.65f ? (1.f - flX) : (0.35f * expf(-(flX - 0.65f) / 0.35f));
			float flV = flVelocity * flScale;
			const float flVeff2 = flV * flV;
			const float flDragRoot = flVeff2 * flVeff2 - flGrav * (flGrav * flDist * flDist + 2.f * vDelta.z * flVeff2);
			if (flDragRoot < 0.f)
				return false;

			const float flDragSqrt = sqrtf(flDragRoot);
			flPitch = atanf((flVeff2 + (bLob ? flDragSqrt : -flDragSqrt)) / (flGrav * flDist));
			flV /= (1.f + 0.5f * (1.f - expf(-flX)));
			flV *= std::clamp(1.f + vDelta.z / flV * TICK_INTERVAL * flTime0, 0.25f, 4.f);
			const float flCos = cosf(flPitch);
			flTime = fabsf(flCos) > 1e-5f ? flDist / (flV * flCos) : 0.f;
		}
	}

	if (Vars::Aimbot::Projectile::TimeOverride.Value)
		flTime *= Vars::Aimbot::Projectile::TimeOverride.Value;

	return std::isfinite(flTime) && flTime >= 0.f && std::isfinite(flPitch) && std::isfinite(flYaw);
}

const FireSetup_t& CAimbotProjectile::GetFireSetup(uint8_t iFlags)
{
	const int iIndex = iFlags & CalculateFlagsEnum::SetupClip ? 1 : 0;
	if (!m_aFireSetupPrimed[iIndex])
	{
		m_aFireSetupPrimed[iIndex] = true;
		const int iSimFlags = (iIndex ? ProjSimEnum::Redirect : ProjSimEnum::None) | ProjSimEnum::NoRandomAngles | ProjSimEnum::PredictCmdNum;
		F::ProjSim.GetFireSetup(m_tInfo.m_pLocal, m_tInfo.m_pWeapon, iSimFlags, m_aFireSetup[iIndex]);
	}
	return m_aFireSetup[iIndex];
}

void CAimbotProjectile::CalculateAngle(const Vec3& vLocalPos, const Vec3& vTargetPos, int iSimTime, Solution_t& tOut, uint8_t iFlags, int iTolerance)
{
	if (tOut.m_iCalculated != CalculateResultEnum::Pending)
		return;

	PROJ_ZONE(CalcAngle);
	PROJ_COUNT(CalcAngles);
	const bool bUseFlightTable = m_tInfo.m_flGravity && (m_tInfo.m_flDrag > 0.f || m_tInfo.m_flLobDrag > 0.f) && !m_tInfo.m_pSpecial
		&& m_tFlightTable.Prepare(m_tProjInfo, m_tInfo);

	float flPitch, flYaw;
	{
		if (!GetAngle(vLocalPos, vTargetPos, iFlags, m_tInfo, flPitch, flYaw, tOut.m_flTime, bUseFlightTable ? &m_tFlightTable : nullptr))
		{
			tOut.m_iCalculated = CalculateResultEnum::Bad;
			return;
		}

		tOut.m_flTime -= m_tInfo.m_flOffsetTime;
		tOut.m_flPitch = flPitch = -Math::Rad2Deg(flPitch) - m_tInfo.m_vAngFix.x;
		tOut.m_flYaw = flYaw -= m_tInfo.m_vAngFix.y;
	}

	int iTimeTo = ceilf(tOut.m_flTime / TICK_INTERVAL);
	bool bGood = iTolerance != -1 ? abs(iTimeTo - iSimTime) <= iTolerance : iTimeTo <= iSimTime;
	if (!(iFlags & CalculateFlagsEnum::TwoPass) || m_tInfo.m_vOffset.IsZero())
	{
		tOut.m_iCalculated = bGood ? CalculateResultEnum::Good : CalculateResultEnum::Time;
		return;
	}
	else if (!bGood)
	{
		tOut.m_iCalculated = CalculateResultEnum::Time;
		return;
	}

	int iSimFlags = (iFlags & CalculateFlagsEnum::SetupClip ? ProjSimEnum::Redirect : ProjSimEnum::None) | ProjSimEnum::NoRandomAngles | ProjSimEnum::PredictCmdNum;
#ifdef SPLASH_DEBUG5
	if (iSimFlags & ProjSimEnum::Redirect)
	{
		if (Vars::Visuals::Trajectory::Override.Value)
		{
			if (Vars::Visuals::Trajectory::ForwardRedirect.Value)
				s_mTraceCount[__FUNCTION__": setup trace"]++;
		}
		else
		{
			switch (m_tInfo.m_pWeapon->GetWeaponID())
			{
			case TF_WEAPON_ROCKETLAUNCHER:
			case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
			case TF_WEAPON_PARTICLE_CANNON:
			case TF_WEAPON_RAYGUN:
			case TF_WEAPON_DRG_POMSON:
			case TF_WEAPON_FLAREGUN:
			case TF_WEAPON_FLAREGUN_REVENGE:
			case TF_WEAPON_COMPOUND_BOW:
			case TF_WEAPON_CROSSBOW:
			case TF_WEAPON_SHOTGUN_BUILDING_RESCUE:
			case TF_WEAPON_SYRINGEGUN_MEDIC:
				s_mTraceCount[__FUNCTION__": setup trace"]++;
			}
		}
	}
#endif
	Vec3 vProjPos, vProjAng;
	if (auto& tFireSetup = GetFireSetup(iFlags); tFireSetup.m_bValid)
		SDK::ApplyProjectileFireSetup(m_tInfo.m_pLocal, tFireSetup, { flPitch, flYaw, 0 }, vProjPos, vProjAng);
	else
	{
		ProjectileInfo tProjInfo = {};
		if (!F::ProjSim.GetInfo(m_tInfo.m_pLocal, m_tInfo.m_pWeapon, { flPitch, flYaw, 0 }, tProjInfo, iSimFlags))
		{
			tOut.m_iCalculated = CalculateResultEnum::Bad;
			return;
		}
		vProjPos = tProjInfo.m_vPos;
		vProjAng = m_iWeaponID == TF_WEAPON_LASER_POINTER ? Vec3(flPitch, flYaw, 0) : tProjInfo.m_vAng;
	}

	{	// calculate trajectory from projectile origin
		if (!GetAngle(vProjPos, vTargetPos, iFlags, m_tInfo, tOut.m_flPitch, tOut.m_flYaw, tOut.m_flTime, bUseFlightTable ? &m_tFlightTable : nullptr))
		{
			tOut.m_iCalculated = CalculateResultEnum::Bad;
			return;
		}

		{	// correct yaw
			Vec3 vShootPos = (vProjPos - vLocalPos).To2D();
			Vec3 vTarget = vTargetPos - vLocalPos;
			Vec3 vForward; Math::AngleVectors(vProjAng, &vForward); vForward.Normalize2D();
			float flB = 2 * (vShootPos.x * vForward.x + vShootPos.y * vForward.y);
			float flC = vShootPos.Length2DSqr() - vTarget.Length2DSqr();
			if (const float flDisc = flB * flB - 4.f * flC; flDisc >= 0.f)
			{
				vShootPos += vForward * ((sqrtf(flDisc) - flB) * 0.5f);
				const float flShootYaw = Math::Rad2Deg(atan2f(vShootPos.y, vShootPos.x));
				tOut.m_flYaw = Math::NormalizeAngle(2.f * flYaw - flShootYaw);
				flYaw = flShootYaw;
			}
		}

		{	// correct pitch
			if (m_tInfo.m_flGravity)
			{
				flPitch -= vProjAng.x;
				tOut.m_flPitch = -Math::Rad2Deg(tOut.m_flPitch) + flPitch - m_tInfo.m_vAngFix.x;
			}
			else
			{
				Vec3 vShootPos = Math::RotatePoint(vProjPos - vLocalPos, {}, { 0, -flYaw, 0 }); vShootPos.y = 0;
				Vec3 vTarget = Math::RotatePoint(vTargetPos - vLocalPos, {}, { 0, -flYaw, 0 });
				Vec3 vForward; Math::AngleVectors(vProjAng - Vec3(0, flYaw, 0), &vForward); vForward.y = 0; vForward.Normalize();
				float flB = 2 * (vShootPos.x * vForward.x + vShootPos.z * vForward.z);
				float flC = (powf(vShootPos.x, 2) + powf(vShootPos.z, 2)) - (powf(vTarget.x, 2) + powf(vTarget.z, 2));
				if (const float flDisc = flB * flB - 4.f * flC; flDisc >= 0.f)
				{
					vShootPos += vForward * ((sqrtf(flDisc) - flB) * 0.5f);
					tOut.m_flPitch = flPitch - (Math::Rad2Deg(atan2(-vShootPos.z, vShootPos.x)) - flPitch);
				}
			}
		}
	}

	iTimeTo = ceilf(tOut.m_flTime / TICK_INTERVAL);
	bGood = iTolerance != -1 ? abs(iTimeTo - iSimTime) <= iTolerance : iTimeTo <= iSimTime;
	PROJ_COUNT(CalcAnglesTwoPass);
	tOut.m_iCalculated = bGood ? CalculateResultEnum::Good : CalculateResultEnum::Time;
}



std::vector<Point_t> CAimbotProjectile::SolveSplashPoints(Vec3 vOrigin, std::vector<Setup_t>& vSplashPoints, uint8_t iFlags)
{
	PROJ_ZONE(SplashPoints);

	m_tInfo.m_pTarget->m_vPos = vOrigin;

	std::vector<Point_t> vPoints;
	vPoints.reserve(vSplashPoints.size());
	for (const auto& tSetup : vSplashPoints)
	{
		Solution_t tSolution;
		CalculateAngle(m_tInfo.m_vLocalEye, tSetup.m_vPoint, 0, tSolution, iFlags, std::numeric_limits<int>::max());
		if (tSolution.m_iCalculated != CalculateResultEnum::Good || tSolution.m_flTime <= 0.f || tSolution.m_flTime > m_tInfo.m_flLifetime)
			continue;
		const int iFlightTicks = int(ceilf(tSolution.m_flTime / TICK_INTERVAL));
		if (tSetup.m_iType == PointTypeEnum::Air && iFlightTicks < m_tInfo.m_iArmTime)
			continue;
		auto& tPoint = vPoints.emplace_back();
		tPoint.m_vPoint = tSetup.m_vPoint;
		tPoint.m_iType = tSetup.m_iType;
		tPoint.m_bSeam = tSetup.m_bSeam;
		tPoint.m_bSeamBlocked = tSetup.m_bSeamBlocked;
		tPoint.m_vSeamNormal = tSetup.m_vSeamNormal;
		tPoint.m_tSolution = tSolution;
		tPoint.m_iFlightTicks = iFlightTicks;
	}

	return vPoints;
}

bool CAimbotProjectile::TestAngle(const Vec3& vPoint, const Vec3& vAngles, int iSimTime, uint8_t iType, uint8_t iFlags, bool bSecondTest)
{
	return TestAngle(vPoint, vAngles, iSimTime, iType, iFlags, bSecondTest, nullptr);
}

bool CAimbotProjectile::TestAngle(const Vec3& vPoint, const Vec3& vAngles, int iSimTime, uint8_t iType, uint8_t iFlags, bool bSecondTest, Point_t* pCache)
{
	PROJ_ZONE(TestAngle);
	PROJ_COUNT(TestAngles);
	if (iSimTime <= 0)
		return false;

	auto pLocal = m_tInfo.m_pLocal;
	auto pWeapon = m_tInfo.m_pWeapon;
	auto& tTarget = *m_tInfo.m_pTarget;

	if (!bSecondTest)
		m_iHeadContactTick = -1;

	const bool bTargetPath = iType == PointTypeEnum::Direct && !m_vTargetPath.empty();
	const bool bWrangler = m_iWeaponID == TF_WEAPON_LASER_POINTER;
	const bool bSeam = pCache && pCache->m_bSeam;
	const bool bMovingCarts = F::CartSim.HasMovingCarts();
	const bool bCanCache = pCache && !bSecondTest && !bMovingCarts && iType != PointTypeEnum::Direct && tTarget.m_nAimedHitbox != HITBOX_HEAD;

	if (bCanCache && pCache->m_iFlightState != FlightCacheStateEnum::Untested)
	{
		const bool bCacheApplies = pCache->m_iCachedSimTime == iSimTime
			|| (iType != PointTypeEnum::Air && pCache->m_iFlightState == FlightCacheStateEnum::Failed && pCache->m_iHitTick == -1 && iSimTime <= pCache->m_iCachedSimTime)
			|| (pCache->m_iFlightState == FlightCacheStateEnum::Failed && pCache->m_iHitTick > 0 && iSimTime >= pCache->m_iHitTick)
			|| (iType != PointTypeEnum::Air && pCache->m_iHitTick > 0 && pCache->m_iHitTick <= iSimTime);
		if (bCacheApplies)
		{
			if (pCache->m_iFlightState == FlightCacheStateEnum::Failed)
				return false;

			const int iTargetTick = pCache->m_iImpactTick + m_tInfo.m_iLaunchDelay;
			const Vec3& vTargetOrigin = !m_tInfo.m_iArmTime && !(m_tInfo.m_bIgnoreTiming && iFlags == PointFlagsEnum::Lob) && iTargetTick >= 0 && iTargetTick < int(m_vTargetPath.size())
				? m_vTargetPath[iTargetTick] : tTarget.m_vPos;
			if (!ValidateSplashImpact(m_tInfo, pCache->m_vImpactPos, pCache->m_vImpactNormal, vTargetOrigin, iType, pCache->m_iHitTick))
				return false;

			pCache->m_iFlightState = FlightCacheStateEnum::Verified;

			m_tProjInfo.m_vAng = pCache->m_vLaunchAng;
			m_tProjInfo.m_vPath = pCache->m_vPath;
			m_tProjInfo.m_vPath.push_back(pCache->m_vImpactPos);
			PROJ_COUNT(TestAnglesHit);
			return true;
		}
	}

	const bool bModifyTarget = iType == PointTypeEnum::Direct;
	struct RestoreTargetGuard_t
	{
		CBaseEntity* m_pEntity = nullptr;
		RestoreInfo_t m_tOriginal = {};
		~RestoreTargetGuard_t()
		{
			if (m_pEntity)
			{
				m_pEntity->SetAbsOrigin(m_tOriginal.m_vOrigin);
				m_pEntity->m_vecMins() = m_tOriginal.m_vMins;
				m_pEntity->m_vecMaxs() = m_tOriginal.m_vMaxs;
			}
		}
	} tRestoreGuard;
	Vec3 vTargetPos = tTarget.m_vPos;
	if (bModifyTarget)
	{
		tRestoreGuard.m_pEntity = tTarget.m_pEntity;
		tRestoreGuard.m_tOriginal = { tTarget.m_pEntity->GetAbsOrigin(), tTarget.m_pEntity->m_vecMins(), tTarget.m_pEntity->m_vecMaxs() };
		if (bTargetPath)
			vTargetPos = m_vTargetPath[0];
		tTarget.m_pEntity->SetAbsOrigin(vTargetPos);
		tTarget.m_pEntity->m_vecMins() = { std::clamp(tTarget.m_pEntity->m_vecMins().x, -24.f, 0.f), std::clamp(tTarget.m_pEntity->m_vecMins().y, -24.f, 0.f), tTarget.m_pEntity->m_vecMins().z };
		tTarget.m_pEntity->m_vecMaxs() = { std::clamp(tTarget.m_pEntity->m_vecMaxs().x, 0.f, 24.f), std::clamp(tTarget.m_pEntity->m_vecMaxs().y, 0.f, 24.f), tTarget.m_pEntity->m_vecMaxs().z };
	}

	int iSimFlags = ProjSimEnum::Redirect | ProjSimEnum::InitCheck | ProjSimEnum::PredictCmdNum | (Vars::Aimbot::General::NoSpread.Value ? ProjSimEnum::CorrectRandomAngles : ProjSimEnum::NoRandomAngles);
#ifdef SPLASH_DEBUG5
	if (Vars::Visuals::Trajectory::Override.Value)
	{
		if (Vars::Visuals::Trajectory::ForwardRedirect.Value)
			s_mTraceCount[__FUNCTION__": setup trace"]++;
	}
	else
	{
		switch (m_iWeaponID)
		{
		case TF_WEAPON_ROCKETLAUNCHER:
		case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
		case TF_WEAPON_PARTICLE_CANNON:
		case TF_WEAPON_RAYGUN:
		case TF_WEAPON_DRG_POMSON:
		case TF_WEAPON_FLAREGUN:
		case TF_WEAPON_FLAREGUN_REVENGE:
		case TF_WEAPON_COMPOUND_BOW:
		case TF_WEAPON_CROSSBOW:
		case TF_WEAPON_SHOTGUN_BUILDING_RESCUE:
		case TF_WEAPON_SYRINGEGUN_MEDIC:
			s_mTraceCount[__FUNCTION__": setup trace"]++;
		}
	}
	s_mTraceCount[std::format(__FUNCTION__": setup clip ({}, {})", iType, iFlags)]++;
#endif
	m_tProjInfo.Reset();
	if (!F::ProjSim.GetInfo(pLocal, pWeapon, vAngles, m_tProjInfo, iSimFlags))
	{
		if (bCanCache)
		{
			pCache->m_iFlightState = FlightCacheStateEnum::Failed;
			pCache->m_iCachedSimTime = iSimTime;
			pCache->m_iHitTick = -1;
		}
		return false;
	}
	if (m_iWeaponID == TF_WEAPON_LASER_POINTER) m_tProjInfo.m_vAng = Math::CalcAngle(m_tInfo.m_vLocalEye, vPoint);
	if (!F::ProjSim.Initialize(m_tProjInfo))
	{
		if (bCanCache)
		{
			pCache->m_iFlightState = FlightCacheStateEnum::Failed;
			pCache->m_iCachedSimTime = iSimTime;
			pCache->m_iHitTick = -1;
		}
		return false;
	}
	Vec3 vLaunchForward = {};
	Math::AngleVectors(m_tProjInfo.m_vAng, &vLaunchForward);

	CGameTrace trace = {};
	CBaseEntity* pSkip = (iType == PointTypeEnum::Direct ? (bWrangler ? m_pSentryGun->As<CBaseEntity>() : pLocal) : tTarget.m_pEntity);
	CTraceFilterCollideable filter(pSkip);
	filter.m_iPlayer = iType == PointTypeEnum::Direct ? PLAYER_DEFAULT : PLAYER_NONE;
	filter.m_iObject = iType != PointTypeEnum::Direct && bWrangler ? OBJECT_NONE : OBJECT_ALL;
	filter.m_bMisc = iType == PointTypeEnum::Direct;
	int nMask = MASK_SOLID;
	if (iType == PointTypeEnum::Direct && SDK::FriendlyFire())
	{
		switch (m_iWeaponID)
		{
		case TF_WEAPON_ROCKETLAUNCHER:
		case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
		case TF_WEAPON_PARTICLE_CANNON:
		case TF_WEAPON_DRG_POMSON:
		case TF_WEAPON_FLAREGUN:
		case TF_WEAPON_SYRINGEGUN_MEDIC:
			filter.m_iPlayer = PLAYER_ALL;
		}
	}
	F::ProjSim.SetupTrace(filter, nMask, pWeapon);

	CartPoseGuard_t tCartGuard;

#ifdef SPLASH_DEBUG4
	Vec3 vHull = m_tProjInfo.m_vHull.Max(1);
	G::BoxStorage.emplace_back(vPoint, -vHull, vHull, Vec3(), I::GlobalVars->curtime + 5.f, Color_t(0, 0, 0), Color_t(0, 0, 0, 0));
#endif

	if (!m_tProjInfo.m_flGravity && !F::ProjSim.m_bPhysics && !bTargetPath && !bSeam)
	{
		const Vec3 vStart = F::ProjSim.GetOrigin();
		const Vec3 vVel = F::ProjSim.GetVelocity();
		const Vec3 vEnd = vStart + vVel * TICKS_TO_TIME(iSimTime);
		if (bMovingCarts)
		{
			F::CartSim.PoseCarts(TICKS_TO_TIME(iSimTime + m_tInfo.m_iLaunchDelay) * 0.5f);
			SDK::TraceHull(vStart, vEnd, -m_tProjInfo.m_vHull, m_tProjInfo.m_vHull, nMask, &filter, &trace);
			if (trace.DidHit() && F::CartSim.IsMovingCart(trace.m_pEnt))
			{
				F::CartSim.PoseCarts(TICKS_TO_TIME(int(ceilf(trace.fraction * float(iSimTime))) + m_tInfo.m_iLaunchDelay));
				SDK::TraceHull(vStart, vEnd, -m_tProjInfo.m_vHull, m_tProjInfo.m_vHull, nMask, &filter, &trace);
			}
		}
		else
			SDK::TraceHull(vStart, vEnd, -m_tProjInfo.m_vHull, m_tProjInfo.m_vHull, nMask, &filter, &trace);

		CTraceFilterProjectileClearance clearanceFilter(filter, tTarget.m_pEntity);
		bool bClearanceHit = false;
		if (!TraceProjectileClearance(vStart, trace.DidHit() ? trace.endpos : vEnd, m_tProjInfo.m_vHull, nMask, clearanceFilter, trace, bClearanceHit))
			return false;

		const float flRadiusSqr = iType != PointTypeEnum::Direct ? powf(m_tProjInfo.m_flVelocity * TICK_INTERVAL + m_tProjInfo.m_vHull.z, 2) : std::numeric_limits<float>::max();
		const int iTimingTolerance = TIME_TO_TICKS(m_tInfo.m_flBoundsTime);

		if (!trace.DidHit())
		{
			bool bValid = iType == PointTypeEnum::Air && trace.endpos.DistToSqr(vPoint) < flRadiusSqr;
			if (bValid)
			{
				const int iTargetTick = iSimTime + m_tInfo.m_iLaunchDelay;
				const Vec3& vTargetOrigin = !m_tInfo.m_iArmTime && !(m_tInfo.m_bIgnoreTiming && iFlags == PointFlagsEnum::Lob)
					&& iTargetTick >= 0 && iTargetTick < int(m_vTargetPath.size()) ? m_vTargetPath[iTargetTick] : tTarget.m_vPos;
				bValid = ValidateSplashImpact(m_tInfo, trace.endpos, trace.plane.normal, vTargetOrigin, iType, iSimTime);
			}
			if (!bValid)
			{
				if (bCanCache && iType != PointTypeEnum::Air)
				{
					pCache->m_iFlightState = FlightCacheStateEnum::Failed;
					pCache->m_iCachedSimTime = iSimTime;
					pCache->m_iHitTick = -1;
				}
				return false;
			}

			m_tProjInfo.m_vPath.reserve(size_t(iSimTime) + 1);
			for (int k = 0; k < iSimTime; ++k)
				m_tProjInfo.m_vPath.push_back(vStart + vVel * TICKS_TO_TIME(k));
			if (bCanCache)
			{
				pCache->m_iFlightState = FlightCacheStateEnum::Verified;
				pCache->m_iCachedSimTime = iSimTime;
				pCache->m_iHitTick = iSimTime;
				pCache->m_iImpactTick = iSimTime;
				pCache->m_vImpactPos = trace.endpos;
				pCache->m_vImpactNormal = trace.plane.normal;
				pCache->m_vLaunchAng = m_tProjInfo.m_vAng;
				pCache->m_vPath = m_tProjInfo.m_vPath;
			}
			m_tProjInfo.m_vPath.push_back(trace.endpos);
			PROJ_COUNT(TestAnglesHit);
			return true;
		}

		const int n = std::clamp(int(ceilf(trace.fraction * float(iSimTime))), 1, iSimTime);
		bool bValid = false;
		bool bTarget = true;
		bool bGeometrySurfaceOk = false;
		switch (iType)
		{
		case PointTypeEnum::Direct:
			bTarget = trace.m_pEnt == tTarget.m_pEntity;
			bValid = bTarget && (iSimTime - n < iTimingTolerance);
			break;
		case PointTypeEnum::Geometry:
			bGeometrySurfaceOk = ValidSplashSurface(m_tInfo, trace) && trace.endpos.DistToSqr(vPoint) < flRadiusSqr;
			bValid = bGeometrySurfaceOk;
			break;
		case PointTypeEnum::Air:
			bValid = false;
			break;
		}

		if (!bValid)
		{
			if (bCanCache)
			{
				pCache->m_iFlightState = FlightCacheStateEnum::Failed;
				pCache->m_iCachedSimTime = iSimTime;
				pCache->m_iHitTick = n;
			}
			return false;
		}

		if (iType != PointTypeEnum::Direct)
		{
			const int iTargetTick = n + m_tInfo.m_iLaunchDelay;
			const Vec3& vTargetOrigin = !m_tInfo.m_iArmTime && !(m_tInfo.m_bIgnoreTiming && iFlags == PointFlagsEnum::Lob)
				&& iTargetTick >= 0 && iTargetTick < int(m_vTargetPath.size()) ? m_vTargetPath[iTargetTick] : tTarget.m_vPos;
			bValid = ValidateSplashImpact(m_tInfo, trace.endpos, trace.plane.normal, vTargetOrigin, iType, n);
			if (!bValid)
			{
				if (bCanCache && bGeometrySurfaceOk)
				{
					m_tProjInfo.m_vPath.reserve(size_t(n));
					for (int k = 0; k < n; ++k)
						m_tProjInfo.m_vPath.push_back(vStart + vVel * TICKS_TO_TIME(k));
					pCache->m_iFlightState = FlightCacheStateEnum::ImpactHit;
					pCache->m_iCachedSimTime = iSimTime;
					pCache->m_iHitTick = n;
					pCache->m_iImpactTick = n;
					pCache->m_vImpactPos = trace.endpos;
					pCache->m_vImpactNormal = trace.plane.normal;
					pCache->m_vLaunchAng = m_tProjInfo.m_vAng;
					pCache->m_vPath = m_tProjInfo.m_vPath;
				}
				return false;
			}
		}

		m_tProjInfo.m_vPath.reserve(size_t(n) + 1);
		for (int k = 0; k < n; ++k)
			m_tProjInfo.m_vPath.push_back(vStart + vVel * TICKS_TO_TIME(k));
		if (bCanCache)
		{
			pCache->m_iFlightState = FlightCacheStateEnum::Verified;
			pCache->m_iCachedSimTime = iSimTime;
			pCache->m_iHitTick = n;
			pCache->m_iImpactTick = n;
			pCache->m_vImpactPos = trace.endpos;
			pCache->m_vImpactNormal = trace.plane.normal;
			pCache->m_vLaunchAng = m_tProjInfo.m_vAng;
			pCache->m_vPath = m_tProjInfo.m_vPath;
		}
		if (iType == PointTypeEnum::Direct)
			trace.endpos = vStart + vVel * TICKS_TO_TIME(n);
		m_tProjInfo.m_vPath.push_back(trace.endpos);
		PROJ_COUNT(TestAnglesHit);
		return true;
	}

	if (!m_tProjInfo.m_flGravity && !bSeam)
	{
		SDK::TraceHull(m_tProjInfo.m_vPos, vPoint, -m_tProjInfo.m_vHull, m_tProjInfo.m_vHull, nMask, &filter, &trace);
#ifdef SPLASH_DEBUG5
		s_mTraceCount[__FUNCTION__": nograv trace"]++;
#endif
#ifdef SPLASH_DEBUG4
		G::LineStorage.emplace_back(std::pair<Vec3, Vec3>(m_tProjInfo.m_vPos, trace.endpos), I::GlobalVars->curtime + 5.f, Color_t(0, 0, 0));
#endif
		if (Math::FullFraction(m_tProjInfo.m_vPos, vPoint, trace) < 0.999f && trace.m_pEnt != tTarget.m_pEntity)
		{
			if (bCanCache)
			{
				pCache->m_iFlightState = FlightCacheStateEnum::Failed;
				pCache->m_iCachedSimTime = iSimTime;
				pCache->m_iHitTick = -1;
			}
			return false;
		}
	}

#ifdef SPLASH_DEBUG4
	G::BoxStorage.pop_back();
#endif

	bool bDidHit = false;
	bool bCacheUpdated = false;
	int iClearTicks = 0;
	if (iType != PointTypeEnum::Direct && !bMovingCarts && !F::ProjSim.m_bVPhysics && !bSeam)
	{
		while (iSimTime - iClearTicks > 4)
		{
			const int iAdvance = AdvanceClearFlight(m_tProjInfo, std::min(12, iSimTime - iClearTicks - 1), nMask, filter);
			if (!iAdvance)
				break;
			iClearTicks += iAdvance;
		}
	}
	Vec3 vNew = F::ProjSim.GetOrigin();
	int iTimingTolerance = TIME_TO_TICKS(m_tInfo.m_flBoundsTime);
	float flRadiusSqr = iType != PointTypeEnum::Direct ? powf(m_tProjInfo.m_flVelocity * TICK_INTERVAL + m_tProjInfo.m_vHull.z, 2) : std::numeric_limits<float>::max();

	for (int n = iClearTicks + 1; n <= iSimTime; n++)
	{
		F::ProjSim.RunTick(m_tProjInfo);

		if (bTargetPath && n + m_tInfo.m_iLaunchDelay < int(m_vTargetPath.size()))
		{
			vTargetPos = m_vTargetPath[n + m_tInfo.m_iLaunchDelay];
			tTarget.m_pEntity->SetAbsOrigin(vTargetPos);
		}
		if (bMovingCarts)
			F::CartSim.PoseCarts(TICKS_TO_TIME(n + m_tInfo.m_iLaunchDelay));

		Vec3 vOld = vNew; vNew = F::ProjSim.GetOrigin();
		SDK::TraceHull(vOld, vNew, -m_tProjInfo.m_vHull, m_tProjInfo.m_vHull, nMask, &filter, &trace);
#ifdef SPLASH_DEBUG5
		s_mTraceCount[__FUNCTION__": trace"]++;
#endif
#ifdef SPLASH_DEBUG4
		G::LineStorage.emplace_back(std::pair<Vec3, Vec3>(vOld, trace.endpos), I::GlobalVars->curtime + 5.f, Color_t(255, 0, 0));
#endif

		bool bHit = false;
		switch (iType)
		{
		case PointTypeEnum::Direct:
		case PointTypeEnum::Geometry:
			bHit = trace.DidHit(); break;
		case PointTypeEnum::Air:
			bHit = trace.DidHit() || (n == iSimTime && trace.endpos.DistToSqr(vPoint) < flRadiusSqr); break;
		}

		if (bHit)
		{
			bool bValid = false, bTarget = true;
			switch (iType)
			{
			case PointTypeEnum::Direct:
				bTarget = trace.m_pEnt == tTarget.m_pEntity, bValid = bTarget && iSimTime - n < iTimingTolerance; break;
			case PointTypeEnum::Geometry:
				bValid = ValidSplashSurface(m_tInfo, trace) && trace.endpos.DistToSqr(vPoint) < flRadiusSqr; break;
			case PointTypeEnum::Air:
				bValid = !trace.DidHit() && n == iSimTime; break;
			}

			const int iImpactTick = n;
			if (!bValid && bCanCache)
			{
				pCache->m_iFlightState = FlightCacheStateEnum::Failed;
				pCache->m_iCachedSimTime = iSimTime;
				pCache->m_iHitTick = n;
				bCacheUpdated = true;
			}

			if (bValid && !bSeam)
			{
				CTraceFilterProjectileClearance clearanceFilter(filter, tTarget.m_pEntity);
				for (size_t i = iClearTicks; i < m_tProjInfo.m_vPath.size(); i++)
				{
					if (bMovingCarts)
						F::CartSim.PoseCarts(TICKS_TO_TIME(int(i) + 1 + m_tInfo.m_iLaunchDelay));
					const Vec3& vEnd = i + 1 < m_tProjInfo.m_vPath.size() ? m_tProjInfo.m_vPath[i + 1] : trace.endpos;
					bool bClearanceHit = false;
					bValid = TraceProjectileClearance(m_tProjInfo.m_vPath[i], vEnd, m_tProjInfo.m_vHull, nMask, clearanceFilter, trace, bClearanceHit);
					if (!bValid || bClearanceHit)
						break;
				}
				if (bMovingCarts)
					F::CartSim.PoseCarts(TICKS_TO_TIME(n + m_tInfo.m_iLaunchDelay));
				if (!bValid && bCanCache)
				{
					pCache->m_iFlightState = FlightCacheStateEnum::Failed;
					pCache->m_iCachedSimTime = iSimTime;
					pCache->m_iHitTick = n;
					bCacheUpdated = true;
				}
			}

			if (bValid && iType != PointTypeEnum::Direct)
			{
				const int iTargetTick = iImpactTick + m_tInfo.m_iLaunchDelay;
				const Vec3& vTargetOrigin = !m_tInfo.m_iArmTime && !(m_tInfo.m_bIgnoreTiming && iFlags == PointFlagsEnum::Lob)
					&& iTargetTick >= 0 && iTargetTick < int(m_vTargetPath.size()) ? m_vTargetPath[iTargetTick] : tTarget.m_vPos;
				bValid = ValidateSplashImpact(m_tInfo, trace.endpos, trace.plane.normal, vTargetOrigin, iType, n);
#ifdef SPLASH_DEBUG5
				s_mTraceCount[__FUNCTION__": splash eye trace"]++;
#endif
#ifdef SPLASH_DEBUG4
				G::LineStorage.emplace_back(std::pair<Vec3, Vec3>(trace.endpos, vTargetOrigin + m_tInfo.m_vTargetEye), I::GlobalVars->curtime + 5.f, Color_t(255, 0, 255));
				G::BoxStorage.emplace_back(trace.endpos + m_tInfo.m_flNormalOffset * trace.plane.normal, -vHull, vHull, Vec3(), I::GlobalVars->curtime + 5.f, Color_t(255, 0, 255), Color_t(0, 0, 0, 0));
#endif
				if (!bValid && bCanCache)
				{
					pCache->m_iFlightState = FlightCacheStateEnum::ImpactHit;
					pCache->m_iCachedSimTime = iSimTime;
					pCache->m_iHitTick = n;
					pCache->m_iImpactTick = iImpactTick;
					pCache->m_vImpactPos = trace.endpos;
					pCache->m_vImpactNormal = trace.plane.normal;
					pCache->m_vLaunchAng = m_tProjInfo.m_vAng;
					pCache->m_vPath = m_tProjInfo.m_vPath;
					bCacheUpdated = true;
				}
			}

#ifdef SPLASH_DEBUG4
			if (bValid)
				G::BoxStorage.emplace_back(vPoint, -vHull, vHull, Vec3(), I::GlobalVars->curtime + 5.f, Color_t(0, 255, 0), Color_t(0, 0, 0, 0));
			else
				G::BoxStorage.emplace_back(vPoint, -vHull, vHull, Vec3(), I::GlobalVars->curtime + 5.f, Color_t(255, 0, 0), Color_t(0, 0, 0, 0));
#endif

			if (bValid)
			{
				if (tTarget.m_nAimedHitbox == HITBOX_HEAD)
				{
					if (bTarget && !bSecondTest)
						m_iHeadContactTick = n;
					if (!tTarget.m_pRecord)
						break;
					const Vec3 vRecordOffset = tTarget.m_pRecord->m_vOrigin - vTargetPos;
					const Vec3 vTraceOrigin = trace.endpos;
					const Vec3 vTraceEnd = vTraceOrigin + F::ProjSim.GetVelocity() * TICK_INTERVAL;
					if (!IsHeadshotHitbox(tTarget.m_pEntity, tTarget.m_pRecord, vRecordOffset, vTraceOrigin, vTraceEnd, vLaunchForward))
						break;
				}

				bDidHit = true;
				if (bCanCache)
				{
					pCache->m_iFlightState = FlightCacheStateEnum::Verified;
					pCache->m_iCachedSimTime = iSimTime;
					pCache->m_iHitTick = n;
					pCache->m_iImpactTick = iImpactTick;
					pCache->m_vImpactPos = trace.endpos;
					pCache->m_vImpactNormal = trace.plane.normal;
					pCache->m_vLaunchAng = m_tProjInfo.m_vAng;
					pCache->m_vPath = m_tProjInfo.m_vPath;
					bCacheUpdated = true;
				}
			}
			else if (bTarget && iType == PointTypeEnum::Direct && m_tInfo.m_iArmTime)
			{
				iSimTime = n + iTimingTolerance / 2;
				iType = PointTypeEnum::Geometry;
				filter.m_pSkip = tTarget.m_pEntity;
				filter.m_iPlayer = PLAYER_NONE;
				filter.m_bMisc = false;
				continue;
			}
			else
				break;

			if (iType == PointTypeEnum::Direct)
				trace.endpos = vNew;

			break;
		}
	}
	if (bCanCache && !bCacheUpdated && !(pCache->m_iHitTick > 0 && iSimTime < pCache->m_iHitTick))
	{
		pCache->m_iFlightState = FlightCacheStateEnum::Failed;
		pCache->m_iCachedSimTime = iSimTime;
		pCache->m_iHitTick = -1;
	}
	m_tProjInfo.m_vPath.push_back(trace.endpos);

	if (bDidHit)
	{
		PROJ_COUNT(TestAnglesHit);
	}

	return bDidHit;
}

bool CAimbotProjectile::HandlePoint(const Vec3& vOrigin, int iSimTime, float flPitch, float flYaw, float flTime, const Vec3& vPoint, uint8_t iType, uint8_t iFlags, Point_t* pCache)
{
	PROJ_ZONE(HandlePoint);
	PROJ_COUNT(HandlePoints);

	iSimTime -= m_tInfo.m_iLaunchDelay;
	const Vec3 vPlainAngles = { flPitch, flYaw, 0.f };
	if (!m_bBlockAimAnglesDraw && m_flAimAnglesSetTime != I::GlobalVars->curtime)
	{
		m_vAimAngles = vPlainAngles;
		m_flAimAnglesSetTime = I::GlobalVars->curtime;
	}

	bool bReturn = false;
	bool bTested = false;
	if (m_iWeaponID == TF_WEAPON_LASER_POINTER) // Check if we can even laser point there
	{
		CGameTrace trace;
		CTraceFilterHitscan filter(H::Entities.GetLocal());
		SDK::Trace(m_vShootPos, vPoint, MASK_SHOT, &filter, &trace);

		if (trace.m_pEnt != m_tInfo.m_pTarget->m_pEntity && trace.endpos.DistTo(vPoint) > 70.f)
			return false;
	}

	Vec3 vAngles; Aim(G::CurrentUserCmd->viewangles, vPlainAngles, vAngles);
	m_tInfo.m_pTarget->m_vPos = vOrigin;

	int iOriginalSimTime = iSimTime;
	if (m_tInfo.m_iArmTime && iType == PointTypeEnum::Geometry || m_tInfo.m_bIgnoreTiming && iFlags == PointFlagsEnum::Lob)
	{
		if (flTime > m_tInfo.m_flLifetime)
			return false;

		iSimTime = std::ceil(flTime / I::GlobalVars->interval_per_tick);
	}

#ifdef _DEBUG
	if (Vars::Aimbot::Projectile::HitChance.Value > 0.f && m_tInfo.m_pTarget && m_tInfo.m_pTarget->m_iTargetType == TargetEnum::Player
		&& (m_tMoveStorage.m_bNeuralGround || m_tMoveStorage.m_bNeuralAir))
	{
		const int iHorizon = std::max(iOriginalSimTime + m_tInfo.m_iLaunchDelay + m_tInfo.m_iPreRoll, 1);
		const auto [flSigmaXY, flSigmaZ] = F::MoveSim.GetUncertaintyAtTick(m_tMoveStorage, iHorizon);
		const float flTargetR = (iType == PointTypeEnum::Direct)
			? (m_tInfo.m_pTarget->m_nAimedHitbox == HITBOX_HEAD ? 8.f : 24.f)
			: std::max(m_tInfo.m_flRadius, 24.f);
		const float flProb = 100.f * (1.f - expf(-0.5f * (flTargetR * flTargetR) / std::max(flSigmaXY * flSigmaXY, 1.f)));
		if (flProb < Vars::Aimbot::Projectile::HitChance.Value)
			return false;
	}
#endif

	if (!m_tInfo.m_pProjectile
		? TestAngle(vPoint, vAngles, iSimTime, iType, iFlags, false, pCache)
		: TestAngle(m_tInfo.m_pProjectile, m_tInfo.m_vLocalEye, vPoint, vAngles, iSimTime, iType, iFlags, pCache && pCache->m_bSeam))
	{
		bReturn = bTested = true;
		m_iResult = 1;
		m_flTimeTo = flTime;
		const bool bDelayed = m_tInfo.m_iArmTime && iType != PointTypeEnum::Air;
		const int iHitTick = bDelayed || m_tProjInfo.m_vPath.empty() ? iOriginalSimTime : int(m_tProjInfo.m_vPath.size()) - 1;
		m_iHitSimTime = iHitTick + m_tInfo.m_iLaunchDelay;
	}
	else if (!bTested && !m_iResult && !m_tInfo.m_pProjectile && vAngles != vPlainAngles)
	{
		switch (m_iMethod)
		{
		case Vars::Aimbot::General::AimTypeEnum::Smooth:
		case Vars::Aimbot::General::AimTypeEnum::SmoothVelocity:
			if (Vars::Aimbot::General::AssistStrength.Value == 100.f)
				break;
			[[fallthrough]];
		case Vars::Aimbot::General::AimTypeEnum::Assistive:
		{
			PROJ_COUNT(SecondTests);
			if (TestAngle(vPoint, vPlainAngles, iSimTime, iType, iFlags, true, pCache))
			{
				bReturn = true;
				m_iResult = 2;
				m_flTimeTo = flTime;
			}
		}
		}
	}

	if (bReturn && m_bUpdate)
	{
		m_vPlainAngles = vPlainAngles;
		// We need to align the laser beam so we can hit airborne targets
		if (m_iWeaponID == TF_WEAPON_LASER_POINTER)
		{
			CGameTrace trace;
			CTraceFilterCollideable filter(m_pSentryGun);
			filter.m_iPlayer = PLAYER_NONE;

			Vec3 vForward; Math::AngleVectors(m_tProjInfo.m_vAng, &vForward);
			SDK::Trace(m_tInfo.m_vLocalEye, m_tInfo.m_vLocalEye + vForward * 10000.f, MASK_SHOT, &filter, &trace);

			m_vAngleTo = Math::CalcAngle(m_vShootPos, trace.endpos);
		}
		else m_vAngleTo = vAngles;

		m_vTarget = vPoint;
		m_vPredicted = vOrigin;

		m_vPlayerPath.clear(), m_vProjectilePath = m_tProjInfo.m_vPath;
		if (m_tMoveStorage.m_vPath.empty())
			return true;

		if (m_tInfo.m_iArmTime && iType != PointTypeEnum::Air)
		{
			int iCount = std::min(iOriginalSimTime + m_tInfo.m_iLaunchDelay + m_tInfo.m_iPreRoll + 1, int(m_tMoveStorage.m_vPath.size()));
			m_vPlayerPath.insert(m_vPlayerPath.end(), m_tMoveStorage.m_vPath.begin(), m_tMoveStorage.m_vPath.begin() + iCount);
		}
		else
		{
			size_t iCount = std::min(m_tProjInfo.m_vPath.size() + m_tInfo.m_iLaunchDelay + m_tInfo.m_iPreRoll, m_tMoveStorage.m_vPath.size());
			m_vPlayerPath.insert(m_vPlayerPath.end(), m_tMoveStorage.m_vPath.begin(), m_tMoveStorage.m_vPath.begin() + iCount);
			m_vPredicted = m_vPlayerPath.back();
		}
	}

	return bReturn && m_iResult == 1;
}

void CAimbotProjectile::ResetSolution()
{
	m_iResult = false;
	m_iHitSimTime = -1;
	m_vAngleTo = {};
	m_vTarget = {};
	m_vPredicted = {};
	m_vPlainAngles = {};
	m_flTimeTo = std::numeric_limits<float>::max();
	m_vPlayerPath.clear();
	m_vProjectilePath.clear();
	m_vBoxes.clear();
}

bool CAimbotProjectile::HandleDirect(DirectHistory_t& mDirectHistory)
{
	PROJ_ZONE(HandleDirect);

	bool bReturn = false;
	if (mDirectHistory.empty())
		return bReturn;

	auto it = mDirectHistory.begin();
	uint8_t iType = it->first;
	auto& vDirectHistory = it->second;

	if (F::ProjSim.m_bPhysics)
	{
		for (auto& tHistory : vDirectHistory)
		{
			if (I::EngineTrace->GetPointContents(tHistory.m_vPoint) & CONTENTS_WATER)
				tHistory.m_iPriority = COORD_EXTENT - tHistory.m_vPoint.z;
		}
	}
	std::stable_sort(vDirectHistory.begin(), vDirectHistory.end(), [&](const Direct_t& a, const Direct_t& b) -> bool
		{
			if (a.m_iPriority != b.m_iPriority)
				return a.m_iPriority < b.m_iPriority;
			return a.m_iSimtime < b.m_iSimtime;
		});

	const int iOldAimedHitbox = m_tInfo.m_pTarget ? m_tInfo.m_pTarget->m_nAimedHitbox : -1;
	bool bTriedHeadRefine = false;
	for (auto& tHistory : vDirectHistory)
	{
		if (m_tInfo.m_pTarget)
			m_tInfo.m_pTarget->m_nAimedHitbox = tHistory.m_bHead ? HITBOX_HEAD : -1;

		if (HandlePoint(tHistory.m_vOrigin, tHistory.m_iSimtime, tHistory.m_flPitch, tHistory.m_flYaw, tHistory.m_flTime, tHistory.m_vPoint, PointTypeEnum::Direct, iType))
		{
			bReturn = true;
			break;
		}

		if (tHistory.m_bHead && !bTriedHeadRefine && m_iHeadContactTick > 0 && !m_tInfo.m_pProjectile && !m_vTargetPath.empty())
		{
			bTriedHeadRefine = true;
			const auto& vMaxs = m_tInfo.m_pTarget->m_pEntity->m_vecMaxs();
			const auto& vMins = m_tInfo.m_pTarget->m_pEntity->m_vecMins();
			uint8_t iCalcFlags = CalculateFlagsEnum::Accuracy;
			if (iType == PointFlagsEnum::Lob)
				iCalcFlags |= CalculateFlagsEnum::LobAngle;

			auto fTryHeadPoint = [&](const Vec3& vTargetOrigin, int iTargetTick, const Vec3& vHeadOff) -> bool
				{
					Vec3 vPoint = vTargetOrigin + vHeadOff;
					if (Vars::Aimbot::Projectile::HuntsmanPullPoint.Value)
					{
						vPoint = PullPoint(vPoint, m_tInfo.m_vLocalEye, m_tInfo, vTargetOrigin, vMins - m_tInfo.m_vHull, vMaxs + m_tInfo.m_vHull);
						if (Vars::Aimbot::Projectile::HuntsmanPullNoZ.Value)
							vPoint.z = vTargetOrigin.z + vHeadOff.z;
					}
					Solution_t tSol;
					CalculateAngle(m_tInfo.m_vLocalEye, vPoint, iTargetTick - m_tInfo.m_iLaunchDelay, tSol, iCalcFlags, std::numeric_limits<int>::max());
					if (tSol.m_iCalculated != CalculateResultEnum::Good)
						return false;
					const int iSimTicks = std::max(iTargetTick, int(ceilf(tSol.m_flTime / TICK_INTERVAL)) + m_tInfo.m_iLaunchDelay);
					if (iSimTicks >= int(m_vTargetPath.size()))
						return false;
					return HandlePoint(vTargetOrigin, iSimTicks, tSol.m_flPitch, tSol.m_flYaw, tSol.m_flTime, vPoint, PointTypeEnum::Direct, iType);
				};

			int iContactTick = m_iHeadContactTick + m_tInfo.m_iLaunchDelay;
			for (int iIter = 0; iIter < 2 && iContactTick > 0 && iContactTick < int(m_vTargetPath.size()); iIter++)
			{
				if (fTryHeadPoint(m_vTargetPath[iContactTick], iContactTick, m_vHeadOffset))
				{
					bReturn = true;
					break;
				}
				if (m_iHeadContactTick <= 0 || m_iHeadContactTick + m_tInfo.m_iLaunchDelay == iContactTick)
					break;
				iContactTick = m_iHeadContactTick + m_tInfo.m_iLaunchDelay;
			}
			if (bReturn)
				break;

			const float flUpperZ = std::min(m_vHeadOffset.z + std::max(0.f, vMaxs.z - m_vHeadOffset.z) * 0.35f, vMaxs.z - 1.5f);
			if (flUpperZ > m_vHeadOffset.z + 0.25f)
			{
				const Vec3 vUpperOff = { m_vHeadOffset.x, m_vHeadOffset.y, flUpperZ };
				const int iUpperTick = (m_iHeadContactTick > 0 && m_iHeadContactTick + m_tInfo.m_iLaunchDelay < int(m_vTargetPath.size()))
					? m_iHeadContactTick + m_tInfo.m_iLaunchDelay
					: tHistory.m_iSimtime;
				const Vec3& vUpperOrigin = (iUpperTick >= 0 && iUpperTick < int(m_vTargetPath.size())) ? m_vTargetPath[iUpperTick] : tHistory.m_vOrigin;
				if (fTryHeadPoint(vUpperOrigin, iUpperTick, vUpperOff))
				{
					bReturn = true;
					break;
				}
			}
		}
	}
	if (!bReturn && m_iResult != 2 && m_tInfo.m_pTarget)
		m_tInfo.m_pTarget->m_nAimedHitbox = iOldAimedHitbox;

	mDirectHistory.erase(it);
	return bReturn;
}

bool CAimbotProjectile::HandleSplash(SplashHistory_t& mSplashHistory)
{
	PROJ_ZONE(HandleSplash);

	bool bReturn = false;
	if (mSplashHistory.empty())
		return bReturn;

	auto it = mSplashHistory.begin();
	uint8_t iType = it->first;
	auto& vSplashHistory = it->second;

	std::sort(vSplashHistory.begin(), vSplashHistory.end(), [&](const Splash_t& a, const Splash_t& b) -> bool
		{
			return a.m_flTimeTo < b.m_flTimeTo;
		});
	uint8_t iFlags = CalculateFlagsEnum::None;
	if (iType == PointFlagsEnum::Lob)
		iFlags |= CalculateFlagsEnum::LobAngle;
	SetupSplashPoints(vSplashHistory.front().m_vOrigin, m_vSplashPoints, iFlags);
	if (!m_vSplashPoints.empty())
	{
		iFlags |= CalculateFlagsEnum::Accuracy;
		std::vector<Point_t> vSolvedPoints = SolveSplashPoints(vSplashHistory.front().m_vOrigin, m_vSplashPoints, iFlags);
		std::vector<SplashCandidate_t> vCandidates = {};
		const bool bLob = iFlags & CalculateFlagsEnum::LobAngle;
		const bool bSort = !bLob || !m_tInfo.m_bIgnoreTiming;
		const bool bStationary = bSort && m_tInfo.m_iArmTime && vSplashHistory.size() > 1
			&& std::all_of(vSplashHistory.begin() + 1, vSplashHistory.end(), [&](const Splash_t& tHistory)
				{ return tHistory.m_vOrigin == vSplashHistory.front().m_vOrigin; });
		SplashRanking_t tRanking;
		(bStationary ? tRanking.m_vPoints : vCandidates).reserve(vSolvedPoints.size());
		float flLowestDistance = std::numeric_limits<float>::max();
		bool bFirst = true;
		for (auto& tHistory : vSplashHistory)
		{
			GetSplashPoints(tHistory.m_vOrigin, vSolvedPoints, tHistory.m_iSimtime, iFlags, bFirst, flLowestDistance, vCandidates, bStationary ? &tRanking : nullptr);
			bFirst = false;
			PROJ_COUNT_N(SplashPointsGenerated, int64_t(vCandidates.size()));

			for (const auto& tCand : vCandidates)
			{
				auto& tPoint = vSolvedPoints[size_t(tCand.m_iIndex)];
				if (tCand.m_flDistSqr > flLowestDistance)
					continue;
				tPoint.m_bStationaryTested = bStationary;
				if (HandlePoint(tHistory.m_vOrigin, tHistory.m_iSimtime, tPoint.m_tSolution.m_flPitch, tPoint.m_tSolution.m_flYaw, tPoint.m_tSolution.m_flTime, tPoint.m_vPoint, tPoint.m_iType, iType, &tPoint))
				{
					bReturn = true;
					flLowestDistance = tCand.m_flDistSqr;
				}
			}
			if (m_tInfo.m_bIgnoreTiming && iType == PointFlagsEnum::Lob)
				break;
			if (bReturn && flLowestDistance <= 1.f)
				break;
		}
	}

	mSplashHistory.erase(it);
	return bReturn;
}

int CAimbotProjectile::CanHit(Target_t& tTarget, CTFPlayer* pLocal, CTFWeaponBase* pWeapon, bool bUpdate)
{
	ProjTargetScope_t tProf(tTarget.m_pEntity->entindex(), tTarget.m_iTargetType, tTarget.m_nAimedHitbox, tTarget.m_flDistTo);
	PROJ_ZONE(CanHit);
	PROJ_COUNT(CanHits);
	if (!bUpdate)
		m_iResult = false;

	const bool bAccountPing = Vars::Aimbot::Projectile::AccountPing.Value;
	const bool bPlayerTarget = tTarget.m_pEntity->IsPlayer();
	const Vec3 vTargetOrigin = bAccountPing && bPlayerTarget ? GetLastNetworkedOrigin(tTarget.m_pEntity) : tTarget.m_pEntity->m_vecOrigin();

	if (!F::MoveSim.Initialize(tTarget.m_pEntity, m_tMoveStorage, true, true, false, bAccountPing && bPlayerTarget ? &vTargetOrigin : nullptr)
		&& tTarget.m_iTargetType == TargetEnum::Player)
		return false;

	m_tProjInfo.Reset();
	if (!F::ProjSim.GetInfo(pLocal, pWeapon, {}, m_tProjInfo, ProjSimEnum::NoRandomAngles | ProjSimEnum::PredictCmdNum))
		return false;

	m_tInfo = { pLocal, pWeapon, &tTarget };
	const int iTick = I::GlobalVars->tickcount;
	if (m_iFireSetupTick != iTick || m_pFireSetupLocal != pLocal || m_pFireSetupWeapon != m_tInfo.m_pWeapon
		|| m_iFireSetupWeaponID != m_iWeaponID || m_pFireSetupSpecial != F::ProjSim.m_pSpecial || m_pFireSetupProjectile != m_tInfo.m_pProjectile)
	{
		m_iFireSetupTick = iTick;
		m_pFireSetupLocal = pLocal;
		m_pFireSetupWeapon = m_tInfo.m_pWeapon;
		m_iFireSetupWeaponID = m_iWeaponID;
		m_pFireSetupSpecial = F::ProjSim.m_pSpecial;
		m_pFireSetupProjectile = m_tInfo.m_pProjectile;
		m_aFireSetupPrimed[0] = m_aFireSetupPrimed[1] = false;
	}
	m_vShootPos = pLocal->GetShootPos();
	// The sentrygun's rocket firing position is fixed based on its current angles, so its not quite correct when testing with different angles
	m_tInfo.m_vLocalEye = m_iWeaponID == TF_WEAPON_LASER_POINTER ? m_tProjInfo.m_vPos : m_vShootPos;
	m_tInfo.m_vTargetEye = tTarget.m_iTargetType == TargetEnum::Player
		? tTarget.m_pEntity->As<CTFPlayer>()->GetViewOffset() : tTarget.m_pEntity->GetOffset() / 2;
	m_tInfo.m_flLatency = bAccountPing ? GetLatency() : 0.f;
	tTarget.m_vPos = vTargetOrigin;

	Vec3 vVelocity = F::ProjSim.GetLaunchVelocity(m_tProjInfo);
	m_tInfo.m_flVelocity = vVelocity.Length();
	if (!(m_tInfo.m_flVelocity > 0.f) || !std::isfinite(m_tInfo.m_flVelocity))
		return false;
	m_tInfo.m_flDrag = GetDrag(m_tInfo.m_flVelocity, &m_tProjInfo, CalculateFlagsEnum::AccountDrag);
	m_tInfo.m_flLobDrag = GetDrag(m_tInfo.m_flVelocity, &m_tProjInfo, CalculateFlagsEnum::AccountDrag | CalculateFlagsEnum::LobAngle);
	m_tInfo.m_vAngFix = Math::VectorAngles(vVelocity);

	m_tInfo.m_vHull = m_tProjInfo.m_vHull.Min(3);
	m_tInfo.m_vProjectileHull = m_tProjInfo.m_vHull;
	m_tInfo.m_vOffset = m_tProjInfo.m_vPos - m_tInfo.m_vLocalEye; m_tInfo.m_vOffset.y *= -1;
	m_tInfo.m_flOffsetTime = m_tInfo.m_vOffset.Length() / m_tInfo.m_flVelocity;
	if (auto pSpecial = F::ProjSim.m_pSpecial)
	{
		m_tInfo.m_pSpecial = pSpecial;
		m_tInfo.m_flVelocity = pSpecial->m_flSpeed;
		m_tInfo.m_vAngFix = {};
		m_tInfo.m_vOffset = {};
		m_tInfo.m_flOffsetTime = 0.f;
		m_tInfo.m_vVelAdd = m_tProjInfo.m_vVelocityAdd;
		m_tInfo.m_flSpawnDist = pSpecial->m_flSpawnDist;
		m_tInfo.m_flSpawnHeight = pSpecial->m_flSpawnHeight;
		m_tInfo.m_flDrag = m_flSpecialDrag;
		m_tInfo.m_iLaunchDelay = m_iLaunchDelay;
	}

	m_tInfo.m_flGravity = m_tProjInfo.m_flGravity;
	m_tInfo.m_flLifetime = m_tProjInfo.m_flLifetime;
	m_tInfo.m_iSplashRestrict = !m_tInfo.m_flGravity ? Vars::Aimbot::Projectile::SplashRestrictDirect.Value : Vars::Aimbot::Projectile::SplashRestrictArc.Value;
	m_tInfo.m_flRadius = m_tInfo.m_pSpecial
		? (tTarget.m_iTargetType == TargetEnum::Player ? m_tInfo.m_pSpecial->m_flSplashRadius : m_tInfo.m_pSpecial->m_flBuildingRadius) * Vars::Aimbot::Projectile::SplashRadius.Value / 100
		: GetSplashRadius(pWeapon, pLocal, Vars::Aimbot::Projectile::SplashRadius.Value / 100);
	m_tInfo.m_flBoundsTime = tTarget.m_pEntity->GetSize().Length() / m_tInfo.m_flVelocity;
	m_tInfo.m_flRadiusTime = m_tInfo.m_flBoundsTime + m_tInfo.m_flRadius / m_tInfo.m_flVelocity;
	m_tInfo.m_iArmTime = ArmTicks(pLocal, pWeapon);
	m_tInfo.m_bStickyRadiusRamp = pWeapon->GetWeaponID() == TF_WEAPON_PIPEBOMBLAUNCHER
		&& m_tProjInfo.m_uType != FNV1A::Hash32Const("models/weapons/w_models/w_stickybomb2.mdl");
	m_tInfo.m_bAirOnly = pWeapon->GetWeaponID() == TF_WEAPON_FLAREGUN && AirSplash(pWeapon, m_tInfo);
	if (m_tInfo.m_bAirOnly)
	{
		m_tInfo.m_flRadius = SDK::AttribHookValue(TF_FLARE_DET_RADIUS, "mult_explosion_radius", pWeapon) * Vars::Aimbot::Projectile::SplashRadius.Value / 100;
		m_tInfo.m_flRadiusTime = m_tInfo.m_flBoundsTime + m_tInfo.m_flRadius / m_tInfo.m_flVelocity;
	}
	switch (pWeapon->GetWeaponID())
	{
	case TF_WEAPON_ROCKETLAUNCHER:
	case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
	case TF_WEAPON_PARTICLE_CANNON:
	case TF_WEAPON_LASER_POINTER:
	case TF_WEAPON_JAR:
	case TF_WEAPON_JAR_MILK:
		m_tInfo.m_flNormalOffset = 1.f;
	}
	m_tInfo.m_bIgnoreTiming = Vars::Aimbot::Projectile::LobAnglesUnderpredict.Value && m_tInfo.m_flRadius;



	Directs_t mDirects = GetDirects();
	Splashes_t vSplashes = GetSplashes();

	DirectHistory_t mDirectHistory = {};
	SplashHistory_t mSplashHistory = {};

	ProjScope_t tTickLoop(ProjZoneEnum::TickLoop);
	const float flMaxSimTime = F::MoveSim.GetMaxSimulationTime(Vars::Aimbot::Projectile::MaxSimulationTime.Value);
	int iMaxTime = TIME_TO_TICKS(std::min(m_tProjInfo.m_flLifetime, flMaxSimTime)) + m_tInfo.m_iLaunchDelay;
	const int iDirectOffsets = int(mDirects.size()), iSplashModes = int(vSplashes.size());
	int iLastTick = 0;
	const int iTargetServerChoke = bPlayerTarget ? GetTargetServerChoke(tTarget.m_pEntity) : 0;
	const int iPreRoll = bAccountPing ? std::clamp(iTargetServerChoke + TIME_TO_TICKS(m_tInfo.m_flLatency), 0, iMaxTime) : 0;
	m_tInfo.m_iPreRoll = iPreRoll;
	m_vTargetPath.clear();
	if (!iPreRoll)
		m_vTargetPath.push_back(tTarget.m_vPos);
	int iStationaryMinNextTick = -1;
	int aHeadGoodCount[2] = {};
	const float flTargetSizeLen = m_tInfo.m_pTarget->m_pEntity->GetSize().Length();
	const float flReachMargin = m_tInfo.m_flRadius + flTargetSizeLen + m_tInfo.m_vOffset.Length() + 16.f;
	const float flMaxProjDist = m_tInfo.m_flVelocity * (TICKS_TO_TIME(iMaxTime - m_tInfo.m_iLaunchDelay) + m_tInfo.m_flOffsetTime + m_tInfo.m_flRadiusTime);
	const float flV2 = m_tInfo.m_flVelocity * m_tInfo.m_flVelocity;
	for (int i = 1 - iPreRoll; i <= iMaxTime; i++)
	{
		iLastTick = i;
		if (!m_tMoveStorage.m_bFailed)
		{
			F::MoveSim.RunTick(m_tMoveStorage);
			tTarget.m_vPos = m_tMoveStorage.m_MoveData.m_vecAbsOrigin;
		}
		if (i >= 0)
			m_vTargetPath.push_back(tTarget.m_vPos);
		if (i < 0 || i < m_tInfo.m_iLaunchDelay)
			continue;

		if (m_tMoveStorage.m_bFailed)
		{
			if (i < iStationaryMinNextTick)
				continue;
		}
		else if (!m_tInfo.m_pSpecial && !Vars::Aimbot::Projectile::TimeOverride.Value && (i == m_tInfo.m_iLaunchDelay || ((i - m_tInfo.m_iLaunchDelay) & 7) == 0))
		{
			const int iRemTicks = iMaxTime - i;
			const float flRem = TICKS_TO_TIME(iRemTicks);
			const float flGroundCap = m_tMoveStorage.m_bCharging ? m_tMoveStorage.m_tPhysics.m_flChargeSpeed : std::max(m_tMoveStorage.m_MoveData.m_flMaxSpeed, 520.f);
			float flMaxXY = std::max(m_tMoveStorage.m_MoveData.m_vecVelocity.Length2D(), flGroundCap);
			if (m_tMoveStorage.m_tAir.m_iModel != MoveModelEnum::None)
				flMaxXY = std::min(flMaxXY + m_tMoveStorage.m_tPhysics.m_flAirCap * float(iRemTicks), m_tMoveStorage.m_tPhysics.m_flMaxVelocity);
			const float flMaxZDown = std::max(0.f, -m_tMoveStorage.m_MoveData.m_vecVelocity.z) * flRem + 0.5f * m_tMoveStorage.m_tPhysics.m_flGravity * flRem * flRem;
			const float flMaxZUp = std::max(0.f, m_tMoveStorage.m_MoveData.m_vecVelocity.z + m_tMoveStorage.m_tPhysics.m_flJumpVelocity) * flRem;
			const Vec3 vDelta = tTarget.m_vPos - m_tInfo.m_vLocalEye;
			const float flMinDist2D = std::max(0.f, vDelta.Length2D() - flMaxXY * flRem - flReachMargin);
			const float flMinDeltaZ = vDelta.z - flMaxZDown - flReachMargin;
			if (!m_tInfo.m_flGravity)
			{
				const float flMaxDeltaZ = vDelta.z + flMaxZUp + flReachMargin;
				const float flMinAbsZ = flMinDeltaZ > 0.f ? flMinDeltaZ : (flMaxDeltaZ < 0.f ? -flMaxDeltaZ : 0.f);
				if (flMinDist2D * flMinDist2D + flMinAbsZ * flMinAbsZ > flMaxProjDist * flMaxProjDist)
					break;
			}
			else
			{
				const float flGrav = m_tInfo.m_flGravity;
				if (flV2 * flV2 - flGrav * (flGrav * flMinDist2D * flMinDist2D + 2.f * flMinDeltaZ * flV2) < 0.f)
					break;
			}
		}

		bool bAnyReachable = false;
		int iMinNextTick = iMaxTime + 1;
		const bool bArmBlocked = m_tInfo.m_iArmTime && m_tInfo.m_iArmTime > (i - m_tInfo.m_iLaunchDelay) && !m_tMoveStorage.m_MoveData.m_vecVelocity.IsZero();
		if (bArmBlocked || (mDirects.empty() && m_tInfo.m_iArmTime > i - m_tInfo.m_iLaunchDelay))
			continue;
		if (!mDirects.empty())
		{
			for (auto it = mDirects.begin(); it != mDirects.end();)
			{
				const uint8_t iIndex = it->first;
				auto& tOffset = it->second;
				Vec3& vOffset = tOffset.m_vOffset;

				Vec3 vPoint = tTarget.m_vPos + vOffset;
				if (Vars::Aimbot::Projectile::HuntsmanPullPoint.Value && tOffset.m_bHead)
				{
					vPoint = PullPoint(vPoint, m_tInfo.m_vLocalEye, m_tInfo, tTarget.m_vPos, tTarget.m_pEntity->m_vecMins() - m_tInfo.m_vHull, tTarget.m_pEntity->m_vecMaxs() + m_tInfo.m_vHull);
					if (Vars::Aimbot::Projectile::HuntsmanPullNoZ.Value)
						vPoint.z = tTarget.m_vPos.z + vOffset.z;
				}

				uint8_t iRemaining = tOffset.m_iFlags;
				while (iRemaining)
				{
					uint8_t iType = iRemaining & -iRemaining;
					iRemaining &= ~iType;

					uint8_t iFlags = CalculateFlagsEnum::Accuracy;
					if (iType == PointFlagsEnum::Lob)
						iFlags |= CalculateFlagsEnum::LobAngle;
					int iTolerance = m_tInfo.m_bIgnoreTiming && iType == PointFlagsEnum::Lob ? std::numeric_limits<int>::max() : -1;

					Solution_t tSolution;
					switch (iType)
					{
					case PointFlagsEnum::Lob:
						if (ShouldLob(m_tMoveStorage, m_tInfo))
							goto end;
						tSolution.m_iCalculated = CalculateResultEnum::Bad; break;
					default: end:
						CalculateAngle(m_tInfo.m_vLocalEye, vPoint, i - m_tInfo.m_iLaunchDelay, tSolution, iFlags, iTolerance);
					}
					switch (tSolution.m_iCalculated)
					{
					case CalculateResultEnum::Good:
						mDirectHistory[iType].emplace_back(History_t(tTarget.m_vPos, i), tSolution.m_flPitch, tSolution.m_flYaw, tSolution.m_flTime, vPoint, iIndex, tOffset.m_bHead);
						if (tOffset.m_bHead && !m_tMoveStorage.m_MoveData.m_vecVelocity.IsZero(1.f))
						{
							const int iSlot = iType == PointFlagsEnum::Lob ? 1 : 0;
							if (++aHeadGoodCount[iSlot] < 3)
								break;
						}
						tOffset.m_iFlags &= ~iType;
						break;
					case CalculateResultEnum::Bad:
						tOffset.m_iFlags &= ~iType;
						break;
					case CalculateResultEnum::Time:
						if (m_tMoveStorage.m_bFailed)
						{
							const int iNeededTick = int(ceilf(tSolution.m_flTime / TICK_INTERVAL)) + m_tInfo.m_iLaunchDelay;
							if (iNeededTick <= iMaxTime)
							{
								bAnyReachable = true;
								iMinNextTick = std::min(iMinNextTick, std::max(i + 1, iNeededTick));
							}
						}
						break;
					}
				}

				if (!tOffset.m_iFlags)
					it = mDirects.erase(it);
				else
					++it;
			}
		}

		bool bHasSplashSol = false;
		uint8_t iLastSplashFlags = 0;
		Solution_t tLastSplashSol = {};
		const bool bBeforeArm = m_tInfo.m_iArmTime > i - m_tInfo.m_iLaunchDelay;
		if (bBeforeArm && !vSplashes.empty() && m_tMoveStorage.m_bFailed)
		{
			iMinNextTick = std::min(iMinNextTick, m_tInfo.m_iArmTime + m_tInfo.m_iLaunchDelay);
			bAnyReachable = iMinNextTick <= iMaxTime;
		}
		for (auto it = vSplashes.begin(); !bBeforeArm && it != vSplashes.end();)
		{
			uint8_t iFlags = CalculateFlagsEnum::AccountDrag;
			if (*it == PointFlagsEnum::Lob && !m_tInfo.m_bIgnoreTiming)
				iFlags |= CalculateFlagsEnum::LobAngle;

			Solution_t tSolution;
			if (bHasSplashSol && iFlags == iLastSplashFlags)
				tSolution = tLastSplashSol;
			else
			{
				CalculateAngle(m_tInfo.m_vLocalEye, tTarget.m_vPos, i - m_tInfo.m_iLaunchDelay, tSolution, iFlags);
				bHasSplashSol = true;
				iLastSplashFlags = iFlags;
				tLastSplashSol = tSolution;
			}
			if (tSolution.m_iCalculated == CalculateResultEnum::Bad)
			{
				if (mDirects.empty())
					it = vSplashes.erase(it);
				else
					++it;
				continue;
			}

			const float flTimeTo = tSolution.m_flTime - TICKS_TO_TIME(i - m_tInfo.m_iLaunchDelay);
			if (flTimeTo > m_tInfo.m_flRadiusTime)
			{
				if (m_tMoveStorage.m_bFailed && tSolution.m_flTime - TICKS_TO_TIME(iMaxTime - m_tInfo.m_iLaunchDelay) <= m_tInfo.m_flRadiusTime && (!m_tInfo.m_iArmTime || m_tInfo.m_iArmTime <= iMaxTime - m_tInfo.m_iLaunchDelay))
				{
					bAnyReachable = true;
					int iSplashTick = int(floorf((tSolution.m_flTime - m_tInfo.m_flRadiusTime) / TICK_INTERVAL)) + m_tInfo.m_iLaunchDelay;
					iMinNextTick = std::min(iMinNextTick, std::max(i + 1, iSplashTick));
				}
				++it;
				continue;
			}
			if (flTimeTo < -m_tInfo.m_flRadiusTime && (!m_tInfo.m_iArmTime || m_tInfo.m_iArmTime < (i - m_tInfo.m_iLaunchDelay)))
			{
				it = vSplashes.erase(it);
				continue;
			}
			if (*it == PointFlagsEnum::Lob && !ShouldLob(m_tMoveStorage, m_tInfo))
			{
				++it;
				continue;
			}

			mSplashHistory[*it].emplace_back(History_t(tTarget.m_vPos, i), fabsf(flTimeTo));
			if (m_tMoveStorage.m_bFailed)
			{
				bAnyReachable = true;
				iMinNextTick = i + 1;
			}
			++it;
		}

		if (mDirects.empty() && vSplashes.empty())
			break;
		if (m_tMoveStorage.m_bFailed)
		{
			if (!bAnyReachable)
				break;
			iStationaryMinNextTick = iMinNextTick;
		}
	}
	tTickLoop.Close();

	if (F::ProjProfiler.Active())
	{
		int iDirectHistory = 0, iSplashHistory = 0;
		for (auto& [_, vHistory] : mDirectHistory)
			iDirectHistory += int(vHistory.size());
		for (auto& [_, vHistory] : mSplashHistory)
			iSplashHistory += int(vHistory.size());
		tProf.SetSim(flMaxSimTime, iMaxTime, m_tMoveStorage.m_bFailed, m_tMoveStorage.m_bCached);
		tProf.SetLoop(iLastTick, iDirectOffsets, iSplashModes);
		tProf.SetHistory(iDirectHistory, iSplashHistory);
		PROJ_COUNT_N(DirectPoints, iDirectHistory);
		PROJ_COUNT_N(SplashHistory, iSplashHistory);
	}

	if (bUpdate)
		ResetSolution();
	m_bUpdate = bUpdate;
	if (!m_tInfo.m_flRadius || Vars::Aimbot::Projectile::SplashPrediction.Value < Vars::Aimbot::Projectile::SplashPredictionEnum::Prefer)
		goto direct;
	else
		goto splash;
	while (!mDirectHistory.empty() || !mSplashHistory.empty())
	{
direct: if (HandleDirect(mDirectHistory)) break;
splash: if (HandleSplash(mSplashHistory)) break;
	}
	if (!m_bBestPlayerPathSet) 
	{
		if (tTarget.m_pEntity && !tTarget.m_pEntity->GetAbsVelocity().IsZero(10.f))
			m_vBestPlayerPath = m_tMoveStorage.m_vPath;
		m_bBestPlayerPathSet = true;
	}
	if (!F::AimbotGlobal.ShouldAimAtAngle(m_vAngleTo))
		return false;
	if (!bUpdate)
		return m_iResult;

	tTarget.m_vPos = m_vTarget;
	tTarget.m_vAngleTo = m_vAngleTo;

	bool bMain = m_iResult == 1;
	bool bAny = m_iResult;
	if (bAny && (Vars::Colors::BoundHitboxEdge.Value.a || Vars::Colors::BoundHitboxFace.Value.a || Vars::Colors::BoundHitboxEdgeIgnoreZ.Value.a || Vars::Colors::BoundHitboxFaceIgnoreZ.Value.a))
	{
		float flProjectileTime = 0.f, flTargetTime = 0.f;
		bool bBox = Vars::Visuals::Hitbox::BoundsEnabled.Value & Vars::Visuals::Hitbox::BoundsEnabledEnum::OnShot;
		bool bPoint = Vars::Visuals::Hitbox::BoundsEnabled.Value & Vars::Visuals::Hitbox::BoundsEnabledEnum::AimPoint;
		bool bTimed = !Vars::Visuals::Prediction::PlayerDrawDuration.Value;
		if (bTimed)
		{
			flProjectileTime = TICKS_TO_TIME(m_vProjectilePath.size());
			flTargetTime = m_tMoveStorage.m_bFailed ? flProjectileTime : TICKS_TO_TIME(m_vPlayerPath.size());
		}
		if (bBox)
		{
			float flDuration = bTimed ? flTargetTime : Vars::Visuals::Hitbox::DrawDuration.Value;
			if (Vars::Colors::BoundHitboxEdgeIgnoreZ.Value.a || Vars::Colors::BoundHitboxFaceIgnoreZ.Value.a)
				m_vBoxes.emplace_back(m_vPredicted, tTarget.m_pEntity->m_vecMins(), tTarget.m_pEntity->m_vecMaxs(), Vec3(), I::GlobalVars->curtime + flDuration, Vars::Colors::BoundHitboxEdgeIgnoreZ.Value, Vars::Colors::BoundHitboxFaceIgnoreZ.Value);
			if (Vars::Colors::BoundHitboxEdge.Value.a || Vars::Colors::BoundHitboxFace.Value.a)
				m_vBoxes.emplace_back(m_vPredicted, tTarget.m_pEntity->m_vecMins(), tTarget.m_pEntity->m_vecMaxs(), Vec3(), I::GlobalVars->curtime + flDuration, Vars::Colors::BoundHitboxEdge.Value, Vars::Colors::BoundHitboxFace.Value, true);
		}
		if (bMain && bPoint)
		{
			float flDuration = bTimed ? flProjectileTime : Vars::Visuals::Hitbox::DrawDuration.Value;
			if (Vars::Colors::BoundHitboxEdgeIgnoreZ.Value.a || Vars::Colors::BoundHitboxFaceIgnoreZ.Value.a)
				m_vBoxes.emplace_back(m_vTarget, Vec3::Get(-1), Vec3::Get(1), Vec3(), I::GlobalVars->curtime + flDuration, Vars::Colors::BoundHitboxEdgeIgnoreZ.Value, Vars::Colors::BoundHitboxFaceIgnoreZ.Value);
			if (Vars::Colors::BoundHitboxEdge.Value.a || Vars::Colors::BoundHitboxFace.Value.a)
				m_vBoxes.emplace_back(m_vTarget, Vec3::Get(-1), Vec3::Get(1), Vec3(), I::GlobalVars->curtime + flDuration, Vars::Colors::BoundHitboxEdge.Value, Vars::Colors::BoundHitboxFace.Value, true);
		}
	}

	return m_iResult;
}



bool CAimbotProjectile::Aim(const Vec3& vCurAngle, const Vec3& vToAngle, Vec3& vOut)
{
	if (Vec3* pHoldAngle = F::Ticks.GetShootAngle())
	{
		vOut = *pHoldAngle;
		return true;
	}

	return F::AimbotGlobal.CalculateAimAngle(vCurAngle, vToAngle, vOut, m_iMethod,
		m_iMethod != Vars::Aimbot::General::AimTypeEnum::Silent || F::AntiCheatCompatibility.Active());
}

static bool UsesDelayedThrowAngles(int iWeaponID)
{
	switch (iWeaponID)
	{
	case TF_WEAPON_CLEAVER:
	case TF_WEAPON_JAR:
	case TF_WEAPON_JAR_MILK:
	case TF_WEAPON_JAR_GAS:
	case TF_WEAPON_BAT_WOOD:
	case TF_WEAPON_BAT_GIFTWRAP:
		return true;
	default:
		return false;
	}
}

// assume angle calculated outside with other overload
void CAimbotProjectile::Aim(CUserCmd* pCmd, Vec3& vAngles)
{
	bool bUnsure = F::Ticks.IsTimingUnsure();
	switch (m_iMethod)
	{
	case Vars::Aimbot::General::AimTypeEnum::Plain:
		if (G::Attacking != 1 && !bUnsure)
			break;
		[[fallthrough]];
	case Vars::Aimbot::General::AimTypeEnum::Smooth:
	case Vars::Aimbot::General::AimTypeEnum::SmoothVelocity:
	case Vars::Aimbot::General::AimTypeEnum::Assistive:
		pCmd->viewangles = vAngles;
		I::EngineClient->SetViewAngles(vAngles);
		break;
	case Vars::Aimbot::General::AimTypeEnum::Silent:
		if (UsesDelayedThrowAngles(m_iWeaponID) && G::Throwing)
		{
			SDK::FixMovement(pCmd, vAngles);
			pCmd->viewangles = vAngles;
			G::PSilentAngles = false;
			G::SilentAngles = true;
			m_vThrowAim = vAngles;
			m_iThrowAimCommand = pCmd->command_number;
			break;
		}
		if (G::Attacking == 1 || bUnsure || m_iWeaponID == TF_WEAPON_FLAMETHROWER || m_iWeaponID == TF_WEAPON_LASER_POINTER)
		{
			SDK::FixMovement(pCmd, vAngles);
			pCmd->viewangles = vAngles;
			G::PSilentAngles = true;
		}
		break;
	case Vars::Aimbot::General::AimTypeEnum::LegitForBots:
	{
		auto pLocal = H::Entities.GetLocal();
		if (pLocal && G::AimTarget.m_iEntIndex)
		{
			F::BotUtils.AimLegit(pLocal, pCmd, G::AimTarget.m_iEntIndex, vAngles);
			vAngles = pCmd->viewangles;
			if (G::AimbotSteering)
				return;
			Vec3 vOldView = I::EngineClient->GetViewAngles();
			Vec3 vDelta = vAngles.DeltaAngle(vOldView);
			if (std::fabs(vDelta.x) > 0.01f || std::fabs(vDelta.y) > 0.01f || std::fabs(vDelta.z) > 0.01f)
				G::AimbotSteering = true;
		}
		break;
	}
	case Vars::Aimbot::General::AimTypeEnum::Locking:
		SDK::FixMovement(pCmd, vAngles);
		pCmd->viewangles = vAngles;
		G::SilentAngles = true;
	}
}

static inline void CancelShot(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd, int& iLastTickCancel)
{
	switch (pWeapon->GetWeaponID())
	{
	case TF_WEAPON_COMPOUND_BOW:
	{
		pCmd->buttons |= IN_ATTACK2;
		pCmd->buttons &= ~IN_ATTACK;
		break;
	}
	case TF_WEAPON_CANNON:
	case TF_WEAPON_PIPEBOMBLAUNCHER:
	{
		for (int i = 0; i < MAX_WEAPONS; i++)
		{
			auto pSwap = pLocal->GetWeaponFromSlot(i);
			if (!pSwap || pSwap == pWeapon || !pSwap->CanBeSelected())
				continue;

			pCmd->weaponselect = pSwap->entindex();
			iLastTickCancel = pWeapon->entindex();
			break;
		}
	}
	}
}

static inline void DrawVisuals(int iResult, Target_t& tTarget, std::vector<Vec3>& vPlayerPath, std::vector<Vec3>& vProjectilePath, std::vector<DrawBox_t>& vBoxes)
{
	if (iResult == 1)
	{
		if (G::Attacking == 1)
		{
			G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount };
			G::AimPoint = { tTarget.m_vPos, I::GlobalVars->tickcount };
		}
		else
		{
			G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount, 0 };
			G::AimPoint = { tTarget.m_vPos, I::GlobalVars->tickcount, 0 };
		}
	}

	if (G::Attacking == 1 || iResult != 1 || !Vars::Aimbot::General::AutoShoot.Value || Vars::Debug::Info.Value)
	{
		bool bPlayerPath = Vars::Visuals::Prediction::PlayerPath.Value;
		bool bProjectilePath = Vars::Visuals::Prediction::ProjectilePath.Value && (G::Attacking == 1 || Vars::Debug::Info.Value) && iResult == 1;
		bool bBoxes = Vars::Visuals::Hitbox::BoundsEnabled.Value & (Vars::Visuals::Hitbox::BoundsEnabledEnum::OnShot | Vars::Visuals::Hitbox::BoundsEnabledEnum::AimPoint);
		bool bRealPath = Vars::Visuals::Prediction::RealPath.Value && iResult == 1;
		if (bPlayerPath || bProjectilePath || bBoxes || bRealPath)
		{
			G::PathStorage.clear();
			G::BoxStorage.clear();
			G::LineStorage.clear();

			if (bPlayerPath)
			{
				float flDuration = Vars::Visuals::Prediction::PlayerDrawDuration.Value;
				if (Vars::Colors::PlayerPathIgnoreZ.Value.a)
					G::PathStorage.emplace_back(vPlayerPath, !flDuration ? -int(vPlayerPath.size()) : I::GlobalVars->curtime + flDuration, Vars::Colors::PlayerPathIgnoreZ.Value, Vars::Visuals::Prediction::PlayerPath.Value);
				if (Vars::Colors::PlayerPath.Value.a)
					G::PathStorage.emplace_back(vPlayerPath, !flDuration ? -int(vPlayerPath.size()) : I::GlobalVars->curtime + flDuration, Vars::Colors::PlayerPath.Value, Vars::Visuals::Prediction::PlayerPath.Value, true);
			}
			if (bProjectilePath)
			{
				float flDuration = Vars::Visuals::Prediction::ProjectileDrawDuration.Value;
				if (Vars::Colors::ProjectilePathIgnoreZ.Value.a)
					G::PathStorage.emplace_back(vProjectilePath, !flDuration ? -int(vProjectilePath.size()) - TIME_TO_TICKS(F::Backtrack.GetReal()) : I::GlobalVars->curtime + flDuration, Vars::Colors::ProjectilePathIgnoreZ.Value, Vars::Visuals::Prediction::ProjectilePath.Value);
				if (Vars::Colors::ProjectilePath.Value.a)
					G::PathStorage.emplace_back(vProjectilePath, !flDuration ? -int(vProjectilePath.size()) - TIME_TO_TICKS(F::Backtrack.GetReal()) : I::GlobalVars->curtime + flDuration, Vars::Colors::ProjectilePath.Value, Vars::Visuals::Prediction::ProjectilePath.Value, true);
			}
			if (bBoxes)
				G::BoxStorage.insert(G::BoxStorage.end(), vBoxes.begin(), vBoxes.end());
			if (bRealPath)
				F::Aimbot.Store(tTarget.m_pEntity, vPlayerPath.size());
		}
	}
}

void CAimbotProjectile::LogShot(const Target_t& tTarget, const CUserCmd* pCmd)
{
	if (G::Attacking != 1 || tTarget.m_iTargetType != TargetEnum::Player
		|| m_tInfo.m_pTarget != &tTarget || m_iHitSimTime < 0 || m_tMoveStorage.m_vPath.empty())
		return;

	auto pTarget = tTarget.m_pEntity->As<CTFPlayer>();
	const bool bAccountPing = Vars::Aimbot::Projectile::AccountPing.Value;
	const int iChoke = H::Entities.GetChoke(pTarget->entindex());
	const int iLatencyTicks = TIME_TO_TICKS(m_tInfo.m_flLatency);
	const int iHorizon = m_iHitSimTime + m_tInfo.m_iPreRoll;
	const int iStartTick = TIME_TO_TICKS(pTarget->m_flSimulationTime());
	const int iServerTick = I::ClientState->m_ClockDriftMgr.m_nServerTick;
	const bool bHasPathSample = iHorizon >= 0 && iHorizon < int(m_tMoveStorage.m_vPath.size());
	const Vec3 vPredicted = bHasPathSample ? m_tMoveStorage.m_vPath[iHorizon] : m_vPredicted;
	const bool bHasProjectileEnd = !m_vProjectilePath.empty();
	const Vec3 vProjectileEnd = bHasProjectileEnd ? m_vProjectilePath.back() : Vec3{};

	if (Vars::Debug::Logging.Value)
	{
		const auto& vStart = m_tMoveStorage.m_vPath.front();
		const auto& vVelocity = pTarget->GetAbsVelocity();
		const auto& vAngles = pCmd->viewangles;
		const auto pNetChan = I::EngineClient->GetNetChannelInfo();
		const auto& tAir = m_tMoveStorage.m_tAir;
		const auto& tGround = m_tMoveStorage.m_tGround;

		SDK::Output("Projectile prediction", std::format(
			"shot cmd={} weapon={} item={} target={} server_tick={} target_tick={} expected_tick={} "
			"hit_ticks={} launch_ticks={} latency_ticks={} account_ping={} out_ms={:.1f} packet_age_ms={:.1f} choke={} cmd_choke={} anticipated_choke={} throwing={} "
			"ground={} air_model={} air_turn={:.2f} air_conf={:.2f} ground_model={} ground_turn={:.2f} ground_conf={:.2f} "
			"start=({:.1f},{:.1f},{:.1f}) velocity=({:.1f},{:.1f},{:.1f}) predicted=({:.1f},{:.1f},{:.1f}) "
			"aim=({:.1f},{:.1f},{:.1f}) angles=({:.2f},{:.2f}) projectile_end=({:.1f},{:.1f},{:.1f}) projectile_samples={} raw_sample={}",
			pCmd->command_number, m_iWeaponID, m_tInfo.m_pWeapon->m_iItemDefinitionIndex(), pTarget->entindex(), iServerTick, iStartTick, iStartTick + iHorizon,
			m_iHitSimTime, m_tInfo.m_iLaunchDelay, iLatencyTicks, bAccountPing,
			pNetChan ? pNetChan->GetLatency(FLOW_OUTGOING) * 1000.f : 0.f, pNetChan ? pNetChan->GetTimeSinceLastReceived() * 1000.f : 0.f,
			iChoke, I::ClientState->chokedcommands, F::Backtrack.GetAnticipatedChoke(), G::Throwing,
			pTarget->IsOnGround(), tAir.m_iModel, tAir.m_flTurn, tAir.m_flConfidence, tGround.m_iModel, tGround.m_flTurn, tGround.m_flConfidence,
			vStart.x, vStart.y, vStart.z, vVelocity.x, vVelocity.y, vVelocity.z, vPredicted.x, vPredicted.y, vPredicted.z,
			tTarget.m_vPos.x, tTarget.m_vPos.y, tTarget.m_vPos.z, vAngles.x, vAngles.y,
			vProjectileEnd.x, vProjectileEnd.y, vProjectileEnd.z, m_vProjectilePath.size(), bHasPathSample).c_str());
	}

	if (bHasPathSample && iHorizon > 0)
	{
#ifdef _DEBUG
		uint32_t uSteamId32 = 0;
		player_info_t tPlayerInfo = {};
		if (I::EngineClient && I::EngineClient->GetPlayerInfo(pTarget->entindex(), &tPlayerInfo))
			uSteamId32 = tPlayerInfo.friendsID;

		bool bHasSpread = false;
		if (!Vars::Aimbot::General::NoSpread.Value && m_tInfo.m_pWeapon)
		{
			switch (m_iWeaponID)
			{
			case TF_WEAPON_SYRINGEGUN_MEDIC:
			case TF_WEAPON_GRENADELAUNCHER:
			case TF_WEAPON_PIPEBOMBLAUNCHER:
			case TF_WEAPON_CANNON:
				bHasSpread = true;
				break;
			case TF_WEAPON_ROCKETLAUNCHER:
				if (m_tInfo.m_pWeapon->m_iItemDefinitionIndex() == Soldier_m_TheBeggarsBazooka)
					bHasSpread = true;
				break;
			default:
				if (m_tInfo.m_pWeapon->GetWeaponSpread() > 0.f)
					bHasSpread = true;
				break;
			}
		}

		const bool bNeuralUsed = m_tMoveStorage.m_bNeuralGround || m_tMoveStorage.m_bNeuralAir;
#endif
		if (m_vShotDiagnostics.size() >= 64)
			m_vShotDiagnostics.pop_front();
		m_vShotDiagnostics.push_back({ pTarget->GetRefEHandle(), pCmd->command_number, iStartTick + iHorizon,
			iServerTick, std::max(iServerTick, iStartTick + iHorizon) + TIME_TO_TICKS(1.f), vPredicted, vProjectileEnd, bHasProjectileEnd
#ifdef _DEBUG
			, uSteamId32, iStartTick, bHasSpread, bNeuralUsed
#endif
		});
	}
}

void CAimbotProjectile::UpdateShotDiagnostics()
{
	const int iServerTick = I::ClientState->m_ClockDriftMgr.m_nServerTick;
	std::erase_if(m_vShotDiagnostics, [&](const ShotDiagnostic_t& tShot)
	{
		if (iServerTick < tShot.m_iServerTick)
			return true;
		auto pEntity = I::ClientEntityList->GetClientEntityFromHandle(tShot.m_hTarget);
		auto pTarget = pEntity ? pEntity->As<CTFPlayer>() : nullptr;
		if (!pTarget || iServerTick > tShot.m_iExpireTick)
		{
			if (Vars::Debug::Logging.Value)
			{
				SDK::Output("Projectile prediction", std::format("sample cmd={} expected_tick={} unavailable={} server_tick={}",
					tShot.m_iCommand, tShot.m_iTargetTick, pTarget ? "timeout" : "target_gone", iServerTick).c_str());
			}
			return true;
		}

		const int iActualTick = TIME_TO_TICKS(pTarget->m_flSimulationTime());
		if (!pTarget->IsAlive())
		{
			if (Vars::Debug::Logging.Value && iActualTick < tShot.m_iTargetTick)
				return false;

#ifdef _DEBUG
		ShotFeedback_t tFeedback = {};
			tFeedback.m_iEntIndex = pTarget->entindex();
			tFeedback.m_uSteamId32 = tShot.m_uSteamId32;
			tFeedback.m_iStartTick = tShot.m_iStartTick;
			tFeedback.m_iTargetTick = tShot.m_iTargetTick;
			tFeedback.m_iLateTicks = iActualTick - tShot.m_iTargetTick;
			tFeedback.m_vPredicted = tShot.m_vPredicted;
			tFeedback.m_vActual = GetLastNetworkedOrigin(pTarget);
			tFeedback.m_flHullGap = -1.f;
			tFeedback.m_bTargetAlive = false;
			tFeedback.m_bHasSpread = tShot.m_bHasSpread;
			tFeedback.m_bNeuralUsed = tShot.m_bNeuralUsed;
			F::NeuralPred.RecordShotFeedback(tFeedback);
#endif
			return true;
		}

		if (pTarget->IsDormant() || iActualTick < tShot.m_iTargetTick)
			return false;

		const Vec3 vActual = GetLastNetworkedOrigin(pTarget);
		const Vec3 vError = vActual - tShot.m_vPredicted;
		const auto& vVelocity = pTarget->GetAbsVelocity();
		const float flSpeed = vVelocity.Length2D();
		const float flAlong = flSpeed > 0.01f ? (vError.x * vVelocity.x + vError.y * vVelocity.y) / flSpeed : 0.f;
		const float flSide = flSpeed > 0.01f ? (vError.y * vVelocity.x - vError.x * vVelocity.y) / flSpeed : vError.Length2D();
		const auto& vMins = pTarget->m_vecMins();
		const auto& vMaxs = pTarget->m_vecMaxs();
		const Vec3 vEndOffset = tShot.m_vProjectileEnd - vActual;
		const Vec3 vNearest = { std::clamp(vEndOffset.x, vMins.x, vMaxs.x), std::clamp(vEndOffset.y, vMins.y, vMaxs.y), std::clamp(vEndOffset.z, vMins.z, vMaxs.z) };
		const float flHullGap = tShot.m_bHasProjectileEnd ? vEndOffset.DistTo(vNearest) : -1.f;
		if (Vars::Debug::Logging.Value)
		{
			SDK::Output("Projectile prediction", std::format(
				"sample cmd={} expected_tick={} actual_tick={} late_ticks={} server_tick={} ground={} alive={} choke={} "
				"actual=({:.1f},{:.1f},{:.1f}) velocity=({:.1f},{:.1f},{:.1f}) error=({:+.1f},{:+.1f},{:+.1f}) "
				"along={:+.1f} side={:+.1f} vertical={:+.1f} total={:.1f} estimated_along_ticks={:+.1f} predicted_end_hull_gap={:.1f}",
				tShot.m_iCommand, tShot.m_iTargetTick, iActualTick, iActualTick - tShot.m_iTargetTick, iServerTick,
				pTarget->IsOnGround(), pTarget->IsAlive(), H::Entities.GetChoke(pTarget->entindex()), vActual.x, vActual.y, vActual.z,
				vVelocity.x, vVelocity.y, vVelocity.z, vError.x, vError.y, vError.z, flAlong, flSide, vError.z, vError.Length(),
				flSpeed > 0.01f ? flAlong / (flSpeed * TICK_INTERVAL) : 0.f, flHullGap).c_str());
		}

#ifdef _DEBUG
			ShotFeedback_t tFeedback = {};
		tFeedback.m_iEntIndex = pTarget->entindex();
		tFeedback.m_uSteamId32 = tShot.m_uSteamId32;
		tFeedback.m_iStartTick = tShot.m_iStartTick;
		tFeedback.m_iTargetTick = tShot.m_iTargetTick;
		tFeedback.m_iLateTicks = iActualTick - tShot.m_iTargetTick;
		tFeedback.m_vPredicted = tShot.m_vPredicted;
		tFeedback.m_vActual = vActual;
		tFeedback.m_flHullGap = flHullGap;
		tFeedback.m_bTargetAlive = pTarget->IsAlive();
		tFeedback.m_bHasSpread = tShot.m_bHasSpread;
		tFeedback.m_bOccluded = false;
		tFeedback.m_bNeuralUsed = tShot.m_bNeuralUsed;
		tFeedback.m_bHitEvent = flHullGap == 0.f;
		tFeedback.m_flTargetEyeYaw = pTarget->m_angEyeAnglesY();
		F::NeuralPred.RecordShotFeedback(tFeedback);
#endif
		return true;
	});
}

bool CAimbotProjectile::RunMain(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	static int iStaticAimType = Vars::Aimbot::General::AimType.Value;
	const int iLastAimType = iStaticAimType;
	const int iRealAimType = Vars::Aimbot::General::AimType.Value;

	switch (m_iWeaponID)
	{
	case TF_WEAPON_LASER_POINTER:
		if (!G::CanPrimaryAttack)
			return false;
	case TF_WEAPON_COMPOUND_BOW:
	case TF_WEAPON_PIPEBOMBLAUNCHER:
	case TF_WEAPON_CANNON:
		if (!Vars::Aimbot::General::AutoShoot.Value && G::Attacking && !iRealAimType && iLastAimType)
			Vars::Aimbot::General::AimType.Value = iLastAimType;
		break;
	default:
		if (G::Throwing && !iRealAimType && iLastAimType)
			Vars::Aimbot::General::AimType.Value = iLastAimType;
	}
	iStaticAimType = Vars::Aimbot::General::AimType.Value;

	m_iMethod = Vars::Aimbot::General::AimType.Value;
	if (F::AimbotGlobal.ShouldHoldAttack(pWeapon))
		pCmd->buttons |= IN_ATTACK;
	if (!Vars::Aimbot::General::AimType.Value
		|| !F::AimbotGlobal.ShouldAim() && m_iWeaponID != TF_WEAPON_FLAMETHROWER)
		return false;

	if (Vars::Aimbot::Projectile::Modifiers.Value & Vars::Aimbot::Projectile::ModifiersEnum::ChargeWeapon && iRealAimType
		&& (m_iWeaponID == TF_WEAPON_COMPOUND_BOW || m_iWeaponID == TF_WEAPON_PIPEBOMBLAUNCHER || m_iWeaponID == TF_WEAPON_CANNON && G::LastUserCmd->buttons & IN_ATTACK))
	{
		pCmd->buttons |= IN_ATTACK;
		if (m_iWeaponID == TF_WEAPON_COMPOUND_BOW && pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() > 0.f
			&& I::GlobalVars->curtime - pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() >= TF_ARROW_MAX_CHARGE_TIME)
		{
			pCmd->buttons |= IN_ATTACK2;
			m_bLowerBow = true;
			return false;
		}
		if (!G::CanPrimaryAttack && !G::Reloading && Vars::Aimbot::General::AimType.Value == Vars::Aimbot::General::AimTypeEnum::Silent)
			return false;
	}

	auto vTargets = F::AimbotGlobal.ManageTargets(GetTargets, pLocal, pWeapon, Vars::Aimbot::General::TargetSelectionProjectile.Value);
	if (vTargets.empty())
	{
		m_bMainSearchComplete = true;
		return false;
	}

	if (!G::AimTarget.m_iEntIndex)
		G::AimTarget = { vTargets.front().m_pEntity->entindex(), I::GlobalVars->tickcount, 0 };

#if defined(SPLASH_DEBUG1) || defined(SPLASH_DEBUG2) || defined(SPLASH_DEBUG4)
	G::LineStorage.clear();
#endif
#if defined(SPLASH_DEBUG1) || defined(SPLASH_DEBUG2) || defined(SPLASH_DEBUG3) || defined(SPLASH_DEBUG4)
	G::BoxStorage.clear();
#endif
#if defined(SPLASH_DEBUG2) && defined(WORLD_DEBUG)
	G::TriangleStorage.clear();
#endif
#if defined(SPLASH_DEBUG2) && defined(DEBUG_TEXT)
	F::Debug.ClearText();
#endif
	bool bAllMissed = true;
	for (auto& tTarget : vTargets)
	{
		m_flTimeTo = std::numeric_limits<float>::max();
		m_vPlayerPath.clear(); m_vProjectilePath.clear(); m_vBoxes.clear();

		const int iResult = CanHit(tTarget, pLocal, pWeapon);
		if (iResult != 1 && m_iWeaponID == TF_WEAPON_CANNON && Vars::Aimbot::Projectile::Modifiers.Value & Vars::Aimbot::Projectile::ModifiersEnum::ChargeWeapon
			&& !(G::OriginalCmd.buttons & (IN_ATTACK | IN_USE)))
		{
			float flTime = m_flTimeTo - GRENADE_CHECK_INTERVAL;
			float flCharge = pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() > 0.f
				? pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() - I::GlobalVars->curtime
				: 1.f;
			flCharge = floorf(flCharge / GRENADE_CHECK_INTERVAL) * GRENADE_CHECK_INTERVAL + F::ProjSim.GetDesync();
			if (flCharge < flTime)
			{
				if (pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() > 0.f)
					CancelShot(pLocal, pWeapon, pCmd, m_iLastTickCancel);
			}
			else
			{
				pCmd->buttons |= IN_ATTACK;
				if (m_iLastTickCancel)
					pCmd->weaponselect = m_iLastTickCancel = 0;
				G::OriginalCmd.buttons |= IN_USE;
			}
		}
		if (!iResult) 
		{ 
			if (m_flAimAnglesSetTime != I::GlobalVars->curtime && m_bBestPlayerPathSet)
				m_bBlockAimAnglesDraw = true;
			continue;
		}
		bAllMissed = false;
		m_bMainSearchComplete = true;
		m_vAimAngles = m_vPlainAngles;
		m_flAimAnglesSetTime = I::GlobalVars->curtime;
		if (iResult == 2)
		{
			G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount, 0 };
			G::AimPoint = { tTarget.m_vPos, I::GlobalVars->tickcount };
			DrawVisuals(iResult, tTarget, m_vPlayerPath, m_vProjectilePath, m_vBoxes);
			Aim(pCmd, tTarget.m_vAngleTo);
			break;
		}

		if (m_iMethod == Vars::Aimbot::General::AimTypeEnum::LegitForBots)
		{
			G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount, 0 };
			G::AimPoint = { tTarget.m_vPos, I::GlobalVars->tickcount };
			Aim(pCmd, tTarget.m_vAngleTo);
		}

		const bool bLegitReady = m_iMethod != Vars::Aimbot::General::AimTypeEnum::LegitForBots
			|| F::BotUtils.IsLegitAimReady(tTarget.m_pEntity->entindex());
		if (Vars::Aimbot::General::AutoShoot.Value)
		{
			switch (m_iWeaponID)
			{
			case TF_WEAPON_COMPOUND_BOW:
			case TF_WEAPON_PIPEBOMBLAUNCHER:
				pCmd->buttons |= IN_ATTACK;
				if (pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() > 0.f
					&& (m_iWeaponID != TF_WEAPON_COMPOUND_BOW || I::GlobalVars->curtime - pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() < TF_ARROW_MAX_CHARGE_TIME))
					pCmd->buttons &= ~IN_ATTACK;
				break;
			case TF_WEAPON_CANNON:
				pCmd->buttons |= IN_ATTACK;
				if (pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() > 0.f)
				{
					if (m_iLastTickCancel)
						pCmd->weaponselect = m_iLastTickCancel = 0;
					if (Vars::Aimbot::Projectile::Modifiers.Value & Vars::Aimbot::Projectile::ModifiersEnum::ChargeWeapon)
					{	// rerun, if we won't hit in the future, fire
						int iResult2 = 0;

						float flCharge = pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() - I::GlobalVars->curtime;
						flCharge = floorf(flCharge / GRENADE_CHECK_INTERVAL) * GRENADE_CHECK_INTERVAL + F::ProjSim.GetDesync();
						if (flCharge > GRENADE_CHECK_INTERVAL)
						{
							const float flOldDetonateTime = pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime();
							const float flNewDetonateTime = flOldDetonateTime - GRENADE_CHECK_INTERVAL;
							const float flMortar = SDK::AttribHookValue(0.f, "grenade_launcher_mortar_mode", pWeapon);
							float flNewLifetime = flMortar
								? (flNewDetonateTime > 0.f ? flNewDetonateTime - I::GlobalVars->curtime : flMortar)
								: SDK::AttribHookValue(2.f, "fuse_mult", pWeapon);
							flNewLifetime = ceilf(flNewLifetime / GRENADE_CHECK_INTERVAL) * GRENADE_CHECK_INTERVAL + F::ProjSim.GetDesync();
							const int iNewMaxTime = TIME_TO_TICKS(std::min(flNewLifetime, F::MoveSim.GetMaxSimulationTime(Vars::Aimbot::Projectile::MaxSimulationTime.Value))) + m_tInfo.m_iLaunchDelay;
							if (m_iHitSimTime >= 0 && m_iHitSimTime <= iNewMaxTime)
								iResult2 = 1;
							else
							{
								auto tTarget2 = tTarget;
								pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() = flNewDetonateTime;
								iResult2 = CanHit(tTarget2, pLocal, pWeapon, false);
								pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() = flOldDetonateTime;
							}
						}

						if (iResult2 != 1)
							pCmd->buttons &= ~IN_ATTACK;
					}
					else
						pCmd->buttons &= ~IN_ATTACK;
				}
				break;
			case TF_WEAPON_BAT_WOOD:
			case TF_WEAPON_BAT_GIFTWRAP:
			case TF_WEAPON_LUNCHBOX:
				if (bLegitReady)
					pCmd->buttons |= IN_ATTACK2, pCmd->buttons &= ~IN_ATTACK;
				break;
			case TF_WEAPON_LASER_POINTER:
				pCmd->buttons &= ~IN_ATTACK2; // We are not ready to fire yet
				break;
			case TF_WEAPON_ROCKETLAUNCHER:
			case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
			case TF_WEAPON_PARTICLE_CANNON:
			case TF_WEAPON_RAYGUN:
			case TF_WEAPON_DRG_POMSON:
			case TF_WEAPON_CROSSBOW:
				pCmd->buttons |= IN_ATTACK, pCmd->buttons &= ~IN_ATTACK2;
				if (pWeapon->m_iItemDefinitionIndex() == Soldier_m_TheBeggarsBazooka)
				{
					if (pWeapon->m_iClip1() > 0)
						pCmd->buttons &= ~IN_ATTACK;
				}
				break;
			case TF_WEAPON_GRAPPLINGHOOK:
				break;
			default:
				pCmd->buttons |= IN_ATTACK;
			}
		}
		if (!bLegitReady && Vars::Aimbot::General::AutoShoot.Value)
		{
			switch (m_iWeaponID)
			{
			case TF_WEAPON_COMPOUND_BOW:
				if (pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() > 0.f)
					pCmd->buttons |= IN_ATTACK;
				else
					pCmd->buttons &= ~IN_ATTACK;
				break;
			case TF_WEAPON_PIPEBOMBLAUNCHER:
				if (pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() > 0.f)
					pCmd->buttons |= IN_ATTACK;
				else
					pCmd->buttons &= ~IN_ATTACK;
				break;
			case TF_WEAPON_CANNON:
				if (pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() > 0.f)
					pCmd->buttons |= IN_ATTACK;
				else
					pCmd->buttons &= ~IN_ATTACK;
				break;
			case TF_WEAPON_PARTICLE_CANNON:
				if (pWeapon->As<CTFParticleCannon>()->m_flChargeBeginTime() > 0.f)
					pCmd->buttons |= IN_ATTACK;
				else
					pCmd->buttons &= ~IN_ATTACK;
				break;
			case TF_WEAPON_BAT_WOOD:
			case TF_WEAPON_BAT_GIFTWRAP:
			case TF_WEAPON_LUNCHBOX:
				break;
			default:
				pCmd->buttons &= ~IN_ATTACK;
			}
		}

		if (m_iWeaponID != TF_WEAPON_GRAPPLINGHOOK)
		{
			if (G::Attacking = m_iWeaponID == TF_WEAPON_LASER_POINTER ? 1 : SDK::IsAttacking(pLocal, pWeapon, pCmd, true))
			{
				F::Aimbot.m_eRanType = EWeaponType::PROJECTILE;
				if (F::AutoHeal.m_iAutoSwitch == 1)
					F::AutoHeal.m_iAutoSwitch = 2;
			}
		}
		else
		{
			Vec3 vOriginalAngles = pCmd->viewangles; int iOriginalButtons = pCmd->buttons;
			pCmd->viewangles = tTarget.m_vAngleTo, pCmd->buttons |= IN_ATTACK;
			if (G::Attacking = SDK::IsAttacking(pLocal, pWeapon, pCmd, true))
				F::Aimbot.m_eRanType = EWeaponType::PROJECTILE;
			pCmd->viewangles = vOriginalAngles, pCmd->buttons = iOriginalButtons;
			if (!G::Attacking)
				continue;

			if (Vars::Aimbot::General::AutoShoot.Value)
				pCmd->buttons |= IN_ATTACK;
		}
		DrawVisuals(iResult, tTarget, m_vPlayerPath, m_vProjectilePath, m_vBoxes);

		Aim(pCmd, tTarget.m_vAngleTo);
		LogShot(tTarget, pCmd);
		if (G::PSilentAngles)
		{
			switch (m_iWeaponID)
			{
			case TF_WEAPON_FLAMETHROWER:
				[[fallthrough]];
			case TF_WEAPON_LASER_POINTER:
				G::PSilentAngles = false;
				G::SilentAngles = true;
			}
		}
		return true;
	}

	if (bAllMissed)
		m_bMainSearchComplete = true;

	return false;
}

// TODO:
// Add projectile type options
// Make it target multiple projectiles (destroy groups)
std::vector<Target_t> CAimbotProjectile::GetProjectiles(CTFPlayer* pLocal)
{
	std::vector<Target_t> vTargets;

	int iLocalTeam = pLocal->m_iTeamNum();
	Vector vViewAngles = I::EngineClient->GetViewAngles();
	for (auto pProjectile : H::Entities.GetGroup(EntityEnum::WorldProjectile))
	{
		if (pProjectile->m_iTeamNum() == iLocalTeam)
			continue;

		Vector vOrigin = pProjectile->GetAbsOrigin();
		float flDist = vOrigin.DistTo(m_vShootPos);
		if (flDist >= 1000.f)
			continue;

		auto iClassID = pProjectile->GetClassID();
		if (iClassID != ETFClassID::CTFProjectile_Rocket &&
			iClassID != ETFClassID::CTFProjectile_EnergyBall &&
			iClassID != ETFClassID::CTFProjectile_SentryRocket &&
			iClassID != ETFClassID::CTFGrenadePipebombProjectile &&
			iClassID != ETFClassID::CTFProjectile_Flare)
			continue;

		float flFov = Math::CalcFov(vViewAngles, Math::CalcAngle(m_vShootPos, vOrigin));
		if (flFov > Vars::Aimbot::General::AimFOV.Value)
			continue;

		Target_t tProj;
		tProj.m_pEntity = pProjectile;
		tProj.m_vPos = vOrigin;
		tProj.m_flDistTo = flDist;
		vTargets.push_back(tProj);
	}

	if (vTargets.empty())
		return {};

	std::sort(vTargets.begin(), vTargets.end(), [](const Target_t& a, const Target_t& b) -> bool
		{
			return a.m_flDistTo < b.m_flDistTo;
		});

	return vTargets;
}

bool CAimbotProjectile::CanHitProjectile(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, Target_t& tTarget, int iSimTicks)
{
	m_tProjInfo.Reset();
	F::ProjSim.GetInfo(tTarget.m_pEntity, m_tProjInfo);
	if (!F::ProjSim.Initialize(m_tProjInfo, false, true))
		return false;

	Vector vPos;
	bool bSuccess = false;	
	int iLen = static_cast<int>(m_vProjectilePath.size()) - 1;
	CGameTrace trace;
	CTraceFilterWorldAndPropsOnly filter(H::Entities.GetLocal());
	for (int i = 0; i <= iSimTicks; i++)
	{
		F::ProjSim.RunTick(m_tProjInfo);
		vPos = F::ProjSim.GetOrigin();

		if (i >= iLen)
			return false;

		float flDistToTarget = vPos.DistToSqr(m_vShootPos);
		float flDist = m_vShootPos.DistToSqr(m_vProjectilePath[i]);
		if (fabs(flDistToTarget - flDist) < 10000.f)
		{
			SDK::Trace(m_vShootPos, vPos, MASK_SHOT, &filter, &trace);
			if (!trace.DidHit())
			{
				bSuccess = true;
				break;
			}
		}
	}

	if (!bSuccess)
		return false;

	tTarget.m_vPos = vPos;
	Aim(G::CurrentUserCmd->viewangles, Math::CalcAngle(m_vShootPos, vPos), tTarget.m_vAngleTo);

	return true;
}

bool CAimbotProjectile::RunMechArm(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	m_iMethod = Vars::Aimbot::General::AimType.Value;

	if (!m_iMethod || pLocal->m_iMetalCount() - 65 < Vars::Aimbot::Projectile::AutoSCMetalAmount.Value)
		return false;

	m_vShootPos = pLocal->GetShootPos();

	auto vTargets = GetProjectiles(pLocal);
	if (vTargets.empty())
		return false;

	m_tProjInfo.Reset();
	if (!F::ProjSim.GetInfo(pLocal, pWeapon, {}, m_tProjInfo, ProjSimEnum::PredictCmdNum | ProjSimEnum::NoRandomAngles)
		|| !F::ProjSim.Initialize(m_tProjInfo, false))
		return false;

	m_vProjectilePath.clear();
	Vector vStart = F::ProjSim.GetOrigin(), vEnd;
	m_vProjectilePath.push_back(vStart);

	int iSimTicks = TIME_TO_TICKS(1.2f);
	for (int i = 0; i <= iSimTicks; i++)
	{
		F::ProjSim.RunTick(m_tProjInfo);
		vEnd = F::ProjSim.GetOrigin();
		m_vProjectilePath.push_back(vEnd);
	}

	for (auto& tTarget : vTargets)
	{
		if (!CanHitProjectile(pLocal, pWeapon, tTarget, iSimTicks))
			continue;

		G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount, 0 };
		Aim(pCmd, tTarget.m_vAngleTo);
		const bool bLegitReady = m_iMethod != Vars::Aimbot::General::AimTypeEnum::LegitForBots
			|| F::BotUtils.IsLegitAimReady(tTarget.m_pEntity->entindex());
		if (Vars::Aimbot::General::AutoShoot.Value)
		{
			const Vec3 vDelta = tTarget.m_vAngleTo.DeltaAngle(Math::CalcAngle(m_vShootPos, tTarget.m_vPos));
			const float flTolerance = std::max(Math::Rad2Deg(asinf(std::min(64.f / std::max(m_vShootPos.DistTo(tTarget.m_vPos), 1.f), 1.f))), 2.f);
			if (bLegitReady && vDelta.Length2D() <= flTolerance)
				pCmd->buttons |= IN_ATTACK2, pCmd->buttons &= ~IN_ATTACK;
			else
				pCmd->buttons &= ~(IN_ATTACK | IN_ATTACK2);
		}
		if (G::Attacking = SDK::IsAttacking(pLocal, pWeapon, pCmd, true))
			F::Aimbot.m_eRanType = EWeaponType::PROJECTILE;

		return true;
	}
	return false;
}

void CAimbotProjectile::Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	if (m_iAimLock != 0)
		m_iAimLock--;

	m_iWeaponID = pWeapon->GetWeaponID();
	if (auto pSentryGun = pLocal->GetObjectOfType(OBJ_SENTRYGUN))
		m_pSentryGun = pSentryGun->As<CObjectSentrygun>();
	else
		m_pSentryGun = nullptr;
	if (m_iWeaponID == TF_WEAPON_PASSTIME_GUN)
		return;

	PROJ_FRAME("Projectile.Run", m_iWeaponID);
	m_vBestPlayerPath.clear();
	m_bBestPlayerPathSet = false;
	m_bBlockAimAnglesDraw = false;

	int iOldAimType = Vars::Aimbot::General::AimType.Value;
	bool bOldAutoShoot = Vars::Aimbot::General::AutoShoot.Value;
	if (F::AutoHeal.m_iAutoSwitch != 0)
	{
		Vars::Aimbot::General::AimType.Value = Vars::Aimbot::General::AimTypeEnum::Silent;
		Vars::Aimbot::General::AutoShoot.Value = true;
	}

	const bool bLoweredBow = m_bLowerBow;
	m_bLowerBow = false;
	const bool bSuccess = m_iWeaponID == TF_WEAPON_MECHANICAL_ARM ? RunMechArm(pLocal, pWeapon, pCmd) : RunMain(pLocal, pWeapon, pCmd);
	if (UsesDelayedThrowAngles(m_iWeaponID) && m_iMethod == Vars::Aimbot::General::AimTypeEnum::Silent && G::Throwing)
	{
		const auto& hWeapon = pWeapon->GetRefEHandle();
		if (!pCmd->weaponselect && hWeapon == m_hThrowAimWeapon && m_iThrowAimCommand >= 0
			&& pCmd->command_number == m_iThrowAimCommand + 1)
			Aim(pCmd, m_vThrowAim);
		m_hThrowAimWeapon = hWeapon;
	}
	else
		m_iThrowAimCommand = -1;
	if (bLoweredBow && m_iWeaponID == TF_WEAPON_COMPOUND_BOW && pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() <= 0.f)
		pCmd->buttons &= ~(IN_ATTACK | IN_ATTACK2);
	if (!bSuccess)
	{
		if (Vars::Visuals::Prediction::BestPath.Value && !m_vBestPlayerPath.empty())
		{
			if (Vars::Colors::BestPathIgnoreZ.Value.a)
				G::PathStorage.emplace_back(m_vBestPlayerPath, I::GlobalVars->curtime + TICK_INTERVAL, Vars::Colors::BestPathIgnoreZ.Value, Vars::Visuals::Prediction::BestPath.Value);
			if (Vars::Colors::BestPath.Value.a)
				G::PathStorage.emplace_back(m_vBestPlayerPath, I::GlobalVars->curtime + TICK_INTERVAL, Vars::Colors::BestPath.Value, Vars::Visuals::Prediction::BestPath.Value, true);
		}
	}
	else
	{
		if (m_iWeaponID == TF_WEAPON_LASER_POINTER)
		{
			m_iAimLock = 2;
			if (m_pSentryGun)
			{
				if (m_pSentryGun->m_hAutoAimTarget().Get())
				{
					if (m_vTarget.DistTo(m_tInfo.m_pTarget->m_pEntity->GetCenter()) < 100.f)
						pCmd->buttons |= IN_ATTACK2;
				}
				else if (auto pLaserDot = H::Entities.GetLaserDot(); pLaserDot->GetAbsOrigin().DistTo(m_vTarget) < 50.f)
					pCmd->buttons |= IN_ATTACK2;
			}
		}
		else if (m_iWeaponID == TF_WEAPON_MECHANICAL_ARM)
			m_iAimLock = 1;
	}

	if (F::AutoHeal.m_iAutoSwitch != 0)
	{
		// Force it to switch back if we cant shoot for too long
		if (!bSuccess && F::AutoHeal.m_flAutoSwitchExpireTime < I::GlobalVars->curtime)
			F::AutoHeal.m_iAutoSwitch = 2;

		Vars::Aimbot::General::AimType.Value = iOldAimType;
		Vars::Aimbot::General::AutoShoot.Value = bOldAutoShoot;
	}
#ifdef SPLASH_DEBUG5
	if (Vars::Aimbot::General::AimType.Value && !s_mTraceCount.empty())
	{
		int iTraceCount = 0;
		for (auto& iTraces : s_mTraceCount | std::views::values)
			iTraceCount += iTraces;
		SDK::Output("Traces", std::format("{}", iTraceCount).c_str());
		for (auto& [sType, iTraces] : s_mTraceCount)
			SDK::Output("Traces", std::format("{}: {}", sType, iTraces).c_str());
	}
	s_mTraceCount.clear();
#endif

	float flAmount = 0.f;
	if (m_iWeaponID == TF_WEAPON_PIPEBOMBLAUNCHER)
	{
		const float flCharge = pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() > 0.f ? I::GlobalVars->curtime - pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() : 0.f;
		flAmount = Math::RemapVal(flCharge, 0.f, SDK::AttribHookValue(4.f, "stickybomb_charge_rate", pWeapon), 0.f, 1.f);
	}
	else if (m_iWeaponID == TF_WEAPON_CANNON)
	{
		const float flMortar = SDK::AttribHookValue(0.f, "grenade_launcher_mortar_mode", pWeapon);
		const float flCharge = pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() > 0.f ? I::GlobalVars->curtime - pWeapon->As<CTFGrenadeLauncher>()->m_flDetonateTime() : -flMortar;
		flAmount = flMortar ? Math::RemapVal(flCharge, -flMortar, 0.f, 0.f, 1.f) : 0.f;
	}

	if (m_iWeaponID == TF_WEAPON_PIPEBOMBLAUNCHER && G::OriginalCmd.buttons & IN_ATTACK && Vars::Aimbot::Projectile::AutoRelease.Value && flAmount > Vars::Aimbot::Projectile::AutoRelease.Value / 100)
		pCmd->buttons &= ~IN_ATTACK;
	else if (G::CanPrimaryAttack && Vars::Aimbot::Projectile::Modifiers.Value & Vars::Aimbot::Projectile::ModifiersEnum::CancelCharge)
	{
		if (m_bLastTickHeld && (G::LastUserCmd->buttons & IN_ATTACK && !(pCmd->buttons & IN_ATTACK) && !bSuccess || flAmount > 0.95f))
			CancelShot(pLocal, pWeapon, pCmd, m_iLastTickCancel);
	}

	if (m_bMainSearchComplete)
	{
		m_iLastPreviewTick = I::GlobalVars->tickcount;
		m_iPreviewWeaponID = m_iWeaponID;
		m_vPreviewAimAngles = m_flAimAnglesSetTime == I::GlobalVars->curtime ? m_vAimAngles : Vec3();
		m_vPreviewPath = m_vBestPlayerPath;
	}

	m_bLastTickHeld = Vars::Aimbot::General::AimType.Value;
}

void CAimbotProjectile::RunPreview(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	const bool bAimPos = Vars::Visuals::Prediction::BestAimPos.Value && Vars::Colors::AimPosColor.Value.a;
	const bool bPath = Vars::Visuals::Prediction::BestPathPreview.Value && Vars::Visuals::Prediction::BestPath.Value;
	if (!bAimPos && !bPath)
		return;
	if (m_bMainSearchComplete)
		return;
	if (m_flAimAnglesSetTime == I::GlobalVars->curtime)
		return;
	if (!pLocal || !pWeapon || !pLocal->IsAlive() || pLocal->IsAGhost() || pLocal->InCond(TF_COND_HALLOWEEN_KART))
		return;

	m_iWeaponID = pWeapon->GetWeaponID();
	switch (m_iWeaponID)
	{
	case TF_WEAPON_MECHANICAL_ARM:
	case TF_WEAPON_GRAPPLINGHOOK:
	case TF_WEAPON_PASSTIME_GUN:
		return;
	}
	if (m_iWeaponID != m_iPreviewWeaponID)
	{
		m_iPreviewWeaponID = m_iWeaponID;
		m_iLastPreviewTick = -1;
		m_vPreviewAimAngles = {};
		m_vPreviewPath.clear();
	}
	if (m_iLastPreviewTick > 0 && I::GlobalVars->tickcount - m_iLastPreviewTick < 4)
	{
		if (bAimPos && !m_vPreviewAimAngles.IsZero())
		{
			m_vAimAngles = m_vPreviewAimAngles;
			m_flAimAnglesSetTime = I::GlobalVars->curtime;
		}
		if (bPath && !m_vPreviewPath.empty())
		{
			if (Vars::Colors::BestPathIgnoreZ.Value.a)
				G::PathStorage.emplace_back(m_vPreviewPath, I::GlobalVars->curtime + TICK_INTERVAL, Vars::Colors::BestPathIgnoreZ.Value, Vars::Visuals::Prediction::BestPath.Value);
			if (Vars::Colors::BestPath.Value.a)
				G::PathStorage.emplace_back(m_vPreviewPath, I::GlobalVars->curtime + TICK_INTERVAL, Vars::Colors::BestPath.Value, Vars::Visuals::Prediction::BestPath.Value, true);
		}
		return;
	}
	m_iLastPreviewTick = I::GlobalVars->tickcount;
	PROJ_FRAME("Projectile.Preview", m_iWeaponID);
	if (auto pSentryGun = pLocal->GetObjectOfType(OBJ_SENTRYGUN))
		m_pSentryGun = pSentryGun->As<CObjectSentrygun>();
	else
		m_pSentryGun = nullptr;

	const int iOldMethod = m_iMethod;
	m_iMethod = Vars::Aimbot::General::AimTypeEnum::Plain;

	m_vBestPlayerPath.clear();
	m_bBestPlayerPathSet = false;
	m_bBlockAimAnglesDraw = false;

	auto vTargets = F::AimbotGlobal.ManageTargets(GetTargets, pLocal, pWeapon, Vars::Aimbot::General::TargetSelectionProjectile.Value);
	for (auto& tTarget : vTargets)
	{
		m_flTimeTo = std::numeric_limits<float>::max();
		m_vPlayerPath.clear(); m_vProjectilePath.clear(); m_vBoxes.clear();

		const int iResult = CanHit(tTarget, pLocal, pWeapon);
		if (!iResult)
		{
			if (m_flAimAnglesSetTime != I::GlobalVars->curtime && m_bBestPlayerPathSet)
				m_bBlockAimAnglesDraw = true;
			continue;
		}

		m_vAimAngles = m_vPlainAngles;
		m_flAimAnglesSetTime = I::GlobalVars->curtime;
		break;
	}

	if (bPath && !m_vBestPlayerPath.empty())
	{
		if (Vars::Colors::BestPathIgnoreZ.Value.a)
			G::PathStorage.emplace_back(m_vBestPlayerPath, I::GlobalVars->curtime + TICK_INTERVAL, Vars::Colors::BestPathIgnoreZ.Value, Vars::Visuals::Prediction::BestPath.Value);
		if (Vars::Colors::BestPath.Value.a)
			G::PathStorage.emplace_back(m_vBestPlayerPath, I::GlobalVars->curtime + TICK_INTERVAL, Vars::Colors::BestPath.Value, Vars::Visuals::Prediction::BestPath.Value, true);
	}

	m_vPreviewAimAngles = m_flAimAnglesSetTime == I::GlobalVars->curtime ? m_vAimAngles : Vec3();
	m_vPreviewPath = m_vBestPlayerPath;

	m_vPlayerPath.clear(); m_vProjectilePath.clear(); m_vBoxes.clear();
	m_vBestPlayerPath.clear();
	m_iMethod = iOldMethod;
}

void CAimbotProjectile::RunGrapplingHook(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	PROJ_FRAME("Projectile.GrapplingHook", pWeapon->GetWeaponID());

	static auto tf_grapplinghook_enable = H::ConVars.FindVar("tf_grapplinghook_enable");
	if (!tf_grapplinghook_enable->GetBool())
	{
		if (m_tGrappleInfo.m_flRanTime)
			I::EngineClient->ClientCmd_Unrestricted("-use_action_slot_item");
		m_tGrappleInfo = {};
		return;
	}

	m_iWeaponID = pWeapon->GetWeaponID();
	CBaseEntity* pActionItem = m_iWeaponID != TF_WEAPON_GRAPPLINGHOOK ? pLocal->GetEntityForLoadoutSlot(LOADOUT_POSITION_ACTION) : pWeapon;
	m_pGrapplingHook = pActionItem && pActionItem->GetClassID() == ETFClassID::CTFGrapplingHook ? pActionItem->As<CTFGrapplingHook>() : nullptr;

	if (!Vars::Aimbot::Projectile::GrapplingHookAim.Value)
	{
		if (m_tGrappleInfo.m_flRanTime)
		{
			if (!m_tGrappleInfo.m_bGrapplingHookShot)
			{
				I::EngineClient->ClientCmd_Unrestricted("-use_action_slot_item");
				m_tGrappleInfo = {};
			}
			else if (pLocal->m_hGrapplingHookTarget() || m_pGrapplingHook && !m_pGrapplingHook->m_hProjectile())
			{
				I::EngineClient->ClientCmd_Unrestricted("-use_action_slot_item");
				m_tGrappleInfo = {};
			}
		}
		return;
	}

	if (!m_pGrapplingHook)
		return;

	if (m_tGrappleInfo.m_flRanTime)
	{
		const float flMaxDelay = F::Backtrack.GetReal() + 0.25f;
		const float flDelta = I::GlobalVars->curtime - m_tGrappleInfo.m_flRanTime;
		if (flDelta > flMaxDelay && !m_tGrappleInfo.m_bGrapplingHookShot)
		{
			I::EngineClient->ClientCmd_Unrestricted("-use_action_slot_item");
			m_tGrappleInfo.Fail();
		}
		else
		{
			if (auto pTarget = pLocal->m_hGrapplingHookTarget().Get())
			{
				I::EngineClient->ClientCmd_Unrestricted("-use_action_slot_item");

				if (m_tGrappleInfo.m_flRanTime && !pTarget->IsPlayer())
					m_tGrappleInfo.Fail();
				return;
			}

			if (auto pProjectile = m_pGrapplingHook->m_hProjectile().Get())
			{
				m_tGrappleInfo.m_bGrapplingHookShot = true;
				if (!m_tGrappleInfo.m_bWallOnMiss)
				{
					auto vDelta = m_tGrappleInfo.m_vLastGrapplePoint - pProjectile->GetCenter();
					if (pProjectile->GetAbsVelocity().Dot(vDelta) < 0.f)
					{
						I::EngineClient->ClientCmd_Unrestricted("-use_action_slot_item");
						m_tGrappleInfo.Fail();
						return;
					}
				}
			}
			else if (!m_pGrapplingHook->m_hProjectile() && m_tGrappleInfo.m_bGrapplingHookShot)
			{
				I::EngineClient->ClientCmd_Unrestricted("-use_action_slot_item");
				m_tGrappleInfo = {};
				return;
			}

			if (pLocal->m_bUsingActionSlot() && !m_tGrappleInfo.m_bGrapplingHookShot)
			{
				G::Attacking = true;
				m_iMethod = Vars::Aimbot::General::AimTypeEnum::Silent;
				Aim(pCmd, m_tGrappleInfo.m_vLastAngleTo);
				G::PSilentAngles = false;
			}
		}
	}
	else if (pLocal->m_bUsingActionSlot() && m_pGrapplingHook->m_hProjectile())
	{
		if (!m_tGrappleInfo.m_bFail)
			I::EngineClient->ClientCmd_Unrestricted("-use_action_slot_item");
		return;
	}

	if (pWeapon->GetWeaponID() == TF_WEAPON_GRAPPLINGHOOK && F::Aimbot.m_eRanType == EWeaponType::PROJECTILE)
		return;

	auto vTargets = F::AimbotGlobal.ManageTargets(GetPlayers, pLocal, m_pGrapplingHook, Vars::Aimbot::General::TargetSelectionProjectile.Value);
	if (vTargets.empty()) return;

	m_iWeaponID = TF_WEAPON_GRAPPLINGHOOK;
	m_iMethod = Vars::Aimbot::General::AimTypeEnum::Plain;

	auto vShootPos = pLocal->GetShootPos();
	for (auto& tTarget : vTargets)
	{
		m_flTimeTo = std::numeric_limits<float>::max();
		m_vPlayerPath.clear(); m_vProjectilePath.clear(); m_vBoxes.clear();
		if (tTarget.m_flDistTo > 1900.f)
			continue;

		const bool bResult = CanHit(tTarget, pLocal, m_pGrapplingHook, true);
		if (!bResult || tTarget.m_vPos.DistTo(vShootPos) > 1900.f) continue;

		bool bFirstRun = !m_tGrappleInfo.m_flRanTime;
		if (bFirstRun)
		{
			I::EngineClient->ClientCmd_Unrestricted("+use_action_slot_item");
			m_tGrappleInfo.m_flRanTime = I::GlobalVars->curtime;
			m_tGrappleInfo.m_bFail = false;
		}
		else if (m_tGrappleInfo.m_flLastTimeTo - 1.5f > m_flTimeTo)
		{
			I::EngineClient->ClientCmd_Unrestricted("-use_action_slot_item");
			m_tGrappleInfo.Fail();
			break;
		}
		m_tGrappleInfo.m_flLastTimeTo = m_flTimeTo;

		if (bFirstRun)
		{
			Vec3 vForward; Math::AngleVectors(tTarget.m_vAngleTo, &vForward);

			CGameTrace wallTrace = {};
			CTraceFilterWorldAndPropsOnly filter = {};
			SDK::TraceHull(tTarget.m_vPos, tTarget.m_vPos + vForward * 500.f, -m_tInfo.m_vHull, m_tInfo.m_vHull, MASK_SHOT_HULL, &filter, &wallTrace);

			m_tGrappleInfo.m_bWallOnMiss = wallTrace.DidHit();
		}

		DrawVisuals(1, tTarget, m_vPlayerPath, m_vProjectilePath, m_vBoxes);
		G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount };
		G::AimPoint = { tTarget.m_vPos, I::GlobalVars->tickcount };
		m_tGrappleInfo.m_vLastGrapplePoint = tTarget.m_vPos;
		m_tGrappleInfo.m_vLastAngleTo = tTarget.m_vAngleTo;
		break;
	}
}

// TestAngle and CanHit shares a bunch of code, possibly merge somehow

bool CAimbotProjectile::TestAngle(CBaseEntity* pProjectile, const Vec3& vOrigin, const Vec3& vPoint, Vec3& vAngles, int iSimTime, uint8_t iType, uint8_t iFlags, bool bSeam)
{
	PROJ_ZONE(TestAngle);
	PROJ_COUNT(TestAngles);

	auto pLocal = m_tInfo.m_pLocal;
	auto pWeapon = m_tInfo.m_pWeapon;
	auto& tTarget = *m_tInfo.m_pTarget;

	m_tProjInfo.Reset();
	F::ProjSim.GetInfo(pProjectile, m_tProjInfo);
	CGameTrace trace = {};
	{
		CTraceFilterWorldAndPropsOnly filter = {};

		Vec3 vEyePos = pLocal->GetShootPos(); // m_tInfo.m_vLocalEye is not actually our shootpos here
		m_tProjInfo.m_vPos = vOrigin;

		Vec3 vPos = vPoint;
		if (m_tInfo.m_flGravity)
			vPos += Vec3(0, 0, m_tInfo.m_flGravity * pow(TICKS_TO_TIME(iSimTime), 2) / 2);
		Vec3 vForward = (vPos - m_tProjInfo.m_vPos).Normalized();
		m_tProjInfo.m_vAng = Math::VectorAngles(vForward);

		SDK::Trace(m_tProjInfo.m_vPos, m_tProjInfo.m_vPos + vForward * MAX_TRACE_LENGTH, MASK_SOLID, &filter, &trace);
		vAngles = Math::CalcAngle(vEyePos, trace.endpos);
		vForward = (vEyePos - trace.endpos).Normalized();
		if (vForward.Dot(trace.plane.normal) <= 0)
			return false;

		SDK::Trace(vEyePos, trace.endpos, MASK_SOLID, &filter, &trace);
		if (Math::FullFraction(vEyePos, trace.endpos, trace) < 0.999f)
			return false;

		if (!F::AutoAirblast.CanAirblastEntity(pLocal, pWeapon, pProjectile, vAngles))
			return false;
	}
	if (!F::ProjSim.Initialize(m_tProjInfo, false, true))
		return false;

	CTraceFilterCollideable filter(iType == PointTypeEnum::Direct ? pLocal : tTarget.m_pEntity);
	filter.m_iPlayer = iType == PointTypeEnum::Direct ? PLAYER_DEFAULT : PLAYER_NONE;
	int nMask = MASK_SOLID;
	F::ProjSim.SetupTrace(filter, nMask, pProjectile);

	if (!m_tProjInfo.m_flGravity && !bSeam)
	{
		SDK::TraceHull(m_tProjInfo.m_vPos, vPoint, -m_tProjInfo.m_vHull, m_tProjInfo.m_vHull, nMask, &filter, &trace);
		if (Math::FullFraction(m_tProjInfo.m_vPos, vPoint, trace) < 0.999f && trace.m_pEnt != tTarget.m_pEntity)
			return false;
	}

	bool bDidHit = false;
	Vec3 vNew = F::ProjSim.GetOrigin();
	int iTimingTolerance = TIME_TO_TICKS(m_tInfo.m_flBoundsTime);
	float flRadiusSqr = powf(m_tProjInfo.m_flVelocity * TICK_INTERVAL + m_tProjInfo.m_vHull.z, 2);
	const RestoreInfo_t tOriginal = { tTarget.m_pEntity->GetAbsOrigin(), tTarget.m_pEntity->m_vecMins(), tTarget.m_pEntity->m_vecMaxs() };
	tTarget.m_pEntity->SetAbsOrigin(tTarget.m_vPos);
	tTarget.m_pEntity->m_vecMins() = { std::clamp(tTarget.m_pEntity->m_vecMins().x, -24.f, 0.f), std::clamp(tTarget.m_pEntity->m_vecMins().y, -24.f, 0.f), tTarget.m_pEntity->m_vecMins().z };
	tTarget.m_pEntity->m_vecMaxs() = { std::clamp(tTarget.m_pEntity->m_vecMaxs().x, 0.f, 24.f), std::clamp(tTarget.m_pEntity->m_vecMaxs().y, 0.f, 24.f), tTarget.m_pEntity->m_vecMaxs().z };
	for (int n = 1; n <= iSimTime; n++)
	{
		F::ProjSim.RunTick(m_tProjInfo);

		Vec3 vOld = vNew; vNew = F::ProjSim.GetOrigin();
		SDK::TraceHull(vOld, vNew, -m_tProjInfo.m_vHull, m_tProjInfo.m_vHull, nMask, &filter, &trace);

		bool bHit = false;
		switch (iType)
		{
		case PointTypeEnum::Direct:
		case PointTypeEnum::Geometry:
			bHit = trace.DidHit(); break;
		case PointTypeEnum::Air:
			bHit = trace.endpos.DistToSqr(vPoint) < flRadiusSqr || trace.DidHit(); break;
		}

		if (bHit)
		{
			bool bValid = false, bTarget = true;
			switch (iType)
			{
			case PointTypeEnum::Direct:
				bTarget = trace.m_pEnt == tTarget.m_pEntity, bValid = bTarget && iSimTime - n < iTimingTolerance; break;
			case PointTypeEnum::Geometry:
				bValid = ValidSplashSurface(m_tInfo, trace) && trace.endpos.DistToSqr(vPoint) < flRadiusSqr; break;
			case PointTypeEnum::Air:
				bValid = !trace.DidHit(); break;
			}

			if (bValid && !bSeam)
			{
				CTraceFilterProjectileClearance clearanceFilter(filter, tTarget.m_pEntity);
				for (size_t i = 0; i < m_tProjInfo.m_vPath.size(); i++)
				{
					const Vec3& vEnd = i + 1 < m_tProjInfo.m_vPath.size() ? m_tProjInfo.m_vPath[i + 1] : trace.endpos;
					bool bClearanceHit = false;
					bValid = TraceProjectileClearance(m_tProjInfo.m_vPath[i], vEnd, m_tProjInfo.m_vHull, nMask, clearanceFilter, trace, bClearanceHit);
					if (!bValid || bClearanceHit)
						break;
				}
			}

			if (bValid && iType != PointTypeEnum::Direct)
				bValid = ValidateSplashImpact(m_tInfo, trace.endpos, trace.plane.normal, tTarget.m_vPos, iType, n);

			if (bValid)
			{
				bDidHit = true;
			}
			else
				break;

			if (iType == PointTypeEnum::Direct)
				trace.endpos = vNew;

			break;
		}
	}
	tTarget.m_pEntity->SetAbsOrigin(tOriginal.m_vOrigin);
	tTarget.m_pEntity->m_vecMins() = tOriginal.m_vMins;
	tTarget.m_pEntity->m_vecMaxs() = tOriginal.m_vMaxs;
	m_tProjInfo.m_vPath.push_back(trace.endpos);

	return bDidHit;
}


bool CAimbotProjectile::CanHit(Target_t& tTarget, CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CBaseEntity* pProjectile)
{
	const bool bAccountPing = Vars::Aimbot::Projectile::AccountPing.Value;
	const bool bPlayerTarget = tTarget.m_pEntity->IsPlayer();
	const Vec3 vTargetOrigin = bAccountPing && bPlayerTarget ? GetLastNetworkedOrigin(tTarget.m_pEntity) : tTarget.m_pEntity->m_vecOrigin();

	if (!F::MoveSim.Initialize(tTarget.m_pEntity, m_tMoveStorage, true, true, false, bAccountPing && bPlayerTarget ? &vTargetOrigin : nullptr)
		&& tTarget.m_iTargetType == TargetEnum::Player)
		return false;

	m_tProjInfo.Reset();
	F::ProjSim.GetInfo(pProjectile, m_tProjInfo);
	if (bAccountPing)
		m_tProjInfo.m_vPos = GetLastNetworkedOrigin(pProjectile);
	if (!F::ProjSim.Initialize(m_tProjInfo, false, true))
		return false;

	m_tInfo = { pLocal, m_tProjInfo.m_pWeapon, &tTarget, pProjectile };
	const int iTick = I::GlobalVars->tickcount;
	if (m_iFireSetupTick != iTick || m_pFireSetupLocal != pLocal || m_pFireSetupWeapon != m_tInfo.m_pWeapon
		|| m_iFireSetupWeaponID != m_iWeaponID || m_pFireSetupSpecial != F::ProjSim.m_pSpecial || m_pFireSetupProjectile != m_tInfo.m_pProjectile)
	{
		m_iFireSetupTick = iTick;
		m_pFireSetupLocal = pLocal;
		m_pFireSetupWeapon = m_tInfo.m_pWeapon;
		m_iFireSetupWeaponID = m_iWeaponID;
		m_pFireSetupSpecial = F::ProjSim.m_pSpecial;
		m_pFireSetupProjectile = m_tInfo.m_pProjectile;
		m_aFireSetupPrimed[0] = m_aFireSetupPrimed[1] = false;
	}
	m_tInfo.m_flLatency = bAccountPing ? GetLatency() : 0.f;
	m_tInfo.m_vHull = pProjectile->m_vecMaxs().Min(3);
	m_tInfo.m_vProjectileHull = pProjectile->m_vecMaxs();
	{
		CGameTrace trace = {};
		CTraceFilterWorldAndPropsOnly filter = {};

		const int iProjectileLead = bAccountPing
			? std::max(pLocal->m_nTickBase() - TIME_TO_TICKS(pProjectile->m_flSimulationTime()), 0) : 0;
		for (int i = iProjectileLead; i > 0; i--)
		{
			Vec3 vOld = F::ProjSim.GetOrigin();
			F::ProjSim.RunTick(m_tProjInfo);
			Vec3 vNew = F::ProjSim.GetOrigin();

			SDK::TraceHull(vOld, vNew, -m_tProjInfo.m_vHull, m_tProjInfo.m_vHull, MASK_SOLID, &filter, &trace);
			m_tProjInfo.m_vPos = trace.endpos;
		}
		m_tInfo.m_vLocalEye = m_tProjInfo.m_vPos; // just assume from the projectile without any offset, check validity later
	}
	m_tInfo.m_vTargetEye = tTarget.m_iTargetType == TargetEnum::Player
		? tTarget.m_pEntity->As<CTFPlayer>()->GetViewOffset() : tTarget.m_pEntity->GetOffset() / 2;
	tTarget.m_vPos = vTargetOrigin;

	m_tInfo.m_flVelocity = m_tProjInfo.m_flVelocity;
	if (!(m_tInfo.m_flVelocity > 0.f) || !std::isfinite(m_tInfo.m_flVelocity))
		return false;
	m_tInfo.m_flDrag = GetDrag(m_tInfo.m_flVelocity, &m_tProjInfo, CalculateFlagsEnum::AccountDrag);
	m_tInfo.m_flLobDrag = GetDrag(m_tInfo.m_flVelocity, &m_tProjInfo, CalculateFlagsEnum::AccountDrag | CalculateFlagsEnum::LobAngle);

	m_tInfo.m_flGravity = m_tProjInfo.m_flGravity;
	m_tInfo.m_flLifetime = m_tProjInfo.m_flLifetime;
	m_tInfo.m_iSplashRestrict = !m_tInfo.m_flGravity ? Vars::Aimbot::Projectile::SplashRestrictDirect.Value : Vars::Aimbot::Projectile::SplashRestrictArc.Value;

	float flSize = tTarget.m_pEntity->GetSize().Length();
	m_tInfo.m_flRadius = GetSplashRadius(pProjectile, pWeapon, pLocal, Vars::Aimbot::Projectile::SplashRadius.Value / 100);
	m_tInfo.m_flBoundsTime = tTarget.m_pEntity->GetSize().Length() / m_tInfo.m_flVelocity;
	m_tInfo.m_flRadiusTime = m_tInfo.m_flBoundsTime + m_tInfo.m_flRadius / m_tInfo.m_flVelocity;
	m_tInfo.m_bIgnoreTiming = Vars::Aimbot::Projectile::LobAnglesUnderpredict.Value && m_tInfo.m_flRadius;



	Directs_t mDirects = GetDirects();
	Splashes_t vSplashes = GetSplashes();

	DirectHistory_t mDirectHistory = {};
	SplashHistory_t mSplashHistory = {};

	int iMaxTime = TIME_TO_TICKS(Vars::Aimbot::Projectile::MaxSimulationTime.Value);
	const int iTargetServerChoke = bPlayerTarget ? GetTargetServerChoke(tTarget.m_pEntity) : 0;
	const int iPreRoll = bAccountPing ? std::clamp(iTargetServerChoke + TIME_TO_TICKS(m_tInfo.m_flLatency), 0, iMaxTime) : 0;
	m_tInfo.m_iPreRoll = iPreRoll;
	m_vTargetPath.clear();
	int iStationaryMinNextTick = -1;
	const float flTargetSizeLen = m_tInfo.m_pTarget->m_pEntity->GetSize().Length();
	const float flReachMargin = m_tInfo.m_flRadius + flTargetSizeLen + m_tInfo.m_vOffset.Length() + 16.f;
	const float flMaxProjDist = m_tInfo.m_flVelocity * (TICKS_TO_TIME(iMaxTime - m_tInfo.m_iLaunchDelay) + m_tInfo.m_flOffsetTime + m_tInfo.m_flRadiusTime);
	const float flV2 = m_tInfo.m_flVelocity * m_tInfo.m_flVelocity;
	for (int i = 1 - iPreRoll; i <= iMaxTime; i++)
	{
		if (!m_tMoveStorage.m_bFailed)
		{
			F::MoveSim.RunTick(m_tMoveStorage);
			tTarget.m_vPos = m_tMoveStorage.m_MoveData.m_vecAbsOrigin;
		}
		if (i < 0 || i < m_tInfo.m_iLaunchDelay)
			continue;

		if (m_tMoveStorage.m_bFailed)
		{
			if (i < iStationaryMinNextTick)
				continue;
		}
		else if (!m_tInfo.m_pSpecial && !Vars::Aimbot::Projectile::TimeOverride.Value && (i == m_tInfo.m_iLaunchDelay || ((i - m_tInfo.m_iLaunchDelay) & 7) == 0))
		{
			const int iRemTicks = iMaxTime - i;
			const float flRem = TICKS_TO_TIME(iRemTicks);
			const float flGroundCap = m_tMoveStorage.m_bCharging ? m_tMoveStorage.m_tPhysics.m_flChargeSpeed : std::max(m_tMoveStorage.m_MoveData.m_flMaxSpeed, 520.f);
			float flMaxXY = std::max(m_tMoveStorage.m_MoveData.m_vecVelocity.Length2D(), flGroundCap);
			if (m_tMoveStorage.m_tAir.m_iModel != MoveModelEnum::None)
				flMaxXY = std::min(flMaxXY + m_tMoveStorage.m_tPhysics.m_flAirCap * float(iRemTicks), m_tMoveStorage.m_tPhysics.m_flMaxVelocity);
			const float flMaxZDown = std::max(0.f, -m_tMoveStorage.m_MoveData.m_vecVelocity.z) * flRem + 0.5f * m_tMoveStorage.m_tPhysics.m_flGravity * flRem * flRem;
			const float flMaxZUp = std::max(0.f, m_tMoveStorage.m_MoveData.m_vecVelocity.z + m_tMoveStorage.m_tPhysics.m_flJumpVelocity) * flRem;
			const Vec3 vDelta = tTarget.m_vPos - m_tInfo.m_vLocalEye;
			const float flMinDist2D = std::max(0.f, vDelta.Length2D() - flMaxXY * flRem - flReachMargin);
			const float flMinDeltaZ = vDelta.z - flMaxZDown - flReachMargin;
			if (!m_tInfo.m_flGravity)
			{
				const float flMaxDeltaZ = vDelta.z + flMaxZUp + flReachMargin;
				const float flMinAbsZ = flMinDeltaZ > 0.f ? flMinDeltaZ : (flMaxDeltaZ < 0.f ? -flMaxDeltaZ : 0.f);
				if (flMinDist2D * flMinDist2D + flMinAbsZ * flMinAbsZ > flMaxProjDist * flMaxProjDist)
					break;
			}
			else
			{
				const float flGrav = m_tInfo.m_flGravity;
				if (flV2 * flV2 - flGrav * (flGrav * flMinDist2D * flMinDist2D + 2.f * flMinDeltaZ * flV2) < 0.f)
					break;
			}
		}

		bool bAnyReachable = false;
		int iMinNextTick = iMaxTime + 1;
		for (auto it = mDirects.begin(); it != mDirects.end();)
		{
			const uint8_t iIndex = it->first;
			auto& tOffset = it->second;
			Vec3& vOffset = tOffset.m_vOffset;

			Vec3 vPoint = tTarget.m_vPos + vOffset;
			if (Vars::Aimbot::Projectile::HuntsmanPullPoint.Value && tOffset.m_bHead)
			{
				vPoint = PullPoint(vPoint, m_tInfo.m_vLocalEye, m_tInfo, tTarget.m_vPos, tTarget.m_pEntity->m_vecMins() - m_tInfo.m_vHull, tTarget.m_pEntity->m_vecMaxs() + m_tInfo.m_vHull);
				if (Vars::Aimbot::Projectile::HuntsmanPullNoZ.Value)
					vPoint.z = tTarget.m_vPos.z + vOffset.z;
			}

			uint8_t iRemaining = tOffset.m_iFlags;
			while (iRemaining)
			{
				uint8_t iType = iRemaining & -iRemaining;
				iRemaining &= ~iType;

				uint8_t iFlags = CalculateFlagsEnum::Accuracy;
				if (iType == PointFlagsEnum::Lob)
					iFlags |= CalculateFlagsEnum::LobAngle;
				int iTolerance = m_tInfo.m_bIgnoreTiming && iType == PointFlagsEnum::Lob ? std::numeric_limits<int>::max() : -1;

				Solution_t tSolution;
				switch (iType)
				{
				case PointFlagsEnum::Lob:
					if (ShouldLob(m_tMoveStorage, m_tInfo))
						goto end;
					tSolution.m_iCalculated = CalculateResultEnum::Bad; break;
				default: end:
					CalculateAngle(m_tInfo.m_vLocalEye, vPoint, i - m_tInfo.m_iLaunchDelay, tSolution, iFlags, iTolerance);
				}
				switch (tSolution.m_iCalculated)
				{
				case CalculateResultEnum::Good:
					mDirectHistory[iType].emplace_back(History_t(tTarget.m_vPos, i), tSolution.m_flPitch, tSolution.m_flYaw, tSolution.m_flTime, vPoint, iIndex, tOffset.m_bHead);
					[[fallthrough]];
				case CalculateResultEnum::Bad:
					tOffset.m_iFlags &= ~iType;
					break;
				case CalculateResultEnum::Time:
					if (m_tMoveStorage.m_bFailed)
					{
						const int iNeededTick = int(ceilf(tSolution.m_flTime / TICK_INTERVAL)) + m_tInfo.m_iLaunchDelay;
						if (iNeededTick <= iMaxTime)
						{
							bAnyReachable = true;
							iMinNextTick = std::min(iMinNextTick, std::max(i + 1, iNeededTick));
						}
					}
					break;
				}
			}

			if (!tOffset.m_iFlags)
				it = mDirects.erase(it);
			else
				++it;
		}

		bool bHasSplashSol = false;
		uint8_t iLastSplashFlags = 0;
		Solution_t tLastSplashSol = {};
		for (auto it = vSplashes.begin(); it != vSplashes.end();)
		{
			uint8_t iFlags = CalculateFlagsEnum::AccountDrag;
			if (*it == PointFlagsEnum::Lob && !m_tInfo.m_bIgnoreTiming)
				iFlags |= CalculateFlagsEnum::LobAngle;

			Solution_t tSolution;
			if (bHasSplashSol && iFlags == iLastSplashFlags)
				tSolution = tLastSplashSol;
			else
			{
				CalculateAngle(m_tInfo.m_vLocalEye, tTarget.m_vPos, i - m_tInfo.m_iLaunchDelay, tSolution, iFlags);
				bHasSplashSol = true;
				iLastSplashFlags = iFlags;
				tLastSplashSol = tSolution;
			}
			if (tSolution.m_iCalculated == CalculateResultEnum::Bad)
			{
				if (mDirects.empty())
					it = vSplashes.erase(it);
				else
					++it;
				continue;
			}

			const float flTimeTo = tSolution.m_flTime - TICKS_TO_TIME(i - m_tInfo.m_iLaunchDelay);
			if (flTimeTo > m_tInfo.m_flRadiusTime)
			{
				if (m_tMoveStorage.m_bFailed && tSolution.m_flTime - TICKS_TO_TIME(iMaxTime - m_tInfo.m_iLaunchDelay) <= m_tInfo.m_flRadiusTime)
				{
					bAnyReachable = true;
					int iSplashTick = int(floorf((tSolution.m_flTime - m_tInfo.m_flRadiusTime) / TICK_INTERVAL)) + m_tInfo.m_iLaunchDelay;
					iMinNextTick = std::min(iMinNextTick, std::max(i + 1, iSplashTick));
				}
				++it;
				continue;
			}
			if (flTimeTo < -m_tInfo.m_flRadiusTime)
			{
				it = vSplashes.erase(it);
				continue;
			}
			if (*it == PointFlagsEnum::Lob && !ShouldLob(m_tMoveStorage, m_tInfo))
			{
				++it;
				continue;
			}

			mSplashHistory[*it].emplace_back(History_t(tTarget.m_vPos, i), fabsf(flTimeTo));
			if (m_tMoveStorage.m_bFailed)
			{
				bAnyReachable = true;
				iMinNextTick = i + 1;
			}
			++it;
		}

		if (mDirects.empty() && vSplashes.empty())
			break;
		if (m_tMoveStorage.m_bFailed)
		{
			if (!bAnyReachable)
				break;
			iStationaryMinNextTick = iMinNextTick;
		}
	}

	ResetSolution();
	m_bUpdate = true;
	if (!m_tInfo.m_flRadius || Vars::Aimbot::Projectile::SplashPrediction.Value < Vars::Aimbot::Projectile::SplashPredictionEnum::Prefer)
		goto direct;
	else
		goto splash;
	while (!mDirectHistory.empty() || !mSplashHistory.empty())
	{
direct: if (HandleDirect(mDirectHistory)) break;
splash: if (HandleSplash(mSplashHistory)) break;
	}
	if (!m_bBestPlayerPathSet)
	{
		if (tTarget.m_pEntity && !tTarget.m_pEntity->GetAbsVelocity().IsZero(10.f))
			m_vBestPlayerPath = m_tMoveStorage.m_vPath;
		m_bBestPlayerPathSet = true;
	}

	tTarget.m_vPos = m_vTarget;
	tTarget.m_vAngleTo = m_vAngleTo;

	bool bMain = m_iResult == 1;
	if (bMain)
	{
		if (Vars::Colors::BoundHitboxEdge.Value.a || Vars::Colors::BoundHitboxFace.Value.a || Vars::Colors::BoundHitboxEdgeIgnoreZ.Value.a || Vars::Colors::BoundHitboxFaceIgnoreZ.Value.a)
		{
			float flProjectileTime = 0.f, flTargetTime = 0.f;
			bool bBox = Vars::Visuals::Hitbox::BoundsEnabled.Value & Vars::Visuals::Hitbox::BoundsEnabledEnum::OnShot;
			bool bPoint = Vars::Visuals::Hitbox::BoundsEnabled.Value & Vars::Visuals::Hitbox::BoundsEnabledEnum::AimPoint;
			bool bTimed = !Vars::Visuals::Prediction::PlayerDrawDuration.Value;
			if (bTimed)
			{
				flProjectileTime = TICKS_TO_TIME(m_vProjectilePath.size());
				flTargetTime = m_tMoveStorage.m_bFailed ? flProjectileTime : TICKS_TO_TIME(m_vPlayerPath.size());
			}
			if (bBox)
			{
				float flDuration = bTimed ? flTargetTime : Vars::Visuals::Hitbox::DrawDuration.Value;
				if (Vars::Colors::BoundHitboxEdgeIgnoreZ.Value.a || Vars::Colors::BoundHitboxFaceIgnoreZ.Value.a)
					m_vBoxes.emplace_back(m_vPredicted, tTarget.m_pEntity->m_vecMins(), tTarget.m_pEntity->m_vecMaxs(), Vec3(), I::GlobalVars->curtime + flDuration, Vars::Colors::BoundHitboxEdgeIgnoreZ.Value, Vars::Colors::BoundHitboxFaceIgnoreZ.Value);
				if (Vars::Colors::BoundHitboxEdge.Value.a || Vars::Colors::BoundHitboxFace.Value.a)
					m_vBoxes.emplace_back(m_vPredicted, tTarget.m_pEntity->m_vecMins(), tTarget.m_pEntity->m_vecMaxs(), Vec3(), I::GlobalVars->curtime + flDuration, Vars::Colors::BoundHitboxEdge.Value, Vars::Colors::BoundHitboxFace.Value, true);
			}
			if (bPoint)
			{
				float flDuration = bTimed ? flProjectileTime : Vars::Visuals::Hitbox::DrawDuration.Value;
				if (Vars::Colors::BoundHitboxEdgeIgnoreZ.Value.a || Vars::Colors::BoundHitboxFaceIgnoreZ.Value.a)
					m_vBoxes.emplace_back(m_vTarget, Vec3::Get(-1), Vec3::Get(1), Vec3(), I::GlobalVars->curtime + flDuration, Vars::Colors::BoundHitboxEdgeIgnoreZ.Value, Vars::Colors::BoundHitboxFaceIgnoreZ.Value);
				if (Vars::Colors::BoundHitboxEdge.Value.a || Vars::Colors::BoundHitboxFace.Value.a)
					m_vBoxes.emplace_back(m_vTarget, Vec3::Get(-1), Vec3::Get(1), Vec3(), I::GlobalVars->curtime + flDuration, Vars::Colors::BoundHitboxEdge.Value, Vars::Colors::BoundHitboxFace.Value, true);
			}
		}
	}

	return m_iResult;
}

bool CAimbotProjectile::AutoAirblast(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd, CBaseEntity* pProjectile)
{
	auto vTargets = F::AimbotGlobal.ManageTargets(GetTargets, pLocal, pWeapon, Vars::Aimbot::General::TargetSelectionProjectile.Value);
	if (vTargets.empty())
		return false;

	m_iWeaponID = pWeapon->GetWeaponID();
	m_iMethod = Vars::Aimbot::General::AimTypeEnum::Silent;
	m_vBestPlayerPath.clear();
	m_bBestPlayerPathSet = false;
	m_bBlockAimAnglesDraw = false;

	for (auto& tTarget : vTargets)
	{
		m_flTimeTo = std::numeric_limits<float>::max();
		m_vPlayerPath.clear(); m_vProjectilePath.clear(); m_vBoxes.clear();

		const bool bResult = CanHit(tTarget, pLocal, pWeapon, pProjectile);
		if (!bResult) 
		{ 
			if (m_flAimAnglesSetTime != I::GlobalVars->curtime && m_bBestPlayerPathSet)
				m_bBlockAimAnglesDraw = true;
			continue; 
		}

		m_vAimAngles = m_vPlainAngles;
		m_flAimAnglesSetTime = I::GlobalVars->curtime;
		G::Attacking = true;
		DrawVisuals(1, tTarget, m_vPlayerPath, m_vProjectilePath, m_vBoxes);

		Aim(pCmd, tTarget.m_vAngleTo);
		return true;
	}

	if (Vars::Visuals::Prediction::BestPath.Value && !m_vBestPlayerPath.empty())
	{
		if (Vars::Colors::BestPathIgnoreZ.Value.a)
			G::PathStorage.emplace_back(m_vBestPlayerPath, I::GlobalVars->curtime + TICK_INTERVAL, Vars::Colors::BestPathIgnoreZ.Value, Vars::Visuals::Prediction::BestPath.Value);
		if (Vars::Colors::BestPath.Value.a)
			G::PathStorage.emplace_back(m_vBestPlayerPath, I::GlobalVars->curtime + TICK_INTERVAL, Vars::Colors::BestPath.Value, Vars::Visuals::Prediction::BestPath.Value, true);
	}

	return false;
}

bool CAimbotProjectile::AimPasstimePass(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	return RunPasstime(pLocal, pWeapon, pCmd);
}

std::vector<Target_t> CAimbotProjectile::GetAbilityTargets(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	return F::AimbotGlobal.ManageTargets(GetTargets, pLocal, pWeapon, Vars::Aimbot::General::TargetSelectionProjectile.Value);
}

void CAimbotProjectile::ShowTarget(int iResult, Target_t& tTarget)
{
	DrawVisuals(iResult, tTarget, m_vPlayerPath, m_vProjectilePath, m_vBoxes);
}
