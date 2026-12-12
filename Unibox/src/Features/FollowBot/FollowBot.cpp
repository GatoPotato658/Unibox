#include "FollowBot.h"
#include "../Misc/Misc.h"
#include "../Players/PlayerUtils.h"
#include "../NavBot/BotUtils.h"
#include "../NavBot/NavEngine.h"

static bool HasManualMovementInput(CUserCmd* pCmd)
{
	return pCmd && (pCmd->buttons & (IN_FORWARD | IN_BACK | IN_MOVERIGHT | IN_MOVELEFT)) && !F::Misc.m_bAntiAFK;
}

static void SyncBestSlot(CTFPlayer* pLocal)
{
	if (F::BotUtils.m_iCurrentSlot != F::BotUtils.m_iBestSlot)
		F::BotUtils.SetSlot(pLocal, Vars::Misc::Movement::BotUtils::WeaponSlot.Value ? F::BotUtils.m_iBestSlot : -1);
}

static bool CanUseNavToTarget(const FollowTarget_t& tTarget)
{
	if (!Vars::Misc::Movement::FollowBot::UseNav.Value || !F::NavEngine.IsNavMeshLoaded() || tTarget.m_vLastKnownPos.IsZero())
		return false;

	if (!tTarget.m_bDormant)
		return Vars::Misc::Movement::FollowBot::UseNav.Value;

	return Vars::Misc::Movement::FollowBot::UseNav.Value == Vars::Misc::Movement::FollowBot::UseNavEnum::Dormant;
}

static bool ShouldCancelFollowNav(const FollowTarget_t& tTarget, const Vec3& vLocalOrigin)
{
	if (F::NavEngine.m_eCurrentPriority != PriorityListEnum::Followbot)
		return false;

	const bool bClose = vLocalOrigin.DistTo(tTarget.m_vLastKnownPos) < Vars::Misc::Movement::FollowBot::FollowDistance.Value + 150.f;
	if (!tTarget.m_bNew && bClose)
		return true;

	const auto& vCrumbs = F::NavEngine.GetCrumbs();
	return !tTarget.m_vLastKnownPos.IsZero() && !vCrumbs.empty() &&
		tTarget.m_vLastKnownPos.DistTo(vCrumbs.back().m_vPos) >= Vars::Misc::Movement::FollowBot::AbandonDistance.Value;
}

static bool ShouldStartFollowNav(const FollowTarget_t& tTarget, size_t nCurrentPathSize)
{
	return tTarget.m_bUnreachable ||
		tTarget.m_bDormant ||
		(tTarget.m_bNew && tTarget.m_flDistance >= Vars::Misc::Movement::FollowBot::FollowDistance.Value) ||
		tTarget.m_flDistance >= Vars::Misc::Movement::FollowBot::AbandonDistance.Value ||
		nCurrentPathSize >= Vars::Misc::Movement::FollowBot::MaxNodes.Value;
}

static int GetPreferScore(int iEntIndex)
{
	switch (Vars::Misc::Movement::FollowBot::Prefer.Value)
	{
	case Vars::Misc::Movement::FollowBot::PreferEnum::PreferFriends:
		return H::Entities.IsFriend(iEntIndex) ? 1 : 0;
	case Vars::Misc::Movement::FollowBot::PreferEnum::PartyMembers:
		return H::Entities.InParty(iEntIndex) ? 1 : 0;
	}
	return 0;
}

static int GetClassPreference(CTFPlayer* pLocal, CTFPlayer* pPlayer, int iPriority, int iPrefer)
{
	if (!pPlayer || !pLocal || iPriority || iPrefer || pPlayer->m_iTeamNum() != pLocal->m_iTeamNum())
		return 0;

	switch (pPlayer->m_iClass())
	{
	case TF_CLASS_HEAVY:
	case TF_CLASS_SOLDIER:
	case TF_CLASS_DEMOMAN:
		return 2;
	case TF_CLASS_ENGINEER:
	case TF_CLASS_SPY:
		return 0;
	default:
		return 1;
	}
}

