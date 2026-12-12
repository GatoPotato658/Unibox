#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/NetworkFix/NetworkFix.h"
#include "../Features/Ticks/Ticks.h"
#include "../Features/Binds/Binds.h"
#include "../Features/Players/PlayerCore.h"
#include "../Features/Misc/AutoQueue/AutoQueue.h"
#include "../Features/Backtrack/Backtrack.h"
#include "../Features/Misc/Misc.h"
#include "../Features/Visuals/Visuals.h"
#include "../Features/Output/Output.h"
#include "../Features/Misc/AutoVote/AutoVote.h"
#ifdef TEXTMODE
#include "../Features/Misc/NamedPipe/NamedPipe.h"
#endif 


MAKE_HOOK(CL_Move, S::CL_Move(), void,
	float accumulated_extra_samples, bool bFinalTick)
{
	DEBUG_RETURN(CL_Move, accumulated_extra_samples, bFinalTick);
	PERF_SCOPE("Hook.CL_Move");

	if (G::Unload)
		return CALL_ORIGINAL(accumulated_extra_samples, bFinalTick);

	{ PERF_SCOPE("Network.FixInputDelay"); F::NetworkFix.FixInputDelay(bFinalTick); }
	F::Backtrack.m_iTickCount = I::GlobalVars->tickcount + 1;
	if (!Vars::Misc::Game::NetworkFix.Value && !SDK::IsLoopback())
		F::Backtrack.m_iTickCount--;

	{ PERF_SCOPE("Binds.Run"); F::Binds.Run(); }
#ifndef TEXTMODE
	{ PERF_SCOPE("ConVars.Modify"); H::ConVars.Modify(Vars::Misc::Exploits::UnlockCVars.Value); }
#endif
	{ PERF_SCOPE("Backtrack.SendLerp"); F::Backtrack.SendLerp(); }
	{ PERF_SCOPE("Misc.PingReducer"); F::Misc.PingReducer(); }
	{ PERF_SCOPE("Misc.MicSpam"); F::Misc.MicSpam(); }
#ifdef TEXTMODE
	{ PERF_SCOPE("NamedPipe.Store"); F::NamedPipe.Store(); }
#endif

	{ PERF_SCOPE("Ticks.Move"); F::Ticks.Move(accumulated_extra_samples, bFinalTick); }

	{ PERF_SCOPE("PlayerCore.Run"); F::PlayerCore.Run(); }
	{ PERF_SCOPE("Visuals.Tick"); F::Visuals.Tick(); }
	{ PERF_SCOPE("Output.Move"); F::Output.Move(); }
}
