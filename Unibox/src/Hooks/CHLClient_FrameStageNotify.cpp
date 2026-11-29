#include "../SDK/SDK.h"

#include "../Features/Aimbot/Aimbot.h"
#include "../Features/Aimbot/AimbotProjectile/AimbotProjectile.h"
#include "../Features/Aimbot/AimbotProjectile/ProjProfiler.h"
#include "../Features/Aimbot/AutoDetonate/AutoDetonate.h"
#include "../Features/Backtrack/Backtrack.h"
#include "../Features/Binds/Binds.h"
#include "../Features/CheatDetection/CheatDetection.h"
#include "../Features/CritHack/CritHack.h"
#include "../Features/EnginePrediction/Doors.h"
#include "../Features/NetworkFix/NetworkFix.h"
#include "../Features/Players/PlayerUtils.h"
#include "../Features/Resolver/Resolver.h"
#include "../Features/Simulation/CartSim/CartSim.h"
#include "../Features/Simulation/MovementSimulation/MovementSimulation.h"
#include "../Features/Spectate/Spectate.h"
#include "../Features/Visuals/Visuals.h"
#include "../Features/Visuals/ESP/ESP.h"
#include "../Features/Visuals/Chams/Chams.h"
#include "../Features/Visuals/Glow/Glow.h"
#include "../Features/Visuals/Groups/Groups.h"
#include "../Features/Visuals/Materials/Materials.h"
#include "../Features/Visuals/OffscreenArrows/OffscreenArrows.h"
#include "../Features/Visuals/Radar/Radar.h"
#ifndef TEXTMODE
#include "../Features/Visuals/SkinChanger/SkinChanger.h"
#include "../Features/Ticks/Ticks.h"
#include "../Features/NoSpread/NoSpreadHitscan/NoSpreadHitscan.h"
#include "../Features/Visuals/PlayerConditions/PlayerConditions.h"
#include "../Features/Visuals/SpectatorList/SpectatorList.h"
#include "../Features/NavBot/NavRender.h"
#endif
#ifdef TEXTMODE
#include "../Features/Misc/AutoQueue/AutoQueue.h"
#include "../Features/Misc/NamedPipe/NamedPipe.h"
#endif 

MAKE_HOOK(CHLClient_FrameStageNotify, U::Memory.GetVirtual(I::Client, 35), void,
	void* rcx, ClientFrameStage_t curStage)
{
	DEBUG_RETURN(CHLClient_FrameStageNotify, rcx, curStage);
	PROJ_FRAME(curStage == FRAME_NET_UPDATE_END ? "NetUpdateEnd" : curStage == FRAME_RENDER_START ? "RenderStart" : nullptr, -1);

#ifndef TEXTMODE
	if (curStage == FRAME_NET_UPDATE_POSTDATAUPDATE_START)
		F::SkinChanger.Apply();
#endif
	if (curStage == FRAME_NET_UPDATE_POSTDATAUPDATE_END && !G::Unload)
		F::NetworkFix.RestoreCompressed();

	{
		PROJ_ZONE_ROOT(FrameStageEngine);
		CALL_ORIGINAL(rcx, curStage);
	}

	if (curStage == FRAME_NET_UPDATE_POSTDATAUPDATE_END && !G::Unload)
		F::Doors.PostDataUpdate();

#ifndef TEXTMODE
	if (curStage == FRAME_RENDER_START)
		F::Materials.ServicePendingOperation();
#endif

	if (G::Unload) 
		return;

	switch (curStage)
	{
	case FRAME_NET_UPDATE_START:
	{
#ifndef TEXTMODE
		auto pLocal = H::Entities.GetLocal();
		F::Spectate.NetUpdateStart(pLocal);
#endif
		H::Entities.Clear();
		break;
	}
	case FRAME_NET_UPDATE_END:
	{
		{ PROJ_ZONE(EntityStore); H::Entities.Store(); }
		{ PROJ_ZONE(PlayerStore); F::PlayerUtils.Store(); }

		{ PROJ_ZONE(BacktrackStore); F::Backtrack.Store(); }
		{ PROJ_ZONE(MoveStore); F::MoveSim.Store(); }
		{ PROJ_ZONE(CartStore); F::CartSim.Store(); }
		{ PROJ_ZONE(CritStore); F::CritHack.Store(); }
		{ PROJ_ZONE(DetonateStore); F::AutoDetonate.Store(); }
		F::AimbotProjectile.UpdateShotDiagnostics();
#ifndef TEXTMODE
		auto pLocal = H::Entities.GetLocal();
		{
			PROJ_ZONE(VisualStore);
			F::Aimbot.Store();
			F::Groups.Store(pLocal);
			F::ESP.Store(pLocal);
			F::Chams.Store(pLocal);
			F::Glow.Store(pLocal);
			F::OffscreenArrows.Store();
			F::Visuals.Store();
		}
#endif

		{ PROJ_ZONE(DetectionStore); F::CheatDetection.Run(); }
#ifndef TEXTMODE
		F::Spectate.NetUpdateEnd(pLocal);

		F::Visuals.Modulate();
		F::Visuals.DrawHitboxes(1);
#endif
		break;
	}
	case FRAME_RENDER_START:
#ifndef TEXTMODE
		if (I::EngineClient && I::EngineClient->IsTakingScreenshot())
			SDK::NotifyCleanScreenshot();
		SDK::UpdateSteamScreenshotHook();
		{
			PROJ_ZONE(RenderCache);
			auto pLocal = H::Entities.GetLocal();
			F::Radar.Store(pLocal);
			F::Ticks.CacheDrawInfo(pLocal);
			F::Backtrack.CacheDrawInfo(pLocal);
			F::NoSpreadHitscan.CacheDrawInfo(pLocal);
			F::PlayerConditions.CacheDrawInfo(pLocal);
			F::SpectatorList.CacheDrawInfo(pLocal);
			F::NavRender.CacheIndicators(pLocal);
			F::SkinChanger.CacheMenuInfo(H::Entities.GetWeapon());
			F::SkinChanger.Service();
			if (pLocal) F::Visuals.Precipitation();
		}
#endif
#ifdef TEXTMODE
		F::AutoQueue.Run();
		F::NamedPipe.ProcessCommandQueue();
#endif
		for (auto& tBind : F::Binds.m_vBinds)
		{	// don't drop inputs for binds
			if (tBind.m_iType != BindEnum::Key)
				continue;

			auto& tKey = tBind.m_tKeyStorage;

			bool bOldIsDown = tKey.m_bIsDown;
			bool bOldIsPressed = tKey.m_bIsPressed;
			bool bOldIsDouble = tKey.m_bIsDouble;
			bool bOldIsReleased = tKey.m_bIsReleased;

			U::KeyHandler.StoreKey(tBind.m_iKey, &tKey);

			tKey.m_bIsDown = tKey.m_bIsDown || bOldIsDown;
			tKey.m_bIsPressed = tKey.m_bIsPressed || bOldIsPressed;
			tKey.m_bIsDouble = tKey.m_bIsDouble || bOldIsDouble;
			tKey.m_bIsReleased = tKey.m_bIsReleased || bOldIsReleased;
		}
	}
}
