#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Records/Records.h"


MAKE_HOOK(CNetChannel_ReadSubChannelData, S::CNetChannel_ReadSubChannelData(), bool,
	CNetChannel* pNetChan, bf_read& buf, int stream)
{
	DEBUG_RETURN(CNetChannel_ReadSubChannelData, pNetChan, buf, stream);
	PERF_SCOPE("Network.ReadSubChannelData");

	if (G::Unload || pNetChan != I::ClientState->m_NetChannel || !F::Records.IsFiltering(pNetChan))
	{
		PERF_ENGINE_SCOPE("Engine.ReadSubChannelData");
		return CALL_ORIGINAL(pNetChan, buf, stream);
	}

	if (F::Records.SkipBlock(pNetChan, buf, stream))
		return true;

	bool bAccepted;
	{
		PERF_ENGINE_SCOPE("Engine.ReadSubChannelData");
		bAccepted = CALL_ORIGINAL(pNetChan, buf, stream);
	}
	if (bAccepted)
		F::Records.AcceptBlock(stream);
	return bAccepted;
}
