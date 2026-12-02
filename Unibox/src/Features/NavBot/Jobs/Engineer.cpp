#include "NavBotJobs.h"
#include "../Objectives.h"
#include "../TFConstants.h"
#include "../../Aimbot/AimbotGlobal/AimbotGlobal.h"

#include <algorithm>
#include <cmath>
#include <ranges>

constexpr float kFailedSpotMemory = 60.f;
constexpr float kFailedSpotRadius = 72.f;

constexpr float kHelpScanInterval = 0.25f;
constexpr float kHelpMaxDistance = 1200.f;
constexpr float kHelpEnemyLocalRange = 500.f;
constexpr float kHelpEnemyBuildingRange = 600.f;
constexpr float kHelpReachTimeout = 20.f;
constexpr float kHelpProgressTimeout = 6.f;
constexpr float kHelpFailMemory = 30.f;
constexpr float kHelpStallMemory = 20.f;
constexpr float kHelpSupplyRetryTime = 5.f;
constexpr float kWrenchReach = 70.f;
constexpr float kWrenchHull = 18.f;
constexpr float kSmackApproachDist = 150.f;
constexpr float kBuildHalfWidth = 24.f;
constexpr float kBuildDistance = kBuildHalfWidth * 1.41421356f + TFGame::HULL_HALF_WIDTH * 1.41421356f + 4.f;
constexpr float kSentryMaxRange = 1100.f;
constexpr float kBuildingThreatRange = 1000.f;
constexpr float kRecentDamageWindow = 3.5f;

enum HelpNeedEnum
{
	HelpNeed_None = 0,
	HelpNeed_Construct = 1 << 0,
	HelpNeed_Sapper = 1 << 1,
	HelpNeed_Repair = 1 << 2,
	HelpNeed_Ammo = 1 << 3,
	HelpNeed_Upgrade = 1 << 4
};

static int GetObjectCost(CTFPlayer* pLocal, bool bDispenser)
{
	if (auto pGameRules = I::TFGameRules(); pGameRules && pGameRules->m_bPlayingMannVsMachine())
	{
		auto pObjectiveResource = H::Entities.GetObjectiveResource();
		if (pGameRules->m_bInSetup() || pObjectiveResource && pObjectiveResource->m_bMannVsMachineBetweenWaves())
			return 0;
	}

	const int iBaseCost = bDispenser || G::SavedDefIndexes[SLOT_MELEE] == Engi_t_TheGunslinger ? 100 : 130;
	return static_cast<int>(SDK::AttribHookValue(static_cast<float>(iBaseCost), "building_cost_reduction", pLocal));
}

static bool IsInAnyRespawnRoom(const Vector& vPos)
{
	for (const auto& tRoom : F::NavEngine.GetRespawnRooms())
	{
		if (tRoom.tData.m_pModel && tRoom.tData.PointIsWithin(vPos))
			return true;
	}
	return false;
}

static bool CanBuildAtPosition(CTFPlayer* pLocal, const Vector& vPos)
{
	constexpr float flHeight = 66.f;
	constexpr float flGroundClearance = 32.f;
	constexpr float flMinGroundNormalZ = 0.65f;

	CGameTrace trace;
	CTraceFilterNavigation filter(pLocal);
	const Vector vFlatMins = { -kBuildHalfWidth, -kBuildHalfWidth, 0.f };
	const Vector vFlatMaxs = { kBuildHalfWidth, kBuildHalfWidth, 0.f };
	SDK::TraceHull(vPos + Vector(0, 0, PLAYER_STEP_HEIGHT), vPos - Vector(0, 0, flGroundClearance), vFlatMins, vFlatMaxs, MASK_PLAYERSOLID_BRUSHONLY, &filter, &trace);
	if (trace.startsolid || trace.fraction >= 1.f)
		return false;

	const Vector vRaised = trace.endpos + Vector(0, 0, 2.f);
	if (IsInAnyRespawnRoom(vRaised + Vector(0, 0, 24.f)))
		return false;

	CTraceFilterCollideable placementFilter(pLocal);
	placementFilter.m_iPlayer = PLAYER_ALL;
	SDK::TraceHull(vRaised, vRaised, vFlatMins, { kBuildHalfWidth, kBuildHalfWidth, flHeight }, MASK_PLAYERSOLID, &placementFilter, &trace);
	if (trace.DidHit())
		return false;

	for (const auto& vCorner : { Vector(-kBuildHalfWidth, -kBuildHalfWidth, 0), Vector(kBuildHalfWidth, kBuildHalfWidth, 0), Vector(kBuildHalfWidth, -kBuildHalfWidth, 0), Vector(-kBuildHalfWidth, kBuildHalfWidth, 0) })
	{
		const Vector vStart = vRaised + vCorner;
		SDK::Trace(vStart, vStart - Vector(0, 0, flGroundClearance), MASK_PLAYERSOLID_BRUSHONLY, &filter, &trace);
		if (trace.startsolid || trace.fraction >= 1.f || trace.plane.normal.z < flMinGroundNormalZ)
			return false;
	}

	auto pArea = F::NavEngine.FindClosestNavArea(vRaised, false);
	if (!pArea)
		return false;

	const Vector vNearest = pArea->GetNearestPoint(Vec2(vRaised.x, vRaised.y));
	if ((vNearest - vRaised).Length2D() > 120.f || std::fabs(vNearest.z - vRaised.z) > 40.f)
		return false;

	return true;
}

static int GetAutoEngieFlag(CBaseObject* pBuilding)
{
	if (!pBuilding)
		return 0;

	switch (pBuilding->GetClassID())
	{
	case ETFClassID::CObjectSentrygun:
		return Vars::Aimbot::AutoEngie::AutoRepairEnum::Sentry;
	case ETFClassID::CObjectDispenser:
		return Vars::Aimbot::AutoEngie::AutoRepairEnum::Dispenser;
	case ETFClassID::CObjectTeleporter:
		return Vars::Aimbot::AutoEngie::AutoRepairEnum::Teleporter;
	default:
		return 0;
	}
}

static int GetUpgradeTargetLevel(CBaseObject* pBuilding)
{
	if (!pBuilding)
		return 0;

	switch (pBuilding->GetClassID())
	{
	case ETFClassID::CObjectSentrygun:
		return Vars::Aimbot::AutoEngie::AutoUpgradeSentryLVL.Value;
	case ETFClassID::CObjectDispenser:
		return Vars::Aimbot::AutoEngie::AutoUpgradeDispenserLVL.Value;
	case ETFClassID::CObjectTeleporter:
		return Vars::Aimbot::AutoEngie::AutoUpgradeTeleporterLVL.Value;
	default:
		return 0;
	}
}

static float GetHelpPriority(int iNeed, CBaseObject* pBuilding, float flDist, bool bContested)
{
	float flScore = 0.f;
	if (iNeed & HelpNeed_Sapper)
		flScore += 10000.f;
	if (iNeed & HelpNeed_Construct)
		flScore += 7000.f + (1.f - pBuilding->m_flPercentageConstructed()) * 1000.f;
	if (iNeed & HelpNeed_Repair)
	{
		const float flHealth = static_cast<float>(pBuilding->m_iHealth()) / std::max(1, pBuilding->m_iMaxHealth());
		flScore += 4500.f + (1.f - flHealth) * 2000.f;
	}
	if (iNeed & HelpNeed_Upgrade)
		flScore += 3000.f + std::max(0, GetUpgradeTargetLevel(pBuilding) - pBuilding->m_iUpgradeLevel()) * 300.f;
	if (iNeed & HelpNeed_Ammo)
		flScore += 1500.f;

	flScore -= std::min(flDist, kHelpMaxDistance) * 0.5f;
	if (bContested)
		flScore -= 3000.f;
	return flScore;
}

static bool CanWrenchBuilding(CTFPlayer* pLocal, CBaseObject* pBuilding)
{
	const Vector vStart = pLocal->GetShootPos();
	const Vector vEnd = vStart + (pBuilding->GetCenter() - vStart).Normalized() * kWrenchReach;

	CGameTrace trace;
	CTraceFilterCollideable filter(pLocal);
	filter.m_iPlayer = PLAYER_NONE;

	SDK::Trace(vStart, vEnd, MASK_SOLID, &filter, &trace);
	if (trace.DidHit() && trace.m_pEnt == pBuilding)
		return true;

	SDK::TraceHull(vStart, vEnd, Vector(-kWrenchHull, -kWrenchHull, -kWrenchHull), Vector(kWrenchHull, kWrenchHull, kWrenchHull), MASK_SOLID, &filter, &trace);
	return trace.DidHit() && trace.m_pEnt == pBuilding;
}

static bool IsValidBuilding(CBaseObject* pBuilding)
{
	return pBuilding && !pBuilding->IsDormant() && pBuilding->m_iHealth() > 0 && !pBuilding->m_bPlacing() && !pBuilding->m_bCarried();
}

static CTFPlayer* FindBuildingThreat(CTFPlayer* pLocal, CBaseObject* pBuilding, float flMaxRange = kBuildingThreatRange)
{
	if (!pLocal || !IsValidBuilding(pBuilding))
		return nullptr;

	auto pActive = pLocal->m_hActiveWeapon().Get();
	auto pWeapon = pActive ? pActive->As<CTFWeaponBase>() : nullptr;
	CTFPlayer* pBest = nullptr;
	float flBestScore = FLT_MAX;
	const Vector vLocal = pLocal->GetAbsOrigin();
	const Vector vBuilding = pBuilding->GetAbsOrigin();
	const float flMaxRangeSqr = flMaxRange * flMaxRange;

	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
	{
		auto pEnemy = pEntity->As<CTFPlayer>();
		if (!pEnemy || pEnemy->IsDormant() || !pEnemy->IsAlive()
			|| F::BotUtils.ShouldTarget(pLocal, pWeapon, pEnemy->entindex()) != ShouldTargetEnum::Target)
			continue;

		const Vector vEnemy = pEnemy->GetAbsOrigin();
		const float flBuildingDistSqr = vBuilding.DistToSqr(vEnemy);
		const float flLocalDistSqr = vLocal.DistToSqr(vEnemy);
		if (flBuildingDistSqr > flMaxRangeSqr && flLocalDistSqr > 900.f * 900.f)
			continue;

		const bool bSpy = pEnemy->m_iClass() == TF_CLASS_SPY;
		const float flThreatDist = std::min(flBuildingDistSqr, flLocalDistSqr) * (bSpy ? 0.5f : 1.f);
		if (flThreatDist >= flBestScore)
			continue;

		const bool bVisibleToLocal = F::NavEngine.IsVectorVisibleNavigation(pLocal->GetEyePosition(), pEnemy->GetCenter());
		const bool bVisibleToBuilding = F::NavEngine.IsVectorVisibleNavigation(vBuilding + Vector(0, 0, 48.f), pEnemy->GetCenter());
		if (!bVisibleToLocal && !bVisibleToBuilding && flBuildingDistSqr > 500.f * 500.f)
			continue;

		pBest = pEnemy;
		flBestScore = flThreatDist;
	}

	return pBest;
}

