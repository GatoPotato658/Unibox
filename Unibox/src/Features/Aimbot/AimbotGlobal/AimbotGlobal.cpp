#include "AimbotGlobal.h"

#include "../Aimbot.h"
#include "../../Players/PlayerUtils.h"
#include "../../Misc/NamedPipe/NamedPipe.h"
#include "../../Ticks/Ticks.h"
#include "../../EnginePrediction/EnginePrediction.h"
#include "../../NavBot/Jobs/NavBotJobs.h"
#include "../../Followbot/Followbot.h"
#include "../AutoHeal/AutoHeal.h"
#include "../AimbotProjectile/ProjProfiler.h"

inline int GetPriorityIdx(CTFWeaponBase* pWeapon)
{
	if (pWeapon->GetSlot() != SLOT_MELEE)
	{
		if (F::AutoHeal.m_iAutoSwitch)
			return F::AutoHeal.m_iTargetIdx;
	}

	return -1;
}

CrosshairRecord_t CAimbotGlobal::GetCrosshairRecord(CTFPlayer* pLocal, CBaseEntity* pTarget, const Vec3& vOrigin, const Vec3& vDirection, float flRange, const std::vector<TickRecord*>& vRecords)
{
	CrosshairRecord_t tBest = {};
	if (!pLocal || !pTarget || !pTarget->IsPlayer() || !std::isfinite(flRange) || flRange <= 0.f)
		return tBest;

	const float flDirectionLength = vDirection.Length();
	if (!std::isfinite(flDirectionLength) || flDirectionLength <= 0.000001f)
		return tBest;
	const Vec3 vUnitDirection = vDirection / flDirectionLength;

	const auto pSet = pTarget->As<CBaseAnimating>()->GetAimHitboxSet();
	if (!pSet || pSet->numhitboxes <= 0)
		return tBest;

	for (auto pRecord : vRecords)
	{
		if (!pRecord || !std::isfinite(pRecord->m_flModelScale) || pRecord->m_flModelScale <= 0.f)
			continue;

		for (int i = 0; i < pSet->numhitboxes; i++)
		{
			const auto pBox = pSet->pHitbox(i);
			if (!pBox || pBox->bone < 0 || pBox->bone >= MAXSTUDIOBONES)
				continue;

			float flDist = 0.f;
			if (!Math::RayToOBB(vOrigin, vUnitDirection, pBox->bbmin, pBox->bbmax, pRecord->m_aBones[pBox->bone], pRecord->m_flModelScale, &flDist)
				|| flDist > flRange || flDist >= tBest.m_flDist)
				continue;

			if (!SDK::VisPosWorld(pLocal, pTarget, vOrigin, vOrigin + vUnitDirection * (flDist + 0.1f)))
				continue;

			tBest.m_flDist = flDist;
			tBest.m_flSimTime = pRecord->m_flSimTime;
		}
	}

	return tBest;
}

std::vector<Target_t> CAimbotGlobal::ManageTargets(std::vector<Target_t>(*GetTargets)(CTFPlayer* pLocal, CTFWeaponBase* pWeapon), CTFPlayer* pLocal, CTFWeaponBase* pWeapon,
	int iMethod, int iMaxTargets)
{
	PROJ_ZONE(TargetSelect);

	auto vTargets = GetTargets(pLocal, pWeapon);
	SortTargetsPre(vTargets, iMethod);

	int iPriorityIdx = GetPriorityIdx(pWeapon);
	if (iPriorityIdx > 0)
	{
		std::stable_partition(vTargets.begin(), vTargets.end(), [iPriorityIdx](const Target_t& tTarget)
			{
				return tTarget.m_pEntity && tTarget.m_pEntity->entindex() == iPriorityIdx;
			});
	}
	vTargets.resize(std::min(size_t(iMaxTargets), vTargets.size()));
	if (iPriorityIdx <= 0)
		SortTargetsPost(vTargets, iMethod);
	return vTargets;
}

