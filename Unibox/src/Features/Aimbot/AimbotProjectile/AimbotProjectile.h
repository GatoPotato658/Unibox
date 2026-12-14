#pragma once
#include "../../../SDK/SDK.h"

#include "../AimbotGlobal/AimbotGlobal.h"
#include "../../Simulation/MovementSimulation/MovementSimulation.h"
#include "../../Simulation/ProjectileSimulation/ProjectileSimulation.h"
#include "ProjProfiler.h"

struct PasstimeGoalInfo;

Enum(PointFlags, None = 0, Regular = 1 << 0, Lob = 1 << 1)
Enum(PointType, Direct, Geometry, Air)
Enum(CalculateFlags, None = 0, TwoPass = 1 << 0, SetupClip = 1 << 1, AccountDrag = 1 << 2, LobAngle = 1 << 3, Accuracy = TwoPass | SetupClip | AccountDrag)
Enum(CalculateResult, Pending, Good, Time, Bad)
Enum(FlightCacheState, Untested, Failed, ImpactHit, Verified)
Enum(ZombiePhase, Idle, Charge, Windup, Burst, Tail)
Enum(PasstimePhase, Idle, Aim, Hold)
Enum(PasstimeKind, None, Goal, Pass)

struct Info_t
{
	CTFPlayer* m_pLocal = nullptr;
	CTFWeaponBase* m_pWeapon = nullptr;
	Target_t* m_pTarget = nullptr;
	CBaseEntity* m_pProjectile = nullptr;

	Vec3 m_vLocalEye = {};
	Vec3 m_vTargetEye = {};

	float m_flLatency = 0.f;
	Vec3 m_vHull = {};
	Vec3 m_vProjectileHull = {};
	Vec3 m_vOffset = {};
	Vec3 m_vAngFix = {};
	float m_flVelocity = 0.f;
	float m_flGravity = 0.f;
	float m_flLifetime = 60.f;
	float m_flRadius = 0.f;
	float m_flRadiusTime = 0.f;
	float m_flBoundsTime = 0.f;
	float m_flOffsetTime = 0.f;
	int m_iSplashRestrict = 0;
	int m_iArmTime = 0;
	bool m_bStickyRadiusRamp = false;
	bool m_bAirOnly = false;
	float m_flNormalOffset = 0.f;
	bool m_bIgnoreTiming = false;

	const SpecialProjectile_t* m_pSpecial = nullptr;
	Vec3 m_vVelAdd = {};
	float m_flSpawnDist = 0.f;
	float m_flSpawnHeight = 0.f;
	float m_flDrag = 0.f;
	float m_flLobDrag = 0.f;
	int m_iLaunchDelay = 0;
	int m_iPreRoll = 0;
};

struct ProjectileFlightTable_t
{
	struct Sample_t
	{
		float m_flReach = 0.f;
		float m_flDrop = 0.f;
	};
	static constexpr int MaxTicks = 192;
	static constexpr int Rows = 7;
	static constexpr float PitchStep = 25.f;
	Sample_t m_aSamples[Rows][MaxTicks + 1] = {};
	struct Key_t
	{
		uint32_t m_uType = 0;
		float m_flSpeed = 0.f;
		float m_flPitchFix = 0.f;
		float m_flGravity = 0.f;
		float m_flInterval = 0.f;
		float m_flUpRand = 0.f;
		float m_flRightRand = 0.f;
		int m_iAngYawRand = 0;
		bool m_bSpreadValid = false;
		bool m_bNoSpin = false;
		bool operator==(const Key_t&) const = default;
	} m_tKey = {};
	bool m_bValid = false;

	bool Prepare(const ProjectileInfo& tShot, const Info_t& tInfo);
	bool Solve(float flDist, float flHeight, bool bLob, float& flPitch, float& flTime) const;
};

#pragma pack(1)
struct Solution_t
{
	float m_flPitch = 0.f;
	float m_flYaw = 0.f;
	float m_flTime = 0.f;
	uint8_t m_iCalculated = CalculateResultEnum::Pending;
};
#pragma pack()

struct Setup_t
{
	Vec3 m_vPoint = {};
	uint8_t m_iType = PointTypeEnum::Geometry;
	bool m_bSeam = false;
	bool m_bSeamBlocked = false;
	Vec3 m_vSeamNormal = {};
};
struct Point_t
{
	Vec3 m_vPoint = {};
	Solution_t m_tSolution = {};
	uint8_t m_iType = PointTypeEnum::Direct;
	int m_iFlightTicks = 0;
	bool m_bStationaryTested = false;
	std::vector<Vec3> m_vPath = {};
	uint8_t m_iFlightState = FlightCacheStateEnum::Untested;
	int m_iCachedSimTime = -1;
	int m_iHitTick = -1;
	int m_iImpactTick = -1;
	Vec3 m_vImpactPos = {};
	Vec3 m_vImpactNormal = {};
	Vec3 m_vLaunchAng = {};
	bool m_bSeam = false;
	bool m_bSeamBlocked = false;
	Vec3 m_vSeamNormal = {};
};
struct SplashCandidate_t
{
	int m_iIndex = -1;
	float m_flDistSqr = 0.f;
};

