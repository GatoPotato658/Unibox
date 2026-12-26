#include "BotUtils.h"
#include "WorldTracker.h"
#include "WeaponSelect.h"
#include "NavEngine.h"
#include "Objectives.h"
#include "../Players/PlayerUtils.h"
#include "../Misc/Misc.h"
#include "../Aimbot/Aimbot.h"
#include "../Aimbot/AutoHeal/AutoHeal.h"
#include "../Aimbot/AutoRocketJump/AutoRocketJump.h"
#include "../Aimbot/AimbotGlobal/AimbotGlobal.h"
#include "../Misc/NamedPipe/NamedPipe.h"
#include "../Ticks/Ticks.h"
#include "../Simulation/ProjectileSimulation/ProjectileSimulation.h"
#include "../Simulation/MovementSimulation/MovementSimulation.h"

static bool IsTargetBehindLocal(CTFPlayer* pLocal, CTFPlayer* pTarget)
{
	if (!pLocal || !pTarget) return false;
	Vec3 vForward{};
	Math::AngleVectors(pTarget->GetEyeAngles(), &vForward);
	Vec3 vToLocal = pLocal->GetAbsOrigin() - pTarget->GetAbsOrigin();
	vToLocal.z = 0.f;
	vForward.z = 0.f;
	if (vToLocal.Normalize() <= 0.01f || vForward.Normalize() <= 0.01f) return false;
	return vForward.Dot(vToLocal) < -0.5f;
}

static WeaponSelect::Context_t BuildWeaponContext(CTFPlayer* pLocal, const ClosestEnemy_t& tClosestEnemy, int iCurrentSlot, bool bHasMedigunTargets)
{
	WeaponSelect::Context_t tCtx;
	tCtx.m_iClass = pLocal->m_iClass();
	tCtx.m_iCurrentSlot = iCurrentSlot;

	for (int iSlot = SLOT_PRIMARY; iSlot <= SLOT_MELEE; iSlot++)
	{
		auto& tSlot = tCtx.m_aSlots[iSlot];
		tSlot.m_bPresent = G::HasWeaponForSlot[iSlot];
		tSlot.m_iWeaponID = G::SavedWepIds[iSlot];
		tSlot.m_iDefIndex = G::SavedDefIndexes[iSlot];
		if (iSlot == SLOT_MELEE)
			continue;

		const auto& tAmmo = G::AmmoInSlot[iSlot];
		tSlot.m_bUsesAmmo = tAmmo.m_bUsesAmmo;
		tSlot.m_iClip = tAmmo.m_iClip;
		tSlot.m_iMaxClip = tAmmo.m_iMaxClip;
		tSlot.m_iReserve = tAmmo.m_iReserve;
	}

	tCtx.m_bMeleeOnly = pLocal->InCond(TF_COND_MELEE_ONLY);
	tCtx.m_bMeleeLocked = pLocal->InCond(TF_COND_CANNOT_SWITCH_FROM_MELEE);
	tCtx.m_bSpinning = pLocal->InCond(TF_COND_AIMING);
	tCtx.m_bStealthed = pLocal->InCond(TF_COND_STEALTHED);

	auto pEnemy = tClosestEnemy.m_pPlayer;
	if (pEnemy)
	{
		tCtx.m_bHasEnemy = true;
		tCtx.m_flDist = tClosestEnemy.m_flDist;
		tCtx.m_flDistZ = tClosestEnemy.m_flDistZ;
		tCtx.m_iEnemyHealth = pEnemy->m_iHealth();
		tCtx.m_bPunchTarget = G::SavedDefIndexes[SLOT_MELEE] == Heavy_t_TheHolidayPunch && !pEnemy->IsTaunting() && pEnemy->IsInvulnerable();

		auto pEnemyWeaponEntity = pEnemy->m_hActiveWeapon().Get();
		auto pEnemyWeapon = pEnemyWeaponEntity ? pEnemyWeaponEntity->As<CTFWeaponBase>() : nullptr;
		tCtx.m_bEnemyAirblasts = pEnemyWeapon && pEnemyWeapon->GetWeaponID() == TF_WEAPON_FLAMETHROWER && pEnemyWeapon->m_iItemDefinitionIndex() != Pyro_m_ThePhlogistinator;
	}

	if (tCtx.m_iClass == TF_CLASS_MEDIC)
	{
		auto pMedigun = pLocal->GetWeaponInSlot(SLOT_SECONDARY);
		tCtx.m_bMedigunActive = pMedigun && pMedigun->GetWeaponID() == TF_WEAPON_MEDIGUN
			&& (pMedigun->As<CWeaponMedigun>()->m_hHealingTarget().Get() || bHasMedigunTargets);
	}
	else if (tCtx.m_iClass == TF_CLASS_SPY && pEnemy)
	{
		auto pKnife = pLocal->GetWeaponInSlot(SLOT_MELEE);
		tCtx.m_bBackstabReady = NavRuntime::IsBackstabReady(pKnife);
		tCtx.m_bKnifeLethal = pKnife && pEnemy->m_iHealth() <= pKnife->GetDamage(false);
		tCtx.m_bBehindTarget = IsTargetBehindLocal(pLocal, pEnemy);
	}

	return tCtx;
}

bool CBotUtils::HasMedigunTargets(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	if (!pLocal || !pWeapon || !Vars::Aimbot::Healing::AutoHeal.Value)
		return false;

	Vec3 vShootPos = F::Ticks.GetShootPos();
	float flRange = pWeapon->GetRange();
	int iLocalIdx = pLocal->entindex();
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerTeam))
	{
		if (pEntity->entindex() == iLocalIdx || pEntity->IsDormant() || vShootPos.DistTo(pEntity->GetCenter()) > flRange)
			continue;

		if (pEntity->As<CTFPlayer>()->InCond(TF_COND_STEALTHED) ||
			(Vars::Aimbot::Healing::HealPriority.Value == Vars::Aimbot::Healing::HealPriorityEnum::FriendsOnly &&
			!H::Entities.IsFriend(pEntity->entindex()) && !H::Entities.InParty(pEntity->entindex())))
			continue;

		return true;
	}
	return false;
}

bool CBotUtils::ShouldAssist(CTFPlayer* pLocal, int iEntIdx)
{
	if (!pLocal)
		return false;

	auto pEntity = I::ClientEntityList->GetClientEntity(iEntIdx);
	if (!pEntity || pEntity->As<CBaseEntity>()->m_iTeamNum() != pLocal->m_iTeamNum())
		return false;

	if (!(Vars::Misc::Movement::NavBot::Preferences.Value & Vars::Misc::Movement::NavBot::PreferencesEnum::HelpFriendlyCaptureObjectives))
		return true;

	if (F::PlayerUtils.IsIgnored(iEntIdx)
		|| H::Entities.InParty(iEntIdx)
		|| H::Entities.IsFriend(iEntIdx))
		return true;

	return false;
}

ShouldTargetEnum::ShouldTargetEnum CBotUtils::ShouldTarget(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, int iEntIdx)
{
	if (!pLocal)
		return ShouldTargetEnum::Invalid;

	auto pClientEntity = I::ClientEntityList->GetClientEntity(iEntIdx);
	auto pEntity = pClientEntity ? pClientEntity->As<CBaseEntity>() : nullptr;
	if (!pEntity || !pEntity->IsPlayer())
		return ShouldTargetEnum::Invalid;

	if (!GetDormantOrigin(iEntIdx))
		return ShouldTargetEnum::DontTarget;

	auto pPlayer = pEntity->As<CTFPlayer>();
	if (!pPlayer->IsAlive() || pPlayer == pLocal)
		return ShouldTargetEnum::Invalid;

#ifdef TEXTMODE
	if (auto pResource = H::Entities.GetResource(); pResource && F::NamedPipe.IsLocalBot(pResource->m_iAccountID(iEntIdx)))
		return ShouldTargetEnum::DontTarget;
#endif

	if (F::PlayerUtils.IsIgnored(iEntIdx))
		return ShouldTargetEnum::DontTarget;

	if (Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Friends && H::Entities.IsFriend(iEntIdx)
		|| Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Party && H::Entities.InParty(iEntIdx)
		|| Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Invulnerable && pPlayer->IsInvulnerable() && G::SavedDefIndexes[SLOT_MELEE] != Heavy_t_TheHolidayPunch
		|| Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Invisible && pPlayer->IsInvisible(Vars::Aimbot::General::IgnoreInvisible.Value / 100.f)
		|| Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::DeadRinger && pPlayer->m_bFeignDeathReady()
		|| Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Taunting && pPlayer->IsTaunting()
		|| Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Disguised && pPlayer->InCond(TF_COND_DISGUISED))
		return ShouldTargetEnum::DontTarget;

	if (pPlayer->m_iTeamNum() == pLocal->m_iTeamNum())
		return ShouldTargetEnum::DontTarget;

	if (F::AimbotGlobal.IsSpared(pPlayer, pLocal))
		return ShouldTargetEnum::DontTarget;

	if (Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Vaccinator && SDK::IsResistedByVaccinatorUber(pPlayer, pWeapon))
		return ShouldTargetEnum::DontTarget;

	return ShouldTargetEnum::Target;
}

