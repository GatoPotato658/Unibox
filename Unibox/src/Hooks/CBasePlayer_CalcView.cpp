#ifndef TEXTMODE
#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Spectate/Spectate.h"


MAKE_HOOK(CBasePlayer_CalcView, S::CBasePlayer_CalcView(), void,
	void* rcx, Vector& eyeOrigin, QAngle& eyeAngles, float& zNear, float& zFar, float& fov)
{
	DEBUG_RETURN(CBasePlayer_CalcView, rcx, eyeOrigin, eyeAngles, zNear, zFar, fov);
	PERF_SCOPE("Hook.CalcView");

	if ((!Vars::Visuals::Removals::ViewPunch.Value || SDK::CleanScreenshot()) && !F::Spectate.HasTarget())
	{
		PERF_ENGINE_SCOPE("Engine.CalcView");
		return CALL_ORIGINAL(rcx, eyeOrigin, eyeAngles, zNear, zFar, fov);
	}

	auto pPlayer = reinterpret_cast<CBasePlayer*>(rcx);

	Vec3 vOriginalPunch = pPlayer->m_vecPunchAngle();
	pPlayer->m_vecPunchAngle() = {};
	{
		PERF_ENGINE_SCOPE("Engine.CalcView");
		CALL_ORIGINAL(rcx, eyeOrigin, eyeAngles, zNear, zFar, fov);
	}
	pPlayer->m_vecPunchAngle() = vOriginalPunch;
}

MAKE_HOOK(CTFPlayer_HandleTaunting, S::CTFPlayer_HandleTaunting(), void,
	void* rcx)
{
	DEBUG_RETURN(CTFPlayer_HandleTaunting, rcx);
	PERF_SCOPE("Hook.HandleTaunting");

	if (!F::Spectate.HasTarget())
	{
		PERF_ENGINE_SCOPE("Engine.HandleTaunting");
		return CALL_ORIGINAL(rcx);
	}

	I::ThirdPersonManager->m_bOverrideThirdPerson = false;
}

MAKE_HOOK(CThirdPersonManager_GetFinalCameraOffset, S::CThirdPersonManager_GetFinalCameraOffset(), Vector,
	void* rcx)
{
	DEBUG_RETURN(CThirdPersonManager_GetFinalCameraOffset, rcx);
	PERF_SCOPE("Hook.GetFinalCameraOffset");

	if (!F::Spectate.HasTarget())
	{
		PERF_ENGINE_SCOPE("Engine.GetFinalCameraOffset");
		return CALL_ORIGINAL(rcx);
	}

	float flOriginalUpOffset = I::ThirdPersonManager->m_flUpOffset;
	I::ThirdPersonManager->m_flUpOffset = 0.f;
	Vec3 vReturn;
	{
		PERF_ENGINE_SCOPE("Engine.GetFinalCameraOffset");
		vReturn = CALL_ORIGINAL(rcx);
	}
	I::ThirdPersonManager->m_flUpOffset = flOriginalUpOffset;
	return vReturn;
}
#endif