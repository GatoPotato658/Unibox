#include "NavEngine.h"
#include "CornerRoute.h"
#include "PathFunnel.h"
#include "PathWorker.h"
#include "Hazards.h"
#include "Jobs/NavBotJobs.h"
#include "Objectives.h"
#include "../Configs/Configs.h"
#include "../Ticks/Ticks.h"
#include "../Misc/Misc.h"
#include "BotUtils.h"
#include "../FollowBot/FollowBot.h"
#include <numeric>

static uint32_t GetSeededValue(uint64_t uSeed, uint32_t uDomain)
{
	uint64_t uValue = uSeed ^ (static_cast<uint64_t>(uDomain) * 0x9e3779b97f4a7c15ull);
	uValue ^= uValue >> 30;
	uValue *= 0xbf58476d1ce4e5b9ull;
	uValue ^= uValue >> 27;
	uValue *= 0x94d049bb133111ebull;
	uValue ^= uValue >> 31;
	return static_cast<uint32_t>(uValue);
}

static int GetTransientVischeckExpireTick()
{
	const float flSeconds = std::clamp(static_cast<float>(Vars::Misc::Movement::NavEngine::VischeckCacheTime.Value), 10.f, 500.f);
	return TICKCOUNT_TIMESTAMP(flSeconds);
}

static bool IsDoorEntity(CBaseEntity* pEntity)
{
	if (!pEntity)
		return false;

	const auto nClassID = pEntity->GetClassID();
	return nClassID == ETFClassID::CBaseDoor || nClassID == ETFClassID::CBasePropDoor;
}

static constexpr const char* kDestinationBlacklisted = "Destination blacklisted";

static int GetNativeBlockExpireTick(CBaseEntity* pBlocker)
{
	if (!pBlocker || IsDoorEntity(pBlocker))
		return TICKCOUNT_TIMESTAMP(2.f);

	return TICKCOUNT_TIMESTAMP(0.4f);
}

static int GetHullBlockExpireTick(CBaseEntity* pBlocker, bool bGap)
{
	if (!bGap && pBlocker && pBlocker->entindex() > 0)
		return GetNativeBlockExpireTick(pBlocker);

	return GetTransientVischeckExpireTick();
}

static void MarkConnection(CMap& tMap, CNavArea* pFrom, CNavArea* pTo, bool bPassable, int iExpireTick, bool bStuckBlacklist = false)
{
	auto& tEntry = tMap.m_mVischeckCache[AreaPair_t(pFrom, pTo)];
	tEntry.m_iExpireTick = iExpireTick;
	tEntry.m_eVischeckState = bPassable ? VischeckStateEnum::Visible : VischeckStateEnum::NotVisible;
	tEntry.m_bPassable = bPassable;
	tEntry.m_bStuckBlacklist = bStuckBlacklist;
	tEntry.m_flReachSpeed = 0.f;
	if (!bPassable)
		tEntry.m_flCachedCost = std::numeric_limits<float>::max();
}

class CTraceFilterDoors : public ITraceFilter
{
public:
	bool ShouldHitEntity(IHandleEntity* pHandleEntity, int) override
	{
		return IsDoorEntity(reinterpret_cast<CBaseEntity*>(pHandleEntity));
	}
	TraceType_t GetTraceType() const override { return TRACE_EVERYTHING; }
};

static Crumb_t ToCrumb(const CachedPathCrumb_t& tCached)
{
	Crumb_t tCrumb{};
	tCrumb.m_pNavArea = tCached.m_pNavArea;
	tCrumb.m_pTargetArea = tCached.m_pTargetArea;
	tCrumb.m_vPos = tCached.m_vPos;
	tCrumb.m_vApproachDir = tCached.m_vApproachDir;
	tCrumb.m_vLanding = tCached.m_vLanding;
	tCrumb.m_bRequiresDrop = tCached.m_bRequiresDrop;
	tCrumb.m_bRequiresJump = tCached.m_bRequiresJump;
	tCrumb.m_bRequiresCrouch = tCached.m_bRequiresCrouch;
	tCrumb.m_bCompactDrop = tCached.m_bCompactDrop;
	tCrumb.m_flDropHeight = tCached.m_flDropHeight;
	tCrumb.m_flJumpHeight = tCached.m_flJumpHeight;
	tCrumb.m_flApproachDistance = tCached.m_flApproachDistance;
	return tCrumb;
}

bool CNavEngine::IsCompactDropCrumb(const Crumb_t& tCrumb) const
{
	if (!tCrumb.m_bRequiresDrop)
		return false;
	if (tCrumb.m_bCompactDrop)
		return true;
	if (m_pMap && m_pMap->IsAreaValid(tCrumb.m_pTargetArea))
	{
		const CNavArea* pTargetArea = tCrumb.m_pTargetArea;
		if (std::min(pTargetArea->m_vSeCorner.x - pTargetArea->m_vNwCorner.x,
			pTargetArea->m_vSeCorner.y - pTargetArea->m_vNwCorner.y) <= 160.f)
			return true;
	}
	return false;
}

bool CNavEngine::IsPayloadEscortPaceState(CTFPlayer* pLocal, const Vector& vLocalOrigin)
{
	if (!pLocal || F::GameObjectiveController.m_eGameMode != TF_GAMETYPE_ESCORT)
		return false;
	if (m_eCurrentPriority != PriorityListEnum::Capture)
		return false;

	auto pPayload = F::PLController.GetClosestPayload(vLocalOrigin, pLocal->m_iTeamNum());
	if (!pPayload) return false;

	constexpr float flEscortRadius = 120.0f;
	constexpr float flMaxHeight = PLAYER_JUMP_HEIGHT + 24.0f;
	constexpr float flMoveThreshold = 4.0f;
	constexpr float flMoveGrace = 0.35f;

	Vector vPayloadPos = pPayload->GetAbsOrigin();
	if (std::fabs(vPayloadPos.z - vLocalOrigin.z) > flMaxHeight) return false;
	if (vPayloadPos.DistTo2DSqr(vLocalOrigin) > flEscortRadius * flEscortRadius) return false;

	const int iIdx = pLocal->m_iTeamNum() - TF_TEAM_RED;
	if (iIdx < 0 || iIdx >= static_cast<int>(m_aPayloadPos.size())) return false;

	if (m_aSeenPayload[iIdx])
	{
		if (vPayloadPos.DistToSqr(m_aPayloadPos[iIdx]) >= flMoveThreshold * flMoveThreshold)
			m_aPayloadMoveTime[iIdx] = I::GlobalVars->curtime;
	}
	else
	{
		m_aSeenPayload[iIdx] = true;
	}
	m_aPayloadPos[iIdx] = vPayloadPos;

	return I::GlobalVars->curtime - m_aPayloadMoveTime[iIdx] <= flMoveGrace;
}

CNavEngine::CNavEngine()
	: m_pPathWorker(std::make_unique<PathWorker::CPathWorker>())
{
}

CNavEngine::~CNavEngine() = default;

bool CNavEngine::IsSetupTime()
{
	if (Vars::Misc::Movement::NavEngine::PathInSetup.Value)
		return false;

	if (!m_tSetupCheck.Run(0.5f))
		return m_bSetupTime;

	const auto pGameRules = I::TFGameRules();
	if (!pGameRules || pGameRules->m_bPlayingMannVsMachine())
	{
		m_bSetupTime = false;
		return false;
	}

	const bool bSetupState = pGameRules->m_bInSetup()
		|| pGameRules->m_iRoundState() == GR_STATE_PREROUND;
	if (!bSetupState)
	{
		m_bSetupTime = false;
		return false;
	}

	const auto pLocal = H::Entities.GetLocal();
	const int iTeam = pLocal ? pLocal->m_iTeamNum() : 0;
	if (iTeam != TF_TEAM_BLUE && iTeam != TF_TEAM_RED)
	{
		m_bSetupTime = false;
		return false;
	}

	const bool bHasOwnGate = iTeam == TF_TEAM_BLUE ? m_bMapHasBlueSetupGate
		: m_bMapHasRedSetupGate;
	m_bSetupTime = pGameRules->m_iRoundState() == GR_STATE_PREROUND || bHasOwnGate;
	return m_bSetupTime;
}

bool CNavEngine::IsVectorVisibleNavigation(const Vector vFrom, const Vector vTo, unsigned int nMask)
{
	CGameTrace trace = {};
	CTraceFilterNavigation filter;
	SDK::Trace(vFrom, vTo, nMask, &filter, &trace);
	return trace.fraction == 1.0f;
}

bool CNavEngine::IsPlayerPassableNavigation(CTFPlayer* pLocal, const Vector vFrom, Vector vTo,
	unsigned int nMask, bool* pbNeedsCrouch, CBaseEntity** ppBlocker)
{
	if (!pLocal) return false;
	if (pbNeedsCrouch) *pbNeedsCrouch = false;
	if (ppBlocker) *ppBlocker = nullptr;

	const Vector vDelta = vTo - vFrom;
	if (vDelta.LengthSqr() < 64.f) return true;
	if (vTo.z - vFrom.z > PLAYER_JUMP_HEIGHT) return false;

	constexpr float flProbeHalfWidth = 12.f;
	const Vector vMins(-flProbeHalfWidth, -flProbeHalfWidth, PLAYER_STEP_HEIGHT);
	const Vector vMaxsStand(flProbeHalfWidth, flProbeHalfWidth, PLAYER_HEIGHT);
	const Vector vMaxsCrouch(flProbeHalfWidth, flProbeHalfWidth, PLAYER_DUCK_HEIGHT);

	CTraceFilterNavigation tFilter(pLocal);
	CGameTrace tTrace{};
	SDK::TraceHull(vFrom, vTo, vMins, vMaxsStand, nMask, &tFilter, &tTrace);
	if (!tTrace.startsolid && !tTrace.allsolid && tTrace.fraction >= 1.f)
		return true;

	CBaseEntity* pStandBlocker = tTrace.m_pEnt;
	SDK::TraceHull(vFrom, vTo, vMins, vMaxsCrouch, nMask, &tFilter, &tTrace);
	if (!tTrace.startsolid && !tTrace.allsolid && tTrace.fraction >= 1.f)
	{
		if (pbNeedsCrouch) *pbNeedsCrouch = true;
		return true;
	}

	if (ppBlocker)
		*ppBlocker = tTrace.m_pEnt ? tTrace.m_pEnt : pStandBlocker;
	return false;
}

bool CNavEngine::HasDirectRoute(CTFPlayer* pLocal, const Vector& vFrom, const Vector& vTo)
{
	CTraceFilterNavigation tFilter(pLocal);
	PathHullSegment_t tSegment{};
	bool bCrouch = false;
	CBaseEntity* pHit = nullptr;
	return NavHull::WalkHull(&tFilter, vFrom, vTo, HALF_PLAYER_WIDTH, false, bCrouch, tSegment, pHit);
}

bool CNavEngine::NavTo(const Vector& vDestination, PriorityListEnum::PriorityListEnum ePriority, bool bShouldRepath, bool bIgnoreTraces)
{
	if (!m_pMap || !m_pPathWorker) return false;

	auto pLocal = H::Entities.GetLocal();
	if (!pLocal) return false;

	const auto Fail = [this](const char* sReason)
	{
		m_sLastFailureReason = sReason;
		return false;
	};
	if (F::Ticks.m_bWarp || F::Ticks.m_bDoubletap)
		return Fail("Warping/Doubletapping");
	if (!pLocal->IsAlive())
		return Fail("Not alive");
	if (NavRuntime::IsMovementLocked(pLocal))
		return Fail("Movement locked");
	if (!IsReady())
		return Fail("Not ready");
	if (!IsPriorityAllowed(ePriority))
	{
		m_sLastFailureReason = "Priority too low";
		return false;
	}
	constexpr float flReuseRadiusSq = 160.f * 160.f;
	const float flRepathRadius = PathFunnel::GetRepathRadius(pLocal->GetAbsOrigin().DistTo(vDestination));
	if (!m_bBypassFailedDestination
		&& m_iFailedDestinationTick > NavRuntime::CurrentTick()
		&& m_vFailedDestination.DistToSqr(vDestination) <= flReuseRadiusSq)
	{
		m_sLastFailureReason = "No solution found";
		return false;
	}

	const bool bSamePending = m_uPendingRequestId != 0
		&& ePriority == m_ePendingPriority
		&& bIgnoreTraces == m_bPendingIgnoreTraces
		&& m_vPendingDestination.DistTo(vDestination) <= flRepathRadius;
	if (bSamePending)
	{
		m_bPendingRepathOnFail = bShouldRepath;
		return true;
	}

	const bool bCanReuse = IsPathing()
		&& !m_bRepathRequested
		&& !m_bBypassFailedDestination
		&& m_uPendingRequestId == 0
		&& ePriority == m_eCurrentPriority
		&& bIgnoreTraces == m_bIgnoreTraces
		&& m_vLastDestination.DistTo(vDestination) <= flRepathRadius;
	if (bCanReuse)
	{
		m_bRepathOnFail = bShouldRepath;
		m_sLastFailureReason.clear();
		return true;
	}

	CNavArea* pStartArea = GetPathStartArea(pLocal, pLocal->GetAbsOrigin());
	if (!pStartArea) { m_sLastFailureReason = "No local nav area"; return false; }

	CNavArea* pDestArea = FindClosestNavArea(vDestination, false);
	if (!pDestArea) { m_sLastFailureReason = "No destination nav area"; return false; }

	int iDestBlockExpire = 0;
	if (pDestArea != pStartArea)
	{
		std::lock_guard lock(m_pMap->m_mutex);
		if (m_pMap->IsAreaBlocked(pDestArea, I::GlobalVars->tickcount))
		{
			if (const auto it = m_pMap->m_mVischeckCache.find(AreaPair_t(pDestArea, pDestArea)); it != m_pMap->m_mVischeckCache.end())
				iDestBlockExpire = it->second.m_iExpireTick;
		}
	}
	if (iDestBlockExpire)
	{
		m_sLastFailureReason = kDestinationBlacklisted;
		if (m_vFailedDestination.DistToSqr(vDestination) > flReuseRadiusSq)
			m_iNoSolutionCount = 0;
		m_vFailedDestination = vDestination;
		m_iFailedDestinationTick = iDestBlockExpire;
		return false;
	}

	m_sLastFailureReason.clear();

	PathWorker::PathRequest tReq{};
	tReq.m_uRequestId = ++m_uNextRequestId;
	tReq.m_uWorldGeneration = m_uWorldGeneration;
	tReq.m_pStartArea = pStartArea;
	tReq.m_pDestArea = pDestArea;
	tReq.m_vStart = pLocal->GetAbsOrigin();
	tReq.m_vDestination = vDestination;
	tReq.m_ePriority = ePriority;
	tReq.m_tCtx = CMap::BuildSolveContext(bIgnoreTraces);

	if (m_uPendingRequestId == 0)
	{
		m_ePriorityBeforePending = m_eCurrentPriority;
		m_bRepathBeforePending = m_bRepathOnFail;
		m_bIgnoreTracesBeforePending = m_bIgnoreTraces;
		m_vDestinationBeforePending = m_vLastDestination;
		m_bHadActivePathBeforePending = !m_vCrumbs.empty();
	}
	m_bRecoveryRetryUsed = m_bBypassFailedDestination;
	if (!m_pPathWorker->Submit(std::move(tReq)))
	{
		m_sLastFailureReason = "Path worker unavailable";
		return false;
	}
	m_tStats.m_iSubmitted++;
	m_eCurrentPriority = ePriority;
	m_uPendingRequestId = m_uNextRequestId;
	m_vPendingDestination = vDestination;
	m_ePendingPriority = ePriority;
	m_bPendingRepathOnFail = bShouldRepath;
	m_bPendingIgnoreTraces = bIgnoreTraces;
	m_bRepathRequested = false;
	return true;
}

