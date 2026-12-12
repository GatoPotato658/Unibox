#include "AimMelee.h"
#include "../../../Utils/Profiler/Profiler.h"

#include "../Aim.h"
#include "../../Simulation/MovementSimulation/MovementSimulation.h"
#include "../../EnginePrediction/EnginePrediction.h"
#include "../../Ticks/Ticks.h"
#include "../../Visuals/Visuals.h"
#include "../../NavBot/BotUtils.h"
#include "../../ACcompat/ACcompat.h"

static inline bool AimFriendlyBuilding(CTFPlayer* pLocal, CBaseObject* pBuilding)
{
	int iCurrMetal = pLocal->m_iMetalCount();

	bool bShouldRepair = false;
	switch (pBuilding->GetClassID())
	{
	case ETFClassID::CObjectSentrygun:
		if (Vars::Aim::AutoEngie::AutoRepair.Value & Vars::Aim::AutoEngie::AutoRepairEnum::Sentry)
		{
			int iShells, iMaxShells, iRockets, iMaxRockets; pBuilding->As<CObjectSentrygun>()->GetAmmoCount(iShells, iMaxShells, iRockets, iMaxRockets);
			if (iCurrMetal && (iShells < iMaxShells || iRockets < iMaxRockets))
				return true;
			bShouldRepair = true;
		}
		break;
	case ETFClassID::CObjectDispenser:
		if (Vars::Aim::AutoEngie::AutoRepair.Value & Vars::Aim::AutoEngie::AutoRepairEnum::Dispenser)
			bShouldRepair = true;
		break;
	case ETFClassID::CObjectTeleporter:
		if (Vars::Aim::AutoEngie::AutoRepair.Value & Vars::Aim::AutoEngie::AutoRepairEnum::Teleporter)
			bShouldRepair = true;
		break;
	default:
		break;
	}

	if (bShouldRepair && ((iCurrMetal && pBuilding->m_iHealth() != pBuilding->m_iMaxHealth()) || pBuilding->m_bHasSapper() || pBuilding->m_bBuilding()))
		return true;

	if (iCurrMetal && Vars::Aim::AutoEngie::AutoUpgrade.Value && !pBuilding->m_bMiniBuilding())
	{
		int iUpgradeLevel = pBuilding->m_iUpgradeLevel();

		int iMaxLevel = 0;
		switch (pBuilding->GetClassID())
		{
		case ETFClassID::CObjectSentrygun:
			if (!(Vars::Aim::AutoEngie::AutoUpgrade.Value & Vars::Aim::AutoEngie::AutoUpgradeEnum::Sentry))
				return false;
			iMaxLevel = Vars::Aim::AutoEngie::AutoUpgradeSentryLVL.Value;
			break;
		case ETFClassID::CObjectDispenser:
			if (!(Vars::Aim::AutoEngie::AutoUpgrade.Value & Vars::Aim::AutoEngie::AutoUpgradeEnum::Dispenser))
				return false;
			iMaxLevel = Vars::Aim::AutoEngie::AutoUpgradeDispenserLVL.Value;
			break;
		case ETFClassID::CObjectTeleporter:
			if (!(Vars::Aim::AutoEngie::AutoUpgrade.Value & Vars::Aim::AutoEngie::AutoUpgradeEnum::Teleporter))
				return false;
			iMaxLevel = Vars::Aim::AutoEngie::AutoUpgradeTeleporterLVL.Value;
			break;
		default:
			break;
		}

		if (iUpgradeLevel < iMaxLevel)
			return true;
	}
	return false;
}