ShouldTargetEnum::ShouldTargetEnum CBotUtils::ShouldTargetBuilding(CTFPlayer* pLocal, int iEntIdx)
{
	if (!pLocal || iEntIdx <= 0)
		return ShouldTargetEnum::DontTarget;

	auto pClientEntity = I::ClientEntityList->GetClientEntity(iEntIdx);
	auto pEntity = pClientEntity ? pClientEntity->As<CBaseEntity>() : nullptr;
	if (!pEntity)
		return ShouldTargetEnum::Invalid;

	if (!pEntity->IsBuilding() || !GetDormantOrigin(iEntIdx))
		return ShouldTargetEnum::DontTarget;

	auto pBuilding = pEntity->As<CBaseObject>();
	if (!(Vars::Aimbot::General::Target.Value & Vars::Aimbot::General::TargetEnum::Sentry) && pBuilding->IsSentrygun()
		|| !(Vars::Aimbot::General::Target.Value & Vars::Aimbot::General::TargetEnum::Dispenser) && pBuilding->IsDispenser()
		|| !(Vars::Aimbot::General::Target.Value & Vars::Aimbot::General::TargetEnum::Teleporter) && pBuilding->IsTeleporter())
		return ShouldTargetEnum::DontTarget;

	if (pLocal->m_iTeamNum() == pBuilding->m_iTeamNum())
		return ShouldTargetEnum::DontTarget;

	auto pOwner = pBuilding->m_hBuilder().Get();
	if (pOwner)
	{
		if (F::PlayerUtils.IsIgnored(pOwner->entindex()))
			return ShouldTargetEnum::DontTarget;

		if (Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Friends && H::Entities.IsFriend(pOwner->entindex())
			|| Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Party && H::Entities.InParty(pOwner->entindex()))
			return ShouldTargetEnum::DontTarget;
	}

	return ShouldTargetEnum::Target;
}

bool CBotUtils::GetDormantOrigin(int iIndex, Vector* pOut)
{
	if (iIndex <= 0)
		return false;

	Vec3 vTracked = {};
	if (iIndex <= MAX_PLAYERS)
	{
		if (F::WorldTracker.GetPlayerOrigin(iIndex, vTracked, 2.f, nullptr, 3.5f))
		{
			if (pOut)
				*pOut = vTracked;
			return true;
		}
		return false;
	}
	if (F::WorldTracker.GetBuildingOrigin(iIndex, vTracked, 15.f))
	{
		if (pOut)
			*pOut = vTracked;
		return true;
	}

	auto pClientEntity = I::ClientEntityList->GetClientEntity(iIndex);
	auto pEntity = pClientEntity ? pClientEntity->As<CBaseEntity>() : nullptr;
	if (!pEntity ||
		(pEntity->IsPlayer() ? !pEntity->As<CBasePlayer>()->IsAlive() :
		(!pEntity->IsBuilding() || !pEntity->As<CBaseObject>()->m_iHealth())))
		return false;

	if (!pEntity->IsDormant() || H::Entities.GetDormancy(iIndex))
	{
		const Vector vOrigin = pEntity->GetAbsOrigin();
		if (vOrigin.IsZero())
			return false;
		if (pOut)
			*pOut = vOrigin;
		return true;
	}

	return false;
}

ClosestEnemy_t CBotUtils::UpdateCloseEnemies(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	ClosestEnemy_t tClosestEnemy{};

	Vector vLocalOrigin = pLocal->GetAbsOrigin();
	const bool bVSHBoss = F::VSHController.IsBossLocal();
	float flBestScore = FLT_MAX;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
	{
		auto pPlayer = pEntity->As<CTFPlayer>();
		int iEntIndex = pPlayer->entindex();
		if (ShouldTarget(pLocal, pWeapon, iEntIndex) != ShouldTargetEnum::Target)
			continue;

		Vector vOrigin = {};
		if (!GetDormantOrigin(iEntIndex, &vOrigin))
			continue;
		const float flDistance = vLocalOrigin.DistTo(vOrigin);
		const float flScore = bVSHBoss ? F::VSHController.GetHuntScore(pPlayer, flDistance) : flDistance;
		if (flScore >= flBestScore)
			continue;

		flBestScore = flScore;

		tClosestEnemy.m_iEntIdx = iEntIndex;
		tClosestEnemy.m_pPlayer = pPlayer;
		tClosestEnemy.m_vOrigin = vOrigin;
		tClosestEnemy.m_flDist = flDistance;
		tClosestEnemy.m_flDistZ = vOrigin.z - vLocalOrigin.z;
	}

	if (bVSHBoss)
		F::VSHController.SetHuntTarget(tClosestEnemy.m_iEntIdx);

	return tClosestEnemy;
}

void CBotUtils::UpdateBestSlot(CTFPlayer* pLocal)
{
	if (!Vars::Misc::Movement::BotUtils::WeaponSlot.Value || F::AutoHeal.m_iAutoSwitch != 0)
	{
		m_iBestSlot = -1;
		return;
	}

	if (Vars::Misc::Movement::BotUtils::WeaponSlot.Value != Vars::Misc::Movement::BotUtils::WeaponSlotEnum::Best)
	{
		m_iBestSlot = Vars::Misc::Movement::BotUtils::WeaponSlot.Value - 2;
		return;
	}

	if (F::ZIController.IsZombie())
	{
		m_iBestSlot = G::HasWeaponForSlot[SLOT_MELEE] ? SLOT_MELEE : -1;
		return;
	}

	if (F::VSHController.IsBossLocal())
	{
		m_iBestSlot = SLOT_MELEE;
		return;
	}

	if (F::MVMController.WantsPrimary(pLocal))
	{
		m_iBestSlot = SLOT_PRIMARY;
		return;
	}

	if (F::MVMController.WantsScoutSecondary(pLocal))
	{
		m_iBestSlot = SLOT_SECONDARY;
		return;
	}

	const bool bHasMedigunTargets = pLocal->m_iClass() == TF_CLASS_MEDIC &&
		HasMedigunTargets(pLocal, pLocal->GetWeaponInSlot(SLOT_SECONDARY));
	m_iBestSlot = WeaponSelect::Select(BuildWeaponContext(pLocal, m_tClosestEnemy, m_iCurrentSlot, bHasMedigunTargets));
}

void CBotUtils::SetSlot(CTFPlayer* pLocal, int iSlot, bool bForce)
{
	auto pWeaponEntity = pLocal ? pLocal->m_hActiveWeapon().Get() : nullptr;
	auto pWeapon = pWeaponEntity ? pWeaponEntity->As<CTFWeaponBase>() : nullptr;
	if (pWeapon && pWeapon->GetSlot() == SLOT_MELEE && pWeapon->m_flSmackTime() > 0.f)
		return;
	if (!bForce && I::GlobalVars->curtime <= m_tLegitAim.m_flCommitUntil)
		return;
	if (iSlot < SLOT_PRIMARY || iSlot > SLOT_PDA2 || (!bForce && F::AutoHeal.m_iAutoSwitch != 0))
		return;
	if (m_bRequestedForce && !bForce)
		return;

	m_iRequestedSlot = iSlot;
	m_bRequestedForce = bForce;
}

void CBotUtils::ApplySlot(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	const int iSlot = std::exchange(m_iRequestedSlot, -1);
	m_bRequestedForce = false;
	if (iSlot < SLOT_PRIMARY || iSlot == m_iCurrentSlot || !pLocal || !pCmd || pCmd->weaponselect || !pLocal->IsAlive() || pLocal->IsTaunting())
		return;

	if (auto pWeapon = pLocal->GetWeaponInSlot(iSlot))
		pCmd->weaponselect = pWeapon->entindex();
}

void CBotUtils::Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	m_iRequestedSlot = -1;
	m_bRequestedForce = false;

	if (!pLocal || !pLocal->IsAlive() || !pWeapon)
	{
		Reset();
		return;
	}

	if (!Vars::Misc::Movement::NavBot::Enabled.Value && !(Vars::Misc::Movement::FollowBot::Enabled.Value && Vars::Misc::Movement::FollowBot::Targets.Value))
	{
		ResetBotState();
		return;
	}

	m_tClosestEnemy = UpdateCloseEnemies(pLocal, pWeapon);
	m_iCurrentSlot = pWeapon->GetSlot();
	UpdateBestSlot(pLocal);

	if (!F::NavEngine.IsNavMeshLoaded() || (pCmd->buttons & (IN_FORWARD | IN_BACK | IN_MOVERIGHT | IN_MOVELEFT) && !F::Misc.m_bAntiAFK))
	{
		m_mAutoScopeCache.clear();
		m_mAutoRevCache.clear();
		return;
	}

	AutoScope(pLocal, pWeapon, pCmd);
	AutoRev(pLocal, pWeapon, pCmd);
}

void CBotUtils::ResetBotState()
{
	m_mAutoScopeCache.clear();
	m_mAutoRevCache.clear();
	m_bScopeKeep = m_bScopeClearCache = m_bRevKeep = m_bRevClearCache = false;
	m_tClosestEnemy = {};
	m_iBestSlot = -1;
	m_iCurrentSlot = -1;
	m_iRequestedSlot = -1;
	m_bRequestedForce = false;
	m_eJumpState = STATE_AWAITING_JUMP;
	m_vPredictedJumpPos = {};
	m_vJumpPeakPos = {};
}

void CBotUtils::Reset()
{
	ResetBotState();
	m_vDebugLook = {};
	m_flDebugLookExpire = 0.f;
	m_tLegitAim = {};
	m_tLLAP = {};
	m_mSeenTimes.clear();
	m_vLastAngles = I::EngineClient ? I::EngineClient->GetViewAngles() : Vec3{};
}

bool CBotUtils::IsSurfaceWalkable(const Vector& vNormal)
{
	return vNormal.z >= TFGame::MIN_FLOOR_NORMAL_Z;
}