static int GetTargetHealth(CBaseEntity* pEntity)
{
	if (!pEntity)
		return 0;
	if (pEntity->IsPlayer())
		return pEntity->As<CBasePlayer>()->m_iHealth();
	if (pEntity->IsBuilding())
		return pEntity->As<CBaseObject>()->m_iHealth();
	return 0;
}

void CAimbotGlobal::SortTargetsPre(std::vector<Target_t>& vTargets, int iMethod)
{
	switch (iMethod)
	{
	case Vars::Aimbot::General::TargetSelectionHitscanEnum::FOV:
		std::sort(vTargets.begin(), vTargets.end(), [&](const Target_t& a, const Target_t& b) -> bool
		{
			return a.m_flFOVTo < b.m_flFOVTo;
		});
		break;
	case Vars::Aimbot::General::TargetSelectionHitscanEnum::Distance:
	case Vars::Aimbot::General::TargetSelectionHitscanEnum::Hybrid:
		std::sort(vTargets.begin(), vTargets.end(), [&](const Target_t& a, const Target_t& b) -> bool
		{
			return a.m_flDistTo < b.m_flDistTo;
		});
		break;
	case Vars::Aimbot::General::TargetSelectionHitscanEnum::MostHealth:
		std::sort(vTargets.begin(), vTargets.end(), [&](const Target_t& a, const Target_t& b) -> bool
		{
			return GetTargetHealth(a.m_pEntity) > GetTargetHealth(b.m_pEntity);
		});
		break;
	case Vars::Aimbot::General::TargetSelectionHitscanEnum::LeastHealth:
		std::sort(vTargets.begin(), vTargets.end(), [&](const Target_t& a, const Target_t& b) -> bool
		{
			return GetTargetHealth(a.m_pEntity) < GetTargetHealth(b.m_pEntity);
		});
		break;
	}
}

void CAimbotGlobal::SortTargetsPost(std::vector<Target_t>& vTargets, int iMethod)
{
	switch (iMethod)
	{
	case Vars::Aimbot::General::TargetSelectionHitscanEnum::Hybrid:
		std::sort(vTargets.begin(), vTargets.end(), [&](const Target_t& a, const Target_t& b) -> bool
		{
			return a.m_flFOVTo < b.m_flFOVTo;
		});
		break;
	}

	std::sort(vTargets.begin(), vTargets.end(), [&](const Target_t& a, const Target_t& b) -> bool
	{
		return a.m_nPriority > b.m_nPriority;
	});
}

bool CAimbotGlobal::IsFOVUnrestricted()
{
	return Vars::Aimbot::General::AimFOV.Value >= 180.f;
}

bool CAimbotGlobal::InAimFOV(float flFOVTo)
{
	return IsFOVUnrestricted() || flFOVTo <= Vars::Aimbot::General::AimFOV.Value;
}

float CAimbotGlobal::GetAimFOV()
{	// restrict now vs later
	return Vars::Aimbot::General::LeadAndRestrict.Value || IsFOVUnrestricted() ? std::numeric_limits<float>::max() : Vars::Aimbot::General::AimFOV.Value;
}

bool CAimbotGlobal::EntityCenterInFOV(CBaseEntity* pTarget, const Vec3& vLocalPos, const Vec3& vLocalAngles, float& flFOVTo, Vec3& vPos, Vec3& vAngleTo)
{
	vPos = pTarget->GetCenter();
	vAngleTo = Math::CalcAngle(vLocalPos, vPos);
	flFOVTo = Math::CalcFov(vLocalAngles, vAngleTo);

	return flFOVTo <= GetAimFOV();
}

