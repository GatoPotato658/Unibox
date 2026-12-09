#pragma once
#include "../../SDK/SDK.h"
#include "Map.h"
#include <unordered_map>

inline constexpr float HAZARD_COST_SENTRY         = 3500.f;
inline constexpr float HAZARD_COST_ENEMY_INVULN   = 1500.f;
inline constexpr float HAZARD_COST_STICKY         = 1000.f;
inline constexpr float HAZARD_COST_SENTRY_MEDIUM  = 800.f;
inline constexpr float HAZARD_COST_SENTRY_LOW     = 400.f;
inline constexpr float HAZARD_COST_ENEMY_NORMAL   = 300.f;
inline constexpr float HAZARD_COST_ENEMY_DORMANT  = 200.f;
inline constexpr float HAZARD_COST_BOSS           = 1200.f;

enum class HazardKind : uint8_t
{
	None = 0,
	Sentry,
	SentryMedium,
	SentryLow,
	EnemyNormal,
	EnemyDormant,
	EnemyInvuln,
	Sticky,
	Boss,
};

enum class HazardPolicy : uint8_t
{
	SoftCost,
	HardBlock,
	TempForbid,
};

inline constexpr bool IsSentryHazard(HazardKind eKind)
{
	return eKind == HazardKind::Sentry || eKind == HazardKind::SentryMedium || eKind == HazardKind::SentryLow;
}

inline constexpr bool IsLethalHazard(HazardKind eKind)
{
	return eKind == HazardKind::Sentry
		|| eKind == HazardKind::SentryMedium
		|| eKind == HazardKind::Sticky
		|| eKind == HazardKind::EnemyInvuln
		|| eKind == HazardKind::Boss;
}

struct Hazard_t
{
	HazardKind m_eKind = HazardKind::None;
	HazardPolicy m_ePolicy = HazardPolicy::SoftCost;
	float m_flCost = 0.f;
	int m_iLastUpdateTick = 0;
	int m_iExpireTick = 0;
	Vector m_vOrigin = {};
};

class CHazards
{
private:
	struct SentryCoverage_t
	{
		Vector m_vOrigin = {};
		int m_iLevel = 0;
		int m_iLocalClass = 0;
		bool m_bMini = false;
		float m_flTargetEye = 0.f;
		float m_flRange = 0.f;
		int m_iExpireTick = 0;
		int m_iSeenTick = 0;
		std::vector<std::pair<CNavArea*, HazardKind>> m_vAreas;
	};

	std::unordered_map<CNavArea*, Hazard_t> m_mAreaHazards;
	struct StickyCoverage_t
	{
		Vector m_vOrigin = {};
		float m_flRadius = 0.f;
		int m_iSeenTick = 0;
		std::vector<CNavArea*> m_vAreas;
	};

	std::unordered_map<int, SentryCoverage_t> m_mSentryCoverage;
	std::unordered_map<int, StickyCoverage_t> m_mStickyCoverage;
	float m_flStandingEyeHeight = TFGame::VIEW_HEIGHT_DEFAULT;

	int m_iLastUpdateTick = 0;
	CNavArea* m_pStandingHazardArea = nullptr;
	bool m_bIgnoreSentries = false;
	float m_flPlayerScanRadius = 350.f;

	void UpdatePlayers(CTFPlayer* pLocal);
	void UpdateBoss(CTFPlayer* pLocal);
	void UpdateBuildings(CTFPlayer* pLocal);
	void UpdateProjectiles(CTFPlayer* pLocal);
	void ExpireStale();

	void RecordHazard(CNavArea* pArea, HazardKind eKind, HazardPolicy ePolicy, float flCost, const Vector& vOrigin, int iExpireTick);
	static float CostForKind(HazardKind eKind);
	static int PriorityForKind(HazardKind eKind);

public:
	void Update(CTFPlayer* pLocal);
	void Reset();

	float GetCost(CNavArea* pArea) const;
	const Hazard_t* GetHazard(CNavArea* pArea) const;
	bool HasHazard(CNavArea* pArea) const;
	bool HasLethalHazard(CNavArea* pArea) const;
	static float GetSentryRange(CBaseEntity* pBuilding);
	static bool IsPipebombResting(CBaseEntity* pPipebomb);

	void SnapshotCosts(std::unordered_map<CNavArea*, float>& mOut) const;

	void SetIgnoreSentries(bool b) { m_bIgnoreSentries = b; }
	bool IsIgnored(const Hazard_t& tHazard) const { return m_bIgnoreSentries && IsSentryHazard(tHazard.m_eKind); }

	void UpdateBotStanding(CNavArea* pLocalArea);
	bool BotStandingOnHazard() const { return m_pStandingHazardArea != nullptr; }

	const std::unordered_map<CNavArea*, Hazard_t>& GetHazardMap() const { return m_mAreaHazards; }
};

ADD_FEATURE(CHazards, Hazards);