static inline std::vector<Target_t> GetTargets(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	std::vector<Target_t> vTargets;

	const Vec3 vLocalPos = F::Ticks.GetShootPos();
	const Vec3 vLocalAngles = I::EngineClient->GetViewAngles();

	if (Vars::Aim::General::Target.Value & Vars::Aim::General::TargetEnum::Players)
	{
		auto eGroup = !SDK::FriendlyFire() || Vars::Aim::General::Ignore.Value & Vars::Aim::General::IgnoreEnum::Team ? EntityEnum::PlayerEnemy : EntityEnum::PlayerAll;
		if (Vars::Aim::Melee::WhipTeam.Value &&
			!SDK::FriendlyFire() && SDK::AttribHookValue(0, "speed_buff_ally", pWeapon) > 0)
			eGroup = EntityEnum::PlayerAll;

		for (auto pEntity : H::Entities.GetGroup(eGroup))
		{
			if (F::AimGlobal.ShouldIgnore(pEntity, pLocal, pWeapon))
				continue;

			float flFOVTo; Vec3 vPos, vAngleTo;
			if (!F::AimGlobal.PlayerBoneInFOV(pEntity->As<CTFPlayer>(), vLocalPos, vLocalAngles, flFOVTo, vPos, vAngleTo))
				continue;

			float flDistTo = vLocalPos.DistToSqr(vPos);
			bool bTeam = pEntity->m_iTeamNum() == pLocal->m_iTeamNum();
			int iPriority = F::AimGlobal.GetPriority(pEntity->entindex());
			if (bTeam && !SDK::FriendlyFire())
				iPriority = 0;
			vTargets.emplace_back(pEntity, TargetEnum::Player, vPos, vAngleTo, flFOVTo, flDistTo, iPriority);
		}
	}

	{
		auto eGroup = EntityEnum::Invalid;
		if (Vars::Aim::General::Target.Value & Vars::Aim::General::TargetEnum::Building)
			eGroup = EntityEnum::BuildingEnemy;
		bool bWrench = pWeapon->GetWeaponID() == TF_WEAPON_WRENCH, bSapper = SDK::AttribHookValue(0, "set_dmg_apply_to_sapper", pWeapon);
		if ((Vars::Aim::AutoEngie::AutoUpgrade.Value || Vars::Aim::AutoEngie::AutoRepair.Value) && (bWrench || bSapper))
			eGroup = eGroup != EntityEnum::Invalid ? EntityEnum::BuildingAll : EntityEnum::BuildingTeam;
		for (auto pEntity : H::Entities.GetGroup(eGroup))
		{
			if (F::AimGlobal.ShouldIgnore(pEntity, pLocal, pWeapon))
				continue;

			bool bTeam = pEntity->m_iTeamNum() == pLocal->m_iTeamNum();
			if (bTeam && (bWrench && !AimFriendlyBuilding(pLocal, pEntity->As<CBaseObject>()) || bSapper && !pEntity->As<CBaseObject>()->m_bHasSapper()))
				continue;

			float flFOVTo; Vec3 vPos, vAngleTo;
			if (!F::AimGlobal.EntityCenterInFOV(pEntity, vLocalPos, vLocalAngles, flFOVTo, vPos, vAngleTo))
				continue;

			int iPriority = 0;
			if (bTeam)
			{
				int iOwner = pEntity->As<CBaseObject>()->m_hBuilder().GetEntryIndex();
				switch (Vars::Aim::Healing::HealPriority.Value)
				{
				case Vars::Aim::Healing::HealPriorityEnum::PrioritizeFriends:
					if (iOwner == I::EngineClient->GetLocalPlayer() || H::Entities.IsFriend(iOwner))
						iPriority = std::numeric_limits<int>::max();
					break;
				case Vars::Aim::Healing::HealPriorityEnum::PrioritizeParty:
					if (H::Entities.InParty(iOwner))
						iPriority = std::numeric_limits<int>::max();
					break;
				case Vars::Aim::Healing::HealPriorityEnum::PrioritizeTeam:
					iPriority = std::numeric_limits<int>::max();
				}
			}

			float flDistTo = vLocalPos.DistToSqr(vPos);
			vTargets.emplace_back(pEntity, pEntity->IsSentrygun() ? TargetEnum::Sentry : pEntity->IsDispenser() ? TargetEnum::Dispenser : TargetEnum::Teleporter, vPos, vAngleTo, flFOVTo, flDistTo, iPriority);
		}
	}

	if (Vars::Aim::General::Target.Value & Vars::Aim::General::TargetEnum::NPCs)
	{
		for (auto pEntity : H::Entities.GetGroup(EntityEnum::WorldNPC))
		{
			if (F::AimGlobal.ShouldIgnore(pEntity, pLocal, pWeapon))
				continue;

			float flFOVTo; Vec3 vPos, vAngleTo;
			if (!F::AimGlobal.EntityCenterInFOV(pEntity, vLocalPos, vLocalAngles, flFOVTo, vPos, vAngleTo))
				continue;

			float flDistTo = vLocalPos.DistToSqr(vPos);
			vTargets.emplace_back(pEntity, TargetEnum::NPC, vPos, vAngleTo, flFOVTo, flDistTo);
		}
	}

	return vTargets;
}

static inline Vec3 GetLastNetworkedOrigin(CBaseEntity* pEntity)
{
	if (pEntity->m_iv_vecOrigin().m_LastNetworkedValue)
		return *pEntity->m_iv_vecOrigin().m_LastNetworkedValue;
	return pEntity->m_vecOrigin();
}

std::vector<int> CAimMelee::GetTimeMods()
{
	std::vector<int> vTimeMods = {};
	switch (Vars::Aim::Melee::SwingValidateMode.Value)
	{
	case Vars::Aim::Melee::SwingValidateModeEnum::Both:
		if (m_iSimulatedTicks != m_iSwingTicks)
			vTimeMods.push_back(m_iSimulatedTicks);
		[[fallthrough]];
	case Vars::Aim::Melee::SwingValidateModeEnum::Swing:
		vTimeMods.push_back(m_iSwingTicks);
		break;
	case Vars::Aim::Melee::SwingValidateModeEnum::Simulated:
		vTimeMods.push_back(m_iSimulatedTicks);
		break;
	}
	return vTimeMods;
}

static inline int GetSwingTime(CTFWeaponBase* pWeapon, bool bVar = true)
{
	return pWeapon->GetWeaponID() == TF_WEAPON_KNIFE ? 0
		: bVar ? Vars::Aim::Melee::SwingTicks.Value
		: ceilf(pWeapon->GetSmackDelay() / TICK_INTERVAL);
}