bool CAimbotGlobal::PlayerBoneInFOV(CTFPlayer* pTarget, const Vec3& vLocalPos, const Vec3& vLocalAngles, float& flFOVTo, Vec3& vPos, Vec3& vAngleTo, int iHitboxes)
{
	if (pTarget->IsDormant())
		return EntityCenterInFOV(pTarget, vLocalPos, vLocalAngles, flFOVTo, vPos, vAngleTo);

	const float flAimFOV = GetAimFOV();
	if (flAimFOV < 180.f)
	{
		const Vec3 vCenter = pTarget->GetCenter();
		const Vec3 vDelta = vCenter - vLocalPos;
		const float flDistSqr = vDelta.LengthSqr();
		const float flBoundRadius = pTarget->GetSize().Length() * 0.5f + 8.f;
		if (flDistSqr > flBoundRadius * flBoundRadius)
		{
			const Vec3 vCenterAng = Math::CalcAngle(vLocalPos, vCenter);
			const float flCenterFov = Math::CalcFov(vLocalAngles, vCenterAng);
			const float flSlack = Math::Rad2Deg(asinf(std::clamp(flBoundRadius / sqrtf(flDistSqr), 0.f, 1.f)));
			if (flCenterFov - flSlack > flAimFOV)
			{
				flFOVTo = flCenterFov;
				vPos = vCenter;
				vAngleTo = vCenterAng;
				return false;
			}
		}
	}

	matrix3x4* aBones = !Vars::Visuals::Removals::Interpolation.Value
		? F::Backtrack.GetBones(pTarget, F::EnginePrediction.m_flOldCurrentTime, Vars::Visuals::Removals::Lerp.Value ? 0.f : G::Lerp)
		: F::Backtrack.GetBones(pTarget);
	if (!aBones)
		return false;

	auto pSet = pTarget->As<CBaseAnimating>()->GetAimHitboxSet();
	if (!pSet)
		return false;

	Vec3 vLocalForward;
	Math::AngleVectors(vLocalAngles, &vLocalForward);

	float flBestDot = -2.f;
	Vec3 vBestPos = {};
	bool bFound = false;
	for (int nHitbox = 0; nHitbox < pSet->numhitboxes; nHitbox++)
	{
		if (!IsHitboxValid(pTarget, nHitbox, iHitboxes))
			continue;

		auto pBox = pSet->pHitbox(nHitbox);
		if (!pBox)
			continue;

		Vec3 vCurPos;
		Math::VectorTransform((pBox->bbmin + pBox->bbmax) * 0.5f, aBones[pBox->bone], vCurPos);
		const Vec3 vDelta = vCurPos - vLocalPos;
		const float flDistSqr = vDelta.LengthSqr();
		const float flDot = flDistSqr > 0.f ? vLocalForward.Dot(vDelta) / sqrtf(flDistSqr) : 1.f;

		if (flDot > flBestDot)
		{
			flBestDot = flDot;
			vBestPos = vCurPos;
			bFound = true;
		}
	}

	if (!bFound)
		return false;

	vPos = vBestPos;
	vAngleTo = Math::CalcAngle(vLocalPos, vBestPos);
	flFOVTo = Math::CalcFov(vLocalAngles, vAngleTo);
	return flFOVTo <= GetAimFOV();
}

bool CAimbotGlobal::IsHitboxValid(CBaseEntity* pEntity, int nHitbox, int iHitboxes)
{
	switch (pEntity->GetHitboxToBase(nHitbox))
	{
	case -1: return true;
	case HITBOX_HEAD: return iHitboxes & Vars::Aimbot::Hitscan::HitboxesEnum::Head;
	case HITBOX_SPINE0:
	case HITBOX_SPINE1:
	case HITBOX_SPINE2:
	case HITBOX_SPINE3: return iHitboxes & Vars::Aimbot::Hitscan::HitboxesEnum::Body;
	case HITBOX_PELVIS: return iHitboxes & Vars::Aimbot::Hitscan::HitboxesEnum::Pelvis;
	case HITBOX_LEFT_UPPERARM:
	case HITBOX_LEFT_FOREARM:
	case HITBOX_LEFT_HAND:
	case HITBOX_RIGHT_UPPERARM:
	case HITBOX_RIGHT_FOREARM:
	case HITBOX_RIGHT_HAND: return iHitboxes & Vars::Aimbot::Hitscan::HitboxesEnum::Arms;
	case HITBOX_LEFT_THIGH:
	case HITBOX_LEFT_CALF:
	case HITBOX_LEFT_FOOT:
	case HITBOX_RIGHT_THIGH:
	case HITBOX_RIGHT_CALF:
	case HITBOX_RIGHT_FOOT: return iHitboxes & Vars::Aimbot::Hitscan::HitboxesEnum::Legs;
	}

	return false;
}