static int PickCombatSlot(CTFPlayer* pLocal)
{
	if (F::BotUtils.m_iBestSlot == SLOT_PRIMARY || F::BotUtils.m_iBestSlot == SLOT_SECONDARY)
		return F::BotUtils.m_iBestSlot;
	if (G::HasWeaponForSlot[SLOT_PRIMARY] && (G::AmmoInSlot[SLOT_PRIMARY].m_iClip > 0 || G::AmmoInSlot[SLOT_PRIMARY].m_iReserve > 0))
		return SLOT_PRIMARY;
	if (G::HasWeaponForSlot[SLOT_SECONDARY] && (G::AmmoInSlot[SLOT_SECONDARY].m_iClip > 0 || G::AmmoInSlot[SLOT_SECONDARY].m_iReserve > 0))
		return SLOT_SECONDARY;
	return G::HasWeaponForSlot[SLOT_PRIMARY] ? SLOT_PRIMARY : SLOT_SECONDARY;
}

static void AimAtPoint(CUserCmd* pCmd, CTFPlayer* pLocal, int iEntIdx, const Vector& vTarget, bool bFire)
{
	if (G::Attacking)
		return;

	const Vec3 vAngle = Math::CalcAngle(pLocal->GetEyePosition(), vTarget);
	if (Vars::Aimbot::General::AimType.Value == Vars::Aimbot::General::AimTypeEnum::LegitForBots)
	{
		F::BotUtils.AimLegit(pLocal, pCmd, iEntIdx, vAngle);
		if (bFire && F::BotUtils.IsLegitAimReady(iEntIdx))
			pCmd->buttons |= IN_ATTACK;
		return;
	}

	pCmd->viewangles = vAngle;
	I::EngineClient->SetViewAngles(pCmd->viewangles);
	if (bFire)
		pCmd->buttons |= IN_ATTACK;
}

bool CNavBotEngineer::IsBuildSpotFailed(const Vector& vPos) const
{
	const float flCurTime = I::GlobalVars->curtime;
	return std::any_of(m_vFailedSpots.begin(), m_vFailedSpots.end(), [&](const FailedSpot_t& tFailed)
		{
			return tFailed.m_flExpire > flCurTime && tFailed.m_vPos.DistTo(vPos) < kFailedSpotRadius;
		});
}

void CNavBotEngineer::MarkSpotFailed(const Vector& vPos)
{
	m_vFailedSpots.push_back({ vPos, I::GlobalVars->curtime + kFailedSpotMemory });
}

bool CNavBotEngineer::BuildingNeedsToBeSmacked(CBaseObject* pBuilding)
{
	if (!IsValidBuilding(pBuilding))
		return false;

	if (pBuilding->m_bHasSapper() || pBuilding->m_bBuilding())
		return true;

	const int iFlag = GetAutoEngieFlag(pBuilding);
	if (!iFlag)
		return false;

	if (Vars::Aimbot::AutoEngie::AutoRepair.Value & iFlag)
	{
		if (pBuilding->m_iHealth() < pBuilding->m_iMaxHealth())
			return true;

		if (pBuilding->GetClassID() == ETFClassID::CObjectSentrygun)
		{
			int iShells, iMaxShells, iRockets, iMaxRockets;
			pBuilding->As<CObjectSentrygun>()->GetAmmoCount(iShells, iMaxShells, iRockets, iMaxRockets);
			if (iShells < iMaxShells || iRockets < iMaxRockets)
				return true;
		}
	}

	if (!pBuilding->m_bMiniBuilding()
		&& (Vars::Aimbot::AutoEngie::AutoUpgrade.Value & iFlag)
		&& pBuilding->m_iUpgradeLevel() < GetUpgradeTargetLevel(pBuilding))
		return true;

	return false;
}

bool CNavBotEngineer::NavToBuildingSpot()
{
	if (F::NavEngine.IsPathingFor(PriorityListEnum::Engineer))
		return true;

	if (!m_tWaitUntilPath.Run(0.3f))
	{
		if (m_tCurrentBuildingSpot.m_flCost == FLT_MAX)
			return false;
		F::NavEngine.CancelPathIf(PriorityListEnum::GetAmmo);
		return true;
	}

	if (m_vBuildingSpots.empty())
		return false;

	if (m_tCurrentBuildingSpot.m_flCost != FLT_MAX && F::NavEngine.IsPriorityAllowed(PriorityListEnum::Engineer))
	{
		MarkSpotFailed(m_tCurrentBuildingSpot.m_vPos);
		m_tCurrentBuildingSpot = {};
		m_bBuildApproachPathAttempted = false;
	}

	for (auto& tSpot : m_vBuildingSpots)
	{
		if (IsBuildSpotFailed(tSpot.m_vPos))
			continue;
		if (m_tCurrentBuildingSpot.m_flCost != FLT_MAX && tSpot.m_vPos.DistTo(m_tCurrentBuildingSpot.m_vPos) < 8.f)
			continue;

		if (F::NavEngine.NavTo(tSpot.m_vPos, PriorityListEnum::Engineer))
		{
			F::NavEngine.CancelPathIf(PriorityListEnum::GetAmmo);
			m_tCurrentBuildingSpot = tSpot;
			m_iBuildAttempts = 0;
			m_bBuildApproachPathAttempted = false;
			m_tBuildRotation.Update();
			m_tBuildAttempt.Update();
			return true;
		}
	}
	return false;
}

