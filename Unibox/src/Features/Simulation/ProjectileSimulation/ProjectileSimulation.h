#pragma once
#include "../../../SDK/SDK.h"

Enum(ProjSim,
	None = 0,
	Redirect = 1 << 0, // redirect and possibly trace when doing GetProjectileFireSetup
	InitCheck = 1 << 1, // validate starting position
	Interp = 1 << 2, // use interpolation
	PredictCmdNum = 1 << 3, // use crithack to predict command number
	MaxSpeed = 1 << 4, // default projectile speeds to their maximum
	NoRandomAngles = 1 << 5, // don't do angle stuff for aimbot, nospread will pick that up
	CorrectRandomAngles = 1 << 6 // or do, position matters
)

#define DEFAULT_GRAVITY 800.f
#define GRENADE_CHECK_INTERVAL 0.195f

struct GrenadeSpread_t
{
	float m_flUpRand = 0.f;
	float m_flRightRand = 0.f;
	int m_iAngYawRand = 0;
	bool m_bValid = false;
};

struct ProjectileInfo
{
	CTFPlayer* m_pOwner = nullptr;
	CTFWeaponBase* m_pWeapon = nullptr;
	uint32_t m_uType = 0;

	Vec3 m_vPos = {};
	Vec3 m_vAng = {};
	Vec3 m_vHull = {};

	float m_flVelocity = 0.f;
	float m_flGravity = 0.f;
	float m_flLifetime = 60.f;

	std::vector<Vec3> m_vPath = {};

	uint8_t m_iFlags = 0;

	Vec3 m_vVelocityAdd = {};
	GrenadeSpread_t m_tGrenadeSpread = {};
	bool m_bCustom = false;
	bool m_bGrenadeSpinKnown = false;
	bool m_bGrenadeNoSpin = false;

	inline void CaptureGrenadeSpin()
	{
		m_bGrenadeNoSpin = m_pWeapon && SDK::AttribHookValue(0, "grenade_no_spin", m_pWeapon);
		m_bGrenadeSpinKnown = true;
	}

	inline void Reset()
	{
		m_pOwner = nullptr;
		m_pWeapon = nullptr;
		m_uType = 0;
		m_vPos = {};
		m_vAng = {};
		m_vHull = {};
		m_flVelocity = 0.f;
		m_flGravity = 0.f;
		m_flLifetime = 60.f;
		m_vPath.clear();
		m_iFlags = 0;
		m_vVelocityAdd = {};
		m_tGrenadeSpread = {};
		m_bCustom = false;
		m_bGrenadeSpinKnown = m_bGrenadeNoSpin = false;
	}

	inline void Set(CTFPlayer* pOwner, CTFWeaponBase* pWeapon, uint32_t uType, const Vec3& vPos, const Vec3& vAng, const Vec3& vHull, float flVelocity, float flGravity, float flLifetime = 60.f, uint8_t iFlags = 0, const Vec3& vVelocityAdd = {})
	{
		m_pOwner = pOwner;
		m_pWeapon = pWeapon;
		m_uType = uType;
		m_vPos = vPos;
		m_vAng = vAng;
		m_vHull = vHull;
		m_flVelocity = flVelocity;
		m_flGravity = flGravity;
		m_flLifetime = flLifetime;
		m_vPath.clear();
		m_iFlags = iFlags;
		m_vVelocityAdd = vVelocityAdd;
		m_tGrenadeSpread = {};
		m_bCustom = uType == FNV1A::Hash32Const("custom");
		m_bGrenadeSpinKnown = m_bGrenadeNoSpin = false;
	}
};

Enum(ProjSpecial, None, SniperSpit, SpyEmp, PyroSpew, HeavyRock)

struct SpecialProjectile_t
{
	const char* m_sName;
	uint32_t m_uType;
	const char* m_sModel;
	float m_flSpeed;
	float m_flLift;
	float m_flSpawnDist;
	float m_flSpawnHeight;
	float m_flHull;
	float m_flLifetime;
	float m_flSplashRadius;
	float m_flBuildingRadius;
	float m_flLaunchDelay;
};

struct PhysicsObject_t
{
	Vec3 m_vOrigin = {};
	Vec3 m_vVelocity = {};