bool CAimbotGlobal::IsHitboxValid(int nHitbox, int iHitboxes)
{
	switch (nHitbox)
	{
	case BOUNDS_HEAD: return iHitboxes & Vars::Aimbot::Projectile::HitboxesEnum::Head;
	case BOUNDS_BODY: return iHitboxes & Vars::Aimbot::Projectile::HitboxesEnum::Body;
	case BOUNDS_FEET: return iHitboxes & Vars::Aimbot::Projectile::HitboxesEnum::Feet;
	}

	return false;
}

bool CAimbotGlobal::ShouldMultipoint(CBaseEntity* pEntity, int nHitbox, int iHitboxes)
{
	if (Vars::Aimbot::Hitscan::MultipointScale.Value <= 0.f)
		return false;

	if (!iHitboxes)
		return true;

	switch (pEntity->GetHitboxToBase(nHitbox))
	{
	case HITBOX_HEAD: return iHitboxes & Vars::Aimbot::Hitscan::HitboxesEnum::Head;
	case HITBOX_SPINE0:
	case HITBOX_SPINE1:
	case HITBOX_SPINE2:
	case HITBOX_SPINE3:
	case HITBOX_PELVIS: return iHitboxes & Vars::Aimbot::Hitscan::HitboxesEnum::Body;
	case HITBOX_LEFT_UPPERARM:
	case HITBOX_LEFT_FOREARM:
	case HITBOX_LEFT_HAND:
	case HITBOX_RIGHT_UPPERARM:
	case HITBOX_RIGHT_FOREARM:
	case HITBOX_RIGHT_HAND: return iHitboxes & Vars::Aimbot::Hitscan::HitboxesEnum::Arms;
	case HITBOX_LEFT_THIGH:
	case HITBOX_LEFT_CALF:
	case HITBOX_LEFT_FOOT:
	case HITBOX_RIGHT_THIGH:
	case HITBOX_RIGHT_CALF:
	case HITBOX_RIGHT_FOOT: return iHitboxes & Vars::Aimbot::Hitscan::HitboxesEnum::Legs;
	}

	return false;
}

bool CAimbotGlobal::ShouldAimAtAngle(Vec3 vAngles)
{
	if (!Vars::Aimbot::General::LeadAndRestrict.Value || IsFOVUnrestricted())
		return true;

	return Math::CalcFov(I::EngineClient->GetViewAngles(), vAngles) <= Vars::Aimbot::General::AimFOV.Value;
}

bool CAimbotGlobal::CalculateAimAngle(const Vec3& vCurAngle, const Vec3& vToAngle, Vec3& vOut, int iMethod, bool bClampAngles)
{
	bool bReturn = false;
	switch (iMethod)
	{
	case Vars::Aimbot::General::AimTypeEnum::Plain:
	case Vars::Aimbot::General::AimTypeEnum::Silent:
	case Vars::Aimbot::General::AimTypeEnum::Locking:
		vOut = vToAngle;
		break;
	case Vars::Aimbot::General::AimTypeEnum::LegitForBots:
		vOut = vToAngle;
		bReturn = true;
		break;
	case Vars::Aimbot::General::AimTypeEnum::Smooth:
	case Vars::Aimbot::General::AimTypeEnum::SmoothVelocity:
		vOut = vCurAngle.LerpAngle(vToAngle, F::Aimbot.GetSmoothStrength(vCurAngle, vToAngle));
		bReturn = true;
		break;
	case Vars::Aimbot::General::AimTypeEnum::Assistive:
	{
		Vec3 vMouseDelta = G::CurrentUserCmd->viewangles.DeltaAngle(G::LastUserCmd->viewangles);
		Vec3 vTargetDelta = vToAngle.DeltaAngle(G::LastUserCmd->viewangles);
		float flMouseDelta = vMouseDelta.Length2DSqr(), flTargetDelta = vTargetDelta.Length2DSqr();
		vTargetDelta = vTargetDelta.Normalized() * sqrtf(std::min(flMouseDelta, flTargetDelta));
		vOut = vCurAngle - vMouseDelta + vMouseDelta.LerpAngle(vTargetDelta, F::Aimbot.GetSmoothStrength(vCurAngle, vToAngle));
		bReturn = true;
		break;
	}
	}

	if (bClampAngles)
		Math::ClampAngles(vOut);
	return bReturn;
}