bool CNavBotEngineer::BuildBuilding(CUserCmd* pCmd, CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy, bool bDispenser)
{
	auto MarkDispenserSpotUnavailable = [&]()
	{
		m_bDispenserSpotUnavailable = true;
		m_tDispenserSpotRetry.Update();
	};
	if (bDispenser && m_bDispenserSpotUnavailable && !pLocal->m_bCarryingObject())
	{
		const bool bMaintainingSentry = m_eTaskStage == EngineerTaskStageEnum::SmackSentry
			&& IsValidBuilding(m_pMySentryGun) && BuildingNeedsToBeSmacked(m_pMySentryGun);
		if (!m_tDispenserSpotRetry.Check(1.5f) || bMaintainingSentry)
			return false;
		m_bDispenserSpotUnavailable = false;
	}

	const auto eStage = bDispenser ? EngineerTaskStageEnum::BuildDispenser : EngineerTaskStageEnum::BuildSentry;
	if (m_eTaskStage != eStage)
	{
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		m_tCurrentBuildingSpot = {};
		m_iBuildAttempts = 0;
		m_bBuildApproachPathAttempted = false;
		m_tBuildRotation.Update();
		m_tBuildAttempt.Update();
	}
	m_eTaskStage = eStage;

	if (m_iBuildAttempts >= 8)
	{
		if (m_tCurrentBuildingSpot.m_flCost != FLT_MAX)
			MarkSpotFailed(m_tCurrentBuildingSpot.m_vPos);
		m_tCurrentBuildingSpot = {};
		m_iBuildAttempts = 0;
		m_bBuildApproachPathAttempted = false;
	}

	if (!pLocal->m_bCarryingObject()
		&& pLocal->m_iMetalCount() < GetObjectCost(pLocal, bDispenser))
	{
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		m_tCurrentBuildingSpot = {};
		m_bBuildApproachPathAttempted = false;
		return F::NavBotSupplies.Run(pCmd, pLocal, GetSupplyEnum::Ammo | GetSupplyEnum::Forced);
	}
	if (bDispenser && m_pMySentryGun && !m_pMySentryGun->m_bPlacing())
	{
		const Vector vSentry = m_pMySentryGun->GetAbsOrigin();
		if (m_tCurrentBuildingSpot.m_flCost == FLT_MAX || m_tCurrentBuildingSpot.m_vPos.DistTo(vSentry) < 64.f)
		{
			m_tCurrentBuildingSpot = {};
			m_bBuildApproachPathAttempted = false;
			if (!m_tWaitUntilPath.Run(0.3f))
			{
				MarkDispenserSpotUnavailable();
				return false;
			}
			auto pNavMap = F::NavEngine.GetNavMap();
			if (!pNavMap)
			{
				MarkDispenserSpotUnavailable();
				return false;
			}
			const Vector vFocus = m_tCurrentFocusPoint.m_flTime != FLT_MAX ? m_tCurrentFocusPoint.m_vPos : vSentry;
			const Vector vToFocus = NavJobUtils::NormalizePlanar(vFocus - vSentry);
			std::vector<CNavArea*> vAreas;
			pNavMap->CollectAreasAround(vSentry, 480.f, vAreas);
			std::vector<float> vPathCosts;
			auto pLocalArea = F::NavEngine.GetLocalNavArea();
			if (!pLocalArea)
				pLocalArea = F::NavEngine.GetPathStartArea(pLocal, pLocal->GetAbsOrigin());
			if (!pLocalArea)
			{
				MarkDispenserSpotUnavailable();
				return false;
			}
			const auto tPolicy = NavPolicy::Snapshot(pLocal->m_iTeamNum());
			std::erase_if(vAreas, [&](CNavArea* pArea)
				{
					return !pArea || pArea->m_iTFAttributeFlags & (TF_NAV_SPAWN_ROOM_ANY | TF_NAV_SPAWN_ROOM_EXIT)
						|| !NavPolicy::IsAreaTraversable(*pArea, tPolicy) || !std::isfinite(F::Hazards.GetCost(pArea));
				});
			if (vAreas.empty())
			{
				MarkDispenserSpotUnavailable();
				return false;
			}
			const float flMaxPathCost = std::max(6000.f, (pLocalArea->m_vCenter.DistTo(vSentry) + 480.f) * 4.f);
			if (!F::NavEngine.GetPathCostField(pLocalArea, vPathCosts, flMaxPathCost, &vAreas))
			{
				MarkDispenserSpotUnavailable();
				return false;
			}

			auto AddSpot = [&](CNavArea* pArea, const Vector& vPos)
			{
				const float flRadius = vPos.DistTo(vSentry);
				if (flRadius < 96.f || flRadius > 480.f || IsBuildSpotFailed(vPos))
					return;
				const float flPath = F::NavEngine.GetFieldCost(vPathCosts, pArea);
				const float flHazard = F::Hazards.GetCost(pArea);
				if (flPath >= FLT_MAX * 0.5f || !std::isfinite(flHazard))
					return;
				float flCost = std::min(flPath, 8000.f) * 0.2f + std::fabs(flRadius - 150.f) * 1.2f + flHazard * 2.5f;
				if (!vToFocus.IsZero())
				{
					flCost += NavJobUtils::NormalizePlanar(vPos - vSentry).Dot(vToFocus) * 120.f;
					if (!F::NavEngine.IsVectorVisibleNavigation(vPos + Vector(0, 0, 42.f), vFocus + Vector(0, 0, 50.f)))
						flCost -= 110.f;
				}
				if (flCost < m_tCurrentBuildingSpot.m_flCost && CanBuildAtPosition(pLocal, vPos))
					m_tCurrentBuildingSpot = { flCost, vPos };
			};

			static constexpr float kDirs[8][2] = { {1.f, 0.f}, {-1.f, 0.f}, {0.f, 1.f}, {0.f, -1.f}, {0.707f, 0.707f}, {0.707f, -0.707f}, {-0.707f, 0.707f}, {-0.707f, -0.707f} };
			for (auto pArea : vAreas)
			{
				AddSpot(pArea, pArea->m_vCenter);
				for (const auto& tDir : kDirs)
				{
					const Vector vDesired = vSentry + Vector(tDir[0] * 150.f, tDir[1] * 150.f, 0.f);
					AddSpot(pArea, pArea->GetNearestPoint(Vec2(vDesired.x, vDesired.y)));
				}
			}
			m_iBuildAttempts = 0;
			m_bBuildApproachPathAttempted = false;
			m_tBuildRotation.Update();
			m_tBuildAttempt.Update();
		}
		if (m_tCurrentBuildingSpot.m_flCost == FLT_MAX)
		{
			MarkDispenserSpotUnavailable();
			return false;
		}
		m_bDispenserSpotUnavailable = false;
	}

	const bool bHasSpot = m_tCurrentBuildingSpot.m_flCost != FLT_MAX;
	const float flPlaceDist = bDispenser ? 160.f : 220.f;
	if (bHasSpot && m_tCurrentBuildingSpot.m_vPos.DistTo(pLocal->GetAbsOrigin()) <= flPlaceDist
		&& tClosestEnemy.m_pPlayer && tClosestEnemy.m_pPlayer->IsAlive() && !tClosestEnemy.m_pPlayer->IsDormant()
		&& tClosestEnemy.m_flDist < 420.f && !pLocal->m_bCarryingObject()
		&& F::NavEngine.IsVectorVisibleNavigation(pLocal->GetEyePosition(), tClosestEnemy.m_pPlayer->GetCenter()))
		return false;
	if (bHasSpot && m_tCurrentBuildingSpot.m_vPos.DistTo(pLocal->GetAbsOrigin()) <= flPlaceDist)
	{
		pCmd->buttons &= ~IN_ATTACK;
		if (F::NavEngine.IsPathingFor(PriorityListEnum::Engineer))
		{
			m_tBuildRotation.Update();
			m_tBuildAttempt.Update();
			return true;
		}
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		F::NavEngine.CancelPathIf(PriorityListEnum::GetAmmo);
		pCmd->forwardmove = pCmd->sidemove = 0.f;
		const Vector vOrigin = pLocal->GetAbsOrigin();
		const int iObject = bDispenser ? OBJ_DISPENSER : OBJ_SENTRYGUN;
		auto pActive = pLocal->m_hActiveWeapon().Get();
		bool bCorrectBuilder = false;
		bool bHasPreview = false;
		bool bValidPlacement = false;
		float flBuildDistance = kBuildDistance;
		if (pActive && pActive->GetClassID() == ETFClassID::CTFWeaponBuilder)
		{
			static const int iTypeOffset = U::NetVars.GetNetVar("CTFWeaponBuilder", "m_iObjectType");
			static const int iStateOffset = U::NetVars.GetNetVar("CTFWeaponBuilder", "m_iBuildState");
			static const int iPreviewOffset = U::NetVars.GetNetVar("CTFWeaponBuilder", "m_hObjectBeingBuilt");
			if (iTypeOffset <= 0 || iStateOffset <= 0 || iPreviewOffset <= 0)
				return false;
			const auto uBase = reinterpret_cast<uintptr_t>(pActive);
			bCorrectBuilder = *reinterpret_cast<const unsigned int*>(uBase + iTypeOffset) == static_cast<unsigned int>(iObject);
			if (bCorrectBuilder)
			{
				auto pPreview = reinterpret_cast<const EHANDLE*>(uBase + iPreviewOffset)->Get();
				if (pPreview && pPreview->GetClassID() == (bDispenser ? ETFClassID::CObjectDispenser : ETFClassID::CObjectSentrygun))
				{
					bHasPreview = true;
					auto pObject = pPreview->As<CBaseObject>();
					const auto& vMins = pObject->m_vecBuildMins();
					const auto& vMaxs = pObject->m_vecBuildMaxs();
					const float flRadius = std::hypot(std::max(std::fabs(vMins.x), std::fabs(vMaxs.x)), std::max(std::fabs(vMins.y), std::fabs(vMaxs.y)));
					if (std::isfinite(flRadius) && flRadius > 0.f)
						flBuildDistance = flRadius + TFGame::HULL_HALF_WIDTH * 1.41421356f + 4.f;
					bValidPlacement = *reinterpret_cast<const int*>(uBase + iStateOffset) == BS_PLACING;
				}
			}
		}
		if (!bHasPreview && !pLocal->m_bCarryingObject() && m_tBuildCommand.Run(0.5f))
			I::EngineClient->ClientCmd_Unrestricted(std::format("build {}", iObject).c_str());

		Vector vFaceDir = {};
		if (!bDispenser && m_tCurrentFocusPoint.m_flTime != FLT_MAX)
			vFaceDir = NavJobUtils::NormalizePlanar(m_tCurrentFocusPoint.m_vPos - m_tCurrentBuildingSpot.m_vPos);
		else if (bDispenser && m_pMySentryGun)
			vFaceDir = NavJobUtils::NormalizePlanar(m_pMySentryGun->GetAbsOrigin() - m_tCurrentBuildingSpot.m_vPos);
		if (vFaceDir.IsZero())
			vFaceDir = { 1.f, 0.f, 0.f };

		const float flAngle = m_iBuildAttempts * 0.7853981634f;
		const Vector vRotated = { vFaceDir.x * std::cos(flAngle) - vFaceDir.y * std::sin(flAngle),
			vFaceDir.x * std::sin(flAngle) + vFaceDir.y * std::cos(flAngle), 0.f };
		Vector vStandPos = m_tCurrentBuildingSpot.m_vPos - vRotated * flBuildDistance;
		auto pStandArea = F::NavEngine.FindClosestNavArea(vStandPos, false);
		auto Retry = [&]()
		{
			m_iBuildAttempts++;
			m_bBuildApproachPathAttempted = false;
			m_tBuildRotation.Update();
			m_tBuildAttempt.Update();
			return true;
		};
		if (!pStandArea || pStandArea->IsBlocked(pLocal->m_iTeamNum()) || m_tBuildRotation.Check(3.f))
			return Retry();
		const Vector vNearest = pStandArea->GetNearestPoint(Vec2(vStandPos.x, vStandPos.y));
		if ((vNearest - vStandPos).Length2D() > 20.f || std::fabs(vNearest.z - vStandPos.z) > 40.f)
			return Retry();
		vStandPos.z = vNearest.z;

		CTraceFilterCollideable standFilter(pLocal);
		standFilter.m_iPlayer = PLAYER_NONE;
		const Vector vToSpot = m_tCurrentBuildingSpot.m_vPos - pLocal->GetCenter();
		pCmd->viewangles.x = 12.f;
		pCmd->viewangles.y = Math::VectorAngles(vToSpot.To2D()).y;
		I::EngineClient->SetViewAngles(pCmd->viewangles);

		const float flStandDistance = (vOrigin - vStandPos).Length2D();
		bool bCrouch = false;
		PathHullSegment_t tApproach{};
		CBaseEntity* pBlocker = nullptr;
		if (!NavHull::WalkHull(&standFilter, vOrigin, vStandPos, TFGame::HULL_HALF_WIDTH, true, bCrouch, tApproach, pBlocker))
		{
			if (!m_bBuildApproachPathAttempted)
			{
				m_bBuildApproachPathAttempted = true;
				if (F::NavEngine.NavTo(vStandPos, PriorityListEnum::Engineer))
				{
					m_tBuildRotation.Update();
					m_tBuildAttempt.Update();
					return true;
				}
			}
			return Retry();
		}
		if (bCrouch)
			pCmd->buttons |= IN_DUCK;
		if (flStandDistance > 10.f || std::fabs(vOrigin.z - vStandPos.z) > PLAYER_STEP_HEIGHT)
		{
			SDK::WalkTo(pCmd, pLocal, vStandPos, std::clamp(flStandDistance / 64.f, 0.15f, 1.f));
			m_tBuildAttempt.Update();
		}
		else if (m_tBuildAttempt.Check(0.2f))
		{
			if (bValidPlacement)
				pCmd->buttons |= IN_ATTACK;
			else if (m_tBuildAttempt.Check(0.8f))
				return Retry();
		}

		return true;
	}

	m_tBuildRotation.Update();
	m_tBuildAttempt.Update();
	if (bDispenser && bHasSpot)
	{
		if (F::NavEngine.IsPathingFor(PriorityListEnum::Engineer))
			return true;

		if (F::NavEngine.NavTo(m_tCurrentBuildingSpot.m_vPos, PriorityListEnum::Engineer))
			return true;

		if (F::NavEngine.IsPriorityAllowed(PriorityListEnum::Engineer))
		{
			MarkSpotFailed(m_tCurrentBuildingSpot.m_vPos);
			m_tCurrentBuildingSpot = {};
			m_bBuildApproachPathAttempted = false;
		}
		return false;
	}

	return NavToBuildingSpot();
}

bool CNavBotEngineer::RescueBuilding(CUserCmd* pCmd, CTFPlayer* pLocal, CBaseObject* pBuilding)
{
	if (!pCmd || !pLocal || !IsValidBuilding(pBuilding) || pBuilding->m_bBuilding() || pBuilding->m_bHasSapper())
		return false;

	if (G::SavedWepIds[SLOT_PRIMARY] != TF_WEAPON_SHOTGUN_BUILDING_RESCUE)
		return false;

	if (G::AmmoInSlot[SLOT_PRIMARY].m_iClip <= 0)
		return false;

	if (!(Vars::Aimbot::AutoEngie::AutoRepair.Value & GetAutoEngieFlag(pBuilding)))
		return false;

	if (pBuilding->m_iHealth() >= pBuilding->m_iMaxHealth())
		return false;

	const float flDist = pBuilding->GetAbsOrigin().DistTo(pLocal->GetAbsOrigin());
	if (flDist <= kSmackApproachDist || flDist > 1300.f)
		return false;

	if (!F::NavEngine.IsVectorVisibleNavigation(pLocal->GetEyePosition(), pBuilding->GetCenter()))
		return false;

	if (F::BotUtils.m_iCurrentSlot != SLOT_PRIMARY)
	{
		F::BotUtils.SetSlot(pLocal, SLOT_PRIMARY, true);
		return true;
	}

	AimAtPoint(pCmd, pLocal, pBuilding->entindex(), pBuilding->GetCenter(), true);
	return true;
}

