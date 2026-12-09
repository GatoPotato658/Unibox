#pragma once

#include "../BotUtils.h"
#include "../NavEngine.h"
#include "../Hazards.h"
#include <optional>
#include <unordered_map>

struct NavBotJobResult_t
{
	bool m_bHasJob = false;
	bool m_bRunReload = false;
	bool m_bRunSafeReload = false;
};

struct NavAreaScore_t
{
	CNavArea* m_pArea = nullptr;
	float m_flScore = 0.f;
};

Enum(GetSupply,
	Health = 1 << 0,
	Ammo = 1 << 1,
	Forced = 1 << 2,
	LowPrio = 1 << 3
);

struct SupplyData_t
{
	bool m_bDispenser = false;
	float m_flRespawnTime = 0.f;
	Vector m_vOrigin = {};

	int m_iDispenserIdx = -1;
	int m_iDispenserLevel = 1;
	int m_iDispenserMetal = 0;
	int m_iCacheIndex = -1;
	bool m_bHealthCache = false;
};

struct CoverCache_t
{
	int m_iTick = 0;
	float m_flScore = 0.f;
};

Enum(EngineerTaskStage, None,
	BuildSentry, BuildDispenser,
	SmackSentry, SmackDispenser, SmackTeleporter,
	DefendBuildings, HealBuildings,
	HelpBuilding
)

struct BuildingSpot_t
{
	float m_flCost = FLT_MAX;
	Vector m_vPos = {};
};

struct FailedSpot_t
{
	Vector m_vPos = {};
	float m_flExpire = 0.f;
};

struct FailedHelp_t
{
	int m_iEntIdx = -1;
	float m_flExpire = 0.f;
};

struct FocusPoint_t
{
	bool m_bDefensive = false;
	bool m_bBack = false;
	float m_flTime = FLT_MAX;
	Vector m_vPos = {};
	CNavArea* m_pArea = nullptr;
	bool m_bIntel = false;
};

namespace NavJobUtils
{
	auto TryNavToAreaScores(std::vector<NavAreaScore_t>& vAreaScores, PriorityListEnum::PriorityListEnum ePriority, bool bLowestScoreFirst = true, size_t nMaxAttempts = 0) -> bool;

	inline bool IsSpawnArea(const CNavArea* pArea)
	{
		return pArea && (pArea->m_iTFAttributeFlags & TF_NAV_SPAWN_ROOM_ANY);
	}

	inline bool IsShortRangeClass(CTFPlayer* pLocal)
	{
		return pLocal->m_iClass() == TF_CLASS_SCOUT || pLocal->m_iClass() == TF_CLASS_PYRO;
	}

	bool IsBeingHealed(CTFPlayer* pLocal);

	inline float GetHealthFraction(CTFPlayer* pPlayer)
	{
		return static_cast<float>(pPlayer->m_iHealth()) / std::max(1, pPlayer->GetMaxHealth());
	}

	inline bool HasPreference(int iFlag)
	{
		return (Vars::Misc::Movement::NavBot::Preferences.Value & iFlag) != 0;
	}

	inline bool HasBlacklist(int iFlag)
	{
		return (Vars::Misc::Movement::NavBot::Blacklist.Value & iFlag) != 0;
	}

	inline Vector NormalizePlanar(Vector vDirection)
	{
		vDirection.z = 0.f;
		const float flLength = vDirection.Length();
		return flLength > 0.01f ? vDirection / flLength : Vector();
	}
}

namespace NavJobTuning
{
	inline constexpr float HEALTH_START = 0.50f;
	inline constexpr float HEALTH_START_LOW_PRIO = 0.74f;
	inline constexpr float HEALTH_START_NEARBY = 0.82f;
	inline constexpr float HEALTH_RESUME = 0.78f;
	inline constexpr float HEALTH_RESUME_LOW_PRIO = 0.86f;
	inline constexpr float HEALTH_RESUME_DISPENSER = 0.96f;