static bool IsBetterFollowTarget(const FollowTarget_t& tCandidate, const FollowTarget_t& tCurrent)
{
	if (tCandidate.m_iPriority != tCurrent.m_iPriority)
		return tCandidate.m_iPriority > tCurrent.m_iPriority;
	if (tCandidate.m_iPrefer != tCurrent.m_iPrefer)
		return tCandidate.m_iPrefer > tCurrent.m_iPrefer;
	if (tCandidate.m_iClassPreference != tCurrent.m_iClassPreference)
		return tCandidate.m_iClassPreference > tCurrent.m_iClassPreference;
	return tCandidate.m_flDistance < tCurrent.m_flDistance;
}

void CFollowBot::UpdateTargets(CTFPlayer* pLocal)
{
	m_tBestTarget.reset();
	auto pResource = H::Entities.GetResource();
	if (!pResource)
		return;

	auto vLocalOrigin = pLocal->GetAbsOrigin();
	const auto eGroup = Vars::Misc::Movement::FollowBot::Targets.Value & Vars::Misc::Movement::FollowBot::TargetsEnum::Teammates &&
		Vars::Misc::Movement::FollowBot::Targets.Value & Vars::Misc::Movement::FollowBot::TargetsEnum::Enemies ? EntityEnum::PlayerAll :
		Vars::Misc::Movement::FollowBot::Targets.Value & Vars::Misc::Movement::FollowBot::TargetsEnum::Teammates ? EntityEnum::PlayerTeam : EntityEnum::PlayerEnemy;

	float flMaxDist = Vars::Misc::Movement::FollowBot::UseNav.Value && F::NavEngine.IsNavMeshLoaded() ? Vars::Misc::Movement::FollowBot::NavAbandonDistance.Value : Vars::Misc::Movement::FollowBot::ActivationDistance.Value;
	bool bTryDormant = Vars::Misc::Movement::FollowBot::UseNav.Value == Vars::Misc::Movement::FollowBot::UseNavEnum::Dormant && F::NavEngine.IsNavMeshLoaded();
	const auto& vPlayers = H::Entities.GetGroup(eGroup);
	for (auto pEntity : vPlayers)
	{
		const int iEntIndex = pEntity->entindex();
		if (iEntIndex <= 0 || iEntIndex >= MAX_PLAYERS_ARRAY_SAFE || iEntIndex == pLocal->entindex() || !pResource->m_bValid(iEntIndex))
			continue;

		auto pPlayer = pEntity->As<CTFPlayer>();
		if (!pPlayer)
			continue;

		const bool bDormant = pPlayer->IsDormant();
		if ((!bTryDormant && bDormant) || !pPlayer->IsAlive() || pPlayer->IsAGhost())
			continue;

		const int iPriority = F::PlayerUtils.GetFollowPriority(iEntIndex, false);
		if (iPriority < Vars::Misc::Movement::FollowBot::MinPriority.Value || IsAfkTarget(pPlayer))
			continue;

		Vec3 vOrigin;
		if (!F::BotUtils.GetDormantOrigin(iEntIndex, &vOrigin))
			continue;

		const float flDistance = vLocalOrigin.DistTo(vOrigin);
		if (flDistance > flMaxDist)
			continue;

		const int iPrefer = GetPreferScore(iEntIndex);
		const int iClassPreference = GetClassPreference(pLocal, pPlayer, iPriority, iPrefer);
		FollowTarget_t tTarget = {
			iEntIndex,
			pResource->m_iUserID(iEntIndex),
			iPriority,
			iPrefer,
			iClassPreference,
			flDistance,
			false,
			true,
			bDormant,
			vOrigin,
			pPlayer
		};
		if (!m_tBestTarget || IsBetterFollowTarget(tTarget, *m_tBestTarget))
			m_tBestTarget = tTarget;
	}
}

