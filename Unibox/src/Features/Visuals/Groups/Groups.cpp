#include "Groups.h"

#include "../../Binds/Binds.h"
#include "../../Players/PlayerUtils.h"
#include "../../Simulation/ProjectileSimulation/ProjectileSimulation.h"

#include <algorithm>

static inline bool ShouldTargetTeam(const Group_t& tGroup, int iBit, CBaseEntity* pEntity, CTFPlayer* pLocal)
{
	if (!(tGroup.m_iTargets & iBit))
		return false;

	if (pEntity->m_iTeamNum() != pLocal->m_iTeamNum()
		? !(tGroup.m_iConditions & ConditionsEnum::Enemy)
		: !(tGroup.m_iConditions & ConditionsEnum::Team))
	{
		return false;
	}

	const int iTeam = pEntity->m_iTeamNum();
	const bool bHasTeamFilter = tGroup.m_iConditions & (ConditionsEnum::BLU | ConditionsEnum::RED);
	if (bHasTeamFilter
		&& (iTeam != TF_TEAM_BLUE || !(tGroup.m_iConditions & ConditionsEnum::BLU))
		&& (iTeam != TF_TEAM_RED || !(tGroup.m_iConditions & ConditionsEnum::RED)))
		return false;

	return true;
}

static inline bool HasRole(uint32_t uAccountID, int iRole)
{
	if (!uAccountID)
		return false;

	if (F::PlayerUtils.HasTag(uAccountID, iRole))
		return true;

	const int iTag = F::PlayerUtils.IndexToTag(iRole);
	if (iTag == FRIEND_TAG)
		return H::Entities.IsFriend(uAccountID);
	if (iTag == PARTY_TAG)
		return H::Entities.InParty(uAccountID);
	if (iTag == F2P_TAG)
		return H::Entities.IsF2P(uAccountID);

	return false;
}

static inline bool ShouldTargetRole(const Group_t& tGroup, CBaseEntity* pOwner)
{
	if (tGroup.m_vRoles.empty())
		return true;

	if (!pOwner || !pOwner->IsPlayer())
		return false;

	const uint32_t uAccountID = F::PlayerUtils.GetAccountID(pOwner->entindex());
	for (int iRole : tGroup.m_vRoles)
	{
		if (HasRole(uAccountID, iRole))
			return true;
	}

	return false;
}

static inline bool ShouldTargetOwner(const Group_t& tGroup, int iBit, CBaseEntity* pOwner, CBaseEntity* pEntity, CTFPlayer* pLocal)
{
	if (!(tGroup.m_iTargets & iBit))
		return false;

	if (!ShouldTargetRole(tGroup, pOwner))
		return false;

	if (tGroup.m_iConditions & ConditionsEnum::Local && pOwner == pLocal
		|| tGroup.m_iConditions & ConditionsEnum::Friends && H::Entities.IsFriend(pOwner->entindex())
		|| tGroup.m_iConditions & ConditionsEnum::Party && H::Entities.InParty(pOwner->entindex())
		|| tGroup.m_iConditions & ConditionsEnum::Priority && F::PlayerUtils.IsPrioritized(pOwner->entindex())
		|| tGroup.m_iConditions & ConditionsEnum::Target && pEntity->entindex() == G::AimTarget.m_iEntIndex)
		return true;

	return ShouldTargetTeam(tGroup, iBit, pEntity, pLocal);
}