static CTFWeaponBase* GetActiveWeapon(CTFPlayer* pPlayer)
{
	auto pWeapon = pPlayer->m_hActiveWeapon().Get();
	return pWeapon ? pWeapon->As<CTFWeaponBase>() : nullptr;
}

void CAimbotGlobal::ObservePlayers()
{
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerAll))
	{
		auto pPlayer = pEntity->As<CTFPlayer>();
		int iIndex = pPlayer->entindex();
		if (iIndex <= 0 || iIndex >= int(m_aActivity.size()) || pPlayer->IsDormant() || !pPlayer->IsAlive())
			continue;

		auto pWeapon = GetActiveWeapon(pPlayer);
		bool bSandvichOut = pPlayer->m_iClass() == TF_CLASS_HEAVY && pWeapon && pWeapon->GetWeaponID() == TF_WEAPON_LUNCHBOX;
		Vec3 vOrigin = pPlayer->m_vecOrigin();
		SpareRules::Observe(m_aActivity[iIndex], I::GlobalVars->curtime, { vOrigin.x, vOrigin.y, vOrigin.z }, { pPlayer->m_angEyeAnglesX(), pPlayer->m_angEyeAnglesY() }, pPlayer->IsDucking(), bSandvichOut);
	}
}

bool CAimbotGlobal::IsSpycrabbing(CTFPlayer* pPlayer, CTFPlayer* pLocal)
{
	if (pPlayer == pLocal || pPlayer->IsDormant() || pPlayer->m_iClass() != TF_CLASS_SPY)
		return false;

	auto pWeapon = GetActiveWeapon(pPlayer);
	return SpareRules::IsSpycrab(true, pWeapon && pWeapon->GetWeaponID() == TF_WEAPON_PDA_SPY, pPlayer->IsDucking(), pPlayer->m_angEyeAnglesX());
}

bool CAimbotGlobal::IsAfk(CTFPlayer* pPlayer, CTFPlayer* pLocal)
{
	int iIndex = pPlayer->entindex();
	return pPlayer != pLocal && iIndex > 0 && iIndex < int(m_aActivity.size()) && SpareRules::IsAfk(m_aActivity[iIndex], I::GlobalVars->curtime);
}