void CFollowBot::UpdateLockedTarget(CTFPlayer* pLocal)
{
	if (m_tLockedTarget.m_iUserID == -1)
		return;

	if ((m_tLockedTarget.m_iEntIndex = I::EngineClient->GetPlayerForUserID(m_tLockedTarget.m_iUserID)) <= 0)
	{
		Reset(FB_RESET_NAV);
		return;
	}

	auto pEntity = I::ClientEntityList->GetClientEntity(m_tLockedTarget.m_iEntIndex);
	if (!(m_tLockedTarget.m_pPlayer = pEntity ? pEntity->As<CTFPlayer>() : nullptr))
		return;

	if (!IsValidTarget(pLocal, m_tLockedTarget.m_pPlayer))
	{
		Reset(FB_RESET_NAV);
		return;
	}

	auto vLocalOrigin = pLocal->GetAbsOrigin();
	float flDistance = FLT_MAX;
	bool bCanNav = Vars::Misc::Movement::FollowBot::UseNav.Value && F::NavEngine.IsNavMeshLoaded();
	if (!(m_tLockedTarget.m_bDormant = m_tLockedTarget.m_pPlayer->IsDormant()))
		flDistance = vLocalOrigin.DistTo(m_tLockedTarget.m_vLastKnownPos = m_tLockedTarget.m_pPlayer->GetAbsOrigin());
	else if (Vars::Misc::Movement::FollowBot::UseNav.Value == Vars::Misc::Movement::FollowBot::UseNavEnum::Dormant && bCanNav)
	{
		Vector vOrigin;
		if (F::BotUtils.GetDormantOrigin(m_tLockedTarget.m_iEntIndex, &vOrigin))
			m_tLockedTarget.m_vLastKnownPos = vOrigin;

		if (m_tLockedTarget.m_vLastKnownPos.IsZero())
		{
			Reset(FB_RESET_NAV);
			return;
		}
		flDistance = Vars::Misc::Movement::FollowBot::NavAbandonDistance.Value;
	}

	float flMaxDist = bCanNav ? Vars::Misc::Movement::FollowBot::NavAbandonDistance.Value : Vars::Misc::Movement::FollowBot::AbandonDistance.Value;
	if (flDistance > flMaxDist)
	{
		Reset(FB_RESET_NAV);
		return;
	}

	m_tLockedTarget.m_flDistance = flDistance;
	m_tLockedTarget.m_bNew = false;
}

bool CFollowBot::IsValidTarget(CTFPlayer* pLocal, CTFPlayer* pPlayer)
{
	if (!pPlayer)
		return false;

	const int iEntIndex = pPlayer->entindex();
	player_info_t tInfo = {};
	if (iEntIndex <= 0 || iEntIndex >= MAX_PLAYERS_ARRAY_SAFE || !I::EngineClient
		|| !I::EngineClient->GetPlayerInfo(iEntIndex, &tInfo) || tInfo.ishltv || tInfo.isreplay
		|| !pPlayer->IsPlayer() || !pPlayer->IsAlive() || pPlayer->IsAGhost())
		return false;

	if (IsAfkTarget(pPlayer))
		return false;

	if (pPlayer->m_iTeamNum() != pLocal->m_iTeamNum())
	{
		if (Vars::Misc::Movement::FollowBot::Targets.Value & Vars::Misc::Movement::FollowBot::TargetsEnum::Enemies)
			return true;
	}
	else if (Vars::Misc::Movement::FollowBot::Targets.Value & Vars::Misc::Movement::FollowBot::TargetsEnum::Teammates)
		return true;

	return false;
}

bool CFollowBot::IsAfkTarget(CTFPlayer* pPlayer)
{
	if (!pPlayer || pPlayer->IsDormant())
		return false;

	int iEntIndex = pPlayer->entindex();
	if (iEntIndex <= 0 || iEntIndex >= MAX_PLAYERS_ARRAY_SAFE || !I::GlobalVars)
		return false;

	Vec3 vOrigin = pPlayer->GetAbsOrigin();
	Vec3 vAngles = pPlayer->GetEyeAngles();
	const bool bMoved = m_aLastOrigins[iEntIndex].IsZero() || vOrigin.DistTo(m_aLastOrigins[iEntIndex]) > 8.f;
	const bool bLooked = vAngles.DeltaAngle(m_aLastAngles[iEntIndex]).Length() > 2.f;
	const bool bVelocity = pPlayer->m_vecVelocity().Length2D() > 10.f;

	if (bMoved || bLooked || bVelocity || m_aLastActiveTimes[iEntIndex] <= 0.f)
		m_aLastActiveTimes[iEntIndex] = I::GlobalVars->curtime;

	m_aLastOrigins[iEntIndex] = vOrigin;
	m_aLastAngles[iEntIndex] = vAngles;

	return I::GlobalVars->curtime - m_aLastActiveTimes[iEntIndex] > 8.f;
}