static inline bool ShouldTargetPlayer(const Group_t& tGroup, int iBit, CBaseEntity* pEntity, CTFPlayer* pLocal)
{
	if (!(tGroup.m_iTargets & iBit))
		return false;

	auto pPlayer = pEntity->As<CTFPlayer>();
	if (!pPlayer->IsAlive() || pPlayer->IsAGhost())
		return false;

	if (tGroup.m_iPlayers)
	{
		if (tGroup.m_iPlayers & PlayerEnum::Classes)
		{
			int iFlag = 0;
			switch (pPlayer->m_iClass())
			{
			case TF_CLASS_SCOUT: iFlag = PlayerEnum::Scout; break;
			case TF_CLASS_SOLDIER: iFlag = PlayerEnum::Soldier; break;
			case TF_CLASS_PYRO: iFlag = PlayerEnum::Pyro; break;
			case TF_CLASS_DEMOMAN: iFlag = PlayerEnum::Demoman; break;
			case TF_CLASS_HEAVY: iFlag = PlayerEnum::Heavy; break;
			case TF_CLASS_ENGINEER: iFlag = PlayerEnum::Engineer; break;
			case TF_CLASS_MEDIC: iFlag = PlayerEnum::Medic; break;
			case TF_CLASS_SNIPER: iFlag = PlayerEnum::Sniper; break;
			case TF_CLASS_SPY: iFlag = PlayerEnum::Spy; break;
			}
			if (!(tGroup.m_iPlayers & iFlag))
				return false;
		}
		if (tGroup.m_iPlayers & PlayerEnum::Conds)
		{
			if (tGroup.m_iPlayers & PlayerEnum::Invulnerable && !pPlayer->IsInvulnerable()
				|| tGroup.m_iPlayers & PlayerEnum::Crits && !pPlayer->IsCritBoosted()
				|| tGroup.m_iPlayers & PlayerEnum::Invisible && ((tGroup.m_iPlayers & PlayerEnum::NotInvis) ? pPlayer->IsInvisible() : !pPlayer->IsInvisible())
				|| tGroup.m_iPlayers & PlayerEnum::Disguise && !pPlayer->InCond(TF_COND_DISGUISED)
				|| tGroup.m_iPlayers & PlayerEnum::Hurt && pPlayer->m_iHealth() >= pPlayer->GetMaxHealth())
				return false;
		}
	}

	return ShouldTargetOwner(tGroup, iBit, pEntity, pEntity, pLocal);
}

static inline bool ShouldTargetBuilding(const Group_t& tGroup, int iBit, CBaseEntity* pOwner, CBaseEntity* pEntity, CTFPlayer* pLocal)
{
	if (!(tGroup.m_iTargets & iBit))
		return false;

	auto pBuilding = pEntity->As<CBaseObject>();
	if (!pBuilding->m_iHealth() || pBuilding->m_bCarried())
		return false;

	if (tGroup.m_iBuildings)
	{
		if (tGroup.m_iBuildings & BuildingEnum::Classes)
		{
			int iFlag = 0;
			switch (pBuilding->GetClassID())
			{
			case ETFClassID::CObjectSentrygun: iFlag = BuildingEnum::Sentry; break;
			case ETFClassID::CObjectDispenser: iFlag = BuildingEnum::Dispenser; break;
			case ETFClassID::CObjectTeleporter: iFlag = BuildingEnum::Teleporter; break;
			}
			if (!(tGroup.m_iBuildings & iFlag))
				return false;
		}
		if (tGroup.m_iBuildings & BuildingEnum::Conds)
		{
			if (tGroup.m_iBuildings & BuildingEnum::Hurt && pBuilding->m_iHealth() >= pBuilding->m_iMaxHealth())
				return false;
		}
	}

	return ShouldTargetOwner(tGroup, iBit, pOwner, pEntity, pLocal);
}