void CAimMelee::UpdateInfo(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd, const std::vector<Target_t>& vTargets)
{
	m_mRecordMap.clear(); m_mPaths.clear();
	m_vEyePos = pLocal->GetShootPos();
	m_flRange = pWeapon->GetSwingRange();
	m_iSimulatedTicks = GetSwingTime(pWeapon), m_iSwingTicks = GetSwingTime(pWeapon, false);
	m_iShiftTicks = F::Ticks.GetTicks(pWeapon);
	m_bShouldSwing = m_iShiftTicks <= m_iSwingTicks || Vars::Ticks::StopMove.Value && pLocal->m_hGroundEntity();
	m_bSimulatedLocal = false;

	if ((!Vars::Aim::Melee::SwingPrediction.Value || !m_iSimulatedTicks) && !m_iShiftTicks || !G::CanPrimaryAttack || pWeapon->m_flSmackTime() > 0.f)
	{
		m_iSimulatedTicks = m_iSwingTicks = 0;
		return;
	}

	const bool bAccountPing = Vars::Aim::Melee::SwingAccountPing.Value;
	std::unordered_map<int, MoveStorage> mMoveStorage;
	std::unordered_map<int, int> mTargetTicks;

	F::MoveSim.Initialize(pLocal, mMoveStorage[pLocal->entindex()], false, !m_iShiftTicks, false);
	for (auto& tTarget : vTargets)
	{
		const bool bNetworked = bAccountPing && tTarget.m_pEntity->IsPlayer();
		const Vec3 vTargetOrigin = bNetworked ? GetLastNetworkedOrigin(tTarget.m_pEntity) : tTarget.m_pEntity->m_vecOrigin();
		const bool bPredict = !tTarget.m_pEntity->IsPlayer() || bAccountPing;
		F::MoveSim.Initialize(tTarget.m_pEntity, mMoveStorage[tTarget.m_pEntity->entindex()], false, true, bPredict, bNetworked ? &vTargetOrigin : nullptr);
	}

	auto fStepTarget = [&](const Target_t& tTarget)
	{
		const int iIndex = tTarget.m_pEntity->entindex();
		auto& tMoveStorage = mMoveStorage[iIndex];
		if (tMoveStorage.m_bFailed)
			return;

		F::MoveSim.RunTick(tMoveStorage);
		const int iTick = ++mTargetTicks[iIndex];
		if (Vars::Aim::Melee::SwingPredictLag.Value && !tMoveStorage.m_bPredictNetworked)
			return;

		Vec3 vOrigin = Vars::Aim::Melee::SwingPredictLag.Value ? tMoveStorage.m_vPredictedOrigin : tMoveStorage.m_MoveData.m_vecAbsOrigin;
		auto& tRecord = m_mRecordMap[iIndex].emplace_front(
			tTarget.m_pEntity->m_flSimulationTime() + TICKS_TO_TIME(iTick), vOrigin, tTarget.m_pEntity->m_vecMins(), tTarget.m_pEntity->m_vecMaxs()
		);
		tRecord.m_flModelScale = tTarget.m_pEntity->As<CBaseAnimating>()->m_flModelScale();
	};

	int iMax = std::max(m_iSimulatedTicks, m_iShiftTicks), iTicks = iMax; bool bSwung = false;
	Vec3 vLocalOrigin = mMoveStorage[pLocal->entindex()].m_MoveData.m_vecAbsOrigin;
	for (int i = 0; i < iTicks; i++)
	{
		{
			auto& tMoveStorage = mMoveStorage[pLocal->entindex()];
			if (!bSwung && (!m_iShiftTicks || Vars::Ticks::StopMove.Value && pLocal->m_hGroundEntity() || iMax - i <= m_iSwingTicks))
			{
				iTicks = std::min(i + m_iSwingTicks, iMax), bSwung = true;
				if (!m_iSwingTicks)
					break;

				if (pLocal->InCond(TF_COND_SHIELD_CHARGE))
				{
					pLocal->RemoveCond(TF_COND_SHIELD_CHARGE);
					tMoveStorage.m_MoveData.m_flMaxSpeed = tMoveStorage.m_MoveData.m_flClientMaxSpeed = SDK::MaxSpeed(pLocal);
					pLocal->m_flMaxspeed() = tMoveStorage.m_MoveData.m_flMaxSpeed;
				}
			}
			if (m_iShiftTicks && Vars::Ticks::StopMove.Value && pLocal->m_hGroundEntity())
				F::Ticks.StopMove(pLocal, pCmd->viewangles.y, tMoveStorage.m_MoveData.m_flForwardMove, tMoveStorage.m_MoveData.m_flSideMove, iMax - i - 1);

			F::MoveSim.RunTick(tMoveStorage);

			vLocalOrigin = tMoveStorage.m_MoveData.m_vecAbsOrigin;
			m_bSimulatedLocal = true;
		}

		if (i < m_iSimulatedTicks - m_iShiftTicks)
		{
			for (auto& tTarget : vTargets)
				fStepTarget(tTarget);
		}
	}

	if (bAccountPing)
	{
		const auto vTimeMods = GetTimeMods();
		const int iMaxExtra = TIME_TO_TICKS(0.2f);
		for (auto& tTarget : vTargets)
		{
			if (!tTarget.m_pEntity->IsPlayer())
				continue;

			const int iRewound = TIME_TO_TICKS(tTarget.m_pEntity->m_flSimulationTime()) + mTargetTicks[tTarget.m_pEntity->entindex()];
			int iExtra = 0;
			for (int iTimeMod : vTimeMods)
				iExtra = std::max(iExtra, F::Records.GetRewindTick(-TICKS_TO_TIME(iTimeMod)) - iRewound);

			for (int i = 0; i < std::min(iExtra, iMaxExtra); i++)
				fStepTarget(tTarget);
		}
	}
	m_vEyePos =vLocalOrigin + pLocal->m_vecViewOffset();
	m_flRange = pWeapon->GetSwingRange();

	if (Vars::Visuals::Prediction::SwingLines.Value && Vars::Visuals::Prediction::PlayerPath.Value)
	{
		for (auto& [iIndex, tMoveStorage] : mMoveStorage)
			m_mPaths[iIndex] = tMoveStorage.m_vPath;

		const bool bAlwaysDraw = !Vars::Aim::General::AutoShoot.Value || Vars::Debug::Info.Value;
		if (bAlwaysDraw)
		{
			G::LineStorage.clear();
			G::BoxStorage.clear();
			G::PathStorage.clear();

			for (auto& vPath : m_mPaths | std::views::values)
			{
				float flDuration = Vars::Visuals::Prediction::PlayerDrawDuration.Value;
				if (Vars::Colors::PlayerPathIgnoreZ.Value.a)
					G::PathStorage.emplace_back(vPath, !flDuration ? -int(vPath.size()) : I::GlobalVars->curtime + flDuration, Vars::Colors::PlayerPathIgnoreZ.Value, Vars::Visuals::Prediction::PlayerPath.Value);
				if (Vars::Colors::PlayerPath.Value.a)
					G::PathStorage.emplace_back(vPath, !flDuration ? -int(vPath.size()) : I::GlobalVars->curtime + flDuration, Vars::Colors::PlayerPath.Value, Vars::Visuals::Prediction::PlayerPath.Value, true);
			}
		}
	}
}

