#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/PoseSolver/PoseSolver.h"

MAKE_HOOK(CTFPlayer_UpdateClientSideAnimation, S::CTFPlayer_UpdateClientSideAnimation(), void,
	void* rcx)
{
	DEBUG_RETURN(CTFPlayer_UpdateClientSideAnimation, rcx);
	PERF_SCOPE("Hook.UpdateClientSideAnimation");

	auto pPlayer = reinterpret_cast<CTFPlayer*>(rcx);
	if ((G::UpdatingAnims || (!Vars::Visuals::Removals::Interpolation.Value && !F::PoseSolver.GetAngles(pPlayer)))
		&& (pPlayer->entindex() != I::EngineClient->GetLocalPlayer() || I::EngineClient->IsPlayingDemo()))
	{
		PERF_ENGINE_SCOPE("Engine.UpdateClientSideAnimation");
		CALL_ORIGINAL(rcx);
	}
}