	inline constexpr float AMMO_START = 0.30f;
	inline constexpr float AMMO_START_LOW_PRIO = 0.55f;
	inline constexpr float AMMO_START_SECONDARY_LOW_PRIO = 0.35f;
	inline constexpr float AMMO_RESUME = 0.55f;
	inline constexpr float AMMO_RESUME_LOW_PRIO = 0.70f;
	inline constexpr float AMMO_RESUME_SECONDARY_LOW_PRIO = 0.55f;
	inline constexpr float AMMO_RESUME_DISPENSER = 0.95f;
}

namespace NavAreaUtils
{
	bool FindClosestHidingSpot(CNavArea* pArea, const Vector& vVischeckPoint, int iMaxDepth, std::pair<CNavArea*, int>& tOut, bool bVischeck = true, int iStartDepth = 0);
}

class CNavBotJobSystem
{
public:
	void RefreshSharedState(CTFPlayer* pLocal);
	auto Run(CUserCmd* pCmd, CTFPlayer* pLocal, CTFWeaponBase* pWeapon) -> NavBotJobResult_t;
	void Reset();

private:
	bool m_bDangerLatch = false;
	Timer m_tDangerCommit{};

	auto GetEscapeDangerScore(CTFPlayer* pLocal) -> float;
};

struct CapturePlan_t
{
	bool m_bGotTarget = false;
	bool m_bOverwrite = false;
	bool m_bWalkTo = false;
	Vector m_vTarget = {};
	std::wstring m_sStatus = L"";
};

class CNavBotCapture
{
private:
	Timer m_tCaptureClaimRefresh{};
	std::optional<int> m_iCurrentCapturePointIdx;
	std::optional<Vector> m_vCurrentCaptureSpot;
	std::optional<Vector> m_vCurrentCaptureCenter;
	std::optional<Vector> m_vLastClaimedCaptureSpot;

	Timer m_tCaptureTimer{};
	Timer m_tPlanRefresh{};
	CapturePlan_t m_tCachedPlan{};
	Vector m_vPreviousTarget = {};

public:
	bool m_bOverwriteCapture = false;
	bool m_bWalkTo = false;
	Vector m_vDebugTarget = {};
	float m_flDebugTargetExpire = 0.f;

	std::wstring m_sCaptureStatus = L"";

private:
	bool IsThreatPlayer(int iIndex);
	void ClaimCaptureSpot(const Vector& vSpot, int iPointIdx);
	void ReleaseCaptureSpotClaim();
	bool FindCoverNearPoint(const Vector& vPoint, float flRadius, Vector& vOut) const;
	bool GetObjectiveGoal(CTFPlayer* pLocal, int iOurTeam, int iEnemyTeam, Vector& vOut);
	bool GetCachedGoal(CTFPlayer* pLocal, bool (CNavBotCapture::*pfnGoal)(CTFPlayer*, Vector&), Vector& vOut);
	bool GetStagedPointGoal(CTFPlayer* pLocal, int iOurTeam, Vector& vOut);
	bool GetPlayerDestructionGoal(CTFPlayer* pLocal, Vector& vOut);
	bool GetRobotDestructionGoal(CTFPlayer* pLocal, Vector& vOut);
	bool GetZombieInfectionGoal(Vector& vOut);
	void LookAtObjective(CUserCmd* pCmd, CTFPlayer* pLocal, const Vec3& vTarget, bool bTargetValid);
	void HoldObjective(CUserCmd* pCmd, CTFPlayer* pLocal, const Vector& vTarget);

public:
	static bool CanCaptureObjective();
	bool GetPayloadGoal(const CHandle<CTFPlayer> hLocal, const Vector vLocalOrigin, int iOurTeam, Vector& vOut);
	bool GetTugOfWarGoal(CTFPlayer* pLocal, int iOurTeam, Vector& vOut);
	bool GetControlPointGoal(const Vector vLocalOrigin, int iOurTeam, Vector& vOut);
	bool GetCtfGoal(CTFPlayer* pLocal, int iOurTeam, int iEnemyTeam, Vector& vOut);
	bool GetPasstimeGoal(CTFPlayer* pLocal, int iOurTeam, int iEnemyTeam, Vector& vOut);
	bool GetDoomsdayGoal(CTFPlayer* pLocal, Vector& vOut);
	bool Run(CUserCmd* pCmd, CTFPlayer* pLocal, CTFWeaponBase* pWeapon);
	void Reset();
};