bool CAimMelee::CanBackstab(CBaseEntity* pTarget, CTFPlayer* pLocal, CTFWeaponBase* pWeapon, Vec3 vEyeAngles)
{
	if (!pTarget->IsPlayer() || pTarget->m_iTeamNum() == pLocal->m_iTeamNum())
		return false;

	auto pPlayer = pTarget->As<CTFPlayer>();
	if (SDK::AttribHookValue(0, "cannot_be_backstabbed", pPlayer))
		return false;

	if (Vars::Aim::Melee::IgnoreRazorback.Value)
	{
		CUtlVector<CBaseEntity*, CUtlMemoryMemAlloc<CBaseEntity*>> itemList;
		int iBackstabShield = SDK::AttribHookValue(0, "set_blockbackstab_once", pTarget, &itemList);
		if (iBackstabShield && itemList.Count())
		{
			CBaseEntity* pEntity = itemList.Element(0);
			if (pEntity && pEntity->ShouldDraw())
				return false;
		}
	}

	auto pGameRules = I::TFGameRules();
	if (pGameRules && pGameRules->m_bPowerupMode())
	{
		if (pLocal->InCond(TF_COND_GRAPPLED_TO_PLAYER) || pLocal->InCond(TF_COND_GRAPPLED_BY_PLAYER))
			return false;
		if (!pPlayer->m_hGroundEntity() && pPlayer->m_hGrapplingHookTarget() && pPlayer->GetAbsVelocity().LengthSqr() > 400.f * 400.f)
			return false;
	}

	if (pGameRules && pGameRules->m_bPlayingMannVsMachine() && pTarget->m_iTeamNum() == TF_TEAM_PVE_INVADERS)
	{
		if (pPlayer->InCond(TF_COND_MVM_BOT_STUN_RADIOWAVE) || (pPlayer->InCond(TF_COND_SAPPED) && !pPlayer->m_bIsMiniBoss()))
			return true;
	}

	auto pKnife = pWeapon ? pWeapon->As<CTFKnife>() : nullptr;
	if (!pKnife || !pKnife->m_bKnifeExists())
		return false;

	Vec3 vEyePos = m_vEyePos;
	if (auto pCmd = G::CurrentUserCmd;
		!m_bSimulatedLocal && pCmd->viewangles != vEyeAngles && G::CanPrimaryAttack)
	{
		CUserCmd tOldCmd = *pCmd;
		Vec3 vOldAngles = I::EngineClient->GetViewAngles();
		int iOldAttacking = G::Attacking;
		bool bOldSilent = G::PSilentAngles;
		F::EnginePrediction.End(pLocal, pCmd);

		G::Attacking = true;
		Aim(pCmd, vEyeAngles, Vars::Aim::General::AimTypeEnum::Plain);
		F::Ticks.Start(pLocal, pCmd);
		vEyeAngles = pCmd->viewangles;
		vEyePos = pLocal->GetShootPos();
		F::EnginePrediction.End(pLocal, pCmd);

		*pCmd = tOldCmd;
		I::EngineClient->SetViewAngles(vOldAngles);
		G::Attacking = iOldAttacking;
		G::PSilentAngles = bOldSilent;
		F::Ticks.Start(pLocal, pCmd);
	}

	const Vec3 vLocalCenter = vEyePos - pLocal->m_vecViewOffset() + (pLocal->m_vecMins() + pLocal->m_vecMaxs()) / 2;
	const Vec3 vTargetCenter = pTarget->GetAbsOrigin() + (pTarget->m_vecMins() + pTarget->m_vecMaxs()) / 2;
	Vec3 vToTarget = (vTargetCenter - vLocalCenter).To2D();
	if (!std::isfinite(vToTarget.Normalize2D()) || vToTarget.IsZero())
		return false;

	auto fTestDots = [&](Vec3 vTargetAngles)
	{
		Vec3 vOwnerForward; Math::AngleVectors(vEyeAngles, &vOwnerForward);
		vOwnerForward.Normalize2D();

		Vec3 vTargetForward; Math::AngleVectors(vTargetAngles, &vTargetForward);
		vTargetForward.Normalize2D();

		const float flPosVsTargetViewDot = vToTarget.Dot(vTargetForward);
		const float flPosVsOwnerViewDot = vToTarget.Dot(vOwnerForward);
		const float flViewAnglesDot = vTargetForward.Dot(vOwnerForward);

		return flPosVsTargetViewDot > 0.f && flPosVsOwnerViewDot > 0.5f && flViewAnglesDot > -0.3f;
	};

	Vec3 vTargetAngles = { 0.f, H::Entities.GetEyeAngles(pTarget->entindex()).y, 0.f };
	if (!(Vars::Aim::Melee::StabFlags.Value & Vars::Aim::Melee::StabFlagsEnum::AccountPing))
	{
		if (!fTestDots(vTargetAngles))
			return false;
	}
	else
	{
		if (Vars::Aim::Melee::StabFlags.Value & Vars::Aim::Melee::StabFlagsEnum::DoubleTest && !fTestDots(vTargetAngles))
			return false;

		vTargetAngles.y += H::Entities.GetDeltaAngles(pTarget->entindex()).y;
		if (!fTestDots(vTargetAngles))
			return false;
	}

	return true;
}

