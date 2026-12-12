#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Visuals/ModelStyle/ModelStyle.h"
#include "../Features/Visuals/Glow/Glow.h"
#include "../Features/Visuals/Materials/Materials.h"

MAKE_HOOK(IVModelRender_ForcedMaterialOverride, U::Memory.GetVirtual(I::ModelRender, 1), void,
	IVModelRender* rcx, IMaterial* mat, OverrideType_t type)
{
	DEBUG_RETURN(IVModelRender_ForcedMaterialOverride, rcx, mat, type);
	PERF_SCOPE("Hook.ForcedMaterialOverride");

#ifndef TEXTMODE
	if ((F::ModelStyle.m_bRendering && !F::ModelStyle.m_bAllowOverride) || F::Glow.m_bRendering)
		return;

	PERF_ENGINE_SCOPE("Engine.ForcedMaterialOverride");
	CALL_ORIGINAL(rcx, mat, type);
#endif
}
