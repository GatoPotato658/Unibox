#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Visuals/ESP/ESP.h"
#include "../Features/Visuals/OffscreenArrows/OffscreenArrows.h"
#include "../Features/Visuals/CameraWindow/CameraWindow.h"
#include "../Features/Visuals/Visuals.h"
#include "../Features/Visuals/Hitmarker/Hitmarker.h"
#include "../Features/Backtrack/Backtrack.h"
#include "../Features/Aimbot/Aimbot.h"
#include "../Features/PacketManip/AntiAim/AntiAim.h"
#include "../Features/NavBot/NavRender.h"
#include "../Features/Misc/AutoQueue/AutoQueue.h"
#include "../Features/Misc/AutoTranslate/AutoTranslate.h"
#include "../Features/Visuals/Materials/Materials.h"
#include "../Features/Debug/Debug.h"
#include "../Features/Aimbot/AimbotProjectile/ProjProfiler.h"
#ifndef TEXTMODE
#include "../Features/Visuals/SkinChanger/SkinChanger.h"
#endif

MAKE_HOOK(IEngineVGui_Paint, U::Memory.GetVirtual(I::EngineVGui, 14), void,
	void* rcx, int iMode)
{
	DEBUG_RETURN(IEngineVGui_Paint, rcx, iMode);
	PERF_SCOPE("Hook.VGuiPaint");

	if (G::Unload)
		return CALL_ORIGINAL(rcx, iMode);

	{ PERF_SCOPE("AutoQueue.Run"); F::AutoQueue.Run(); }
	{ PERF_SCOPE("AutoTranslate.Run"); F::AutoTranslate.Run(); }

#ifndef TEXTMODE
	if ((iMode & PAINT_UIPANELS) && I::EngineClient && !I::EngineClient->IsInGame())
		{ PERF_SCOPE("SkinChanger.Service"); F::SkinChanger.Service(); }
#endif

	if (iMode & PAINT_UIPANELS)
	{
		H::Draw.UpdateKeyStrings();
	}
	else if (iMode & PAINT_INGAMEPANELS)
	{
		PERF_SCOPE("VGui.InGamePanels");
		H::Draw.UpdateScreenSize();
		H::Draw.UpdateW2SMatrix();

		auto pLocal = H::Entities.GetLocal();

		{
			CTFPlayer* pCacheFor = SDK::TakingScreenshot() ? nullptr : pLocal;
			{
				PERF_SCOPE("ESP.CacheDrawInfo");
				F::ESP.CacheDrawInfo(pCacheFor);
			}
			{ PERF_SCOPE("Aimbot.CacheDrawInfo"); F::Aimbot.CacheDrawInfo(pCacheFor); }
			{ PERF_SCOPE("Visuals.CacheBestAimPos"); F::Visuals.CacheBestAimPos(pCacheFor); }
			{ PERF_SCOPE("Hitmarker.CacheDrawInfo"); F::Hitmarker.CacheDrawInfo(pCacheFor); }
			{ PERF_SCOPE("OffscreenArrows.CacheDrawInfo"); F::OffscreenArrows.CacheDrawInfo(pCacheFor); }
		}

		if (!SDK::CleanScreenshot())
		{
			PERF_SCOPE("VGui.Overlay");
			if (pLocal)
			{
				PERF_SCOPE("CameraWindow.Draw");
				F::CameraWindow.Draw();
			}
			H::Draw.Start(true);
			if (pLocal)
			{
				{ PERF_SCOPE("AntiAim.Draw"); F::AntiAim.Draw(pLocal); }
				{ PERF_SCOPE("Visuals.DrawPickupTimers"); F::Visuals.DrawPickupTimers(); }

				{ PERF_SCOPE("NavRender.Overlay"); F::NavRender.DrawOverlay(pLocal); }

#ifdef DEBUG_INFO
				{ PERF_SCOPE("Debug.Draw"); F::Debug.Draw(pLocal); }
#endif
			}
			H::Draw.End();
		}
	}

	{ PERF_SCOPE("Engine.VGuiPaint"); CALL_ORIGINAL(rcx, iMode); }
}