bool CBotUtils::SmartJump(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	if (!pLocal || !pLocal->IsAlive() || !Vars::Misc::Movement::NavEngine::Enabled.Value || !Vars::Misc::Movement::NavBot::SmartJump.Value) return false;
	if (NavRuntime::IsMinigunJumpLocked(H::Entities.GetWeapon(), pCmd))
		return false;

	if (pLocal->OnSolid())
	{
		Vector vVelocity = pLocal->m_vecVelocity();
		Vector vMoveInput = { pCmd->forwardmove, pCmd->sidemove, 0.f };
		if (vMoveInput.Length() > 0.f)
		{
			Vector vViewAngles = pCmd->viewangles;
			Vector vForward, vRight;
			Math::AngleVectors(vViewAngles, &vForward, &vRight, nullptr);
			vForward.z = vRight.z = 0.f;
			vForward.Normalize();
			vRight.Normalize();

			Vector vRotatedMoveDir = vForward * vMoveInput.x + vRight * vMoveInput.y;
			vVelocity = vRotatedMoveDir.Normalized() * std::max(10.f, vVelocity.Length());
		}

		const float flJumpForce = TFGame::JUMP_SPEED;
		const float flGravity = TFGame::GRAVITY;
		float flTimeToPeak = flJumpForce / flGravity;
		float flDistTravelled = vVelocity.Length2D() * flTimeToPeak;
		Vector vJumpDirection = vVelocity.Normalized();
		if (F::NavEngine.IsPathing())
		{
			Vector vPathDir = F::NavEngine.GetCurrentPathDir();
			if (!vPathDir.IsZero())
			{
				if (vJumpDirection.Dot(vPathDir) < 0.5f)
					return false;

				const auto& vCrumbs = F::NavEngine.GetCrumbs();
				if (vCrumbs.size() > 1)
				{
					Vector vNextDir = (vCrumbs[1].m_vPos - vCrumbs[0].m_vPos);
					vNextDir.z = 0.f;
					if (vNextDir.Normalize() > 0.1f && vPathDir.Dot(vNextDir) < 0.707f)
					{
						if (pLocal->GetAbsOrigin().DistTo(vCrumbs[0].m_vPos) < 100.f)
							return false;
					}
				}

				vJumpDirection = vPathDir;
			}
		}
		Vector vJumpPeakPos = pLocal->GetAbsOrigin() + vJumpDirection * flDistTravelled;
		m_vJumpPeakPos = vJumpPeakPos;

		const Vector vHullMin = { -TFGame::HULL_HALF_WIDTH, -TFGame::HULL_HALF_WIDTH, 0.f };
		const Vector vHullMax = { TFGame::HULL_HALF_WIDTH, TFGame::HULL_HALF_WIDTH, TFGame::HULL_DUCK_HEIGHT };
		const Vector vHullMinSjump = { -16.f, -16.f, 0.f };
		const Vector vHullMaxSjump = { 16.f, 16.f, TFGame::HULL_DUCK_HEIGHT };
		const Vector vStepHeight = { 0.f, 0.f, TFGame::STEP_HEIGHT };
		const Vector vMaxJumpHeight = { 0.f, 0.f, TFGame::CROUCH_JUMP_REACH };

		Vector vTraceStart = pLocal->GetAbsOrigin() + vStepHeight;
		Vector vTraceEnd = vTraceStart + vJumpDirection * flDistTravelled;

		CGameTrace forwardTrace = {};
		CTraceFilterNavigation filter(pLocal);
		filter.m_iPlayer = PLAYER_DEFAULT;
		SDK::TraceHull(vTraceStart, vTraceEnd, vHullMinSjump, vHullMaxSjump, MASK_PLAYERSOLID, &filter, &forwardTrace);

		m_vPredictedJumpPos = forwardTrace.endpos;

		if (forwardTrace.fraction < 1.0f && !IsSurfaceWalkable(forwardTrace.plane.normal))
		{
			CGameTrace downwardTrace = {};
			SDK::TraceHull(forwardTrace.endpos, forwardTrace.endpos - vMaxJumpHeight, vHullMinSjump, vHullMaxSjump, MASK_PLAYERSOLID_BRUSHONLY, &filter, &downwardTrace);

			Vector vLandingPos = downwardTrace.endpos + vJumpDirection * 10.f;
			CGameTrace landingTrace = {};
			SDK::TraceHull(vLandingPos + vMaxJumpHeight, vLandingPos, vHullMin, vHullMax, MASK_PLAYERSOLID_BRUSHONLY, &filter, &landingTrace);

			m_vPredictedJumpPos = landingTrace.endpos;

			if (landingTrace.fraction > 0.f && landingTrace.fraction < 0.75f)
			{
				if (IsSurfaceWalkable(landingTrace.plane.normal))
					return true;
			}
		}
	}
	else if (pCmd->buttons & IN_JUMP)
		return true;

	return false;
}

void CBotUtils::HandleSmartJump(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	if (F::VSHController.IsMovementHeld())
		return;

	if (F::NavEngine.IsControllingJumpInput())
	{
		m_eJumpState = STATE_AWAITING_JUMP;
		return;
	}

	if (!pLocal || !pLocal->IsAlive() || !Vars::Misc::Movement::NavEngine::Enabled.Value
		|| !Vars::Misc::Movement::NavBot::SmartJump.Value || F::AutoRocketJump.IsRunning())
	{
		m_eJumpState = STATE_AWAITING_JUMP;
		return;
	}

	if (NavRuntime::IsMinigunJumpLocked(H::Entities.GetWeapon(), pCmd))
	{
		pCmd->buttons &= ~IN_JUMP;
		m_eJumpState = STATE_AWAITING_JUMP;
		return;
	}

	bool bOnGround = pLocal->OnSolid();
	bool bDucking = pLocal->IsDucking();

	if (bOnGround && bDucking)
		m_eJumpState = STATE_AWAITING_JUMP;

	switch (m_eJumpState)
	{
	case STATE_AWAITING_JUMP:
		if (SmartJump(pLocal, pCmd))
			m_eJumpState = (Vars::Misc::Movement::AutoCTap.Value && bOnGround) ? STATE_CTAP : STATE_JUMP;
		break;
	case STATE_CTAP:
		pCmd->buttons |= IN_DUCK;
		pCmd->buttons &= ~IN_JUMP;
		m_eJumpState = STATE_JUMP;
		break;
	case STATE_JUMP:
		pCmd->buttons &= ~IN_DUCK;
		pCmd->buttons |= IN_JUMP;
		m_eJumpState = STATE_ASCENDING;
		break;
	case STATE_ASCENDING:
		pCmd->buttons |= IN_DUCK;
		if (pLocal->m_vecVelocity().z <= 0.f)
			m_eJumpState = STATE_DESCENDING;
		else if (bOnGround)
			m_eJumpState = STATE_AWAITING_JUMP;
		break;
	case STATE_DESCENDING:
		pCmd->buttons &= ~IN_DUCK;
		if (!bOnGround)
		{
			if (SmartJump(pLocal, pCmd))
			{
				pCmd->buttons &= ~IN_DUCK;
				pCmd->buttons |= IN_JUMP;
				m_eJumpState = STATE_JUMP;
			}
		}
		else
		{
			pCmd->buttons |= IN_DUCK;
			m_eJumpState = STATE_AWAITING_JUMP;
		}
		break;
	}
}

static bool SmoothAimHasPriority()
{
	const auto iAimType = Vars::Aimbot::General::AimType.Value;
	if (iAimType == Vars::Aimbot::General::AimTypeEnum::LegitForBots)
		return F::BotUtils.IsLegitAimActive();
	if (iAimType != Vars::Aimbot::General::AimTypeEnum::Smooth
		&& iAimType != Vars::Aimbot::General::AimTypeEnum::SmoothVelocity
		&& iAimType != Vars::Aimbot::General::AimTypeEnum::Assistive)
		return false;
	return G::AimbotSteering;
}

static Vec3 GetFlatDirection(Vec3 vDirection, const Vec3& vFallback)
{
	vDirection.z = 0.f;
	if (vDirection.Length() > 24.f)
	{
		vDirection.Normalize();
		return vDirection;
	}

	Vec3 vFlatFallback = vFallback;
	vFlatFallback.z = 0.f;
	if (vFlatFallback.Length() > 0.01f)
	{
		vFlatFallback.Normalize();
		return vFlatFallback;
	}

	return { 1.f, 0.f, 0.f };
}

static bool IsPathTargetForward(const Vec3& vOrigin, const Vec3& vTarget, const Vec3& vPathDirection, float flMinDot)
{
	Vec3 vToTarget = vTarget - vOrigin;
	vToTarget.z = 0.f;
	if (vToTarget.Length() < 24.f)
		return true;
	vToTarget.Normalize();
	return vPathDirection.Dot(vToTarget) >= flMinDot;
}

static Vec3 MakePositionFromYaw(const Vec3& vOrigin, const Vec3& vDirection, float flYawOffset, float flDistance, float flHeight)
{
	Vec3 vAngles = Math::CalcAngle(Vec3(), vDirection);
	vAngles.y += flYawOffset;

	Vec3 vForward = {};
	Math::AngleVectors(vAngles, &vForward);
	vForward.z = 0.f;
	if (vForward.Normalize() <= 0.01f)
		vForward = vDirection;

	return vOrigin + vForward * flDistance + Vec3(0.f, 0.f, flHeight);
}

static bool TraceLegitLookPoint(CTFPlayer* pLocal, const Vec3& vEye, const Vec3& vTarget, float* pDistance = nullptr)
{
	CGameTrace tTrace = {};
	CTraceFilterWorldAndPropsOnly tFilter(pLocal);
	SDK::Trace(vEye, vTarget, MASK_SHOT | CONTENTS_GRATE, &tFilter, &tTrace);
	const bool bClear = !tTrace.DidHit();
	if (pDistance)
		*pDistance = bClear ? vEye.DistTo(vTarget) : vEye.DistTo(tTrace.endpos);
	return bClear;
}

float CBotUtils::GetLegitSkill()
{
	return std::clamp(Vars::Aimbot::General::LegitForBots::SkillLevel.Value / 100.f, 0.f, 1.f);
}

