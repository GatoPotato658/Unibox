#include "WorldTracker.h"
#include "Objectives.h"
#include <algorithm>
#include <cmath>

static bool IsValidTeam(int iTeam)
{
	return iTeam == TF_TEAM_RED || iTeam == TF_TEAM_BLUE;
}

static Vec3 GetSafeEntityPos(CBaseEntity* pEntity)
{
	if (!pEntity)
		return {};

	Vec3 vPos = pEntity->GetCenter();
	if (!vPos.IsZero())
		return vPos;

	vPos = pEntity->GetAbsOrigin();
	return vPos.IsZero() ? pEntity->m_vecOrigin() : vPos;
}

void CWorldTracker::OnLevelInit()
{
	OnLevelShutdown();
	SyncStaticMapData();
}

void CWorldTracker::OnLevelShutdown()
{
	m_aPlayers = {};
	m_vBuildings.clear();
	m_vSupplies.clear();
	m_vResupplies.clear();
	m_vCaptureZones.clear();
	m_vPayloads.clear();
	m_vFlags.clear();
	m_aControlPoints = {};
	m_iNumControlPoints = 0;
	m_aEscortEvents = {};
	m_uSyncedMapRevision = 0;
	m_iLastUpdateTick = -1;
}

void CWorldTracker::OnRoundStart()
{
	for (auto& tPlayer : m_aPlayers)
	{
		tPlayer.m_eSource = TrackSourceEnum::Invalid;
		tPlayer.m_vOrigin = {};
		tPlayer.m_vVelocity = {};
		tPlayer.m_flLastUpdate = 0.f;
		tPlayer.m_flLastLiveTime = 0.f;
	}
	m_vBuildings.clear();
	m_vPayloads.clear();
	m_aEscortEvents = {};
	for (auto& tSupply : m_vSupplies)
	{
		tSupply.m_flRespawnEndTime = 0.f;
		tSupply.m_bWasLiveVisible = false;
	}
}

void CWorldTracker::SyncStaticMapData()
{
	if (m_uSyncedMapRevision == G::MapStorageRevision && !m_vSupplies.empty())
		return;

	m_uSyncedMapRevision = G::MapStorageRevision;
	m_vSupplies.clear();
	m_vResupplies.clear();
	m_vCaptureZones.clear();

	m_vSupplies.reserve(G::SupplySpawnStorage.size() + 16);
	for (const auto& tSpawn : G::SupplySpawnStorage)
	{
		TrackedSupply_t tSupply = {};
		tSupply.m_vOrigin = tSpawn.m_vOrigin;
		tSupply.m_bHealth = tSpawn.m_bHealth;
		tSupply.m_iSize = tSpawn.m_iSize;
		tSupply.m_eSource = TrackSourceEnum::StaticMap;
		tSupply.m_bStaticMap = true;
		m_vSupplies.push_back(tSupply);
	}

	for (const auto& tTrigger : G::TriggerStorage)
	{
		if (tTrigger.m_eType == TriggerTypeEnum::Regenerate)
		{
			TrackedResupply_t tResupply = {};
			tResupply.m_vOrigin = tTrigger.m_vOrigin;
			tResupply.m_vMins = tTrigger.m_vMins;
			tResupply.m_vMaxs = tTrigger.m_vMaxs;
			tResupply.m_vCenter = (tTrigger.m_vMins + tTrigger.m_vMaxs) * 0.5f;
			tResupply.m_iTeam = tTrigger.m_iTeam;
			m_vResupplies.push_back(tResupply);
		}
		else if (tTrigger.m_eType == TriggerTypeEnum::CaptureArea)
		{
			TrackedCaptureZone_t tZone = {};
			tZone.m_vMins = tTrigger.m_vMins;
			tZone.m_vMaxs = tTrigger.m_vMaxs;
			tZone.m_vCenter = (tTrigger.m_vMins + tTrigger.m_vMaxs) * 0.5f;
			tZone.m_iTeam = tTrigger.m_iTeam;
			tZone.m_bFromMap = true;
			m_vCaptureZones.push_back(tZone);
		}
	}
}

void CWorldTracker::OnNetUpdateEnd()
{
	if (!I::EngineClient || !I::EngineClient->IsInGame() || !I::GlobalVars || !I::ClientEntityList)
		return;

	if (m_iLastUpdateTick == I::GlobalVars->tickcount)
		return;
	m_iLastUpdateTick = I::GlobalVars->tickcount;

	if (m_uSyncedMapRevision != G::MapStorageRevision)
		SyncStaticMapData();

	const float flCurTime = I::GlobalVars->curtime;
	UpdatePlayers(flCurTime);
	UpdateBuildings(flCurTime);
	UpdateSupplies(flCurTime);
	UpdatePayloads(flCurTime);
	UpdateFlags(flCurTime);
	UpdateControlPoints(flCurTime);
}