bool CAimbotGlobal::IsSpared(CTFPlayer* pPlayer, CTFPlayer* pLocal, int iSpareFlags)
{
	int iIndex = pPlayer->entindex();
	if (!iSpareFlags || pPlayer == pLocal || iIndex <= 0 || iIndex >= int(m_aActivity.size()))
		return false;

	const auto& tActivity = m_aActivity[iIndex];
	if (iSpareFlags & Vars::Aimbot::General::SpareEnum::Hoovies && tActivity.m_bHoovy
		|| iSpareFlags & Vars::Aimbot::General::SpareEnum::FriendlyTaunts && pPlayer->IsTaunting() && pPlayer->m_iTauntIndex() == 3)
		return true;

#ifndef TEXTMODE
	if (iSpareFlags & Vars::Aimbot::General::SpareEnum::Mercy && S::CTFPlayerShared_IsPlayerDominated.Call<bool>(pLocal->m_Shared(), iIndex))
		return true;
#endif

	if (auto pResource = H::Entities.GetResource();
		iSpareFlags & Vars::Aimbot::General::SpareEnum::Noobs && pResource && SpareRules::IsNoob(pResource->m_iScore(iIndex), pResource->m_iDeaths(iIndex)))
		return true;

	if (pPlayer->IsDormant())
		return false;

	if (iSpareFlags & Vars::Aimbot::General::SpareEnum::Spycrabs && IsSpycrabbing(pPlayer, pLocal)
		|| iSpareFlags & Vars::Aimbot::General::SpareEnum::Afk && IsAfk(pPlayer, pLocal)
		|| iSpareFlags & Vars::Aimbot::General::SpareEnum::CrouchGreeters && SpareRules::IsCrouchSpamming(tActivity, I::GlobalVars->curtime))
		return true;

	if (iSpareFlags & Vars::Aimbot::General::SpareEnum::BacksTurned)
	{
		Vec3 vToLocal = pLocal->m_vecOrigin() - pPlayer->m_vecOrigin();
		if (SpareRules::IsBackTurned(pPlayer->m_angEyeAnglesY(), vToLocal.x, vToLocal.y))
			return true;
	}

	auto pWeapon = GetActiveWeapon(pPlayer);
	if (!pWeapon)
		return false;

	return iSpareFlags & Vars::Aimbot::General::SpareEnum::SnackBreak && pWeapon->GetWeaponID() == TF_WEAPON_LUNCHBOX
		|| iSpareFlags & Vars::Aimbot::General::SpareEnum::MeleeOut && pPlayer->m_iClass() != TF_CLASS_SPY && !pPlayer->InCond(TF_COND_SHIELD_CHARGE) && pWeapon->GetSlot() == EWeaponSlot::SLOT_MELEE;
}