bool CNavEngine::StoreValidatedCrumbs(const std::vector<CachedPathCrumb_t>& vCrumbs, CTFPlayer* pLocal)
{
	m_bHullRejected = false;
	if (vCrumbs.empty()) return false;

	std::deque<Crumb_t> vValidated;
	for (const auto& tCached : vCrumbs)
	{
		if (!tCached.m_pNavArea || !m_pMap->IsAreaValid(tCached.m_pNavArea)
			|| (tCached.m_pTargetArea && !m_pMap->IsAreaValid(tCached.m_pTargetArea)))
		{
			m_sLastFailureReason = "Crumb graph contains an invalid area";
			return false;
		}

		vValidated.push_back(ToCrumb(tCached));
	}

	auto pWeaponEntity = pLocal ? pLocal->m_hActiveWeapon().Get() : nullptr;
	if (pLocal && pLocal->OnSolid() && !vValidated.front().m_bRequiresJump
		&& NavRuntime::CanUseNavJump(pLocal, pWeaponEntity ? pWeaponEntity->As<CTFWeaponBase>() : nullptr))
	{
		const Vector vLocalOrigin = pLocal->GetAbsOrigin();
		const Crumb_t& tFirst = vValidated.front();
		const float flRise = tFirst.m_pNavArea->GetNearestPoint(Vector2D(vLocalOrigin.x, vLocalOrigin.y)).z - vLocalOrigin.z;
		if (flRise > PLAYER_STEP_HEIGHT && flRise <= TFGame::CROUCH_JUMP_REACH)
		{
			Crumb_t tJump{};
			tJump.m_pNavArea = m_pMap->IsAreaValid(m_pLocalArea) ? m_pLocalArea : tFirst.m_pNavArea;
			tJump.m_vPos = vLocalOrigin;
			tJump.m_vLanding = tFirst.m_vPos;
			tJump.m_bRequiresJump = true;
			tJump.m_flJumpHeight = flRise;
			tJump.m_vApproachDir = tFirst.m_vPos - vLocalOrigin;
			tJump.m_vApproachDir.z = 0.f;
			tJump.m_vApproachDir.Normalize();
			vValidated.insert(vValidated.begin(), tJump);
		}
	}

	const bool bHullCheck = Vars::Misc::Movement::NavEngine::HullCheck.Value;
	if (!m_bPendingIgnoreTraces && !vValidated.empty())
	{
		const int iExpire = GetTransientVischeckExpireTick();
		std::lock_guard lock(m_pMap->m_mutex);
		bool bValid = true;
		int iTraced = 0;

		for (size_t i = 0; i + 1 < vValidated.size() && iTraced < 128; ++i)
		{
			bool bTraced = false;
			if (!CheckCrumbLink(pLocal, vValidated[i], vValidated[i + 1], bHullCheck, iExpire, bTraced))
			{
				bValid = false;
				break;
			}
			iTraced += bTraced;
		}

		if (!bValid)
		{
			m_sLastFailureReason = "Path blocked by traces";
			return false;
		}
	}

	size_t iFailedDrop = 0;
	if (!FitDropCrumbs(pLocal, vValidated, iFailedDrop) && bHullCheck && !m_bPendingIgnoreTraces)
	{
		std::lock_guard lock(m_pMap->m_mutex);
		if (BlockHullFailure(vValidated, iFailedDrop, true, nullptr))
		{
			m_bHullRejected = true;
			m_sLastFailureReason = "Drop blocked";
			return false;
		}
	}

	if (bHullCheck && pLocal)
		StartFromPlayer(pLocal, vValidated);
	KeepCrumbsOffWalls(pLocal, vValidated, 8);

	if (bHullCheck && !m_bPendingIgnoreTraces)
	{
		size_t iFailed = 0;
		bool bGap = false;
		CBaseEntity* pBlocker = nullptr;
		if (!HullCheckCrumbs(pLocal, vValidated, FLT_MAX, iFailed, bGap, pBlocker))
		{
			std::lock_guard lock(m_pMap->m_mutex);
			if (BlockHullFailure(vValidated, iFailed, bGap, pBlocker))
			{
				m_bHullRejected = true;
				m_sLastFailureReason = bGap ? "Gap in path" : "Hull blocked";
				return false;
			}
		}
		if (pLocal)
			StraightenCrumbs(pLocal, vValidated);
	}
	else
		m_vHullDebug.clear();

	ResetFollowVariation();
	m_tLastCrumb = {};
	m_vCrumbs = std::move(vValidated);
	return true;
}

void CNavEngine::PollPathWorker(CTFPlayer* pLocal)
{
	if (!m_pPathWorker) return;

	auto RestorePendingState = [&]()
		{
			if (!m_bHadActivePathBeforePending) return;
			m_eCurrentPriority = m_ePriorityBeforePending;
			m_bRepathOnFail = m_bRepathBeforePending;
			m_bIgnoreTraces = m_bIgnoreTracesBeforePending;
			m_vLastDestination = m_vDestinationBeforePending;
			m_bRepathRequested = false;
		};
	auto FinalizeFailure = [&](const char* sReason, const Vector& vDestination, bool bNoSolution, int iExpireTick)
		{
			m_sLastFailureReason = sReason;
			if (iExpireTick)
				m_iFailedDestinationTick = iExpireTick;
			else if (bNoSolution)
			{
				m_iNoSolutionCount = m_vFailedDestination.DistToSqr(vDestination) <= 160.f * 160.f ? m_iNoSolutionCount + 1 : 1;
				const float flCooldown = std::min(0.25f * static_cast<float>(1 << std::min(m_iNoSolutionCount - 1, 5)), 5.f);
				m_iFailedDestinationTick = TICKCOUNT_TIMESTAMP(flCooldown);
			}
			else
				m_iFailedDestinationTick = TICKCOUNT_TIMESTAMP(0.25f);
			m_vFailedDestination = vDestination;
			RestorePendingState();
			if (!m_bHadActivePathBeforePending)
			{
				ClearPathState();
				m_eCurrentPriority = PriorityListEnum::None;
				m_bRepathOnFail = false;
				m_bIgnoreTraces = false;
			}
			m_bHadActivePathBeforePending = false;
			m_bRecoveryRetryUsed = false;
		};
	auto RetryFailure = [&](const char* sReason, const Vector& vDestination,
			PriorityListEnum::PriorityListEnum ePriority, bool bShouldRepath, bool bIgnoreTraces, bool bClearTransientCache)
		{
			if (!m_bRecoveryRetryUsed)
			{
				if (bClearTransientCache)
				{
					EnsureLocalExit();
					std::lock_guard lock(m_pMap->m_mutex);
					for (auto it = m_pMap->m_mVischeckCache.begin(); it != m_pMap->m_mVischeckCache.end();)
					{
						if (it->second.m_eVischeckState == VischeckStateEnum::NotVisible && !it->second.m_bStuckBlacklist)
							it = m_pMap->m_mVischeckCache.erase(it);
						else
							++it;
					}
				}

				RestorePendingState();
				m_bRecoveryRetryUsed = true;
				m_bBypassFailedDestination = true;
				const bool bSubmitted = NavTo(vDestination, ePriority, bShouldRepath, bIgnoreTraces);
				m_bBypassFailedDestination = false;
				if (bSubmitted) return true;
				if (m_sLastFailureReason == kDestinationBlacklisted)
				{
					FinalizeFailure(kDestinationBlacklisted, vDestination, false, m_iFailedDestinationTick);
					return false;
				}
			}

			FinalizeFailure(sReason, vDestination, bClearTransientCache, 0);
			return false;
		};

	while (auto oResult = m_pPathWorker->Poll())
	{
		const auto& tResult = *oResult;

		if (tResult.m_uWorldGeneration != m_uWorldGeneration) continue;
		if (tResult.m_uRequestId != m_uPendingRequestId)      continue;
		m_uPendingRequestId = 0;
		m_ePendingPriority = PriorityListEnum::None;

		if (tResult.m_bCancelled)
		{
			m_sLastFailureReason = "Path cancelled";
			RestorePendingState();
			if (!m_bHadActivePathBeforePending)
				m_eCurrentPriority = PriorityListEnum::None;
			m_bHadActivePathBeforePending = false;
			continue;
		}

		if (tResult.m_iSolveResult == 1 || tResult.m_iSolveResult == 2)
		{
			const char* sReason = tResult.m_iSolveResult == 1 ? "No solution found" : "Pathing engine error";
			RetryFailure(sReason, m_vPendingDestination, tResult.m_ePriority,
				m_bPendingRepathOnFail, m_bPendingIgnoreTraces, true);
			continue;
		}

		if (!StoreValidatedCrumbs(tResult.m_vCrumbs, pLocal))
		{
			if (m_bHullRejected)
			{
				const std::string sReason = m_sLastFailureReason;
				RestorePendingState();
				m_bBypassFailedDestination = true;
				const bool bSubmitted = NavTo(m_vPendingDestination, tResult.m_ePriority, m_bPendingRepathOnFail, m_bPendingIgnoreTraces);
				m_bBypassFailedDestination = false;
				if (bSubmitted)
				{
					m_bRecoveryRetryUsed = false;
					continue;
				}
				m_sLastFailureReason = sReason;
			}
			RetryFailure("Path blocked by traces", m_vPendingDestination, tResult.m_ePriority,
				m_bPendingRepathOnFail, m_bPendingIgnoreTraces, false);
			continue;
		}

		if (m_pHazardAbandonArea)
		{
			if (std::ranges::find(m_vCrumbs, m_pHazardAbandonArea, &Crumb_t::m_pNavArea) != m_vCrumbs.end())
			{
				m_pAcceptedHazardArea = m_pHazardAbandonArea;
				m_iAcceptedHazardExpireTick = TICKCOUNT_TIMESTAMP(5.f);
			}
			m_pHazardAbandonArea = nullptr;
		}
		m_vLastDestination = m_vPendingDestination;
		m_bRepathOnFail = m_bPendingRepathOnFail;
		m_bIgnoreTraces = m_bPendingIgnoreTraces;
		m_bHadActivePathBeforePending = false;
		m_bRecoveryRetryUsed = false;
		if (m_vFailedDestination.DistToSqr(m_vPendingDestination) <= 160.f * 160.f)
		{
			ClearFailedDestination();
		}
		m_eCurrentPriority = tResult.m_ePriority;
	}
}

float CNavEngine::GetPathCost(CNavArea* pStartArea, CNavArea* pDestinationArea)
{
	if (!m_pMap || !pStartArea || !pDestinationArea) return FLT_MAX;
	const SolveContext tCtx = CMap::BuildSolveContext();
	std::lock_guard lock(m_pMap->m_mutex);
	std::vector<CNavArea*> vPath;
	float flCost = FLT_MAX;
	const int iResult = m_pMap->Solve(pStartArea, pDestinationArea, tCtx, vPath, &flCost);
	return iResult == 0 || iResult == 3 ? flCost : FLT_MAX;
}

bool CNavEngine::GetPathAreas(CNavArea* pStartArea, CNavArea* pDestinationArea, std::vector<CNavArea*>& vOutAreas)
{
	vOutAreas.clear();
	if (!m_pMap || !pStartArea || !pDestinationArea)
		return false;
	const SolveContext tCtx = CMap::BuildSolveContext();
	std::lock_guard lock(m_pMap->m_mutex);
	const int iResult = m_pMap->Solve(pStartArea, pDestinationArea, tCtx, vOutAreas, nullptr);
	return iResult == 0 || iResult == 3;
}

float CNavEngine::GetPathCost(const Vector& vStart, const Vector& vDestination, bool bLocal)
{
	if (!IsNavMeshLoaded()) return FLT_MAX;
	CNavArea* pStart = bLocal ? GetLocalNavArea(vStart) : FindClosestNavArea(vStart, false);
	if (!pStart) return FLT_MAX;
	return GetPathCost(pStart, FindClosestNavArea(vDestination, false));
}

bool CNavEngine::GetPathCostField(CNavArea* pStartArea, std::vector<float>& vOutCost, float flMaxCost, const std::vector<CNavArea*>* pTargets)
{
	vOutCost.clear();
	if (!m_pMap || !m_pMap->IsAreaValid(pStartArea))
		return false;
	const SolveContext tCtx = CMap::BuildSolveContext();
	std::lock_guard lock(m_pMap->m_mutex);
	m_pMap->SolveCostField(pStartArea, tCtx, vOutCost, flMaxCost, pTargets);
	return true;
}

float CNavEngine::GetFieldCost(const std::vector<float>& vCost, CNavArea* pArea) const
{
	if (!m_pMap || !m_pMap->IsAreaValid(pArea))
		return FLT_MAX;
	const size_t uIdx = m_pMap->GetAreaIndex(pArea);
	return uIdx < vCost.size() ? vCost[uIdx] : FLT_MAX;
}

CNavArea* CNavEngine::GetLocalNavArea(const Vector& vLocalOrigin)
{
	if (!m_pMap)
	{
		m_pLocalArea = nullptr;
		return nullptr;
	}

	const bool bAreaInvalid = !m_pMap->IsAreaValid(m_pLocalArea);
	if (bAreaInvalid && m_bLocalAreaSearchFailed && !m_tNoAreaRetry.Check(0.10f))
	{
		m_pLocalArea = nullptr;
		return nullptr;
	}

	auto pLocal = H::Entities.GetLocal();
	const bool bOnGround = !pLocal || pLocal->OnSolid();
	auto IsBeneath = [&](CNavArea* pArea, float flOverlap)
		{
			if (!pArea->IsOverlapping(vLocalOrigin, flOverlap))
				return false;
			const float flSurface = pArea->GetNearestPoint(Vector2D(vLocalOrigin.x, vLocalOrigin.y)).z;
			if (flSurface > vLocalOrigin.z + PLAYER_STEP_HEIGHT)
				return false;
			return !bOnGround || flSurface >= vLocalOrigin.z - PLAYER_STEP_HEIGHT * 2.f;
		};

	if (!bAreaInvalid && IsBeneath(m_pLocalArea, 4.f))
		return m_pLocalArea;

	CNavArea* pPrevious = bAreaInvalid ? nullptr : m_pLocalArea;
	m_pLocalArea = FindClosestNavArea(vLocalOrigin, true);
	if (!m_pLocalArea && pPrevious && IsBeneath(pPrevious, HALF_PLAYER_WIDTH))
		m_pLocalArea = pPrevious;
	m_bLocalAreaSearchFailed = !m_pLocalArea;
	if (m_bLocalAreaSearchFailed)
		m_tNoAreaRetry.Update();
	return m_pLocalArea;
}

static float PlayerReach(ITraceFilter* pFilter, const Vector& vFrom, const Vector& vTo, float flHalfWidth, bool bCrouch)
{
	const float flLength = CornerRoute::PlanarDistance(vFrom, vTo);
	PathHullSegment_t tSegment{};
	CBaseEntity* pHit = nullptr;
	if (NavHull::WalkHull(pFilter, vFrom, vTo, flHalfWidth, false, bCrouch, tSegment, pHit))
		return flLength;
	return std::min(CornerRoute::PlanarDistance(vFrom, tSegment.m_vHit), std::max(flLength - 1.f, 0.f));
}

static bool PlayerFits(ITraceFilter* pFilter, const Vector& vPoint, float flHalfWidth, bool bCrouch, Vector& vFloor)
{
	const Vector vRaised = vPoint + Vector(0.f, 0.f, PLAYER_STEP_HEIGHT);
	return NavHull::DropHullToFloor(pFilter, vRaised, flHalfWidth, bCrouch ? NavHull::kHullDuckTop : NavHull::kHullStandTop, vPoint.z - NavHull::kHullSurfaceTolerance, vFloor);
}

bool CNavEngine::IsWalkBlocked(CTFPlayer* pLocal, const Vector& vFrom, const Vector& vTo, bool bCrouch)
{
	constexpr float flProbe = 96.f;
	const float flLength = CornerRoute::PlanarDistance(vFrom, vTo);
	if (flLength < 1.f)
		return false;

	CTraceFilterNavigation tFilter(pLocal);
	PathHullSegment_t tSegment{};
	CBaseEntity* pHit = nullptr;
	NavHull::WalkHull(&tFilter, vFrom, vFrom + (vTo - vFrom) * std::min(flProbe / flLength, 1.f), HALF_PLAYER_WIDTH, false, bCrouch, tSegment, pHit);
	return tSegment.m_bBlocked;
}

void CNavEngine::StartFromPlayer(CTFPlayer* pLocal, std::deque<Crumb_t>& vCrumbs)
{
	constexpr float flMaxDrift = 256.f;
	Crumb_t& tFirst = vCrumbs.front();
	const Vector vOrigin = pLocal->GetAbsOrigin();
	if (!pLocal->OnSolid() || tFirst.IsTransition() || std::fabs(tFirst.m_vPos.z - vOrigin.z) > PLAYER_STEP_HEIGHT * 2.f || CornerRoute::PlanarDistance(tFirst.m_vPos, vOrigin) > flMaxDrift)
		return;

	CTraceFilterNavigation tFilter(pLocal);
	tFirst.m_vPos = vOrigin;
	tFirst.m_vApproachDir = {};
	tFirst.m_bWallChecked = true;
	tFirst.m_bWidthChecked = true;
	while (vCrumbs.size() > 2)
	{
		const Crumb_t& tSkipped = vCrumbs[1];
		const Crumb_t& tNext = vCrumbs[2];
		const float flRemaining = CornerRoute::PlanarDistance(vOrigin, tNext.m_vPos);
		if (tSkipped.IsTransition() || tNext.IsTransition() || flRemaining >= CornerRoute::PlanarDistance(tSkipped.m_vPos, tNext.m_vPos)
			|| PlayerReach(&tFilter, vOrigin, tNext.m_vPos, HALF_PLAYER_WIDTH, tNext.m_bRequiresCrouch) < flRemaining - CornerRoute::CLEAR_TOLERANCE)
			break;
		vCrumbs.erase(vCrumbs.begin() + 1);
	}
}

void CNavEngine::StraightenCrumbs(CTFPlayer* pLocal, std::deque<Crumb_t>& vCrumbs)
{
	constexpr float flMaxDistance = 1600.f;
	CTraceFilterNavigation tFilter(pLocal);
	auto IsClear = [&](const Vector& vFrom, const Vector& vTo, bool bCrouch)
		{
			return PlayerReach(&tFilter, vFrom, vTo, CornerRoute::HULL_HALF_WIDTHS[0], bCrouch) >= CornerRoute::PlanarDistance(vFrom, vTo) - CornerRoute::CLEAR_TOLERANCE;
		};

	float flTravelled = 0.f;
	for (size_t i = 1; i + 1 < vCrumbs.size() && flTravelled <= flMaxDistance; ++i)
	{
		const Crumb_t& tPrevious = vCrumbs[i - 1];
		const Crumb_t& tNext = vCrumbs[i + 1];
		Crumb_t& tCrumb = vCrumbs[i];
		flTravelled += CornerRoute::PlanarDistance(tPrevious.m_vPos, tCrumb.m_vPos);
		if (tPrevious.IsTransition() || tCrumb.IsTransition() || tNext.IsTransition() || !tCrumb.m_pNavArea)
			continue;

		Vector vMoved = CornerRoute::StraightenPoint(tPrevious.m_vPos, tCrumb.m_vPos, tNext.m_vPos);
		if (CornerRoute::PlanarDistance(vMoved, tCrumb.m_vPos) < 2.f || !tCrumb.m_pNavArea->IsOverlapping(vMoved))
			continue;
		vMoved.z = tCrumb.m_pNavArea->GetZ(vMoved.x, vMoved.y);
		if (!IsClear(tPrevious.m_vPos, vMoved, tCrumb.m_bRequiresCrouch) || !IsClear(vMoved, tNext.m_vPos, tNext.m_bRequiresCrouch))
			continue;
		tCrumb.m_vPos = vMoved;
		tCrumb.m_bWallChecked = true;
	}
}