bool CNavBotEngineer::SmackBuilding(CUserCmd* pCmd, CTFPlayer* pLocal, CBaseObject* pBuilding, bool bHelp)
{
	if (!IsValidBuilding(pBuilding))
		return false;

	m_iBuildAttempts = 0;
	if (!bHelp && (!pLocal->m_iMetalCount() || F::NavBotSupplies.IsRefillingMetal(pLocal))
		&& !pBuilding->m_bBuilding() && !pBuilding->m_bHasSapper())
	{
		if (RescueBuilding(pCmd, pLocal, pBuilding))
			return true;

		m_eTaskStage = EngineerTaskStageEnum::None;
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		return F::NavBotSupplies.Run(pCmd, pLocal, GetSupplyEnum::Ammo | GetSupplyEnum::Forced);
	}

	if (bHelp)
		m_eTaskStage = EngineerTaskStageEnum::HelpBuilding;
	else if (pBuilding->GetClassID() == ETFClassID::CObjectDispenser)
		m_eTaskStage = EngineerTaskStageEnum::SmackDispenser;
	else if (pBuilding->GetClassID() == ETFClassID::CObjectTeleporter)
		m_eTaskStage = EngineerTaskStageEnum::SmackTeleporter;
	else
		m_eTaskStage = EngineerTaskStageEnum::SmackSentry;

	const float flDist = pBuilding->GetAbsOrigin().DistTo(pLocal->GetAbsOrigin());
	if (!bHelp && flDist > 300.f && pLocal->m_iMetalCount() > 0 && RescueBuilding(pCmd, pLocal, pBuilding))
	{
		if (!F::NavEngine.IsPathingFor(PriorityListEnum::Engineer))
		{
			Vector vApproach = NavJobUtils::NormalizePlanar(pLocal->GetAbsOrigin() - pBuilding->GetAbsOrigin());
			if (vApproach.IsZero())
				vApproach = { 1.f, 0.f, 0.f };
			F::NavEngine.NavTo(pBuilding->GetAbsOrigin() + vApproach * 52.f, PriorityListEnum::Engineer);
		}
		return true;
	}

	const bool bInRange = CanWrenchBuilding(pLocal, pBuilding);
	if (bInRange)
	{
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		F::NavEngine.m_eCurrentPriority = PriorityListEnum::Engineer;

		if (F::BotUtils.m_iCurrentSlot != SLOT_MELEE)
		{
			F::BotUtils.SetSlot(pLocal, SLOT_MELEE, true);
			return true;
		}

		if (bHelp && !m_bHelpReached)
		{
			m_bHelpReached = true;
			InitializeHelpSnapshot(pBuilding);
		}

		AimAtPoint(pCmd, pLocal, pBuilding->entindex(), pBuilding->GetCenter(), true);
	}
	else
	{
		if (flDist <= 300.f && F::BotUtils.m_iCurrentSlot != SLOT_MELEE)
			F::BotUtils.SetSlot(pLocal, SLOT_MELEE, true);

		if (F::NavEngine.IsPathingFor(PriorityListEnum::Engineer))
			return true;

		Vector vApproach = NavJobUtils::NormalizePlanar(pLocal->GetAbsOrigin() - pBuilding->GetAbsOrigin());
		if (vApproach.IsZero())
			vApproach = { 1.f, 0.f, 0.f };
		const Vector vStandSpot = pBuilding->GetAbsOrigin() + vApproach * 48.f;

		if (flDist <= kSmackApproachDist)
		{
			F::NavEngine.m_eCurrentPriority = PriorityListEnum::Engineer;
			SDK::WalkTo(pCmd, pLocal, vStandSpot);
		}
		else
			return F::NavEngine.NavTo(vStandSpot, PriorityListEnum::Engineer);
	}

	return true;
}

bool CNavBotEngineer::IsHelpTargetFailed(int iEntIdx) const
{
	const float flCurTime = I::GlobalVars->curtime;
	return std::any_of(m_vFailedHelpTargets.begin(), m_vFailedHelpTargets.end(), [&](const FailedHelp_t& tFailed)
		{
			return tFailed.m_iEntIdx == iEntIdx && tFailed.m_flExpire > flCurTime;
		});
}

void CNavBotEngineer::MarkHelpTargetFailed(int iEntIdx, float flDuration)
{
	m_vFailedHelpTargets.push_back({ iEntIdx, I::GlobalVars->curtime + flDuration });
}

bool CNavBotEngineer::IsOwnSetupComplete(CTFPlayer* pLocal)
{
	if (!m_pMySentryGun || m_pMySentryGun->m_bPlacing() || BuildingNeedsToBeSmacked(m_pMySentryGun))
		return false;
	if (!m_pMyDispenser || m_pMyDispenser->m_bPlacing() || BuildingNeedsToBeSmacked(m_pMyDispenser))
		return false;

	for (auto pTele : { m_pMyTeleporterEntrance, m_pMyTeleporterExit })
	{
		if (IsValidBuilding(pTele) && pTele->m_bHasSapper())
			return false;
	}
	return true;
}

int CNavBotEngineer::GetHelpNeed(CBaseObject* pBuilding)
{
	if (!IsValidBuilding(pBuilding))
		return HelpNeed_None;

	const int iKind = GetAutoEngieFlag(pBuilding);
	if (!iKind)
		return HelpNeed_None;

	int iNeed = HelpNeed_None;
	if (pBuilding->m_bBuilding())
		iNeed |= HelpNeed_Construct;
	if (pBuilding->m_bHasSapper())
		iNeed |= HelpNeed_Sapper;
	if (pBuilding->m_iHealth() < pBuilding->m_iMaxHealth() && Vars::Aimbot::AutoEngie::AutoRepair.Value & iKind)
		iNeed |= HelpNeed_Repair;
	if (pBuilding->IsSentrygun() && Vars::Aimbot::AutoEngie::AutoRepair.Value & iKind)
	{
		int iShells, iMaxShells, iRockets, iMaxRockets;
		pBuilding->As<CObjectSentrygun>()->GetAmmoCount(iShells, iMaxShells, iRockets, iMaxRockets);
		if (iShells < iMaxShells || iRockets < iMaxRockets)
			iNeed |= HelpNeed_Ammo;
	}

	if (!pBuilding->m_bBuilding() && !pBuilding->m_bMiniBuilding()
		&& pBuilding->m_iUpgradeLevel() < GetUpgradeTargetLevel(pBuilding)
		&& Vars::Aimbot::AutoEngie::AutoUpgrade.Value & iKind)
		iNeed |= HelpNeed_Upgrade;
	return iNeed;
}

bool CNavBotEngineer::NeedsMetal(int iNeed) const
{
	return iNeed & (HelpNeed_Repair | HelpNeed_Upgrade | HelpNeed_Ammo);
}

void CNavBotEngineer::InitializeHelpSnapshot(CBaseObject* pBuilding)
{
	m_flHelpHealth = static_cast<float>(pBuilding->m_iHealth());
	m_flHelpConstructed = pBuilding->m_flPercentageConstructed();
	m_iHelpUpgradeLevel = pBuilding->m_iUpgradeLevel();
	m_iHelpUpgradeMetal = pBuilding->m_iUpgradeMetal();
	m_iHelpAmmoShells = pBuilding->IsSentrygun() ? pBuilding->As<CObjectSentrygun>()->m_iAmmoShells() : 0;
	m_iHelpAmmoRockets = pBuilding->IsSentrygun() ? pBuilding->As<CObjectSentrygun>()->m_iAmmoRockets() : 0;
	m_bHelpHadSapper = pBuilding->m_bHasSapper();
	m_flHelpProgressTime = I::GlobalVars->curtime;
}

bool CNavBotEngineer::UpdateHelpProgress(CBaseObject* pBuilding)
{
	const int iShells = pBuilding->IsSentrygun() ? pBuilding->As<CObjectSentrygun>()->m_iAmmoShells() : 0;
	const int iRockets = pBuilding->IsSentrygun() ? pBuilding->As<CObjectSentrygun>()->m_iAmmoRockets() : 0;
	const bool bChanged = static_cast<float>(pBuilding->m_iHealth()) > m_flHelpHealth
		|| pBuilding->m_flPercentageConstructed() > m_flHelpConstructed
		|| pBuilding->m_iUpgradeLevel() > m_iHelpUpgradeLevel
		|| pBuilding->m_iUpgradeMetal() != m_iHelpUpgradeMetal
		|| iShells > m_iHelpAmmoShells || iRockets > m_iHelpAmmoRockets
		|| (m_bHelpHadSapper && !pBuilding->m_bHasSapper());
	if (bChanged)
		InitializeHelpSnapshot(pBuilding);
	return bChanged;
}

bool CNavBotEngineer::CanHelpFriendlies(CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy)
{
	if (!IsEngieMode(pLocal) || !NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::HelpFriendlyEngineers))
		return false;

	if (G::SavedDefIndexes[SLOT_MELEE] == Engi_t_TheGunslinger || pLocal->m_bCarryingObject())
		return false;

	if (!Vars::Aimbot::AutoEngie::AutoRepair.Value && !Vars::Aimbot::AutoEngie::AutoUpgrade.Value)
		return false;

	if (!IsOwnSetupComplete(pLocal))
		return false;

	auto pClientEntity = m_iHelpTarget > 0 ? I::ClientEntityList->GetClientEntity(m_iHelpTarget) : nullptr;
	auto pCandidate = pClientEntity ? pClientEntity->As<CBaseEntity>() : nullptr;
	auto pBuilding = pCandidate && pCandidate->IsBuilding() && pCandidate->m_iTeamNum() == pLocal->m_iTeamNum()
		? pCandidate->As<CBaseObject>() : nullptr;
	if (pBuilding)
	{
		for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
		{
			auto pEnemy = pEntity->As<CTFPlayer>();
			if (!pEnemy->IsDormant() && pEnemy->IsAlive()
				&& (pEnemy->GetAbsOrigin().DistTo(pLocal->GetAbsOrigin()) < kHelpEnemyLocalRange
					|| pEnemy->GetAbsOrigin().DistTo(pBuilding->GetAbsOrigin()) < kHelpEnemyBuildingRange))
				return false;
		}
		return true;
	}

	return !(tClosestEnemy.m_pPlayer && !tClosestEnemy.m_pPlayer->IsDormant() && tClosestEnemy.m_pPlayer->IsAlive()
		&& tClosestEnemy.m_flDist < kHelpEnemyLocalRange);
}

bool CNavBotEngineer::IsHelpCandidate(CTFPlayer* pLocal, CBaseObject* pBuilding, int* piNeed, bool* pbContested)
{
	if (piNeed)
		*piNeed = HelpNeed_None;
	if (pbContested)
		*pbContested = false;

	if (!IsValidBuilding(pBuilding))
		return false;

	if (pBuilding->m_hBuilder().GetEntryIndex() == pLocal->entindex())
		return false;

	if (IsHelpTargetFailed(pBuilding->entindex()))
		return false;

	const int iNeed = GetHelpNeed(pBuilding);
	if (iNeed == HelpNeed_None)
		return false;

	const Vector vOrigin = pBuilding->GetAbsOrigin();
	const float flDist = vOrigin.DistTo(pLocal->GetAbsOrigin());
	if (flDist > kHelpMaxDistance)
		return false;

	bool bContested = false;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
	{
		auto pEnemy = pEntity->As<CTFPlayer>();
		if (!pEnemy->IsDormant() && pEnemy->IsAlive() && pEnemy->GetAbsOrigin().DistTo(vOrigin) < kHelpEnemyBuildingRange)
		{
			bContested = true;
			break;
		}
	}

	if (piNeed)
		*piNeed = iNeed;
	if (pbContested)
		*pbContested = bContested;
	return true;
}

CBaseObject* CNavBotEngineer::GetHelpBuilding(CTFPlayer* pLocal)
{
	if (m_iHelpTarget <= 0)
		return nullptr;

	auto pClientEntity = I::ClientEntityList->GetClientEntity(m_iHelpTarget);
	auto pEntity = pClientEntity ? pClientEntity->As<CBaseEntity>() : nullptr;
	if (!pEntity || !pEntity->IsBuilding() || pEntity->m_iTeamNum() != pLocal->m_iTeamNum())
		return nullptr;

	auto pBuilding = pEntity->As<CBaseObject>();
	return IsHelpCandidate(pLocal, pBuilding) ? pBuilding : nullptr;
}