void CBotUtils::AdvanceLegitView(LegitMotion_t& tMotion, const Vec3& vGoal, const Vec3& vGoalVelocity, float flDt, float flResponse, float flMaxRate, float flMaxAcceleration)
{
	if (flDt <= 0.f)
		return;

	const float flRate = std::min(flResponse, 0.5f / flDt);
	const Vec3 vError = vGoal.DeltaAngle(tMotion.m_vAngles) - vGoalVelocity * flDt;
	const Vec3 vAcceleration = vError * (flRate * flRate) + (vGoalVelocity - tMotion.m_vVelocity) * (2.f * flRate);
	Vec3 vVelocity = tMotion.m_vVelocity + vAcceleration * flDt;
	const float flVelocity = vVelocity.Length2D();
	if (flVelocity > flMaxRate)
		vVelocity *= flMaxRate / flVelocity;

	Vec3 vVelocityChange = vVelocity - tMotion.m_vVelocity;
	const float flVelocityChange = vVelocityChange.Length2D();
	const float flMaxVelocityChange = flMaxAcceleration * flDt;
	if (flVelocityChange > flMaxVelocityChange)
		vVelocityChange *= flMaxVelocityChange / flVelocityChange;

	Vec3 vAngles = tMotion.m_vAngles + (tMotion.m_vVelocity + vVelocityChange) * flDt;
	Math::ClampAngles(vAngles);
	tMotion.m_vVelocity = vAngles.DeltaAngle(tMotion.m_vAngles) / flDt;
	tMotion.m_vAngles = vAngles;
}

float CBotUtils::GetLegitReactionTime()
{
	const float flSkill = GetLegitSkill();
	const float flCvar = std::max(Vars::Aimbot::General::LegitForBots::ReactionTime.Value, 0.02f);
	const float flBase = Math::Lerp(0.30f, 0.13f, flSkill) * (flCvar / 0.16f);
	const float flVariation = std::clamp(Vars::Aimbot::General::LegitForBots::ReactionVariation.Value / 100.f, 0.f, 1.f);
	return flBase * SDK::RandomFloat(1.f - flVariation, 1.f + flVariation);
}

bool CBotUtils::IsLegitShotClear(CTFPlayer* pLocal, CBaseEntity* pTarget, const Vec3& vAngles)
{
	if (!pLocal || !Vars::Aimbot::General::LegitForBots::AvoidFriendlyFire.Value || !SDK::FriendlyFire())
		return true;

	auto pWeaponEntity = pLocal->m_hActiveWeapon().Get();
	auto pWeapon = pWeaponEntity ? pWeaponEntity->As<CTFWeaponBase>() : nullptr;
	Vec3 vShotAngles = vAngles;
	if (pWeapon && SDK::GetWeaponType(pWeapon) != EWeaponType::MELEE)
		vShotAngles += pLocal->m_vecPunchAngle();

	Vec3 vForward;
	Math::AngleVectors(vShotAngles, &vForward);
	const float flRange = pWeapon ? std::max(pWeapon->GetRange(), 256.f) : 8192.f;
	const Vec3 vStart = pLocal->GetShootPos();

	CGameTrace tTrace = {};
	CTraceFilterCollideable tFilter(pLocal);
	tFilter.m_iPlayer = PLAYER_ALL;
	tFilter.m_iObject = OBJECT_ALL;
	SDK::Trace(vStart, vStart + vForward * flRange, MASK_SHOT, &tFilter, &tTrace);
	if (!tTrace.DidHit() || !tTrace.m_pEnt || tTrace.m_pEnt == pTarget)
		return true;
	return tTrace.m_pEnt->m_iTeamNum() != pLocal->m_iTeamNum();
}

void CBotUtils::DoSlowAim(Vec3& vWishAngles, float flSpeed, Vec3 vPreviousAngles)
{
	const float flAimSpeed = std::clamp(flSpeed, 1.f, 120.f);
	const float flDeltaTime = std::max(I::GlobalVars->interval_per_tick, 0.001f);
	const float flBlend = std::clamp(1.f - expf(-flAimSpeed * flDeltaTime * 0.15f), 0.005f, 0.8f);
	const Vec3 vSlowDelta = vWishAngles.DeltaAngle(vPreviousAngles);
	vPreviousAngles += vSlowDelta * flBlend;
	vWishAngles = vPreviousAngles;
	Math::ClampAngles(vWishAngles);
}

void CBotUtils::LookAtPath(CUserCmd* pCmd, Vec2 vDest, Vec3 vLocalEyePos, bool bSilent)
{
	if (SmoothAimHasPriority())
	{
		m_vLastAngles = I::EngineClient->GetViewAngles();
		return;
	}

	Vec3 vWishAng{ vDest.x, vDest.y, vLocalEyePos.z };
	vWishAng = Math::CalcAngle(vLocalEyePos, vWishAng);

	DoSlowAim(vWishAng, static_cast<float>(Vars::Misc::Movement::BotUtils::LookAtPathSpeed.Value), m_vLastAngles);
	if (bSilent)
		pCmd->viewangles = vWishAng;
	else
		I::EngineClient->SetViewAngles(vWishAng);
	m_vLastAngles = vWishAng;
}

void CBotUtils::LookAtPath(CUserCmd* pCmd, Vec3 vWishAngles, Vec3 vLocalEyePos, bool bSilent, bool bSmooth)
{
	if (SmoothAimHasPriority())
	{
		m_vLastAngles = I::EngineClient->GetViewAngles();
		return;
	}

	if (bSmooth)
		DoSlowAim(vWishAngles, static_cast<float>(Vars::Misc::Movement::BotUtils::LookAtPathSpeed.Value), m_vLastAngles);

	if (bSilent)
		pCmd->viewangles = vWishAngles;
	else
		I::EngineClient->SetViewAngles(vWishAngles);
	m_vLastAngles = vWishAngles;
}

Vec3 CBotUtils::GetLegitActorPoint(CBaseEntity* pActor)
{
	if (!pActor)
		return {};
	if (!pActor->IsPlayer())
		return pActor->GetCenter();

	Vec3 vPoint = pActor->As<CTFPlayer>()->GetEyePosition();
	vPoint.z -= 8.f;
	const Vec3 vVelocity = pActor->GetAbsVelocity();
	const float flLead = std::clamp(vPoint.DistTo(H::Entities.GetLocal() ? H::Entities.GetLocal()->GetEyePosition() : vPoint) / 3200.f, 0.01f, 0.07f);
	return vPoint + vVelocity * flLead;
}

CBaseEntity* CBotUtils::FindLegitThreat(CTFPlayer* pLocal, const Vec3& vEye)
{
	if (!pLocal || !Vars::Aimbot::General::LegitForBots::ReactToThreats.Value)
		return nullptr;

	CBaseEntity* pBest = nullptr;
	float flBestTime = 0.85f;
	const Vec3 vVelocity = pLocal->m_vecVelocity();
	for (auto pProjectile : H::Entities.GetGroup(EntityEnum::WorldProjectile))
	{
		if (!pProjectile || pProjectile->IsDormant() || pProjectile->m_iTeamNum() == pLocal->m_iTeamNum())
			continue;

		const Vec3 vOrigin = pProjectile->GetAbsOrigin();
		const Vec3 vRelativeOrigin = vOrigin - vEye;
		const Vec3 vRelativeVelocity = F::ProjSim.GetVelocity(pProjectile) - vVelocity;
		const float flRelativeSpeed = vRelativeVelocity.LengthSqr();
		if (flRelativeSpeed < 100.f * 100.f)
			continue;

		const float flTime = std::clamp(-vRelativeOrigin.Dot(vRelativeVelocity) / flRelativeSpeed, 0.f, 0.85f);
		if (flTime > flBestTime)
			continue;

		const Vec3 vClosest = vRelativeOrigin + vRelativeVelocity * flTime;
		if (vClosest.LengthSqr() > 220.f * 220.f || !SDK::VisPosWorld(pLocal, pProjectile, vEye, vOrigin))
			continue;

		flBestTime = flTime;
		pBest = pProjectile;
	}
	return pBest;
}

CBaseEntity* CBotUtils::FindLegitAttention(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CBaseEntity* pHealingTarget, const Vec3& vEye, const Vec3& vOrigin, const Vec3& vPathDirection, bool bHasPathTarget, bool bAllowSteep, float* pScore)
{
	if (!pLocal || !Vars::Aimbot::General::LegitForBots::ReactToEnemies.Value)
		return nullptr;

	struct Candidate_t
	{
		CBaseEntity* m_pEntity = nullptr;
		float m_flScore = -FLT_MAX;
	};

	std::vector<Candidate_t> vCandidates;
	const Vec3& vViewAngles = m_tLLAP.m_tMotion.m_vAngles;
	const float flSinceDamage = I::GlobalVars->curtime - pLocal->m_flLastDamageTime();
	auto AddCandidate = [&](CBaseEntity* pEntity, const Vec3& vPoint, float flBase)
		{
			if (!pEntity || pEntity->IsDormant())
				return;
			const Vec3 vToTarget = vPoint - vEye;
			const float flDistance = vToTarget.Length();
			if (flDistance < 1.f)
				return;
			const float flFov = Math::CalcFov(vViewAngles, Math::CalcAngle(vEye, vPoint));
			if (flFov > 165.f)
				return;

			float flScore = flBase + std::clamp(1.f - flDistance / 2600.f, 0.f, 1.f) * 2.2f
				+ std::clamp(1.f - flFov / 130.f, 0.f, 1.f) * 2.4f;
			if (pEntity->entindex() == G::AimTarget.m_iEntIndex)
				flScore += 3.5f;
			if (pEntity->entindex() == m_tLLAP.m_iTarget)
				flScore += 3.f;
			if (pLocal->m_iHealth() < pLocal->GetMaxHealth() * 0.35f)
				flScore += 0.8f;
			if (bHasPathTarget && !IsPathTargetForward(vOrigin, vPoint, vPathDirection, -0.25f))
				flScore -= 1.5f;
			vCandidates.push_back({ pEntity, flScore });
		};

	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
	{
		auto pEnemy = pEntity->As<CTFPlayer>();
		if (!pEnemy || !pEnemy->IsAlive() || ShouldTarget(pLocal, pWeapon, pEnemy->entindex()) != ShouldTargetEnum::Target)
			continue;

		const Vec3 vPoint = GetLegitActorPoint(pEnemy);
		float flThreat = 0.f;
		Vec3 vForward;
		Math::AngleVectors(pEnemy->GetEyeAngles(), &vForward);
		Vec3 vToLocal = pLocal->GetEyePosition() - pEnemy->GetEyePosition();
		if (vToLocal.Normalize() > 0.01f && vForward.Dot(vToLocal) > 0.94f)
			flThreat += 3.5f;
		if (flSinceDamage < 0.75f)
			flThreat += 1.4f;
		if (pEnemy->m_iHealth() < pEnemy->GetMaxHealth() * 0.35f)
			flThreat += 0.5f;
		AddCandidate(pEnemy, vPoint, flThreat);
	}

	for (auto pEntity : H::Entities.GetGroup(EntityEnum::BuildingEnemy))
	{
		auto pBuilding = pEntity->As<CBaseObject>();
		if (!pBuilding || pBuilding->m_iHealth() <= 0 || ShouldTargetBuilding(pLocal, pBuilding->entindex()) != ShouldTargetEnum::Target)
			continue;
		float flThreat = 0.f;
		if (pBuilding->IsSentrygun())
		{
			auto pSentry = pBuilding->As<CObjectSentrygun>();
			if (pSentry && pSentry->m_hEnemy().Get() == pLocal)
				flThreat += 4.5f;
		}
		AddCandidate(pBuilding, GetLegitActorPoint(pBuilding), flThreat);
	}

	if (pHealingTarget)
		AddCandidate(pHealingTarget, GetLegitActorPoint(pHealingTarget), 4.f);

	const size_t nTraceCount = std::min<size_t>(vCandidates.size(), 5);
	std::partial_sort(vCandidates.begin(), vCandidates.begin() + nTraceCount, vCandidates.end(), [](const Candidate_t& a, const Candidate_t& b)
		{
			return a.m_flScore > b.m_flScore;
		});

	for (size_t i = 0; i < nTraceCount; i++)
	{
		CBaseEntity* pEntity = vCandidates[i].m_pEntity;
		const Vec3 vPoint = GetLegitActorPoint(pEntity);
		if (!bAllowSteep && std::fabs(vPoint.z - vEye.z) > 180.f)
			continue;
		if (SDK::VisPos(pLocal, pEntity, vEye, vPoint))
		{
			if (pScore)
				*pScore = vCandidates[i].m_flScore;
			return pEntity;
		}
	}
	return nullptr;
}