bool CNavEngine::FitSegmentToPlayer(ITraceFilter* pFilter, std::deque<Crumb_t>& vCrumbs, size_t iIndex, bool bCrouch)
{
	const Vector vStepUp = { 0.f, 0.f, PLAYER_STEP_HEIGHT };
	const Vector vFrom = vCrumbs[iIndex].m_vPos;
	const Vector vTarget = vCrumbs[iIndex + 1].m_vPos;
	vCrumbs[iIndex + 1].m_bWidthChecked = true;

	CGameTrace tTrace{};
	if (NavHull::SweepHull(pFilter, vFrom + vStepUp, vTarget + vStepUp, CornerRoute::HULL_HALF_WIDTHS[0], bCrouch ? NavHull::kHullDuckTop : NavHull::kHullStandTop, tTrace))
		return false;

	for (const float flHalfWidth : CornerRoute::HULL_HALF_WIDTHS)
	{
		Vector vFloor{};
		Vector vTo = vTarget;
		auto Fits = [&](const Vector& vPoint) { return PlayerFits(pFilter, vPoint, flHalfWidth, bCrouch, vFloor); };
		auto Reach = [&](const Vector& vStart, const Vector& vEnd) { return PlayerReach(pFilter, vStart, vEnd, flHalfWidth, bCrouch); };
		if (!CornerRoute::Settle(vTo, Fits))
			continue;

		const float flCleared = Reach(vFrom, vTo);
		CornerRoute::Bypass_t<Vector> tBypass{};
		if (flCleared < CornerRoute::PlanarDistance(vFrom, vTo) - CornerRoute::CLEAR_TOLERANCE)
		{
			tBypass = CornerRoute::FindBypass(vFrom, vTo, flCleared, Reach);
			if (!tBypass.m_bFound || !Fits(tBypass.m_vPoint))
				continue;
			tBypass.m_vPoint.z = vFloor.z;
		}

		if (iIndex + 2 < vCrumbs.size() && vTo != vTarget)
		{
			vCrumbs[iIndex + 1].m_vPos = vTo;
			vCrumbs[iIndex + 1].m_bWallChecked = true;
			vCrumbs[iIndex + 2].m_bWidthChecked = false;
		}
		if (!tBypass.m_bFound)
			return false;

		Crumb_t tCrumb = vCrumbs[iIndex + 1];
		if (vCrumbs[iIndex].m_pNavArea && vCrumbs[iIndex].m_pNavArea->IsOverlapping(tBypass.m_vPoint))
			tCrumb.m_pNavArea = vCrumbs[iIndex].m_pNavArea;
		tCrumb.m_vPos = tBypass.m_vPoint;
		tCrumb.m_vApproachDir = tBypass.m_vPoint - vFrom;
		tCrumb.m_vApproachDir.Normalize2D();
		tCrumb.m_bWallChecked = true;
		Vector vOnward = vCrumbs[iIndex + 1].m_vPos - tBypass.m_vPoint;
		if (vOnward.Normalize2D() > 0.01f)
			vCrumbs[iIndex + 1].m_vApproachDir = vOnward;
		vCrumbs[iIndex + 1].m_bWidthChecked = tBypass.m_bComplete;
		vCrumbs.insert(vCrumbs.begin() + static_cast<std::ptrdiff_t>(iIndex) + 1, tCrumb);
		return true;
	}
	return false;
}

bool CNavEngine::HullCheckCrumbs(CTFPlayer* pLocal, std::deque<Crumb_t>& vCrumbs, float flMaxDistance, size_t& iFailed, bool& bGap, CBaseEntity*& pBlocker)
{
	m_vHullDebug.clear();
	iFailed = 0;
	bGap = false;
	pBlocker = nullptr;
	if (!pLocal || vCrumbs.size() < 2)
		return true;

	const Vector vStepUp = { 0.f, 0.f, PLAYER_STEP_HEIGHT };
	constexpr float flRepairDistance = 1600.f;
	int iRepairs = 16;
	const Vector vMins = { -HALF_PLAYER_WIDTH, -HALF_PLAYER_WIDTH, 0.f };
	CTraceFilterNavigation tFilter(pLocal);

	if (Crumb_t& tFirst = vCrumbs.front(); !tFirst.m_bWidthChecked && !tFirst.IsTransition())
	{
		tFirst.m_bWidthChecked = true;
		Vector vFloor{};
		CornerRoute::Settle(tFirst.m_vPos, [&](const Vector& vPoint) { return PlayerFits(&tFilter, vPoint, CornerRoute::HULL_HALF_WIDTHS[2], tFirst.m_bRequiresCrouch, vFloor); });
	}

	m_vHullDebug.reserve(vCrumbs.size() - 1);
	float flTravelled = 0.f;
	for (size_t i = 0; i + 1 < vCrumbs.size() && flTravelled <= flMaxDistance; ++i)
	{
		const Crumb_t& a = vCrumbs[i];
		Crumb_t& b = vCrumbs[i + 1];
		flTravelled += a.m_vPos.DistTo(b.m_vPos);

		PathHullSegment_t tSegment{};
		tSegment.m_vStart = a.m_vPos + vStepUp;
		tSegment.m_vEnd = b.m_vPos + vStepUp;
		tSegment.m_vMins = vMins;
		tSegment.m_vMaxs = { HALF_PLAYER_WIDTH, HALF_PLAYER_WIDTH, b.m_bRequiresCrouch ? NavHull::kHullDuckTop : NavHull::kHullStandTop };
		if (a.IsTransition() || b.IsTransition())
		{
			tSegment.m_bSkipped = true;
			m_vHullDebug.push_back(std::move(tSegment));
			continue;
		}

		bool bCrouch = b.m_bRequiresCrouch;
		CBaseEntity* pHullBlocker = nullptr;
		if (WalkPathSegment(&tFilter, a.m_vPos, b.m_vPos, bCrouch, tSegment, pHullBlocker))
		{
			b.m_bRequiresCrouch = bCrouch;
			const float flTop = bCrouch ? NavHull::kHullDuckTop : NavHull::kHullStandTop;
			tSegment.m_vMaxs.z = flTop;

			if (iRepairs > 0 && flTravelled <= flRepairDistance && !b.m_bWidthChecked && FitSegmentToPlayer(&tFilter, vCrumbs, i, bCrouch))
			{
				iRepairs--;
				tSegment.m_vEnd = vCrumbs[i + 1].m_vPos + vStepUp;
				tSegment.m_bAdjusted = true;
				m_vHullDebug.push_back(std::move(tSegment));
				continue;
			}
			tSegment.m_vEnd = b.m_vPos + vStepUp;

			CGameTrace tFullTrace{};
			if (!NavHull::SweepHull(&tFilter, tSegment.m_vStart, tSegment.m_vEnd, HALF_PLAYER_WIDTH, flTop, tFullTrace))
			{
				tSegment.m_vHit = tFullTrace.endpos;
				tSegment.m_bTight = true;
			}
		}

		const bool bCrossArea = a.m_pNavArea != b.m_pNavArea;
		const bool bFail = (tSegment.m_bBlocked && bCrossArea) || tSegment.m_bGap;
		m_vHullDebug.push_back(std::move(tSegment));
		if (bFail)
		{
			iFailed = i;
			bGap = !(m_vHullDebug.back().m_bBlocked && bCrossArea);
			pBlocker = bGap ? nullptr : pHullBlocker;
			return false;
		}
	}

	return true;
}

bool CNavEngine::CheckCrumbLink(CTFPlayer* pLocal, const Crumb_t& a, Crumb_t& b, bool bHullCheck, int iExpire, bool& bTraced)
{
	bTraced = false;
	if (a.IsTransition() || b.IsTransition() || (a.m_pNavArea && a.m_pNavArea == b.m_pNavArea))
		return true;

	const bool bNative = a.m_pNavArea && b.m_pNavArea && m_pMap->HasDirectConnection(a.m_pNavArea, b.m_pNavArea);
	const auto it = m_pMap->m_mVischeckCache.find(AreaPair_t(a.m_pNavArea, b.m_pNavArea));
	if (it != m_pMap->m_mVischeckCache.end() && it->second.m_iExpireTick > I::GlobalVars->tickcount
		&& it->second.m_eVischeckState != VischeckStateEnum::NotChecked)
		return bNative || it->second.m_eVischeckState != VischeckStateEnum::NotVisible;
	if (bHullCheck)
		return true;

	bTraced = true;
	bool bNeedsCrouch = false;
	CBaseEntity* pBlocker = nullptr;
	const bool bPassable = IsPlayerPassableNavigation(pLocal, a.m_vPos, b.m_vPos, MASK_PLAYERSOLID, &bNeedsCrouch, &pBlocker);
	if (bNeedsCrouch)
		b.m_bRequiresCrouch = true;

	MarkConnection(*m_pMap, a.m_pNavArea, b.m_pNavArea, bPassable, bNative ? GetNativeBlockExpireTick(pBlocker) : iExpire);
	return bPassable || bNative;
}

bool CNavEngine::WalkPathSegment(ITraceFilter* pFilter, const Vector& vFrom, const Vector& vTo, bool& bCrouch, PathHullSegment_t& tSegment, CBaseEntity*& pHit)
{
	const HullWalkKey_t tKey = {
		{ static_cast<int>(std::lround(vFrom.x)), static_cast<int>(std::lround(vFrom.y)), static_cast<int>(std::lround(vFrom.z)),
		  static_cast<int>(std::lround(vTo.x)), static_cast<int>(std::lround(vTo.y)), static_cast<int>(std::lround(vTo.z)) },
		bCrouch };
	const int iNow = I::GlobalVars->tickcount;
	if (const auto it = m_mHullWalkCache.find(tKey); it != m_mHullWalkCache.end() && it->second.m_iExpireTick > iNow)
	{
		bCrouch = it->second.m_bCrouch;
		tSegment.m_vProfile = it->second.m_vProfile;
		return true;
	}

	if (!NavHull::WalkHull(pFilter, vFrom, vTo, NAV_GEN_HALF_WIDTH, true, bCrouch, tSegment, pHit))
		return false;

	if (m_mHullWalkCache.size() >= 4096)
		std::erase_if(m_mHullWalkCache, [iNow](const auto& tPair) { return tPair.second.m_iExpireTick <= iNow; });
	m_mHullWalkCache[tKey] = { TICKCOUNT_TIMESTAMP(0.5f), bCrouch, tSegment.m_vProfile };
	return true;
}

bool CNavEngine::BlockHullFailure(const std::deque<Crumb_t>& vCrumbs, size_t iFailed, bool bGap, CBaseEntity* pBlocker)
{
	if (iFailed + 1 >= vCrumbs.size())
		return false;

	size_t iEdge = iFailed;
	CNavArea* pTo = vCrumbs[iFailed + 1].m_pNavArea;
	while (vCrumbs[iEdge].m_pNavArea == pTo)
	{
		if (iEdge == 0)
			return false;
		--iEdge;
	}

	CNavArea* pFrom = vCrumbs[iEdge].m_pNavArea;
	if (!pFrom || !pTo || !m_pMap->IsAreaValid(pFrom) || !m_pMap->IsAreaValid(pTo) || !ConsumeHullReject())
		return false;

	MarkConnection(*m_pMap, pFrom, pTo, false, GetHullBlockExpireTick(pBlocker, bGap));
	m_tStats.m_iHullRejects++;
	if (Vars::Debug::Logging.Value)
		SDK::Output("NavEngine", std::format("Hull {} at segment {}: blocked {} -> {}", bGap ? "gap" : "block", iFailed, pFrom->m_uId, pTo->m_uId).c_str(), { 255, 200, 50 }, OUTPUT_CONSOLE | OUTPUT_DEBUG);
	return true;
}

bool CNavEngine::FitDropCrumbs(CTFPlayer* pLocal, std::deque<Crumb_t>& vCrumbs, size_t& iFailed)
{
	if (!pLocal)
		return true;

	bool bFits = true;
	CTraceFilterNavigation tFilter(pLocal);
	for (size_t i = 0; i + 1 < vCrumbs.size(); ++i)
	{
		Crumb_t& tDrop = vCrumbs[i];
		if (!tDrop.m_bRequiresDrop || !tDrop.m_pTargetArea || !tDrop.m_pTargetArea->IsOverlapping(tDrop.m_vPos, PLAYER_WIDTH))
			continue;

		const Vector vFrom = i > 0 ? vCrumbs[i - 1].m_vPos : pLocal->GetAbsOrigin();
		Vector vLanding{};
		bool bMoved = false;
		if (!NavHull::FitDrop(&tFilter, vFrom, tDrop.m_vPos, *tDrop.m_pTargetArea, tDrop.m_bRequiresCrouch, vLanding, bMoved))
		{
			if (bFits)
				iFailed = i;
			bFits = false;
			continue;
		}
		if (!bMoved)
			continue;

		tDrop.m_vPos = { vLanding.x, vLanding.y, tDrop.m_vPos.z };
		tDrop.m_vLanding = vLanding;
		tDrop.m_bCompactDrop = true;
		Vector vApproachDir = vLanding - vFrom;
		if (vApproachDir.Normalize2D() > 0.01f)
			tDrop.m_vApproachDir = vApproachDir;
		vCrumbs[i + 1].m_vPos = GetSafePointOnArea(tDrop.m_pTargetArea, vLanding);
	}
	return bFits;
}

void CNavEngine::KeepCrumbsOffWalls(CTFPlayer* pLocal, std::deque<Crumb_t>& vCrumbs, int iBudget)
{
	if (!Vars::Misc::Movement::NavEngine::HullCheck.Value || !pLocal || vCrumbs.size() < 2 || F::Ticks.m_bWarp || F::Ticks.m_bDoubletap)
		return;

	constexpr size_t nWindow = 16;
	constexpr int nProbes = 8;
	constexpr float flReach = HALF_PLAYER_WIDTH + NAV_WALL_CLEARANCE;
	constexpr float flMaxPush = flReach - NAV_GEN_HALF_WIDTH;
	const Vector vStepUp = { 0.f, 0.f, PLAYER_STEP_HEIGHT };
	const Vector vProbeMins = { -1.f, -1.f, 0.f };
	const Vector vProbeMaxs = { 1.f, 1.f, PLAYER_DUCK_HEIGHT - PLAYER_STEP_HEIGHT };
	CTraceFilterNavigation tFilter(pLocal);

	auto HullClear = [&](const Vector& vFrom, const Vector& vTo, float flHalfWidth, bool bCrouch)
		{
			CGameTrace tTrace{};
			return NavHull::SweepHull(&tFilter, vFrom + vStepUp, vTo + vStepUp, flHalfWidth, bCrouch ? NavHull::kHullDuckTop : NavHull::kHullStandTop, tTrace);
		};

	const size_t nEnd = std::min(vCrumbs.size() - 1, nWindow);
	for (size_t i = 0; i < nEnd && iBudget > 0; ++i)
	{
		Crumb_t& tCrumb = vCrumbs[i];
		if (tCrumb.m_bWallChecked)
			continue;

		tCrumb.m_bWallChecked = true;
		if (!tCrumb.m_pNavArea || tCrumb.IsTransition() || (i > 0 && vCrumbs[i - 1].IsTransition()))
			continue;

		iBudget--;
		const Vector vBase = tCrumb.m_vPos + vStepUp;
		Vector vPushDir = {};
		float flDepth = 0.f;
		for (int iProbe = 0; iProbe < nProbes; ++iProbe)
		{
			const float flYaw = static_cast<float>(iProbe) * (2.f * std::numbers::pi_v<float> / nProbes);
			const Vector vDir = { std::cos(flYaw), std::sin(flYaw), 0.f };

			CGameTrace tTrace{};
			SDK::TraceHull(vBase, vBase + vDir * flReach, vProbeMins, vProbeMaxs, MASK_PLAYERSOLID, &tFilter, &tTrace);
			if (tTrace.startsolid || tTrace.allsolid || tTrace.fraction >= 1.f)
				continue;

			const float flPenetration = flReach * (1.f - tTrace.fraction);
			vPushDir -= vDir * flPenetration;
			flDepth = std::max(flDepth, flPenetration);
		}

		if (vPushDir.Normalize() < 1.f || flDepth < 1.f)
			continue;

		CNavArea* pArea = tCrumb.m_pNavArea;
		Vector vMoved = tCrumb.m_vPos + vPushDir * std::min(flDepth, flMaxPush);
		vMoved.x = std::clamp(vMoved.x, pArea->m_vNwCorner.x, pArea->m_vSeCorner.x);
		vMoved.y = std::clamp(vMoved.y, pArea->m_vNwCorner.y, pArea->m_vSeCorner.y);
		vMoved.z = pArea->GetZ(vMoved.x, vMoved.y);
		if (vMoved.DistTo2DSqr(tCrumb.m_vPos) < 1.f)
			continue;

		const Vector vPrev = i > 0 ? vCrumbs[i - 1].m_vPos : pLocal->GetAbsOrigin();
		const Crumb_t& tNext = vCrumbs[i + 1];
		auto RouteClear = [&](const Vector& vPoint, float flHalfWidth)
			{
				return HullClear(vPrev, vPoint, flHalfWidth, tCrumb.m_bRequiresCrouch)
					&& (tNext.IsTransition() || HullClear(vPoint, tNext.m_vPos, flHalfWidth, tNext.m_bRequiresCrouch));
			};
		if (RouteClear(vMoved, RouteClear(tCrumb.m_vPos, HALF_PLAYER_WIDTH) ? HALF_PLAYER_WIDTH : NAV_GEN_HALF_WIDTH))
			tCrumb.m_vPos = vMoved;
	}
}

bool CNavEngine::ConsumeHullReject()
{
	const int iNow = I::GlobalVars->tickcount;
	if (m_iHullRejectExpireTick <= iNow || m_iHullRejectExpireTick > TICKCOUNT_TIMESTAMP(8.f))
		m_iHullRejects = 0;
	if (m_iHullRejects >= 6)
		return false;

	m_iHullRejects++;
	m_iHullRejectExpireTick = TICKCOUNT_TIMESTAMP(8.f);
	return true;
}