void CNavBotEngineer::RefreshHelpTarget(CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy)
{
	if (!CanHelpFriendlies(pLocal, tClosestEnemy))
	{
		ReleaseHelp();
		return;
	}

	const float flCurTime = I::GlobalVars->curtime;
	if (m_iHelpTarget != -1)
	{
		if (auto pBuilding = GetHelpBuilding(pLocal))
		{
			m_flDistToHelpTarget = pBuilding->GetAbsOrigin().DistTo(pLocal->GetAbsOrigin());
			if (m_eTaskStage != EngineerTaskStageEnum::HelpBuilding)
				m_flHelpAcquireTime = m_flHelpProgressTime = flCurTime;
			return;
		}

		if (m_bHelpResupplying && flCurTime < m_flHelpSupplyRetryTime)
			return;

		ReleaseHelp();
	}

	if (!m_tHelpScan.Run(kHelpScanInterval))
		return;

	std::erase_if(m_vFailedHelpTargets, [flCurTime](const FailedHelp_t& tFailed) { return tFailed.m_flExpire <= flCurTime; });

	const Vector vLocalOrigin = pLocal->GetAbsOrigin();
	CBaseObject* pBest = nullptr;
	int iBestNeed = HelpNeed_None;
	float flBestScore = -FLT_MAX;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::BuildingTeam))
	{
		auto pBuilding = pEntity->As<CBaseObject>();
		int iNeed = HelpNeed_None;
		bool bContested = false;
		if (!IsHelpCandidate(pLocal, pBuilding, &iNeed, &bContested))
			continue;

		const float flDist = pBuilding->GetAbsOrigin().DistTo(vLocalOrigin);
		const float flScore = GetHelpPriority(iNeed, pBuilding, flDist, bContested);
		if (flScore <= flBestScore)
			continue;

		flBestScore = flScore;
		iBestNeed = iNeed;
		pBest = pBuilding;
	}

	CNavArea* pLocalArea = F::NavEngine.GetLocalNavArea();
	if (!pBest || !pLocalArea)
		return;

	if (F::NavEngine.GetPathCost(pLocalArea, F::NavEngine.FindClosestNavArea(pBest->GetAbsOrigin(), false)) == FLT_MAX)
	{
		ReleaseHelp();
		return;
	}

	m_iHelpTarget = pBest->entindex();
	m_flDistToHelpTarget = pBest->GetAbsOrigin().DistTo(vLocalOrigin);
	m_flHelpAcquireTime = m_flHelpProgressTime = flCurTime;
	m_bHelpReached = false;
	m_bHelpResupplying = NeedsMetal(iBestNeed) && !(iBestNeed & (HelpNeed_Construct | HelpNeed_Sapper)) && !pLocal->m_iMetalCount();
	m_flHelpSupplyRetryTime = flCurTime + kHelpSupplyRetryTime;
	InitializeHelpSnapshot(pBest);
}

void CNavBotEngineer::ReleaseHelp()
{
	if (m_bHelping && F::NavEngine.m_eCurrentPriority == PriorityListEnum::Engineer)
		F::NavEngine.CancelPath();
	if (m_bHelpResupplying)
		F::NavEngine.CancelPathIf(PriorityListEnum::GetAmmo);

	if (m_eTaskStage == EngineerTaskStageEnum::HelpBuilding)
		m_eTaskStage = EngineerTaskStageEnum::None;

	m_iHelpTarget = -1;
	m_bHelping = false;
	m_bHelpReached = false;
	m_bHelpResupplying = false;
	m_bHelpHadSapper = false;
	m_flHelpSupplyRetryTime = 0.f;
	m_flDistToHelpTarget = FLT_MAX;
}

bool CNavBotEngineer::HelpFriendlyBuilding(CUserCmd* pCmd, CTFPlayer* pLocal)
{
	auto pBuilding = GetHelpBuilding(pLocal);
	if (!pBuilding)
	{
		ReleaseHelp();
		m_eTaskStage = EngineerTaskStageEnum::None;
		return false;
	}

	const float flCurTime = I::GlobalVars->curtime;
	const int iNeed = GetHelpNeed(pBuilding);
	if (iNeed == HelpNeed_None)
	{
		ReleaseHelp();
		return false;
	}

	const bool bNeedsSupply = NeedsMetal(iNeed) && !(iNeed & (HelpNeed_Construct | HelpNeed_Sapper))
		&& (!pLocal->m_iMetalCount() || F::NavBotSupplies.IsRefillingMetal(pLocal));
	if (m_bHelpResupplying && !bNeedsSupply)
	{
		F::NavEngine.CancelPathIf(PriorityListEnum::GetAmmo);
		m_bHelpReached = false;
		m_flHelpAcquireTime = m_flHelpProgressTime = flCurTime;
	}
	m_bHelpResupplying = bNeedsSupply;

	if (m_bHelpReached && UpdateHelpProgress(pBuilding))
		m_flHelpProgressTime = flCurTime;
	else if (m_bHelpReached && flCurTime - m_flHelpProgressTime > kHelpProgressTimeout)
	{
		if (!bNeedsSupply)
		{
			MarkHelpTargetFailed(m_iHelpTarget, kHelpStallMemory);
			ReleaseHelp();
			return false;
		}

		m_bHelpResupplying = true;
		m_flHelpProgressTime = flCurTime;
	}

	if (m_bHelpResupplying)
	{
		m_eTaskStage = EngineerTaskStageEnum::None;
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		m_flHelpSupplyRetryTime = flCurTime + kHelpSupplyRetryTime;
		if (!F::NavBotSupplies.Run(pCmd, pLocal, GetSupplyEnum::Ammo | GetSupplyEnum::Forced))
		{
			MarkHelpTargetFailed(m_iHelpTarget, kHelpFailMemory);
			ReleaseHelp();
			return false;
		}
		return true;
	}

	if (!m_bHelpReached && flCurTime - m_flHelpAcquireTime > kHelpReachTimeout)
	{
		MarkHelpTargetFailed(m_iHelpTarget, kHelpFailMemory);
		ReleaseHelp();
		return false;
	}

	m_bHelping = true;
	if (SmackBuilding(pCmd, pLocal, pBuilding, true))
		return true;

	if (F::NavEngine.IsPriorityAllowed(PriorityListEnum::Engineer))
		MarkHelpTargetFailed(m_iHelpTarget, kHelpFailMemory);
	ReleaseHelp();
	return false;
}

bool CNavBotEngineer::GetFocusPoint(CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy, bool bDefensive, FocusPoint_t& tOut)
{
	const int iLocalIdx = pLocal->entindex();
	const int iLocalTeam = pLocal->m_iTeamNum();
	const int iEnemyTeam = iLocalTeam == TF_TEAM_RED ? TF_TEAM_BLUE : TF_TEAM_RED;
	const Vector vLocalOrigin = pLocal->GetAbsOrigin();

	bool bSet = false;
	FocusPoint_t tFocus{ bDefensive, false, I::GlobalVars->curtime };
	if (bDefensive)
	{
		const auto tFlag = F::FlagController.GetFlag(iLocalTeam);
		if (tFlag.m_pFlag && tFlag.m_pFlag->m_nType() == TF_FLAGTYPE_CTF && F::FlagController.GetSpawnPosition(iLocalTeam, tFocus.m_vPos))
		{
			bSet = true;
			tFocus.m_bIntel = true;
		}
		else if (auto pPayload = F::PLController.GetClosestPayload(vLocalOrigin, iEnemyTeam))
		{
			bSet = true;
			tFocus.m_bBack = true;
			tFocus.m_vPos = pPayload->GetAbsOrigin();
		}
		else if (auto pOwnPayload = F::PLController.GetClosestPayload(vLocalOrigin, iLocalTeam))
		{
			bSet = true;
			tFocus.m_bBack = true;
			tFocus.m_vPos = pOwnPayload->GetAbsOrigin();
		}
		else if (F::FlagController.GetSpawnPosition(iLocalTeam, tFocus.m_vPos)
			|| F::CPController.GetClosestControlPoint(vLocalOrigin, iEnemyTeam, tFocus.m_vPos)
			|| F::CPController.GetClosestControlPoint(vLocalOrigin, iLocalTeam, tFocus.m_vPos))
			bSet = true;
		else if (F::GameObjectiveController.GetBattleAnchor(iLocalTeam, tFocus.m_vPos))
			bSet = true;
		else if (tClosestEnemy.m_pPlayer && tClosestEnemy.m_iEntIdx > 0)
		{
			bSet = true;
			tFocus.m_vPos = tClosestEnemy.m_vOrigin;
			tFocus.m_bBack = true;
		}
	}
	else if (auto pPayload = F::PLController.GetClosestPayload(vLocalOrigin, iLocalTeam))
	{
		bSet = true;
		tFocus.m_vPos = pPayload->GetAbsOrigin();
	}
	else if (F::CPController.GetClosestControlPoint(vLocalOrigin, iLocalTeam, tFocus.m_vPos)
		|| F::CPController.GetClosestControlPoint(vLocalOrigin, iEnemyTeam, tFocus.m_vPos)
		|| F::FlagController.GetPosition(iEnemyTeam, tFocus.m_vPos)
		|| F::GameObjectiveController.GetBattleAnchor(iLocalTeam, tFocus.m_vPos))
		bSet = true;
	else if (tClosestEnemy.m_pPlayer && tClosestEnemy.m_iEntIdx > 0)
	{
		bSet = true;
		tFocus.m_vPos = tClosestEnemy.m_vOrigin;
	}

	if (!bSet)
		tFocus.m_vPos = vLocalOrigin;

	tFocus.m_pArea = F::NavEngine.FindClosestNavArea(tFocus.m_vPos, false);
	if (!tFocus.m_pArea)
		return false;

	auto vTeammates = H::Entities.GetGroup(EntityEnum::PlayerTeam);
	if (tFocus.m_bBack && vTeammates.size() > 1)
	{
		std::vector<std::pair<CTFPlayer*, float>> vTeammatesSorted;
		for (auto pTeammate : vTeammates)
		{
			const int iTeammateIdx = pTeammate->entindex();
			if (iTeammateIdx == iLocalIdx)
				continue;

			Vector vOrigin;
			if (!F::BotUtils.GetDormantOrigin(iTeammateIdx, &vOrigin))
				continue;

			const float flDist = vOrigin.DistTo(tFocus.m_vPos);
			if (flDist > 1200.f)
				continue;

			vTeammatesSorted.emplace_back(pTeammate->As<CTFPlayer>(), flDist);
		}

		if (vTeammatesSorted.empty())
		{
			tOut = tFocus;
			return true;
		}

		std::sort(vTeammatesSorted.begin(), vTeammatesSorted.end(), [](const std::pair<CTFPlayer*, float>& a, const std::pair<CTFPlayer*, float>& b) -> bool
			{
				return a.second < b.second;
			});

		std::vector<float> vFocusCost;
		const bool bHasFocusCost = F::NavEngine.GetPathCostField(tFocus.m_pArea, vFocusCost, 3500.f);

		Vector vTeammateSum = {};
		int iTeammatesOnFocusPoint = 0;
		for (auto pTeammate : vTeammatesSorted | std::views::keys)
		{
			const Vector vMateOrigin = pTeammate->GetAbsOrigin();
			auto pTempArea = F::NavEngine.FindClosestNavArea(vMateOrigin, false);
			if (!pTempArea || (bHasFocusCost && F::NavEngine.GetFieldCost(vFocusCost, pTempArea) > 3500.f))
				continue;

			vTeammateSum += vMateOrigin;
			iTeammatesOnFocusPoint++;
		}
		if (iTeammatesOnFocusPoint)
		{
			const Vector vBlended = tFocus.m_vPos * 0.70f + (vTeammateSum / static_cast<float>(iTeammatesOnFocusPoint)) * 0.30f;
			if (auto pBlendedArea = F::NavEngine.FindClosestNavArea(vBlended, false))
			{
				if (!bHasFocusCost || F::NavEngine.GetFieldCost(vFocusCost, pBlendedArea) <= 3500.f)
				{
					tFocus.m_pArea = pBlendedArea;
					tFocus.m_vPos = vBlended;
				}
			}
		}
	}

	tOut = tFocus;
	return true;
}