void CWorldTracker::UpdatePlayers(float flCurTime)
{
	auto pRes = H::Entities.GetResource();
	const int iMaxClients = std::min(I::EngineClient->GetMaxClients(), MAX_PLAYERS);

	for (int n = 1; n <= iMaxClients; ++n)
	{
		auto& tRec = m_aPlayers[n];
		tRec.m_iEntIndex = n;

		if (pRes)
		{
			const bool bValid = pRes->m_bValid(n) && pRes->m_bConnected(n);
			tRec.m_bConnected = bValid;
			if (!bValid)
			{
				tRec = {};
				tRec.m_iEntIndex = n;
				continue;
			}

			tRec.m_bAlive = pRes->m_bAlive(n);
			tRec.m_iTeam = pRes->m_iTeam(n);
			tRec.m_iClass = pRes->m_iPlayerClass(n);
			tRec.m_iHealth = pRes->m_iHealth(n);
			tRec.m_iMaxHealth = pRes->m_iMaxHealth(n);

			if (!tRec.m_bAlive)
			{
				tRec.m_eSource = TrackSourceEnum::Invalid;
				tRec.m_vVelocity = {};
				tRec.m_bDormant = true;
				continue;
			}
		}

		auto pClientEnt = I::ClientEntityList->GetClientEntity(n);
		auto pEnt = pClientEnt ? pClientEnt->As<CBaseEntity>() : nullptr;
		if (!pEnt || pEnt->GetClassID() != ETFClassID::CTFPlayer)
		{
			tRec.m_hEntity.Term();
			tRec.m_eSource = TrackSourceEnum::Invalid;
			tRec.m_bDormant = true;
			continue;
		}

		const CBaseHandle hEnt = pEnt->GetRefEHandle();
		if (tRec.m_hEntity.IsValid() && tRec.m_hEntity != hEnt)
		{
			tRec.m_eSource = TrackSourceEnum::Invalid;
			tRec.m_vOrigin = {};
			tRec.m_vVelocity = {};
			tRec.m_flLastUpdate = 0.f;
			tRec.m_flLastLiveTime = 0.f;
		}
		tRec.m_hEntity = hEnt;

		auto pPlayer = pEnt->As<CTFPlayer>();
		const bool bDormant = pPlayer->IsDormant();
		tRec.m_bDormant = bDormant;

		if (!bDormant)
		{
			const bool bAlive = pPlayer->IsAlive();
			tRec.m_bConnected = true;
			tRec.m_bAlive = bAlive;
			tRec.m_iTeam = pPlayer->m_iTeamNum();
			tRec.m_iClass = pPlayer->m_iClass();
			tRec.m_iHealth = pPlayer->m_iHealth();
			tRec.m_iMaxHealth = pPlayer->GetMaxHealth();
			if (bAlive)
			{
				const Vec3 vOrigin = pPlayer->GetAbsOrigin();
				if (!vOrigin.IsZero())
				{
					tRec.m_vOrigin = vOrigin;
					tRec.m_vVelocity = pPlayer->m_vecVelocity();
					tRec.m_flLastUpdate = flCurTime;
					tRec.m_flLastLiveTime = flCurTime;
					tRec.m_eSource = TrackSourceEnum::Live;
				}
			}
			else
			{
				tRec.m_eSource = TrackSourceEnum::Invalid;
				tRec.m_vVelocity = {};
			}
		}
		else
		{
			if (!pRes)
			{
				tRec.m_bAlive = pPlayer->IsAlive();
				if (!tRec.m_bAlive)
				{
					tRec.m_eSource = TrackSourceEnum::Invalid;
					continue;
				}
			}
			if (tRec.m_eSource == TrackSourceEnum::Live)
				tRec.m_eSource = TrackSourceEnum::DormantCached;
		}
	}
}