struct SplashRanking_t
{
	std::vector<SplashCandidate_t> m_vPoints;
	bool m_bHasSeams = false;
};

struct Offset_t
{
	Vec3 m_vOffset;
	uint8_t m_iFlags;
	bool m_bHead = false;
};

template <typename K, typename V, size_t N>
struct FlatSmallMap_t
{
	std::array<std::pair<K, V>, N> m_aItems = {};
	uint8_t m_uSize = 0;

	using iterator = typename std::array<std::pair<K, V>, N>::iterator;
	using const_iterator = typename std::array<std::pair<K, V>, N>::const_iterator;

	iterator begin() { return m_aItems.begin(); }
	iterator end() { return m_aItems.begin() + m_uSize; }
	const_iterator begin() const { return m_aItems.begin(); }
	const_iterator end() const { return m_aItems.begin() + m_uSize; }
	bool empty() const { return m_uSize == 0; }
	size_t size() const { return m_uSize; }

	V& operator[](const K& key)
	{
		for (uint8_t i = 0; i < m_uSize; ++i)
		{
			if (m_aItems[i].first == key)
				return m_aItems[i].second;
		}
		auto& item = m_aItems[m_uSize++];
		item.first = key;
		item.second = V{};
		return item.second;
	}

	iterator erase(iterator it)
	{
		const size_t idx = size_t(it - m_aItems.begin());
		for (size_t i = idx + 1; i < m_uSize; ++i)
			m_aItems[i - 1] = std::move(m_aItems[i]);
		if (m_uSize > 0)
			--m_uSize;
		return m_aItems.begin() + idx;
	}
};

using Directs_t = FlatSmallMap_t<uint8_t, Offset_t, 3>;
using Splashes_t = std::vector<uint8_t>;

struct History_t
{
	Vec3 m_vOrigin;
	int m_iSimtime;
};
struct Direct_t : History_t
{
	float m_flPitch;
	float m_flYaw;
	float m_flTime;
	Vec3 m_vPoint;
	int m_iPriority;
	bool m_bHead = false;
};
struct Splash_t : History_t
{
	float m_flTimeTo;
};
using DirectHistory_t = FlatSmallMap_t<uint8_t, std::vector<Direct_t>, 2>;
using SplashHistory_t = FlatSmallMap_t<uint8_t, std::vector<Splash_t>, 2>;

struct PasstimePlan_t
{
	int m_iKind = PasstimeKindEnum::None;
	int m_iEntity = 0;
	Vec3 m_vAngle = {};
	Vec3 m_vPoint = {};
	float m_flTime = 0.f;
	int m_iTier = 0;
	float m_flKey1 = 0.f;
	float m_flKey2 = 0.f;
};

bool SolveLaunch(const Vec3& vDelta, float flSpeed, const Vec3& vAdd, float flGravity, bool bLob, Vec3& vOut, float& flTime, float flDrag = 0.f);

class CAimbotProjectile
{
private:
	Directs_t GetDirects();
	Splashes_t GetSplashes();
	void SetupSplashPoints(Vec3& vOrigin, std::vector<Setup_t>& vSplashPoints, uint8_t iFlags = CalculateFlagsEnum::None);
	std::vector<Point_t> SolveSplashPoints(Vec3 vOrigin, std::vector<Setup_t>& vSplashPoints, uint8_t iFlags = CalculateFlagsEnum::Accuracy);
	void GetSplashPoints(Vec3 vOrigin, const std::vector<Point_t>& vSplashPoints, int iSimTime, uint8_t iFlags, bool bFirst, float flLowestDistance, std::vector<SplashCandidate_t>& vOut, SplashRanking_t* pRanked = nullptr);

	void CalculateAngle(const Vec3& vLocalPos, const Vec3& vTargetPos, int iSimTime, Solution_t& tOut, uint8_t iFlags = CalculateFlagsEnum::Accuracy, int iTolerance = -1);
	const FireSetup_t& GetFireSetup(uint8_t iFlags);
	bool TestAngle(const Vec3& vPoint, const Vec3& vAngles, int iSimTime, uint8_t iType, uint8_t iFlags, bool bSecondTest = false);
	bool TestAngle(const Vec3& vPoint, const Vec3& vAngles, int iSimTime, uint8_t iType, uint8_t iFlags, bool bSecondTest, Point_t* pCache);

