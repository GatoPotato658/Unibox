#pragma once
#include "../../SDK/SDK.h"
#include <array>
#include <vector>

Enum(TrackSource,
	Invalid,
	Live,
	GlobalDerived,
	EventOrSound,
	DormantCached,
	StaticMap
);

inline const char* GetTrackSourceLabel(TrackSourceEnum::TrackSourceEnum eSource)
{
	switch (eSource)
	{
	case TrackSourceEnum::Live: return "LIVE";
	case TrackSourceEnum::GlobalDerived: return "GLOBAL";
	case TrackSourceEnum::EventOrSound: return "SOUND";
	case TrackSourceEnum::DormantCached: return "DORMANT";
	case TrackSourceEnum::StaticMap: return "STATIC";
	default: return "INVALID";
	}
}

struct TrackedPlayer_t
{
	CBaseHandle m_hEntity = {};
	int m_iEntIndex = 0;
	TrackSourceEnum::TrackSourceEnum m_eSource = TrackSourceEnum::Invalid;
	Vec3 m_vOrigin = {};
	Vec3 m_vVelocity = {};
	float m_flLastUpdate = 0.f;
	float m_flLastLiveTime = 0.f;
	int m_iTeam = TEAM_UNASSIGNED;
	int m_iClass = 0;
	int m_iHealth = 0;
	int m_iMaxHealth = 0;
	bool m_bAlive = false;
	bool m_bConnected = false;
	bool m_bDormant = true;

	bool IsValid() const { return m_eSource != TrackSourceEnum::Invalid && m_bConnected && m_bAlive && !m_vOrigin.IsZero(); }
	float GetAge(float flCurTime) const { return m_flLastUpdate > 0.f ? std::max(0.f, flCurTime - m_flLastUpdate) : 999.f; }
};

struct TrackedBuilding_t
{
	CBaseHandle m_hEntity = {};
	int m_iEntIndex = 0;
	ETFClassID m_eClassID = ETFClassID::CBaseEntity;
	TrackSourceEnum::TrackSourceEnum m_eSource = TrackSourceEnum::Invalid;
	Vec3 m_vOrigin = {};
	float m_flLastUpdate = 0.f;
	int m_iTeam = TEAM_UNASSIGNED;
	int m_iHealth = 0;
	int m_iLevel = 1;
	int m_iMetal = 0;
	int m_iBuilderIdx = 0;
	bool m_bDisabled = false;
	bool m_bSapped = false;
	bool m_bCarried = false;
	bool m_bBuilding = false;
	bool m_bPlacing = false;
	bool m_bDormant = true;

	bool IsValid() const { return m_eSource != TrackSourceEnum::Invalid && m_iHealth > 0 && !m_vOrigin.IsZero(); }
	float GetAge(float flCurTime) const { return m_flLastUpdate > 0.f ? std::max(0.f, flCurTime - m_flLastUpdate) : 999.f; }
};

struct TrackedSupply_t
{
	Vec3 m_vOrigin = {};
	bool m_bHealth = true;
	int m_iSize = 1;
	TrackSourceEnum::TrackSourceEnum m_eSource = TrackSourceEnum::StaticMap;
	float m_flLastSeen = 0.f;
	float m_flRespawnEndTime = 0.f;
	bool m_bWasLiveVisible = false;
	bool m_bStaticMap = false;

	bool IsAvailable(float flCurTime) const { return flCurTime >= m_flRespawnEndTime; }
};

struct TrackedResupply_t
{
	Vec3 m_vOrigin = {};
	Vec3 m_vMins = {};
	Vec3 m_vMaxs = {};
	Vec3 m_vCenter = {};
	int m_iTeam = TEAM_UNASSIGNED;
};

struct TrackedCaptureZone_t
{
	Vec3 m_vMins = {};
	Vec3 m_vMaxs = {};
	Vec3 m_vCenter = {};
	int m_iTeam = TEAM_UNASSIGNED;
	bool m_bFromMap = false;

	bool Contains(const Vec3& vPos, float flPad = 0.f) const
	{
		return vPos.x >= m_vMins.x - flPad && vPos.x <= m_vMaxs.x + flPad
			&& vPos.y >= m_vMins.y - flPad && vPos.y <= m_vMaxs.y + flPad
			&& vPos.z >= m_vMins.z - flPad && vPos.z <= m_vMaxs.z + flPad;
	}
};

struct TrackedPayload_t
{
	CBaseHandle m_hWatcher = {};
	CBaseHandle m_hCart = {};
	int m_iTeam = TEAM_UNASSIGNED;
	int m_iPathIndex = -1;
	float m_flProgress = 0.f;
	int m_iSpeedLevel = 0;
	int m_iNumCappers = 0;
	float m_flRecedeTime = 0.f;
	bool m_bBlocked = false;
	Vec3 m_vOrigin = {};
	TrackSourceEnum::TrackSourceEnum m_eSource = TrackSourceEnum::Invalid;
	float m_flLastUpdate = 0.f;

	bool IsValid() const { return m_eSource != TrackSourceEnum::Invalid && !m_vOrigin.IsZero(); }
};

