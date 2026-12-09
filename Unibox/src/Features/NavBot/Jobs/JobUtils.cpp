#include "NavBotJobs.h"
#include "../Hazards.h"

#include <algorithm>
#include <queue>
#include <unordered_set>

namespace NavJobUtils
{
	bool IsBeingHealed(CTFPlayer* pLocal)
	{
		if (!pLocal)
			return false;

		for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerTeam))
		{
			auto pTeammate = pEntity ? pEntity->As<CTFPlayer>() : nullptr;
			if (!pTeammate || pTeammate == pLocal || pTeammate->IsDormant() || !pTeammate->IsAlive()
				|| pTeammate->m_iClass() != TF_CLASS_MEDIC)
				continue;

			auto pMedigunEntity = pTeammate->GetWeaponInSlot(SLOT_SECONDARY);
			auto pMedigun = pMedigunEntity ? pMedigunEntity->As<CWeaponMedigun>() : nullptr;
			if (pMedigun && pMedigun->m_hHealingTarget().Get() == pLocal)
				return true;
		}

		if (!pLocal->InCond(TF_COND_HEALTH_BUFF))
			return false;

		const Vector vLocalOrigin = pLocal->GetAbsOrigin();
		for (auto pEntity : H::Entities.GetGroup(EntityEnum::BuildingTeam))
		{
			if (!pEntity || pEntity->IsDormant() || pEntity->GetClassID() != ETFClassID::CObjectDispenser)
				continue;

			const Vector vDisp = pEntity->GetAbsOrigin();
			if ((vLocalOrigin - vDisp).Length2D() <= 80.f && std::fabs(vLocalOrigin.z - vDisp.z) <= 68.f)
				return false;
		}

		return true;
	}

	bool TryNavToAreaScores(std::vector<NavAreaScore_t>& vAreaScores, PriorityListEnum::PriorityListEnum ePriority, bool bLowestScoreFirst, size_t nMaxAttempts)
	{
		if (vAreaScores.empty())
			return false;

		std::sort(vAreaScores.begin(), vAreaScores.end(), [bLowestScoreFirst](const NavAreaScore_t& a, const NavAreaScore_t& b)
			{
				return bLowestScoreFirst ? a.m_flScore < b.m_flScore : a.m_flScore > b.m_flScore;
			});

		size_t nAttempts = 0;
		for (const auto& tAreaScore : vAreaScores)
		{
			if (!tAreaScore.m_pArea)
				continue;

			if (nMaxAttempts && nAttempts++ >= nMaxAttempts)
				break;

			if (F::NavEngine.NavTo(tAreaScore.m_pArea->m_vCenter, ePriority))
				return true;
		}

		return false;
	}
}

namespace NavAreaUtils
{
	bool FindClosestHidingSpot(CNavArea* pArea, const Vector& vVischeckPoint, int iMaxDepth, std::pair<CNavArea*, int>& tOut, bool bVischeck, int iStartDepth)
	{
		tOut = {};
		if (!pArea || iMaxDepth <= iStartDepth)
			return false;
		if (!bVischeck)
		{
			tOut = { pArea, iStartDepth };
			return true;
		}

		std::queue<std::pair<CNavArea*, int>> qAreas;
		std::unordered_set<CNavArea*> setVisited;
		qAreas.push({ pArea, iStartDepth });
		setVisited.insert(pArea);

		constexpr size_t kMaxVisited = 192;
		while (!qAreas.empty())
		{
			if (setVisited.size() > kMaxVisited)
				break;

			auto [pCurrentArea, iDepth] = qAreas.front();
			qAreas.pop();

			Vector vAreaOrigin = pCurrentArea->m_vCenter;
			vAreaOrigin.z += PLAYER_CROUCHED_JUMP_HEIGHT;
			if (!F::Hazards.HasLethalHazard(pCurrentArea) && !F::NavEngine.IsVectorVisibleNavigation(vAreaOrigin, vVischeckPoint))
			{
				tOut = { pCurrentArea, iDepth };
				return true;
			}

			if (iDepth + 1 >= iMaxDepth)
				continue;
			for (const auto& tConnection : pCurrentArea->m_vConnections)
				if (tConnection.m_pArea && setVisited.insert(tConnection.m_pArea).second)
					qAreas.push({ tConnection.m_pArea, iDepth + 1 });
		}
		return false;
	}
}