static inline bool ShouldTargetProjectile(const Group_t& tGroup, int iBit, CBaseEntity* pOwner, CBaseEntity* pEntity, CTFPlayer* pLocal)
{
	if (!(tGroup.m_iTargets & iBit))
		return false;

	if (tGroup.m_iProjectiles)
	{
		if (tGroup.m_iProjectiles & ProjectileEnum::Classes)
		{
			int iFlag = ProjectileEnum::Misc;
			switch (pEntity->GetClassID())
			{
			case ETFClassID::CTFProjectile_Rocket:
			case ETFClassID::CTFProjectile_EnergyBall:
			case ETFClassID::CTFProjectile_SentryRocket: iFlag = ProjectileEnum::Rocket; break;
			case ETFClassID::CTFGrenadePipebombProjectile: iFlag = pEntity->As<CTFGrenadePipebombProjectile>()->HasStickyEffects() ? ProjectileEnum::Sticky : ProjectileEnum::Pipe; break;
			case ETFClassID::CTFProjectile_Arrow: iFlag = pEntity->As<CTFProjectile_Arrow>()->m_iProjectileType() == TF_PROJECTILE_BUILDING_REPAIR_BOLT ? ProjectileEnum::Repair : ProjectileEnum::Arrow; break;
			case ETFClassID::CTFProjectile_HealingBolt: iFlag = ProjectileEnum::Heal; break;
			case ETFClassID::CTFProjectile_Flare: iFlag = ProjectileEnum::Flare; break;
			case ETFClassID::CTFProjectile_BallOfFire: iFlag = ProjectileEnum::Fire; break;
			case ETFClassID::CTFProjectile_Cleaver: iFlag = ProjectileEnum::Cleaver; break;
			case ETFClassID::CTFProjectile_JarMilk:
			case ETFClassID::CTFProjectile_ThrowableBreadMonster: iFlag = ProjectileEnum::Milk; break;
			case ETFClassID::CTFProjectile_Jar: iFlag = ProjectileEnum::Jarate; break;
			case ETFClassID::CTFProjectile_JarGas: iFlag = ProjectileEnum::Gas; break;
			case ETFClassID::CTFBall_Ornament: iFlag = ProjectileEnum::Bauble; break;
			case ETFClassID::CTFStunBall: iFlag = ProjectileEnum::Baseball; break;
			case ETFClassID::CTFProjectile_EnergyRing: iFlag = ProjectileEnum::Energy; break;
			case ETFClassID::CTFProjectile_MechanicalArmOrb: iFlag = ProjectileEnum::ShortCircuit; break;
			case ETFClassID::CTFProjectile_SpellMeteorShower: iFlag = ProjectileEnum::MeteorShower; break;
			case ETFClassID::CTFProjectile_SpellLightningOrb: iFlag = ProjectileEnum::Lightning; break;
			case ETFClassID::CTFProjectile_SpellFireball: iFlag = ProjectileEnum::Fireball; break;
			case ETFClassID::CTFWeaponBaseMerasmusGrenade: iFlag = ProjectileEnum::Bomb; break;
			case ETFClassID::CTFProjectile_SpellBats:
			case ETFClassID::CTFProjectile_SpellKartBats: iFlag = ProjectileEnum::Bats; break;
			case ETFClassID::CTFProjectile_SpellMirv:
			case ETFClassID::CTFProjectile_SpellPumpkin: iFlag = ProjectileEnum::Pumpkin; break;
			case ETFClassID::CTFProjectile_SpellSpawnBoss: iFlag = ProjectileEnum::Monoculus; break;
			case ETFClassID::CTFProjectile_SpellSpawnHorde:
			case ETFClassID::CTFProjectile_SpellSpawnZombie: iFlag = ProjectileEnum::Skeleton; break;
			}
			if (!(tGroup.m_iProjectiles & iFlag))
				return false;
		}
		if (tGroup.m_iProjectiles & ProjectileEnum::Conds)
		{
			bool bCrit = false, bMinicrit = false;
			switch (pEntity->GetClassID())
			{
			case ETFClassID::CTFWeaponBaseMerasmusGrenade:
			case ETFClassID::CTFGrenadePipebombProjectile:
			case ETFClassID::CTFStunBall:
			case ETFClassID::CTFBall_Ornament:
			case ETFClassID::CTFProjectile_Jar:
			case ETFClassID::CTFProjectile_Cleaver:
			case ETFClassID::CTFProjectile_JarGas:
			case ETFClassID::CTFProjectile_JarMilk:
			case ETFClassID::CTFProjectile_SpellBats:
			case ETFClassID::CTFProjectile_SpellKartBats:
			case ETFClassID::CTFProjectile_SpellMeteorShower:
			case ETFClassID::CTFProjectile_SpellMirv:
			case ETFClassID::CTFProjectile_SpellPumpkin:
			case ETFClassID::CTFProjectile_SpellSpawnBoss:
			case ETFClassID::CTFProjectile_SpellSpawnHorde:
			case ETFClassID::CTFProjectile_SpellSpawnZombie:
				bCrit = pEntity->As<CTFWeaponBaseGrenadeProj>()->m_bCritical();
				bMinicrit = pEntity->As<CTFWeaponBaseGrenadeProj>()->m_iDeflected() && (pEntity->GetClassID() != ETFClassID::CTFGrenadePipebombProjectile || !pEntity->GetAbsVelocity().IsZero());
				break;
			case ETFClassID::CTFProjectile_Arrow:
			case ETFClassID::CTFProjectile_HealingBolt:
				bCrit = pEntity->As<CTFProjectile_Arrow>()->m_bCritical();
				bMinicrit = pEntity->As<CTFBaseRocket>()->m_iDeflected();
				break;
			case ETFClassID::CTFProjectile_Rocket:
			case ETFClassID::CTFProjectile_BallOfFire:
			case ETFClassID::CTFProjectile_MechanicalArmOrb:
			case ETFClassID::CTFProjectile_SentryRocket:
			case ETFClassID::CTFProjectile_SpellFireball:
			case ETFClassID::CTFProjectile_SpellLightningOrb:
				bCrit = pEntity->As<CTFProjectile_Rocket>()->m_bCritical();
				bMinicrit = pEntity->As<CTFBaseRocket>()->m_iDeflected();
				break;
			case ETFClassID::CTFProjectile_EnergyBall:
				bMinicrit = pEntity->As<CTFProjectile_EnergyBall>()->m_bChargedShot() || pEntity->As<CTFBaseRocket>()->m_iDeflected();
				break;
			case ETFClassID::CTFProjectile_Flare:
				bCrit = pEntity->As<CTFProjectile_Flare>()->m_bCritical();
				bMinicrit = pEntity->As<CTFBaseRocket>()->m_iDeflected();
				break;
			}

				if (!(tGroup.m_iProjectiles & ProjectileEnum::Crit && bCrit)
				&& !(tGroup.m_iProjectiles & ProjectileEnum::Minicrit && bMinicrit))
				return false;
		}
	}

	return ShouldTargetOwner(tGroup, iBit, pOwner, pEntity, pLocal);
}

