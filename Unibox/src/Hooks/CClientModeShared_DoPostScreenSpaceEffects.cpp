#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Visuals/ModelStyle/ModelStyle.h"
#include "../Features/Visuals/Glow/Glow.h"
#include "../Features/Visuals/CameraWindow/CameraWindow.h"
#include "../Features/Visuals/Visuals.h"
#include "../Features/Visuals/Materials/Materials.h"
#include "../Features/NavBot/NavRender.h"
#include "../Features/Spectate/Spectate.h"


MAKE_HOOK(CClientModeShared_DoPostScreenSpaceEffects, U::Memory.GetVirtual(I::ClientModeShared, 39), bool,
	void* rcx, const CViewSetup* pSetup)
{
	DEBUG_RETURN(CClientModeShared_DoPostScreenSpaceEffects, rcx, pSetup);

#ifdef TEXTMODE
	return false;
#else
	PERF_SCOPE("Hook.PostScreenEffects");
	if (SDK::CleanScreenshot() || G::Unload || F::CameraWindow.m_bDrawing)
	{
		PERF_ENGINE_SCOPE("Engine.PostScreenEffects");
		return CALL_ORIGINAL(rcx, pSetup);
	}

	auto pLocal = H::Entities.GetLocal();
	{ PERF_SCOPE("Visuals.ProjectileTrace"); F::Visuals.ProjectileTrace(pLocal, H::Entities.GetWeapon()); }
	{ PERF_SCOPE("Visuals.SpyCamera"); F::Visuals.SpyCamera(pLocal); }

	{ PERF_SCOPE("NavRender.World"); F::NavRender.RenderWorld(); }
	{ PERF_SCOPE("Visuals.Triggers"); F::Visuals.Triggers(pLocal); }
	{ PERF_SCOPE("Visuals.DrawEffects"); F::Visuals.DrawEffects(); }
	if (I::EngineVGui->IsGameUIVisible() || !F::Materials.m_bLoaded)
	{
		PERF_ENGINE_SCOPE("Engine.PostScreenEffects");
		return CALL_ORIGINAL(rcx, pSetup);
	}

	{ PERF_SCOPE("ModelStyle.RenderMain"); F::ModelStyle.RenderMain(); }
	{ PERF_SCOPE("Glow.RenderFirst"); F::Glow.RenderFirst(); }
	PERF_ENGINE_SCOPE("Engine.PostScreenEffects");
	return CALL_ORIGINAL(rcx, pSetup);
#endif
}

MAKE_HOOK(CViewRender_DrawViewModels, S::CViewRender_DrawViewModels(), void,
	void* rcx, const CViewSetup& viewRender, bool drawViewmodel)
{
	DEBUG_RETURN(CViewRender_DrawViewModels, rcx, viewRender, drawViewmodel);

#ifndef TEXTMODE
	PERF_SCOPE("Hook.DrawViewModels");
	{
		PERF_ENGINE_SCOPE("Engine.DrawViewModels");
		CALL_ORIGINAL(rcx, viewRender, F::Spectate.HasTarget() && !I::EngineClient->IsHLTV() ? false : drawViewmodel);
	}
	if (SDK::CleanScreenshot() || F::CameraWindow.m_bDrawing || I::EngineVGui->IsGameUIVisible() || !F::Materials.m_bLoaded)
		return;

	{ PERF_SCOPE("Glow.RenderSecond"); F::Glow.RenderSecond(); }
#endif
}
