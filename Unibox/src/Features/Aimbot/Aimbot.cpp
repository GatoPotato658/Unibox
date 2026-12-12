#include "Aimbot.h"
#include "../../Utils/Profiler/Profiler.h"

#include "AimbotHitscan/AimbotHitscan.h"
#include "AimbotProjectile/AimbotProjectile.h"
#include "AimbotMelee/AimbotMelee.h"
#include "AutoDetonate/AutoDetonate.h"
#include "AutoAirblast/AutoAirblast.h"
#include "AutoHeal/AutoHeal.h"
#include "AutoRocketJump/AutoRocketJump.h"
#include "../Misc/Misc.h"
#include "../Visuals/Visuals.h"
#include "../AntiCheatCompatibility/AntiCheatCompatibility.h"
#include "../ImGui/IndicatorPanel.h"

bool CAimbot::ShouldRun(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	if (!pWeapon || !pLocal->CanAttack()
		|| (pWeapon->GetWeaponID() != TF_WEAPON_PASSTIME_GUN || !pLocal->m_bHasPasstimeBall()) && !SDK::AttribHookValue(1, "mult_dmg", pWeapon)
		|| pCmd->weaponselect)
		return false;

	return true;
}

float CAimbot::GetSmoothStrength(const Vec3& vCurAngle, const Vec3& vToAngle) const
{
	float flStrength = std::clamp(Vars::Aimbot::General::AssistStrength.Value / 100.f, 0.f, 1.f);
	if (!flStrength)
		return 0.f;

	float flAimFOV = std::max(Vars::Aimbot::General::AimFOV.Value, 1.f);
	float flFovRatio = std::clamp(Math::CalcFov(vCurAngle, vToAngle) / flAimFOV, 0.f, 1.f);
	float flCloseRatio = 1.f - flFovRatio;
	float flCurve = 1.f;

	switch (Vars::Aimbot::General::SmoothCurve.Value)
	{
	case Vars::Aimbot::General::SmoothCurveEnum::FastStart:
		flCurve = 1.f - flCloseRatio * flCloseRatio;
		break;
	case Vars::Aimbot::General::SmoothCurveEnum::FastEnd:
		flCurve = 1.f - flFovRatio * flFovRatio;
		break;
	case Vars::Aimbot::General::SmoothCurveEnum::SlowStart:
		flCurve = flCloseRatio * flCloseRatio;
		break;
	case Vars::Aimbot::General::SmoothCurveEnum::SlowEnd:
		flCurve = flFovRatio * flFovRatio;
		break;
	}

	const float flCurveAmount = std::clamp(Vars::Aimbot::General::SmoothCurveAmount.Value / 100.f, 0.f, 2.f);
	flCurve = 1.f - (1.f - flCurve) * flCurveAmount;

	float flVelocityScale = 1.f;
	if (Vars::Aimbot::General::AimType.Value == Vars::Aimbot::General::AimTypeEnum::SmoothVelocity && G::AimTarget.m_iEntIndex > 0)
	{
		if (auto pTarget = I::ClientEntityList->GetClientEntity(G::AimTarget.m_iEntIndex)->As<CBaseEntity>())
		{
			const float flSpeed = pTarget->GetAbsVelocity().Length2D();
			const float flSpeedRatio = std::clamp(flSpeed / 320.f, 0.f, 1.75f);
			flVelocityScale = std::clamp(0.65f + flSpeedRatio * 0.4f, 0.35f, 1.35f);
		}
	}

	return std::clamp(flStrength * std::clamp(flCurve, 0.05f, 1.f) * flVelocityScale, 0.f, 1.f);
}

void CAimbot::RunAimbot(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd, bool bSecondaryType)
{
	m_bRunningSecondary = bSecondaryType;
	EWeaponType eWeaponType = !m_bRunningSecondary ? G::PrimaryWeaponType : G::SecondaryWeaponType;

	bool bOriginal = G::CanPrimaryAttack;
	if (m_bRunningSecondary)
		G::CanPrimaryAttack = G::CanSecondaryAttack;

	switch (eWeaponType)
	{
	case EWeaponType::HITSCAN: { PERF_SCOPE("Aimbot.Hitscan"); F::AimbotHitscan.Run(pLocal, pWeapon, pCmd); break; }
	case EWeaponType::PROJECTILE: { PERF_SCOPE("Aimbot.Projectile"); F::AimbotProjectile.Run(pLocal, pWeapon, pCmd); break; }
	case EWeaponType::MELEE: { PERF_SCOPE("Aimbot.Melee"); F::AimbotMelee.Run(pLocal, pWeapon, pCmd); break; }
	}

	if (m_bRunningSecondary)
		G::CanPrimaryAttack = bOriginal;
}