static inline bool ShouldTarget(const Group_t& tGroup, CBaseEntity* pEntity, CTFPlayer* pLocal, bool bModels)
{
	if (tGroup.m_iConditions & ConditionsEnum::Dormant)
	{
		if (!pEntity->IsDormant())
			return false;

		switch (pEntity->GetClassID())
		{
		case ETFClassID::CTFPlayer:
		case ETFClassID::CObjectSentrygun:
		case ETFClassID::CObjectDispenser:
		case ETFClassID::CObjectTeleporter:
			if (!H::Entities.GetDormancy(pEntity->entindex()))
				return false;
		}
	}
	else if (pEntity->IsDormant())
		return false;

	if (bModels && !pEntity->IsWearableVM())
	{
		const int iTarget = pEntity->IsBaseCombatWeapon() ? TargetsEnum::Weapons
			: pEntity->IsWearable() ? TargetsEnum::Wearables : 0;
		if (iTarget && tGroup.m_iTargets & iTarget)
		{
			auto pOwner = pEntity->m_hOwnerEntity().Get();
			return pOwner && pOwner->IsPlayer()
				? ShouldTargetPlayer(tGroup, iTarget, pOwner, pLocal)
				: ShouldTargetTeam(tGroup, iTarget, pEntity, pLocal);
		}
	}

	switch (pEntity->GetClassID())
	{
	case ETFClassID::CTFPlayer:
		return ShouldTargetPlayer(tGroup, TargetsEnum::Players, pEntity, pLocal);
	case ETFClassID::CObjectSentrygun:
	case ETFClassID::CObjectDispenser:
	case ETFClassID::CObjectTeleporter:
	{
		auto pOwner = pEntity->As<CBaseObject>()->m_hBuilder().Get();
		if (!pOwner) pOwner = pEntity;
		return ShouldTargetBuilding(tGroup, TargetsEnum::Buildings, pOwner, pEntity, pLocal);
	}
	case ETFClassID::CBaseProjectile:
	case ETFClassID::CBaseGrenade:
	case ETFClassID::CTFWeaponBaseGrenadeProj:
	case ETFClassID::CTFWeaponBaseMerasmusGrenade:
	case ETFClassID::CTFGrenadePipebombProjectile:
	case ETFClassID::CTFStunBall:
	case ETFClassID::CTFBall_Ornament:
	case ETFClassID::CTFProjectile_Jar:
	case ETFClassID::CTFProjectile_Cleaver:
	case ETFClassID::CTFProjectile_JarGas:
	case ETFClassID::CTFProjectile_JarMilk:
	case ETFClassID::CTFProjectile_SpellBats:
	case ETFClassID::CTFProjectile_SpellKartBats:
	case ETFClassID::CTFProjectile_SpellMeteorShower:
	case ETFClassID::CTFProjectile_SpellMirv:
	case ETFClassID::CTFProjectile_SpellPumpkin:
	case ETFClassID::CTFProjectile_SpellSpawnBoss:
	case ETFClassID::CTFProjectile_SpellSpawnHorde:
	case ETFClassID::CTFProjectile_SpellSpawnZombie:
	case ETFClassID::CTFProjectile_SpellTransposeTeleport:
	case ETFClassID::CTFProjectile_Throwable:
	case ETFClassID::CTFProjectile_ThrowableBreadMonster:
	case ETFClassID::CTFProjectile_ThrowableBrick:
	case ETFClassID::CTFProjectile_ThrowableRepel:
	case ETFClassID::CTFBaseRocket:
	case ETFClassID::CTFFlameRocket:
	case ETFClassID::CTFProjectile_Arrow:
	case ETFClassID::CTFProjectile_GrapplingHook:
	case ETFClassID::CTFProjectile_HealingBolt:
	case ETFClassID::CTFProjectile_Rocket:
	case ETFClassID::CTFProjectile_BallOfFire:
	case ETFClassID::CTFProjectile_MechanicalArmOrb:
	case ETFClassID::CTFProjectile_SentryRocket:
	case ETFClassID::CTFProjectile_SpellFireball:
	case ETFClassID::CTFProjectile_SpellLightningOrb:
	case ETFClassID::CTFProjectile_SpellKartOrb:
	case ETFClassID::CTFProjectile_EnergyBall:
	case ETFClassID::CTFProjectile_Flare:
	case ETFClassID::CTFBaseProjectile:
	case ETFClassID::CTFProjectile_EnergyRing:
	{
		auto pOwner = F::ProjSim.GetEntities(pEntity).second->As<CBaseEntity>();
		if (!pOwner) pOwner = pEntity;
		return ShouldTargetProjectile(tGroup, TargetsEnum::Projectiles, pOwner, pEntity, pLocal);
	}
	case ETFClassID::CTFRagdoll:
	case ETFClassID::CRagdollProp:
	case ETFClassID::CRagdollPropAttached:
	{
		if (!bModels)
			return false;

		auto pOwner = pEntity->As<CTFRagdoll>()->m_hPlayer().Get();
		if (!pOwner) pOwner = pEntity;
		return ShouldTargetOwner(tGroup, TargetsEnum::Ragdolls, pOwner, pEntity, pLocal);
	}
	case ETFClassID::CCaptureFlag:
		return ShouldTargetTeam(tGroup, TargetsEnum::Objective, pEntity, pLocal);
	case ETFClassID::CTFBaseBoss:
	case ETFClassID::CTFTankBoss:
	case ETFClassID::CMerasmus:
	case ETFClassID::CEyeballBoss:
	case ETFClassID::CHeadlessHatman:
	case ETFClassID::CZombie:
		if (pEntity->IsInValidTeam())
		{
			if (auto pOwner = pEntity->m_hOwnerEntity().Get())
				return ShouldTargetOwner(tGroup, TargetsEnum::NPCs, pOwner, pEntity, pLocal);
			return ShouldTargetTeam(tGroup, TargetsEnum::NPCs, pEntity, pLocal);
		}
		return tGroup.m_iTargets & TargetsEnum::NPCs;
	case ETFClassID::CBaseAnimating:
	{
		auto uHash = H::Entities.GetModel(pEntity->entindex());
		if (H::Entities.IsHealth(uHash))
			return tGroup.m_iTargets & TargetsEnum::Health;
		else if (H::Entities.IsAmmo(uHash))
			return tGroup.m_iTargets & TargetsEnum::Ammo;
		else if (H::Entities.IsPowerup(uHash))
			return tGroup.m_iTargets & TargetsEnum::Powerups;
		else if (H::Entities.IsSpellbook(uHash))
			return tGroup.m_iTargets & TargetsEnum::Spellbook;
		break;
	}
	case ETFClassID::CTFAmmoPack:
		return tGroup.m_iTargets & TargetsEnum::Ammo;
	case ETFClassID::CCurrencyPack:
		return tGroup.m_iTargets & TargetsEnum::Money;
	case ETFClassID::CHalloweenGiftPickup:
		return tGroup.m_iTargets & TargetsEnum::Gargoyle;
	case ETFClassID::CTFGenericBomb:
	case ETFClassID::CTFPumpkinBomb:
		return tGroup.m_iTargets & TargetsEnum::Bombs;
	case ETFClassID::CTFMedigunShield:
		return false;
	}

	if (bModels)
	{
		auto pOwner = pEntity->m_hOwnerEntity().Get();
		if (pOwner && pOwner->IsPlayer())
			return ShouldTargetPlayer(tGroup, TargetsEnum::Players, pOwner, pLocal);
	}

	return false;
}