void CNavBotEngineer::RefreshBuildingSpots(CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy, bool bForce)
{
	if (!IsEngieMode(pLocal))
		return;

	const bool bHasGunslinger = G::SavedDefIndexes[SLOT_MELEE] == Engi_t_TheGunslinger;
	if (!bForce && !m_bBuildScanPending && !m_tRefreshBuildingSpots.Check(bHasGunslinger ? 1.f : 4.f))
		return;
	m_bBuildScanPending = false;
	m_tRefreshBuildingSpots.Update();

	m_vBuildingSpots.clear();
	std::erase_if(m_vFailedSpots, [](const FailedSpot_t& tFailed) { return tFailed.m_flExpire <= I::GlobalVars->curtime; });

	FocusPoint_t tFocus;
	if (!GetFocusPoint(pLocal, tClosestEnemy, !bHasGunslinger, tFocus))
	{
		m_bBuildScanPending = true;
		return;
	}

	if (tFocus.m_bIntel && !m_tCurrentFocusPoint.m_bIntel && m_eTaskStage == EngineerTaskStageEnum::BuildSentry)
	{
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		m_tCurrentBuildingSpot = {};
		m_iBuildAttempts = 0;
		m_bBuildApproachPathAttempted = false;
	}
	m_tCurrentFocusPoint = tFocus;

	std::vector<CTFPlayer*> vEnemies;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerEnemy))
	{
		auto pPlayer = pEntity->As<CTFPlayer>();
		if (pPlayer->IsDormant() || !pPlayer->IsAlive())
			continue;
		vEnemies.push_back(pPlayer);
	}

	std::vector<Vector> vAmmoOrigins;
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PickupAmmo))
	{
		if (pEntity && !pEntity->IsDormant())
			vAmmoOrigins.push_back(pEntity->GetAbsOrigin());
	}

	auto pNavMap = F::NavEngine.GetNavMap();
	if (!pNavMap)
	{
		m_bBuildScanPending = true;
		return;
	}

	CNavArea* pLocalArea = F::NavEngine.GetLocalNavArea();
	if (!pLocalArea)
		pLocalArea = F::NavEngine.GetPathStartArea(pLocal, pLocal->GetAbsOrigin());

	std::vector<CNavArea*> vAreas;
	pNavMap->CollectAreasAround(tFocus.m_vPos, 1800.f, vAreas);
	const auto tPolicy = NavPolicy::Snapshot(pLocal->m_iTeamNum());
	std::erase_if(vAreas, [&](CNavArea* pArea)
		{
			if (!pArea || pArea->m_iTFAttributeFlags & (TF_NAV_SPAWN_ROOM_ANY | TF_NAV_SPAWN_ROOM_EXIT)
				|| pArea->m_vCenter.DistTo(tFocus.m_vPos) > 1600.f
				|| !NavPolicy::IsAreaTraversable(*pArea, tPolicy) || !std::isfinite(F::Hazards.GetCost(pArea)))
				return true;
			const bool bSentrySpot = (pArea->m_iTFAttributeFlags & TF_NAV_SENTRY_SPOT) != 0;
			const bool bInSentryRange = pArea->m_vCenter.DistTo(tFocus.m_vPos) <= (bHasGunslinger ? 1050.f : 1200.f);
			const bool bHasGoodCover = std::any_of(pArea->m_vHidingSpots.begin(), pArea->m_vHidingSpots.end(),
				[](const auto& tSpot) { return tSpot.HasGoodCover(); });
			return !tFocus.m_bIntel && !bSentrySpot && !bInSentryRange && !bHasGoodCover;
		});
	if (vAreas.empty())
		return;
	std::vector<float> vFocusCost;
	const bool bHasFocusCost = !tFocus.m_bIntel && tFocus.m_pArea && F::NavEngine.GetPathCostField(tFocus.m_pArea, vFocusCost, 4000.f);
	std::vector<float> vLocalCost;
	const float flLocalToFocus = pLocalArea ? pLocalArea->m_vCenter.DistTo(tFocus.m_vPos) : pLocal->GetAbsOrigin().DistTo(tFocus.m_vPos);
	const float flMaxLocalPathCost = std::max(12000.f, (flLocalToFocus + 1800.f) * 4.f);
	const bool bHasLocalCost = pLocalArea && F::NavEngine.GetPathCostField(pLocalArea, vLocalCost, flMaxLocalPathCost, &vAreas);

	Vector vOwnSpawn = {};
	const bool bHasOwnSpawn = ObjectiveUtils::GetTeamSpawnCenter(pLocal->m_iTeamNum(), vOwnSpawn);
	const Vector vFocusToSpawn = bHasOwnSpawn ? NavJobUtils::NormalizePlanar(vOwnSpawn - tFocus.m_vPos) : Vector{};
	const Vector vLocalOrigin = pLocal->GetAbsOrigin();
	const bool bFocusIsLocal = tFocus.m_vPos.DistToSqr(vLocalOrigin) < 16.f;

	struct BuildCandidate_t
	{
		Vector m_vPos = {};
		float m_flCost = 0.f;
	};
	std::vector<BuildCandidate_t> vCandidates;

	for (CNavArea* pArea : vAreas)
	{
		if (bHasFocusCost && F::NavEngine.GetFieldCost(vFocusCost, pArea) > 4000.f)
			continue;

		const float flLocalPath = bHasLocalCost ? F::NavEngine.GetFieldCost(vLocalCost, pArea) : pArea->m_vCenter.DistTo(vLocalOrigin);
		if (!std::isfinite(flLocalPath) || flLocalPath >= FLT_MAX * 0.5f)
			continue;

		auto AddSpot = [&](const Vector& vPos, float flBonus = 0.f)
			{
				if (IsBuildSpotFailed(vPos))
					return;

				const float flDistToFocus = vPos.DistTo(tFocus.m_vPos);
				const float flHazard = F::Hazards.GetCost(pArea);
				if (!std::isfinite(flHazard))
					return;

				const float flPreferredFocusDistance = tFocus.m_bIntel ? 220.f : (bFocusIsLocal ? 180.f : (bHasGunslinger ? 500.f : 720.f));
				float flCost = std::fabs(flDistToFocus - flPreferredFocusDistance) * (tFocus.m_bIntel ? 2.f : 0.9f)
					+ std::min(flLocalPath, 8000.f) * 0.15f
					+ flHazard * 2.5f - flBonus;

				if (tFocus.m_bIntel)
				{
					if (flDistToFocus < 96.f)
						flCost += (96.f - flDistToFocus) * 3.f;
					if (flDistToFocus > 450.f)
						flCost += (flDistToFocus - 450.f) * 3.f;
				}
				else if (!bFocusIsLocal)
				{
					if (flDistToFocus < 260.f)
						flCost += (260.f - flDistToFocus) * 1.8f;
					if (flDistToFocus > kSentryMaxRange)
						flCost += 650.f + (flDistToFocus - kSentryMaxRange);
				}

				if (!vFocusToSpawn.IsZero())
				{
					const Vector vDir = NavJobUtils::NormalizePlanar(vPos - tFocus.m_vPos);
					const float flSideDot = vDir.Dot(vFocusToSpawn);
					if (!bHasGunslinger)
						flCost -= flSideDot * (tFocus.m_bIntel ? 100.f : 260.f);
					else
						flCost -= flSideDot * 80.f;
				}

				const float flDz = vPos.z - tFocus.m_vPos.z;
				if (flDz > 0.f)
					flCost -= std::min(flDz, 220.f) * 0.6f;
				else if (flDz < -140.f)
					flCost += 350.f;

				for (auto pEnemy : vEnemies)
				{
					if (pEnemy->GetAbsOrigin().DistTo(vPos) < 600.f)
					{
						flCost += 2500.f;
						break;
					}
				}

				for (const auto& vAmmo : vAmmoOrigins)
				{
					if (vAmmo.DistToSqr(vPos) <= 500.f * 500.f)
					{
						flCost -= 120.f;
						break;
					}
				}

				if (pArea->m_iTFAttributeFlags & TF_NAV_SENTRY_SPOT)
					flCost -= tFocus.m_bIntel ? 100.f : 320.f;
				if (pArea->m_iTFAttributeFlags & TF_NAV_CONTROL_POINT)
					flCost += 450.f;

				vCandidates.push_back({ vPos, flCost });
			};

		const bool bSentrySpot = (pArea->m_iTFAttributeFlags & TF_NAV_SENTRY_SPOT) != 0;
		const bool bInSentryRange = pArea->m_vCenter.DistTo(tFocus.m_vPos) <= (bHasGunslinger ? 1050.f : 1200.f);
		if (bSentrySpot || bInSentryRange)
			AddSpot(pArea->m_vCenter, bSentrySpot ? (tFocus.m_bIntel ? 60.f : 220.f) : 0.f);

		if (tFocus.m_bIntel)
		{
			const Vector vNear = pArea->GetNearestPoint(Vec2(tFocus.m_vPos.x, tFocus.m_vPos.y));
			if (vNear.DistToSqr(pArea->m_vCenter) > 64.f * 64.f)
				AddSpot(vNear);
		}

		for (auto& tHidingSpot : pArea->m_vHidingSpots)
		{
			if (tHidingSpot.HasGoodCover())
				AddSpot(tHidingSpot.m_vPos, 120.f);
		}
	}

	std::sort(vCandidates.begin(), vCandidates.end(),
		[](const BuildCandidate_t& a, const BuildCandidate_t& b) -> bool
		{
			return a.m_flCost < b.m_flCost;
		});

	const size_t nTraceCandidates = std::min<size_t>(vCandidates.size(), 96);
	for (size_t i = 0; i < nTraceCandidates && m_vBuildingSpots.size() < 48; ++i)
	{
		const auto& tCandidate = vCandidates[i];
		if (CanBuildAtPosition(pLocal, tCandidate.m_vPos))
		{
			const bool bCoversFocus = bFocusIsLocal
				|| F::NavEngine.IsVectorVisibleNavigation(tCandidate.m_vPos + Vector(0, 0, 50.f), tFocus.m_vPos + Vector(0, 0, 48.f))
				|| F::NavEngine.IsVectorVisibleNavigation(tCandidate.m_vPos + Vector(0, 0, 50.f), tFocus.m_vPos + Vector(0, 0, 20.f));
			m_vBuildingSpots.emplace_back(tCandidate.m_flCost + (bCoversFocus ? 0.f : (tFocus.m_bIntel ? 2000.f : 650.f)), tCandidate.m_vPos);
		}
	}
	std::sort(m_vBuildingSpots.begin(), m_vBuildingSpots.end(),
		[](const BuildingSpot_t& a, const BuildingSpot_t& b) { return a.m_flCost < b.m_flCost; });
}