Vec3 CBotUtils::GetLegitLookPoint(CTFPlayer* pLocal, const Vec3& vEye, const Vec3& vOrigin, const Vec3& vDest, const Vec3& vPathDirection, bool bAllowSteep)
{
	auto& tState = m_tLLAP;
	const int iTick = I::GlobalVars->tickcount;
	const float flNow = I::GlobalVars->curtime;

	const bool bSameDest = (vDest.IsZero() && tState.m_vPathDest.IsZero())
		|| (!vDest.IsZero() && !tState.m_vPathDest.IsZero() && vDest.DistToSqr(tState.m_vPathDest) < 128.f * 128.f);
	const bool bSameDirection = tState.m_vPathDirection.IsZero() || tState.m_vPathDirection.Dot(vPathDirection) >= 0.94f;
	if (!bSameDest || !bSameDirection)
	{
		tState.m_vPathGoal = {};
		tState.m_vOpening = {};
		tState.m_flOpeningUntil = 0.f;
	}
	tState.m_vPathDest = vDest;
	tState.m_vPathDirection = vPathDirection;

	if (iTick - tState.m_iPathScanTick < 6 && !tState.m_vPathGoal.IsZero())
	{
		if (tState.m_vPathGoal.DistTo2DSqr(vEye) > 60.f * 60.f
			&& IsPathTargetForward(vOrigin, tState.m_vPathGoal, vPathDirection, -0.25f)
			&& TraceLegitLookPoint(pLocal, vEye, tState.m_vPathGoal))
			return tState.m_vPathGoal;
		tState.m_vPathGoal = {};
	}
	tState.m_iPathScanTick = iTick;

	const float flEyeLift = pLocal->m_iClass() == TF_CLASS_SNIPER
		? std::clamp(vEye.z - vOrigin.z - 6.f, 40.f, 62.f)
		: std::clamp(vEye.z - vOrigin.z - 14.f, 34.f, 58.f);

	Vec3 vBest = {};
	float flBestDist = 0.f;

	for (const Crumb_t& tCrumb : F::NavEngine.GetCrumbs())
	{
		Vec3 vPoint = tCrumb.m_vPos;
		vPoint.z += flEyeLift;
		if (vPoint.DistTo2DSqr(vEye) < 130.f * 130.f || !IsPathTargetForward(vOrigin, vPoint, vPathDirection, -0.25f))
			continue;
		if (!bAllowSteep && std::fabs(vPoint.z - vEye.z) > 140.f)
			continue;
		float flDist = 0.f;
		if (!TraceLegitLookPoint(pLocal, vEye, vPoint, &flDist))
			break;
		if (flDist > flBestDist)
		{
			vBest = vPoint;
			flBestDist = flDist;
		}
		if (flBestDist > 500.f)
			break;
	}

	if (vBest.IsZero() && !vDest.IsZero())
	{
		Vec3 vPoint = vDest;
		vPoint.z += flEyeLift;
		if (vPoint.DistTo2DSqr(vEye) >= 110.f * 110.f && TraceLegitLookPoint(pLocal, vEye, vPoint))
			vBest = vPoint;
	}

	if (vBest.IsZero())
	{
		const float flSlope = std::clamp(vDest.IsZero() ? 0.f : vDest.z - vOrigin.z, -40.f, 40.f);
		for (float flDist : { 300.f, 220.f, 160.f, 110.f, 80.f })
		{
			Vec3 vPoint = vEye + vPathDirection * flDist;
			vPoint.z = vEye.z + flSlope * std::min(flDist / 200.f, 1.f);
			if (TraceLegitLookPoint(pLocal, vEye, vPoint))
			{
				vBest = vPoint;
				break;
			}
		}
	}

	tState.m_vOpening = {};
	tState.m_flOpeningUntil = 0.f;
	for (float flYaw : { 42.f, -42.f, 70.f, -70.f })
	{
		const Vec3 vProbe = MakePositionFromYaw(vEye, vPathDirection, flYaw, 180.f, 0.f);
		if (TraceLegitLookPoint(pLocal, vEye, vProbe))
		{
			tState.m_vOpening = vProbe;
			tState.m_flOpeningUntil = flNow + 1.2f;
			break;
		}
	}

	if (vBest.IsZero())
	{
		Vec3 vFall = vPathDirection;
		if (vFall.LengthSqr() < 0.01f)
		{
			Math::AngleVectors(tState.m_tMotion.m_vAngles, &vFall);
			vFall.z = 0.f;
			if (vFall.Normalize() < 0.01f)
				vFall = { 1.f, 0.f, 0.f };
		}
		vBest = vEye + vFall * 140.f;
	}

	tState.m_vPathGoal = vBest;
	return vBest;
}

