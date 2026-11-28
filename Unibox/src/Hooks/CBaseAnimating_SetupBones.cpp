#include "../SDK/SDK.h"

#include "../Features/Backtrack/Backtrack.h"


MAKE_HOOK(CBaseAnimating_SetupBones, S::CBaseAnimating_SetupBones(), bool,
	void* rcx, matrix3x4* pBoneToWorldOut, int nMaxBones, int boneMask, float currentTime)
{
	DEBUG_RETURN(CBaseAnimating_SetupBones, rcx, pBoneToWorldOut, nMaxBones, boneMask, currentTime);

	if (G::Unload || !Vars::Misc::Game::SetupBonesOptimization.Value || F::Backtrack.IsSettingUpBones() || !rcx)
		return CALL_ORIGINAL(rcx, pBoneToWorldOut, nMaxBones, boneMask, currentTime);

	const auto pAnimating = reinterpret_cast<CBaseEntity*>(uintptr_t(rcx) - 8);
	if (!pAnimating->IsPlayer() || pAnimating->entindex() == I::EngineClient->GetLocalPlayer())
		return CALL_ORIGINAL(rcx, pBoneToWorldOut, nMaxBones, boneMask, currentTime);

	auto pHeader = pAnimating->GetStudiomodel();
	auto& aBones = pAnimating->As<CBaseAnimating>()->m_CachedBoneData();
	if (!pHeader || aBones.Count() != pHeader->numbones)
		return CALL_ORIGINAL(rcx, pBoneToWorldOut, nMaxBones, boneMask, currentTime);

	const int iIndex = pAnimating->entindex();
	const float flSimTime = pAnimating->m_flSimulationTime();
	const auto pLatest = F::Backtrack.GetLatestRecord(pAnimating);
	const bool bBacktrackBuilt = pLatest && pLatest->m_flSimTime == flSimTime;
	if (!bBacktrackBuilt && iIndex > 0 && iIndex < MAX_PLAYERS)
	{
		static std::array<CBaseEntity*, MAX_PLAYERS> s_aLastEnt = {};
		static std::array<float, MAX_PLAYERS> s_aLastSimTime = {};
		if (s_aLastEnt[iIndex] != pAnimating || s_aLastSimTime[iIndex] != flSimTime)
		{
			s_aLastEnt[iIndex] = pAnimating;
			s_aLastSimTime[iIndex] = flSimTime;
			return CALL_ORIGINAL(rcx, pBoneToWorldOut, nMaxBones, boneMask, currentTime);
		}
	}

	if (pBoneToWorldOut)
	{
		if (nMaxBones >= aBones.Count())
			memcpy(pBoneToWorldOut, aBones.Base(), sizeof(matrix3x4) * aBones.Count());
		else
			return false;
	}

	return true;
}