void CFollowBot::LookAtPath(CTFPlayer* pLocal, CUserCmd* pCmd, std::deque<Vec3>* vIn, bool bSmooth)
{
	if (!vIn || vIn->empty())
		return;

	bool bSilent = Vars::Misc::Movement::FollowBot::LookAtPath.Value == Vars::Misc::Movement::FollowBot::LookAtPathEnum::Silent;
	if (!bSilent || !G::AntiAim)
	{
		if (G::Attacking != 1)
		{
			switch (Vars::Misc::Movement::FollowBot::LookAtPathMode.Value)
			{
			case Vars::Misc::Movement::FollowBot::LookAtPathModeEnum::Path:
				F::BotUtils.LookAtPath(pCmd, vIn->front().Get2D(), pLocal->GetEyePosition(), bSilent);
				break;
			case Vars::Misc::Movement::FollowBot::LookAtPathModeEnum::Copy:
				if (!vIn->size())
					return;
				[[fallthrough]];
			default:
				F::BotUtils.LookAtPath(pCmd, vIn->front(), pLocal->GetEyePosition(), bSilent, bSmooth);
				break;
			}
		}
	}
	if (Vars::Misc::Movement::FollowBot::LookAtPathMode.Value == Vars::Misc::Movement::FollowBot::LookAtPathModeEnum::Copy && vIn->size())
		vIn->pop_front();
}