bool CAimbotGlobal::ShouldIgnore(CBaseEntity* pEntity, CTFPlayer* pLocal, CTFWeaponBase* pWeapon, int iFunctionFlags, int iTargetFlags, int iIgnoreFlags, int iSpareFlags)
{
	if (iFunctionFlags & ShouldIgnoreEnum::Dormant ? pEntity->IsDormant() : !H::Entities.GetDormancy(pEntity->entindex()))
		return true;

	if (auto pGameRules = I::TFGameRules())
	{
		if (pGameRules->m_bTruceActive() && (SDK::FriendlyFire() || pLocal->m_iTeamNum() != pEntity->m_iTeamNum()))
			return true;
	}

	switch (pEntity->GetClassID())
	{
	case ETFClassID::CTFPlayer:
	{
		auto pPlayer = pEntity->As<CTFPlayer>();
		if (pPlayer == pLocal || !pPlayer->IsAlive() || pPlayer->IsAGhost())
			return true;

		if (!SDK::FriendlyFire() && pLocal->m_iTeamNum() == pEntity->m_iTeamNum())
			return false;

#ifdef TEXTMODE
		auto pResource = H::Entities.GetResource();
		if (pResource && F::NamedPipe.IsLocalBot(pResource->m_iAccountID(pEntity->entindex())))
			return true;
#endif

		if (iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::SentryBusters)
		{
			uint32_t uModel = H::Entities.GetModel(pPlayer->entindex());
			if (uModel == FNV1A::Hash32Const("models/bots/demo/bot_sentry_buster.mdl"))
				return true;
		}

		if (iFunctionFlags & ShouldIgnoreEnum::Ignored && F::PlayerUtils.IsIgnored(pPlayer->entindex())
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Unprioritized && !F::PlayerUtils.IsPrioritized(pPlayer->entindex()))
			return true;

		if (iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Friends && H::Entities.IsFriend(pPlayer->entindex())
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Party && H::Entities.InParty(pPlayer->entindex())
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Invulnerable && pPlayer->IsInvulnerable() && SDK::AttribHookValue(0, "crit_forces_victim_to_laugh", pWeapon) <= 0
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Invisible && pPlayer->IsInvisible(Vars::Aimbot::General::IgnoreInvisible.Value / 100.f)
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::DeadRinger && pPlayer->m_bFeignDeathReady()
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Taunting && pPlayer->IsTaunting()
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Disguised && pPlayer->InCond(TF_COND_DISGUISED))
			return true;

		if (iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Stunned && pPlayer->InCond(TF_COND_STUNNED)
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Battalions && pPlayer->InCond(TF_COND_DEFENSEBUFF)
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Grounded && pPlayer->IsOnGround()
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Airborne && !pPlayer->IsOnGround()
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Burning && (pPlayer->InCond(TF_COND_BURNING) || pPlayer->InCond(TF_COND_BURNING_PYRO))
			|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Karts && pPlayer->InCond(TF_COND_HALLOWEEN_KART)
			|| IsSpared(pPlayer, pLocal, iSpareFlags))
			return true;

		return iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Vaccinator && SDK::IsResistedByVaccinatorUber(pPlayer, pWeapon);
	}
	case ETFClassID::CObjectSentrygun:
	case ETFClassID::CObjectDispenser:
	case ETFClassID::CObjectTeleporter:
	{
		auto pBuilding = pEntity->As<CBaseObject>();
		if (pLocal->m_iTeamNum() == pBuilding->m_iTeamNum())
			return false;

		if (!(iTargetFlags & Vars::Aimbot::General::TargetEnum::Sentry) && pBuilding->IsSentrygun()
			|| !(iTargetFlags & Vars::Aimbot::General::TargetEnum::Dispenser) && pBuilding->IsDispenser()
			|| !(iTargetFlags & Vars::Aimbot::General::TargetEnum::Teleporter) && pBuilding->IsTeleporter())
			return true;

		if (auto pOwner = pBuilding->m_hBuilder().Get())
		{
			if (iFunctionFlags & ShouldIgnoreEnum::Ignored && F::PlayerUtils.IsIgnored(pOwner->entindex()))
				return true;

			if (iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Friends && H::Entities.IsFriend(pOwner->entindex())
				|| iIgnoreFlags & Vars::Aimbot::General::IgnoreEnum::Party && H::Entities.InParty(pOwner->entindex()))
				return true;
		}

		return false;
	}
	case ETFClassID::CTFGrenadePipebombProjectile:
	{
		auto pProjectile = pEntity->As<CTFGrenadePipebombProjectile>();

		if (!(iTargetFlags & Vars::Aimbot::General::TargetEnum::Stickies))
			return true;

		if (pLocal->m_iTeamNum() == pEntity->m_iTeamNum())
			return true;

		if (auto pOwner = pProjectile->m_hThrower().Get();
			iFunctionFlags & ShouldIgnoreEnum::Ignored && pOwner
			&& F::PlayerUtils.IsIgnored(pOwner->entindex()))
			return true;

		if (pProjectile->m_iType() != TF_GL_MODE_REMOTE_DETONATE || !pProjectile->m_bTouched())
			return true;

		return false;
	}
	case ETFClassID::CTFBaseBoss:
	case ETFClassID::CTFTankBoss:
	case ETFClassID::CMerasmus:
	case ETFClassID::CEyeballBoss:
	case ETFClassID::CHeadlessHatman:
	case ETFClassID::CZombie:
	{
		if (!(iTargetFlags & Vars::Aimbot::General::TargetEnum::NPCs))
			return true;

		if (pEntity->GetClassID() == ETFClassID::CEyeballBoss
			? pLocal->m_iTeamNum() != TF_TEAM_HALLOWEEN
			: pLocal->m_iTeamNum() == pEntity->m_iTeamNum())
			return true;

		return false;
	}
	case ETFClassID::CTFGenericBomb:
	case ETFClassID::CTFPumpkinBomb:
	{
		if (!(iTargetFlags & Vars::Aimbot::General::TargetEnum::Bombs))
			return true;

		if (!ValidBomb(pLocal, pWeapon, pEntity))
			return true;

		return false;
	}
	}

	return true;
}

