#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Visuals/CameraWindow/CameraWindow.h"

MAKE_HOOK(CViewRender_RenderView, U::Memory.GetVirtual(I::ViewRender, 6), void,
	void* rcx, const CViewSetup& view, ClearFlags_t nClearFlags, RenderViewInfo_t whatToDraw)
{
	DEBUG_RETURN(CViewRender_RenderView, rcx, view, nClearFlags, whatToDraw);

#ifndef TEXTMODE
	PERF_SCOPE("Hook.RenderView");
	{
		PERF_ENGINE_SCOPE("Engine.RenderView");
		CALL_ORIGINAL(rcx, view, nClearFlags, whatToDraw);
	}
	if (SDK::CleanScreenshot() || G::Unload || F::CameraWindow.m_bDrawing)
		return;

	{ PERF_SCOPE("CameraWindow.RenderView"); F::CameraWindow.RenderView(rcx, view); }
#endif
}
