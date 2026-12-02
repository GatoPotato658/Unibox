#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"


MAKE_HOOK(CBaseAnimating_Interpolate, S::CBaseAnimating_Interpolate(), bool,
	void* rcx, float currentTime)
{
	DEBUG_RETURN(CBaseAnimating_Interpolate, rcx, currentTime);
	PERF_SCOPE("Hook.Interpolate");

	if (!G::Unload && Vars::Visuals::Removals::Interpolation.Value && rcx != H::Entities.GetLocal())
		return true;

	PERF_ENGINE_SCOPE("Engine.Interpolate");
	return CALL_ORIGINAL(rcx, currentTime);
}