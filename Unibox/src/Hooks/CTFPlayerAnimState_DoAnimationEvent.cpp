#include "../SDK/SDK.h"

MAKE_HOOK(CTFPlayerAnimState_DoAnimationEvent, S::CTFPlayerAnimState_DoAnimationEvent(), void,
	void* rcx, PlayerAnimEvent_t event, int nData)
{
	DEBUG_RETURN(CTFPlayerAnimState_DoAnimationEvent, rcx, event, nData);

	auto pAnimState = reinterpret_cast<CTFPlayerAnimState*>(rcx);
	auto pPlayer = pAnimState->GetTFPlayer();
	const float flAnimTime = pPlayer ? H::Entities.GetAnimTime(pPlayer->entindex()) : 0.f;
	if (!flAnimTime || G::UpdatingAnims || !Vars::Aimbot::Hitscan::BoneReconstruction.Value
		|| pPlayer->entindex() == I::EngineClient->GetLocalPlayer())
		return CALL_ORIGINAL(rcx, event, nData);

	const float flOldCurTime = I::GlobalVars->curtime;
	I::GlobalVars->curtime = flAnimTime;
	CALL_ORIGINAL(rcx, event, nData);
	I::GlobalVars->curtime = flOldCurTime;

	if (event == PLAYERANIMEVENT_JUMP)
	{
		pAnimState->m_bFirstJumpFrame = false;
		H::Entities.SetCycleError(pPlayer->entindex(), 0.f);
	}
}