void CWorldTracker::UpdateBuildings(float flCurTime)
{
	for (auto& tBld : m_vBuildings)
		tBld.m_bDormant = true;

	for (auto pEntity : H::Entities.GetGroup(EntityEnum::BuildingAll))
	{
		if (!pEntity || !pEntity->IsBuilding())
			continue;

		const CBaseHandle hEnt = pEntity->GetRefEHandle();
		const int iIdx = pEntity->entindex();
		const bool bDormant = pEntity->IsDormant();

		TrackedBuilding_t* pRec = nullptr;
		for (auto& tBld : m_vBuildings)
		{
			if (tBld.m_hEntity == hEnt)
			{
				pRec = &tBld;
				break;
			}
		}

		if (!pRec)
		{
			if (bDormant)
				continue;
			m_vBuildings.emplace_back();
			pRec = &m_vBuildings.back();
			pRec->m_hEntity = hEnt;
		}

		pRec->m_iEntIndex = iIdx;
		pRec->m_eClassID = pEntity->GetClassID();
		pRec->m_bDormant = bDormant;

		auto pObj = pEntity->As<CBaseObject>();
		if (!bDormant)
		{
			const Vec3 vOrigin = pObj->GetAbsOrigin();
			if (!vOrigin.IsZero())
			{
				pRec->m_vOrigin = vOrigin;
				pRec->m_flLastUpdate = flCurTime;
				pRec->m_eSource = TrackSourceEnum::Live;
			}
			pRec->m_iTeam = pObj->m_iTeamNum();
			pRec->m_iHealth = pObj->m_iHealth();
			pRec->m_iLevel = std::clamp(pObj->m_iUpgradeLevel(), 1, 3);
			pRec->m_iMetal = pObj->IsDispenser() ? pObj->As<CObjectDispenser>()->m_iAmmoMetal() : 0;
			pRec->m_bDisabled = pObj->IsDisabled();
			pRec->m_bSapped = pObj->m_bHasSapper();
			pRec->m_bCarried = pObj->m_bCarried();
			pRec->m_bBuilding = pObj->m_bBuilding();
			pRec->m_bPlacing = pObj->m_bPlacing();
			auto pBuilder = pObj->m_hBuilder().Get();
			pRec->m_iBuilderIdx = pBuilder ? pBuilder->entindex() : 0;
		}
		else if (pRec->m_eSource == TrackSourceEnum::Live)
		{
			pRec->m_eSource = TrackSourceEnum::DormantCached;
		}
	}

	m_vBuildings.erase(std::remove_if(m_vBuildings.begin(), m_vBuildings.end(), [&](const TrackedBuilding_t& tBld)
	{
		if (!tBld.m_hEntity.IsValid())
			return true;
		auto pEnt = I::ClientEntityList->GetClientEntityFromHandle(tBld.m_hEntity);
		if (!pEnt)
			return true;
		if (tBld.m_bDormant && tBld.GetAge(flCurTime) > 20.f)
			return true;
		return tBld.m_iHealth <= 0;
	}), m_vBuildings.end());
}

void CWorldTracker::UpdateSupplies(float flCurTime)
{
	constexpr float kMatchDistSqr = 48.f * 48.f;
	constexpr float kNearPvsDistSqr = 1200.f * 1200.f;
	constexpr float kPickupRespawnSec = 10.f;

	auto pLocal = H::Entities.GetLocal();
	const Vec3 vLocalOrigin = pLocal ? pLocal->GetAbsOrigin() : Vec3{};

	for (auto& tSupply : m_vSupplies)
	{
		if (tSupply.m_eSource == TrackSourceEnum::Live)
			tSupply.m_eSource = tSupply.m_bStaticMap ? TrackSourceEnum::StaticMap : TrackSourceEnum::Invalid;
	}

	auto fMarkGroup = [&](uint8_t uGroup, bool bHealth)
	{
		for (auto pEntity : H::Entities.GetGroup(uGroup))
		{
			if (!pEntity || pEntity->IsDormant())
				continue;

			const bool bNoDraw = (pEntity->m_fEffects() & EF_NODRAW) != 0;
			const Vec3 vOrigin = pEntity->GetAbsOrigin();
			if (vOrigin.IsZero())
				continue;

			TrackedSupply_t* pMatched = nullptr;
			for (auto& tSupply : m_vSupplies)
			{
				if (tSupply.m_bHealth == bHealth && tSupply.m_vOrigin.DistToSqr(vOrigin) <= kMatchDistSqr)
				{
					pMatched = &tSupply;
					break;
				}
			}

			if (pMatched)
			{
				if (bNoDraw)
				{
					if (pMatched->m_bWasLiveVisible || pMatched->m_flRespawnEndTime < flCurTime)
						pMatched->m_flRespawnEndTime = flCurTime + kPickupRespawnSec;
					pMatched->m_bWasLiveVisible = false;
				}
				else
				{
					pMatched->m_eSource = TrackSourceEnum::Live;
					pMatched->m_flLastSeen = flCurTime;
					pMatched->m_flRespawnEndTime = 0.f;
					pMatched->m_bWasLiveVisible = true;
				}
			}
			else if (!bNoDraw)
			{
				TrackedSupply_t tDyn = {};
				tDyn.m_vOrigin = vOrigin;
				tDyn.m_bHealth = bHealth;
				tDyn.m_iSize = 1;
				tDyn.m_eSource = TrackSourceEnum::Live;
				tDyn.m_flLastSeen = flCurTime;
				tDyn.m_bWasLiveVisible = true;
				tDyn.m_bStaticMap = false;
				m_vSupplies.push_back(tDyn);
			}
		}
	};

	fMarkGroup(EntityEnum::PickupHealth, true);
	fMarkGroup(EntityEnum::PickupAmmo, false);

	for (auto& tSupply : m_vSupplies)
	{
		if (tSupply.m_bStaticMap && tSupply.m_bWasLiveVisible && tSupply.m_eSource != TrackSourceEnum::Live)
		{
			if (pLocal && tSupply.m_vOrigin.DistToSqr(vLocalOrigin) <= kNearPvsDistSqr)
				tSupply.m_flRespawnEndTime = flCurTime + kPickupRespawnSec;
			tSupply.m_bWasLiveVisible = false;
		}
	}

	m_vSupplies.erase(std::remove_if(m_vSupplies.begin(), m_vSupplies.end(), [](const TrackedSupply_t& tSupply)
	{
		return !tSupply.m_bStaticMap && tSupply.m_eSource == TrackSourceEnum::Invalid;
	}), m_vSupplies.end());
}