void CGroups::Store(CTFPlayer* pLocal)
{
	auto pRuntime = std::make_shared<RuntimeGroups_t>();
	{
		std::scoped_lock tBindsLock(F::Binds.m_mMutex);
		auto tGroupsLock = LockEditable();
		pRuntime->m_vGroups = m_vGroups;
		pRuntime->m_iActiveGroups = static_cast<unsigned int>(Vars::Overlay::ActiveGroups.Value);
	}
	if (!pLocal || !GroupsActive(*pRuntime))
	{
		m_spRuntime.store(std::move(pRuntime), std::memory_order_release);
		return;
	}

	bool bAnyEntityVisuals = false;
	bool bAnyModelVisuals = false;
	bool bAnyModelConsumers = false;
	const Group_t* aGroups[MAX_GROUPS];
	size_t iActiveCount = 0;
	for (int i = static_cast<int>(std::min(pRuntime->m_vGroups.size(), size_t(MAX_GROUPS))) - 1; i >= 0; i--)
	{
		if (!(pRuntime->m_iActiveGroups & (1u << i)))
			continue;

		const auto& tGroup = pRuntime->m_vGroups[i];
		aGroups[iActiveCount++] = &tGroup;
		if (tGroup.m_tOverlay.Draw || tGroup.m_bOffscreenArrows
			|| (tGroup.m_iTrajectory & TrajectoryEnum::Enabled)
			|| (tGroup.m_iSightlines & SightlinesEnum::Enabled))
			bAnyEntityVisuals = true;
		if (tGroup.m_tModelStyle(false) || tGroup.m_tGlow()
			|| ((tGroup.m_iRecords & RecordsEnum::Enabled) && (tGroup.m_tRecordsStyle(false) || tGroup.m_tRecordsGlow())))
			bAnyModelVisuals = true;
		if (tGroup.m_tModelStyle() || tGroup.m_tGlow()
			|| ((tGroup.m_iRecords & RecordsEnum::Enabled) && (tGroup.m_tRecordsStyle(false) || tGroup.m_tRecordsGlow())))
			bAnyModelConsumers = true;
	}
	bAnyModelVisuals &= bAnyModelConsumers;
	if (!bAnyEntityVisuals && !bAnyModelVisuals)
	{
		m_spRuntime.store(std::move(pRuntime), std::memory_order_release);
		return;
	}

	auto fGetGroup = [&](CBaseEntity* pEntity, bool bModels) -> const Group_t*
		{
			for (size_t i = 0; i < iActiveCount; i++)
				if (ShouldTarget(*aGroups[i], pEntity, pLocal, bModels))
					return aGroups[i];
			return nullptr;
		};
	const int iHighest = I::ClientEntityList->GetHighestEntityIndex();
	for (int n = 1; n <= iHighest; n++)
	{
		auto pEntity = I::ClientEntityList->GetClientEntity(n)->As<CBaseEntity>();
		if (!pEntity)
			continue;

		if (bAnyEntityVisuals)
			if (auto pGroup = fGetGroup(pEntity, false))
					pRuntime->m_mEntities.insert_or_assign(pEntity, pGroup);
		if (bAnyModelVisuals)
			if (auto pGroup = fGetGroup(pEntity, true))
					pRuntime->m_mModels.insert_or_assign(pEntity, pGroup);
	}
	m_spRuntime.store(std::move(pRuntime), std::memory_order_release);
}