int CAimMelee::CanHit(Target_t& tTarget, CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	PERF_SCOPE("Melee.CanHit");
	if (Vars::Aim::General::Ignore.Value & Vars::Aim::General::IgnoreEnum::Unsimulated && H::Entities.GetChoke(tTarget.m_pEntity->entindex()) > Vars::Aim::General::TickTolerance.Value)
		return false;

	float flRange = SDK::AttribHookValue(m_flRange, "melee_range_multiplier", pWeapon);
	float flHull = SDK::AttribHookValue(18, "melee_bounds_multiplier", pWeapon);
	if (pLocal->m_flModelScale() > 1.0f)
	{
		flRange *= pLocal->m_flModelScale();
		flHull *= pLocal->m_flModelScale();
	}
	if (pWeapon->GetWeaponID() == TF_WEAPON_WRENCH && tTarget.m_pEntity->m_iTeamNum() == pLocal->m_iTeamNum())
	{
		flRange = 70;
		flHull = 18;
	}
	Vec3 vSwingMins = { -flHull, -flHull, -flHull };
	Vec3 vSwingMaxs = { flHull, flHull, flHull };
	auto& vSimRecords = m_mRecordMap[tTarget.m_pEntity->entindex()];

	static thread_local std::vector<TickRecord*> vRawRecords = {};
	static thread_local std::vector<TickRecord*> vRecords = {};
	vRawRecords.clear();
	vRecords.clear();
	if (F::Records.GetRecords(tTarget.m_pEntity, vRawRecords))
	{
		const auto vTimeMods = GetTimeMods();

		for (auto& tRecord : vSimRecords)
			vRawRecords.push_back(&tRecord);
		for (auto iTimeMod : vTimeMods)
		{
			F::Records.GetValidRecords(vRawRecords, vRecords, pLocal, true, -TICKS_TO_TIME(iTimeMod));
			vRawRecords.swap(vRecords);
		}
		vRecords.swap(vRawRecords);
		if (vRecords.empty())
			return false;
	}
	else
	{
		F::Records.m_tRecord.m_flSimTime = tTarget.m_pEntity->m_flSimulationTime();
		F::Records.m_tRecord.m_vOrigin = tTarget.m_pEntity->m_vecOrigin();
		F::Records.m_tRecord.m_vMins = tTarget.m_pEntity->m_vecMins();
		F::Records.m_tRecord.m_vMaxs = tTarget.m_pEntity->m_vecMaxs();
		F::Records.m_tRecord.m_bOnShot = false;
		F::Records.m_tRecord.m_bInvalid = false;
		F::Records.m_tRecord.m_flModelScale = tTarget.m_pEntity->As<CBaseAnimating>()->m_flModelScale();
		F::Records.m_tRecord.m_pRenderBones.reset();
		if (tTarget.m_pEntity->IsPlayer())
		{
			F::Records.SetSettingUpBones(true);
			const bool bSetup = tTarget.m_pEntity->As<CBaseAnimating>()->SetupAimBones(F::Records.m_tRecord.m_aBones, MAXSTUDIOBONES, BONE_USED_BY_HITBOX, tTarget.m_pEntity->m_flSimulationTime());
			F::Records.SetSettingUpBones(false);
			if (!bSetup)
				return false;
		}

		vRecords.push_back(&F::Records.m_tRecord);
	}

	CGameTrace trace = {};
	CTraceFilterHitscan filter(pLocal);
	const bool bBackstab = Vars::Aim::Melee::AutoStab.Value && pWeapon->GetWeaponID() == TF_WEAPON_KNIFE;
	for (auto pRecord : vRecords)
	{
		const Vec3 vBoxMins = pRecord->m_vOrigin + pRecord->m_vMins, vBoxMaxs = pRecord->m_vOrigin + pRecord->m_vMaxs;
		Vec3 vPoints[2] = { m_vEyePos.Clamp(vBoxMins, vBoxMaxs), {} };
		int iPoints = 1;
		if (bBackstab)
			vPoints[0].x = pRecord->m_vOrigin.x, vPoints[0].y = pRecord->m_vOrigin.y;
		else
		{
			const Vec3 vEpsilon = { 0.03125f, 0.03125f, 0.03125f };
			vPoints[1] = m_vEyePos.Clamp(vBoxMins - vSwingMaxs + vEpsilon, vBoxMaxs - vSwingMins - vEpsilon);
			if (vPoints[1] != vPoints[0])
				iPoints = 2;
		}

		Vec3 vRestoreOrigin = tTarget.m_pEntity->GetAbsOrigin();
		Vec3 vRestoreMins = tTarget.m_pEntity->m_vecMins();
		Vec3 vRestoreMaxs = tTarget.m_pEntity->m_vecMaxs();

		tTarget.m_pEntity->SetAbsOrigin(pRecord->m_vOrigin);
		tTarget.m_pEntity->m_vecMins() = pRecord->m_vMins + PLAYER_ORIGIN_COMPRESSION;
		tTarget.m_pEntity->m_vecMaxs() = pRecord->m_vMaxs - PLAYER_ORIGIN_COMPRESSION;

		bool bReturn = false, bAimable = false;
		Vec3 vForward, vTraceEnd;
		for (int i = 0; i < iPoints && !bReturn; i++)
		{
			tTarget.m_vPos = vPoints[i];
			Aim(G::CurrentUserCmd->viewangles, Math::CalcAngle(m_vEyePos, tTarget.m_vPos), tTarget.m_vAngleTo);
			if (!F::AimGlobal.ShouldAimAtAngle(tTarget.m_vAngleTo))
				continue;
			bAimable = true;

			Math::AngleVectors(tTarget.m_vAngleTo, &vForward);
			vTraceEnd = m_vEyePos + vForward * flRange;

			SDK::TraceHull(m_vEyePos, vTraceEnd, {}, {}, MASK_SOLID, &filter, &trace);
			bReturn = trace.m_pEnt == tTarget.m_pEntity;
			if (!bReturn)
			{
				SDK::TraceHull(m_vEyePos, vTraceEnd, vSwingMins, vSwingMaxs, MASK_SOLID, &filter, &trace);
				bReturn = trace.m_pEnt == tTarget.m_pEntity;
			}

			if (bReturn && bBackstab)
				bReturn = CanBackstab(tTarget.m_pEntity, pLocal, pWeapon, tTarget.m_vAngleTo);
		}

		tTarget.m_pEntity->SetAbsOrigin(vRestoreOrigin);
		tTarget.m_pEntity->m_vecMins() = vRestoreMins;
		tTarget.m_pEntity->m_vecMaxs() = vRestoreMaxs;

		if (!bAimable)
			continue;

		if (bReturn)
		{
			tTarget.m_pRecord = pRecord;
			tTarget.m_bRecords = tTarget.m_iTargetType == TargetEnum::Player;

			return true;
		}
		else switch (Vars::Aim::General::AimType.Value)
		{
		case Vars::Aim::General::AimTypeEnum::Smooth:
		case Vars::Aim::General::AimTypeEnum::SmoothVelocity:
		case Vars::Aim::General::AimTypeEnum::Assistive:
		case Vars::Aim::General::AimTypeEnum::Natural:
		{
			tTarget.m_vPos = vPoints[0];
			auto vAngle = Math::CalcAngle(m_vEyePos, tTarget.m_vPos);
			Aim(G::CurrentUserCmd->viewangles, vAngle, tTarget.m_vAngleTo);

			Math::AngleVectors(vAngle, &vForward);
			vTraceEnd = m_vEyePos + vForward * flRange;

			SDK::TraceHull(m_vEyePos, vTraceEnd, vSwingMins, vSwingMaxs, MASK_SOLID, &filter, &trace);
			if (trace.m_pEnt == tTarget.m_pEntity)
				return 2;
		}
		}
	}

	return false;
}

