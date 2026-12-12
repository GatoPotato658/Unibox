#include "../SDK/SDK.h"
#include "../Features/Backtrack/Backtrack.h"
#include "../Features/Aimbot/AimbotProjectile/ProjProfiler.h"


MAKE_HOOK(CTFPlayer_BuildTransformations, S::CTFPlayer_BuildTransformations(), void,
	void* rcx, CStudioHdr* hdr, Vector* pos, Quaternion q[], const matrix3x4& cameraTransform, int boneMask, void* boneComputed)
{
	DEBUG_RETURN(CTFPlayer_BuildTransformations, rcx, hdr, pos, q, cameraTransform, boneMask, boneComputed);

	if (F::Backtrack.IsSettingUpBones())
	{
		PROJ_ZONE(EngineBuildTransformations);
		return CALL_ORIGINAL(rcx, hdr, pos, q, cameraTransform, boneMask, boneComputed);
	}

	auto pPlayer = reinterpret_cast<CTFPlayer*>(rcx);
	auto iOriginal = pPlayer->m_fFlags();
	pPlayer->m_fFlags() &= ~FL_DUCKING;

	{
		PROJ_ZONE(EngineBuildTransformations);
		CALL_ORIGINAL(rcx, hdr, pos, q, cameraTransform, boneMask, boneComputed);
	}

	pPlayer->m_fFlags() = iOriginal;
}
