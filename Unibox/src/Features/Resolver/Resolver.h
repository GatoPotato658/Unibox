#pragma once
#include "../../SDK/SDK.h"
#include "ResolverCore.h"

struct PendingShot_t
{
	int m_iUserID = -1;
	int m_iEntIndex = -1;
	float m_flFireTime = 0.f;
	float m_flExpireTime = 0.f;
	bool m_bHeadshotWeapon = false;
	ResolverCore::Decision_t m_tDecision = {};
	Vec3 m_vShootPos = {};
	Vec3 m_vTargetPos = {};
	bool m_bImpactSeen = false;
	bool m_bImpactOccluded = false;
	bool m_bActive = false;
};

struct ResolverEntry_t
{
	int m_iUserID = -1;
	ResolverCore::Player_t m_tModel = {};
	ResolverCore::Decision_t m_tDecision = {};
};

class CResolver
{
private:
	static constexpr int kMaxPlayers = 65;
	static constexpr int kMaxPendingShots = 16;

	ResolverEntry_t* GetEntry(int iEntIndex, int iUserID);
	ResolverEntry_t* FindEntryByUserID(int iUserID);
	void StoreSniperDots();
	std::optional<float> GetPitchForSniperDot(CTFPlayer* pEntity, int iEntIndex);
	void Decide(CTFPlayer* pPlayer, ResolverEntry_t& tEntry);
	void Refresh(CTFPlayer* pPlayer, ResolverEntry_t& tEntry);
	void ReportChanges(int iEntIndex, const ResolverEntry_t& tEntry, int iOldYaw, int iOldPitch);
	CTFPlayer* GetPlayerClosestToFOV();
	bool CycleReady(bool bEnabled, float& flLast);
	void HintAttacker(int iEntIndex);

	std::array<ResolverEntry_t, kMaxPlayers> m_aEntries = {};
	std::array<Vec3, kMaxPlayers> m_aSniperDots = {};
	std::array<bool, kMaxPlayers> m_aHasSniperDot = {};
	std::array<PendingShot_t, kMaxPendingShots> m_aPendingShots = {};
	int m_iPendingHead = 0;

	float m_flLastYawCycle = 0.f;
	float m_flLastPitchCycle = 0.f;
	float m_flLastViewCycle = 0.f;

public:
	void FrameStageNotify();
	void CreateMove();
	void HitscanRan(CTFPlayer* pLocal, CTFPlayer* pTarget, CTFWeaponBase* pWeapon, int nHitbox = HITBOX_MAX, const Vec3& vShootPos = {}, const Vec3& vTargetPos = {});
	bool HasPendingHitscan() const;
	void BulletImpact(const Vec3& vImpact);
	void PlayerHurt(IGameEvent* pEvent);
	void SetYaw(int iUserID, float flValue, bool bAuto = false);
	void SetPitch(int iUserID, float flValue, bool bInverse = false, bool bAuto = false);
	void SetView(int iUserID, bool bValue);
	const ResolverCore::Decision_t* GetDecision(CTFPlayer* pPlayer) const;
	Vec3 GetBoneAngles(CTFPlayer* pPlayer) const;
	void Reset();
};

ADD_FEATURE(CResolver, Resolver);