	bool HandlePoint(const Vec3& vOrigin, int iSimTime, float flPitch, float flYaw, float flTime, const Vec3& vPoint, uint8_t iType = PointTypeEnum::Direct, uint8_t iFlags = PointFlagsEnum::Regular, Point_t* pCache = nullptr);
	bool HandleDirect(DirectHistory_t& vDirectHistory);
	bool HandleSplash(SplashHistory_t& vSplashHistory);

	int CanHit(Target_t& tTarget, CTFPlayer* pLocal, CTFWeaponBase* pWeapon, bool bUpdate = true);
	bool RunMain(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd);
	bool RunMechArm(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd);
	void ResetSolution();

	std::vector<Target_t> GetProjectiles(CTFPlayer* pLocal);

	bool CanHitProjectile(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, Target_t& tTarget, int iSimTicks);
	bool CanHit(Target_t& tTarget, CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CBaseEntity* pProjectile);
	bool TestAngle(CBaseEntity* pProjectile, const Vec3& vOrigin, const Vec3& vPoint, Vec3& vAngles, int iSimTime, uint8_t iType, uint8_t iFlags, bool bSeam);

	bool Aim(const Vec3& vCurAngle, const Vec3& vToAngle, Vec3& vOut);
	void Aim(CUserCmd* pCmd, Vec3& vAngles);

	Info_t m_tInfo = {};
	MoveStorage m_tMoveStorage = {};
	ProjectileInfo m_tProjInfo = {};
	ProjectileFlightTable_t m_tFlightTable = {};
	std::vector<Setup_t> m_vSplashPoints = {};
	FireSetup_t m_aFireSetup[2] = {};
	bool m_aFireSetupPrimed[2] = {};
	int m_iFireSetupTick = -1;
	CTFPlayer* m_pFireSetupLocal = nullptr;
	CTFWeaponBase* m_pFireSetupWeapon = nullptr;
	int m_iFireSetupWeaponID = -1;
	const SpecialProjectile_t* m_pFireSetupSpecial = nullptr;
	CBaseEntity* m_pFireSetupProjectile = nullptr;

	bool m_bLastTickHeld = false;
	bool m_bLowerBow = false;
	CBaseHandle m_hThrowAimWeapon;
	int m_iThrowAimCommand = -1;
	Vec3 m_vThrowAim = {};
	struct ShotDiagnostic_t
	{
		CBaseHandle m_hTarget;
		int m_iCommand;
		int m_iTargetTick;
		int m_iServerTick;
		int m_iExpireTick;
		Vec3 m_vPredicted;
		Vec3 m_vProjectileEnd;
		bool m_bHasProjectileEnd;
#ifdef _DEBUG
		uint32_t m_uSteamId32;
		int m_iStartTick;
		bool m_bHasSpread;
		bool m_bNeuralUsed;
#endif
	};
	std::deque<ShotDiagnostic_t> m_vShotDiagnostics;
	void LogShot(const Target_t& tTarget, const CUserCmd* pCmd);
	TickRecord m_tCurrentRecord = {};
	std::vector<Vec3> m_vTargetPath = {};
	Vec3 m_vHeadOffset = {};
	int m_iHeadContactTick = -1;

	int m_iLaunchDelay = 0;
	float m_flSpecialDrag = 0.f;

	struct ZombieState_t
	{
		int m_iPhase = ZombiePhaseEnum::Idle;
		int m_iSpecial = ProjSpecialEnum::None;
		int m_iStartTick = 0;
		int m_iEndTick = 0;
		int m_iTargetEnt = 0;
		Vec3 m_vAngle = {};
		bool m_bHasAngle = false;
		int m_iNextIdleTick = 0;
		int m_iIdleFails = 0;
		int m_iLastSolveTick = -1000;
		std::unordered_map<int, int> m_mFailTick = {};

		void Reset()
		{
			*this = {};
		}
	} m_tZombie;
	bool IsZombieMap();
	bool IsAbilityReady(CTFPlayer* pLocal);
	bool SolveAbility(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, int iSpecial, int iDelayTicks, Target_t& tOut);
	void HoldAngles(CUserCmd* pCmd, const Vec3& vAngles);