void CNavEngine::VischeckPath()
{
	if (!Vars::Misc::Movement::NavEngine::HullCheck.Value)
		m_vHullDebug.clear();
	if (m_vCrumbs.size() < 2 || m_bIgnoreTraces) return;

	auto pLocal = H::Entities.GetLocal();
	if (!pLocal) return;

	const float flInterval = std::clamp(Vars::Misc::Movement::NavEngine::VischeckTime.Value, 0.5f, 3.f);
	if (!m_tVischeck.Check(flInterval)) return;

	std::unique_lock lock(m_pMap->m_mutex, std::try_to_lock);
	if (!lock) return;
	m_tVischeck.Update();

	const bool bHullCheck = Vars::Misc::Movement::NavEngine::HullCheck.Value;
	const int iExpire = GetTransientVischeckExpireTick();
	const size_t nMax = std::min<size_t>(m_vCrumbs.size() - 1, 14);
	for (size_t i = 0; i < nMax; ++i)
	{
		bool bTraced = false;
		if (!CheckCrumbLink(pLocal, m_vCrumbs[i], m_vCrumbs[i + 1], bHullCheck, iExpire, bTraced))
		{
			AbandonPath("Traceline blocked");
			return;
		}
	}

	if (!bHullCheck)
		return;

	lock.unlock();
	size_t iFailed = 0;
	bool bGap = false;
	CBaseEntity* pBlocker = nullptr;
	constexpr float flRecheckDistance = 1600.f;
	if (HullCheckCrumbs(pLocal, m_vCrumbs, flRecheckDistance, iFailed, bGap, pBlocker)
		|| !lock.try_lock()
		|| !BlockHullFailure(m_vCrumbs, iFailed, bGap, pBlocker))
		return;

	auto vHullDebug = std::move(m_vHullDebug);
	AbandonPath(bGap ? "Gap in path" : "Hull blocked");
	if (m_vHullDebug.empty())
		m_vHullDebug = std::move(vHullDebug);
}

static float HazardAbandonThreshold(HazardKind eKind, bool bCapture, bool bSafeCapping)
{
	switch (eKind)
	{
	case HazardKind::Sentry: return 2500.f;
	case HazardKind::EnemyInvuln: return 1200.f;
	case HazardKind::Sticky: return (bCapture && !bSafeCapping) ? 2500.f : 900.f;
	case HazardKind::SentryMedium: return (bCapture && !bSafeCapping) ? 2500.f : 700.f;
	default: return std::numeric_limits<float>::infinity();
	}
}

void CNavEngine::CheckBlacklist(CTFPlayer* pLocal)
{
	const bool bCapture = m_eCurrentPriority == PriorityListEnum::Capture;
	const bool bSafeCapping = NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::SafeCapping);
	F::Hazards.SetIgnoreSentries(m_eCurrentPriority == PriorityListEnum::SnipeSentry || (bCapture && !bSafeCapping));

	if (!m_tBlacklistCheck.Run(0.5f) || m_bIgnoreTraces) return;

	F::Hazards.UpdateBotStanding(m_pLocalArea);
	if (F::Hazards.BotStandingOnHazard() || pLocal->IsInvulnerable())
		return;

	const int iNow = I::GlobalVars->tickcount;
	if (iNow - m_iLastBlacklistAbandonTick < TIME_TO_TICKS(0.4f))
		return;

	std::unique_lock lock(m_pMap->m_mutex, std::try_to_lock);
	if (!lock) return;

	const Vector vLocalOrigin = pLocal->GetAbsOrigin();
	for (size_t i = 0; i < m_vCrumbs.size() && i < 20; ++i)
	{
		const auto& tCrumb = m_vCrumbs[i];
		Vector vAhead = tCrumb.m_vPos - vLocalOrigin; vAhead.z = 0.f;
		if (vAhead.LengthSqr() > 1800.f * 1800.f) break;

		const float flHazard = F::Hazards.GetCost(tCrumb.m_pNavArea);
		const Hazard_t* pHazard = F::Hazards.GetHazard(tCrumb.m_pNavArea);
		const float flThreshold = pHazard ? HazardAbandonThreshold(pHazard->m_eKind, bCapture, bSafeCapping) : (bCapture ? 4000.f : 2500.f);

		const bool bAcceptedHazard = tCrumb.m_pNavArea == m_pAcceptedHazardArea && iNow < m_iAcceptedHazardExpireTick;
		const char* sReason = nullptr;
		if (!std::isfinite(flHazard))
			sReason = "Hard-blocked area ahead";
		else if (flHazard >= flThreshold && !bAcceptedHazard)
		{
			sReason = "Hazardous area ahead";
			m_pHazardAbandonArea = tCrumb.m_pNavArea;
		}
		else if (tCrumb.m_pNavArea && tCrumb.m_pNavArea != m_pLocalArea
			&& m_pMap->IsAreaBlocked(tCrumb.m_pNavArea, iNow))
			sReason = "Area blacklisted (stuck)";

		if (sReason)
		{
			m_iLastBlacklistAbandonTick = iNow;
			AbandonPath(sReason);
			return;
		}
	}
}

void CNavEngine::Reset(bool bForced)
{
	CancelPath();
	ClearStuckDestination();
	m_bIgnoreTraces = false;
	m_iNextRepathTick = 0;
	m_iLastBlacklistAbandonTick = 0;
	m_pHazardAbandonArea = nullptr;
	m_pAcceptedHazardArea = nullptr;
	m_iAcceptedHazardExpireTick = 0;
	m_pLocalArea = nullptr;
	m_pStartAreaCache = nullptr;
	m_bStartAreaCacheValid = false;
	m_vHullDebug.clear();
	m_mHullWalkCache.clear();
	m_tStats = {};
	m_vBlockedDoors.clear();
	m_bLocalAreaSearchFailed = false;
	m_tOffMeshTimer.Update();
	m_vOffMeshTarget = {};
	m_tNoAreaRetry.Update();
	m_tVischeck.Update();
	m_tBlacklistCheck.Update();
	m_tSetupCheck.Update();
	m_bSetupTime = false;
	m_aPayloadPos = {};
	m_aPayloadMoveTime = {};
	m_aSeenPayload = {};

	m_uWorldGeneration++;
	if (m_pPathWorker) m_pPathWorker->CancelAll();
	NavPolicy::Reset();

	if (m_pMap) m_pMap->Reset();
	EnsureMapLoaded(bForced);

	m_bMapHasBlueSetupGate = false;
	m_bMapHasRedSetupGate = false;
	if (m_pMap && m_pMap->m_eState == NavStateEnum::Active)
	{
		for (const auto& tArea : m_pMap->m_navfile.m_vAreas)
		{
			if (tArea.m_iTFAttributeFlags & TF_NAV_BLUE_SETUP_GATE)
				m_bMapHasBlueSetupGate = true;
			if (tArea.m_iTFAttributeFlags & TF_NAV_RED_SETUP_GATE)
				m_bMapHasRedSetupGate = true;
			if (m_bMapHasBlueSetupGate && m_bMapHasRedSetupGate)
				break;
		}
	}
}

bool CNavEngine::EnsureMapLoaded(bool bForced)
{
	const char* szLevelName = I::EngineClient ? I::EngineClient->GetLevelName() : nullptr;
	const std::string_view sLevelName = szLevelName ? szLevelName : "";
	if (sLevelName.empty())
		return false;

	const bool bLevelChanged = sLevelName != m_sNavLevel;
	if (!bLevelChanged)
	{
		if (m_pMap && m_pMap->m_eState == NavStateEnum::Active)
		{
			if (m_pPathWorker && m_pPathWorker->IsRunning())
				return true;
			if (!bForced && m_bNavLoadAttempted && !m_tNavRetry.Check(1.f))
				return false;
			if (m_pPathWorker && m_pPathWorker->Start(m_pMap.get()))
			{
				m_tNavRetry.Update();
				m_sLastFailureReason.clear();
				return true;
			}
			m_sLastFailureReason = "Path worker failed to start";
			m_pMap.reset();
			m_tNavRetry.Update();
			return false;
		}
		if (!bForced && m_bNavLoadAttempted && !m_tNavRetry.Check(1.f))
			return false;
	}

	m_sNavLevel = sLevelName;

	std::string sNormalizedLevel(sLevelName);
	std::replace(sNormalizedLevel.begin(), sNormalizedLevel.end(), '\\', '/');

	std::filesystem::path tLevelPath(sNormalizedLevel);
	std::string sMapName = tLevelPath.filename().replace_extension().string();
	if (sMapName.empty())
		return false;

	std::string sBaseMapName = sMapName;
	if (const size_t uUgcPos = sBaseMapName.find(".ugc"); uUgcPos != std::string::npos && uUgcPos > 0)
		sBaseMapName.resize(uUgcPos);

	const std::filesystem::path tWorkingDirectory = std::filesystem::current_path();
	std::filesystem::path tGameDirectory = I::EngineClient->GetGameDirectory() ? I::EngineClient->GetGameDirectory() : "tf";
	if (tGameDirectory.empty())
		tGameDirectory = "tf";
	if (tGameDirectory.is_relative())
		tGameDirectory = tWorkingDirectory / tGameDirectory;
	tGameDirectory = tGameDirectory.lexically_normal();

	const std::filesystem::path tInstallPath = (tGameDirectory / "maps" / (sMapName + ".nav")).lexically_normal();
	m_sNavInstallPath = tInstallPath.string();

	std::vector<std::filesystem::path> vCandidates;
	std::unordered_set<std::string> setSeenCandidates;
	auto AddCandidate = [&](std::filesystem::path tCandidate)
	{
		if (tCandidate.empty())
			return;
		tCandidate.replace_extension(".nav");
		if (!tCandidate.has_extension())
			return;
		tCandidate = tCandidate.lexically_normal();
		if (setSeenCandidates.insert(tCandidate.string()).second)
			vCandidates.push_back(std::move(tCandidate));
	};

	auto AddNameCandidates = [&](const std::string& sName)
	{
		const std::string sFile = sName + ".nav";
		AddCandidate(tGameDirectory / "maps" / sFile);
		AddCandidate(tGameDirectory / "download" / "maps" / sFile);
		AddCandidate(tGameDirectory / "maps" / "workshop" / sFile);
		AddCandidate(tGameDirectory / "download" / "maps" / "workshop" / sFile);
		AddCandidate(tWorkingDirectory / "tf" / "maps" / sFile);
		AddCandidate(tWorkingDirectory / "tf" / "download" / "maps" / sFile);
		AddCandidate(tWorkingDirectory / "tf" / "maps" / "workshop" / sFile);
		AddCandidate(tWorkingDirectory / "tf" / "download" / "maps" / "workshop" / sFile);
		AddCandidate(tWorkingDirectory / "maps" / sFile);
		AddCandidate(tWorkingDirectory / "tf" / sFile);
		AddCandidate(tWorkingDirectory / "unibox" / "Nav" / sFile);
		AddCandidate(tWorkingDirectory / "Unibox" / "Nav" / sFile);
	};

	AddNameCandidates(sMapName);
	AddCandidate(tGameDirectory / sNormalizedLevel);
	AddCandidate(tWorkingDirectory / "tf" / sNormalizedLevel);
	if (sBaseMapName != sMapName)
		AddNameCandidates(sBaseMapName);

	std::error_code tError;
	auto AddCustomDirCandidates = [&](const std::filesystem::path& tCustomRoot)
	{
		if (!std::filesystem::is_directory(tCustomRoot, tError))
			return;
		for (const auto& tEntry : std::filesystem::directory_iterator(tCustomRoot, tError))
		{
			if (tError || !tEntry.is_directory(tError))
				continue;
			const auto& tPackDir = tEntry.path();
			AddCandidate(tPackDir / "maps" / (sMapName + ".nav"));
			AddCandidate(tPackDir / "maps" / "workshop" / (sMapName + ".nav"));
			if (sBaseMapName != sMapName)
			{
				AddCandidate(tPackDir / "maps" / (sBaseMapName + ".nav"));
				AddCandidate(tPackDir / "maps" / "workshop" / (sBaseMapName + ".nav"));
			}
		}
	};

	AddCustomDirCandidates(tGameDirectory / "custom");
	const std::filesystem::path tWorkCustom = (tWorkingDirectory / "tf" / "custom").lexically_normal();
	if (tWorkCustom != (tGameDirectory / "custom").lexically_normal())
		AddCustomDirCandidates(tWorkCustom);

	if (m_pPathWorker) m_pPathWorker->Stop();
	if (m_pMap && m_pMap->m_eState == NavStateEnum::Active)
	{
		F::NavBotDanger.ResetSpawn();
		F::Hazards.Reset();
	}

	m_pMap.reset();
	m_vRespawnRoomExitAreas.clear();
	m_bUpdatedRespawnRooms = false;
	bool bTriedAnyFile = false;

	for (const auto& tCandidate : vCandidates)
	{
		if (!std::filesystem::is_regular_file(tCandidate, tError))
			continue;

		bTriedAnyFile = true;
		const std::string sCandidate = tCandidate.string();
		auto pCandidateMap = std::make_unique<CMap>(sCandidate.c_str());
		if (pCandidateMap->m_eState == NavStateEnum::Active)
		{
			m_pMap = std::move(pCandidateMap);
			if (Vars::Debug::Logging.Value)
				SDK::Output("NavEngine", std::format("Nav File location: {}", sCandidate).c_str(), { 50, 255, 50 }, OUTPUT_CONSOLE | OUTPUT_DEBUG | OUTPUT_TOAST | OUTPUT_MENU);
			break;
		}
	}

	if (!m_pMap && I::FileSystem)
	{
		std::vector<std::string> vFsCandidates;
		std::unordered_set<std::string> setSeenFs;
		auto AddFsCandidate = [&](std::string sRel)
		{
			if (sRel.empty())
				return;
			std::replace(sRel.begin(), sRel.end(), '\\', '/');
			if (setSeenFs.insert(sRel).second)
				vFsCandidates.push_back(std::move(sRel));
		};

		if (sNormalizedLevel.find('/') != std::string::npos)
		{
			std::filesystem::path tRelPath(sNormalizedLevel);
			tRelPath.replace_extension(".nav");
			AddFsCandidate(tRelPath.generic_string());
		}
		AddFsCandidate("maps/" + sMapName + ".nav");
		AddFsCandidate("maps/workshop/" + sMapName + ".nav");
		if (sBaseMapName != sMapName)
		{
			AddFsCandidate("maps/" + sBaseMapName + ".nav");
			AddFsCandidate("maps/workshop/" + sBaseMapName + ".nav");
		}

		constexpr const char* aPathIds[] = { "GAME", "BSP", nullptr };
		for (const auto& sRelPath : vFsCandidates)
		{
			for (const char* szPathId : aPathIds)
			{
				const FileHandle_t hFile = I::FileSystem->Open(sRelPath.c_str(), "rb", szPathId);
				if (!hFile)
					continue;

				const unsigned uSize = I::FileSystem->Size(hFile);
				if (uSize >= 16 && uSize <= 512u * 1024u * 1024u)
				{
					std::vector<uint8_t> vData(uSize);
					const int iRead = I::FileSystem->Read(vData.data(), static_cast<int>(uSize), hFile);
					I::FileSystem->Close(hFile);
					if (iRead == static_cast<int>(uSize))
					{
						bTriedAnyFile = true;
						const std::string sVirtualPath = std::format("[FS:{}] {}", szPathId ? szPathId : "DEFAULT", sRelPath);
						auto pCandidateMap = std::make_unique<CMap>(sVirtualPath.c_str(), vData.data(), vData.size());
						if (pCandidateMap->m_eState == NavStateEnum::Active)
						{
							m_pMap = std::move(pCandidateMap);
							if (Vars::Debug::Logging.Value)
								SDK::Output("NavEngine", std::format("Nav File location: {}", sVirtualPath).c_str(), { 50, 255, 50 }, OUTPUT_CONSOLE | OUTPUT_DEBUG | OUTPUT_TOAST | OUTPUT_MENU);
							break;
						}
					}
				}
				else
				{
					I::FileSystem->Close(hFile);
				}
			}
			if (m_pMap)
				break;
		}
	}

	if (m_pMap && m_pMap->m_eState == NavStateEnum::Active)
	{
		if (!m_pPathWorker || !m_pPathWorker->Start(m_pMap.get()))
		{
			m_sLastFailureReason = "Path worker failed to start";
			m_pMap.reset();
		}
		else
			m_sLastFailureReason.clear();
	}
	else
	{
		m_sLastFailureReason = bTriedAnyFile ? "Invalid or unsupported navmesh file" : "Navmesh file not found";
	}

	m_sNavLevel = sLevelName;
	m_bNavLoadAttempted = true;
	m_tNavRetry.Update();
	return m_pMap && m_pMap->m_eState == NavStateEnum::Active && m_pPathWorker && m_pPathWorker->IsRunning();
}

std::string CNavEngine::GetNavInstallPath()
{
	if (m_sNavInstallPath.empty())
	{
		const char* szLevelName = I::EngineClient ? I::EngineClient->GetLevelName() : nullptr;
		std::filesystem::path tMapName = std::filesystem::path(szLevelName ? szLevelName : "").filename();
		std::filesystem::path tGameDirectory = I::EngineClient && I::EngineClient->GetGameDirectory() ? I::EngineClient->GetGameDirectory() : "tf";
		if (tGameDirectory.is_relative())
			tGameDirectory = std::filesystem::current_path() / tGameDirectory;
		tMapName.replace_extension(".nav");
		m_sNavInstallPath = (tGameDirectory / "maps" / tMapName).lexically_normal().string();
	}
	return m_sNavInstallPath;
}

void CNavEngine::Shutdown()
{
	if (m_pPathWorker) m_pPathWorker->Stop();
}

bool CNavEngine::IsNavMeshLoaded() const
{
	return m_pMap && m_pMap->m_eState == NavStateEnum::Active && m_pPathWorker && m_pPathWorker->IsRunning();
}