int CWorldTracker::MatchPayloadPath(int iTeam, const Vec3* pLiveOrigin, float flProgress) const
{
	int iBestIdx = -1;
	float flBestScore = FLT_MAX;

	auto pObjRes = H::Entities.GetObjectiveResource();
	const bool bMiniRounds = pObjRes && pObjRes->m_bPlayingMiniRounds();
	const int iNumCP = pObjRes ? std::clamp(pObjRes->m_iNumControlPoints(), 0, MAX_CONTROL_POINTS) : 0;

	for (size_t i = 0; i < G::PayloadPathStorage.size(); ++i)
	{
		const auto& tPath = G::PayloadPathStorage[i];
		if (IsValidTeam(iTeam) && IsValidTeam(tPath.m_iTeam) && tPath.m_iTeam != iTeam)
			continue;

		if (pLiveOrigin && !pLiveOrigin->IsZero())
		{
			const Vec3 vEval = tPath.EvalProgress(flProgress);
			const float flDistSqr = vEval.DistToSqr(*pLiveOrigin);
			if (flDistSqr < flBestScore)
			{
				flBestScore = flDistSqr;
				iBestIdx = static_cast<int>(i);
			}
			continue;
		}

		if (bMiniRounds && iNumCP > 0 && !tPath.m_vPoints.empty())
		{
			float flMinCpDistSqr = FLT_MAX;
			for (int cp = 0; cp < iNumCP; ++cp)
			{
				if (!pObjRes->m_bInMiniRound(cp))
					continue;
				const Vec3 vCpPos = pObjRes->m_vCPPositions(cp);
				for (const auto& vPt : tPath.m_vPoints)
					flMinCpDistSqr = std::min(flMinCpDistSqr, vPt.DistToSqr(vCpPos));
			}
			if (flMinCpDistSqr < flBestScore)
			{
				flBestScore = flMinCpDistSqr;
				iBestIdx = static_cast<int>(i);
			}
			continue;
		}

		if (iBestIdx == -1 || (!tPath.m_bStartDisabled && G::PayloadPathStorage[iBestIdx].m_bStartDisabled))
			iBestIdx = static_cast<int>(i);
	}
	return iBestIdx;
}