struct TrackedFlag_t
{
	CBaseHandle m_hFlag = {};
	int m_iEntIndex = 0;
	int m_iTeam = TEAM_UNASSIGNED;
	int m_iType = 0;
	int m_iStatus = TF_FLAGINFO_HOME;
	int m_iCarrierIdx = -1;
	int m_iPointValue = 1;
	float m_flResetTime = 0.f;
	Vec3 m_vOrigin = {};
	Vec3 m_vHomeOrigin = {};
	bool m_bHasHome = false;
	bool m_bDisabled = false;
	TrackSourceEnum::TrackSourceEnum m_eSource = TrackSourceEnum::Invalid;
	float m_flLastUpdate = 0.f;

	bool IsValid() const { return m_eSource != TrackSourceEnum::Invalid && !m_bDisabled && !m_vOrigin.IsZero(); }
};

struct TrackedCP_t
{
	int m_iIndex = -1;
	Vec3 m_vPos = {};
	Vec3 m_vStandPos = {};
	int m_iOwner = TEAM_UNASSIGNED;
	int m_iCappingTeam = TEAM_UNASSIGNED;
	float m_flCapPerc = 0.f;
	float m_flUnlockTime = 0.f;
	bool m_bLocked = false;
	bool m_bBlocked = false;
	bool m_bPushPoint = false;
	bool m_bValid = false;
	std::array<bool, 2> m_bCanCap = { false, false };
	std::array<bool, 2> m_bCanCapSoon = { false, false };
};

class CWorldTracker
{
	std::array<TrackedPlayer_t, MAX_PLAYERS_ARRAY_SAFE> m_aPlayers = {};
	std::vector<TrackedBuilding_t> m_vBuildings = {};
	std::vector<TrackedSupply_t> m_vSupplies = {};
	std::vector<TrackedResupply_t> m_vResupplies = {};
	std::vector<TrackedCaptureZone_t> m_vCaptureZones = {};
	std::vector<TrackedPayload_t> m_vPayloads = {};
	std::vector<TrackedFlag_t> m_vFlags = {};
	std::array<TrackedCP_t, 8> m_aControlPoints = {};
	int m_iNumControlPoints = 0;
	uint32_t m_uSyncedMapRevision = 0;
	int m_iLastUpdateTick = -1;

	struct EscortEventCache_t
	{
		float m_flProgress = -1.f;
		int m_iSpeedLevel = 0;
		int m_iNumCappers = 0;
		float m_flRecedeTime = 0.f;
		float m_flLastUpdate = 0.f;
	};
	std::array<EscortEventCache_t, 4> m_aEscortEvents = {};

	void SyncStaticMapData();
	void UpdatePlayers(float flCurTime);
	void UpdateBuildings(float flCurTime);
	void UpdateSupplies(float flCurTime);
	void UpdatePayloads(float flCurTime);
	void UpdateFlags(float flCurTime);
	void UpdateControlPoints(float flCurTime);
	int MatchPayloadPath(int iTeam, const Vec3* pLiveOrigin, float flProgress) const;
	bool FindCaptureZoneCenter(int iTeam, Vec3& vOut) const;

public:
	void OnLevelInit();
	void OnLevelShutdown();
	void OnRoundStart();
	void OnNetUpdateEnd();
	void OnSound(const StartSoundParams_t& params);
	void OnGameEvent(IGameEvent* pEvent, uint32_t uHash);

	const TrackedPlayer_t* GetPlayer(int iEntIndex) const;
	bool GetPlayerOrigin(int iEntIndex, Vec3& vOut, float flMaxDormantAge = 2.f, TrackSourceEnum::TrackSourceEnum* pSourceOut = nullptr, float flMaxSoundAge = 3.5f) const;
	const std::array<TrackedPlayer_t, MAX_PLAYERS_ARRAY_SAFE>& GetPlayers() const { return m_aPlayers; }

	const TrackedBuilding_t* GetBuilding(int iEntIndex) const;
	bool GetBuildingOrigin(int iEntIndex, Vec3& vOut, float flMaxDormantAge = 15.f, TrackSourceEnum::TrackSourceEnum* pSourceOut = nullptr) const;
	const std::vector<TrackedBuilding_t>& GetBuildings() const { return m_vBuildings; }

	const std::vector<TrackedSupply_t>& GetSupplies() const { return m_vSupplies; }
	const std::vector<TrackedResupply_t>& GetResupplies() const { return m_vResupplies; }
	const std::vector<TrackedCaptureZone_t>& GetCaptureZones() const { return m_vCaptureZones; }

	const std::vector<TrackedPayload_t>& GetPayloads() const { return m_vPayloads; }
	const TrackedPayload_t* GetClosestPayload(const Vec3& vFrom, int iTeam, bool bAnyTeam = false) const;

	const std::vector<TrackedFlag_t>& GetFlags() const { return m_vFlags; }
	const TrackedFlag_t* GetFlagForTeam(int iTeam) const;

	int GetNumControlPoints() const { return m_iNumControlPoints; }
	const TrackedCP_t* GetControlPoint(int iIndex) const;
	const std::array<TrackedCP_t, 8>& GetControlPoints() const { return m_aControlPoints; }
};

ADD_FEATURE(CWorldTracker, WorldTracker);
