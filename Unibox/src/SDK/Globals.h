#pragma once
#include "Definitions/Definitions.h"
#include "Definitions/Engine/CUserCmd.h"
#include "../Utils/Signatures/Signatures.h"
#include "../Utils/Memory/Memory.h"
#include <array>
#include <atomic>
#include <string>
#include <vector>


struct DrawLine_t
{
	std::pair<Vec3, Vec3> m_paOrigin;
	float m_flTime;
	Color_t m_tColor;
	bool m_bZBuffer = false;
};

struct DrawPath_t
{
	std::vector<Vec3> m_vPath;
	float m_flTime;
	Color_t m_tColor;
	int m_iStyle;
	bool m_bZBuffer = false;
};

struct DrawBox_t
{
	Vec3 m_vOrigin;
	Vec3 m_vMins;
	Vec3 m_vMaxs;
	Vec3 m_vAngles;
	float m_flTime;
	Color_t m_tColorEdge;
	Color_t m_tColorFace;
	bool m_bZBuffer = false;
};

struct DrawSphere_t
{
	Vec3 m_vOrigin;
	float m_flRadius;
	int m_nTheta;
	int m_nPhi;
	float m_flTime;
	Color_t m_tColorEdge;
	Color_t m_tColorFace;
	bool m_bZBuffer = false;
};

struct DrawSwept_t
{
	std::pair<Vec3, Vec3> m_paOrigin;
	Vec3 m_vMins;
	Vec3 m_vMaxs;
	Vec3 m_vAngles;
	float m_flTime;
	Color_t m_tColor;
	bool m_bZBuffer = false;
};

struct DrawTriangle_t
{
	std::array<Vec3, 3> m_aOrigin;
	float m_flTime;
	Color_t m_tColor;
	bool m_bZBuffer = false;
};

struct AimTarget_t
{
	int m_iEntIndex = 0;
	int m_iTickCount = 0;
	int m_iDuration = 32;
};

struct AimPoint_t
{
	Vec3 m_vOrigin = {};
	int m_iTickCount = 0;
	int m_iDuration = 32;
};

struct WeaponAmmoInfo_t
{
	int m_iClip = 0;
	int m_iMaxClip = 0;
	int m_iReserve = 0;
	int m_iMaxReserve = 0;
	bool m_bUsesAmmo = false;
};

Enum(TriggerType, None,
	 Hurt,
	 Ignite,
	 Push,
	 Regenerate,
	 UpgradeStation,
	 RespawnRoom,
	 CaptureArea,
	 Catapult,
	 ApplyImpulse,
	 NoBallZone
);

struct BrushSurface_t
{
	Vec3 m_vCenter = {};
	std::vector<Vec3> m_vPoints = {};
};
struct model_t;
struct TriggerData_t
{
	model_t* m_pModel = nullptr;
	TriggerTypeEnum::TriggerTypeEnum m_eType = TriggerTypeEnum::None;
	Vec3 m_vOrigin = {};
	Vec3 m_vCenter = {};
	Vec3 m_vAngles = {};
	Vec3 m_vRotate = {};
	int m_iTeam = 0;

	std::vector<BrushSurface_t> m_vBrushSurfaces = {};

	Vec3 m_vMins = {};
	Vec3 m_vMaxs = {};
	bool PointIsWithin(Vec3 vPoint) const;
};

struct PasstimeMapGoalData_t
{
	Vec3 m_vOrigin = {};
	std::string m_sTargetname = {};
	int m_iTeam = 0;
	int m_iSpawnflags = 0;
	int m_iPoints = 1;
	bool m_bStartDisabled = false;
};

inline constexpr int DOOR_MAP_MAX_COUNT = 128;
inline constexpr int DOOR_MAP_MAX_TRIGGERS = 128;
inline constexpr int DOOR_MAP_MAX_LINKS = 4;

struct DoorMapLink_t
{
	int m_iTrigger = 0;
	bool m_bAll = false;
	bool m_bOpens = false;
	bool m_bCloses = false;
};

struct DoorMapTrigger_t
{
	Vec3 m_vMins = {};
	Vec3 m_vMaxs = {};
	int m_iTeam = 0;
};

struct DoorMapData_t
{
	int m_iModel = -1;
	Vec3 m_vPos1 = {};
	Vec3 m_vPos2 = {};
	Vec3 m_vDir = {};
	Vec3 m_vMins = {};
	Vec3 m_vMaxs = {};
	float m_flStep = 0.f;
	bool m_bReverses = false;
	bool m_bPredicted = false;
	std::array<DoorMapLink_t, DOOR_MAP_MAX_LINKS> m_aLinks = {};
	int m_iLinkCount = 0;
	std::string m_sTargetname = {};
};