void CWorldTracker::UpdatePayloads(float flCurTime)
{
	struct LiveCart_t
	{
		CBaseHandle m_hEnt = {};
		int m_iTeam = TEAM_UNASSIGNED;
		Vec3 m_vOrigin = {};
		bool m_bDormant = true;
	};

	std::vector<LiveCart_t> vCarts;
	std::vector<CTeamTrainWatcher*> vWatchers;

	for (auto pEntity : H::Entities.GetGroup(EntityEnum::WorldObjective))
	{
		if (!pEntity)
			continue;

		const auto eClass = pEntity->GetClassID();
		if (eClass == ETFClassID::CTeamTrainWatcher)
		{
			vWatchers.push_back(pEntity->As<CTeamTrainWatcher>());
		}
		else if (eClass == ETFClassID::CObjectCartDispenser || eClass == ETFClassID::CFuncTrackTrain)
		{
			LiveCart_t tCart = {};
			tCart.m_hEnt = pEntity->GetRefEHandle();
			tCart.m_iTeam = pEntity->m_iTeamNum();
			tCart.m_bDormant = pEntity->IsDormant();
			tCart.m_vOrigin = GetSafeEntityPos(pEntity);
			vCarts.push_back(tCart);
		}
	}

	if (!vWatchers.empty())
	{
		std::vector<TrackedPayload_t> vPrev = m_vPayloads;
		m_vPayloads.clear();

		for (auto pWatcher : vWatchers)
		{
			if (!pWatcher || pWatcher->IsDormant())
				continue;

			const CBaseHandle hWatcher = pWatcher->GetRefEHandle();
			const int iTeam = pWatcher->m_iTeamNum();
			const float flProgress = std::clamp(pWatcher->m_flTotalProgress(), 0.f, 1.f);

			TrackedPayload_t tRec = {};
			for (const auto& tOld : vPrev)
			{
				if (tOld.m_hWatcher == hWatcher)
				{
					tRec = tOld;
					break;
				}
			}

			tRec.m_hWatcher = hWatcher;
			tRec.m_iTeam = iTeam;
			tRec.m_flProgress = flProgress;
			tRec.m_iSpeedLevel = pWatcher->m_iTrainSpeedLevel();
			tRec.m_iNumCappers = pWatcher->m_nNumCappers();
			tRec.m_flRecedeTime = pWatcher->m_flRecedeTime();
			tRec.m_bBlocked = tRec.m_iSpeedLevel == 0 && tRec.m_iNumCappers > 0;

			Vec3 vLiveOrigin = {};
			CBaseHandle hLiveCart = {};
			for (const auto& tCart : vCarts)
			{
				if (tCart.m_bDormant || tCart.m_vOrigin.IsZero())
					continue;
				if (IsValidTeam(iTeam) && IsValidTeam(tCart.m_iTeam) && tCart.m_iTeam != iTeam)
					continue;
				vLiveOrigin = tCart.m_vOrigin;
				hLiveCart = tCart.m_hEnt;
				break;
			}

			if (vLiveOrigin.IsZero())
			{
				if (auto pGlow = pWatcher->m_hGlowEnt().Get())
				{
					auto pGlowEnt = pGlow->As<CBaseEntity>();
					if (pGlowEnt && !pGlowEnt->IsDormant())
					{
						const Vec3 vGlowPos = GetSafeEntityPos(pGlowEnt);
						if (!vGlowPos.IsZero())
						{
							vLiveOrigin = vGlowPos;
							hLiveCart = pGlowEnt->GetRefEHandle();
						}
					}
				}
			}

			const int iMatchedPath = MatchPayloadPath(iTeam, vLiveOrigin.IsZero() ? nullptr : &vLiveOrigin, flProgress);
			if (iMatchedPath >= 0)
				tRec.m_iPathIndex = iMatchedPath;

			if (!vLiveOrigin.IsZero())
			{
				tRec.m_hCart = hLiveCart;
				tRec.m_vOrigin = vLiveOrigin;
				tRec.m_eSource = TrackSourceEnum::Live;
				tRec.m_flLastUpdate = flCurTime;
			}
			else if (tRec.m_iPathIndex >= 0 && tRec.m_iPathIndex < static_cast<int>(G::PayloadPathStorage.size()))
			{
				const Vec3 vSplinePos = G::PayloadPathStorage[tRec.m_iPathIndex].EvalProgress(flProgress);
				if (!vSplinePos.IsZero())
				{
					tRec.m_vOrigin = vSplinePos;
					tRec.m_eSource = TrackSourceEnum::GlobalDerived;
					tRec.m_flLastUpdate = flCurTime;
				}
			}
			else if (!tRec.m_vOrigin.IsZero())
			{
				tRec.m_eSource = TrackSourceEnum::DormantCached;
			}

			if (tRec.IsValid())
				m_vPayloads.push_back(tRec);
		}
		return;
	}

	for (const auto& tCart : vCarts)
	{
		TrackedPayload_t* pRec = nullptr;
		for (auto& tExisting : m_vPayloads)
		{
			if (tExisting.m_hCart == tCart.m_hEnt)
			{
				pRec = &tExisting;
				break;
			}
		}

		if (!pRec && !tCart.m_bDormant && !tCart.m_vOrigin.IsZero())
		{
			m_vPayloads.emplace_back();
			pRec = &m_vPayloads.back();
			pRec->m_hCart = tCart.m_hEnt;
		}
		if (!pRec)
			continue;

		pRec->m_iTeam = tCart.m_iTeam;
		if (!tCart.m_bDormant && !tCart.m_vOrigin.IsZero())
		{
			pRec->m_vOrigin = tCart.m_vOrigin;
			pRec->m_eSource = TrackSourceEnum::Live;
			pRec->m_flLastUpdate = flCurTime;
		}
		else if (pRec->m_eSource == TrackSourceEnum::Live)
		{
			pRec->m_eSource = TrackSourceEnum::DormantCached;
		}
	}
}

bool CWorldTracker::FindCaptureZoneCenter(int iTeam, Vec3& vOut) const
{
	for (const auto& tZone : m_vCaptureZones)
	{
		if (tZone.m_iTeam == iTeam && !tZone.m_vCenter.IsZero())
		{
			vOut = tZone.m_vCenter;
			return true;
		}
	}
	return false;
}

