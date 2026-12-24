#pragma once
#include "../../../Utils/Macros/Macros.h"
#include "../../Definitions/Classes.h"
#include "../../Vars.h"
#include <array>

Enum(Entity,
	PlayerAll, PlayerEnemy, PlayerTeam,
	BuildingAll, BuildingEnemy, BuildingTeam,
	PickupHealth, PickupAmmo, PickupMoney,
	WorldProjectile,  WorldNPC, WorldBomb, WorldObjective,
	LocalStickies, LocalFlares, SniperDots,
	Invalid, GroupsMax
)

Enum(PriorityType, Relationship, Follow, Vote, Count)

struct DormantData
{
	Vec3 m_vLocation;
	float m_flLastUpdate = 0.f;
};

struct VelFixRecord
{
	Vec3 m_vecOrigin;
	float m_flSimulationTime;
};

class CEntities
{
private:
	bool ManageDormancy(int nIndex, CBaseEntity* pEntity, ETFClassID nClassID);
	bool UpdatePlayerDetails(int nIndex, CTFPlayer* pPlayer, int iLag);
	void UpdatePartyAndLobbyInfo(int nLocalIndex);
	void UpdatePlayerAnimations(int nLocalIndex);

	CTFPlayer* m_pLocal = nullptr;
	CTFWeaponBase* m_pLocalWeapon = nullptr;
	CSniperDot* m_pLocalLaserDot = nullptr;
	CTFPlayerResource* m_pPlayerResource = nullptr;
	CBaseTeamObjectiveResource* m_pObjectiveResource = nullptr;
	CBaseHandle m_hPrecipitation;

	std::array<std::vector<CBaseEntity*>, EntityEnum::GroupsMax> m_aGroups = {};

	std::array<float, MAX_PLAYERS_ARRAY_SAFE> m_aSimTimes = {}, m_aDeltaTimes = {}, m_aLagTimes = {};
	std::array<int, MAX_PLAYERS_ARRAY_SAFE> m_aChokes = {}, m_aSetTicks = {};
	std::array<Vec3, MAX_PLAYERS_ARRAY_SAFE> m_aOldAngles = {}, m_aEyeAngles = {};
	std::array<Vec3, MAX_PLAYERS_ARRAY_SAFE> m_aAnimEyeAngles = {}, m_aAnimOrigins = {};
	std::array<float, MAX_PLAYERS_ARRAY_SAFE> m_aAnimTimes = {}, m_aCycleErrors = {};
	std::array<bool, MAX_PLAYERS_ARRAY_SAFE> m_aLagCompensation = {};
	std::array<Vec3, MAX_PLAYERS_ARRAY_SAFE> m_aAvgVelocities = {};
	std::array<std::deque<VelFixRecord>, MAX_PLAYERS_ARRAY_SAFE> m_aOrigins = {};
	std::array<uint32_t, MAX_EDICTS> m_aModels = {};
	std::array<const model_t*, MAX_EDICTS> m_aModelPtrs = {};

	struct PlayerRelationship_t
	{
		std::array<int, PriorityTypeEnum::Count> m_aPriorities = {};
		bool m_bFriend = false;
		int m_iParty = 0;
		bool m_bF2P = false;
		int m_iLevel = -2;
	};

	std::array<PlayerRelationship_t, MAX_PLAYERS_ARRAY_SAFE> m_aPlayerRelationships = {};
	std::unordered_map<uint32_t, int> m_mAccountSlots = {};
	uint32_t m_uAccountID = 0;
	int m_iPartyCount = 0;
	int m_iPrecipitationType = -1;
	byte m_uPrecipitationAlpha = 0;

public:
	void Store();
	void Clear(bool bShutdown = false);
	void ManualNetwork(const StartSoundParams_t& params);

	bool IsHealth(uint32_t uHash);
	bool IsAmmo(uint32_t uHash);
	bool IsPowerup(uint32_t uHash);
	bool IsSpellbook(uint32_t uHash);

	CTFPlayer* GetLocal();
	CTFWeaponBase* GetWeapon();
	CSniperDot* GetLaserDot();
	CTFPlayerResource* GetResource();
	CBaseTeamObjectiveResource* GetObjectiveResource();
	CClient_Precipitation* GetPrecipitation(int iType, int iIntensity);
	void RemovePrecipitation(bool bRelease = true);

	const std::vector<CBaseEntity*>& GetGroup(uint8_t iGroup);

	float GetAnimTime(uint16_t iIndex);
	float GetCycleError(uint16_t iIndex);
	void SetCycleError(uint16_t iIndex, float flError);
	float GetDeltaTime(uint16_t iIndex);
	float GetLagTime(uint16_t iIndex);
	int GetChoke(uint16_t iIndex);
	Vec3 GetEyeAngles(uint16_t iIndex);
	Vec3 GetDeltaAngles(uint16_t iIndex);
	bool GetLagCompensation(uint16_t iIndex);
	void SetLagCompensation(uint16_t iIndex, bool bLagComp);
	Vec3* GetAvgVelocity(uint16_t iIndex);
	void SetAvgVelocity(uint16_t iIndex, Vec3 vAvgVelocity);
	std::deque<VelFixRecord>* GetOrigins(uint16_t iIndex);
	uint32_t GetModel(unsigned short iIndex);
	DormantData* GetDormancy(unsigned short iIndex);

	int GetPriority(int iIndex, PriorityTypeEnum::PriorityTypeEnum eType = PriorityTypeEnum::Relationship);
	int GetPriority(uint32_t uAccountID, PriorityTypeEnum::PriorityTypeEnum eType = PriorityTypeEnum::Relationship);
	bool IsFriend(int iIndex);
	bool IsFriend(uint32_t uAccountID);
	bool InParty(int iIndex);
	bool InParty(uint32_t uAccountID);
	bool IsF2P(int iIndex);
	bool IsF2P(uint32_t uAccountID);
	int GetLevel(int iIndex);
	int GetLevel(uint32_t uAccountID);
	int GetParty(int iIndex);
	int GetParty(uint32_t uAccountID);
	int GetPartyCount();
	uint32_t GetLocalAccountID();
};

ADD_FEATURE_CUSTOM(CEntities, Entities, H);