class CNavBotEngineer
{
private:
	int m_iBuildAttempts = 0;
	std::vector<BuildingSpot_t>  m_vBuildingSpots;
	FocusPoint_t m_tCurrentFocusPoint = {};
	std::vector<FailedSpot_t> m_vFailedSpots;
	bool m_bBuildScanPending = true;
	bool m_bBuildApproachPathAttempted = false;
	bool m_bDispenserSpotUnavailable = false;

	int m_iHelpTarget = -1;
	bool m_bHelping = false;
	bool m_bHelpReached = false;
	bool m_bHelpResupplying = false;
	bool m_bHelpHadSapper = false;
	float m_flHelpAcquireTime = 0.f;
	float m_flHelpProgressTime = 0.f;
	float m_flHelpHealth = 0.f;
	float m_flHelpConstructed = 0.f;
	int m_iHelpUpgradeLevel = 0;
	int m_iHelpUpgradeMetal = 0;
	int m_iHelpAmmoShells = 0;
	int m_iHelpAmmoRockets = 0;
	float m_flHelpSupplyRetryTime = 0.f;
	std::vector<FailedHelp_t> m_vFailedHelpTargets;

	int m_iLastSentryHealth = 0;
	int m_iLastDispenserHealth = 0;
	int m_iLastTeleEntranceHealth = 0;
	int m_iLastTeleExitHealth = 0;
	float m_flLastBuildingDamageTime = -FLT_MAX;
	int m_iDamagedBuildingIdx = -1;

	Timer m_tWaitUntilPath{};
	Timer m_tBuildRotation{};
	Timer m_tBuildAttempt{};
	Timer m_tBuildCommand{};
	Timer m_tRefreshBuildingSpots{};
	Timer m_tDispenserSpotRetry{};
	Timer m_tBuildingCheck{};
	Timer m_tHelpScan{};
private:
	bool IsBuildSpotFailed(const Vector& vPos) const;
	void MarkSpotFailed(const Vector& vPos);
	bool NavToBuildingSpot();
	bool BuildBuilding(CUserCmd* pCmd, CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy, bool bDispenser);
	bool SmackBuilding(CUserCmd* pCmd, CTFPlayer* pLocal, CBaseObject* pBuilding, bool bHelp = false);
	bool RescueBuilding(CUserCmd* pCmd, CTFPlayer* pLocal, CBaseObject* pBuilding);
	CBaseObject* SelectDefenseWork(CTFPlayer* pLocal, CTFPlayer** ppThreat, bool* pbNeedWrench, float* pflScore = nullptr);

	bool IsHelpTargetFailed(int iEntIdx) const;
	void MarkHelpTargetFailed(int iEntIdx, float flDuration);
	bool IsOwnSetupComplete(CTFPlayer* pLocal);
	int GetHelpNeed(CBaseObject* pBuilding);
	bool NeedsMetal(int iNeed) const;
	void InitializeHelpSnapshot(CBaseObject* pBuilding);
	bool UpdateHelpProgress(CBaseObject* pBuilding);
	bool CanHelpFriendlies(CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy);
	bool IsHelpCandidate(CTFPlayer* pLocal, CBaseObject* pBuilding, int* piNeed = nullptr, bool* pbContested = nullptr);
	CBaseObject* GetHelpBuilding(CTFPlayer* pLocal);
	bool HelpFriendlyBuilding(CUserCmd* pCmd, CTFPlayer* pLocal);