	double m_adPosLastPsi[3] = {};
	float m_afVelLastPsi[3] = {};
	float m_afSpeed[3] = {};
	float m_afRotSpeed[3] = {};
	double m_adQuatNextPsi[4] = { 0.0, 0.0, 0.0, 1.0 };
	double m_dCurrentTime = 0.0;
	double m_dLastPsiTime = 0.0;
	double m_dNextPsiTime = 0.0;
	float m_flGravityIVP = 0.f;
	float m_flDragCoeff = 0.f;
	Vec3 m_vDragBasis = {};
	Vec3 m_vAngDragBasis = {};
	float m_flMaxVelIVP = 0.f;
	float m_flMaxAngVelIVP = 0.f;
};

class CProjectileSimulation
{
private:
	bool GetInfoMain(CTFPlayer* pPlayer, CTFWeaponBase* pWeapon, Vec3 vAngles, ProjectileInfo& tProjInfo, int iFlags, float flAutoCharge);

	FireSetup_t m_tFireSetup = {};

	struct SpreadCache_t
	{
		int m_iTick = -1;
		int m_iTickBase = -1;
		int m_iCmdNum = 0;
		int m_iWeaponID = 0;
		CTFPlayer* m_pPlayer = nullptr;
		CTFWeaponBase* m_pWeapon = nullptr;
		Vec3 m_vAngAdd = {};
		GrenadeSpread_t m_tGrenadeSpread = {};
	};
	SpreadCache_t m_tSpreadCache = {};

	static float GetFlareGravity(float flSpeed)
	{
		return 0.3f * SDK::GetGravity() * (flSpeed / 2000.f);
	}

	IPhysicsObject* m_pLastObj = nullptr;
	float m_flLastGravity = -1e9f;
	float m_flLastMaxVel = -1.f;
	float m_flLastMaxAngVel = -1.f;

	const objectparams_t m_tPhysDefaultObjectParams = {
		NULL,
		1.0, //mass
		1.0, // inertia
		0.1f, // damping
		0.1f, // rotdamping
		0.05f, // rotIntertiaLimit
		"DEFAULT",
		NULL,// game data
		0.f, // volume (leave 0 if you don't have one or call physcollision->CollideVolume() to compute it)
		1.0f, // drag coefficient
		true,// enable collisions?
	};

public:
	bool GetInfo(CTFPlayer* pPlayer, CTFWeaponBase* pWeapon, const Vec3& vAngles, ProjectileInfo& tProjInfo, int iFlags = ProjSimEnum::Redirect | ProjSimEnum::InitCheck, float flAutoCharge = -1.f);
	void SetupTrace(CTraceFilterCollideable& filter, int& nMask, CTFWeaponBase* pWeapon, int nTick = 0, bool bInterp = false);
	bool GetFireSetup(CTFPlayer* pPlayer, CTFWeaponBase* pWeapon, int iFlags, FireSetup_t& tSetup);

	void GetInfo(CBaseEntity* pProjectile, ProjectileInfo& tProjInfo);
	void SetupTrace(CTraceFilterCollideable& filter, int& nMask, CBaseEntity* pProjectile);

	bool Initialize(ProjectileInfo& tProjInfo, bool bSimulate = true, bool bWorld = false);
	Vec3 GetLaunchVelocity(ProjectileInfo& tProjInfo, bool bWorld = false);
	void RunTick(ProjectileInfo& tProjInfo, bool bPath = true);
	Vec3 GetOrigin();
	Vec3 GetVelocity();
	float GetDesync();