void CWorldTracker::UpdateFlags(float flCurTime)
{
	std::vector<TrackedFlag_t> vPrev = m_vFlags;
	m_vFlags.clear();

	for (auto pEntity : H::Entities.GetGroup(EntityEnum::WorldObjective))
	{
		if (!pEntity || !pEntity->IsCaptureFlag())
			continue;

		auto pFlag = pEntity->As<CCaptureFlag>();
		const int iType = pFlag->m_nType();
		if (iType == TF_FLAGTYPE_PLAYER_DESTRUCTION || iType == TF_FLAGTYPE_ROBOT_DESTRUCTION)
			continue;

		const CBaseHandle hFlag = pFlag->GetRefEHandle();
		TrackedFlag_t tRec = {};
		for (const auto& tOld : vPrev)
		{
			if (tOld.m_hFlag == hFlag)
			{
				tRec = tOld;
				break;
			}
		}

		tRec.m_hFlag = hFlag;
		tRec.m_iEntIndex = pFlag->entindex();
		tRec.m_iTeam = pFlag->m_iTeamNum();
		tRec.m_iType = iType;
		tRec.m_iStatus = pFlag->m_nFlagStatus();
		tRec.m_flResetTime = pFlag->m_flResetTime();
		tRec.m_iPointValue = pFlag->m_nPointValue();
		tRec.m_bDisabled = pFlag->m_bDisabled() && !pFlag->m_bVisibleWhenDisabled();

		if (!tRec.m_bHasHome)
		{
			for (const auto& tHome : G::FlagHomeStorage)
			{
				if (tHome.m_iTeam == tRec.m_iTeam && !tHome.m_vOrigin.IsZero())
				{
					tRec.m_vHomeOrigin = tHome.m_vOrigin;
					tRec.m_bHasHome = true;
					break;
				}
			}
		}

		const Vec3 vFlagPos = GetSafeEntityPos(pFlag);
		if (tRec.m_iStatus == TF_FLAGINFO_HOME)
		{
			tRec.m_iCarrierIdx = -1;
			if (!vFlagPos.IsZero())
			{
				tRec.m_vOrigin = vFlagPos;
				tRec.m_vHomeOrigin = vFlagPos;
				tRec.m_bHasHome = true;
				tRec.m_eSource = pFlag->IsDormant() ? TrackSourceEnum::GlobalDerived : TrackSourceEnum::Live;
				tRec.m_flLastUpdate = flCurTime;
			}
			else if (tRec.m_bHasHome)
			{
				tRec.m_vOrigin = tRec.m_vHomeOrigin;
				tRec.m_eSource = TrackSourceEnum::StaticMap;
			}
		}
		else if (tRec.m_iStatus == TF_FLAGINFO_DROPPED)
		{
			tRec.m_iCarrierIdx = -1;
			if (!vFlagPos.IsZero())
			{
				tRec.m_vOrigin = vFlagPos;
				tRec.m_eSource = pFlag->IsDormant() ? TrackSourceEnum::GlobalDerived : TrackSourceEnum::Live;
				tRec.m_flLastUpdate = flCurTime;
			}
			else if (!tRec.m_vOrigin.IsZero())
			{
				tRec.m_eSource = TrackSourceEnum::DormantCached;
			}
		}
		else if (tRec.m_iStatus == TF_FLAGINFO_STOLEN)
		{
			int iCarrierIdx = -1;
			const CBaseHandle hOwner = pFlag->m_hOwnerEntity();
			if (hOwner.IsValid())
			{
				const int iIdx = hOwner.GetEntryIndex();
				if (iIdx >= 1 && iIdx <= MAX_PLAYERS)
					iCarrierIdx = iIdx;
			}
			tRec.m_iCarrierIdx = iCarrierIdx;

			const TrackedPlayer_t* pCarrier = iCarrierIdx > 0 ? GetPlayer(iCarrierIdx) : nullptr;
			if (pCarrier && pCarrier->m_eSource == TrackSourceEnum::Live)
			{
				tRec.m_vOrigin = pCarrier->m_vOrigin;
				tRec.m_eSource = TrackSourceEnum::Live;
				tRec.m_flLastUpdate = flCurTime;
			}
			else if (!vFlagPos.IsZero())
			{
				tRec.m_vOrigin = vFlagPos;
				tRec.m_eSource = TrackSourceEnum::GlobalDerived;
				tRec.m_flLastUpdate = flCurTime;
			}
			else if (pCarrier && pCarrier->IsValid())
			{
				Vec3 vPos = pCarrier->m_vOrigin;
				const float flAge = std::clamp(pCarrier->GetAge(flCurTime), 0.f, 3.f);
				Vec3 vCapZone = {};
				if (flAge > 0.2f && FindCaptureZoneCenter(pCarrier->m_iTeam, vCapZone))
				{
					Vec3 vDir = vCapZone - vPos;
					const float flDist = vDir.Normalize();
					const float flStep = std::min(flDist, flAge * 260.f);
					vPos += vDir * flStep;
				}
				tRec.m_vOrigin = vPos;
				tRec.m_eSource = pCarrier->m_eSource;
				tRec.m_flLastUpdate = pCarrier->m_flLastUpdate;
			}
		}

		m_vFlags.push_back(tRec);
	}
}