CGroups::GroupRef_t CGroups::GetGroup(CBaseEntity* pEntity, bool bModels)
{
	auto pRuntime = GetSnapshot();
	if (!pRuntime)
		return {};

	const auto& mGroups = bModels ? pRuntime->m_mModels : pRuntime->m_mEntities;
	if (auto it = mGroups.find(pEntity); it != mGroups.end())
		return GroupRef_t(pRuntime, it->second);

	return {};
}

CGroups::GroupMapRef_t CGroups::GetGroup(bool bModels)
{
	auto pRuntime = GetSnapshot();
	return GroupMapRef_t(pRuntime, bModels ? &pRuntime->m_mModels : &pRuntime->m_mEntities);
}

bool CGroups::IsModelOnScreen(CBaseEntity* pEntity)
{
	auto pRuntime = GetSnapshot();
	if (!pRuntime || !pEntity)
		return false;
	{
		std::scoped_lock lock(pRuntime->m_tModelOnScreenMutex);
		if (const auto it = pRuntime->m_mModelOnScreen.find(pEntity); it != pRuntime->m_mModelOnScreen.end())
			return it->second;
	}
	const bool bOnScreen = SDK::IsOnScreen(pEntity, false);
	{
		std::scoped_lock lock(pRuntime->m_tModelOnScreenMutex);
		return pRuntime->m_mModelOnScreen.try_emplace(pEntity, bOnScreen).first->second;
	}
}