bool CNavEngine::IsReady()
{
	if (!Vars::Misc::Movement::NavEngine::Enabled.Value) { m_tRestartTimer.Update(); return false; }
	if (!m_tRestartTimer.Check(0.5f))                       return false;
	if (!I::EngineClient->IsInGame())                     return false;
	return IsNavMeshLoaded();
}

void CNavEngine::ClearPathState()
{
	m_vCrumbs.clear();
	m_tCurrentCrumb = {};
	m_tLastCrumb = {};
	m_vCurrentPathDir = {};
	m_vLastLookTarget = {};
	m_iRecentFallSpeedIndex = 0;
	m_nRecentFallSpeedCount = 0;
	m_vLastStuckSamplePos = {};
	m_flLastDistToCrumb = FLT_MAX;
	m_vLastShortcutCheck = {};
	m_pLastProgressArea = nullptr;
	m_iStuckJumps = 0;
	m_iJumpStartTick = 0;
	m_iDoorWaitStartTick = 0;
	m_iDoorWaitEntIndex = 0;
	m_bHoldingCrouch = false;
	ResetFollowVariation();
	m_vHullDebug.clear();
	m_tStuckSampleTimer.Update();
	m_tLastProgressTimer.Update();
}

void CNavEngine::AbandonPath(const char* sReason, bool bStuck)
{
	if (!m_pMap) return;

	m_sLastFailureReason = sReason;
	m_tStats.m_iAbandons++;
	m_tStats.m_sLastAbandon = sReason;
	m_tStats.m_flLastAbandonTime = I::GlobalVars ? I::GlobalVars->curtime : 0.f;
	bool bGiveUp = false;
	if (bStuck)
	{
		m_tStats.m_iStuck++;
		RecordStuckFailure();

		const int iNow = NavRuntime::CurrentTick();
		if (m_iStuckDestinationCount > 0 && m_iStuckDestinationExpireTick > iNow
			&& m_vStuckDestination.DistToSqr(m_vLastDestination) <= 160.f * 160.f)
			m_iStuckDestinationCount++;
		else
		{
			m_iStuckDestinationCount = 1;
			m_vStuckDestination = m_vLastDestination;
		}
		m_iStuckDestinationExpireTick = TICKCOUNT_TIMESTAMP(std::max(Vars::Misc::Movement::NavEngine::StuckExpireTime.Value, 1)
			+ std::max(Vars::Misc::Movement::NavEngine::StuckBlacklistTime.Value, 1) * std::min(m_iStuckDestinationCount, 5));
		bGiveUp = m_iStuckDestinationCount >= 4;
	}
	ClearPathState();
	m_uPendingRequestId = 0;
	if (m_pPathWorker) m_pPathWorker->CancelAll();
	if (bGiveUp)
	{
		m_sLastFailureReason = "Repeated stuck failures";
		m_vFailedDestination = m_vLastDestination;
		m_iFailedDestinationTick = TICKCOUNT_TIMESTAMP(std::min(2.5f * (m_iStuckDestinationCount - 3), 15.f));
		m_bRepathRequested = false;
		m_bRepathOnFail = false;
		m_eCurrentPriority = PriorityListEnum::None;
	}
	else if (bStuck || m_bRepathOnFail)
	{
		m_bRepathRequested = true;
		m_iNextRepathTick = std::max(m_iNextRepathTick, TICKCOUNT_TIMESTAMP(bStuck ? 0.1f : 0.2f));
	}
	else
	{
		m_eCurrentPriority = PriorityListEnum::None;
	}
}

CNavArea* CNavEngine::GetPathStartArea(CTFPlayer* pLocal, const Vector& vLocalOrigin)
{
	if (!m_pMap || !pLocal)
		return m_pLocalArea;

	const bool bLocalValid = m_pMap->IsAreaValid(m_pLocalArea);
	if (bLocalValid)
	{
		const float flLocalRise = m_pLocalArea->GetNearestPoint(Vector2D(vLocalOrigin.x, vLocalOrigin.y)).z - vLocalOrigin.z;
		if (!pLocal->OnSolid() || (flLocalRise <= PLAYER_STEP_HEIGHT && m_pLocalArea->IsOverlapping(vLocalOrigin, HALF_PLAYER_WIDTH)))
		{
			m_bStartAreaCacheValid = false;
			return m_pLocalArea;
		}
	}
	else if (!pLocal->OnSolid())
		return nullptr;

	const int iNow = I::GlobalVars->tickcount;
	if (m_bStartAreaCacheValid && (!m_pStartAreaCache || m_pMap->IsAreaValid(m_pStartAreaCache))
		&& (iNow == m_iStartAreaCacheTick
			|| (iNow > m_iStartAreaCacheTick && iNow - m_iStartAreaCacheTick <= TIME_TO_TICKS(0.2f)
				&& m_vStartAreaCacheOrigin.DistToSqr(vLocalOrigin) <= 16.f * 16.f)))
		return m_pStartAreaCache;

	const float flTakeoffSpeed = std::max(pLocal->GetAbsVelocity().Length2D(), TFGame::AIR_SPEED_CAP);
	const Vector vMins = pLocal->m_vecMins();
	const Vector vMaxs = pLocal->m_vecMaxs();
	CTraceFilterNavigation filter(pLocal);

	std::lock_guard lock(m_pMap->m_mutex);
	std::vector<CNavArea*> vCandidates;
	m_pMap->CollectAreasAround(vLocalOrigin, 325.f, vCandidates);
	if (bLocalValid && std::find(vCandidates.begin(), vCandidates.end(), m_pLocalArea) == vCandidates.end())
		vCandidates.push_back(m_pLocalArea);

	struct StartCandidate_t { float m_flScore; CNavArea* m_pArea; Vector m_vNearest; };
	std::vector<StartCandidate_t> vScored;
	vScored.reserve(vCandidates.size());
	for (auto* pCand : vCandidates)
	{
		if (!pCand || m_pMap->IsAreaBlocked(pCand, iNow))
			continue;

		const Vector vNearest = pCand->GetNearestPoint(Vector2D(vLocalOrigin.x, vLocalOrigin.y));
		const float flRise = vNearest.z - vLocalOrigin.z;
		if (flRise > TFGame::CROUCH_JUMP_REACH || flRise < -PLAYER_JUMP_HEIGHT)
			continue;

		const float flPlanar = vNearest.DistTo2D(vLocalOrigin);
		if (flRise > PLAYER_STEP_HEIGHT && !TFGame::CanJumpAcross(flPlanar, flRise, flTakeoffSpeed / TFGame::TAKEOFF_SPEED_SCALE))
			continue;

		const float flUp = std::max(flRise, 0.f);
		float flScore = flPlanar * flPlanar + flRise * flRise * 8.f + flUp * flUp * 4.f;
		if (pCand == m_pLocalArea) flScore *= 0.9f;
		vScored.push_back({ flScore, pCand, vNearest });
	}

	constexpr size_t nMaxTraced = 12;
	const size_t nTraced = std::min(vScored.size(), nMaxTraced);
	std::partial_sort(vScored.begin(), vScored.begin() + nTraced, vScored.end(),
		[](const StartCandidate_t& a, const StartCandidate_t& b) { return a.m_flScore < b.m_flScore; });

	CNavArea* pResult = m_pLocalArea;
	for (size_t i = 0; i < nTraced; ++i)
	{
		const Vector& vNearest = vScored[i].m_vNearest;
		const float flTopZ = std::max(vLocalOrigin.z, vNearest.z) + PLAYER_STEP_HEIGHT;
		const Vector vRaised = { vLocalOrigin.x, vLocalOrigin.y, flTopZ };
		const Vector vAbove = { vNearest.x, vNearest.y, flTopZ };

		CGameTrace trace{};
		SDK::TraceHull(vLocalOrigin + Vector(0.f, 0.f, 1.f), vRaised, vMins, vMaxs, MASK_PLAYERSOLID, &filter, &trace);
		if (trace.startsolid || trace.allsolid || trace.fraction < 1.f)
			continue;

		if (vNearest.DistTo2D(vLocalOrigin) > 1.f)
		{
			SDK::TraceHull(vRaised, vAbove, vMins, vMaxs, MASK_PLAYERSOLID, &filter, &trace);
			if (trace.startsolid || trace.allsolid
				|| (trace.fraction < 1.f && trace.endpos.DistTo2DSqr(vAbove) > HALF_PLAYER_WIDTH * HALF_PLAYER_WIDTH * 0.25f))
				continue;
		}

		pResult = vScored[i].m_pArea;
		break;
	}

	m_pStartAreaCache = pResult;
	m_vStartAreaCacheOrigin = vLocalOrigin;
	m_iStartAreaCacheTick = iNow;
	m_bStartAreaCacheValid = true;
	return pResult;
}

void CNavEngine::RecordStuckFailure()
{
	if (!m_pMap) return;

	std::lock_guard lock(m_pMap->m_mutex);
	auto IsValid = [&](CNavArea* pArea) { return pArea && m_pMap->IsAreaValid(pArea); };

	const bool bTransitionActive = !m_vCrumbs.empty() && IsValid(m_vCrumbs.front().m_pNavArea)
		&& m_vCrumbs.front().IsTransition();

	CNavArea* pFrom = nullptr;
	if (bTransitionActive)
		pFrom = m_vCrumbs.front().m_pNavArea;
	else if (IsValid(m_tLastCrumb.m_pNavArea))
		pFrom = m_tLastCrumb.m_pNavArea;
	else if (IsValid(m_pLocalArea))
		pFrom = m_pLocalArea;
	else if (!m_vCrumbs.empty() && IsValid(m_vCrumbs.front().m_pNavArea))
		pFrom = m_vCrumbs.front().m_pNavArea;
	if (!pFrom) return;

	size_t iScanStart = 0;
	if (!bTransitionActive && IsValid(m_pLocalArea) && m_pLocalArea != pFrom)
	{
		if (const auto it = std::ranges::find(m_vCrumbs, m_pLocalArea, &Crumb_t::m_pNavArea); it != m_vCrumbs.end())
		{
			pFrom = m_pLocalArea;
			iScanStart = static_cast<size_t>(std::distance(m_vCrumbs.begin(), it));
		}
	}

	CNavArea* pTo = nullptr;
	bool bNearTransition = true;
	for (size_t i = iScanStart; i < m_vCrumbs.size() && !pTo; ++i)
	{
		if (IsValid(m_vCrumbs[i].m_pNavArea) && m_vCrumbs[i].m_pNavArea != pFrom)
		{
			pTo = m_vCrumbs[i].m_pNavArea;
			if (!bTransitionActive)
			{
				auto pLocal = H::Entities.GetLocal();
				const bool bHasTransitionPos = i > 0 || IsValid(m_tLastCrumb.m_pNavArea);
				const Vector& vTransitionPos = i > 0 ? m_vCrumbs[i - 1].m_vPos : m_tLastCrumb.m_vPos;
				bNearTransition = !pLocal || !bHasTransitionPos
					|| pLocal->GetAbsOrigin().DistTo2DSqr(vTransitionPos) <= 128.f * 128.f;
			}
		}
	}
	if (!pTo && IsValid(m_tCurrentCrumb.m_pNavArea) && m_tCurrentCrumb.m_pNavArea != pFrom)
	{
		pTo = m_tCurrentCrumb.m_pNavArea;
		bNearTransition = true;
	}

	const int iNow = NavRuntime::CurrentTick();
	const int iExpireTime = std::max(Vars::Misc::Movement::NavEngine::StuckExpireTime.Value, 1);
	const int iBlacklistTime = std::max(Vars::Misc::Movement::NavEngine::StuckBlacklistTime.Value, 1);
	auto Strike = [&](CachedStucktime_t& tStuck)
		{
			if (tStuck.m_iExpireTick != 0 && tStuck.m_iExpireTick <= iNow)
				tStuck.m_iTimeStuck = 0;
			tStuck.m_iTimeStuck++;
			tStuck.m_iExpireTick = TICKCOUNT_TIMESTAMP(iExpireTime);
			return tStuck.m_iTimeStuck;
		};

	if (!pTo)
	{
		Strike(m_pMap->m_mConnectionStuckTime[AreaPair_t(pFrom, pFrom)]);
		EnsureLocalExit();
		return;
	}

	auto& tEdgeStuck = m_pMap->m_mConnectionStuckTime[AreaPair_t(pFrom, pTo)];
	const int iEdgeStrikes = Strike(tEdgeStuck);
	if (!bNearTransition)
	{
		EnsureLocalExit();
		return;
	}

	const int iEdgeBlacklist = iBlacklistTime * std::min(iEdgeStrikes, 5);
	tEdgeStuck.m_iExpireTick = TICKCOUNT_TIMESTAMP(iEdgeBlacklist + iExpireTime);
	MarkConnection(*m_pMap, pFrom, pTo, false, TICKCOUNT_TIMESTAMP(iEdgeBlacklist), true);

	auto& tAreaStuck = m_pMap->m_mAreaStuckTime[pTo];
	const int iAreaStrikes = Strike(tAreaStuck);
	const int iAreaBlacklist = iBlacklistTime * std::min(iAreaStrikes, 5);
	tAreaStuck.m_iExpireTick = TICKCOUNT_TIMESTAMP(iAreaBlacklist + iExpireTime);
	if (iAreaStrikes >= 2 && pTo != m_pLocalArea)
		MarkConnection(*m_pMap, pTo, pTo, false, TICKCOUNT_TIMESTAMP(iAreaBlacklist), true);
	EnsureLocalExit();
}

void CNavEngine::EnsureLocalExit()
{
	if (!m_pMap || !m_pMap->IsAreaValid(m_pLocalArea)) return;

	std::lock_guard lock(m_pMap->m_mutex);
	if (!m_pMap->HasUsableExit(m_pLocalArea, I::GlobalVars->tickcount))
		m_pMap->ShortenExitBlocks(m_pLocalArea, TICKCOUNT_TIMESTAMP(5.f));
}

bool CNavEngine::ShouldWaitForDoor(CTFPlayer* pLocal, const Vector& vCrumbTarget)
{
	Vector vOrigin = pLocal->GetAbsOrigin();
	Vector vDir = vCrumbTarget - vOrigin; vDir.z = 0.f;
	if (vDir.Normalize() < 1.f)
	{
		m_iDoorWaitStartTick = 0;
		m_iDoorWaitEntIndex = 0;
		return false;
	}

	CTraceFilterDoors tFilter;
	CGameTrace tTrace{};
	SDK::TraceHull(vOrigin, vOrigin + vDir * 64.f, pLocal->m_vecMins(), pLocal->m_vecMaxs(), MASK_PLAYERSOLID, &tFilter, &tTrace);
	if (!tTrace.DidHit())
	{
		m_iDoorWaitStartTick = 0;
		m_iDoorWaitEntIndex = 0;
		return false;
	}

	const int iNow = I::GlobalVars->tickcount;
	const int iDoorEntIndex = tTrace.m_pEnt ? tTrace.m_pEnt->entindex() : 0;
	const Vector vDoorOrigin = tTrace.m_pEnt ? tTrace.m_pEnt->GetAbsOrigin() : Vector();
	const Vector vDoorAngles = tTrace.m_pEnt ? tTrace.m_pEnt->GetAbsAngles() : Vector();
	if (iDoorEntIndex != m_iDoorWaitEntIndex || !m_iDoorWaitStartTick)
	{
		m_iDoorWaitStartTick = iNow;
		m_iDoorWaitEntIndex = iDoorEntIndex;
		m_vDoorWaitLastOrigin = vDoorOrigin;
		m_vDoorWaitLastAngles = vDoorAngles;
	}
	const bool bDoorMoving = vDoorOrigin.DistToSqr(m_vDoorWaitLastOrigin) > 0.01f || vDoorAngles.DistToSqr(m_vDoorWaitLastAngles) > 0.01f;
	m_vDoorWaitLastOrigin = vDoorOrigin;
	m_vDoorWaitLastAngles = vDoorAngles;
	if (tTrace.m_pEnt && bDoorMoving
		&& iNow - m_iDoorWaitStartTick < TIME_TO_TICKS(8.f))
		return true;
	if (iNow - m_iDoorWaitStartTick < TIME_TO_TICKS(4.f))
		return true;

	BlockDoor(tTrace.m_pEnt);
	return false;
}

void CNavEngine::BlockDoor(CBaseEntity* pDoor)
{
	if (!m_pMap || !pDoor)
		return;

	const int iIndex = pDoor->entindex();
	auto it = std::ranges::find(m_vBlockedDoors, iIndex, &BlockedDoor_t::m_iEntIndex);
	if (it == m_vBlockedDoors.end())
	{
		m_vBlockedDoors.emplace_back();
		it = m_vBlockedDoors.end() - 1;
		it->m_iEntIndex = iIndex;
	}
	if (it->m_bActive)
		return;

	const Vector vOrigin = pDoor->GetAbsOrigin();
	const Vector vMins = vOrigin + pDoor->m_vecMins() - Vector(12.f, 12.f, 0.f);
	const Vector vMaxs = vOrigin + pDoor->m_vecMaxs() + Vector(12.f, 12.f, 0.f);

	std::lock_guard lock(m_pMap->m_mutex);

	std::vector<CNavArea*> vCandidates;
	const Vector vCenter = (vMins + vMaxs) * 0.5f;
	m_pMap->m_navfile.QueryOverlapping(vCenter, (vMaxs - vMins).Length() * 0.5f + 64.f, vCandidates);

	it->m_vAreas.clear();
	it->m_iStrikes++;
	it->m_vClosedOrigin = vOrigin;
	it->m_vClosedAngles = pDoor->GetAbsAngles();
	it->m_iExpireTick = TICKCOUNT_TIMESTAMP(30.f * std::min(it->m_iStrikes, 6));
	it->m_bActive = true;

	for (auto pArea : vCandidates)
	{
		const float flMinX = std::min(pArea->m_vNwCorner.x, pArea->m_vSeCorner.x), flMaxX = std::max(pArea->m_vNwCorner.x, pArea->m_vSeCorner.x);
		const float flMinY = std::min(pArea->m_vNwCorner.y, pArea->m_vSeCorner.y), flMaxY = std::max(pArea->m_vNwCorner.y, pArea->m_vSeCorner.y);
		if (flMaxX < vMins.x || flMinX > vMaxs.x || flMaxY < vMins.y || flMinY > vMaxs.y
			|| pArea->m_flMaxZ < vMins.z || pArea->m_flMinZ > vMaxs.z)
			continue;

		it->m_vAreas.push_back(pArea);
		MarkConnection(*m_pMap, pArea, pArea, false, it->m_iExpireTick, true);
	}

	if (Vars::Debug::Logging.Value)
		SDK::Output("NavEngine", std::format("Blocked closed door #{} ({} areas)", iIndex, it->m_vAreas.size()).c_str(), { 255, 200, 50 }, OUTPUT_CONSOLE | OUTPUT_DEBUG);
}