void CNavBotEngineer::RefreshLocalBuildings(CTFPlayer* pLocal)
{
	if (!IsEngieMode(pLocal))
	{
		m_pMySentryGun = nullptr;
		m_pMyDispenser = nullptr;
		m_pMyTeleporterEntrance = nullptr;
		m_pMyTeleporterExit = nullptr;
		m_flDistToSentry = FLT_MAX;
		m_flDistToDispenser = FLT_MAX;
		m_iLastSentryHealth = 0;
		m_iLastDispenserHealth = 0;
		m_iLastTeleEntranceHealth = 0;
		m_iLastTeleExitHealth = 0;
		m_flLastBuildingDamageTime = -FLT_MAX;
		m_iDamagedBuildingIdx = -1;
		m_eTaskStage = EngineerTaskStageEnum::None;
		m_bBuildScanPending = true;
		m_bBuildApproachPathAttempted = false;
		m_bDispenserSpotUnavailable = false;
		m_tCurrentBuildingSpot = {};
		m_tCurrentFocusPoint = {};
		m_vBuildingSpots.clear();
		ReleaseHelp();
		return;
	}

	auto pSentry = pLocal->GetObjectOfType(OBJ_SENTRYGUN);
	auto pDispenser = pLocal->GetObjectOfType(OBJ_DISPENSER);
	auto pTeleEntrance = pLocal->GetObjectOfType(OBJ_TELEPORTER, 0);
	auto pTeleExit = pLocal->GetObjectOfType(OBJ_TELEPORTER, 1);

	m_pMySentryGun = pSentry ? pSentry->As<CObjectSentrygun>() : nullptr;
	m_pMyDispenser = pDispenser ? pDispenser->As<CObjectDispenser>() : nullptr;
	m_pMyTeleporterEntrance = pTeleEntrance ? pTeleEntrance->As<CObjectTeleporter>() : nullptr;
	m_pMyTeleporterExit = pTeleExit ? pTeleExit->As<CObjectTeleporter>() : nullptr;

	const Vector vOrigin = pLocal->GetAbsOrigin();
	m_flDistToSentry = m_pMySentryGun ? m_pMySentryGun->GetAbsOrigin().DistTo(vOrigin) : FLT_MAX;
	m_flDistToDispenser = m_pMyDispenser ? m_pMyDispenser->GetAbsOrigin().DistTo(vOrigin) : FLT_MAX;

	const float flCurTime = I::GlobalVars->curtime;
	auto CheckDamage = [&](CBaseObject* pBuilding, int& iLastHealth)
		{
			if (!IsValidBuilding(pBuilding))
			{
				iLastHealth = 0;
				return;
			}
			const int iHealth = pBuilding->m_iHealth();
			if ((iLastHealth > 0 && iHealth < iLastHealth && !pBuilding->m_bBuilding()) || pBuilding->m_bHasSapper())
			{
				m_flLastBuildingDamageTime = flCurTime;
				m_iDamagedBuildingIdx = pBuilding->entindex();
			}
			iLastHealth = iHealth;
		};

	CheckDamage(m_pMySentryGun, m_iLastSentryHealth);
	CheckDamage(m_pMyDispenser, m_iLastDispenserHealth);
	CheckDamage(m_pMyTeleporterEntrance, m_iLastTeleEntranceHealth);
	CheckDamage(m_pMyTeleporterExit, m_iLastTeleExitHealth);
}

void CNavBotEngineer::Reset()
{
	m_pMySentryGun = nullptr;
	m_pMyDispenser = nullptr;
	m_pMyTeleporterEntrance = nullptr;
	m_pMyTeleporterExit = nullptr;
	m_flDistToSentry = FLT_MAX;
	m_flDistToDispenser = FLT_MAX;
	m_flDistToHelpTarget = FLT_MAX;
	m_iLastSentryHealth = 0;
	m_iLastDispenserHealth = 0;
	m_iLastTeleEntranceHealth = 0;
	m_iLastTeleExitHealth = 0;
	m_flLastBuildingDamageTime = -FLT_MAX;
	m_iDamagedBuildingIdx = -1;
	m_iBuildAttempts = 0;
	m_bBuildScanPending = true;
	m_bBuildApproachPathAttempted = false;
	m_bDispenserSpotUnavailable = false;
	m_vBuildingSpots.clear();
	m_vFailedSpots.clear();
	m_vFailedHelpTargets.clear();
	m_tCurrentBuildingSpot = {};
	m_tCurrentFocusPoint = {};
	m_iHelpTarget = -1;
	m_bHelping = false;
	m_bHelpReached = false;
	m_bHelpResupplying = false;
	m_bHelpHadSapper = false;
	m_flHelpAcquireTime = 0.f;
	m_flHelpProgressTime = 0.f;
	m_flHelpHealth = 0.f;
	m_flHelpConstructed = 0.f;
	m_iHelpUpgradeLevel = 0;
	m_iHelpUpgradeMetal = 0;
	m_iHelpAmmoShells = 0;
	m_iHelpAmmoRockets = 0;
	m_flHelpSupplyRetryTime = 0.f;
	m_eTaskStage = EngineerTaskStageEnum::None;
	m_tWaitUntilPath = Timer();
	m_tBuildRotation = Timer();
	m_tBuildAttempt = Timer();
	m_tBuildCommand = Timer();
	m_tRefreshBuildingSpots = Timer();
	m_tDispenserSpotRetry = Timer();
	m_tBuildingCheck = Timer();
	m_tHelpScan = Timer();
}

bool CNavBotEngineer::IsEngieMode(CTFPlayer* pLocal)
{
	return NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::AutoEngie) &&
		pLocal && pLocal->IsAlive() && pLocal->m_iClass() == TF_CLASS_ENGINEER;
}

bool CNavBotEngineer::ShouldBuildDispenserFirst()
{
	if (IsValidBuilding(m_pMyDispenser) && !m_pMyDispenser->m_bPlacing())
		m_bDispenserSpotUnavailable = false;
	if (m_bDispenserSpotUnavailable)
	{
		const bool bMaintainingSentry = m_eTaskStage == EngineerTaskStageEnum::SmackSentry
			&& IsValidBuilding(m_pMySentryGun) && BuildingNeedsToBeSmacked(m_pMySentryGun);
		if (!m_tDispenserSpotRetry.Check(1.5f) || bMaintainingSentry)
			return false;
		m_bDispenserSpotUnavailable = false;
	}

	return G::SavedDefIndexes[SLOT_MELEE] != Engi_t_TheGunslinger
		&& IsValidBuilding(m_pMySentryGun) && !m_pMySentryGun->m_bBuilding() && !m_pMySentryGun->m_bHasSapper()
		&& m_pMySentryGun->m_iHealth() > m_pMySentryGun->m_iMaxHealth() * 0.8f
		&& (!m_pMyDispenser || m_pMyDispenser->m_bPlacing());
}

CBaseObject* CNavBotEngineer::SelectDefenseWork(CTFPlayer* pLocal, CTFPlayer** ppThreat, bool* pbNeedWrench, float* pflScore)
{
	if (ppThreat)
		*ppThreat = nullptr;
	if (pbNeedWrench)
		*pbNeedWrench = false;
	if (pflScore)
		*pflScore = 0.f;

	if (!IsEngieMode(pLocal) || pLocal->m_bCarryingObject())
		return nullptr;

	const bool bHasGunslinger = G::SavedDefIndexes[SLOT_MELEE] == Engi_t_TheGunslinger;
	const bool bBuildDispenserFirst = ShouldBuildDispenserFirst();
	const float flCurTime = I::GlobalVars->curtime;
	const bool bRecentlyDamaged = flCurTime - m_flLastBuildingDamageTime < kRecentDamageWindow;
	const Vector vLocal = pLocal->GetAbsOrigin();

	CBaseObject* aBuildings[4] = { m_pMySentryGun, m_pMyDispenser, m_pMyTeleporterExit, m_pMyTeleporterEntrance };
	CBaseObject* pBestBuilding = nullptr;
	CTFPlayer* pBestThreat = nullptr;
	bool bBestWrench = false;
	float flBestScore = 0.f;

	for (CBaseObject* pBuilding : aBuildings)
	{
		if (!IsValidBuilding(pBuilding))
			continue;

		const float flDist = pBuilding->GetAbsOrigin().DistTo(vLocal);
		const bool bIsSentry = pBuilding == m_pMySentryGun;
		if (bHasGunslinger && bIsSentry && flDist > 1200.f && !pBuilding->m_bHasSapper())
			continue;
		if (pBuilding->GetClassID() == ETFClassID::CObjectTeleporter && flDist > 1200.f && !pBuilding->m_bHasSapper())
			continue;

		CTFPlayer* pThreat = FindBuildingThreat(pLocal, pBuilding);
		const bool bSapped = pBuilding->m_bHasSapper();
		const bool bBuilding = pBuilding->m_bBuilding();
		const bool bNeedsWrench = BuildingNeedsToBeSmacked(pBuilding);
		const bool bUnderAttack = (bRecentlyDamaged && m_iDamagedBuildingIdx == pBuilding->entindex())
			|| (pBuilding->m_iHealth() < pBuilding->m_iMaxHealth() && pThreat != nullptr);
		const bool bLowHealth = pBuilding->m_iHealth() <= pBuilding->m_iMaxHealth() * 0.85f;
		const bool bHasRescueRanger = G::SavedWepIds[SLOT_PRIMARY] == TF_WEAPON_SHOTGUN_BUILDING_RESCUE && G::AmmoInSlot[SLOT_PRIMARY].m_iClip > 0;
		const bool bCanHeal = pLocal->m_iMetalCount() > 0 || bHasRescueRanger;

		float flScore = 0.f;
		bool bWrench = false;
		if (bSapped)
		{
			flScore = bIsSentry ? 1140.f : 1100.f;
			bWrench = true;
		}
		else if (pThreat && bLowHealth && bCanHeal && !bHasGunslinger)
		{
			flScore = bIsSentry ? 1085.f : 1045.f;
			bWrench = true;
		}
		else if (pThreat || bUnderAttack)
		{
			flScore = bIsSentry ? 1055.f : 1015.f;
			bWrench = false;
		}
		else if (bBuilding && (!bHasGunslinger || flDist <= 400.f))
		{
			flScore = bIsSentry ? 1045.f : 990.f;
			bWrench = true;
		}
		else if (bNeedsWrench && (!bHasGunslinger || !bIsSentry || flDist <= 300.f))
		{
			flScore = bIsSentry ? (bBuildDispenserFirst ? 980.f : 1020.f) : (bBuildDispenserFirst ? 920.f : 960.f);
			if (pBuilding->GetClassID() == ETFClassID::CObjectTeleporter)
				flScore = 910.f;
			bWrench = true;
		}

		if (flScore > flBestScore)
		{
			flBestScore = flScore;
			pBestBuilding = pBuilding;
			pBestThreat = pThreat;
			bBestWrench = bWrench;
		}
	}

	if (ppThreat)
		*ppThreat = pBestThreat;
	if (pbNeedWrench)
		*pbNeedWrench = bBestWrench;
	if (pflScore)
		*pflScore = flBestScore;
	return pBestBuilding;
}

