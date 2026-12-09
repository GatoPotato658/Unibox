#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Visuals/Materials/Materials.h"

#include <cstring>

static int GetRepresentativeTextureOffset(IMaterial* pMaterial)
{
	static int s_iOffset = -1;
	if (s_iOffset != -1)
		return s_iOffset;

	const auto* pFn = reinterpret_cast<const uint8_t*>(U::Memory.GetVirtual(pMaterial, 6));
	if (!pFn)
		return 0;

	for (int i = 0; i <= 32; ++i)
	{
		if (pFn[i] == 0x48 && pFn[i + 1] == 0x8B && pFn[i + 2] == 0x8B
			&& pFn[i + 7] == 0x48 && pFn[i + 8] == 0x85 && pFn[i + 9] == 0xC9)
		{
			int iDisp = 0;
			std::memcpy(&iDisp, pFn + i + 3, sizeof(iDisp));
			if (iDisp >= 0x40 && iDisp <= 0x400)
			{
				s_iOffset = iDisp;
				return s_iOffset;
			}
		}
	}

	s_iOffset = 0;
	return 0;
}

static void CallUncacheOriginal(void* pOriginal, IMaterial* rcx, bool bPreserveVars)
{
	const unsigned iDepth = Profiler::CaptureDepth();
	__try { reinterpret_cast<void(__fastcall*)(IMaterial*, bool)>(pOriginal)(rcx, bPreserveVars); }
	__except (EXCEPTION_EXECUTE_HANDLER) { Profiler::RestoreDepth(iDepth); }
}

MAKE_HOOK(CMaterial_Uncache, S::CMaterial_Uncache(), void,
	IMaterial* rcx, bool bPreserveVars)
{
	DEBUG_RETURN(CMaterial_Uncache, rcx, bPreserveVars);

	if (F::Materials.IsCustomMaterial(rcx))
		return;

	CallUncacheOriginal(Hook.m_pOriginal, rcx, bPreserveVars);
	if (!bPreserveVars && rcx)
	{
		if (const int iOffset = GetRepresentativeTextureOffset(rcx))
			*reinterpret_cast<ITexture**>(reinterpret_cast<uintptr_t>(rcx) + iOffset) = nullptr;
	}
}
