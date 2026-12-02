#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/NetworkFix/NetworkFix.h"


MAKE_HOOK(CL_ReadPackets, S::CL_ReadPackets(), void,
	bool bFinalTick)
{
	DEBUG_RETURN(CL_ReadPackets, bFinalTick);
	PERF_SCOPE("Network.ReadPackets");

	if (F::NetworkFix.ShouldReadPackets())
		CALL_ORIGINAL(bFinalTick);
}
