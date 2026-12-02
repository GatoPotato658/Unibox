#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"


MAKE_HOOK(DoEnginePostProcessing, S::DoEnginePostProcessing(), void,
	int x, int y, int w, int h, bool bFlashlightIsOn, bool bPostVGui)
{
	DEBUG_RETURN(DoEnginePostProcessing, x, y, w, h, bFlashlightIsOn, bPostVGui);
	PERF_SCOPE("Hook.PostProcessing");

#ifndef TEXTMODE
	if (!Vars::Visuals::Removals::PostProcessing.Value || SDK::CleanScreenshot())
	{
		PERF_ENGINE_SCOPE("Engine.PostProcessing");
		CALL_ORIGINAL(x, y, w, h, bFlashlightIsOn, bPostVGui);
	}
#endif
}