void CAimbot::RunMain(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	PERF_SCOPE("Aimbot.RunMain");
	F::AimbotProjectile.ResetMainSearch();

	if (F::AimbotProjectile.m_iLastTickCancel)
	{
		pCmd->weaponselect = F::AimbotProjectile.m_iLastTickCancel;
		F::AimbotProjectile.m_iLastTickCancel = 0;
	}

	m_eRanType = EWeaponType::UNKNOWN;
	if (abs(G::AimTarget.m_iTickCount - I::GlobalVars->tickcount) > G::AimTarget.m_iDuration)
		G::AimTarget = {};
	if (abs(G::AimPoint.m_iTickCount - I::GlobalVars->tickcount) > G::AimPoint.m_iDuration)
		G::AimPoint = {};

	F::AutoRocketJump.Run(pLocal, pWeapon, pCmd);
	if (F::AutoRocketJump.IsRunning())
		return;
	if (F::AimbotProjectile.RunZombieAbility(pLocal, pWeapon, pCmd))
		return;
	if (!ShouldRun(pLocal, pWeapon, pCmd))
		return;

	F::AutoDetonate.Run(pLocal, pCmd);
	F::AutoAirblast.Run(pLocal, pWeapon, pCmd);
	{ PERF_SCOPE("AutoHeal.Run"); F::AutoHeal.Run(pLocal, pWeapon, pCmd); }

	auto iWeaponID = pWeapon->GetWeaponID();
	if (iWeaponID == TF_WEAPON_PASSTIME_GUN)
	{
		F::AimbotProjectile.RunPasstime(pLocal, pWeapon, pCmd);
		return;
	}
	if (iWeaponID == TF_WEAPON_LASER_POINTER ||
		iWeaponID == TF_WEAPON_MECHANICAL_ARM)
	{
		RunAimbot(pLocal, pWeapon, pCmd, true);
		if (F::AimbotProjectile.m_iAimLock == 0)
			RunAimbot(pLocal, pWeapon, pCmd);
	}
	else
	{
		RunAimbot(pLocal, pWeapon, pCmd);
		RunAimbot(pLocal, pWeapon, pCmd, true);
	}

	
	if (m_eRanType == EWeaponType::UNKNOWN && (!Vars::Aimbot::General::AimType.Value || (G::CanPrimaryAttack || G::CanSecondaryAttack) && (!(pCmd->buttons & IN_ATTACK) || (iWeaponID != TF_WEAPON_COMPOUND_BOW && iWeaponID != TF_WEAPON_PIPEBOMBLAUNCHER && iWeaponID != TF_WEAPON_CANNON))) || pWeapon->GetWeaponID() == TF_WEAPON_GRAPPLINGHOOK)
		F::AimbotProjectile.RunGrapplingHook(pLocal, pWeapon, pCmd);
}

void CAimbot::Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	F::ProjProfiler.Update();

	{ PERF_SCOPE("Aimbot.Store"); Store(false); }

	G::AimbotSteering = false;

	RunMain(pLocal, pWeapon, pCmd);

#ifndef TEXTMODE
	if (!F::AutoRocketJump.IsRunning() && (G::PrimaryWeaponType == EWeaponType::PROJECTILE || G::SecondaryWeaponType == EWeaponType::PROJECTILE))
		{ PERF_SCOPE("Aimbot.ProjectilePreview"); F::AimbotProjectile.RunPreview(pLocal, pWeapon); }
#endif

	if ((G::Attacking = SDK::IsAttacking(pLocal, pWeapon, pCmd, true)) == 1 
		&& m_eRanType == EWeaponType::UNKNOWN 
		&& !F::AntiCheatCompatibility.Active() 
		&& pLocal->IsAlive() && !pLocal->IsAGhost() && !pLocal->InCond(TF_COND_HALLOWEEN_KART))
	{
		if (G::PrimaryWeaponType == EWeaponType::HITSCAN)
			{ PERF_SCOPE("Hitscan.BacktrackToCrosshair"); F::AimbotHitscan.BacktrackToCrosshair(pLocal, pWeapon, pCmd); }
		else if (G::PrimaryWeaponType == EWeaponType::MELEE)
			{ PERF_SCOPE("Melee.BacktrackToCrosshair"); F::AimbotMelee.BacktrackToCrosshair(pLocal, pWeapon, pCmd); }
	}
}