	struct PasstimeState_t
	{
		int m_iPhase = PasstimePhaseEnum::Idle;
		int m_iKind = PasstimeKindEnum::None;
		int m_iEntity = 0;
		int m_iTicks = 0;
		int m_iFailTicks = 0;
		int m_iLastTick = -1;
		bool m_bLastResult = false;
		float m_flCooldownUntil = 0.f;
		int m_iBadEntity = 0;
		float m_flBadUntil = 0.f;
		int m_iNextPlanTick = 0;
		int m_iIdleFails = 0;
		int m_iLastPlanTick = -1000;
		bool m_bPlanned = false;
		PasstimePlan_t m_tPlan = {};

		void Reset(float flCooldown = 0.f)
		{
			PasstimeState_t tKeep = {};
			tKeep.m_iLastTick = m_iLastTick, tKeep.m_bLastResult = m_bLastResult, tKeep.m_iBadEntity = m_iBadEntity, tKeep.m_flBadUntil = m_flBadUntil;
			tKeep.m_flCooldownUntil = flCooldown;
			*this = tKeep;
		}
	} m_tPasstime;
	bool PlanPasstime(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, PasstimePlan_t& tPlan, int iForceKind = PasstimeKindEnum::None, int iForceEntity = 0);
	bool SolvePasstimeGoal(CTFPlayer* pLocal, CBaseEntity* pGoal, PasstimePlan_t& tPlan);
	bool SolvePasstimePass(CTFPlayer* pLocal, CTFPlayer* pTeammate, PasstimePlan_t& tPlan);

	float m_flTimeTo = std::numeric_limits<float>::max();
	std::vector<Vec3> m_vBestPlayerPath = {};
	std::vector<Vec3> m_vPlayerPath = {};
	std::vector<Vec3> m_vProjectilePath = {};
	std::vector<DrawBox_t> m_vBoxes = {};
	Vec3 m_vAngleTo = {};
	Vec3 m_vPredicted = {};
	Vec3 m_vTarget = {};
	Vec3 m_vShootPos = {};
	Vec3 m_vPlainAngles = {};

	int m_iWeaponID = -1;
	int m_iMethod = -1;
	int m_iResult = false;
	int m_iHitSimTime = -1;
	bool m_bUpdate = true;
	bool m_bBestPlayerPathSet = false;
	bool m_bBlockAimAnglesDraw = false;
	bool m_bMainSearchComplete = false;
	int m_iLastPreviewTick = -1;
	int m_iPreviewWeaponID = -1;
	Vec3 m_vPreviewAimAngles = {};
	std::vector<Vec3> m_vPreviewPath = {};

	struct GrappleInfo_t
	{
		float m_flRanTime = 0.f;
		float m_flLastTimeTo = std::numeric_limits<float>::max();
		bool m_bGrapplingHookShot = false;
		bool m_bWallOnMiss = false;
		bool m_bFail = false;
		Vec3 m_vLastGrapplePoint = {};
		Vec3 m_vLastAngleTo = {};

		inline void Fail()
		{
			m_flRanTime = 0.f;
			m_flLastTimeTo = std::numeric_limits<float>::max();
			m_bGrapplingHookShot = false;
			m_bWallOnMiss = false;
			m_bFail = true;
			m_vLastGrapplePoint = {};
			m_vLastAngleTo = {};
		}
	} m_tGrappleInfo;
	CTFGrapplingHook* m_pGrapplingHook = nullptr;
	CObjectSentrygun* m_pSentryGun = nullptr;

public:
	void UpdateShotDiagnostics();
	void ResetShotDiagnostics() { m_vShotDiagnostics.clear(); }
	void ResetMainSearch() { m_bMainSearchComplete = false; }
	void ResetPreview() { m_iLastPreviewTick = -1, m_vPreviewAimAngles = {}, m_vPreviewPath.clear(); }
	void Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd);
	void RunPreview(CTFPlayer* pLocal, CTFWeaponBase* pWeapon);
	void RunGrapplingHook(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd);
	bool AimPasstimePass(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd);
	bool RunPasstime(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd);
	bool RunZombieAbility(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd);
	std::vector<Target_t> GetAbilityTargets(CTFPlayer* pLocal, CTFWeaponBase* pWeapon);
	void ShowTarget(int iResult, Target_t& tTarget);
	float GetSplashRadius(CTFWeaponBase* pWeapon, CTFPlayer* pPlayer, float flScale = 1.f);

	bool AutoAirblast(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd, CBaseEntity* pProjectile);
	float GetSplashRadius(CBaseEntity* pProjectile, CTFWeaponBase* pWeapon = nullptr, CTFPlayer* pPlayer = nullptr, float flScale = 1.f);

	int m_iLastTickCancel = 0;
	int m_iAimLock = 0;
	Vec3 m_vAimAngles = {};
	float m_flAimAnglesSetTime = 0.f;
};

ADD_FEATURE(CAimbotProjectile, AimbotProjectile);
