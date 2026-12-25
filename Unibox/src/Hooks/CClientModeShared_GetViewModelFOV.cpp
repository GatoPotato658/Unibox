#include "../SDK/SDK.h"

MAKE_HOOK(CClientModeShared_GetViewModelFOV, U::Memory.GetVirtual(I::ClientModeShared, 32), float,
	void* rcx)
{
	DEBUG_RETURN(CClientModeShared_GetViewModelFOV, rcx);

#ifndef TEXTMODE
	static auto default_fov = H::ConVars.FindVar("default_fov");
	const float flOverride = Vars::Visuals::Viewmodel::FieldOfView.Value;
	if (flOverride && default_fov && H::Entities.GetLocal() && !SDK::CleanScreenshot())
		return flOverride + default_fov->GetFloat() - G::FOV;
#endif

	return CALL_ORIGINAL(rcx);
}