void CBotUtils::AimLegit(CTFPlayer* pLocal, CUserCmd* pCmd, int iTarget, const Vec3& vToAngle)
{
	auto& tState = m_tLegitAim;
	if (!pLocal || !pCmd || tState.m_iLastCommand == pCmd->command_number || iTarget <= 0)
		return;

	auto pClientTarget = I::ClientEntityList->GetClientEntity(iTarget);
	auto pTarget = pClientTarget ? pClientTarget->As<CBaseEntity>() : nullptr;
	if (!pTarget || pTarget->IsDormant())
		return;

	const float flNow = I::GlobalVars->curtime;
	const float flDt = I::GlobalVars->interval_per_tick;
	if (flDt <= 0.f)
		return;

	const bool bSameTarget = iTarget == tState.m_iTarget;
	const bool bCommitted = bSameTarget && flNow >= tState.m_flLastSeen && flNow < tState.m_flCommitUntil;
	const float flSeen = m_mSeenTimes[iTarget];
	if (!bSameTarget || flNow < tState.m_flLastSeen || flNow - tState.m_flLastSeen > 0.25f)
	{
		const bool bReacquire = flSeen > 0.f && flNow >= flSeen && flNow - flSeen < 3.5f;
		const float flCommitUntil = bCommitted ? tState.m_flCommitUntil : 0.f;
		tState = {};
		tState.m_iTarget = iTarget;
		tState.m_flCommitUntil = flCommitUntil;
		tState.m_flReactUntil = bCommitted ? flNow : flNow + GetLegitReactionTime() * (bReacquire ? 0.55f : 1.f);
	}
	m_mSeenTimes[iTarget] = flNow;
	if (m_mSeenTimes.size() > 96)
		m_mSeenTimes.clear();

	tState.m_flLastSeen = flNow;
	tState.m_iLastCommand = pCmd->command_number;
	tState.m_bSecondary = F::Aimbot.m_bRunningSecondary;
	if (flNow < tState.m_flReactUntil)
		return;

	using namespace Vars::Aimbot::General::LegitForBots;
	const float flSkill = GetLegitSkill();
	const bool bZoomed = pLocal->InCond(TF_COND_ZOOMED);
	const float flTrackRate = std::max(TrackingSpeed.Value, 10.f);
	const float flCorrection = std::clamp(CorrectionRate.Value, 0.2f, 1.f);
	const float flResponse = Math::Lerp(13.f, 25.f, flSkill) * std::sqrt(flTrackRate / 55.f) * Math::Lerp(0.65f, 1.25f, flCorrection);
	const float flMaxRate = std::max(FlickSpeed.Value, 200.f) * (bZoomed ? 0.55f : 1.f) * (bCommitted ? 1.25f : 1.f);
	const float flMaxAcceleration = flMaxRate * flResponse * 0.4f;
	const Vec3 vFrom = pCmd->viewangles;
	const Vec3 vError = vToAngle.DeltaAngle(vFrom);
	const float flError = vError.Length2D();

	if (!tState.m_bReacted)
	{
		tState.m_bReacted = true;
		tState.m_vLastGoal = vToAngle;
		const float flOvershoot = std::clamp(Overshoot.Value / 100.f, 0.f, 1.f) * Math::Lerp(1.35f, 0.55f, flSkill);
		if (flError > 8.f)
			tState.m_vOvershoot = vError * (std::min(flError * 0.08f, 8.f) * flOvershoot / flError);
	}

	Vec3 vGoalVelocity = vToAngle.DeltaAngle(tState.m_vLastGoal) / flDt;
	const float flGoalRate = vGoalVelocity.Length2D();
	const float flTrackingLimit = std::min(flTrackRate * 2.5f, flMaxRate);
	if (flGoalRate > flTrackingLimit)
		vGoalVelocity *= flTrackingLimit / flGoalRate;
	tState.m_vLastGoal = vToAngle;
	const float flBlend = 1.f - expf(-flResponse * flDt);
	tState.m_vGoalVelocity = tState.m_vGoalVelocity.Lerp(vGoalVelocity, flBlend);

	if (flNow >= tState.m_flNextBias)
	{
		const float flMovePenalty = 1.f + std::min(pLocal->m_vecVelocity().Length2D() / 400.f, 1.f) * 0.35f;
		const float flBias = std::max(AimError.Value, 0.f) * flMovePenalty;
		tState.m_vBiasGoal = Vec3(SDK::StdRandomFloat(-flBias * 0.65f, flBias * 0.65f), SDK::StdRandomFloat(-flBias, flBias), 0.f);
		tState.m_flNextBias = flNow + SDK::StdRandomFloat(0.9f, 1.8f);
	}
	tState.m_vBias = tState.m_vBias.Lerp(tState.m_vBiasGoal, flBlend);
	tState.m_vOvershoot *= expf(-flResponse * flDt * 0.3f);
	const float flBiasScale = std::clamp(flError / 14.f, 0.1f, 1.f) * (bZoomed ? 0.45f : 1.f);
	Vec3 vDesired = vToAngle + tState.m_vOvershoot + tState.m_vBias * flBiasScale;
	Math::ClampAngles(vDesired);

	auto& tMotion = tState.m_tMotion;
	tMotion.m_vAngles = vFrom;
	AdvanceLegitView(tMotion, vDesired, tState.m_vGoalVelocity, flDt, flResponse, flMaxRate, flMaxAcceleration);
	Vec3 vWish = tMotion.m_vAngles;

	const Vec3 vTarget = pTarget->IsPlayer() ? pTarget->As<CTFPlayer>()->GetEyePosition() : pTarget->GetCenter();
	const float flDistance = std::max(vTarget.DistTo(pLocal->GetShootPos()), 40.f);
	const float flAngularSize = Math::Rad2Deg(std::atan2(24.f, flDistance));
	const float flTolerance = std::max(FireTolerance.Value * Math::Lerp(1.5f, 0.7f, flSkill), flAngularSize * 0.45f);
	const float flFireTolerance = bZoomed ? std::max(flTolerance * 0.5f, flAngularSize * 0.4f) : flTolerance;
	const bool bAligned = Math::CalcFov(vWish, vToAngle) <= flFireTolerance && IsLegitShotClear(pLocal, pTarget, vWish);
	if (bAligned)
	{
		if (tState.m_flFireAt <= 0.f)
			tState.m_flFireAt = flNow + std::max(TriggerDelay.Value, 0.f) * SDK::StdRandomFloat(0.7f, 1.4f);
	}
	else
		tState.m_flFireAt = 0.f;

	tState.m_bReady = bAligned && flNow >= tState.m_flFireAt;
	if (vWish.DeltaAngle(vFrom).Length2DSqr() > 0.0001f)
		G::AimbotSteering = true;
	pCmd->viewangles = vWish;
	I::EngineClient->SetViewAngles(vWish);
}

bool CBotUtils::IsLegitAimReady(int iTarget) const
{
	if (m_tLegitAim.m_iTarget != iTarget || !m_tLegitAim.m_bReady || m_tLegitAim.m_bSecondary != F::Aimbot.m_bRunningSecondary)
		return false;
	const int iCommand = G::CurrentUserCmd ? G::CurrentUserCmd->command_number : -1;
	return m_tLegitAim.m_iLastCommand == iCommand;
}

bool CBotUtils::IsLegitAimActive() const
{
	const float flSinceSeen = I::GlobalVars->curtime - m_tLegitAim.m_flLastSeen;
	return Vars::Aimbot::General::AimType.Value == Vars::Aimbot::General::AimTypeEnum::LegitForBots
		&& m_tLegitAim.m_bReacted && flSinceSeen >= 0.f && flSinceSeen <= 0.25f;
}

void CBotUtils::LockLegitAim(int iTarget, int iTicks)
{
	if (m_tLegitAim.m_iTarget != iTarget || m_tLegitAim.m_bSecondary != F::Aimbot.m_bRunningSecondary)
		return;
	m_tLegitAim.m_flCommitUntil = I::GlobalVars->curtime + std::max(iTicks, 1) * I::GlobalVars->interval_per_tick;
	m_tLegitAim.m_flReactUntil = 0.f;
}