CGroups::GroupRef_t CGroups::GetGroup(int iType, CBaseEntity* pEntity)
{
	auto pRuntime = GetSnapshot();
	if (!pRuntime || !GroupsActive(*pRuntime))
		return {};

	for (int i = static_cast<int>(std::min(pRuntime->m_vGroups.size(), size_t(MAX_GROUPS))) - 1; i >= 0; i--)
	{
		const auto& tGroup = pRuntime->m_vGroups[i];

		if (!(pRuntime->m_iActiveGroups & (1u << i)))
			continue;

			if (!(tGroup.m_iTargets & iType) || pEntity && (tGroup.m_iConditions & ConditionsEnum::Dormant ? !pEntity->IsDormant() : pEntity->IsDormant()))
			continue;

		return GroupRef_t(pRuntime, &tGroup);
	}

	return {};
}

bool CGroups::GetGroup(int iType)
{
	auto pRuntime = GetSnapshot();
	if (!pRuntime || !GroupsActive(*pRuntime))
		return false;

	for (int i = static_cast<int>(std::min(pRuntime->m_vGroups.size(), size_t(MAX_GROUPS))) - 1; i >= 0; i--) // reverse so back groups have higher priority
	{
		const auto& tGroup = pRuntime->m_vGroups[i];

		if (!(pRuntime->m_iActiveGroups & (1u << i)))
			continue;

			if (!(tGroup.m_iTargets & iType))
			continue;

		return true;
	}

	return false;
}