bool CAimMelee::Aim(const Vec3& vCurAngle, const Vec3& vToAngle, Vec3& vOut, int iMethod)
{
	return F::AimGlobal.CalculateAimAngle(vCurAngle, vToAngle, vOut, iMethod,
		iMethod != Vars::Aim::General::AimTypeEnum::Silent || F::ACcompat.Active());
}

void CAimMelee::Aim(CUserCmd* pCmd, Vec3& vAngles, int iMethod)
{
	bool bUnsure = F::Ticks.IsTimingUnsure();
	switch (iMethod)
	{
	case Vars::Aim::General::AimTypeEnum::Plain:
		if (G::Attacking != 1 && !bUnsure)
			break;
		[[fallthrough]];
	case Vars::Aim::General::AimTypeEnum::Smooth:
	case Vars::Aim::General::AimTypeEnum::SmoothVelocity:
	case Vars::Aim::General::AimTypeEnum::Assistive:
		pCmd->viewangles = vAngles;
		I::EngineClient->SetViewAngles(vAngles);
		break;
	case Vars::Aim::General::AimTypeEnum::Silent:
		if (G::Attacking == 1 || bUnsure)
		{
			SDK::FixMovement(pCmd, vAngles);
			pCmd->viewangles = vAngles;
			G::PSilentAngles = true;
		}
		break;
	case Vars::Aim::General::AimTypeEnum::Natural:
	{
		auto pLocal = H::Entities.GetLocal();
		if (pLocal && G::AimTarget.m_iEntIndex)
		{
			F::BotUtils.AimNatural(pLocal, pCmd, G::AimTarget.m_iEntIndex, vAngles);
			vAngles = pCmd->viewangles;
			if (G::AimSteering)
				return;
			Vec3 vOldView = I::EngineClient->GetViewAngles();
			Vec3 vDelta = vAngles.DeltaAngle(vOldView);
			if (std::fabs(vDelta.x) > 0.01f || std::fabs(vDelta.y) > 0.01f || std::fabs(vDelta.z) > 0.01f)
				G::AimSteering = true;
		}
		break;
	}
	case Vars::Aim::General::AimTypeEnum::Locking:
		SDK::FixMovement(pCmd, vAngles);
		pCmd->viewangles = vAngles;
		G::SilentAngles = true;
	}
}