void CAimbot::CacheDrawInfo(CTFPlayer* pLocal)
{
	if (!pLocal || !Vars::Aimbot::General::FOVCircle.Value || !Vars::Colors::FOVCircle.Value.a || !pLocal->CanAttack(false))
		return m_tDrawCache.Set(FovCircle_t{});

	auto pWeapon = H::Entities.GetWeapon();
	if (pWeapon && !SDK::AttribHookValue(1, "mult_dmg", pWeapon))
		return m_tDrawCache.Set(FovCircle_t{});

	if (Vars::Aimbot::General::AimFOV.Value >= 90.f)
		return m_tDrawCache.Set(FovCircle_t{});

	float flRadius = tanf(Math::Deg2Rad(Vars::Aimbot::General::AimFOV.Value)) / tanf(Math::Deg2Rad(G::FOV) / 2) * float(H::Draw.m_nScreenW) * (4.f / 6.f) / (16.f / 9.f);
	m_tDrawCache.Set(FovCircle_t{ true, flRadius, H::Draw.m_nScreenW / 2.f, H::Draw.m_nScreenH / 2.f, Vars::Colors::FOVCircle.Value });
}

void CAimbot::Draw(ImDrawList* pDrawList)
{
	const auto pCache = m_tDrawCache.Get();
	if (!pDrawList || !pCache->m_bValid || pCache->m_flRadius <= 0.f)
		return;

	const ImVec2 vCenter = { pCache->m_flX, pCache->m_flY };
	pDrawList->AddCircle(vCenter, pCache->m_flRadius + 1.f, ColorToU32(Color_t(0, 0, 0, byte(pCache->m_tColor.a * 0.5f))), 72, std::max(H::Draw.IndicatorScale(1.4f), 1.f));
	pDrawList->AddCircle(vCenter, pCache->m_flRadius, ColorToU32(pCache->m_tColor), 72, std::max(H::Draw.IndicatorScale(1.2f), 1.f));
}

void CAimbot::Store(CBaseEntity* pEntity, size_t iSize)
{
	if (!Vars::Visuals::Prediction::RealPath.Value)
		return;

	if (!pEntity->IsPlayer())
		return;

	auto pResource = H::Entities.GetResource();
	if (!pResource)
		return;

	int iUserID = pResource->m_iUserID(pEntity->entindex());
	float flDuration = Vars::Visuals::Prediction::PlayerDrawDuration.Value ? Vars::Visuals::Prediction::PlayerDrawDuration.Value : 5.f;
	m_mRealPaths[iUserID] = {
		{ { pEntity->m_vecOrigin() }, I::GlobalVars->curtime + flDuration, Color_t(), Vars::Visuals::Prediction::RealPath.Value },
		iSize
	};
}

void CAimbot::Store(bool bFrameStageNotify)
{
	if (!Vars::Visuals::Prediction::RealPath.Value)
		return;

	int iLag = 1;
	if (bFrameStageNotify)
	{
		static int iStaticTickcount = I::GlobalVars->tickcount;
		iLag = I::GlobalVars->tickcount - iStaticTickcount;
		iStaticTickcount = I::GlobalVars->tickcount;
	}
	
	int iLocalIndex = I::EngineClient->GetLocalPlayer();
	for (auto itPath = m_mRealPaths.begin(); itPath != m_mRealPaths.end();)
	{
		auto& [iUserID, tPath] = *itPath;
		if (tPath.m_tPath.m_vPath.size() >= tPath.m_iSize || tPath.m_tPath.m_flTime < I::GlobalVars->curtime)
		{
			tPath.m_tPath.m_tColor = Vars::Colors::RealPath.Value;
			tPath.m_tPath.m_bZBuffer = true;
			if (tPath.m_tPath.m_tColor.a)
				G::PathStorage.push_back(tPath.m_tPath);

			tPath.m_tPath.m_tColor = Vars::Colors::RealPathIgnoreZ.Value;
			tPath.m_tPath.m_bZBuffer = false;
			if (tPath.m_tPath.m_tColor.a)
				G::PathStorage.push_back(tPath.m_tPath);

			itPath = m_mRealPaths.erase(itPath);
			continue;
		}

		int iIndex = I::EngineClient->GetPlayerForUserID(iUserID);
		if (bFrameStageNotify ? iIndex == iLocalIndex : iIndex != iLocalIndex)
		{
			++itPath;
			continue;
		}

		auto pPlayer = I::ClientEntityList->GetClientEntity(iIndex)->As<CTFPlayer>();
		if (pPlayer)
		{
			for (int i = 0; i < iLag; i++)
				tPath.m_tPath.m_vPath.push_back(pPlayer->m_vecOrigin());
		}
		++itPath;
	}
}
