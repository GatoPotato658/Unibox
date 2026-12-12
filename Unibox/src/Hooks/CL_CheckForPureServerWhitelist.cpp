#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"


MAKE_HOOK(CL_CheckForPureServerWhitelist, S::CL_CheckForPureServerWhitelist(), void,
	void **pFilesToReload)
{
	DEBUG_RETURN(CL_CheckForPureServerWhitelist, pFilesToReload);
	PERF_SCOPE("Network.CheckPureWhitelist");

	if (Vars::Misc::Overrides::PureOverride.Value)
		return;

	PERF_ENGINE_SCOPE("Engine.CheckPureWhitelist");
	CALL_ORIGINAL(pFilesToReload);
}