void CWorldTracker::UpdateControlPoints(float flCurTime)
{
	auto pRes = H::Entities.GetObjectiveResource();
	if (!pRes)
	{
		m_iNumControlPoints = 0;
		return;
	}

	const int iCount = std::clamp(pRes->m_iNumControlPoints(), 0, MAX_CONTROL_POINTS);
	m_iNumControlPoints = iCount;
	for (int i = iCount; i < MAX_CONTROL_POINTS; ++i)
		m_aControlPoints[i] = {};

	for (int i = 0; i < iCount; ++i)
	{
		auto& tCP = m_aControlPoints[i];
		tCP.m_iIndex = i;
		tCP.m_vPos = pRes->m_vCPPositions(i);
		tCP.m_vStandPos = tCP.m_vPos;
		tCP.m_iOwner = pRes->m_iOwner(i);
		tCP.m_iCappingTeam = pRes->m_iCappingTeam(i);
		tCP.m_flCapPerc = pRes->m_flLazyCapPerc(i);
		tCP.m_flUnlockTime = pRes->m_flUnlockTimes(i);
		tCP.m_bLocked = pRes->m_bCPLocked(i);
		tCP.m_bBlocked = pRes->m_bBlocked(i);
		tCP.m_bPushPoint = std::max(pRes->m_flTeamCapTime(i + TF_TEAM_RED * MAX_CONTROL_POINTS),
			pRes->m_flTeamCapTime(i + TF_TEAM_BLUE * MAX_CONTROL_POINTS)) >= PUSH_POINT_CAP_TIME;
		tCP.m_bValid = true;

		float flBestZoneDistSqr = 256.f * 256.f;
		for (const auto& tZone : m_vCaptureZones)
		{
			const float flDistSqr = tZone.m_vCenter.DistToSqr(tCP.m_vPos);
			if (flDistSqr < flBestZoneDistSqr)
			{
				flBestZoneDistSqr = flDistSqr;
				tCP.m_vStandPos = Vec3(tZone.m_vCenter.x, tZone.m_vCenter.y, tZone.m_vMins.z + 8.f);
			}
		}

		for (int iTeamIdx = 0; iTeamIdx < 2; ++iTeamIdx)
		{
			const int iTeam = TF_TEAM_RED + iTeamIdx;
			tCP.m_bCanCap[iTeamIdx] = F::CPController.IsPointUseable(i, iTeam);
			tCP.m_bCanCapSoon[iTeamIdx] = tCP.m_bCanCap[iTeamIdx] || (tCP.m_bLocked && tCP.m_flUnlockTime > flCurTime);
		}
	}
}

void CWorldTracker::OnSound(const StartSoundParams_t& params)
{
	if (!I::EngineClient || !I::GlobalVars || !I::ClientEntityList)
		return;

	const int n = params.soundsource;
	if (n <= 0 || n >= MAX_EDICTS || params.origin.IsZero() || n == I::EngineClient->GetLocalPlayer())
		return;

	const float flCurTime = I::GlobalVars->curtime;
	if (n <= MAX_PLAYERS)
	{
		auto& tRec = m_aPlayers[n];
		if (!tRec.m_bConnected || !tRec.m_bAlive || !tRec.m_bDormant)
			return;

		const float flDt = std::clamp(flCurTime - tRec.m_flLastUpdate, 0.05f, 1.f);
		if (!tRec.m_vOrigin.IsZero())
			tRec.m_vVelocity = (params.origin - tRec.m_vOrigin) / flDt;
		tRec.m_vOrigin = params.origin;
		tRec.m_flLastUpdate = flCurTime;
		tRec.m_eSource = TrackSourceEnum::EventOrSound;
		return;
	}

	for (auto& tBld : m_vBuildings)
	{
		if (tBld.m_iEntIndex == n && tBld.m_bDormant)
		{
			tBld.m_vOrigin = params.origin;
			tBld.m_flLastUpdate = flCurTime;
			tBld.m_eSource = TrackSourceEnum::EventOrSound;
			break;
		}
	}
}

