#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/EnginePrediction/EnginePrediction.h"
#include "../Features/EnginePrediction/Doors.h"
#include "../Features/NetworkFix/NetworkFix.h"
#include "../Features/Ticks/Ticks.h"


MAKE_HOOK(CPrediction_RunSimulation, S::CPrediction_RunSimulation(), void,
	void* rcx, int current_command, float curtime, CUserCmd* cmd, CTFPlayer* localPlayer)
{
	DEBUG_RETURN(CPrediction_RunSimulation, rcx, current_command, curtime, cmd, localPlayer);
	PERF_SCOPE("Hook.RunSimulation");

	if (G::Unload)
	{
		PERF_ENGINE_SCOPE("Engine.RunSimulation");
		return CALL_ORIGINAL(rcx, current_command, curtime, cmd, localPlayer);
	}

	if (F::Ticks.AdjustTickbase(localPlayer, current_command))
		curtime = TICKS_TO_TIME(localPlayer->m_nTickBase());

	F::Doors.Pose(current_command);
	F::EnginePrediction.AdjustPlayers(localPlayer);
	{
		PERF_ENGINE_SCOPE("Engine.RunSimulation");
		CALL_ORIGINAL(rcx, current_command, curtime, cmd, localPlayer);
	}
	F::EnginePrediction.RestorePlayers();
	F::Doors.RecordPredicted(current_command, localPlayer);
	F::Doors.Restore();

	F::NetworkFix.StorePredicted(localPlayer, current_command);
}