void CNavEngine::ReleaseBlockedDoor(BlockedDoor_t& tDoor)
{
	tDoor.m_bActive = false;
	if (!m_pMap)
		return;

	std::lock_guard lock(m_pMap->m_mutex);
	for (auto pArea : tDoor.m_vAreas)
	{
		const auto it = m_pMap->m_mVischeckCache.find(AreaPair_t(pArea, pArea));
		if (it != m_pMap->m_mVischeckCache.end() && it->second.m_bStuckBlacklist && !it->second.m_bPassable)
			m_pMap->m_mVischeckCache.erase(it);
	}
	tDoor.m_vAreas.clear();
}

void CNavEngine::UpdateBlockedDoors()
{
	if (m_vBlockedDoors.empty() || !m_tDoorUpdateTimer.Run(0.25f))
		return;

	const int iNow = I::GlobalVars->tickcount;
	for (auto& tDoor : m_vBlockedDoors)
	{
		if (!tDoor.m_bActive)
			continue;

		auto pEntity = I::ClientEntityList->GetClientEntity(tDoor.m_iEntIndex);
		auto pDoor = pEntity ? pEntity->As<CBaseEntity>() : nullptr;
		const bool bGone = !pDoor;
		const bool bMoved = pDoor && !pDoor->IsDormant()
			&& (pDoor->GetAbsOrigin().DistToSqr(tDoor.m_vClosedOrigin) > 8.f * 8.f
				|| pDoor->GetAbsAngles().DistToSqr(tDoor.m_vClosedAngles) > 5.f * 5.f);
		if (bGone || bMoved || iNow >= tDoor.m_iExpireTick)
			ReleaseBlockedDoor(tDoor);
	}

	std::erase_if(m_vBlockedDoors, [iNow](const BlockedDoor_t& tDoor)
		{
			return !tDoor.m_bActive && iNow >= tDoor.m_iExpireTick;
		});
}

void CNavEngine::ResetStuckProgress(const Vector& vLocalOrigin, const Vector& vCrumbTarget)
{
	m_vLastStuckSamplePos = vLocalOrigin;
	m_flLastDistToCrumb = (vCrumbTarget - vLocalOrigin).Length();
	m_pLastProgressArea = m_pLocalArea;
	m_iStuckJumps = 0;
	m_iDoorWaitStartTick = 0;
	m_tLastProgressTimer.Update();
}

void CNavEngine::CancelPath()
{
	ClearPathState();
	m_eCurrentPriority = PriorityListEnum::None;
	m_bIgnoreTraces = false;
	F::Hazards.SetIgnoreSentries(false);
	m_iNextRepathTick = 0;
	m_bRepathRequested = false;
	m_bRepathOnFail = false;
	m_uPendingRequestId = 0;
	m_vPendingDestination = {};
	m_ePendingPriority = PriorityListEnum::None;
	m_bPendingRepathOnFail = false;
	m_bPendingIgnoreTraces = false;
	m_ePriorityBeforePending = PriorityListEnum::None;
	m_bHadActivePathBeforePending = false;
	m_bRecoveryRetryUsed = false;
	m_bBypassFailedDestination = false;
	ClearFailedDestination();
	m_bStartAreaCacheValid = false;
	if (m_pPathWorker) m_pPathWorker->CancelAll();
}

void CNavEngine::UpdateRespawnRooms()
{
	if (!m_pMap) return;

	auto IsAreaInRespawnRoom = [](const TriggerData_t& tRoom, const CNavArea& tArea) -> bool
		{
			constexpr float flSampleSpacing = 32.0f;
			const float flWidth = std::fabs(tArea.m_vSeCorner.x - tArea.m_vNwCorner.x);
			const float flHeight = std::fabs(tArea.m_vSeCorner.y - tArea.m_vNwCorner.y);
			const int iXSamples = std::max(static_cast<int>(std::ceil(flWidth / flSampleSpacing)), 1);
			const int iYSamples = std::max(static_cast<int>(std::ceil(flHeight / flSampleSpacing)), 1);

			for (int iX = 0; iX <= iXSamples; ++iX)
			{
				const float flX = std::lerp(tArea.m_vNwCorner.x, tArea.m_vSeCorner.x, static_cast<float>(iX) / iXSamples);
				for (int iY = 0; iY <= iYSamples; ++iY)
				{
					const float flY = std::lerp(tArea.m_vNwCorner.y, tArea.m_vSeCorner.y, static_cast<float>(iY) / iYSamples);
					if (tRoom.PointIsWithin({ flX, flY, tArea.GetZ(flX, flY) + 18.0f }))
						return true;
				}
			}

			return false;
		};

	std::lock_guard lock(m_pMap->m_mutex);
	m_vRespawnRoomExitAreas.clear();
	for (auto& tArea : m_pMap->m_navfile.m_vAreas)
		tArea.m_iTFAttributeFlags &= ~TF_NAV_SPAWN_ROOM_EXIT;

	std::unordered_set<CNavArea*> setSpawnAreas;
	for (const auto& tRoom : m_vRespawnRooms)
	{
		if (!tRoom.tData.m_pModel) continue;

		for (auto& tArea : m_pMap->m_navfile.m_vAreas)
		{
			if (IsAreaInRespawnRoom(tRoom.tData, tArea))
			{
				setSpawnAreas.insert(&tArea);
				const uint32_t uFlags = tRoom.m_iTeam == 0
					? TF_NAV_SPAWN_ROOM_ANY
					: (tRoom.m_iTeam == TF_TEAM_BLUE ? TF_NAV_SPAWN_ROOM_BLUE : TF_NAV_SPAWN_ROOM_RED);
				tArea.m_iTFAttributeFlags |= uFlags;
			}
		}
	}

	for (auto& tArea : m_pMap->m_navfile.m_vAreas)
		if (tArea.m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_ANY)
			setSpawnAreas.insert(&tArea);

	BridgeSpawnIslands(H::Entities.GetLocal());

	std::unordered_set<CNavArea*> setExitAreas;
	for (auto pArea : setSpawnAreas)
		for (auto& tConn : pArea->m_vConnections)
			if (tConn.m_pArea
				&& !(tConn.m_pArea->m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_ANY))
			{
				tConn.m_pArea->m_iTFAttributeFlags |= TF_NAV_SPAWN_ROOM_EXIT;
				if (setExitAreas.insert(tConn.m_pArea).second)
					m_vRespawnRoomExitAreas.push_back(tConn.m_pArea);
			}

	m_pMap->m_mVischeckCache.clear();
	m_pMap->m_mConnectionStuckTime.clear();
	m_pMap->m_mAreaStuckTime.clear();
	m_bUpdatedRespawnRooms = true;
}

void CNavEngine::BridgeSpawnIslands(CTFPlayer* pLocal)
{
	auto& vAreas = m_pMap->m_navfile.m_vAreas;
	const size_t nAreas = vAreas.size();
	if (!pLocal || !nAreas)
		return;

	constexpr float flMaxGap = 160.f;
	constexpr int iMaxPasses = 3;
	const CNavArea* pFirst = vAreas.data();
	auto IndexOf = [&](const CNavArea* pArea) { return static_cast<size_t>(pArea - pFirst); };

	auto Connect = [](CNavArea* pFrom, CNavArea* pTo)
		{
			if (std::ranges::any_of(pFrom->m_vConnections, [&](const NavConnect_t& tConn) { return tConn.m_pArea == pTo; }))
				return;

			NavConnect_t tConn{};
			tConn.m_uId = pTo->m_uId;
			tConn.m_pArea = pTo;
			pFrom->m_vConnections.push_back(tConn);

			const Vector vDelta = pTo->m_vCenter - pFrom->m_vCenter;
			const int iDir = std::fabs(vDelta.x) > std::fabs(vDelta.y) ? (vDelta.x > 0.f ? 1 : 3) : (vDelta.y > 0.f ? 2 : 0);
			pFrom->m_vConnectionsDir[iDir].push_back(tConn);
			pFrom->m_uConnectionCount++;
		};

	CTraceFilterNavigation tFloorFilter(pLocal);
	auto HasFloor = [&](const Vector& vFrom, const Vector& vTo)
		{
			const int iSamples = std::max(static_cast<int>(std::ceil((vTo - vFrom).Length2D() / 16.f)), 1);
			for (int iSample = 0; iSample <= iSamples; ++iSample)
			{
				const Vector vPoint = vFrom + (vTo - vFrom) * (static_cast<float>(iSample) / iSamples);
				CGameTrace tTrace{};
				SDK::Trace(vPoint + Vector(0.f, 0.f, PLAYER_STEP_HEIGHT), vPoint - Vector(0.f, 0.f, PLAYER_STEP_HEIGHT * 2.f),
					MASK_PLAYERSOLID, &tFloorFilter, &tTrace);
				if (tTrace.startsolid || tTrace.fraction >= 1.f || tTrace.endpos.z < vPoint.z - PLAYER_STEP_HEIGHT)
					return false;
			}
			return true;
		};

	int iBridges = 0;
	for (int iPass = 0; iPass < iMaxPasses; ++iPass)
	{
		std::vector<size_t> vParent(nAreas);
		std::iota(vParent.begin(), vParent.end(), size_t{ 0 });
		auto Find = [&](size_t i)
			{
				while (vParent[i] != i)
					i = vParent[i] = vParent[vParent[i]];
				return i;
			};

		for (size_t i = 0; i < nAreas; ++i)
			for (const auto& tConn : vAreas[i].m_vConnections)
				if (tConn.m_pArea && tConn.m_pArea >= pFirst && tConn.m_pArea < pFirst + nAreas)
					vParent[Find(i)] = Find(IndexOf(tConn.m_pArea));

		std::vector<size_t> vSize(nAreas, 0);
		std::vector<char> vSpawn(nAreas, 0);
		for (size_t i = 0; i < nAreas; ++i)
		{
			const size_t uRoot = Find(i);
			vSize[uRoot]++;
			if (vAreas[i].m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_ANY)
				vSpawn[uRoot] = 1;
		}

		struct Bridge_t { CNavArea* m_pFrom = nullptr; CNavArea* m_pTo = nullptr; float m_flScore = FLT_MAX; Vector m_vFrom = {}; Vector m_vTo = {}; };
		std::unordered_map<size_t, std::unordered_map<size_t, Bridge_t>> mBridges;

		std::vector<CNavArea*> vNear;
		for (size_t i = 0; i < nAreas; ++i)
		{
			CNavArea* pArea = &vAreas[i];
			const size_t uRoot = Find(i);
			if (!vSpawn[uRoot])
				continue;

			const float flHalfDiag = (pArea->m_vSeCorner - pArea->m_vNwCorner).Length2D() * 0.5f;
			m_pMap->m_navfile.QueryOverlapping(pArea->m_vCenter, flHalfDiag + flMaxGap + 64.f, vNear);
			for (auto pOther : vNear)
			{
				const size_t uOtherRoot = Find(IndexOf(pOther));
				if (uOtherRoot == uRoot || vSize[uOtherRoot] <= vSize[uRoot])
					continue;

				Vector vFrom = pArea->GetNearestPoint(Vector2D(pOther->m_vCenter.x, pOther->m_vCenter.y));
				const Vector vTo = pOther->GetNearestPoint(Vector2D(vFrom.x, vFrom.y));
				vFrom = pArea->GetNearestPoint(Vector2D(vTo.x, vTo.y));

				const float flGap = (vFrom - vTo).Length2D();
				const float flDeltaZ = std::fabs(vFrom.z - vTo.z);
				if (flGap > flMaxGap || flDeltaZ > PLAYER_JUMP_HEIGHT)
					continue;

				const float flScore = flGap + flDeltaZ * 2.f;
				auto& tBest = mBridges[uRoot][uOtherRoot];
				if (flScore >= tBest.m_flScore || !IsPlayerPassableNavigation(pLocal, vFrom, vTo))
					continue;

				tBest = { pArea, pOther, flScore, vFrom, vTo };
			}
		}

		int iPassBridges = 0;
		for (auto& [uRoot, mTargets] : mBridges)
		{
			std::vector<Bridge_t> vBest;
			for (auto& [uTarget, tBridge] : mTargets)
				if (tBridge.m_pFrom)
					vBest.push_back(tBridge);
			std::ranges::sort(vBest, {}, &Bridge_t::m_flScore);

			for (size_t i = 0; i < vBest.size() && i < 2; ++i)
			{
				Connect(vBest[i].m_pFrom, vBest[i].m_pTo);
				Connect(vBest[i].m_pTo, vBest[i].m_pFrom);
				if (HasFloor(vBest[i].m_vFrom, vBest[i].m_vTo))
				{
					m_pMap->m_setWalkableBridges.emplace(vBest[i].m_pFrom, vBest[i].m_pTo);
					m_pMap->m_setWalkableBridges.emplace(vBest[i].m_pTo, vBest[i].m_pFrom);
				}
				iPassBridges++;
			}
		}

		iBridges += iPassBridges;
		if (!iPassBridges)
			break;
	}

	if (iBridges && Vars::Debug::Logging.Value)
		SDK::Output("NavEngine", std::format("Bridged {} isolated spawn connections", iBridges).c_str(), { 50, 255, 50 }, OUTPUT_CONSOLE | OUTPUT_DEBUG);
}

void CNavEngine::RecoverOffMesh(CTFPlayer* pLocal, CNavArea* pArea, const Vector& vLocalOrigin)
{
	if (!m_tOffMeshRecoverTimer.Run(0.25f)) return;

	std::vector<CNavArea*> vCandidates;
	m_pMap->CollectAreasAround(vLocalOrigin, 325.0f, vCandidates);
	if (pArea && std::find(vCandidates.begin(), vCandidates.end(), pArea) == vCandidates.end())
		vCandidates.push_back(pArea);

	CNavArea* pRecovery = nullptr;
	Vector vTarget = {};
	float flBest = FLT_MAX;
	CTraceFilterNavigation filter(pLocal);

	for (auto* pCand : vCandidates)
	{
		if (!pCand) continue;
		Vector vCandTarget = pCand->GetNearestPoint(Vector2D(vLocalOrigin.x, vLocalOrigin.y));
		const float flOutside = pCand->GetVerticalOutside(vLocalOrigin);
		const float flSurfaceDelta = std::fabs(vCandTarget.z - vLocalOrigin.z);
		if (flOutside > PLAYER_CROUCHED_JUMP_HEIGHT && flSurfaceDelta > PLAYER_HEIGHT + 24.0f)
			continue;

		CGameTrace trace;
		SDK::Trace(vLocalOrigin, vCandTarget, MASK_PLAYERSOLID, &filter, &trace);
		Vector vResolved = trace.fraction >= 1.0f ? vCandTarget : trace.endpos;
		if (trace.fraction <= 0.05f || vResolved.DistToSqr(vLocalOrigin) < 16.0f * 16.0f)
			continue;

		Vector vPlanar = vCandTarget - vLocalOrigin; vPlanar.z = 0.0f;
		float flScore = vPlanar.LengthSqr() + flSurfaceDelta * flSurfaceDelta * 8.0f + flOutside * flOutside * 12.0f;
		if (pCand == pArea) flScore *= 0.9f;

		if (flScore < flBest) { flBest = flScore; pRecovery = pCand; vTarget = vResolved; }
	}

	if (pRecovery)
	{
		m_vOffMeshTarget = vTarget;
		std::vector<CachedPathCrumb_t> vRecoveryCrumbs;
		if (!pArea)
		{
			CachedPathCrumb_t tStart{};
			tStart.m_pNavArea = pRecovery;
			tStart.m_vPos = vLocalOrigin;
			vRecoveryCrumbs.push_back(tStart);

			CachedPathCrumb_t tEnd{};
			tEnd.m_pNavArea = pRecovery;
			tEnd.m_vPos = vTarget;
			vRecoveryCrumbs.push_back(tEnd);
		}
		else
		{
			const SolveContext tContext = CMap::BuildSolveContext();
			std::lock_guard lock(m_pMap->m_mutex);
			m_pMap->SolveCrumbs(vLocalOrigin, pArea, vTarget, pRecovery, tContext, vRecoveryCrumbs, nullptr);
		}
		if (vRecoveryCrumbs.empty())
			return;

		m_vCrumbs.clear();
		for (const auto& tCached : vRecoveryCrumbs)
			m_vCrumbs.push_back(ToCrumb(tCached));
		m_vLastDestination = vTarget;
		m_eCurrentPriority = PriorityListEnum::Patrol;
		m_tOffMeshTimer.Update();
	}
}