	bool GetFocusPoint(CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy, bool bDefensive, FocusPoint_t& tOut);
public:
	bool IsEngieMode(CTFPlayer* pLocal);
	bool ShouldBuildDispenserFirst();
	bool BuildingNeedsToBeSmacked(CBaseObject* pBuilding);
	float GetDefenseScore(CTFPlayer* pLocal);
	bool RunDefense(CUserCmd* pCmd, CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy);
	bool Run(CUserCmd* pCmd, CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy);

	void RefreshBuildingSpots(CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy, bool bForce = false);
	void RefreshLocalBuildings(CTFPlayer* pLocal);
	void RefreshHelpTarget(CTFPlayer* pLocal, ClosestEnemy_t& tClosestEnemy);
	bool HasHelpTarget() const { return m_iHelpTarget != -1; }
	int GetHelpTarget() const { return m_iHelpTarget; }
	const std::vector<BuildingSpot_t>& GetBuildingSpots() const { return m_vBuildingSpots; }
	const FocusPoint_t& GetCurrentFocusPoint() const { return m_tCurrentFocusPoint; }
	void ReleaseHelp();
	void Reset();

	BuildingSpot_t m_tCurrentBuildingSpot = {};
	CObjectSentrygun* m_pMySentryGun = nullptr;
	CObjectDispenser* m_pMyDispenser = nullptr;
	CObjectTeleporter* m_pMyTeleporterEntrance = nullptr;
	CObjectTeleporter* m_pMyTeleporterExit = nullptr;
	float m_flDistToSentry = FLT_MAX;
	float m_flDistToDispenser = FLT_MAX;
	float m_flDistToHelpTarget = FLT_MAX;

	EngineerTaskStageEnum::EngineerTaskStageEnum m_eTaskStage = EngineerTaskStageEnum::None;
};

struct DangerEval_t
{
	bool m_bShouldEscape = false;
	bool m_bHighDanger = false;
	bool m_bOutnumbered = false;
	float m_flScore = 0.f;
	float m_flRetreatHp = 0.45f;
	Vector m_vThreatOrigin = {};
	const Hazard_t* m_pHazard = nullptr;
};

class CNavBotDanger
{
private:
	CNavArea* m_pEscapeTargetArea = nullptr;
	Timer m_tEscapeRefresh{};
	CNavArea* m_pProjectileTargetArea = nullptr;
	int m_iSpawnExitAttempt = 0;
	Timer m_tEscapeRepath{};
	Timer m_tProjectileRepath{};
	Timer m_tSpawnEscape{};
public:
	std::wstring m_sDangerStatus = {};
public:
	static bool GetProjectileThreatRange(CBaseEntity* pEntity, int iLocalTeam, float& flOutRange);
	static bool ThreatensPosition(CBaseEntity* pEntity, int iLocalTeam, const Vector& vPos, float& flOutDist);
	bool EvaluateDanger(CTFPlayer* pLocal, DangerEval_t& tOut) const;
	bool EscapeDanger(CTFPlayer* pLocal);
	const Hazard_t* GetHazardAhead(CTFPlayer* pLocal) const;
	bool EscapeProjectiles(CTFPlayer* pLocal);
	bool EscapeSpawn(CTFPlayer* pLocal);
	void ResetSpawn();
};

class CNavBotSupplies
{
private:
	std::vector<SupplyData_t> m_vCachedHealthOrigins;
	std::vector<SupplyData_t> m_vCachedAmmoOrigins;
	std::vector<SupplyData_t> m_vTempDispensers;
	std::vector<SupplyData_t> m_vTempMain;