	inline std::pair<CTFWeaponBase*, CTFPlayer*> GetEntities(CBaseEntity* pProjectile)
	{
		std::pair<CTFWeaponBase*, CTFPlayer*> paReturn;
		switch (pProjectile->GetClassID())
		{
		case ETFClassID::CBaseGrenade:
		case ETFClassID::CTFWeaponBaseGrenadeProj:
		case ETFClassID::CTFWeaponBaseMerasmusGrenade:
		case ETFClassID::CTFGrenadePipebombProjectile:
		case ETFClassID::CTFStunBall:
		case ETFClassID::CTFBall_Ornament:
		case ETFClassID::CTFProjectile_Jar:
		case ETFClassID::CTFProjectile_Cleaver:
		case ETFClassID::CTFProjectile_JarGas:
		case ETFClassID::CTFProjectile_JarMilk:
		case ETFClassID::CTFProjectile_SpellBats:
		case ETFClassID::CTFProjectile_SpellKartBats:
		case ETFClassID::CTFProjectile_SpellMeteorShower:
		case ETFClassID::CTFProjectile_SpellMirv:
		case ETFClassID::CTFProjectile_SpellPumpkin:
		case ETFClassID::CTFProjectile_SpellSpawnBoss:
		case ETFClassID::CTFProjectile_SpellSpawnHorde:
		case ETFClassID::CTFProjectile_SpellSpawnZombie:
		case ETFClassID::CTFProjectile_SpellTransposeTeleport:
		case ETFClassID::CTFProjectile_Throwable:
		case ETFClassID::CTFProjectile_ThrowableBreadMonster:
		case ETFClassID::CTFProjectile_ThrowableBrick:
		case ETFClassID::CTFProjectile_ThrowableRepel:
		{
			paReturn.first = pProjectile->As<CTFGrenadePipebombProjectile>()->m_hOriginalLauncher()->As<CTFWeaponBase>();
			paReturn.second = pProjectile->As<CTFWeaponBaseGrenadeProj>()->m_hThrower()->As<CTFPlayer>();
			break;
		}
		case ETFClassID::CTFBaseRocket:
		case ETFClassID::CTFFlameRocket:
		case ETFClassID::CTFProjectile_Arrow:
		case ETFClassID::CTFProjectile_GrapplingHook:
		case ETFClassID::CTFProjectile_HealingBolt:
		case ETFClassID::CTFProjectile_Rocket:
		case ETFClassID::CTFProjectile_BallOfFire:
		case ETFClassID::CTFProjectile_MechanicalArmOrb:
		case ETFClassID::CTFProjectile_SpellFireball:
		case ETFClassID::CTFProjectile_SpellLightningOrb:
		case ETFClassID::CTFProjectile_SpellKartOrb:
		case ETFClassID::CTFProjectile_EnergyBall:
		case ETFClassID::CTFProjectile_Flare:
		{
			paReturn.first = pProjectile->As<CTFBaseRocket>()->m_hLauncher()->As<CTFWeaponBase>();
			paReturn.second = paReturn.first ? paReturn.first->m_hOwner()->As<CTFPlayer>() : nullptr;
			break;
		}
		case ETFClassID::CTFBaseProjectile:
		case ETFClassID::CTFProjectile_EnergyRing:
		{
			paReturn.first = pProjectile->As<CTFBaseProjectile>()->m_hLauncher()->As<CTFWeaponBase>();
			paReturn.second = paReturn.first ? paReturn.first->m_hOwner()->As<CTFPlayer>() : nullptr;
			break;
		}
		case ETFClassID::CTFProjectile_SentryRocket:
		{
			auto pBuilding = pProjectile->As<CTFBaseRocket>()->m_hOwnerEntity()->As<CBaseObject>();
			paReturn.second = pBuilding ? pBuilding->m_hBuilder()->As<CTFPlayer>() : nullptr;
			break;
		}
		}
		return paReturn;
	}
	inline Vec3 GetVelocity(CBaseEntity* pProjectile)
	{
		switch (pProjectile->GetClassID())
		{
		case ETFClassID::CTFBaseRocket:
		case ETFClassID::CTFFlameRocket:
		case ETFClassID::CTFProjectile_GrapplingHook:
		case ETFClassID::CTFProjectile_Rocket:
		case ETFClassID::CTFProjectile_BallOfFire:
		case ETFClassID::CTFProjectile_SentryRocket:
		case ETFClassID::CTFProjectile_EnergyBall:
			if (!pProjectile->As<CTFBaseRocket>()->m_iDeflected())
				return pProjectile->As<CTFBaseRocket>()->m_vInitialVelocity();
			break;
		case ETFClassID::CTFProjectile_Arrow:
		case ETFClassID::CTFProjectile_HealingBolt:
		case ETFClassID::CTFProjectile_Flare:
			if (!pProjectile->As<CTFBaseRocket>()->m_iDeflected())
			{
				const Vec3& vInitial = pProjectile->As<CTFBaseRocket>()->m_vInitialVelocity();
				return { vInitial.x, vInitial.y, pProjectile->GetAbsVelocity().z };
			}
			break;
		}
		return pProjectile->GetAbsVelocity();
	}
	inline float GetGravity(CBaseEntity* pProjectile, CTFWeaponBase* pWeapon = nullptr)
	{
		float flReturn = 0.f;

		switch (pProjectile->GetClassID())
		{
		case ETFClassID::CBaseGrenade:
		case ETFClassID::CTFWeaponBaseGrenadeProj:
		case ETFClassID::CTFWeaponBaseMerasmusGrenade:
		case ETFClassID::CTFGrenadePipebombProjectile:
		case ETFClassID::CTFStunBall:
		case ETFClassID::CTFBall_Ornament:
		case ETFClassID::CTFProjectile_Jar:
		case ETFClassID::CTFProjectile_Cleaver:
		case ETFClassID::CTFProjectile_JarGas:
		case ETFClassID::CTFProjectile_JarMilk:
		case ETFClassID::CTFProjectile_SpellBats:
		case ETFClassID::CTFProjectile_SpellKartBats:
		case ETFClassID::CTFProjectile_SpellMeteorShower:
		case ETFClassID::CTFProjectile_SpellMirv:
		case ETFClassID::CTFProjectile_SpellPumpkin:
		case ETFClassID::CTFProjectile_SpellSpawnBoss:
		case ETFClassID::CTFProjectile_SpellSpawnHorde:
		case ETFClassID::CTFProjectile_SpellSpawnZombie:
		case ETFClassID::CTFProjectile_SpellTransposeTeleport:
		case ETFClassID::CTFProjectile_Throwable:
		case ETFClassID::CTFProjectile_ThrowableBreadMonster:
		case ETFClassID::CTFProjectile_ThrowableBrick:
		case ETFClassID::CTFProjectile_ThrowableRepel:
			flReturn = DEFAULT_GRAVITY;
			break;
		case ETFClassID::CTFProjectile_HealingBolt:
			flReturn = 0.2f * SDK::GetGravity();
			break;
		case ETFClassID::CTFProjectile_Flare:
			flReturn = GetFlareGravity(pWeapon ? SDK::AttribHookValue(2000.f, "mult_projectile_speed", pWeapon)
				: pProjectile->As<CTFBaseRocket>()->m_vInitialVelocity().Length());
			break;
		case ETFClassID::CTFProjectile_Arrow:
			flReturn = pProjectile->As<CTFProjectile_Arrow>()->CanHeadshot()
				? Math::RemapVal(pProjectile->As<CTFProjectile_Arrow>()->m_vInitialVelocity().Length(), 1800.f, 2600.f, 0.5f, 0.1f) * SDK::GetGravity()
				: 0.2f * SDK::GetGravity();
			break;
		}
		return flReturn;
	}

	const SpecialProjectile_t* GetSpecial(int iSpecial);
	float GetSpecialHull(const SpecialProjectile_t* pSpecial);
	float GetSpecialDrag(const SpecialProjectile_t* pSpecial);
	const SpecialProjectile_t* m_pSpecial = nullptr;

	IPhysicsEnvironment* m_pEnv = nullptr;

	IPhysicsObject* m_pObj = nullptr;
	IPhysicsObject* m_pObjBox = nullptr;
	IPhysicsObject* m_pObjSpecial = nullptr;
	const CPhysCollide* m_pSpecialCollide = nullptr;
	float m_aSpecialDrag[ProjSpecialEnum::HeavyRock + 1] = {};
	const CPhysCollide* m_aSpecialDragFor[ProjSpecialEnum::HeavyRock + 1] = {};
	PhysicsObject_t m_tObj = {};
	bool m_bPhysics = false;
	bool m_bAngDrag = false;
	bool m_bVPhysics = false;

	ProjectileInfo* m_pCurrent = nullptr;
};

ADD_FEATURE(CProjectileSimulation, ProjSim);
