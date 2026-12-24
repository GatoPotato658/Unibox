#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

#include "../Features/Resolver/Resolver.h"

MAKE_HOOK(CTFPlayer_UpdateClientSideAnimation, S::CTFPlayer_UpdateClientSideAnimation(), void,
	void* rcx)
{
	DEBUG_RETURN(CTFPlayer_UpdateClientSideAnimation, rcx);
	PERF_SCOPE("Hook.UpdateClientSideAnimation");

	auto pPlayer = reinterpret_cast<CTFPlayer*>(rcx);
	if ((!G::UpdatingAnims && (Vars::Visuals::Removals::Interpolation.Value || Vars::Aimbot::Hitscan::BoneReconstruction.Value))
		|| (pPlayer->entindex() == I::EngineClient->GetLocalPlayer() && !I::EngineClient->IsPlayingDemo()))
		return;

	const auto pDecision = F::Resolver.GetDecision(pPlayer);
	const float flSentPitch = pDecision ? pPlayer->m_angEyeAnglesX() : 0.f;
	const float flSentYaw = pDecision ? pPlayer->m_angEyeAnglesY() : 0.f;
	if (pDecision)
	{
		if (pDecision->m_bPitch)
			pPlayer->m_angEyeAnglesX() = pDecision->m_flPitch;

		if (auto pAnimState = pDecision->m_bFeet ? pPlayer->m_PlayerAnimState() : nullptr)
		{
			if (pAnimState->m_PoseParameterData.m_flLastAimTurnTime <= 0.f)
				pAnimState->m_PoseParameterData.m_flLastAimTurnTime = I::GlobalVars->curtime;
			pAnimState->m_flGoalFeetYaw = pAnimState->m_flCurrentFeetYaw = pDecision->m_flFeetYaw;
			pPlayer->m_angEyeAnglesY() = ResolverCore::AnimationEyeYaw(flSentYaw, pDecision->m_flFeetYaw);
		}
	}

	{
		PERF_ENGINE_SCOPE("Engine.UpdateClientSideAnimation");
		CALL_ORIGINAL(rcx);
	}

	if (pDecision)
	{
		pPlayer->m_angEyeAnglesX() = flSentPitch;
		pPlayer->m_angEyeAnglesY() = flSentYaw;
	}
}
