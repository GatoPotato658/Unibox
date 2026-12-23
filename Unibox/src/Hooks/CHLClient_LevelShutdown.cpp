#include "../SDK/SDK.h"
#include "../Utils/Log/Log.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Aimbot/AimbotProjectile/AimbotProjectile.h"
#include "../Features/Backtrack/Backtrack.h"
#include "../Features/EnginePrediction/EnginePrediction.h"
#include "../Features/EnginePrediction/Doors.h"
#include "../Features/NetworkFix/NetworkFix.h"
#include "../Features/Spectate/Spectate.h"
#include "../Features/Visuals/Chams/Chams.h"
#include "../Features/Visuals/Hitmarker/Hitmarker.h"
#include "../Features/NavBot/NavEngine.h"
#include "../Features/NavBot/WorldTracker.h"
#include "../Features/NavBot/Hazards.h"
#include "../Features/NavBot/Jobs/NavBotJobs.h"
#include "../Features/Misc/AutoVote/AutoVote.h"
#include "../Features/Misc/AutoTranslate/AutoTranslate.h"
#include "../Features/Misc/Radio/Radio.h"
#ifndef TEXTMODE
#include "../Features/Visuals/Radar/Radar.h"
#include "../Features/Visuals/SkinChanger/SkinChanger.h"
#include "../Features/Visuals/Zelensky/ZelenskyMode.h"
#endif

MAKE_HOOK(CHLClient_LevelShutdown, U::Memory.GetVirtual(I::Client, 7), void,
	void* rcx)
{
	DEBUG_RETURN(CHLClient_LevelShutdown, rcx);
	PERF_SCOPE("Hook.LevelShutdown");
	Log::Info("level", "LevelShutdown");

	F::AimbotProjectile.ResetShotDiagnostics();
	F::Backtrack.Reset();
	F::Radio.OnLevelShutdown();
	F::AutoTranslate.OnLevelShutdown();
	F::NetworkFix.Reset();
	F::Chams.Reset();
	F::D3DMaterials.Unload();
	F::Hitmarker.Clear();
	H::Entities.RemovePrecipitation(false);
	H::Entities.Clear(true);
	F::Doors.Clear();
	F::EnginePrediction.Unload();
	F::Spectate.Reset();
	G::TriggerStorage.clear();
	G::PasstimeGoalStorage.clear();
	G::PayloadPathStorage.clear();
	G::FlagHomeStorage.clear();
	G::SupplySpawnStorage.clear();
	G::ControlPointStorage.clear();
	G::DoorStorage.clear();
	G::DoorTriggerStorage.clear();
	G::MapStorageRevision++;
	SDK::InvalidateMapEntityStorage();
	F::NavEngine.ClearRespawnRooms();
	F::WorldTracker.OnLevelShutdown();
	F::Hazards.Reset();
	F::NavBotSupplies.ResetCachedOrigins();
	F::AutoVote.Reset();
#ifndef TEXTMODE
	F::Radar.Reset();
	F::SkinChanger.OnLevelShutdown();
	F::ZelenskyMode.OnLevelShutdown();
#endif

	{
		PERF_ENGINE_SCOPE("Engine.LevelShutdown");
		CALL_ORIGINAL(rcx);
	}
}
