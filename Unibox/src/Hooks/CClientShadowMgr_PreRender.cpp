#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Visuals/CameraWindow/CameraWindow.h"


MAKE_HOOK(CClientShadowMgr_PreRender, S::CClientShadowMgr_PreRender(), void,
	void* rcx)
{
	DEBUG_RETURN(CClientShadowMgr_PreRender, rcx);
	PERF_SCOPE("Hook.ShadowPreRender");

	if (F::CameraWindow.m_bDrawing)
		return;

	PERF_ENGINE_SCOPE("Engine.ShadowPreRender");
	CALL_ORIGINAL(rcx);
}