void CNavEngine::Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	m_bUnstucking = false;
	if (!Vars::Misc::Movement::NavEngine::Enabled.Value && !Vars::Misc::Movement::FollowBot::UseNav.Value)
	{
		m_bWasEnabled = false;
		if (IsPathing())
			CancelPath();
		return;
	}
	NavPolicy::Update();
	if (const uint32_t uEpoch = NavPolicy::GetEpoch(); uEpoch != m_uPolicyEpoch)
	{
		m_uPolicyEpoch = uEpoch;
		if (m_pMap) m_pMap->ClearDynamicBlocks();
		m_vBlockedDoors.clear();
		ClearFailedDestination();
		ClearStuckDestination();
		if (IsPathing())
			CancelPath();
	}
	if (!pLocal)
	{
		CancelPath();
		return;
	}
	const uint64_t uRouteSeed = CMap::GetRouteSeed(pLocal);
	if (uRouteSeed != m_uRouteSeed)
	{
		m_uRouteSeed = uRouteSeed;
		ResetFollowVariation();
	}

	if (!Vars::Misc::Movement::NavEngine::Enabled.Value) m_bWasEnabled = false;
	else if (I::EngineClient->IsInGame() && !m_bWasEnabled)
	{
		m_bWasEnabled = true;
		Reset(true);
	}

	if (!m_bUpdatedRespawnRooms) UpdateRespawnRooms();

	UpdateBlockedDoors();
	PollPathWorker(pLocal);

	if (!pLocal->IsAlive() || F::FollowBot.m_bActive)
	{
		CancelPath();
		return;
	}

	EnsureMapLoaded();

	if (NavRuntime::IsMovementLocked(pLocal))
	{
		CancelPath();
		return;
	}

	if (m_bRepathRequested && I::GlobalVars->tickcount >= m_iNextRepathTick)
	{
		m_bRepathRequested = false;
		if (!NavTo(m_vLastDestination, m_eCurrentPriority, m_bRepathOnFail, m_bIgnoreTraces))
		{
			m_bRepathRequested = m_sLastFailureReason == "Path worker unavailable" || m_sLastFailureReason == "Not ready"
				|| m_sLastFailureReason == "Warping/Doubletapping";
			if (m_bRepathRequested)
				m_iNextRepathTick = TICKCOUNT_TIMESTAMP(0.25f);
		}
	}

	const bool bShouldCancelPath = (m_eCurrentPriority == PriorityListEnum::Engineer
		&& !F::NavBotEngineer.IsEngieMode(pLocal))
		|| (m_eCurrentPriority == PriorityListEnum::Capture
		&& !NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::CaptureObjectives))
		|| (m_eCurrentPriority == PriorityListEnum::EscapeSpawn
		&& !Vars::Misc::Movement::NavBot::EscapeSpawn.Value);
	if (bShouldCancelPath)
	{
		CancelPath();
		return;
	}

	if (!pCmd
		|| (pCmd->buttons & (IN_FORWARD | IN_BACK | IN_MOVERIGHT | IN_MOVELEFT) && !F::Misc.m_bAntiAFK)
		|| !IsReady())
		return;

	const Vector vLocalOrigin = pLocal->GetAbsOrigin();
	CNavArea* pArea = GetLocalNavArea(vLocalOrigin);
	const float flAreaSurface = pArea ? pArea->GetNearestPoint(Vector2D(vLocalOrigin.x, vLocalOrigin.y)).z : 0.f;
	const bool bOnNavMesh = pArea
		&& pArea->IsOverlapping(vLocalOrigin)
		&& flAreaSurface <= vLocalOrigin.z + PLAYER_STEP_HEIGHT
		&& (!pLocal->OnSolid() || flAreaSurface >= vLocalOrigin.z - PLAYER_STEP_HEIGHT * 2.f);

	if (bOnNavMesh || IsPathing())
		m_tOffMeshTimer.Update();
	else
		RecoverOffMesh(pLocal, pArea, vLocalOrigin);

	if (Vars::Misc::Movement::NavEngine::VischeckEnabled.Value && !F::Ticks.m_bWarp && !F::Ticks.m_bDoubletap)
		VischeckPath();

	KeepCrumbsOffWalls(pLocal, m_vCrumbs, 2);
	FollowCrumbs(pLocal, pWeapon, pCmd);
	CheckBlacklist(pLocal);
}

void CNavEngine::SampleFallSpeed(float flVerticalVelocity)
{
	m_flRecentFallSpeeds[m_iRecentFallSpeedIndex] = flVerticalVelocity;
	m_iRecentFallSpeedIndex = (m_iRecentFallSpeedIndex + 1) % m_flRecentFallSpeeds.size();
	m_nRecentFallSpeedCount = std::min(m_nRecentFallSpeedCount + 1, m_flRecentFallSpeeds.size());
}

bool CNavEngine::RecentlyAtRest() const
{
	if (m_nRecentFallSpeedCount == 0) return false;
	for (size_t i = 0; i < m_nRecentFallSpeedCount; ++i)
		if (m_flRecentFallSpeeds[i] > 0.01f || m_flRecentFallSpeeds[i] < -0.01f)
			return false;
	return true;
}

StuckPhase CNavEngine::TickStuckSample(const Vector& vLocalOrigin, const Vector& vCrumbTarget)
{
	auto pLocal = H::Entities.GetLocal();
	if (!pLocal)
		return StuckPhase::Idle;

	if (pLocal->m_flMaxspeed() <= 1.f)
	{
		m_vLastStuckSamplePos = vLocalOrigin;
		m_flLastDistToCrumb = (vCrumbTarget - vLocalOrigin).Length();
		m_iStuckJumps = 0;
		m_tStuckSampleTimer.Update();
		m_tLastProgressTimer.Update();
		return StuckPhase::Idle;
	}

	if (!pLocal->OnSolid())
	{
		m_vLastStuckSamplePos = vLocalOrigin;
		m_flLastDistToCrumb = std::min(m_flLastDistToCrumb, (vCrumbTarget - vLocalOrigin).Length());
		m_tLastProgressTimer.Update();
		return StuckPhase::Idle;
	}

	const float flSampleTime = std::clamp(Vars::Misc::Movement::NavEngine::StuckTime.Value, 0.1f, 0.9f);
	if (m_tStuckSampleTimer.Check(flSampleTime))
	{
		m_tStuckSampleTimer.Update();

		const float flDistToCrumb = (vCrumbTarget - vLocalOrigin).Length();
		const float flSpeed = pLocal->GetAbsVelocity().Length2D();
		bool bAreaAdvanced = false;
		if (m_pLocalArea && m_pLastProgressArea && m_pLocalArea != m_pLastProgressArea)
		{
			const size_t nScan = std::min<size_t>(m_vCrumbs.size(), 8);
			const auto itBegin = m_vCrumbs.begin();
			const auto itEnd = itBegin + nScan;
			const auto itLocal = std::find_if(itBegin, itEnd, [&](const Crumb_t& tCrumb) { return tCrumb.m_pNavArea == m_pLocalArea; });
			const auto itLast = std::find_if(itBegin, itEnd, [&](const Crumb_t& tCrumb) { return tCrumb.m_pNavArea == m_pLastProgressArea; });
			bAreaAdvanced = itLocal != itEnd && (itLast == itEnd || itLocal > itLast);
		}
		const bool bFirstSample = m_flLastDistToCrumb == FLT_MAX || m_vLastStuckSamplePos.IsZero();
		const bool bCloser = flDistToCrumb < m_flLastDistToCrumb - std::max(12.f, flSpeed * flSampleTime * 0.35f);
		const bool bProgress = bFirstSample || bAreaAdvanced || bCloser;

		m_vLastStuckSamplePos = vLocalOrigin;
		if (bFirstSample || bCloser || bAreaAdvanced)
			m_flLastDistToCrumb = flDistToCrumb;

		if (bProgress)
		{
			m_iStuckJumps = 0;
			m_pLastProgressArea = m_pLocalArea;
			m_tLastProgressTimer.Update();
			return StuckPhase::Idle;
		}
	}

	const float flDetectTime = std::max(Vars::Misc::Movement::NavEngine::StuckDetectTime.Value, flSampleTime);
	if (m_iStuckJumps > 0)
		return m_tLastProgressTimer.Check(std::max(flDetectTime * 0.5f, 0.2f)) ? StuckPhase::Fail : StuckPhase::Idle;
	if (!m_tLastProgressTimer.Check(flDetectTime)) return StuckPhase::Idle;
	if (!m_tLastProgressTimer.Check(flDetectTime + 0.25f)) return StuckPhase::Jump;
	return StuckPhase::Fail;
}

void CNavEngine::DoLookAtPath(CTFPlayer* pLocal, CUserCmd* pCmd, const Vector& vMoveTarget, bool bHaveTarget)
{
	if (G::Attacking == 1)
	{
		m_vLastLookTarget = {};
		return;
	}
	if (F::BotUtils.IsLegitAimActive())
	{
		m_vLastLookTarget = {};
		return;
	}

	const auto eLook = Vars::Misc::Movement::NavEngine::LookAtPath.Value;
	const bool bSilent = eLook == Vars::Misc::Movement::NavEngine::LookAtPathEnum::Silent
		|| eLook == Vars::Misc::Movement::NavEngine::LookAtPathEnum::LegitSilent;
	const bool bLegit = eLook == Vars::Misc::Movement::NavEngine::LookAtPathEnum::Legit
		|| eLook == Vars::Misc::Movement::NavEngine::LookAtPathEnum::LegitSilent;

	if (eLook == Vars::Misc::Movement::NavEngine::LookAtPathEnum::Off
		|| (bSilent && G::AntiAim))
	{
		m_vLastLookTarget = {};
		F::BotUtils.InvalidateLLAP();
		return;
	}

	if (!bHaveTarget)
	{
		m_vLastLookTarget = {};
		if (bLegit) F::BotUtils.LookLegit(pLocal, pCmd, Vec3{}, bSilent);
		else F::BotUtils.InvalidateLLAP();
		return;
	}

	Vector vLookTarget = vMoveTarget;
	Vector vPathDirection = vMoveTarget - pLocal->GetAbsOrigin();
	vPathDirection.z = 0.f;
	const bool bHasPathDirection = vPathDirection.Length2D() > 24.f;
	if (bHasPathDirection)
		vPathDirection.Normalize();
	if (!m_vLastLookTarget.IsZero())
	{
		Vector vLastDirection = m_vLastLookTarget - pLocal->GetAbsOrigin();
		vLastDirection.z = 0.f;
		const bool bHasLastDirection = vLastDirection.Length2D() > 24.f;
		if (bHasLastDirection)
			vLastDirection.Normalize();
		const bool bLastForward = !bHasPathDirection || !bHasLastDirection || vPathDirection.Dot(vLastDirection) >= 0.2f;
		if (bLastForward)
		{
			const float flBlend = std::clamp(I::GlobalVars->interval_per_tick * 15.f, 0.f, 1.f);
			vLookTarget = m_vLastLookTarget.Lerp(vLookTarget, flBlend);

			Vector vBlendedDirection = vLookTarget - pLocal->GetAbsOrigin();
			vBlendedDirection.z = 0.f;
			if (bHasPathDirection && vBlendedDirection.Length2D() > 24.f && vPathDirection.Dot(vBlendedDirection.Normalized()) < 0.2f)
				vLookTarget = vMoveTarget;
		}
		else
			m_vLastLookTarget = {};
	}
	m_vLastLookTarget = vLookTarget;

	if (bLegit)
	{
		F::BotUtils.LookLegit(pLocal, pCmd, vLookTarget, bSilent);
	}
	else
	{
		F::BotUtils.InvalidateLLAP();
		const Vec3 vEye = pLocal->GetEyePosition();
		F::BotUtils.LookAtPath(pCmd, Vec2(vLookTarget.x, vLookTarget.y), vEye, bSilent);
	}
}

void CNavEngine::ClearStuckDestination()
{
	m_vStuckDestination = {};
	m_iStuckDestinationCount = 0;
	m_iStuckDestinationExpireTick = 0;
}

void CNavEngine::ClearFailedDestination()
{
	m_vFailedDestination = {};
	m_iFailedDestinationTick = 0;
	m_iNoSolutionCount = 0;
}

void CNavEngine::ResetFollowVariation()
{
	m_pVariationArea = nullptr;
	m_vVariationBase = {};
	m_vVariationDir = {};
	m_vVariationTarget = {};
	m_flVariationApplied = -1.f;
	m_iVariationRetryTick = 0;
	m_bVariationTargetValid = false;
}

void CNavEngine::ApplyFollowVariation(CTFPlayer* pLocal, const Crumb_t& tCrumb, const Crumb_t* pNext, const Vector& vLocalOrigin, Vector& vMoveTarget)
{
	const float flVariation = Vars::Misc::Movement::NavBot::Enabled.Value
		? std::clamp(Vars::Misc::Movement::NavBot::MovementVariation.Value / 100.f, 0.f, 1.f)
		: 0.f;
	if (!pLocal || !tCrumb.m_pNavArea || !m_pMap || flVariation <= 0.f)
		return;

	Vector vDirection = tCrumb.m_vApproachDir;
	vDirection.z = 0.f;
	if (vDirection.Normalize() <= 0.01f)
		return;

	const int iNow = I::GlobalVars->tickcount;
	const bool bSameKey = m_pVariationArea == tCrumb.m_pNavArea
		&& m_vVariationBase.DistToSqr(tCrumb.m_vPos) < 1.f
		&& std::fabs(m_flVariationApplied - flVariation) < 0.001f
		&& m_vVariationDir.Dot(vDirection) >= 0.995f;
	if (bSameKey && m_bVariationTargetValid)
	{
		vMoveTarget = m_vVariationTarget;
		return;
	}
	if (bSameKey && iNow < m_iVariationRetryTick)
		return;

	m_pVariationArea = tCrumb.m_pNavArea;
	m_vVariationBase = tCrumb.m_vPos;
	m_vVariationDir = vDirection;
	m_flVariationApplied = flVariation;
	m_bVariationTargetValid = false;

	const uint32_t uArea = tCrumb.m_pNavArea->m_uId
		? tCrumb.m_pNavArea->m_uId
		: static_cast<uint32_t>(m_pMap->GetAreaIndex(tCrumb.m_pNavArea));
	const uint32_t uHash = GetSeededValue(m_uRouteSeed, uArea);
	float flLateral = static_cast<float>(uHash & 0xffffu) / 32767.5f - 1.f;
	flLateral *= 12.f * flVariation;

	const Vector vSide = { -vDirection.y, vDirection.x, 0.f };
	const Vector vTarget = GetSafePointOnArea(tCrumb.m_pNavArea, tCrumb.m_vPos + vSide * flLateral);

	bool bNeedsCrouch = false;
	const bool bIncomingClear = vTarget.DistTo2DSqr(tCrumb.m_vPos) >= 1.f
		&& IsPlayerPassableNavigation(pLocal, vLocalOrigin, vTarget, MASK_PLAYERSOLID, &bNeedsCrouch)
		&& !bNeedsCrouch;
	bool bOutgoingClear = true;
	if (pNext)
	{
		bNeedsCrouch = false;
		bOutgoingClear = IsPlayerPassableNavigation(pLocal, vTarget, pNext->m_vPos, MASK_PLAYERSOLID, &bNeedsCrouch)
			&& !bNeedsCrouch;
	}
	if (!bIncomingClear || !bOutgoingClear)
	{
		m_iVariationRetryTick = iNow + TIME_TO_TICKS(0.25f);
		return;
	}

	m_iVariationRetryTick = 0;
	m_vVariationTarget = vTarget;
	m_bVariationTargetValid = true;
	vMoveTarget = vTarget;
}

void CNavEngine::PressJump(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	if (G::LastUserCmd && F::Misc.CanGroundJump(pLocal))
		pCmd->buttons |= IN_JUMP;
}

void CNavEngine::UpdateLandingCrouch(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	if (m_iNavJumpTick && !pLocal->OnSolid())
	{
		pCmd->buttons |= IN_DUCK;
		m_bHoldingCrouch = true;
		return;
	}

	m_iNavJumpTick = 0;
	if (m_bHoldingCrouch)
	{
		pCmd->buttons &= ~IN_DUCK;
		m_bHoldingCrouch = false;
	}
}

void CNavEngine::FollowWithoutCrumbs(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	UpdateLandingCrouch(pLocal, pCmd);

	if (m_uPendingRequestId != 0 || m_bRepathRequested)
	{
		DoLookAtPath(pLocal, pCmd, {}, false);
		return;
	}

	if (!m_tOffMeshTimer.Check(6.0f) || m_vOffMeshTarget.IsZero())
	{
		ClearPathState();
		m_bRepathOnFail = false;
		m_eCurrentPriority = PriorityListEnum::None;
		DoLookAtPath(pLocal, pCmd, {}, false);
		return;
	}

	m_eCurrentPriority = PriorityListEnum::Patrol;
	SDK::WalkTo(pCmd, pLocal, m_vOffMeshTarget);
	if (!IsPayloadEscortPaceState(pLocal, pLocal->GetAbsOrigin())
		&& pLocal->OnSolid()
		&& NavRuntime::CanIssueNavJump(pWeapon, pCmd))
	{
		pCmd->buttons &= ~IN_DUCK;
		PressJump(pLocal, pCmd);
		m_iNavJumpTick = I::GlobalVars->tickcount;
		m_bUnstucking = true;
	}
}