	bool m_bWasForce = false;
	bool m_bHasRememberedDispenser = false;
	int m_iRememberedDispenserIdx = -1;
	Vector m_vRememberedDispenser = {};
	PriorityListEnum::PriorityListEnum m_eHeldSupplyPriority = PriorityListEnum::None;
	PriorityListEnum::PriorityListEnum m_eActiveSupplyPriority = PriorityListEnum::None;
	int m_iHeldDispenserIdx = -1;
	int m_iHeldSupplyAmount = 0;
	float m_flHeldSupplyUpdate = 0.f;
	float m_flActiveSupplyUpdate = 0.f;
	float m_flHeldSupplyProgress = 0.f;
	int m_iFailedDispenserIdx = -1;
	float m_flFailedDispenserUntil = 0.f;
	Timer m_tStickyLock{};
	std::array<Timer, 4> m_aCooldowns{};
	Timer m_tRepathCooldown{};

	bool GetSuppliesData(CTFPlayer* pLocal, bool bAmmo);
	bool GetDispensersData(CTFPlayer* pLocal);
	bool GetRememberedDispenser(CTFPlayer* pLocal, SupplyData_t& tOut) const;

	bool HasNearbySupply(CTFPlayer* pLocal, bool bAmmo, float flMaxDist) const;
	bool ShouldSearchHealth(CTFPlayer* pLocal, bool bLowPrio = false) const;
	bool ShouldSearchAmmo(CTFPlayer* pLocal, bool bLowPrio = false) const;
	bool GetSupply(CUserCmd* pCmd, CTFPlayer* pLocal, Vector vLocalOrigin, SupplyData_t* pSupplyData, PriorityListEnum::PriorityListEnum ePriority);

	void UpdateTakenState();
public:
	bool Run(CUserCmd* pCmd, CTFPlayer* pLocal, int iFlags);
	float GetHealthNeed(CTFPlayer* pLocal, bool bLowPrio = false) const;
	float GetAmmoNeed(CTFPlayer* pLocal, bool bLowPrio = false) const;
	bool HasNearbyHealthPickup(CTFPlayer* pLocal, float flMaxDist = 450.f) const;
	bool HasNearbyAmmoPickup(CTFPlayer* pLocal, float flMaxDist = 450.f) const;
	bool IsResupplying(PriorityListEnum::PriorityListEnum ePriority) const;
	bool IsSupplyActive(PriorityListEnum::PriorityListEnum ePriority) const;
	bool IsRefillingMetal(CTFPlayer* pLocal) const;

	void AddCachedSupplyOrigin(Vector vOrigin, bool bHealth);
	void ResetCachedOrigins();
	void Reset();
};

class CNavBotGroup
{
private:
	bool GetFormationOffset(CTFPlayer* pLeader, int iPositionIndex, Vector& vOut);

	int m_iPositionInFormation = -1;
	float m_flFormationDistance = 120.0f;
	int m_iConsecutiveFailures = 0;
	Vector m_vLastTargetPos = {};
	Timer m_tUpdateFormationTimer{};
	Timer m_tFormationNavTimer{};
	std::vector<uint32_t> m_vLocalBotUserIds;
public:
	void UpdateLocalBots(CTFPlayer* pLocal);
	bool Run(CTFPlayer* pLocal);
	void Reset();
};

class CNavBotMelee
{
private:
	int m_iVisibilityTarget = -1;
	bool m_bTargetVisible = false;
	Timer m_tVisibility{};
	Timer m_tSpyMeleeCooldown{};
	Timer m_tMeleeCooldown{};
public:
	bool Run(CUserCmd* pCmd, CTFPlayer* pLocal, int iSlot, const ClosestEnemy_t& tClosestEnemy);
	void Reset();
};

class CNavBotReload
{
private:
	Timer m_tRunReloadCooldown{};
	Timer m_tSafeReloadCooldown{};
public:
	bool Run();
	bool RunSafe();
	int GetReloadWeaponSlot(CTFPlayer* pLocal, const ClosestEnemy_t& tClosestEnemy);
	bool HasTask() const { return G::Reloading || (m_iLastReloadSlot >= SLOT_PRIMARY && m_iLastReloadSlot <= SLOT_SECONDARY); }
	void Reset();