void CFollowBot::Run(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	if (!Vars::Misc::Movement::FollowBot::Enabled.Value ||
		!Vars::Misc::Movement::FollowBot::Targets.Value ||
		!pLocal->IsAlive() || pLocal->IsTaunting())
	{
		Reset(FB_RESET_TARGETS | FB_RESET_NAV);
		return;
	}

	if (HasManualMovementInput(pCmd))
	{
		Reset(FB_RESET_TARGETS | FB_RESET_NAV);
		return;
	}

	if (!Vars::Misc::Movement::NavBot::Enabled.Value)
		SyncBestSlot(pLocal);

	UpdateTargets(pLocal);
	UpdateLockedTarget(pLocal);

	if (!m_tBestTarget)
	{
		if (m_tLockedTarget.m_iUserID == -1)
		{
			Reset(FB_RESET_NAV);
			return;
		}
	}
	else
	{
		if (m_tLockedTarget.m_iUserID == -1 || m_tLockedTarget.m_iUserID != m_tBestTarget->m_iUserID)
		{
			Reset(FB_RESET_NAV);
			m_tLockedTarget = *m_tBestTarget;
		}
	}

	Vec3 vLocalOrigin = pLocal->GetAbsOrigin();
	if (ShouldCancelFollowNav(m_tLockedTarget, vLocalOrigin))
	{
		const bool bClose = vLocalOrigin.DistTo(m_tLockedTarget.m_vLastKnownPos) < Vars::Misc::Movement::FollowBot::FollowDistance.Value + 150.f;
		if (bClose && m_tLockedTarget.m_bDormant)
		{
			Reset(FB_RESET_NAV);
			return;
		}

		m_tLockedTarget.m_bUnreachable = false;
		F::NavEngine.CancelPath();
	}

	if (F::NavEngine.m_eCurrentPriority != PriorityListEnum::Followbot)
	{
		if (ShouldStartFollowNav(m_tLockedTarget, m_vCurrentPath.size()))
		{
			if (m_tNavRetry.Check(0.75f))
			{
				const bool bNav = CanUseNavToTarget(m_tLockedTarget) && F::NavEngine.GetLocalNavArea(vLocalOrigin) &&
					F::NavEngine.NavTo(m_tLockedTarget.m_vLastKnownPos, PriorityListEnum::Followbot);
				if (bNav)
				{
					m_bActive = false;
					m_vCurrentPath.clear();
					m_vTempAngles.clear();
					return;
				}
				m_tNavRetry.Update();
			}
		}
	}
	else
	{
		SyncBestSlot(pLocal);

		return;
	}

	if (m_tLockedTarget.m_pPlayer)
	{
		auto vCurrentOrigin = m_tLockedTarget.m_pPlayer->GetAbsOrigin();
		if (vLocalOrigin.DistTo(vCurrentOrigin) >= Vars::Misc::Movement::FollowBot::AbandonDistance.Value)
		{
			Reset(FB_RESET_NONE);
			return;
		}
		m_bActive = true;

		float flDistToCurrent = vLocalOrigin.DistTo2D(vCurrentOrigin);
		if (flDistToCurrent <= Vars::Misc::Movement::FollowBot::FollowDistance.Value ||
			(m_vCurrentPath.size() > 8 && flDistToCurrent < vLocalOrigin.DistTo2D(m_vCurrentPath.front().m_vOrigin)))
		{
			m_vCurrentPath.clear();
			m_vTempAngles.clear();
		}
		else
		{
			if (Vars::Misc::Movement::FollowBot::LookAtPath.Value && Vars::Misc::Movement::FollowBot::LookAtPathMode.Value == Vars::Misc::Movement::FollowBot::LookAtPathModeEnum::Copy)
				m_vTempAngles.push_back(m_tLockedTarget.m_pPlayer->GetEyeAngles());
			else
				m_vTempAngles.clear();

			if (m_vCurrentPath.size())
			{
				if (m_vCurrentPath.back().m_vOrigin.DistTo2D(vCurrentOrigin) >= 20.f)
				{
					const size_t nMaxTrail = std::max<size_t>(64, Vars::Misc::Movement::FollowBot::MaxNodes.Value);
					if (m_vCurrentPath.size() >= nMaxTrail)
						m_vCurrentPath.pop_front();
					m_vCurrentPath.push_back({ vCurrentOrigin, m_vTempAngles });
					m_vTempAngles.clear();
				}
			}
			else
			{
				m_vCurrentPath.push_back({ vCurrentOrigin, m_vTempAngles });
				m_vTempAngles.clear();
			}
		}

		if (!m_vCurrentPath.empty() && vLocalOrigin.DistTo2D(m_vCurrentPath.back().m_vOrigin) <= 20.f)
		{
			m_vCurrentPath.clear();
			m_vCurrentPath.push_back({ vCurrentOrigin, m_vTempAngles });
			m_vTempAngles.clear();
		}
	}

	Vec3 vDest;
	bool bShouldWalk = false;
	std::deque<Vec3>* pCurrentAngles = nullptr;
	if (m_vCurrentPath.size() > 1)
	{
		auto begin = m_vCurrentPath.rbegin();
		auto eraseAt = begin;

		for (auto it = begin, end = m_vCurrentPath.rend(); it != end; ++it)
		{
			if (vLocalOrigin.DistTo2D(it->m_vOrigin) <= 20.f)
			{
				eraseAt = it;

				// Go back to the last checked node
				if (it != begin)
					--it;
			}

			// We found a closest node or reached the beginning of the path
			if (eraseAt != begin || it == end - 1)
			{
				vDest = it->m_vOrigin;
				if ((vDest.z - vLocalOrigin.z) <= PLAYER_CROUCHED_JUMP_HEIGHT)
				{
					pCurrentAngles = &it->m_vAngles;
					bShouldWalk = true;
				}
				// Our goal is too high up we cant reach our target
				else m_tLockedTarget.m_bUnreachable = true;
				break;
			}
		}
		if (m_tLockedTarget.m_bUnreachable)
			m_vCurrentPath.clear();
		else if (eraseAt != begin)
			m_vCurrentPath.erase(m_vCurrentPath.begin(), eraseAt.base());
	}
	else if (m_vCurrentPath.size())
	{
		vDest = m_vCurrentPath.front().m_vOrigin;
		pCurrentAngles = &m_vCurrentPath.front().m_vAngles;
		bShouldWalk = true;
	}

	if (Vars::Misc::Movement::FollowBot::LookAtPath.Value)
	{
		std::deque<Vec3> vCurrentAngles;
		if (!pCurrentAngles || Vars::Misc::Movement::FollowBot::LookAtPathMode.Value >= Vars::Misc::Movement::FollowBot::LookAtPathModeEnum::CopyImmediate)
		{
			Vector vAngles = m_vLastTargetAngles;
			bool bHaveAngles = !vAngles.IsZero();
			if (m_tLockedTarget.m_pPlayer)
			{
				if (Vars::Misc::Movement::FollowBot::LookAtPathMode.Value == Vars::Misc::Movement::FollowBot::LookAtPathModeEnum::AtTarget)
					vAngles = m_vLastTargetAngles = Math::CalcAngle(pLocal->GetEyePosition(), m_tLockedTarget.m_pPlayer->m_vecOrigin() + m_tLockedTarget.m_pPlayer->GetViewOffset());
				else
					vAngles = m_vLastTargetAngles = m_tLockedTarget.m_pPlayer->GetEyeAngles();
				bHaveAngles = true;
			}
			else if (m_tLockedTarget.m_iEntIndex == -1)
			{
				vAngles = I::EngineClient->GetViewAngles();
				bHaveAngles = true;
			}

			if (bHaveAngles)
				vCurrentAngles.push_back(vAngles);
		}
		else if (Vars::Misc::Movement::FollowBot::LookAtPathMode.Value == Vars::Misc::Movement::FollowBot::LookAtPathModeEnum::Path)
			vCurrentAngles.push_back(vDest);

		std::deque<Vec3>* pFinalAngles = !vCurrentAngles.empty() ? &vCurrentAngles : pCurrentAngles;
		if (pFinalAngles && !pFinalAngles->empty())
			LookAtPath(pLocal, pCmd, pFinalAngles, Vars::Misc::Movement::FollowBot::LookAtPathNoSnap.Value && Math::CalcFov(pFinalAngles->front(), F::BotUtils.m_vLastAngles) > 3.f);
	}

	SyncBestSlot(pLocal);

	if (!bShouldWalk)
	{
		m_tStuckTimer.Update();
		m_vLastStuckPos = vLocalOrigin;
		return;
	}

	const float flRise = vDest.z - vLocalOrigin.z;
	if (flRise > PLAYER_STEP_HEIGHT && flRise <= PLAYER_CROUCHED_JUMP_HEIGHT + 4.f && vLocalOrigin.DistTo2D(vDest) <= 96.f)
	{
		if (!pLocal->OnSolid())
		{
			if (flRise > TFGame::JUMP_APEX)
				pCmd->buttons |= IN_DUCK;
		}
		else if (F::Misc.CanGroundJump(pLocal))
			pCmd->buttons |= IN_JUMP;
	}

	if (m_tStuckTimer.Run(1.25f))
	{
		if (m_vLastStuckPos.DistTo2D(vLocalOrigin) < 16.f && pLocal->OnSolid() && F::Misc.CanGroundJump(pLocal))
			pCmd->buttons |= IN_JUMP;
		m_vLastStuckPos = vLocalOrigin;
	}

	SDK::WalkTo(pCmd, pLocal, vDest);
}

void CFollowBot::Reset(int iFlags)
{
	if (iFlags & FB_RESET_NAV && F::NavEngine.m_eCurrentPriority == PriorityListEnum::Followbot)
		F::NavEngine.CancelPath();
	if (iFlags & FB_RESET_TARGETS)
		m_tBestTarget.reset();

	m_vCurrentPath.clear();
	m_vTempAngles.clear();
	m_vLastTargetAngles = {};
	m_tLockedTarget = FollowTarget_t{};
	m_bActive = false;
	m_tNavRetry.Update();
	m_tStuckTimer.Update();
	m_vLastStuckPos = {};
	if (iFlags & FB_RESET_TARGETS)
	{
		m_aLastActiveTimes = {};
		m_aLastOrigins = {};
		m_aLastAngles = {};
	}
}
