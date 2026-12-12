#include "AngleOffset.h"

#include "../../PManip/Desync/Desync.h"
#include "../../Ticks/Ticks.h"
#include "../Groups/Groups.h"

void CAngleOffset::Run(CTFPlayer* pLocal)
{
	if (!pLocal || !pLocal->IsAlive() || pLocal->IsAGhost()
		|| !F::Desync.DesyncOn() && (!Vars::Choke::Mode.Value || F::Ticks.m_iShiftedTicks == F::Ticks.m_iMaxShift))
	{
		bBonesSetup = false;
		return;
	}

	auto pGroup = F::Groups.GetGroup(TargetsEnum::AngleOffset, nullptr);
	if (!pGroup || !pGroup->m_tModelStyle(true) && !pGroup->m_tGlow())
	{
		bBonesSetup = false;
		return;
	}

	auto pAnimState = pLocal->m_PlayerAnimState();
	if (!pAnimState)
		return;

	float flOldFrameTime = I::GlobalVars->frametime;
	int nOldSequence = pLocal->m_nSequence();
	float flOldCycle = pLocal->m_flCycle();
	auto pOldPoseParams = pLocal->m_flPoseParameter();
	char pOldAnimState[sizeof(CTFPlayerAnimState)];
	memcpy(pOldAnimState, pAnimState, sizeof(CTFPlayerAnimState));

	I::GlobalVars->frametime = 0.f;
	Vec2 vAngle = { std::clamp(F::Desync.vShownAngles.x, -89.f, 89.f), F::Desync.vShownAngles.y };
	if (pLocal->IsTaunting() && pLocal->m_bAllowMoveDuringTaunt())
		pLocal->m_flTauntYaw() = vAngle.y;
	pAnimState->Update(pAnimState->m_flCurrentFeetYaw = vAngle.y, vAngle.x);
	pLocal->InvalidateBoneCache();
	bBonesSetup = pLocal->SetupBones(aBones, MAXSTUDIOBONES, BONE_USED_BY_ANYTHING, I::GlobalVars->curtime);

	I::GlobalVars->frametime = flOldFrameTime;
	pLocal->m_nSequence() = nOldSequence;
	pLocal->m_flCycle() = flOldCycle;
	pLocal->m_flPoseParameter() = pOldPoseParams;
	memcpy(pAnimState, pOldAnimState, sizeof(CTFPlayerAnimState));
}