int CAimbotGlobal::GetPriority(int iIndex)
{
	int iPriority = F::PlayerUtils.GetPriority(iIndex);

	if (Vars::Aimbot::Hitscan::Modifiers.Value & Vars::Aimbot::Hitscan::ModifiersEnum::PreferMedics)
	{
		auto pPlayer = I::ClientEntityList->GetClientEntity(iIndex)->As<CTFPlayer>();
		auto pLocal = H::Entities.GetLocal();
		if (pPlayer && pLocal && pPlayer->IsPlayer() && pPlayer->IsAlive()
			&& pPlayer->m_iTeamNum() != pLocal->m_iTeamNum()
			&& pPlayer->m_iClass() == TF_CLASS_MEDIC)
			iPriority += 10;
	}

	return iPriority;
}

bool CAimbotGlobal::ShouldAim()
{
	switch (Vars::Aimbot::General::AimType.Value)
	{
	case Vars::Aimbot::General::AimTypeEnum::Plain:
	case Vars::Aimbot::General::AimTypeEnum::Silent:
		if (!G::CanPrimaryAttack && !G::Reloading && !F::Ticks.IsTimingUnsure())
			return false;
	}

	return true;
}

bool CAimbotGlobal::ShouldHoldAttack(CTFWeaponBase* pWeapon)
{
	switch (Vars::Aimbot::General::AimHoldsFire.Value)
	{
	case Vars::Aimbot::General::AimHoldsFireEnum::MinigunOnly:
		if (pWeapon->GetWeaponID() != TF_WEAPON_MINIGUN)
			break;
		[[fallthrough]];
	case Vars::Aimbot::General::AimHoldsFireEnum::Always:
		if (!(G::LastUserCmd->buttons & IN_ATTACK) || !Vars::Aimbot::General::AimType.Value || F::Aimbot.m_bRunningSecondary)
			break;
		if (!G::CanPrimaryAttack && !pWeapon->IsInReload() || pWeapon->GetWeaponID() == TF_WEAPON_GRAPPLINGHOOK && pWeapon->As<CTFGrapplingHook>()->m_hProjectile())
			return true;
	}
	return false;
}

// will not predict for projectile weapons
bool CAimbotGlobal::ValidBomb(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CBaseEntity* pBomb)
{
	Vec3 vOrigin = pBomb->m_vecOrigin();
	float flRadiusSqr = powf(300.f, 2);

	CBaseEntity* pEntity;
	for (CEntitySphereQuery sphere(vOrigin, 300.f);
		pEntity = sphere.GetCurrentEntity();
		sphere.NextEntity())
	{
		if (pEntity == pLocal || pEntity->IsPlayer() && (!pEntity->As<CTFPlayer>()->IsAlive() || pEntity->As<CTFPlayer>()->IsAGhost())
			|| !SDK::FriendlyFire() && pEntity->m_iTeamNum() == pLocal->m_iTeamNum())
			continue;

		Vec3 vPos; pEntity->m_Collision()->CalcNearestPoint(vOrigin, &vPos);
		if (vOrigin.DistToSqr(vPos) > flRadiusSqr)
			continue;

		if (pEntity->IsPlayer() || pEntity->IsBuilding() || pEntity->IsNPC())
		{
			if (ShouldIgnore(pEntity, pLocal, pWeapon))
				continue;

			if (!SDK::VisPosCollideable(pBomb, pEntity, vOrigin, pEntity->IsPlayer() ? pEntity->m_vecOrigin() + pEntity->As<CTFPlayer>()->GetViewOffset() : pEntity->GetCenter(), MASK_SHOT))
				continue;

			return true;
		}
	}

	return false;
}