Color_t CGroups::GetColor(CBaseEntity* pEntity, const Group_t* pGroup)
{
	if (!pGroup->m_bTagsOverrideColor)
		return pGroup->m_tColor;

	if (!pEntity->IsPlayer())
	{
		pEntity = pEntity->IsBuilding() ? pEntity->As<CBaseObject>()->m_hBuilder()
			: pEntity->IsProjectile() ? F::ProjSim.GetEntities(pEntity).second
			: pEntity->m_hOwnerEntity();
		if (!pEntity || !pEntity->IsPlayer())
			return pGroup->m_tColor;
	}

	auto pTag = F::PlayerUtils.GetSignificantTag(pEntity->entindex());
	if (!pTag)
		return pGroup->m_tColor;

	return pTag->m_tColor.Alpha(pGroup->m_tColor.a);
}

bool CGroups::GroupsActive(const RuntimeGroups_t& tGroups) const
{
	if (!tGroups.m_iActiveGroups || tGroups.m_vGroups.empty())
		return false;

	const size_t iCount = std::min(tGroups.m_vGroups.size(), size_t(MAX_GROUPS));
	for (size_t i = 0; i < iCount; i++)
	{
		if (!(tGroups.m_iActiveGroups & (1u << i)))
			continue;

		const auto& tGroup = tGroups.m_vGroups[i];
		if (tGroup.m_tOverlay.Draw || tGroup.m_tModelStyle(false) || tGroup.m_tGlow()
			|| tGroup.m_bOffscreenArrows || tGroup.m_bPickupTimer
			|| ((tGroup.m_iRecords & RecordsEnum::Enabled) && (tGroup.m_tRecordsStyle(false) || tGroup.m_tRecordsGlow()))
			|| (tGroup.m_iTrajectory & TrajectoryEnum::Enabled)
			|| (tGroup.m_iSightlines & SightlinesEnum::Enabled))
			return true;
	}
	return false;
}

bool CGroups::GroupsActive()
{
	auto pRuntime = GetSnapshot();
	return pRuntime && GroupsActive(*pRuntime);
}

void CGroups::UpdateValues()
{
	std::scoped_lock tBindsLock(F::Binds.m_mMutex);
	auto tGroupsLock = LockEditable();
	if (m_vGroupNames.size() == m_vGroups.size()
		&& std::equal(m_vGroups.begin(), m_vGroups.end(), m_vGroupNames.begin(),
			[](const Group_t& tGroup, const std::string& sName) { return tGroup.m_sName == sName; }))
		return;
	auto& vValues = Vars::Overlay::ActiveGroups.m_vValues;
	vValues.clear();
	m_vGroupNames.clear();
	m_vGroupNames.reserve(MAX_GROUPS);
	for (const auto& tGroup : m_vGroups)
		m_vGroupNames.push_back(tGroup.m_sName);
	for (const auto& sName : m_vGroupNames)
		vValues.push_back(sName.c_str());
}

void CGroups::Move(int i1, int i2)
{
	auto tLock = LockEditable();
	m_vGroups.insert(std::next(m_vGroups.begin(), i2 + (i1 < i2 ? 1 : 0)), m_vGroups[i1]);
	m_vGroups.erase(std::next(m_vGroups.begin(), i1 + (i1 > i2 ? 1 : 0)));
}
