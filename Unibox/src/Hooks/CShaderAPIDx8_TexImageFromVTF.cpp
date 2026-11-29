#ifndef TEXTMODE
#include "../SDK/SDK.h"

MAKE_HOOK(CShaderAPIDx8_TexImageFromVTF, S::CShaderAPIDx8_TexImageFromVTF(), void,
	void* rcx, void* pVTFTexture, unsigned int iFrame)
{
	DEBUG_RETURN(CShaderAPIDx8_TexImageFromVTF, rcx, pVTFTexture, iFrame);

	if (!pVTFTexture)
		return;

	CALL_ORIGINAL(rcx, pVTFTexture, iFrame);
}
#endif