static inline void DrawVisuals(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd, Target_t& tTarget, std::unordered_map<int, std::vector<Vec3>>& mPaths)
{
	G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount };
	G::AimPoint = { tTarget.m_vPos, I::GlobalVars->tickcount };

	bool bPath = Vars::Visuals::Prediction::SwingLines.Value && Vars::Visuals::Prediction::PlayerPath.Value;

	bool bBoxes = Vars::Visuals::Hitbox::BonesEnabled.Value & Vars::Visuals::Hitbox::BonesEnabledEnum::OnShot;
	bool bRealPath = Vars::Visuals::Prediction::RealPath.Value;
	if (bPath   || bBoxes || bRealPath)
	{
		if (pCmd->buttons & IN_ATTACK && G::CanPrimaryAttack && pWeapon->m_flSmackTime() < 0.f)
		{
			G::LineStorage.clear();
			G::BoxStorage.clear();
			G::PathStorage.clear();

			if (bPath)
			{
				float flDuration = Vars::Visuals::Prediction::PlayerDrawDuration.Value;
				if (Vars::Colors::PlayerPathIgnoreZ.Value.a)
				{
					G::PathStorage.emplace_back(mPaths[pLocal->entindex()], !flDuration ? -int(mPaths[pLocal->entindex()].size()) : I::GlobalVars->curtime + flDuration, Vars::Colors::PlayerPathIgnoreZ.Value, Vars::Visuals::Prediction::PlayerPath.Value);
					G::PathStorage.emplace_back(mPaths[tTarget.m_pEntity->entindex()], !flDuration ? -int(mPaths[tTarget.m_pEntity->entindex()].size()) : I::GlobalVars->curtime + flDuration, Vars::Colors::PlayerPathIgnoreZ.Value, Vars::Visuals::Prediction::PlayerPath.Value);
				}
				if (Vars::Colors::PlayerPath.Value.a)
				{
					G::PathStorage.emplace_back(mPaths[pLocal->entindex()], !flDuration ? -int(mPaths[pLocal->entindex()].size()) : I::GlobalVars->curtime + flDuration, Vars::Colors::PlayerPath.Value, Vars::Visuals::Prediction::PlayerPath.Value, true);
					G::PathStorage.emplace_back(mPaths[tTarget.m_pEntity->entindex()], !flDuration ? -int(mPaths[tTarget.m_pEntity->entindex()].size()) : I::GlobalVars->curtime + flDuration, Vars::Colors::PlayerPath.Value, Vars::Visuals::Prediction::PlayerPath.Value, true);
				}
			}
			if (int iSwingTime = GetSwingTime(pWeapon, false); bRealPath && iSwingTime)
			{
				F::Aim.Store(pLocal, iSwingTime);
				F::Aim.Store(tTarget.m_pEntity, iSwingTime);
			}
		}
		if (G::Attacking == 1)
		{

			if (bBoxes)
			{
				auto vBoxes = F::Visuals.GetHitboxes(tTarget.m_pRecord->m_aBones, tTarget.m_pEntity->As<CBaseAnimating>());
				G::BoxStorage.insert(G::BoxStorage.end(), vBoxes.begin(), vBoxes.end());

			}
		}
	}
}

void CAimMelee::RecordsToCrosshair(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	const Vec3 vShootPos = F::Ticks.GetShootPos();
	Vec3 vForward;
	Math::AngleVectors(pCmd->viewangles, &vForward);

	float flRange = SDK::AttribHookValue(pWeapon->GetSwingRange(), "melee_range_multiplier", pWeapon);
	if (pLocal->m_flModelScale() > 1.f)
		flRange *= pLocal->m_flModelScale();

	CrosshairRecord_t tBest = {};
	static thread_local std::vector<TickRecord*> vRecords;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
	{
		const auto pPlayer = pEntity->As<CTFPlayer>();
		if (!pPlayer->IsAlive()
			|| pPlayer->IsAGhost()
			|| pPlayer->IsInvulnerable())
			continue;

		F::Records.GetValidRecords(pEntity, vRecords);
		if (vRecords.empty())
			continue;

		const CrosshairRecord_t tRecord = F::AimGlobal.GetCrosshairRecord(pLocal, pEntity, vShootPos, vForward, flRange, vRecords);
		if (tRecord.m_flSimTime != -1.f && tRecord.m_flDist < tBest.m_flDist)
			tBest = tRecord;
	}

	if (tBest.m_flSimTime == -1.f)
		return;

	pCmd->tick_count = TIME_TO_TICKS(tBest.m_flSimTime) + TIME_TO_TICKS(F::Records.GetAddedInterp());
}

void CAimMelee::Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	static int iStaticAimType = Vars::Aim::General::AimType.Value;
	const int iLastAimType = iStaticAimType;
	const int iRealAimType = Vars::Aim::General::AimType.Value;

	if (pWeapon->m_flSmackTime() > 0.f && !iRealAimType && iLastAimType)
		Vars::Aim::General::AimType.Value = iLastAimType;
	iStaticAimType = Vars::Aim::General::AimType.Value;

	if (F::AimGlobal.ShouldHoldAttack(pWeapon))
		pCmd->buttons |= IN_ATTACK;
	if (!Vars::Aim::General::AimType.Value
		|| !F::AimGlobal.ShouldAim() && pWeapon->m_flSmackTime() < 0.f)
		return;

	m_mRecordMap.clear(); m_mPaths.clear();
	m_iShiftTicks = F::Ticks.GetTicks(pWeapon);

	if (RunSapper(pLocal, pWeapon, pCmd))
		return;

	std::vector<Target_t> vTargets;
	{ PERF_SCOPE("Melee.ManageTargets"); vTargets = F::AimGlobal.ManageTargets(GetTargets, pLocal, pWeapon, Vars::Aim::General::TargetSelectionMelee.Value); }
	if (vTargets.empty())
		return;

	UpdateInfo(pLocal, pWeapon, pCmd, vTargets);
	for (auto& tTarget : vTargets)
	{
		const auto iResult = CanHit(tTarget, pLocal, pWeapon);
		if (!iResult) continue;
		if (iResult == 2)
		{
			G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount, 0 };
			G::AimPoint = { tTarget.m_vPos, I::GlobalVars->tickcount };
			Aim(pCmd, tTarget.m_vAngleTo);
			break;
		}

		if (Vars::Aim::General::AimType.Value == Vars::Aim::General::AimTypeEnum::Natural)
		{
			G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount, 0 };
			G::AimPoint = { tTarget.m_vPos, I::GlobalVars->tickcount };
			Aim(pCmd, tTarget.m_vAngleTo);
		}

		if (Vars::Aim::General::AutoShoot.Value && pWeapon->m_flSmackTime() < 0.f)
		{
			if (m_bShouldSwing && (Vars::Aim::General::AimType.Value != Vars::Aim::General::AimTypeEnum::Natural
				|| F::BotUtils.IsNaturalAimReady(tTarget.m_pEntity->entindex())))
				pCmd->buttons |= IN_ATTACK;
			if (m_iShiftTicks)
				F::Ticks.m_bShiftAttack = true;
		}

		if (Vars::Aim::General::AimType.Value == Vars::Aim::General::AimTypeEnum::Natural
			&& pWeapon->m_flSmackTime() < 0.f && G::CanPrimaryAttack && pCmd->buttons & IN_ATTACK)
			F::BotUtils.LockNaturalAim(tTarget.m_pEntity->entindex(), std::max(int(TIME_TO_TICKS(pWeapon->GetSmackDelay())), 1));

		if (G::Attacking = SDK::IsAttacking(pLocal, pWeapon, pCmd, true))
			F::Aim.m_eRanType = EWeaponType::MELEE;
		if (G::Attacking == 1)
		{
			if (tTarget.m_bRecords)
				pCmd->tick_count = TIME_TO_TICKS(tTarget.m_pRecord->m_flSimTime) + TIME_TO_TICKS(F::Records.GetAddedInterp());

		}
		else
		{
			m_vEyePos = pLocal->GetShootPos();
			Aim(G::CurrentUserCmd->viewangles, Math::CalcAngle(m_vEyePos, tTarget.m_vPos), tTarget.m_vAngleTo);
		}
		DrawVisuals(pLocal, pWeapon, pCmd, tTarget, m_mPaths);

		Aim(pCmd, tTarget.m_vAngleTo);
		break;
	}
}

