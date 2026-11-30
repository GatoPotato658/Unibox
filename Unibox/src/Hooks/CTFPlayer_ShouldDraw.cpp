#include "../SDK/SDK.h"

#include "../Features/Spectate/Spectate.h"

#ifndef TEXTMODE
static bool GetSpectateTargets(CTFPlayer*& pLocal, CTFPlayer*& pTarget)
{
	pLocal = nullptr;
	pTarget = nullptr;
	if (!F::Spectate.HasTarget() || I::EngineClient->IsHLTV())
		return false;

	pLocal = H::Entities.GetLocal();
	const auto pBaseTarget = I::ClientEntityList->GetClientEntity(I::EngineClient->GetPlayerForUserID(F::Spectate.GetTarget()));
	pTarget = pBaseTarget ? pBaseTarget->As<CTFPlayer>() : nullptr;
	return true;
}
#endif

MAKE_HOOK(CTFPlayer_ShouldDraw, S::CTFPlayer_ShouldDraw(), bool,
	void* rcx)
{
	DEBUG_RETURN(CTFPlayer_ShouldDraw, rcx);

#ifdef TEXTMODE
	return false;
#else
	CTFPlayer* pLocal;
	CTFPlayer* pTarget;
	if (GetSpectateTargets(pLocal, pTarget))
	{
		if (pLocal && pLocal->IsAlive() && rcx == pLocal->GetClientRenderable())
			return true;
		else if (pTarget && pTarget->IsPlayer() && pTarget->IsAlive() && rcx == pTarget->GetClientRenderable())
			return Vars::Visuals::Thirdperson::Enabled.Value;
	}

	return CALL_ORIGINAL(rcx);
#endif
}

MAKE_HOOK(CBasePlayer_ShouldDrawThisPlayer, S::CBasePlayer_ShouldDrawThisPlayer(), bool,
	void* rcx)
{
	DEBUG_RETURN(CBasePlayer_ShouldDrawThisPlayer, rcx);

#ifdef TEXTMODE
	return false;
#else
	const auto dwRetAddr = uintptr_t(_ReturnAddress());
	const auto dwUndesired = S::CBasePlayer_BuildFirstPersonMeathookTransformations_ShouldDrawThisPlayer_Call();
	CTFPlayer* pLocal;
	CTFPlayer* pTarget;
	if (GetSpectateTargets(pLocal, pTarget))
	{
		if (dwRetAddr == dwUndesired)
			return false;

		if (pLocal && pLocal->IsAlive() && rcx == pLocal)
			return true;
		else if (pTarget && pTarget->IsPlayer() && pTarget->IsAlive() && rcx == pTarget)
			return Vars::Visuals::Thirdperson::Enabled.Value;
	}

	return CALL_ORIGINAL(rcx);
#endif
}

MAKE_HOOK(CBasePlayer_ShouldDrawLocalPlayer, S::CBasePlayer_ShouldDrawLocalPlayer(), bool,
	void* rcx)
{
	DEBUG_RETURN(CBasePlayer_ShouldDrawLocalPlayer, rcx);

#ifdef TEXTMODE
	return false;
#else
	if (F::Spectate.HasTarget() && !I::EngineClient->IsHLTV())
	{
		auto pLocal = H::Entities.GetLocal();
		if (pLocal && pLocal->IsAlive())
			return true;
	}

	return CALL_ORIGINAL(rcx);
#endif
}

MAKE_HOOK(CBaseCombatWeapon_ShouldDraw, S::CBaseCombatWeapon_ShouldDraw(), bool,
	void* rcx)
{
	DEBUG_RETURN(CBaseCombatWeapon_ShouldDraw, rcx);

#ifdef TEXTMODE
	return false;
#else
	if (F::Spectate.HasTarget() && !I::EngineClient->IsHLTV())
	{
		auto pWeapon = H::Entities.GetWeapon();
		if (pWeapon && rcx == pWeapon->GetClientRenderable())
			return true;
	}

	return CALL_ORIGINAL(rcx);
#endif
}