void CNavEngine::FollowCrumbs(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	m_bUnstucking = false;

	if (m_vCrumbs.empty())
	{
		FollowWithoutCrumbs(pLocal, pWeapon, pCmd);
		return;
	}

	const Vector vLocalOrigin = pLocal->GetAbsOrigin();
	const Vector vLocalVelocity = pLocal->GetAbsVelocity();
	const bool bPayloadEscortPace = IsPayloadEscortPaceState(pLocal, vLocalOrigin);

	SampleFallSpeed(vLocalVelocity.z);

	bool bResetHeight = RecentlyAtRest();
	if (bResetHeight && !F::Ticks.m_bWarp && !F::Ticks.m_bDoubletap)
	{
		bResetHeight = false;
		Vector vEnd = vLocalOrigin; vEnd.z -= 100.0f;
		CGameTrace trace;
		CTraceFilterNavigation filter(pLocal);
		filter.m_iObject = OBJECT_DEFAULT;
		SDK::TraceHull(vLocalOrigin, vEnd, pLocal->m_vecMins(), pLocal->m_vecMaxs(), MASK_PLAYERSOLID, &filter, &trace);
		if (trace.DidHit() && trace.m_pEnt && trace.m_pEnt->IsBuilding())
			bResetHeight = true;
	}

	constexpr float kReachRadius = 40.f;
	constexpr float kArrivedRadius = 14.f;
	constexpr float kMaxShortcutLength = 512.f;
	constexpr int kMaxShortcutsPerTick = 4;
	int nShortcuts = 0;
	constexpr float kJumpReachRadius = HALF_PLAYER_WIDTH;

	Vector vCrumbTarget{};
	Vector vMoveTarget{};
	Vector vLookTarget{};
	Vector vMoveDir{};
	bool bDropCrumb = false;
	bool bJumpCrumb = false;
	size_t nConsumed = 0;
	int iLoopLimit = 32;

	constexpr size_t kSkipAheadScan = 6;
	if (m_pLocalArea && pLocal->OnSolid() && m_tLastCrumb.m_bRequiresJump && m_tLastCrumb.m_pNavArea == m_pLocalArea
		&& !m_vCrumbs.empty() && m_vCrumbs.front().m_pNavArea != m_pLocalArea && !m_vCrumbs.front().IsTransition())
	{
		m_vCrumbs.push_front(m_tLastCrumb);
		m_tLastCrumb = {};
	}
	else if (m_pLocalArea && pLocal->OnSolid())
	{
		for (size_t i = std::min(m_vCrumbs.size(), kSkipAheadScan); i-- > 1;)
		{
			if (m_vCrumbs[i].m_pNavArea == m_pLocalArea && m_vCrumbs[i - 1].m_pNavArea != m_pLocalArea
				&& std::fabs(vLocalOrigin.z - m_vCrumbs[i].m_vPos.z) <= PLAYER_STEP_HEIGHT * 2.5f)
			{
				bool bSafeSkip = true;
				for (size_t k = 0; k < i; ++k)
				{
					if (m_vCrumbs[k].IsTransition()
						&& std::fabs(vLocalOrigin.z - m_vCrumbs[k].m_vPos.z) <= PLAYER_STEP_HEIGHT)
					{
						bSafeSkip = false;
						break;
					}
				}
				if (!bSafeSkip || !HasDirectRoute(pLocal, vLocalOrigin, m_vCrumbs[i].m_vPos))
					continue;
				m_tLastCrumb = m_vCrumbs[i - 1];
				nConsumed = i;
				break;
			}
		}
	}

	while (iLoopLimit-- > 0)
	{
		const size_t uRemaining = m_vCrumbs.size() - nConsumed;
		if (uRemaining == 0) break;

		auto& tActive = m_vCrumbs[nConsumed];
		const bool bCrumbChanged = m_tCurrentCrumb.m_pNavArea != tActive.m_pNavArea
			|| m_tCurrentCrumb.m_vPos.DistToSqr(tActive.m_vPos) > 1.f;
		m_tCurrentCrumb = tActive;

		bDropCrumb = tActive.m_bRequiresDrop;
		bJumpCrumb = tActive.m_bRequiresJump;
		vMoveTarget = vCrumbTarget = tActive.m_vPos;
		vLookTarget = vMoveTarget;
		if (bCrumbChanged)
			ResetStuckProgress(vLocalOrigin, vCrumbTarget);

		if (bResetHeight)
			vMoveTarget.z = vLocalOrigin.z;

		vMoveDir = tActive.m_vApproachDir; vMoveDir.z = 0.f;
		float flDirLen = vMoveDir.Length();
		if (flDirLen < 0.01f && uRemaining > 1)
		{
			vMoveDir = m_vCrumbs[nConsumed + 1].m_vPos - tActive.m_vPos;
			vMoveDir.z = 0.f;
			flDirLen = vMoveDir.Length();
		}
		if (flDirLen < 0.01f && bDropCrumb && !m_vCurrentPathDir.IsZero())
		{
			vMoveDir = m_vCurrentPathDir; vMoveDir.z = 0.f;
			flDirLen = vMoveDir.Length();
		}
		if (flDirLen < 0.01f)
		{
			vMoveDir = tActive.m_vPos - vLocalOrigin; vMoveDir.z = 0.f;
			flDirLen = vMoveDir.Length();
		}

		if (flDirLen > 0.01f)
			vMoveDir /= flDirLen;
		else
		{
			vMoveDir = {};
		}
		m_vCurrentPathDir = vMoveDir;

		if (bJumpCrumb)
		{
			const bool bReachedLanding = uRemaining > 1 && m_pLocalArea
				&& m_vCrumbs[nConsumed + 1].m_pNavArea == m_pLocalArea
				&& vLocalOrigin.z >= m_pLocalArea->GetNearestPoint(Vector2D(vLocalOrigin.x, vLocalOrigin.y)).z - PLAYER_STEP_HEIGHT;
			if (!pLocal->OnSolid() || bReachedLanding)
			{
				m_tLastCrumb = tActive;
				m_iJumpStartTick = 0;
				nConsumed++;
				continue;
			}
		}

		if (!bDropCrumb && !bJumpCrumb && vLocalOrigin.DistToSqr(tActive.m_vPos) < kReachRadius * kReachRadius
			&& (uRemaining == 1 || m_vCrumbs[nConsumed + 1].IsTransition() || vLocalOrigin.DistTo2D(tActive.m_vPos) <= kArrivedRadius
				|| CornerRoute::HasPassed(vLocalOrigin, tActive.m_vPos, tActive.m_vApproachDir)
				|| !IsWalkBlocked(pLocal, vLocalOrigin, m_vCrumbs[nConsumed + 1].m_vPos, pLocal->IsDucking() || m_vCrumbs[nConsumed + 1].m_bRequiresCrouch)))
		{
			m_tLastCrumb = tActive;
			nConsumed++;
			continue;
		}

		if (!bDropCrumb && !bJumpCrumb && uRemaining > 1 && pLocal->OnSolid() && nShortcuts < kMaxShortcutsPerTick)
		{
			const Crumb_t& tNext = m_vCrumbs[nConsumed + 1];
			if (!tNext.IsTransition() && !tNext.m_bRequiresCrouch
				&& tNext.m_vPos.z <= vLocalOrigin.z + PLAYER_STEP_HEIGHT
				&& vLocalOrigin.DistToSqr(tNext.m_vPos) <= kMaxShortcutLength * kMaxShortcutLength
				&& (m_vLastShortcutCheck.IsZero() || vLocalOrigin.DistTo2DSqr(m_vLastShortcutCheck) >= 16.f * 16.f))
			{
				if (HasDirectRoute(pLocal, vLocalOrigin, tNext.m_vPos))
				{
					m_vLastShortcutCheck = {};
					m_tLastCrumb = tActive;
					nConsumed++;
					nShortcuts++;
					m_tStats.m_iShortcuts++;
					continue;
				}
				m_vLastShortcutCheck = vLocalOrigin;
			}
		}

		if (bDropCrumb)
		{
			bool bReachedDrop = false;
			if (IsCompactDropCrumb(tActive) && !tActive.m_vLanding.IsZero())
			{
				const bool bInTarget = m_pMap && m_pMap->IsAreaValid(tActive.m_pTargetArea)
					&& (m_pLocalArea == tActive.m_pTargetArea || tActive.m_pTargetArea->IsOverlapping(vLocalOrigin, HALF_PLAYER_WIDTH));
				const bool bNearLanding = vLocalOrigin.DistTo2D(tActive.m_vLanding) <= kReachRadius || bInTarget;
				bReachedDrop = (vLocalOrigin.z <= tActive.m_vLanding.z + PLAYER_STEP_HEIGHT * 2.f && bNearLanding)
					|| (pLocal->OnSolid() && vLocalOrigin.z < tActive.m_vPos.z - PLAYER_JUMP_HEIGHT);
			}
			else
			{
				const bool bFallen = vLocalOrigin.z <= tActive.m_vPos.z - PLAYER_STEP_HEIGHT;
				const bool bLandedBelow = !tActive.m_vLanding.IsZero() && m_pLocalArea && tActive.m_pNavArea
					&& m_pLocalArea != tActive.m_pNavArea
					&& vLocalOrigin.z <= tActive.m_vLanding.z + 24.f
					&& (pLocal->OnSolid() || vLocalOrigin.z < tActive.m_pNavArea->m_flMinZ - 8.f);
				bReachedDrop = bFallen || bLandedBelow;
			}
			if (bReachedDrop)
			{
				m_tLastCrumb = tActive;
				nConsumed++;
				continue;
			}
		}

		if (bJumpCrumb && vLocalOrigin.DistTo2D(tActive.m_vPos) <= kJumpReachRadius
			&& !tActive.m_vLanding.IsZero())
		{
			Vector vToLanding = tActive.m_vLanding - vLocalOrigin;
			vToLanding.z = 0.f;
			if (vToLanding.LengthSqr() > 1.f)
			{
				m_vCurrentPathDir = vToLanding.Normalized();
				vMoveTarget = { tActive.m_vLanding.x, tActive.m_vLanding.y, vLocalOrigin.z };
				vLookTarget = vMoveTarget;
			}
		}

		break;
	}

	if (nConsumed)
	{
		for (size_t i = 0; i < nConsumed; ++i)
			m_vCrumbs.pop_front();

		if (m_vCrumbs.empty())
		{
			ClearStuckDestination();
			UpdateLandingCrouch(pLocal, pCmd);
			DoLookAtPath(pLocal, pCmd, {}, false);
			return;
		}
	}

	StuckPhase ePhase = StuckPhase::Idle;
	if (bPayloadEscortPace)
	{
		ResetStuckProgress(vLocalOrigin, vCrumbTarget);
	}
	else
	{
		ePhase = TickStuckSample(vLocalOrigin, vCrumbTarget);
	}
	m_bUnstucking = ePhase != StuckPhase::Idle;

	const Crumb_t* pNextCrumb = m_vCrumbs.size() > 1 ? &m_vCrumbs[1] : nullptr;
	const bool bNextIsDrop = pNextCrumb && pNextCrumb->m_bRequiresDrop;
	bool bJumpIssued = false;
	if (ePhase == StuckPhase::Jump && !bDropCrumb && !bNextIsDrop && NavRuntime::CanIssueNavJump(pWeapon, pCmd))
	{
		m_iStuckJumps++;
		m_tLastProgressTimer.Update();
		m_tStuckSampleTimer.Update();
		m_flLastDistToCrumb = (vCrumbTarget - vLocalOrigin).Length();
		if (pLocal->OnSolid())
		{
			PressJump(pLocal, pCmd);
			bJumpIssued = true;
		}
	}

	if (ePhase == StuckPhase::Fail && ShouldWaitForDoor(pLocal, vCrumbTarget))
	{
		m_tLastProgressTimer.Update();
		m_bUnstucking = false;
		ePhase = StuckPhase::Idle;
	}

	if (ePhase == StuckPhase::Fail)
	{
		AbandonPath(bDropCrumb ? "Stuck on drop" : "Stuck (no progress)", true);
		return;
	}

	const int iNow = I::GlobalVars->tickcount;
	if (m_iNavJumpTick && pLocal->OnSolid()
		&& (iNow < m_iNavJumpTick || iNow - m_iNavJumpTick > TIME_TO_TICKS(0.1f)))
		m_iNavJumpTick = 0;

	const bool bCrouchArea = m_tCurrentCrumb.m_bRequiresCrouch
		|| (m_pLocalArea && (m_pLocalArea->m_iAttributeFlags & NAV_MESH_CROUCH));
	const bool bJumpDuck = m_iNavJumpTick && !pLocal->OnSolid();
	if (bCrouchArea || bJumpDuck)
	{
		pCmd->buttons |= IN_DUCK;
		m_bHoldingCrouch = true;
	}
	else if (m_bHoldingCrouch && !m_bUnstucking)
	{
		pCmd->buttons &= ~IN_DUCK;
		m_bHoldingCrouch = false;
	}

	constexpr float kJumpPrepareRadius = 96.f;
	if (m_tCurrentCrumb.m_bRequiresJump && pLocal->OnSolid() && !bCrouchArea
		&& vLocalOrigin.DistTo2D(m_tCurrentCrumb.m_vPos) <= kJumpPrepareRadius)
	{
		pCmd->buttons &= ~IN_DUCK;
		m_bUnstucking = true;
	}

	if (m_tCurrentCrumb.m_bRequiresJump && pLocal->OnSolid()
		&& NavRuntime::CanIssueNavJump(pWeapon, pCmd) && NavRuntime::CanUseNavJump(pLocal, pWeapon)
		&& vLocalOrigin.DistTo2D(m_tCurrentCrumb.m_vPos) <= kJumpReachRadius)
	{
		if (!m_iJumpStartTick)
			m_iJumpStartTick = iNow;
		else if (iNow - m_iJumpStartTick > TIME_TO_TICKS(0.35f))
		{
			AbandonPath("Jump failed", true);
			return;
		}

		PressJump(pLocal, pCmd);
		bJumpIssued = true;
		m_bUnstucking = true;
	}
	else if (!m_tCurrentCrumb.m_bRequiresJump)
		m_iJumpStartTick = 0;

	if (bJumpIssued)
	{
		m_iNavJumpTick = iNow;
		if (!(bCrouchArea && pLocal->IsDucking()))
			pCmd->buttons &= ~IN_DUCK;
	}

	bool bCustomMove = false;
	Vector vCustomMoveDir{};
	float flCustomMoveSpeed = 450.f;
	float flMoveSpeedCap = 450.f;
	if (bDropCrumb)
	{
		if (IsCompactDropCrumb(m_tCurrentCrumb))
		{
			const Vector vHole = !m_tCurrentCrumb.m_vLanding.IsZero() ? m_tCurrentCrumb.m_vLanding : m_tCurrentCrumb.m_vPos;
			const float flDistHole = vLocalOrigin.DistTo2D(vHole);
			const Vector vNetVel = pLocal->m_vecVelocity();
			const Vector vVel2D = std::isfinite(vNetVel.x) && std::isfinite(vNetVel.y)
				? Vector(vNetVel.x, vNetVel.y, 0.f) : Vector{};
			const float flSpeed2D = vVel2D.Length2D();
			vMoveTarget = { vHole.x, vHole.y, vLocalOrigin.z };
			vLookTarget = vHole;
			if (pLocal->OnSolid() && vLocalOrigin.z > vHole.z + PLAYER_STEP_HEIGHT)
			{
				Vector vToHole = vMoveDir;
				if (flDistHole > 4.f)
				{
					vToHole = vHole - vLocalOrigin;
					if (vToHole.Normalize2D() <= 0.001f)
						vToHole = vMoveDir;
				}
				if (flDistHole < 80.f)
				{
					const float flDesiredSpeed = std::clamp(flDistHole * 3.f, 80.f, 240.f);
					if (flSpeed2D > flDesiredSpeed + 40.f)
					{
						const Vector vSteer = vToHole * flDesiredSpeed - vVel2D;
						const float flSteerLen = vSteer.Length2D();
						if (flSteerLen > 1.f)
						{
							bCustomMove = true;
							vCustomMoveDir = vSteer / flSteerLen;
							flCustomMoveSpeed = std::clamp(flSteerLen * 2.f, 120.f, 450.f);
						}
					}
					else
					{
						bCustomMove = true;
						vCustomMoveDir = vToHole;
						flCustomMoveSpeed = std::clamp(flDistHole * 4.5f, 110.f, 360.f);
					}
				}
			}
			else if (!pLocal->OnSolid())
			{
				if (flDistHole <= 12.f && flSpeed2D > 20.f)
				{
					bCustomMove = true;
					vCustomMoveDir = vVel2D * (-1.f / flSpeed2D);
					flCustomMoveSpeed = std::clamp(flSpeed2D * 2.f, 80.f, 300.f);
				}
				else
					flMoveSpeedCap = std::clamp(flDistHole * 5.f, 60.f, 260.f);
			}
		}
		else
		{
			float flPush = 64.f;
			if (!m_tCurrentCrumb.m_vLanding.IsZero())
			{
				const float flLandingDist = (m_tCurrentCrumb.m_vLanding - vLocalOrigin).Length2D();
				flPush = std::clamp(flLandingDist + 16.f, 32.f, 64.f);
			}
			vMoveTarget = vLocalOrigin + vMoveDir * flPush;
			vMoveTarget.z = vLocalOrigin.z;
		}
	}
	else if (!bJumpCrumb && pLocal->OnSolid() && pNextCrumb && IsCompactDropCrumb(*pNextCrumb))
	{
		const float flDistApproach = vLocalOrigin.DistTo2D(m_tCurrentCrumb.m_vPos);
		if (flDistApproach < 80.f)
			flMoveSpeedCap = std::clamp(180.f + flDistApproach * 2.f, 180.f, 340.f);
	}

	const bool bNextSpecial = pNextCrumb
		&& (pNextCrumb->IsTransition() || pNextCrumb->m_bRequiresCrouch);
	const bool bSpecialFollow = bDropCrumb || bJumpCrumb || bCrouchArea || bNextSpecial;
	if (!bSpecialFollow && !m_bUnstucking && !bPayloadEscortPace && !bResetHeight)
		ApplyFollowVariation(pLocal, m_tCurrentCrumb, pNextCrumb, vLocalOrigin, vMoveTarget);

	DoLookAtPath(pLocal, pCmd, vLookTarget, true);
	if (bCustomMove)
		SDK::WalkTo(pCmd, pLocal, vLocalOrigin, vLocalOrigin + vCustomMoveDir * 100.f, std::clamp(flCustomMoveSpeed, 0.f, 450.f) / 450.f);
	else
		SDK::WalkTo(pCmd, pLocal, vLocalOrigin, vMoveTarget, std::clamp(flMoveSpeedCap, 0.f, 450.f) / 450.f);
}
