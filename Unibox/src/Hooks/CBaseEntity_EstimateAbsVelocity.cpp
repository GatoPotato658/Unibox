#include "../SDK/SDK.h"
#include "../Features/PoseSolver/PoseSolver.h"
#include "../Features/EnginePrediction/EnginePrediction.h"

MAKE_HOOK(CBaseEntity_EstimateAbsVelocity, S::CBaseEntity_EstimateAbsVelocity(), void,
	void* rcx, Vector& vel)
{
	DEBUG_RETURN(CBaseEntity_EstimateAbsVelocity, rcx, vel);

	auto pPlayer = reinterpret_cast<CTFPlayer*>(rcx);
	if (!pPlayer->IsPlayer())
		return CALL_ORIGINAL(rcx, vel);

	if (pPlayer->entindex() == I::EngineClient->GetLocalPlayer())
	{
		vel = pPlayer->m_vecVelocity();
		return;
	}

	if (!Vars::Visuals::Removals::Interpolation.Value)
	{
		CALL_ORIGINAL(rcx, vel);
		vel.z = pPlayer->m_vecVelocity().z;
	}
	else
		vel = pPlayer->m_vecVelocity();

	if (pPlayer->IsOnGround() && vel.Length2DSqr() < 2.f)
	{
		bool bMinwalk;
		if (F::PoseSolver.GetAngles(pPlayer, nullptr, nullptr, &bMinwalk) && bMinwalk)
			vel = { 1, 1 };
	}
}