float CNavBotEngineer::GetDefenseScore(CTFPlayer* pLocal)
{
	float flScore = 0.f;
	SelectDefenseWork(pLocal, nullptr, nullptr, &flScore);
	return flScore;
}

bool CNavBotEngineer::RunDefense(CUserCmd* pCmd, CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy)
{
	if (!IsEngieMode(pLocal))
		return false;

	if (auto pGround = pLocal->m_hGroundEntity().Get(); pGround && pGround->IsBuilding())
	{
		Vector vAway = NavJobUtils::NormalizePlanar(pLocal->GetAbsOrigin() - pGround->GetAbsOrigin());
		if (vAway.IsZero())
			vAway = { 1.f, 0.f, 0.f };
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		pCmd->buttons &= ~IN_JUMP;
		SDK::WalkTo(pCmd, pLocal, pLocal->GetAbsOrigin() + vAway * 100.f);
		return true;
	}

	CTFPlayer* pThreat = nullptr;
	bool bNeedWrench = false;
	CBaseObject* pBuilding = SelectDefenseWork(pLocal, &pThreat, &bNeedWrench, nullptr);
	if (!pBuilding)
		return false;

	const Vector vLocal = pLocal->GetAbsOrigin();
	const Vector vBuilding = pBuilding->GetAbsOrigin();
	const float flDistToBuilding = vLocal.DistTo(vBuilding);

	if (pBuilding->m_bHasSapper())
	{
		if (pThreat && pThreat->m_iClass() == TF_CLASS_SPY && pThreat->GetAbsOrigin().DistTo(vLocal) <= 180.f
			&& pBuilding->m_iHealth() > pBuilding->m_iMaxHealth() * 0.45f)
		{
			m_eTaskStage = EngineerTaskStageEnum::DefendBuildings;
			F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
			const int iSlot = PickCombatSlot(pLocal);
			if (F::BotUtils.m_iCurrentSlot != iSlot)
			{
				F::BotUtils.SetSlot(pLocal, iSlot, true);
				return true;
			}
			AimAtPoint(pCmd, pLocal, pThreat->entindex(), pThreat->GetCenter(), true);
			return true;
		}
		return SmackBuilding(pCmd, pLocal, pBuilding);
	}

	if (bNeedWrench)
	{
		if (pThreat && flDistToBuilding <= 260.f && pBuilding == m_pMySentryGun && !pBuilding->m_bBuilding())
		{
			Vector vBehind = NavJobUtils::NormalizePlanar(vBuilding - pThreat->GetAbsOrigin());
			if (!vBehind.IsZero() && !CanWrenchBuilding(pLocal, pBuilding))
			{
				m_eTaskStage = EngineerTaskStageEnum::HealBuildings;
				const Vector vTankPos = vBuilding + vBehind * 52.f;
				if (F::BotUtils.m_iCurrentSlot != SLOT_MELEE)
					F::BotUtils.SetSlot(pLocal, SLOT_MELEE, true);
				if (vLocal.DistTo(vTankPos) > 16.f)
				{
					F::NavEngine.m_eCurrentPriority = PriorityListEnum::Engineer;
					SDK::WalkTo(pCmd, pLocal, vTankPos);
					return true;
				}
			}
		}
		if (SmackBuilding(pCmd, pLocal, pBuilding))
		{
			if (pThreat)
				m_eTaskStage = EngineerTaskStageEnum::HealBuildings;
			return true;
		}
	}

	m_eTaskStage = EngineerTaskStageEnum::DefendBuildings;
	if (flDistToBuilding > 450.f)
	{
		Vector vGoal = vBuilding;
		if (pThreat)
		{
			Vector vBehind = NavJobUtils::NormalizePlanar(vBuilding - pThreat->GetAbsOrigin());
			if (!vBehind.IsZero())
				vGoal = vBuilding + vBehind * 90.f;
		}
		if (F::NavEngine.IsPathingFor(PriorityListEnum::Engineer) || F::NavEngine.NavTo(vGoal, PriorityListEnum::Engineer))
			return true;
	}

	if (pThreat)
	{
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		F::NavEngine.m_eCurrentPriority = PriorityListEnum::Engineer;

		const Vector vBehind = NavJobUtils::NormalizePlanar(vBuilding - pThreat->GetAbsOrigin());
		if (!vBehind.IsZero() && pBuilding == m_pMySentryGun)
		{
			const Vector vGuardPos = vBuilding + vBehind * 95.f;
			if (vLocal.DistTo(vGuardPos) > 48.f && vLocal.DistTo(pThreat->GetAbsOrigin()) < vBuilding.DistTo(pThreat->GetAbsOrigin()))
				SDK::WalkTo(pCmd, pLocal, vGuardPos);
		}

		const int iSlot = PickCombatSlot(pLocal);
		if (F::BotUtils.m_iCurrentSlot != iSlot)
		{
			F::BotUtils.SetSlot(pLocal, iSlot, true);
			return true;
		}

		if (F::NavEngine.IsVectorVisibleNavigation(pLocal->GetEyePosition(), pThreat->GetCenter()))
			AimAtPoint(pCmd, pLocal, pThreat->entindex(), pThreat->GetCenter(), true);
		else
			F::BotUtils.LookLegit(pLocal, pCmd, pThreat->GetCenter(), false, true);
		return true;
	}

	if (BuildingNeedsToBeSmacked(pBuilding))
		return SmackBuilding(pCmd, pLocal, pBuilding);

	return false;
}

bool CNavBotEngineer::Run(CUserCmd* pCmd, CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy)
{
	if (!IsEngieMode(pLocal))
	{
		m_eTaskStage = EngineerTaskStageEnum::None;
		return false;
	}

	if (auto pGround = pLocal->m_hGroundEntity().Get(); pGround && pGround->IsBuilding())
	{
		Vector vAway = NavJobUtils::NormalizePlanar(pLocal->GetAbsOrigin() - pGround->GetAbsOrigin());
		if (vAway.IsZero())
			vAway = { 1.f, 0.f, 0.f };
		F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
		F::NavEngine.CancelPathIf(PriorityListEnum::GetAmmo);
		pCmd->buttons &= ~IN_JUMP;
		SDK::WalkTo(pCmd, pLocal, pLocal->GetAbsOrigin() + vAway * 100.f);
		return true;
	}

	const bool bHasGunslinger = G::SavedDefIndexes[SLOT_MELEE] == Engi_t_TheGunslinger;
	if (pLocal->m_bCarryingObject())
	{
		if (m_pMyDispenser && (m_pMyDispenser->m_bCarried() || m_pMyDispenser->m_bPlacing()))
			return BuildBuilding(pCmd, pLocal, tClosestEnemy, true);
		if (m_pMySentryGun && (m_pMySentryGun->m_bCarried() || m_pMySentryGun->m_bPlacing()))
			return BuildBuilding(pCmd, pLocal, tClosestEnemy, false);
	}

	if (m_tBuildingCheck.Run(10.f))
	{
		if (!m_pMySentryGun || !m_pMyDispenser || (m_tCurrentFocusPoint.m_flTime != FLT_MAX && m_tCurrentFocusPoint.m_flTime + 60.f < I::GlobalVars->curtime))
		{
			RefreshBuildingSpots(pLocal, tClosestEnemy, true);

			if (!m_vBuildingSpots.empty())
			{
				const Vector vBestSpot = m_vBuildingSpots.front().m_vPos;
				const bool bDestroySentry = m_pMySentryGun && !m_pMySentryGun->m_bPlacing() && m_pMySentryGun->GetAbsOrigin().DistTo(vBestSpot) >= 3500.f;
				const bool bDestroyDispenser = m_pMyDispenser && !m_pMyDispenser->m_bPlacing() && m_pMyDispenser->GetAbsOrigin().DistTo(vBestSpot) >= 3500.f;
				if (bDestroySentry || bDestroyDispenser)
				{
					if (bDestroySentry)
						I::EngineClient->ClientCmd_Unrestricted("destroy 2");
					if (bDestroyDispenser)
						I::EngineClient->ClientCmd_Unrestricted("destroy 0");
					m_eTaskStage = EngineerTaskStageEnum::None;
					return true;
				}
			}
		}
	}

	if (m_pMySentryGun && !m_pMySentryGun->m_bPlacing())
	{
		if (bHasGunslinger)
		{
			if (m_flDistToSentry >= 1800.f)
			{
				I::EngineClient->ClientCmd_Unrestricted("destroy 2");
				m_eTaskStage = EngineerTaskStageEnum::None;
				return true;
			}
			if (m_flDistToSentry <= 800.f && (!m_pMyDispenser || m_pMyDispenser->m_bPlacing()))
				return BuildBuilding(pCmd, pLocal, tClosestEnemy, true);

			m_eTaskStage = EngineerTaskStageEnum::None;
			return false;
		}

		if (ShouldBuildDispenserFirst())
			return BuildBuilding(pCmd, pLocal, tClosestEnemy, true);

		if (BuildingNeedsToBeSmacked(m_pMySentryGun))
			return SmackBuilding(pCmd, pLocal, m_pMySentryGun);

		if (m_pMyDispenser && !m_pMyDispenser->m_bPlacing())
		{
			if (BuildingNeedsToBeSmacked(m_pMyDispenser))
				return SmackBuilding(pCmd, pLocal, m_pMyDispenser);

			if (HasHelpTarget() && HelpFriendlyBuilding(pCmd, pLocal))
				return true;

			m_eTaskStage = EngineerTaskStageEnum::None;
			Vector vHoldPos = m_pMySentryGun->GetAbsOrigin();
			if (m_tCurrentFocusPoint.m_flTime != FLT_MAX)
			{
				const Vector vBack = NavJobUtils::NormalizePlanar(m_pMySentryGun->GetAbsOrigin() - m_tCurrentFocusPoint.m_vPos);
				if (!vBack.IsZero())
					vHoldPos = m_pMySentryGun->GetAbsOrigin() + vBack * 110.f;
			}
			else if (m_pMyDispenser)
				vHoldPos = (m_pMySentryGun->GetAbsOrigin() + m_pMyDispenser->GetAbsOrigin()) * 0.5f;

			if (pLocal->GetAbsOrigin().DistTo(vHoldPos) > 220.f)
				return F::NavEngine.IsPathingFor(PriorityListEnum::Engineer)
					|| F::NavEngine.NavTo(vHoldPos, PriorityListEnum::Engineer);

			F::NavEngine.CancelPathIf(PriorityListEnum::Engineer);
			return true;
		}
		return BuildBuilding(pCmd, pLocal, tClosestEnemy, true);
	}

	return BuildBuilding(pCmd, pLocal, tClosestEnemy, false);
}
