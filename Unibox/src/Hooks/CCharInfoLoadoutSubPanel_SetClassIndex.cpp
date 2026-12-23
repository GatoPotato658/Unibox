#include "../SDK/SDK.h"


static constexpr int GetLoadoutClass(int iClass)
{
	return iClass > TF_CLASS_UNDEFINED && iClass < TF_CLASS_CIVILIAN ? iClass : TF_CLASS_UNDEFINED;
}

MAKE_HOOK(CCharInfoLoadoutSubPanel_SetClassIndex, S::CCharInfoLoadoutSubPanel_SetClassIndex(), void,
	void* rcx, int iClass, bool bOpenClassLoadout)
{
	DEBUG_RETURN(CCharInfoLoadoutSubPanel_SetClassIndex, rcx, iClass, bOpenClassLoadout);

	CALL_ORIGINAL(rcx, GetLoadoutClass(iClass), bOpenClassLoadout);
}