void CWorldTracker::OnGameEvent(IGameEvent* pEvent, uint32_t uHash)
{
	if (!pEvent || !I::EngineClient || !I::GlobalVars)
		return;

	const float flCurTime = I::GlobalVars->curtime;
	switch (uHash)
	{
	case FNV1A::Hash32Const("teamplay_round_start"):
	case FNV1A::Hash32Const("teamplay_restart_round"):
		OnRoundStart();
		break;
	case FNV1A::Hash32Const("player_death"):
	{
		const int iIdx = I::EngineClient->GetPlayerForUserID(pEvent->GetInt("userid"));
		if (iIdx >= 1 && iIdx <= MAX_PLAYERS)
		{
			auto& tRec = m_aPlayers[iIdx];
			tRec.m_bAlive = false;
			tRec.m_eSource = TrackSourceEnum::Invalid;
			tRec.m_vVelocity = {};
		}
		break;
	}
	case FNV1A::Hash32Const("escort_progress"):
	{
		const int iTeam = pEvent->GetInt("team");
		if (iTeam >= 0 && iTeam < 4)
		{
			m_aEscortEvents[iTeam].m_flProgress = pEvent->GetFloat("progress");
			m_aEscortEvents[iTeam].m_flLastUpdate = flCurTime;
		}
		break;
	}
	case FNV1A::Hash32Const("escort_speed"):
	{
		const int iTeam = pEvent->GetInt("team");
		if (iTeam >= 0 && iTeam < 4)
		{
			m_aEscortEvents[iTeam].m_iSpeedLevel = pEvent->GetInt("speed");
			m_aEscortEvents[iTeam].m_iNumCappers = pEvent->GetInt("players");
			m_aEscortEvents[iTeam].m_flLastUpdate = flCurTime;
		}
		break;
	}
	case FNV1A::Hash32Const("escort_recede"):
	{
		const int iTeam = pEvent->GetInt("team");
		if (iTeam >= 0 && iTeam < 4)
		{
			m_aEscortEvents[iTeam].m_flRecedeTime = pEvent->GetFloat("recedetime");
			m_aEscortEvents[iTeam].m_flLastUpdate = flCurTime;
		}
		break;
	}
	case FNV1A::Hash32Const("item_pickup"):
	{
		const int iIdx = I::EngineClient->GetPlayerForUserID(pEvent->GetInt("userid"));
		if (iIdx >= 1 && iIdx <= MAX_PLAYERS && m_aPlayers[iIdx].IsValid())
		{
			const Vec3& vPos = m_aPlayers[iIdx].m_vOrigin;
			for (auto& tSupply : m_vSupplies)
			{
				if (tSupply.m_bStaticMap && tSupply.m_vOrigin.DistToSqr(vPos) <= 96.f * 96.f)
					tSupply.m_flRespawnEndTime = flCurTime + 10.f;
			}
		}
		break;
	}
	default:
		break;
	}
}

const TrackedPlayer_t* CWorldTracker::GetPlayer(int iEntIndex) const
{
	if (iEntIndex < 1 || iEntIndex > MAX_PLAYERS)
		return nullptr;
	return &m_aPlayers[iEntIndex];
}

bool CWorldTracker::GetPlayerOrigin(int iEntIndex, Vec3& vOut, float flMaxDormantAge, TrackSourceEnum::TrackSourceEnum* pSourceOut, float flMaxSoundAge) const
{
	const auto* pRec = GetPlayer(iEntIndex);
	if (!pRec || !pRec->IsValid())
		return false;

	if (pRec->m_eSource != TrackSourceEnum::Live && I::GlobalVars)
	{
		const float flLimit = pRec->m_eSource == TrackSourceEnum::EventOrSound ? flMaxSoundAge : flMaxDormantAge;
		if (pRec->GetAge(I::GlobalVars->curtime) > flLimit)
			return false;
	}

	vOut = pRec->m_vOrigin;
	if (pSourceOut)
		*pSourceOut = pRec->m_eSource;
	return true;
}

const TrackedBuilding_t* CWorldTracker::GetBuilding(int iEntIndex) const
{
	if (iEntIndex <= 0)
		return nullptr;
	for (const auto& tBld : m_vBuildings)
	{
		if (tBld.m_iEntIndex == iEntIndex)
			return &tBld;
	}
	return nullptr;
}

bool CWorldTracker::GetBuildingOrigin(int iEntIndex, Vec3& vOut, float flMaxDormantAge, TrackSourceEnum::TrackSourceEnum* pSourceOut) const
{
	const auto* pRec = GetBuilding(iEntIndex);
	if (!pRec || !pRec->IsValid())
		return false;

	if (pRec->m_eSource != TrackSourceEnum::Live && I::GlobalVars && pRec->GetAge(I::GlobalVars->curtime) > flMaxDormantAge)
		return false;

	vOut = pRec->m_vOrigin;
	if (pSourceOut)
		*pSourceOut = pRec->m_eSource;
	return true;
}

const TrackedPayload_t* CWorldTracker::GetClosestPayload(const Vec3& vFrom, int iTeam, bool bAnyTeam) const
{
	const TrackedPayload_t* pBest = nullptr;
	float flBestDistSqr = FLT_MAX;
	for (const auto& tPayload : m_vPayloads)
	{
		if (!tPayload.IsValid())
			continue;
		if (!bAnyTeam && IsValidTeam(iTeam) && IsValidTeam(tPayload.m_iTeam) && tPayload.m_iTeam != iTeam)
			continue;

		const float flDistSqr = tPayload.m_vOrigin.DistToSqr(vFrom);
		if (flDistSqr < flBestDistSqr)
		{
			flBestDistSqr = flDistSqr;
			pBest = &tPayload;
		}
	}
	return pBest;
}

const TrackedFlag_t* CWorldTracker::GetFlagForTeam(int iTeam) const
{
	for (const auto& tFlag : m_vFlags)
	{
		if (tFlag.IsValid() && tFlag.m_iTeam == iTeam)
			return &tFlag;
	}
	return nullptr;
}

const TrackedCP_t* CWorldTracker::GetControlPoint(int iIndex) const
{
	if (iIndex < 0 || iIndex >= m_iNumControlPoints)
		return nullptr;
	return &m_aControlPoints[iIndex];
}