	int m_iLastReloadSlot = -1;
};

class CNavBotRoam
{
private:
	std::vector<CNavArea*> m_vVisitedAreas;

	CNavArea* m_pCurrentTargetArea = nullptr;
	CNavArea* m_pDefendSpotArea = nullptr;
	const void* m_pLastMap = nullptr;
	const void* m_pLastAreaData = nullptr;
	size_t m_nLastAreaCount = 0;

	Timer m_tRoamTimer{};
	Timer m_tVisitedAreasClear{};

	int m_iConsecutiveFails = 0;

	bool GetDefendTarget(CTFPlayer* pLocal, Vector& vOut);
	bool RunDefend(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, const Vector& vTarget);
public:
	bool Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon);
	void Reset();
	bool m_bDefending = false;
};

class CNavBotSnipe
{
private:
	Timer m_tSnipeCooldown{};
	Timer m_tInvalidTargetTimer{};

	bool IsAreaValidForSnipe(Vector vEntOrigin, Vector vAreaOrigin, float flMinDist);
	bool TryToSnipe(int iEntIdx, bool bShortRangeClass);
public:
	bool Run(CTFPlayer* pLocal);
	void Reset();

	int m_iTargetIdx = -1;
};

class CNavBotStayNear
{
private:
	Timer m_tCooldown{};
	Timer m_tInvalidTarget{};
	Timer m_tTargetSwitch{};
	std::unordered_map<uint64_t, CoverCache_t> mCoverCache{};
	int m_iLastFlankTarget = -1;
	float m_flFlankSide = 1.f;

	bool StayNearTarget(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, int iEntIndex);
	bool IsAreaValidForStayNear(Vector vEntOrigin, CNavArea* pArea, bool bFixLocalZ = true);
	bool IsStayNearTargetValid(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, int iEntIndex);
public:
	bool Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon);
	void Reset();

	int m_iStayNearTargetIdx = -1;
	std::wstring m_sFollowTargetName = {};
};

class CNavBotMVMSniper
{
private:
	enum class EState
	{
		ToEntrance,
		CampExit,
		CampDispenser
	};

	CBaseObject* FindClosestTeleporter(CTFPlayer* pLocal, int iObjectMode);
	CBaseObject* FindClosestDispenser(CTFPlayer* pLocal);
	bool CampAt(CUserCmd* pCmd, CTFPlayer* pLocal, CBaseEntity* pAnchor);

	EState m_eState = EState::ToEntrance;
	int m_iEntranceIdx = -1;
	int m_iCampIdx = -1;
	float m_flLastEntranceDist = FLT_MAX;
	float m_flOnEntranceSince = 0.f;
	float m_flScanClock = 0.f;
	float m_flPairClock = 0.f;

public:
	bool Run(CUserCmd* pCmd, CTFPlayer* pLocal);
	void Reset();
};

ADD_FEATURE(CNavBotCapture, NavBotCapture);
ADD_FEATURE(CNavBotEngineer, NavBotEngineer);
ADD_FEATURE(CNavBotDanger, NavBotDanger);
ADD_FEATURE(CNavBotSupplies, NavBotSupplies);
ADD_FEATURE(CNavBotGroup, NavBotGroup);
ADD_FEATURE(CNavBotMelee, NavBotMelee);
ADD_FEATURE(CNavBotReload, NavBotReload);
ADD_FEATURE(CNavBotRoam, NavBotRoam);
ADD_FEATURE(CNavBotSnipe, NavBotSnipe);
ADD_FEATURE(CNavBotStayNear, NavBotStayNear);
ADD_FEATURE(CNavBotMVMSniper, NavBotMVMSniper);