void CBotUtils::LookLegit(CTFPlayer* pLocal, CUserCmd* pCmd, const Vec3& vDest, bool bSilent, bool bFocus)
{
	if (!pLocal || !pCmd)
		return;
	auto& tState = m_tLLAP;
	if (tState.m_iLastCommand == pCmd->command_number)
		return;

	auto& tMotion = tState.m_tMotion;
	const float flNow = I::GlobalVars->curtime;
	const float flTick = I::GlobalVars->interval_per_tick;
	const float flElapsed = flNow - tMotion.m_flLastTime;
	const bool bAimPriority = SmoothAimHasPriority();
	const bool bRestart = !tMotion.m_bInitialized || tState.m_bSilent != bSilent
		|| tState.m_iLastCommand != pCmd->command_number - 1 || flElapsed < 0.f || flElapsed > 0.25f;
	if (bRestart || bAimPriority)
	{
		tMotion.m_vAngles = bSilent ? pCmd->viewangles : I::EngineClient->GetViewAngles();
		Math::ClampAngles(tMotion.m_vAngles);
		tMotion.m_vVelocity = {};
		tState.m_vIdleDirection = {};
		tState.m_vGlanceGoal = {};
		tState.m_bGlancing = false;
		tState.m_flNextGlance = 0.f;
	}
	tMotion.m_bInitialized = !bAimPriority;
	tMotion.m_flLastTime = flNow;
	tState.m_iLastCommand = pCmd->command_number;
	tState.m_bSilent = bSilent;
	if (bAimPriority)
	{
		m_vLastAngles = tMotion.m_vAngles;
		return;
	}
	const float flDt = bRestart ? flTick : std::clamp(flElapsed, 0.f, std::max(flTick * 4.f, 0.05f));

	const Vec3 vVelocity = pLocal->m_vecVelocity();
	const Vec3 vOrigin = pLocal->GetAbsOrigin();
	const Vec3 vEye = pLocal->GetEyePosition();
	const Vec3 vPathDelta = vDest.IsZero() ? Vec3{} : vDest - vOrigin;
	const bool bHasPathTarget = !vDest.IsZero() && vPathDelta.Length2D() > 24.f;
	const bool bMoving = vVelocity.Length2D() > 24.f;
	if (bHasPathTarget || bMoving)
		tState.m_vIdleDirection = {};
	else if (tState.m_vIdleDirection.IsZero())
	{
		Vec3 vViewForward;
		Math::AngleVectors(tMotion.m_vAngles, &vViewForward);
		tState.m_vIdleDirection = GetFlatDirection({}, vViewForward);
	}
	const Vec3 vPathDirection = GetFlatDirection(vPathDelta, bMoving ? vVelocity : tState.m_vIdleDirection);
	const bool bAllowSteep = !pLocal->OnSolid() || (!vDest.IsZero() && std::fabs(vDest.z - vOrigin.z) > 48.f) || std::fabs(vVelocity.z) > 120.f;
	auto pWeaponEntity = pLocal->m_hActiveWeapon().Get();
	auto pWeapon = pWeaponEntity ? pWeaponEntity->As<CTFWeaponBase>() : nullptr;
	auto pMedigun = pWeapon && pWeapon->GetWeaponID() == TF_WEAPON_MEDIGUN ? pWeapon->As<CWeaponMedigun>() : nullptr;
	CBaseEntity* pHealingTarget = pMedigun ? pMedigun->m_hHealingTarget().Get() : nullptr;
	if (tState.m_flNextGlance <= 0.f)
		tState.m_flNextGlance = flNow + SDK::RandomFloat(2.8f, 5.6f);

	auto pClientTarget = tState.m_iTarget > 0 ? I::ClientEntityList->GetClientEntity(tState.m_iTarget) : nullptr;
	CBaseEntity* pTarget = pClientTarget ? pClientTarget->As<CBaseEntity>() : nullptr;
	bool bTargetAlive = pTarget && (pTarget->IsPlayer()
		? pTarget->As<CTFPlayer>()->IsAlive()
		: pTarget->IsBuilding() && pTarget->As<CBaseObject>()->m_iHealth() > 0);
	if (!bTargetAlive)
	{
		pTarget = nullptr;
		tState.m_bTargetValid = false;
		tState.m_iTarget = -1;
	}
	if (!Vars::Aimbot::General::LegitForBots::ReactToEnemies.Value)
	{
		pTarget = nullptr;
		tState.m_bTargetValid = false;
		tState.m_iTarget = -1;
		tState.m_flTargetSeen = 0.f;
		tState.m_vLastSeenPoint = {};
		tState.m_flTargetScore = 0.f;
	}
	else if (pTarget && (pTarget->IsDormant()
		|| pTarget->IsPlayer() && pTarget != pHealingTarget && ShouldTarget(pLocal, pWeapon, pTarget->entindex()) != ShouldTargetEnum::Target
		|| pTarget->IsBuilding() && ShouldTargetBuilding(pLocal, pTarget->entindex()) != ShouldTargetEnum::Target))
	{
		pTarget = nullptr;
		tState.m_bTargetValid = false;
	}

	if (pTarget)
	{
		tState.m_vTargetPoint = GetLegitActorPoint(pTarget);
		tState.m_bTargetValid = SDK::VisPos(pLocal, pTarget, vEye, tState.m_vTargetPoint);
		if (tState.m_bTargetValid)
		{
			tState.m_flTargetSeen = flNow;
			tState.m_vLastSeenPoint = tState.m_vTargetPoint;
		}
	}
	else
		tState.m_bTargetValid = false;

	if (flNow >= tState.m_flNextTargetScan)
	{
		float flCandidateScore = 0.f;
		CBaseEntity* pCandidate = FindLegitAttention(pLocal, pWeapon, pHealingTarget, vEye, vOrigin, vPathDirection, bHasPathTarget, bAllowSteep, &flCandidateScore);
		const bool bImportant = flCandidateScore > tState.m_flTargetScore + 1.5f;
		if (pCandidate && pCandidate->entindex() == tState.m_iTarget)
			tState.m_flTargetScore = flCandidateScore;
		if (pCandidate && (pCandidate->entindex() != tState.m_iTarget || !tState.m_bTargetValid)
			&& (!tState.m_bTargetValid || flNow >= tState.m_flTargetDwell || bImportant))
		{
			const int iPrevious = tState.m_iTarget;
			tState.m_iTarget = pCandidate->entindex();
			tState.m_vTargetPoint = GetLegitActorPoint(pCandidate);
			tState.m_flTargetSeen = flNow;
			tState.m_flTargetScore = flCandidateScore;
			tState.m_flTargetDwell = flNow + SDK::RandomFloat(0.55f, 1.2f);
			const bool bImmediate = flNow - pLocal->m_flLastDamageTime() < 0.5f;
			tState.m_flReactionEnd = flNow + GetLegitReactionTime() * (bImmediate ? 0.55f : 1.f);
			tState.m_vLastSeenPoint = tState.m_vTargetPoint;
			tState.m_bTargetValid = true;
			if (iPrevious != tState.m_iTarget)
				tState.m_vGlanceGoal = {};
		}
		tState.m_flNextTargetScan = flNow + SDK::RandomFloat(0.1f, 0.18f);
	}

	if (!Vars::Aimbot::General::LegitForBots::ReactToThreats.Value)
	{
		tState.m_iThreat = -1;
		tState.m_vThreatPoint = {};
		tState.m_flThreatUntil = 0.f;
	}
	else
	{
		if (tState.m_iThreat > 0)
		{
			auto pClientThreat = I::ClientEntityList->GetClientEntity(tState.m_iThreat);
			CBaseEntity* pThreat = pClientThreat ? pClientThreat->As<CBaseEntity>() : nullptr;
			if (!pThreat || pThreat->IsDormant() || flNow >= tState.m_flThreatUntil)
			{
				tState.m_iThreat = -1;
				tState.m_vThreatPoint = {};
				tState.m_flThreatUntil = 0.f;
			}
			else
				tState.m_vThreatPoint = pThreat->GetAbsOrigin();
		}
		if (flNow >= tState.m_flNextThreatScan)
		{
			if (auto pThreat = FindLegitThreat(pLocal, vEye))
			{
				tState.m_iThreat = pThreat->entindex();
				tState.m_vThreatPoint = pThreat->GetAbsOrigin();
				tState.m_flThreatUntil = flNow + 0.32f;
			}
			tState.m_flNextThreatScan = flNow + SDK::RandomFloat(0.11f, 0.18f);
		}
	}

	const bool bTargetMemory = !tState.m_bTargetValid && !tState.m_vLastSeenPoint.IsZero()
		&& flNow - tState.m_flTargetSeen <= Vars::Aimbot::General::LegitForBots::TargetMemory.Value;
	if (!tState.m_bTargetValid && !bTargetMemory)
	{
		tState.m_iTarget = -1;
		tState.m_vLastSeenPoint = {};
		tState.m_flTargetScore = 0.f;
	}

	bool bActorFocus = pTarget && tState.m_bTargetValid && flNow >= tState.m_flReactionEnd;
	bool bMemoryFocus = !bActorFocus && bTargetMemory && flNow >= tState.m_flReactionEnd;
	const bool bThreatFocus = Vars::Aimbot::General::LegitForBots::ReactToThreats.Value && flNow < tState.m_flThreatUntil;

	Vec3 vLook = GetLegitLookPoint(pLocal, vEye, vOrigin, vDest, vPathDirection, bAllowSteep);

	if (bThreatFocus)
		vLook = tState.m_vThreatPoint;
	else if (bFocus && !vDest.IsZero())
		vLook = vDest;
	else if (bActorFocus)
		vLook = tState.m_vTargetPoint;
	else if (bMemoryFocus)
		vLook = tState.m_vLastSeenPoint;

	if (!bThreatFocus && !bActorFocus && !bMemoryFocus && !bFocus)
	{
		if (tState.m_bGlancing)
		{
			if (flNow >= tState.m_flGlanceUntil)
			{
				tState.m_bGlancing = false;
				tState.m_vGlanceGoal = {};
				tState.m_flNextGlance = flNow + SDK::RandomFloat(2.8f, 5.6f);
			}
		}
		else if (Vars::Aimbot::General::LegitForBots::IdleScanning.Value && flNow >= tState.m_flNextGlance)
		{
			tState.m_bGlancing = true;
			tState.m_flGlanceUntil = flNow + SDK::RandomFloat(0.32f, 0.68f);
			if (!tState.m_vOpening.IsZero() && flNow < tState.m_flOpeningUntil && SDK::RandomInt(0, 9) < 6)
			{
				const Vec3 vOpenDelta = Math::CalcAngle(vEye, tState.m_vOpening).DeltaAngle(Math::CalcAngle(vEye, vLook));
				tState.m_vGlanceGoal = {
					std::clamp(vOpenDelta.x * 0.7f, -6.f, 6.f),
					std::clamp(vOpenDelta.y * 0.8f, -26.f, 26.f),
					0.f
				};
			}
			else
			{
				tState.m_vGlanceGoal = {
					SDK::RandomFloat(-2.5f, 3.5f),
					SDK::RandomFloat(7.f, 19.f) * (SDK::RandomInt(0, 1) ? 1.f : -1.f),
					0.f
				};
			}
		}
	}
	else
	{
		tState.m_bGlancing = false;
		tState.m_vGlanceGoal = {};
	}
	tState.m_flPhase += flDt * std::clamp(0.7f + vVelocity.Length2D() / 360.f, 0.7f, 1.7f);
	if (tState.m_flPhase > 8192.f)
		tState.m_flPhase = std::fmod(tState.m_flPhase, 8192.f);
	const float flMicroScale = bActorFocus ? 0.12f : 0.35f;
	const Vec3 vMicro = {
		std::sin(tState.m_flPhase * 0.43f) * 0.45f * flMicroScale,
		std::sin(tState.m_flPhase * 0.29f + 1.8f) * 0.65f * flMicroScale,
		0.f
	};

	Vec3 vDesired = Math::CalcAngle(vEye, vLook);
	vDesired += tState.m_vGlanceGoal + vMicro;
	Math::ClampAngles(vDesired);
	vDesired.x = std::clamp(vDesired.x, (bThreatFocus || bActorFocus) ? -70.f : -35.f, (bThreatFocus || bActorFocus) ? 70.f : 30.f);

	const float flBaseSpeed = static_cast<float>(Vars::Misc::Movement::BotUtils::LookAtPathSpeed.Value);
	const float flSpeedScale = bThreatFocus ? 1.7f : bActorFocus ? 1.3f : bFocus ? 1.45f : 1.f;
	const float flMaxRate = std::max(flBaseSpeed * flSpeedScale * 14.f, 140.f);
	const float flResponse = std::clamp(12.f + flMaxRate / 70.f, 14.f, 22.f);
	AdvanceLegitView(tMotion, vDesired, {}, flDt, flResponse, flMaxRate, flMaxRate * 8.f);
	Vec3 vWish = tMotion.m_vAngles;

	m_vDebugLook = vLook;
	m_flDebugLookExpire = flNow + 0.1f;
	pCmd->viewangles = vWish;
	if (!bSilent)
		I::EngineClient->SetViewAngles(vWish);
	m_vLastAngles = vWish;
}

void CBotUtils::InvalidateLLAP()
{
	const Vec3 vAngles = I::EngineClient ? I::EngineClient->GetViewAngles() : Vec3{};
	m_tLLAP = {};
	m_vLastAngles = vAngles;
}

static void RefreshAutoCache(std::unordered_map<int, bool>& mCache, bool& bClearNext)
{
	if (!Vars::Misc::Movement::BotUtils::AutoScopeUseCachedResults.Value)
		bClearNext = true;

	if (bClearNext)
	{
		mCache.clear();
		bClearNext = false;
	}
	else if (!mCache.empty())
		bClearNext = true;
}

static bool GetAutoViewOrigin(CTFPlayer* pLocal, Vector& vOut)
{
	CNavArea* pArea = nullptr;
	const auto& vCrumbs = F::NavEngine.GetCrumbs();
	if (vCrumbs.size() > 4)
		pArea = vCrumbs[4].m_pNavArea;
	if (!pArea)
		pArea = F::NavEngine.FindClosestNavArea(pLocal->GetAbsOrigin());
	if (!pArea)
		return false;

	vOut = pArea->m_vCenter;
	vOut.z += PLAYER_JUMP_HEIGHT;
	return true;
}

static bool IsAutoTargetVisible(const Vector& vLocalOrigin, const Vector& vFrom, const Vec3& vTo)
{
	CTraceFilterWorldAndPropsOnly filter = {};
	CGameTrace trace = {};
	SDK::Trace(Vector(vLocalOrigin.x, vLocalOrigin.y, vLocalOrigin.z + PLAYER_JUMP_HEIGHT), vTo, MASK_SHOT | CONTENTS_GRATE, &filter, &trace);
	if (trace.fraction == 1.0f)
		return true;

	SDK::Trace(vFrom, vTo, MASK_SHOT | CONTENTS_GRATE, &filter, &trace);
	return trace.fraction == 1.0f;
}

