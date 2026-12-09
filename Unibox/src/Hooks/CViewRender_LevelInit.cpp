#include "../SDK/SDK.h"
#include "../Utils/Log/Log.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Visuals/Materials/Materials.h"
#include "../Features/Visuals/Visuals.h"
#include "../Features/Backtrack/Backtrack.h"
#include "../Features/EnginePrediction/Doors.h"
#include "../Features/Ticks/Ticks.h"
#include "../Features/NetworkFix/NetworkFix.h"
#include "../Features/NoSpread/NoSpreadHitscan/NoSpreadHitscan.h"
#include "../Features/CheatDetection/CheatDetection.h"
#include "../Features/Resolver/Resolver.h"
#include "../Features/Spectate/Spectate.h"
#include "../Features/NavBot/Objectives.h"
#include "../Features/NavBot/WorldTracker.h"
#include "../Features/NavBot/NavBotCore.h"
#include "../Features/NavBot/NavEngine.h"
#include "../Features/Killstreak/Killstreak.h"
#include "../Features/FollowBot/FollowBot.h"
#include "../Features/Aimbot/AimbotProjectile/AimbotProjectile.h"

MAKE_HOOK(CViewRender_LevelInit, U::Memory.GetVirtual(I::ViewRender, 1), void,
	void* rcx)
{
	DEBUG_RETURN(CViewRender_LevelInit, rcx);
	PERF_SCOPE("Hook.LevelInit");

	{
		PERF_ENGINE_SCOPE("Engine.LevelInit");
		CALL_ORIGINAL(rcx);
	}
	if (G::Unload)
		return;
	Log::Info("level", "LevelInit: {}", I::EngineClient && I::EngineClient->GetLevelName() ? I::EngineClient->GetLevelName() : "unknown");

#ifndef TEXTMODE
	F::Materials.RefreshMaterials();
	F::Visuals.OverrideWorldTextures();
	F::Killstreak.Reset();
	F::Spectate.Reset();
#endif

	CBaseAnimating::ResetAimStudio();
	F::Backtrack.Reset();
	F::NetworkFix.Reset();
	F::Ticks.Reset();
	F::Doors.Clear();
	F::NoSpreadHitscan.Reset();
	F::CheatDetection.Reset();
	F::Resolver.Reset();
	F::GameObjectiveController.Reset();
	F::WorldTracker.OnLevelInit();
	F::NavEngine.Reset();
	F::NavBotCore.Reset();
	F::BotUtils.Reset();
	F::FollowBot.Reset();

	G::WranglerSecondFireTime = F::AimbotProjectile.m_flAimAnglesSetTime = 0.f;
	F::AimbotProjectile.ResetPreview();
}