static inline int GetAttachment(CBaseObject* pBuilding, int i)
{
	int iAttachment = pBuilding->GetBuildPointAttachmentIndex(i);
	if (pBuilding->IsSentrygun() && pBuilding->m_iUpgradeLevel() > 1)
		iAttachment = 3;
	return iAttachment;
}

bool CAimMelee::FindNearestBuildPoint(CBaseObject* pBuilding, CTFPlayer* pLocal, Vec3& vPoint)
{
	bool bFoundPoint = false;

	m_vEyePos = pLocal->GetShootPos();
	static auto tf_obj_max_attach_dist = H::ConVars.FindVar("tf_obj_max_attach_dist");
	float flNearestPoint = tf_obj_max_attach_dist->GetFloat();

	for (int i = 0; i < pBuilding->GetNumBuildPoints(); i++)
	{
		Vector vOrigin;
		if (pBuilding->GetAttachment(GetAttachment(pBuilding, i), vOrigin))
		{
			if (!SDK::VisPos(pLocal, pBuilding, m_vEyePos, vOrigin))
				continue;

			float flDist = (vOrigin - pLocal->m_vecOrigin()).Length();
			if (flDist < flNearestPoint)
			{
				flNearestPoint = flDist;
				vPoint = vOrigin;
				bFoundPoint = true;
			}
		}
	}

	return bFoundPoint;
}

bool CAimMelee::RunSapper(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	PERF_SCOPE("Melee.RunSapper");
	if (pWeapon->GetWeaponID() != TF_WEAPON_BUILDER || SDK::AttribHookValue(0, "set_dmg_apply_to_sapper", pWeapon) <= 0)
		return false;

	const Vec3 vLocalPos = F::Ticks.GetShootPos();
	const Vec3 vLocalAngles = I::EngineClient->GetViewAngles();

	std::vector<Target_t> vTargets;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::BuildingEnemy))
	{
		if (F::AimGlobal.ShouldIgnore(pEntity, pLocal, pWeapon))
			continue;

		auto pBuilding = pEntity->As<CBaseObject>();
		if (pBuilding->m_bHasSapper() || !pBuilding->IsInValidTeam())
			continue;

		Vec3 vPoint;
		if (!FindNearestBuildPoint(pBuilding, pLocal, vPoint))
			continue;

		Vec3 vAngleTo = Math::CalcAngle(vLocalPos, vPoint);
		const float flFOVTo = Math::CalcFov(vLocalAngles, vAngleTo);
		const float flDistTo = vLocalPos.DistToSqr(vPoint);
		if (!F::AimGlobal.InAimFOV(flFOVTo))
			continue;

		vTargets.emplace_back(pBuilding, TargetEnum::Unknown, vPoint, vAngleTo, flFOVTo, flDistTo);
	}
	F::AimGlobal.SortTargetsPre(vTargets, Vars::Aim::General::TargetSelectionMeleeEnum::Distance);
	if (vTargets.empty())
		return true;

	auto& tTarget = vTargets.front();

	bool bShouldAim = true;
	if (Vars::Aim::General::AutoShoot.Value)
		pCmd->buttons |= IN_ATTACK;
	else
		bShouldAim = pCmd->buttons & IN_ATTACK;
	if (Vars::Aim::General::AimType.Value == Vars::Aim::General::AimTypeEnum::Silent)
		bShouldAim &= !I::ClientState->chokedcommands && F::Ticks.CanChoke(true);

	if (bShouldAim)
	{
		G::AimTarget = { tTarget.m_pEntity->entindex(), I::GlobalVars->tickcount };
		G::AimPoint = { tTarget.m_vPos, I::GlobalVars->tickcount };

		G::Attacking = true;

		Aim(pCmd->viewangles, Math::CalcAngle(m_vEyePos, tTarget.m_vPos), tTarget.m_vAngleTo);
		tTarget.m_vAngleTo.x = pCmd->viewangles.x;
		Aim(pCmd, tTarget.m_vAngleTo);
	}

	return true;
}