struct MapPayloadPath_t
{
	int m_iTeam = 0;
	std::string m_sTrainName = {};
	std::string m_sStartNode = {};
	std::string m_sGoalNode = {};
	bool m_bStartDisabled = false;
	std::vector<Vec3> m_vPoints = {};
	std::vector<float> m_vCumulativeDist = {};
	float m_flTotalLength = 0.f;

	Vec3 EvalProgress(float flProgress) const;
};

struct MapFlagHome_t
{
	Vec3 m_vOrigin = {};
	int m_iTeam = 0;
	int m_iGameType = 0;
	float m_flReturnTime = 60.f;
	bool m_bStartDisabled = false;
};

struct MapSupplySpawn_t
{
	Vec3 m_vOrigin = {};
	bool m_bHealth = true;
	int m_iSize = 1;
};

struct MapControlPoint_t
{
	int m_iIndex = -1;
	Vec3 m_vOrigin = {};
	std::string m_sTargetname = {};
	int m_iDefaultOwner = 0;
};

namespace G
{
	inline std::atomic_bool Unload = false;
	inline bool SendPacket = false;

	inline int Attacking = 0;
	inline bool Reloading = false;
	inline bool CanPrimaryAttack = false;
	inline bool CanSecondaryAttack = false;
	inline bool CanHeadshot = false;
	inline int Throwing = false;
	inline float Lerp = 0.015f;
	inline float FOV = 90.f;
	inline float WranglerSecondFireTime = 0.f;

	inline EWeaponType PrimaryWeaponType = {}, SecondaryWeaponType = {};

	inline CUserCmd* CurrentUserCmd = nullptr;
	inline CUserCmd* LastUserCmd = nullptr;
	inline CUserCmd OriginalCmd = {};
	inline CUserCmd DummyCmd = {};

	inline AimTarget_t AimTarget = {};
	inline AimPoint_t AimPoint = {};

	inline bool SilentAngles = false;
	inline bool PSilentAngles = false;

	inline bool AntiAim = false;
	inline bool Choking = false;
	inline bool AimbotSteering = false;

	inline bool UpdatingAnims = false;
	inline void* IgnoreDisguiseShared = nullptr;
	inline bool FlipViewmodels = false;

	inline std::vector<DrawLine_t> LineStorage = {};
	inline std::vector<DrawPath_t> PathStorage = {};
	inline std::vector<DrawBox_t> BoxStorage = {};
	inline std::vector<DrawSphere_t> SphereStorage = {};
	inline std::vector<DrawSwept_t> SweptStorage = {};
	inline std::vector<DrawTriangle_t> TriangleStorage = {};
	inline std::vector<TriggerData_t> TriggerStorage = {};
	inline std::vector<PasstimeMapGoalData_t> PasstimeGoalStorage = {};
	inline std::vector<DoorMapData_t> DoorStorage = {};
	inline std::vector<DoorMapTrigger_t> DoorTriggerStorage = {};
	inline uint32_t DoorStorageRevision = 0;
	inline std::vector<MapPayloadPath_t> PayloadPathStorage = {};
	inline std::vector<MapFlagHome_t> FlagHomeStorage = {};
	inline std::vector<MapSupplySpawn_t> SupplySpawnStorage = {};
	inline std::vector<MapControlPoint_t> ControlPointStorage = {};
	inline uint32_t MapStorageRevision = 0;

	inline int SavedDefIndexes[SLOT_PDA2 + 1] = { -1,-1,-1,-1,-1 };
	inline int SavedWepIds[SLOT_PDA2 + 1] = { -1,-1,-1,-1,-1 };
	inline int SavedWepSlots[SLOT_PDA2 + 1] = { -1,-1,-1,-1,-1 };
	inline WeaponAmmoInfo_t AmmoInSlot[SLOT_SECONDARY + 1] = { WeaponAmmoInfo_t(), WeaponAmmoInfo_t() };
	inline bool HasWeaponForSlot[SLOT_MELEE + 1] = { false, false, false };

	inline int& RandomSeed()
	{
		static auto& pRandomSeed = *reinterpret_cast<int*>(U::Memory.RelToAbs(S::RandomSeed()));
		return pRandomSeed;
	}
};