static std::vector<std::pair<CBaseEntity*, float>> GatherAutoTargets(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, bool bSkipInvulnerable)
{
	std::vector<std::pair<CBaseEntity*, float>> vTargets;
	const Vector vLocalOrigin = pLocal->GetAbsOrigin();

	for (auto pEnemy : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
	{
		if (pEnemy->IsDormant())
			continue;
		if (bSkipInvulnerable && pEnemy->As<CTFPlayer>()->IsInvulnerable())
			continue;
		if (F::BotUtils.ShouldTarget(pLocal, pWeapon, pEnemy->entindex()) != ShouldTargetEnum::Target)
			continue;
		vTargets.emplace_back(pEnemy, pEnemy->GetAbsOrigin().DistToSqr(vLocalOrigin));
	}

	for (auto pBuilding : H::Entities.GetGroup(EntityEnum::BuildingEnemy))
	{
		if (pBuilding->IsDormant())
			continue;
		if (F::BotUtils.ShouldTargetBuilding(pLocal, pBuilding->entindex()) != ShouldTargetEnum::Target)
			continue;
		vTargets.emplace_back(pBuilding, pBuilding->GetAbsOrigin().DistToSqr(vLocalOrigin));
	}

	std::sort(vTargets.begin(), vTargets.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
	return vTargets;
}

template <class FnEngage>
static void ScanAutoTargets(const std::vector<std::pair<CBaseEntity*, float>>& vTargets, const Vector& vLocalOrigin, const Vector& vFrom,
	std::unordered_map<int, bool>& mCache, bool bMoveSim, bool bLinearPredict, int iMaxTicks, FnEngage&& Engage)
{
	const bool bUseCache = Vars::Misc::Movement::BotUtils::AutoScopeUseCachedResults.Value;
	auto CheckVisibility = [&](const Vec3& vTo, int iEntIndex) -> bool
		{
			const bool bHit = IsAutoTargetVisible(vLocalOrigin, vFrom, vTo);
			if (iEntIndex != -1)
				mCache[iEntIndex] = bHit;
			if (bHit)
				Engage();
			return bHit;
		};

	MoveStorage tStorage{};
	for (auto [pEntity, _] : vTargets)
	{
		const int iEntIndex = bUseCache ? pEntity->entindex() : -1;
		if (const auto it = mCache.find(iEntIndex); it != mCache.end())
		{
			if (!it->second)
				continue;
			Engage();
			return;
		}

		Vector vCurrent = pEntity->GetAbsOrigin();
		vCurrent.z += PLAYER_JUMP_HEIGHT;
		if (CheckVisibility(vCurrent, iEntIndex))
			return;

		if ((!bMoveSim && !bLinearPredict) || !pEntity->IsPlayer())
			continue;

		auto pPlayer = pEntity->As<CTFPlayer>();
		Vector vPredicted;
		if (bMoveSim)
		{
			if (!F::MoveSim.Initialize(pPlayer, tStorage, false) || tStorage.m_bFailed)
				continue;
			for (int i = 0; i < iMaxTicks; i++)
				F::MoveSim.RunTick(tStorage);
			vPredicted = tStorage.m_vPredictedOrigin;
		}
		else
			vPredicted = pPlayer->GetAbsOrigin() + pPlayer->GetAbsVelocity() * TICKS_TO_TIME(iMaxTicks);

		auto pTargetNav = F::NavEngine.FindClosestNavArea(vPredicted, false);
		if (!pTargetNav)
			continue;

		Vector vTo = pTargetNav->m_vCenter;
		if (!pPlayer->OnSolid() && vTo.DistToSqr(vPredicted) >= 400.f * 400.f)
			vTo = vPredicted;
		vTo.z += PLAYER_JUMP_HEIGHT;
		if (CheckVisibility(vTo, iEntIndex))
			return;
	}
}

void CBotUtils::AutoScope(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	const int iWeaponID = pWeapon->GetWeaponID();
	const bool bIsClassic = iWeaponID == TF_WEAPON_SNIPERRIFLE_CLASSIC;
	if (!Vars::Misc::Movement::BotUtils::AutoScope.Value
		|| iWeaponID != TF_WEAPON_SNIPERRIFLE && !bIsClassic && iWeaponID != TF_WEAPON_SNIPERRIFLE_DECAP)
	{
		m_bScopeKeep = false;
		m_mAutoScopeCache.clear();
		return;
	}

	RefreshAutoCache(m_mAutoScopeCache, m_bScopeClearCache);

	if (bIsClassic)
	{
		if (m_bScopeKeep)
		{
			pCmd->buttons |= IN_ATTACK;
			if (m_tScopeTimer.Check(Vars::Misc::Movement::BotUtils::AutoScopeCancelTime.Value))
				pCmd->buttons |= IN_JUMP;
		}
		if (!pLocal->OnSolid() && !(pCmd->buttons & IN_ATTACK))
			m_bScopeKeep = false;
	}
	else if (m_bScopeKeep && pLocal->InCond(TF_COND_ZOOMED) && m_tScopeTimer.Check(Vars::Misc::Movement::BotUtils::AutoScopeCancelTime.Value))
	{
		m_bScopeKeep = false;
		pCmd->buttons |= IN_ATTACK2;
		return;
	}

	Vector vFrom;
	if (!GetAutoViewOrigin(pLocal, vFrom))
		return;

	const auto vEnemiesSorted = GatherAutoTargets(pLocal, pWeapon, false);
	if (vEnemiesSorted.empty())
		return;

	auto Engage = [&]
		{
			if (bIsClassic)
				pCmd->buttons |= IN_ATTACK;
			else if (!pLocal->InCond(TF_COND_ZOOMED) && !(pCmd->buttons & IN_ATTACK2))
				pCmd->buttons |= IN_ATTACK2;

			m_tScopeTimer.Update();
			m_bScopeKeep = true;
		};

	const bool bMoveSim = Vars::Misc::Movement::BotUtils::AutoScope.Value == Vars::Misc::Movement::BotUtils::AutoScopeEnum::MoveSim;
	ScanAutoTargets(vEnemiesSorted, pLocal->GetAbsOrigin(), vFrom, m_mAutoScopeCache, bMoveSim, !bMoveSim, TIME_TO_TICKS(0.5f), Engage);
}

void CBotUtils::AutoRev(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	if (!pLocal || !pWeapon || pWeapon->GetWeaponID() != TF_WEAPON_MINIGUN || pLocal->m_iClass() != TF_CLASS_HEAVY || !pWeapon->HasAmmo())
	{
		m_bRevKeep = false;
		m_mAutoRevCache.clear();
		return;
	}

	RefreshAutoCache(m_mAutoRevCache, m_bRevClearCache);

	if (m_bRevKeep)
	{
		if (m_tRevTimer.Check(Vars::Misc::Movement::BotUtils::AutoScopeCancelTime.Value))
			m_bRevKeep = false;
		else
		{
			pCmd->buttons |= IN_ATTACK2;
			return;
		}
	}

	Vector vFrom;
	if (!GetAutoViewOrigin(pLocal, vFrom))
		return;

	const auto vTargetsSorted = GatherAutoTargets(pLocal, pWeapon, true);
	if (vTargetsSorted.empty())
		return;

	auto Engage = [&]
		{
			pCmd->buttons |= IN_ATTACK2;
			m_tRevTimer.Update();
			m_bRevKeep = true;
		};

	const bool bMoveSim = Vars::Misc::Movement::BotUtils::AutoScope.Value == Vars::Misc::Movement::BotUtils::AutoScopeEnum::MoveSim;
	ScanAutoTargets(vTargetsSorted, pLocal->GetAbsOrigin(), vFrom, m_mAutoRevCache, bMoveSim, false, TIME_TO_TICKS(0.4f), Engage);
}

namespace NavRuntime
{
	bool IsMovementLocked(CTFPlayer* pLocal)
	{
		if (!pLocal || !pLocal->IsAlive())
			return true;

		if (pLocal->m_fFlags() & FL_FROZEN)
			return true;

		if (pLocal->InCond(TF_COND_FREEZE_INPUT))
			return true;

		if (F::ZIController.IsSpawning(pLocal))
			return true;

		if (pLocal->InCond(TF_COND_STUNNED) && (pLocal->m_iStunFlags() & TF_STUN_CONTROLS))
			return true;

		if (pLocal->IsTaunting() && !pLocal->m_bAllowMoveDuringTaunt())
			return true;

		if (F::VSHController.IsMovementHeld())
			return true;

		const auto pGameRules = I::TFGameRules();
		if (!pGameRules)
			return false;

		if (pGameRules->m_bPlayingMannVsMachine())
			return false;

		const int iRoundState = pGameRules->m_iRoundState();
		if (iRoundState == GR_STATE_PREROUND && !Vars::Misc::Movement::NavEngine::PathInSetup.Value)
			return true;

		return false;
	}

	bool IsMinigunJumpLocked(CTFWeaponBase* pWeapon, CUserCmd* pCmd)
	{
		if (!pWeapon || pWeapon->GetWeaponID() != TF_WEAPON_MINIGUN)
			return false;

		return pWeapon->As<CTFMinigun>()->m_iWeaponState() != AC_STATE_IDLE || (pCmd && (pCmd->buttons & IN_ATTACK2));
	}

	bool CanUseNavJump(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
	{
		if (!pLocal)
			return false;
		if (!pWeapon || pLocal->m_fFlags() & FL_INWATER)
			return true;

		if (IsMinigunJumpLocked(pWeapon, G::LastUserCmd))
			return false;

		return pWeapon->GetWeaponID() != TF_WEAPON_COMPOUND_BOW || pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime() <= 0.f;
	}
}
