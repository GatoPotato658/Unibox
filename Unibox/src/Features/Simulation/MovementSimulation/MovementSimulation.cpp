#include "MovementSimulation.h"

#include "../CartSim/CartSim.h"
#include "../../Misc/Misc.h"
#include "../../Misc/AirMovement.h"
#include "../../Aimbot/AimbotProjectile/ProjProfiler.h"
#include <array>
#include <numbers>
#include <limits>

static constexpr float NonGroundVelocity = 250.f;
static constexpr float DuckSpeedCrop = 0.33333333f;
static constexpr float MovementMaxSpeed = 520.f;
static constexpr float EyeTurnFade = 0.79f;
static constexpr float EyeTurnMax = 12.f;
static constexpr float SweepFade = 0.97f;
static constexpr int MaxRecords = 66;
static constexpr int MaxRecordGap = 8;

struct FitSample_t
{
	Vec3 m_vOrigin = {};
	Vec3 m_vVelocity = {};
	int m_iTicks = 1;
	int m_iAge = 0;
	float m_flEyeYaw = 0.f;
	float m_flMaxSpeed = 0.f;
	bool m_bDucked = false;
	float m_flWeight = 1.f;
	float m_flEyeDelta = 0.f;
	Vec3 m_vEyeDir = {};
};

static inline float Heading(const Vec3& vVelocity)
{
	return Math::Rad2Deg(atan2f(vVelocity.y, vVelocity.x));
}

static inline Vec3 YawDirection(float flYaw)
{
	const float flRadians = Math::Deg2Rad(flYaw);
	return { cosf(flRadians), sinf(flRadians), 0.f };
}

static inline int GetMoveMode(CTFPlayer* pPlayer)
{
	if (pPlayer->m_nWaterLevel() >= 2)
		return MoveEnum::Swim;
	if (pPlayer->IsOnGround())
		return MoveEnum::Ground;
	return MoveEnum::Air;
}

static inline float GroundCap(float flMaxSpeed, bool bLostFooting, bool bCharging, float flChargeSpeed)
{
	const float flLimit = bCharging ? flChargeSpeed : MovementMaxSpeed;
	if (bLostFooting)
		return flLimit;
	return flMaxSpeed > 0.f ? std::min(flMaxSpeed, flLimit) : flLimit;
}

static inline float AirSurface(float flVelocityZ, float flGrounded, float flAirCurrent)
{
	return flVelocityZ > 0.f && flVelocityZ <= NonGroundVelocity ? 0.25f * flAirCurrent : flGrounded;
}

static inline void ClampVelocity(Vec3& vVelocity, float flMax)
{
	vVelocity.x = std::clamp(vVelocity.x, -flMax, flMax);
	vVelocity.y = std::clamp(vVelocity.y, -flMax, flMax);
	vVelocity.z = std::clamp(vVelocity.z, -flMax, flMax);
}

static inline void ClampSpeed2D(Vec3& vVelocity, float flMax)
{
	const float flSpeed = vVelocity.Length2D();
	if (flMax <= 0.f || flSpeed <= flMax)
		return;

	const float flScale = flMax / flSpeed;
	vVelocity.x *= flScale, vVelocity.y *= flScale;
}

static inline void ClampBackSpeed(Vec3& vVelocity, float flViewYaw, float flMax, const MovePhysics_t& tPhysics, const Vec3* pForward = nullptr)
{
	if (tPhysics.m_flClampBack >= 1.f || vVelocity.Length2D() <= tPhysics.m_flClampBackMin)
		return;

	const Vec3 vForward = pForward ? *pForward : YawDirection(flViewYaw);
	const float flForward = vVelocity.x * vForward.x + vVelocity.y * vForward.y;
	if (flForward >= 0.f)
		return;

	const float flRight = vVelocity.x * vForward.y - vVelocity.y * vForward.x;
	const float flBack = std::max(flForward, -flMax * tPhysics.m_flClampBack);
	vVelocity.x = vForward.x * flBack + vForward.y * flRight;
	vVelocity.y = vForward.y * flBack - vForward.x * flRight;
	ClampSpeed2D(vVelocity, flMax);
}

static inline void GroundFriction(Vec3& vVelocity, float flSurface, const MovePhysics_t& tPhysics)
{
	const float flSpeed = vVelocity.Length();
	if (flSpeed < 0.1f)
		return;

	const float flControl = std::max(flSpeed, tPhysics.m_flStopSpeed);
	const float flNewSpeed = std::max(0.f, flSpeed - flControl * tPhysics.m_flFriction * flSurface * TICK_INTERVAL);
	if (flNewSpeed != flSpeed)
		vVelocity *= flNewSpeed / flSpeed;
}

static inline void GroundAccelerate(Vec3& vVelocity, const Vec3& vWish, float flWishSpeed, float flSurface, bool bLostFooting, const MovePhysics_t& tPhysics)
{
	if (flWishSpeed <= 0.f)
		return;

	const float flMissing = flWishSpeed - vVelocity.Dot(vWish);
	if (flMissing <= 0.f)
		return;

	float flAccelerate = tPhysics.m_flAccelerate;
	const float flFriction = tPhysics.m_flFriction;
	if (flWishSpeed < 100.f * flFriction / flAccelerate && !bLostFooting)
		flAccelerate = std::max(vVelocity.Length(), tPhysics.m_flStopSpeed) * flFriction / flWishSpeed + 1.f;

	vVelocity += vWish * std::min(flAccelerate * flWishSpeed * TICK_INTERVAL * flSurface, flMissing);
}

static inline void AirAccelerate(Vec3& vVelocity, const Vec3& vWish, float flWishSpeed, float flCap, float flAccelerate, float flSurface)
{
	if (flWishSpeed <= 0.f)
		return;

	const float flMissing = std::min(flWishSpeed, flCap) - (vVelocity.x * vWish.x + vVelocity.y * vWish.y);
	if (flMissing <= 0.f)
		return;

	const float flGain = std::min(flAccelerate * flWishSpeed * TICK_INTERVAL * flSurface, flMissing);
	vVelocity.x += vWish.x * flGain, vVelocity.y += vWish.y * flGain;
}

static inline Vec3 ClipVelocity(const Vec3& vVelocity, const Vec3& vNormal, float flRedirect)
{
	Vec3 vOut = vVelocity - vNormal * vVelocity.Dot(vNormal);
	if (const float flAdjust = vOut.Dot(vNormal); flAdjust < 0.f)
		vOut -= vNormal * flAdjust;

	if (flRedirect > 0.f)
	{
		const float flLength = vOut.Length();
		if (flLength > 0.f)
			vOut *= (-vVelocity.Dot(vNormal) * flRedirect + flLength) / flLength;
	}
	return vOut;
}

static inline void TraceMove(const MoveStorage& tMoveStorage, const Vec3& vStart, const Vec3& vEnd, CGameTrace& trace, const Vec3* pMins = nullptr, const Vec3* pMaxs = nullptr)
{
	CTraceFilterCollideable filter(tMoveStorage.m_pPlayer);
	filter.m_iType = SKIP_CHECK;
	filter.m_iPlayer = PLAYER_NONE;
	filter.m_iObject = OBJECT_DEFAULT;
	filter.m_iTeam = tMoveStorage.m_iTeam;
	SDK::TraceHull(vStart, vEnd, pMins ? *pMins : tMoveStorage.m_vMins, pMaxs ? *pMaxs : tMoveStorage.m_vMaxs, tMoveStorage.m_nMask, &filter, &trace);
}

static inline int CheckWater(const MoveStorage& tMoveStorage)
{
	const Vec3& vOrigin = tMoveStorage.m_MoveData.m_vecAbsOrigin;
	auto fSubmerged = [&](float flHeight)
		{
			return I::EngineTrace->GetPointContents({ vOrigin.x, vOrigin.y, flHeight }) & MASK_WATER;
		};

	if (!fSubmerged(vOrigin.z + tMoveStorage.m_vMins.z + 1.f))
		return 0;
	if (fSubmerged(vOrigin.z + tMoveStorage.m_vViewOffset.z))
		return 3;
	if (fSubmerged(vOrigin.z + (tMoveStorage.m_vMins.z + tMoveStorage.m_vMaxs.z) * 0.5f + 12.f))
		return 2;
	return 1;
}

static bool CheckStuck(MoveStorage& tMoveStorage)
{
	static constexpr float flNear = 0.125f, flFar = 2.f;
	static const Vec3 aOffsets[] = {
		{ 0.f, 0.f, flNear }, { 0.f, 0.f, -flNear }, { flNear, 0.f, 0.f }, { -flNear, 0.f, 0.f }, { 0.f, flNear, 0.f }, { 0.f, -flNear, 0.f },
		{ flNear, flNear, flNear }, { -flNear, flNear, flNear }, { flNear, -flNear, flNear }, { -flNear, -flNear, flNear },
		{ flNear, flNear, -flNear }, { -flNear, flNear, -flNear }, { flNear, -flNear, -flNear }, { -flNear, -flNear, -flNear },
		{ 0.f, 0.f, 1.f }, { 0.f, 0.f, 6.f }, { flFar, 0.f, 0.f }, { -flFar, 0.f, 0.f }, { 0.f, flFar, 0.f }, { 0.f, -flFar, 0.f },
		{ flFar, flFar, 1.f }, { -flFar, flFar, 1.f }, { flFar, -flFar, 1.f }, { -flFar, -flFar, 1.f },
		{ flFar, flFar, 6.f }, { -flFar, flFar, 6.f }, { flFar, -flFar, 6.f }, { -flFar, -flFar, 6.f }
	};

	Vec3& vOrigin = tMoveStorage.m_MoveData.m_vecAbsOrigin;

	CGameTrace trace = {};
	TraceMove(tMoveStorage, vOrigin, vOrigin, trace);
	if (!trace.startsolid)
		return false;

	for (auto& vOffset : aOffsets)
	{
		TraceMove(tMoveStorage, vOrigin + vOffset, vOrigin + vOffset, trace);
		if (trace.startsolid)
			continue;

		vOrigin += vOffset;
		tMoveStorage.m_iWaterLevel = CheckWater(tMoveStorage);
		return false;
	}
	return true;
}

static bool TouchGroundInQuadrants(const MoveStorage& tMoveStorage, const Vec3& vStart, const Vec3& vEnd, CGameTrace& tGround)
{
	const Vec3& vMins = tMoveStorage.m_vMins, &vMaxs = tMoveStorage.m_vMaxs;
	const Vec3 aMins[4] = {
		vMins,
		{ std::max(0.f, vMins.x), std::max(0.f, vMins.y), vMins.z },
		{ vMins.x, std::max(0.f, vMins.y), vMins.z },
		{ std::max(0.f, vMins.x), vMins.y, vMins.z }
	};
	const Vec3 aMaxs[4] = {
		{ std::min(0.f, vMaxs.x), std::min(0.f, vMaxs.y), vMaxs.z },
		vMaxs,
		{ std::min(0.f, vMaxs.x), vMaxs.y, vMaxs.z },
		{ vMaxs.x, std::min(0.f, vMaxs.y), vMaxs.z }
	};

	for (int i = 0; i < 4; i++)
	{
		CGameTrace trace = {};
		TraceMove(tMoveStorage, vStart, vEnd, trace, &aMins[i], &aMaxs[i]);
		if (trace.m_pEnt && trace.plane.normal.z >= 0.7f)
		{
			const float flFraction = tGround.fraction;
			const Vec3 vEndPos = tGround.endpos;
			tGround = trace;
			tGround.fraction = flFraction, tGround.endpos = vEndPos;
			return true;
		}
	}
	return false;
}

static void CategorizePosition(MoveStorage& tMoveStorage)
{
	auto& tMoveData = tMoveStorage.m_MoveData;
	auto& tPhysics = tMoveStorage.m_tPhysics;
	Vec3& vOrigin = tMoveData.m_vecAbsOrigin;
	Vec3& vVelocity = tMoveData.m_vecVelocity;

	const bool bWasGround = tMoveStorage.m_bOnGround;
	tMoveStorage.m_flSurfaceFriction = 1.f;
	tMoveStorage.m_iWaterLevel = CheckWater(tMoveStorage);

	if (vVelocity.z > NonGroundVelocity)
	{
		tMoveStorage.m_bOnGround = false;
		return;
	}

	const bool bRetain = bWasGround && tMoveStorage.m_iWaterLevel < 3;
	const Vec3 vProbe = { vOrigin.x, vOrigin.y, vOrigin.z - 2.f - (bRetain ? tPhysics.m_flStepSize : 0.f) };

	CGameTrace trace = {};
	TraceMove(tMoveStorage, vOrigin, vProbe, trace);
	CGameTrace tGround = trace;
	const bool bWalkable = trace.fraction != 1.f && trace.plane.normal.z >= 0.7f;

	bool bInAir = false, bSteep = false;
	float flFrictionMult = 1.f;
	if (tMoveStorage.m_bLostFooting)
	{
		const float flAway = vVelocity.Dot(trace.plane.normal);
		if (flAway > 0.f)
			bInAir = true;
		else if ((vVelocity - trace.plane.normal * flAway).Length() >= tPhysics.m_flRestick)
			flFrictionMult = tPhysics.m_flLostFootingFriction;
		else
			tMoveStorage.m_bLostFooting = false;
	}

	if (!bInAir && !bWalkable && ((trace.fraction == 1.f && !trace.startsolid) || !TouchGroundInQuadrants(tMoveStorage, vOrigin, vProbe, tGround)))
		bInAir = bSteep = true;

	if (bInAir || !tGround.m_pEnt)
	{
		tMoveStorage.m_bOnGround = false;
		if (bSteep && vVelocity.z > 0.f)
			tMoveStorage.m_flSurfaceFriction = 0.25f;
		if (tMoveStorage.m_bAirCurrent)
			tMoveStorage.m_flSurfaceFriction *= tPhysics.m_flAirCurrentFriction;
		return;
	}

	tMoveStorage.m_bOnGround = true;
	tMoveStorage.m_bAirCurrent = false;
	tMoveStorage.m_flSurfaceFriction = flFrictionMult;
	vVelocity.z = 0.f;

	if (bRetain && bWalkable && trace.fraction > 0.f && trace.fraction < 1.f && !trace.startsolid
		&& fabsf(vOrigin.z - trace.endpos.z) > 0.5f / 16.f)
	{
		vOrigin.z = trace.endpos.z;
		tMoveStorage.m_iWaterLevel = CheckWater(tMoveStorage);
	}
}

static void TryPlayerMove(MoveStorage& tMoveStorage, float flRedirect = 0.f)
{
	static constexpr int iMaxBumps = 4, iMaxPlanes = 5;

	Vec3& vOrigin = tMoveStorage.m_MoveData.m_vecAbsOrigin;
	Vec3& vVelocity = tMoveStorage.m_MoveData.m_vecVelocity;

	Vec3 aPlanes[iMaxPlanes] = {};
	int iPlanes = 0;
	const Vec3 vPrimal = vVelocity;
	Vec3 vOriginal = vVelocity;
	float flTimeLeft = TICK_INTERVAL, flAllFraction = 0.f;

	for (int iBump = 0; iBump < iMaxBumps; iBump++)
	{
		if (vVelocity.IsZero(0.00001f))
			break;

		CGameTrace trace = {};
		TraceMove(tMoveStorage, vOrigin, vOrigin + vVelocity * flTimeLeft, trace);
		if (trace.allsolid)
		{
			vVelocity = {};
			return;
		}

		flAllFraction += trace.fraction;
		if (trace.fraction > 0.f)
		{
			if (iBump > 0 && trace.fraction == 1.f)
			{
				CGameTrace tStuck = {};
				TraceMove(tMoveStorage, trace.endpos, trace.endpos, tStuck);
				if (tStuck.startsolid || tStuck.fraction != 1.f)
				{
					vVelocity = {};
					break;
				}
			}
			vOrigin = trace.endpos;
			vOriginal = vVelocity;
			iPlanes = 0;
		}
		if (trace.fraction == 1.f)
			break;

		flTimeLeft -= flTimeLeft * trace.fraction;
		if (iPlanes >= iMaxPlanes)
		{
			vVelocity = {};
			break;
		}

		aPlanes[iPlanes++] = trace.plane.normal;
		if (iPlanes == 1 && !tMoveStorage.m_bOnGround)
		{
			vVelocity = vOriginal = ClipVelocity(vOriginal, aPlanes[0], flRedirect);
			continue;
		}

		int i = 0;
		for (; i < iPlanes; i++)
		{
			vVelocity = ClipVelocity(vOriginal, aPlanes[i], flRedirect);

			int j = 0;
			for (; j < iPlanes; j++)
			{
				if (j != i && vVelocity.Dot(aPlanes[j]) < 0.f)
					break;
			}
			if (j == iPlanes)
				break;
		}

		if (i == iPlanes)
		{
			if (iPlanes != 2)
			{
				vVelocity = {};
				break;
			}

			const Vec3 vCrease = aPlanes[0].Cross(aPlanes[1]).Normalized();
			vVelocity = vCrease * vCrease.Dot(vVelocity);
		}

		if (vVelocity.Dot(vPrimal) <= 0.f)
		{
			vVelocity = {};
			break;
		}
	}

	if (!flAllFraction)
		vVelocity = {};
}

static void StepMove(MoveStorage& tMoveStorage)
{
	Vec3& vOrigin = tMoveStorage.m_MoveData.m_vecAbsOrigin;
	Vec3& vVelocity = tMoveStorage.m_MoveData.m_vecVelocity;
	const float flStep = tMoveStorage.m_tPhysics.m_flStepSize + DIST_EPSILON;
	const Vec3 vStartOrigin = vOrigin, vStartVelocity = vVelocity;

	CGameTrace trace = {};
	TraceMove(tMoveStorage, vStartOrigin, vStartOrigin + Vec3(0.f, 0.f, flStep), trace);
	if (!trace.startsolid && !trace.allsolid)
		vOrigin = trace.endpos;

	TryPlayerMove(tMoveStorage);

	TraceMove(tMoveStorage, vOrigin, vOrigin - Vec3(0.f, 0.f, flStep), trace);
	if (!trace.startsolid && !trace.allsolid)
		vOrigin = trace.endpos;

	if (trace.fraction != 1.f && trace.plane.normal.z < 0.7f || vOrigin == vStartOrigin)
	{
		vOrigin = vStartOrigin, vVelocity = vStartVelocity;
		TryPlayerMove(tMoveStorage);
	}
}

static void GetWish(const MoveStorage& tMoveStorage, bool bGround, Vec3& vWish, float& flWishSpeed)
{
	const auto& tMoveData = tMoveStorage.m_MoveData;
	const auto& tPhysics = tMoveStorage.m_tPhysics;
	const auto& tController = bGround ? tMoveStorage.m_tGround : tMoveStorage.m_tAir;
	const float flCrop = bGround && tMoveStorage.m_bDucked ? DuckSpeedCrop : 1.f;
	const float flCap = bGround
		? GroundCap(tMoveData.m_flMaxSpeed, tMoveStorage.m_bLostFooting, tMoveStorage.m_bCharging, tPhysics.m_flChargeSpeed)
		: tMoveData.m_flMaxSpeed;

	vWish = {}, flWishSpeed = 0.f;
	switch (tController.m_iModel)
	{
	case MoveModelEnum::Input:
	{
		Vec3 vForward, vRight; Math::AngleVectors({ 0.f, tMoveData.m_vecViewAngles.y, 0.f }, &vForward, &vRight);
		const Vec3 vWishVel = vForward * tMoveData.m_flForwardMove + vRight * tMoveData.m_flSideMove;
		flWishSpeed = vWishVel.Length2D();
		if (flWishSpeed <= 0.f)
			return;
		vWish = { vWishVel.x / flWishSpeed, vWishVel.y / flWishSpeed, 0.f };
		flWishSpeed = std::min(flWishSpeed, tMoveData.m_flMaxSpeed) * flCrop;
		return;
	}
	case MoveModelEnum::World:
		vWish = YawDirection(tController.m_flYaw);
		flWishSpeed = tController.m_flScale * flCap * flCrop;
		return;
	case MoveModelEnum::View:
		vWish = YawDirection(tMoveStorage.m_flViewYaw + tController.m_flYaw);
		flWishSpeed = tController.m_flScale * flCap * flCrop;
		return;
	case MoveModelEnum::Sweep:
		vWish = YawDirection(Heading(tMoveData.m_vecVelocity) + tController.m_flYaw * tMoveStorage.m_flSweepKept);
		flWishSpeed = tController.m_flScale * flCap;
		return;
	case MoveModelEnum::Charge:
		vWish = YawDirection(tMoveStorage.m_flViewYaw);
		flWishSpeed = tPhysics.m_flChargeSpeed * flCrop;
		return;
#ifdef _DEBUG
	case MoveModelEnum::Neural:
	{
		const auto tKnot = tMoveStorage.m_tNeural.SampleAtTick(tMoveStorage.m_iNeuralStep + 1);
		Vec3 vForward, vRight;
		Math::AngleVectors({ 0.f, tMoveStorage.m_flViewYaw, 0.f }, &vForward, &vRight);
		const Vec3 vWishVel = vForward * tKnot.m_flWishFwd + vRight * tKnot.m_flWishSide;
		const float flMag = vWishVel.Length2D();
		if (flMag <= 1e-5f)
			return;
		vWish = { vWishVel.x / flMag, vWishVel.y / flMag, 0.f };
		const float flNeuralCrop = (bGround && (tMoveStorage.m_bDucked || tKnot.m_flDuckProb >= 0.5f)) ? DuckSpeedCrop : 1.f;
		flWishSpeed = std::min(flMag, 1.f) * flCap * flNeuralCrop;
		return;
	}
#endif
	}
}

static void WalkMove(MoveStorage& tMoveStorage)
{
	auto& tMoveData = tMoveStorage.m_MoveData;
	auto& tPhysics = tMoveStorage.m_tPhysics;
	Vec3& vVelocity = tMoveData.m_vecVelocity;

	Vec3 vWish; float flWishSpeed; GetWish(tMoveStorage, true, vWish, flWishSpeed);
	GroundAccelerate(vVelocity, vWish, flWishSpeed, tMoveStorage.m_flSurfaceFriction, tMoveStorage.m_bLostFooting, tPhysics);

	const float flCap = GroundCap(tMoveData.m_flMaxSpeed, tMoveStorage.m_bLostFooting, tMoveStorage.m_bCharging, tPhysics.m_flChargeSpeed);
	ClampSpeed2D(vVelocity, flCap);
	ClampBackSpeed(vVelocity, tMoveData.m_vecViewAngles.y, flCap, tPhysics);

	if (vVelocity.Length() < 1.f)
	{
		vVelocity = {};
		return;
	}

	Vec3& vOrigin = tMoveData.m_vecAbsOrigin;
	CGameTrace trace = {};
	TraceMove(tMoveStorage, vOrigin, { vOrigin.x + vVelocity.x * TICK_INTERVAL, vOrigin.y + vVelocity.y * TICK_INTERVAL, vOrigin.z }, trace);
	if (trace.fraction == 1.f)
	{
		vOrigin = trace.endpos;
		return;
	}

	StepMove(tMoveStorage);
}

static void AirMove(MoveStorage& tMoveStorage)
{
	auto& tPhysics = tMoveStorage.m_tPhysics;
	Vec3& vVelocity = tMoveStorage.m_MoveData.m_vecVelocity;

	Vec3 vWish; float flWishSpeed; GetWish(tMoveStorage, false, vWish, flWishSpeed);
	const float flAirCurrent = tMoveStorage.m_bAirCurrent ? tPhysics.m_flAirCurrentFriction : 1.f;
	const float flAccelerate = tPhysics.m_flAirAccelerate * (tMoveStorage.m_bAirCurrent ? tPhysics.m_flAirCurrentControl : 1.f);
	AirAccelerate(vVelocity, vWish, flWishSpeed, tPhysics.m_flAirCap, flAccelerate, tMoveStorage.m_flSurfaceFriction * flAirCurrent);

	TryPlayerMove(tMoveStorage, tMoveStorage.m_bAirCurrent ? std::clamp(1.f - tPhysics.m_flAirCurrentFriction, 0.f, 1.f) : 0.f);
}

static void WaterMove(MoveStorage& tMoveStorage)
{
	auto& tPhysics = tMoveStorage.m_tPhysics;
	Vec3& vVelocity = tMoveStorage.m_MoveData.m_vecVelocity;

	Vec3 vWish = {};
	float flWishSpeed = 0.f;
	const bool bUseGround = tMoveStorage.m_bOnGround || tMoveStorage.m_tAir.m_iModel == MoveModelEnum::None;
	GetWish(tMoveStorage, bUseGround, vWish, flWishSpeed);
	if (flWishSpeed > 0.f)
	{
		flWishSpeed = std::min(flWishSpeed, tMoveStorage.m_MoveData.m_flMaxSpeed) * 0.8f;
	}
	else if (tMoveStorage.m_bLocal && tMoveStorage.m_MoveData.m_flUpMove != 0.f)
	{
		vWish = { 0.f, 0.f, tMoveStorage.m_MoveData.m_flUpMove > 0.f ? 1.f : -1.f };
		flWishSpeed = std::min(fabsf(tMoveStorage.m_MoveData.m_flUpMove), tMoveStorage.m_MoveData.m_flMaxSpeed) * 0.8f;
	}
	else
	{
		vWish = { 0.f, 0.f, -1.f };
		flWishSpeed = 60.f * 0.8f;
	}

	float flNewSpeed = 0.f;
	const float flSpeed = vVelocity.Length();
	if (flSpeed > 0.f)
	{
		const float flDrag = TICK_INTERVAL * flSpeed * tPhysics.m_flFriction * tMoveStorage.m_flSurfaceFriction;
		flNewSpeed = std::max(0.f, flSpeed - flDrag);
		if (flNewSpeed < 0.1f)
			flNewSpeed = 0.f;
		vVelocity *= flNewSpeed / flSpeed;
	}

	if (flWishSpeed >= 0.1f)
	{
		const float flMissing = flWishSpeed - flNewSpeed;
		if (flMissing > 0.f)
			vVelocity += vWish * std::min(tPhysics.m_flAccelerate * flWishSpeed * TICK_INTERVAL * tMoveStorage.m_flSurfaceFriction, flMissing);
	}

	if (tMoveStorage.m_bOnGround)
		StepMove(tMoveStorage);
	else
		TryPlayerMove(tMoveStorage);
}

static void StepFit(Vec3& vPosition, Vec3& vVelocity, const MoveController_t& tController, const Vec3& vCtrlDir, bool bGround, float flEyeYaw, const Vec3* pEyeDir, float flMaxSpeed, bool bDucked, const MovePhysics_t& tPhysics, float flSweepKept = 1.f)
{
	const float flCap = bGround ? GroundCap(flMaxSpeed, false, false, 0.f) * (bDucked ? DuckSpeedCrop : 1.f) : flMaxSpeed;

	Vec3 vWish = {}; float flWishSpeed = 0.f;
	switch (tController.m_iModel)
	{
	case MoveModelEnum::World:
		vWish = vCtrlDir;
		flWishSpeed = tController.m_flScale * flCap;
		break;
	case MoveModelEnum::View:
		vWish = pEyeDir
			? Vec3{ pEyeDir->x * vCtrlDir.x - pEyeDir->y * vCtrlDir.y, pEyeDir->x * vCtrlDir.y + pEyeDir->y * vCtrlDir.x, 0.f }
			: YawDirection(flEyeYaw + tController.m_flYaw);
		flWishSpeed = tController.m_flScale * flCap;
		break;
	case MoveModelEnum::Sweep:
	{
		const Vec3 vTurn = flSweepKept == 1.f ? vCtrlDir : YawDirection(tController.m_flYaw * flSweepKept);
		const float flVel = vVelocity.Length2D();
		const Vec3 vVelDir = flVel > 0.f ? Vec3(vVelocity.x / flVel, vVelocity.y / flVel, 0.f) : Vec3(1.f, 0.f, 0.f);
		vWish = { vVelDir.x * vTurn.x - vVelDir.y * vTurn.y, vVelDir.x * vTurn.y + vVelDir.y * vTurn.x, 0.f };
		flWishSpeed = tController.m_flScale * flCap;
		break;
	}
	}

	if (bGround)
	{
		const float flGroundCap = GroundCap(flMaxSpeed, false, false, 0.f);
		GroundFriction(vVelocity, 1.f, tPhysics);
		GroundAccelerate(vVelocity, vWish, flWishSpeed, 1.f, false, tPhysics);
		ClampSpeed2D(vVelocity, flGroundCap);
		ClampBackSpeed(vVelocity, flEyeYaw, flGroundCap, tPhysics, pEyeDir);
		vPosition += vVelocity * TICK_INTERVAL;
		return;
	}

	vVelocity.z -= tPhysics.m_flGravity * TICK_INTERVAL * 0.5f;
	AirAccelerate(vVelocity, vWish, flWishSpeed, tPhysics.m_flAirCap, tPhysics.m_flAirAccelerate, AirSurface(vVelocity.z, 1.f, 1.f));
	vPosition += vVelocity * TICK_INTERVAL;
	vVelocity.z -= tPhysics.m_flGravity * TICK_INTERVAL * 0.5f;
}

static float EvaluateFit(const std::vector<FitSample_t>& vSamples, bool bGround, const MoveController_t& tController, const MovePhysics_t& tPhysics, float flLimit = std::numeric_limits<float>::max())
{
	const Vec3 vCtrlDir = YawDirection(tController.m_flYaw);
	Vec3 vVelocity = vSamples.front().m_vVelocity;
	if (bGround)
		vVelocity.z = 0.f;
	else
		vVelocity.z -= tPhysics.m_flGravity * TICK_INTERVAL * vSamples.front().m_iTicks * 0.5f;

	float flError = 0.f, flWeight = 0.f;
	float flSweepKept = 1.f;
	for (size_t i = 1; i < vSamples.size(); i++)
	{
		auto& tFrom = vSamples[i - 1], &tTo = vSamples[i];
		const float flEyeDelta = tTo.m_flEyeDelta;

		Vec3 vPosition = tFrom.m_vOrigin;
		for (int n = 1; n <= tTo.m_iTicks; n++)
		{
			StepFit(vPosition, vVelocity, tController, vCtrlDir, bGround, tFrom.m_flEyeYaw + flEyeDelta * n / tTo.m_iTicks, n == tTo.m_iTicks ? &tTo.m_vEyeDir : nullptr, tTo.m_flMaxSpeed, tTo.m_bDucked, tPhysics, flSweepKept);
			if (!bGround)
				flSweepKept *= SweepFade;
		}

		const float flSampleWeight = tTo.m_flWeight;
		flError += (vPosition - tTo.m_vOrigin).Length2DSqr() * flSampleWeight;
		if (flError >= flLimit)
			return std::numeric_limits<float>::max();
		flWeight += flSampleWeight;
	}
	return flWeight > 0.f ? flError / flWeight : std::numeric_limits<float>::max();
}

static constexpr int ChangeTicks = 3;
static constexpr float ChangeEvidence = 16.f;
static constexpr float ChiMedian = 1.3862944f;
static constexpr int KeyCount = 9;
static constexpr int ReleaseKey = KeyCount - 1;
static const MoveController_t aKeys[KeyCount] = {
	{ MoveModelEnum::View, 0.f }, { MoveModelEnum::View, 45.f }, { MoveModelEnum::View, 90.f }, { MoveModelEnum::View, 135.f },
	{ MoveModelEnum::View, 180.f }, { MoveModelEnum::View, -135.f }, { MoveModelEnum::View, -90.f }, { MoveModelEnum::View, -45.f },
	{ MoveModelEnum::None }
};

static float GapVariance(int iFromTicks, int iToTicks)
{
	static constexpr float flQuantize = PLAYER_ORIGIN_COMPRESSION * PLAYER_ORIGIN_COMPRESSION / 12.f;
	const float flRatio = float(iToTicks) / iFromTicks;
	return flQuantize * (1.f + (1.f + flRatio) * (1.f + flRatio) + flRatio * flRatio);
}

static float EvaluateGap(const FitSample_t& tFrom, const FitSample_t& tTo, bool bGround, const MoveController_t& tController, const Vec3& vCtrlDir, const MovePhysics_t& tPhysics)
{
	Vec3 vVelocity = tFrom.m_vVelocity, vPosition = tFrom.m_vOrigin;
	if (bGround)
		vVelocity.z = 0.f;
	else
		vVelocity.z -= tPhysics.m_flGravity * TICK_INTERVAL * tFrom.m_iTicks * 0.5f;

	const float flEyeDelta = tTo.m_flEyeDelta;
	float flSweepKept = 1.f;
	for (int n = 1; n <= tTo.m_iTicks; n++)
	{
		StepFit(vPosition, vVelocity, tController, vCtrlDir, bGround, tFrom.m_flEyeYaw + flEyeDelta * n / tTo.m_iTicks, n == tTo.m_iTicks ? &tTo.m_vEyeDir : nullptr, tTo.m_flMaxSpeed, tTo.m_bDucked, tPhysics, flSweepKept);
		if (!bGround)
			flSweepKept *= SweepFade;
	}

	return (vPosition - tTo.m_vOrigin).Length2DSqr() / GapVariance(tFrom.m_iTicks, tTo.m_iTicks);
}

static void FitChange(const std::vector<FitSample_t>& vSamples, bool bGround, const MovePhysics_t& tPhysics, MoveController_t& tBest, float& flBest, int& iEvidenceTicks)
{
	static const Vec3 aKeyDirs[KeyCount] = {
		YawDirection(aKeys[0].m_flYaw), YawDirection(aKeys[1].m_flYaw), YawDirection(aKeys[2].m_flYaw),
		YawDirection(aKeys[3].m_flYaw), YawDirection(aKeys[4].m_flYaw), YawDirection(aKeys[5].m_flYaw),
		YawDirection(aKeys[6].m_flYaw), YawDirection(aKeys[7].m_flYaw), YawDirection(aKeys[8].m_flYaw)
	};
	const Vec3 vBestDir = YawDirection(tBest.m_flYaw);

	const size_t iLast = vSamples.size() - 1;
	std::array<float, KeyCount + 1> aSums[MaxRecords];
	aSums[0] = {};
	float aResidual[MaxRecords];
	for (size_t i = 1; i <= iLast; i++)
	{
		float flMin = std::numeric_limits<float>::max();
		for (int k = 0; k < KeyCount; k++)
		{
			const float flGap = EvaluateGap(vSamples[i - 1], vSamples[i], bGround, aKeys[k], aKeyDirs[k], tPhysics);
			aSums[i][k] = aSums[i - 1][k] + flGap;
			flMin = std::min(flMin, flGap);
		}
		aResidual[i - 1] = flMin;
		aSums[i][KeyCount] = tBest.m_iModel == MoveModelEnum::None || tBest.m_iModel == MoveModelEnum::Stop
			? aSums[i][ReleaseKey] : aSums[i - 1][KeyCount] + EvaluateGap(vSamples[i - 1], vSamples[i], bGround, tBest, vBestDir, tPhysics);
	}
	auto fSum = [&](size_t iFrom, size_t iTo, int k) { return aSums[iTo][k] - aSums[iFrom - 1][k]; };
	std::nth_element(aResidual, aResidual + iLast / 2, aResidual + iLast);
	const float flThreshold = ChangeEvidence * std::max(aResidual[iLast / 2] / ChiMedian, 1.f);

	size_t iSince = 1;
	int iKey = ReleaseKey;
	for (int k = 0; k < ReleaseKey; k++)
	{
		if (aSums[1][k] < aSums[1][iKey])
			iKey = k;
	}

	for (size_t i = 2; i <= iLast; i++)
	{
		int iTop = -1; size_t iTopFrom = i; float flTop = flThreshold;
		int iTicks = 0;
		for (size_t j = i; j > iSince && iTicks < ChangeTicks; j--)
		{
			iTicks += vSamples[j].m_iTicks;
			for (int k = 0; k < KeyCount; k++)
			{
				if (const float flEvidence = fSum(j, i, iKey) - fSum(j, i, k); flEvidence >= flTop)
					iTop = k, iTopFrom = j, flTop = flEvidence;
			}
		}
		if (iTop != -1)
			iKey = iTop, iSince = iTopFrom;
	}

	const float flSuffix = fSum(iSince, iLast, iKey);
	const float flSuffixMean = flSuffix / float(iLast - iSince + 1);
	if (flSuffixMean > 128.f || fSum(iSince, iLast, KeyCount) - flSuffix < flThreshold)
		return;
	if (!bGround && iKey != ReleaseKey && fSum(iSince, iLast, ReleaseKey) - flSuffix < flThreshold)
		iKey = ReleaseKey;

	iEvidenceTicks = 0;
	for (size_t i = iSince; i <= iLast; i++)
		iEvidenceTicks += std::max(vSamples[i].m_iTicks, 1);

	tBest = aKeys[iKey];
	if (bGround && tBest.m_iModel == MoveModelEnum::None)
		tBest.m_iModel = MoveModelEnum::Stop;
	flBest = std::min(flBest, flSuffixMean * (PLAYER_ORIGIN_COMPRESSION * PLAYER_ORIGIN_COMPRESSION * 0.5f));
}

static MoveController_t OptimizeFit(const std::vector<FitSample_t>& vSamples, bool bGround, std::initializer_list<MoveController_t> lSeeds, bool bScale, const MovePhysics_t& tPhysics, float& flError)
{
	MoveController_t tBest = *lSeeds.begin();
	flError = std::numeric_limits<float>::max();
	float flWeight = 0.f;
	for (size_t i = 1; i < vSamples.size(); i++)
		flWeight += vSamples[i].m_flWeight;
	for (auto& tSeed : lSeeds)
	{
		if (flError < std::numeric_limits<float>::max() && tSeed.m_flYaw == tBest.m_flYaw)
			continue;
		const float flSeedError = EvaluateFit(vSamples, bGround, tSeed, tPhysics);
		if (flSeedError < flError)
			tBest = tSeed, flError = flSeedError;
	}

	for (float flStep : { 24.f, 12.f, 6.f, 3.f, 1.5f, 0.75f })
	{
		const float flScaleStep = flStep / 48.f;
		for (int iIteration = 0; iIteration < 4; iIteration++)
		{
			if (!flError)
				return tBest;
			bool bImproved = false, bYawImproved = false, bScaleImproved = false;
			for (int iSign = -1; iSign <= 1; iSign += 2)
			{
				if (!bYawImproved)
				{
					MoveController_t tTry = tBest;
					tTry.m_flYaw = Math::NormalizeAngle(tTry.m_flYaw + flStep * iSign);
					if (const float flTry = EvaluateFit(vSamples, bGround, tTry, tPhysics, flError * flWeight); flTry < flError)
						tBest = tTry, flError = flTry, bImproved = true, bYawImproved = true;
				}

				if (!bScale || bScaleImproved)
					continue;

				MoveController_t tTry = tBest;
				tTry.m_flScale = std::clamp(tTry.m_flScale + flScaleStep * iSign, 0.f, 1.f);
				if (tTry.m_flScale == tBest.m_flScale)
					continue;
				if (const float flTry = EvaluateFit(vSamples, bGround, tTry, tPhysics, flError * flWeight); flTry < flError)
					tBest = tTry, flError = flTry, bImproved = true, bScaleImproved = true;
			}
			if (!bImproved)
				break;
		}
	}
	return tBest;
}

static inline Vec3 RelativeDirection(const Vec3& vDir, const Vec3& vForward)
{
	return { vDir.x * vForward.x + vDir.y * vForward.y, vDir.y * vForward.x - vDir.x * vForward.y, 0.f };
}

static inline float MeanHeading(const Vec3& vSum, float flFallback)
{
	return vSum.x || vSum.y ? Heading(vSum) : flFallback;
}

static inline float FitConfidence(float flError)
{
	return std::clamp(1.f - (sqrtf(flError) - 0.5f) / 6.f, 0.f, 1.f);
}

static inline float EvidenceConfidence(int iTicks)
{
	return std::clamp(float(iTicks) / 24.f, 0.f, 1.f);
}

static bool AirVelocityBreak(const MoveData& tOlder, const MoveData& tNewer, const MovePhysics_t& tPhysics)
{
	const int iOldTicks = std::max(tOlder.m_iTicks, 1);
	const int iNewTicks = std::max(tNewer.m_iTicks, 1);
	const float flMidTicks = 0.5f * float(iOldTicks + iNewTicks);
	const float flQuantRate = (PLAYER_ORIGIN_COMPRESSION / TICK_INTERVAL) * (1.f / float(iOldTicks) + 1.f / float(iNewTicks));

	const float flMaxSpeed = std::max(tOlder.m_flMaxSpeed, tNewer.m_flMaxSpeed);
	const float flMaxAccelPerTick = std::max(tPhysics.m_flAirAccelerate * flMaxSpeed * TICK_INTERVAL, tPhysics.m_flAirCap);
	const float flMaxDv2D = flMaxAccelPerTick * (flMidTicks + 0.5f) + 1.415f * flQuantRate + 15.f;
	if ((tNewer.m_vVelocity - tOlder.m_vVelocity).Length2D() > flMaxDv2D)
		return true;

	const float flExpectedDz = -tPhysics.m_flGravity * flMidTicks * TICK_INTERVAL;
	if (fabsf((tNewer.m_vVelocity.z - tOlder.m_vVelocity.z) - flExpectedDz) > flQuantRate + 30.f)
		return true;

	return false;
}

static bool FitLine2D(const std::vector<FitSample_t>& vSamples, Vec3& vChordVel, float& flMaxDev, float& flRmsDev)
{
	const size_t n = vSamples.size();
	if (n < 2)
		return false;

	float flSumT = 0.f, flSumX = 0.f, flSumY = 0.f;
	float flT = 0.f;
	for (size_t i = 0; i < n; i++)
	{
		if (i > 0)
			flT += TICKS_TO_TIME(std::max(vSamples[i].m_iTicks, 1));
		flSumT += flT;
		flSumX += vSamples[i].m_vOrigin.x;
		flSumY += vSamples[i].m_vOrigin.y;
	}
	if (flT <= 0.f)
		return false;

	const float flInvN = 1.f / float(n);
	const float flMeanT = flSumT * flInvN;
	const float flMeanX = flSumX * flInvN;
	const float flMeanY = flSumY * flInvN;

	float flStt = 0.f, flStx = 0.f, flSty = 0.f;
	flT = 0.f;
	for (size_t i = 0; i < n; i++)
	{
		if (i > 0)
			flT += TICKS_TO_TIME(std::max(vSamples[i].m_iTicks, 1));
		const float flDt = flT - flMeanT;
		flStt += flDt * flDt;
		flStx += flDt * (vSamples[i].m_vOrigin.x - flMeanX);
		flSty += flDt * (vSamples[i].m_vOrigin.y - flMeanY);
	}
	if (flStt <= 1e-8f)
		return false;

	const float flVx = flStx / flStt;
	const float flVy = flSty / flStt;
	const float flX0 = flMeanX - flVx * flMeanT;
	const float flY0 = flMeanY - flVy * flMeanT;

	float flMaxSqr = 0.f, flSumSqr = 0.f;
	flT = 0.f;
	for (size_t i = 0; i < n; i++)
	{
		if (i > 0)
			flT += TICKS_TO_TIME(std::max(vSamples[i].m_iTicks, 1));
		const float flDx = vSamples[i].m_vOrigin.x - (flX0 + flVx * flT);
		const float flDy = vSamples[i].m_vOrigin.y - (flY0 + flVy * flT);
		const float flSqr = flDx * flDx + flDy * flDy;
		if (flSqr > flMaxSqr)
			flMaxSqr = flSqr;
		flSumSqr += flSqr;
	}

	vChordVel = { flVx, flVy, 0.f };
	flMaxDev = sqrtf(flMaxSqr);
	flRmsDev = sqrtf(flSumSqr * flInvN);
	return true;
}

static void ResolveWall(CTFPlayer* pPlayer, MoveData& tRecord, const MoveData& tPrev)
{
	if (tRecord.m_bWallChecked)
		return;

	tRecord.m_bWallChecked = true;
	tRecord.m_bWall = false;
	if (!pPlayer || tPrev.m_vVelocity.Length2D() <= 60.f)
		return;

	const int iTicks = std::max(tRecord.m_iTicks, 1);
	CGameTrace trace = {};
	CTraceFilterWorldAndPropsOnly filter(pPlayer);
	const Vec3 vMins = pPlayer->m_vecMins() + PLAYER_ORIGIN_COMPRESSION;
	const Vec3 vMaxs = pPlayer->m_vecMaxs() - PLAYER_ORIGIN_COMPRESSION;
	SDK::TraceHull(tPrev.m_vOrigin, tPrev.m_vOrigin + tPrev.m_vVelocity * TICKS_TO_TIME(iTicks), vMins, vMaxs, pPlayer->SolidMask(), &filter, &trace);
	tRecord.m_bWall = trace.fraction < 1.f && trace.plane.normal.z < 0.7f && tPrev.m_vVelocity.Dot(trace.plane.normal) < -6.f;

	if (tRecord.m_bWall && tRecord.m_iMode == MoveEnum::Ground && tPrev.m_iMode == MoveEnum::Ground)
	{
		static auto sv_stepsize = H::ConVars.FindVar("sv_stepsize");
		const float flStepSize = sv_stepsize ? sv_stepsize->GetFloat() : 18.f;
		const float flDz = tRecord.m_vOrigin.z - tPrev.m_vOrigin.z;
		const Vec3 vStepVel(tPrev.m_vVelocity.x, tPrev.m_vVelocity.y, 0.f);
		if (flDz > 0.5f && flDz <= flStepSize * float(iTicks) + 1.f)
		{
			const float flStep = std::min(flDz + 0.5f, flStepSize * float(iTicks) + 1.f);
			CGameTrace stepTrace = {};
			SDK::TraceHull(tPrev.m_vOrigin, tPrev.m_vOrigin + Vec3(0.f, 0.f, flStep), vMins, vMaxs, pPlayer->SolidMask(), &filter, &stepTrace);
			if (!stepTrace.startsolid && !stepTrace.allsolid)
			{
				SDK::TraceHull(stepTrace.endpos, stepTrace.endpos + vStepVel * TICKS_TO_TIME(iTicks), vMins, vMaxs, pPlayer->SolidMask(), &filter, &stepTrace);
				tRecord.m_bWall = stepTrace.fraction < 1.f && stepTrace.plane.normal.z < 0.7f && vStepVel.Dot(stepTrace.plane.normal) < -6.f;
			}
		}
		else if (tPrev.m_vVelocity.z < -60.f && flDz <= 0.5f)
		{
			CGameTrace stepTrace = {};
			SDK::TraceHull(tPrev.m_vOrigin, tPrev.m_vOrigin + vStepVel * TICKS_TO_TIME(iTicks), vMins, vMaxs, pPlayer->SolidMask(), &filter, &stepTrace);
			tRecord.m_bWall = stepTrace.fraction < 1.f && stepTrace.plane.normal.z < 0.7f && vStepVel.Dot(stepTrace.plane.normal) < -6.f;
		}
	}
}

static Vec3 EstimateVelocity(CTFPlayer* pPlayer, std::deque<MoveData>& vRecords, bool bOnGround, bool bParachute, const MovePhysics_t& tPhysics)
{
	const auto& tNewest = vRecords.front();
	Vec3 vVelocity = tNewest.m_vVelocity;
	if (!bOnGround)
		vVelocity.z -= tPhysics.m_flGravity * TICK_INTERVAL * tNewest.m_iTicks * 0.5f;

	if (bOnGround && tNewest.m_iMode == MoveEnum::Ground)
	{
		int aBackTicks[8] = {};
		int iTotalTicks = 0;
		for (size_t k = 1; k < vRecords.size() && k < 8; k++)
		{
			if (vRecords[k].m_iMode != MoveEnum::Ground || vRecords[k - 1].m_iTicks > MaxRecordGap
				|| vRecords[k].m_bDucked != tNewest.m_bDucked || fabsf(vRecords[k].m_flMaxSpeed - tNewest.m_flMaxSpeed) > 1.f)
				break;
			ResolveWall(pPlayer, vRecords[k - 1], vRecords[k]);
			if (vRecords[k - 1].m_bWall)
				break;

			iTotalTicks += std::max(vRecords[k - 1].m_iTicks, 1);
			if (iTotalTicks > 4)
				break;
			aBackTicks[k] = iTotalTicks;

			bool bCollinear = true;
			const Vec3 vSpan = vRecords[k].m_vOrigin - tNewest.m_vOrigin;
			for (size_t j = 1; j < k; j++)
			{
				const float flFrac = float(aBackTicks[j]) / float(iTotalTicks);
				const Vec3 vExpected = tNewest.m_vOrigin + vSpan * flFrac;
				if ((vRecords[j].m_vOrigin - vExpected).Length2DSqr() > 0.177f * 0.177f || fabsf(vRecords[j].m_vOrigin.z - vExpected.z) > 2.f)
				{
					bCollinear = false;
					break;
				}
			}
			if (!bCollinear)
				break;

			vVelocity = (tNewest.m_vOrigin - vRecords[k].m_vOrigin) / TICKS_TO_TIME(iTotalTicks);
			vVelocity.z = 0.f;
		}
		return vVelocity;
	}

	if (!bOnGround && tNewest.m_iMode == MoveEnum::Air)
	{
		int aBackTicks[8] = {};
		size_t iMaxK = 0;
		int iTotalTicks = 0;
		for (size_t k = 1; k < vRecords.size() && k < 8; k++)
		{
			if (vRecords[k].m_iMode != MoveEnum::Air || vRecords[k - 1].m_iTicks > MaxRecordGap
				|| vRecords[k].m_bDucked != tNewest.m_bDucked || fabsf(vRecords[k].m_flMaxSpeed - tNewest.m_flMaxSpeed) > 1.f)
				break;
			ResolveWall(pPlayer, vRecords[k - 1], vRecords[k]);
			if (vRecords[k - 1].m_bWall)
				break;
			if (k >= 2 && AirVelocityBreak(vRecords[k - 1], vRecords[k - 2], tPhysics))
				break;

			iTotalTicks += std::max(vRecords[k - 1].m_iTicks, 1);
			if (iTotalTicks > 6)
				break;
			aBackTicks[k] = iTotalTicks;
			iMaxK = k;
		}

		for (size_t k = 2; k <= iMaxK; k++)
		{
			bool bCollinear = true;
			const Vec3 vSpan = vRecords[k].m_vOrigin - tNewest.m_vOrigin;
			for (size_t j = 1; j < k; j++)
			{
				const float flFrac = float(aBackTicks[j]) / float(aBackTicks[k]);
				const Vec3 vExpected = tNewest.m_vOrigin + vSpan * flFrac;
				if ((vRecords[j].m_vOrigin - vExpected).Length2DSqr() > 0.177f * 0.177f)
				{
					bCollinear = false;
					break;
				}
			}
			if (!bCollinear)
				break;

			const float flInvDt = 1.f / TICKS_TO_TIME(aBackTicks[k]);
			vVelocity.x = (tNewest.m_vOrigin.x - vRecords[k].m_vOrigin.x) * flInvDt;
			vVelocity.y = (tNewest.m_vOrigin.y - vRecords[k].m_vOrigin.y) * flInvDt;
		}

		if (!bParachute)
		{
			for (size_t k = 2; k <= iMaxK; k++)
			{
				const float flInvCount = 1.f / float(k + 1);
				float flSumT = 0.f, flSumH = 0.f;
				float aT[8], aH[8];
				for (size_t j = 0; j <= k; j++)
				{
					aT[j] = -TICKS_TO_TIME(aBackTicks[j]);
					aH[j] = vRecords[j].m_vOrigin.z + 0.5f * tPhysics.m_flGravity * aT[j] * aT[j];
					flSumT += aT[j];
					flSumH += aH[j];
				}
				const float flMeanT = flSumT * flInvCount;
				const float flMeanH = flSumH * flInvCount;
				float flStt = 0.f, flSth = 0.f;
				for (size_t j = 0; j <= k; j++)
				{
					const float flDt = aT[j] - flMeanT;
					flStt += flDt * flDt;
					flSth += flDt * (aH[j] - flMeanH);
				}
				if (flStt <= 1e-8f)
					break;

				const float flVz = flSth / flStt;
				const float flIntercept = flMeanH - flVz * flMeanT;
				bool bValid = true;
				for (size_t j = 0; j <= k; j++)
				{
					if (fabsf(aH[j] - (flIntercept + flVz * aT[j])) > 0.25f)
					{
						bValid = false;
						break;
					}
				}
				if (!bValid)
					break;

				vVelocity.z = flVz;
			}
		}
	}

	return vVelocity;
}

static bool GatherSegment(CTFPlayer* pPlayer, std::deque<MoveData>& vRecords, int iMode, int iWindow, const MovePhysics_t& tPhysics, std::vector<FitSample_t>& vOut, bool& bCurrent)
{
	vOut.clear();

	size_t i = 0;
	while (i < vRecords.size() && vRecords[i].m_iMode != iMode)
		i++;
	bCurrent = !i;

	const float flNewest = !vRecords.empty() ? vRecords.front().m_flSimTime : 0.f;
	for (int iTicks = 0; i + 1 < vRecords.size() && iTicks < iWindow; i++)
	{
		auto& tRecord = vRecords[i];
		auto& tPrev = vRecords[i + 1];
		if (tRecord.m_iMode != iMode || tPrev.m_iMode != iMode || tRecord.m_iTicks > MaxRecordGap
			|| tRecord.m_bDucked != tPrev.m_bDucked || fabsf(tRecord.m_flMaxSpeed - tPrev.m_flMaxSpeed) > 1.f)
			break;
		ResolveWall(pPlayer, tRecord, tPrev);
		if (tRecord.m_bWall)
			break;

		vOut.push_back({ tRecord.m_vOrigin, tRecord.m_vVelocity, tRecord.m_iTicks, TIME_TO_TICKS(flNewest - tRecord.m_flSimTime), tRecord.m_flEyeYaw, tRecord.m_flMaxSpeed, tRecord.m_bDucked });
		iTicks += tRecord.m_iTicks;

		if (iMode == MoveEnum::Air && AirVelocityBreak(tPrev, tRecord, tPhysics))
			break;
	}
	std::reverse(vOut.begin(), vOut.end());
	for (size_t i = 0; i < vOut.size(); i++)
	{
		vOut[i].m_flWeight = expf(-vOut[i].m_iAge / 16.f);
		vOut[i].m_vEyeDir = YawDirection(vOut[i].m_flEyeYaw);
		if (i >= 1)
			vOut[i].m_flEyeDelta = Math::NormalizeAngle(vOut[i].m_flEyeYaw - vOut[i - 1].m_flEyeYaw);
	}
	return vOut.size() >= 2;
}

static bool FitLastGap(const std::vector<FitSample_t>& vSamples, bool bGround, const MovePhysics_t& tPhysics, MoveController_t& tController, std::optional<Vec3>& vEndVelocity)
{
	const auto& tTo = vSamples.back();
	const size_t iFrom = vSamples.size() - 2;
	const auto& tFrom = vSamples[iFrom];
	if (bGround && tTo.m_vVelocity.Length2DSqr() == 0.f && tFrom.m_vVelocity.Length2DSqr() == 0.f)
	{
		tController = { MoveModelEnum::Stop, 0.f, 1.f, 0.f, 1.f };
		vEndVelocity = Vec3{};
		return true;
	}
	if (iFrom < 2 || tTo.m_iTicks > MaxRecordGap)
		return false;

	if (bGround && tTo.m_iTicks > 1 && tTo.m_vVelocity.Length2DSqr() < tFrom.m_vVelocity.Length2DSqr()
		&& tFrom.m_vVelocity.Length2DSqr() < vSamples[iFrom - 1].m_vVelocity.Length2DSqr())
	{
		Vec3 vCoast = tFrom.m_vVelocity.To2D();
		for (int i = 1; i < tFrom.m_iTicks; i += 2)
		{
			const Vec3 vBefore = vCoast;
			GroundFriction(vCoast, 1.f, tPhysics);
			if (i + 1 == tFrom.m_iTicks)
				vCoast = (vBefore + vCoast) * 0.5f;
		}
		Vec3 vPosition = tFrom.m_vOrigin;
		for (int i = 0; i < tTo.m_iTicks; ++i)
		{
			GroundFriction(vCoast, 1.f, tPhysics);
			vPosition += vCoast * TICK_INTERVAL;
		}
		const float flError = (vPosition - tTo.m_vOrigin).Length2DSqr();
		if (flError <= ChangeEvidence * GapVariance(tFrom.m_iTicks, tTo.m_iTicks))
		{
			tController = { MoveModelEnum::Stop, 0.f, 1.f, 0.f, FitConfidence(flError) };
			vEndVelocity = vCoast;
			return true;
		}
	}

	int iSpan = tFrom.m_iTicks;
	Vec3 vStart = tFrom.m_vVelocity.To2D();
	for (size_t i = iFrom - 1; i > 0; --i)
	{
		const int iTicks = iSpan + vSamples[i].m_iTicks;
		const Vec3 vAverage = (tFrom.m_vOrigin - vSamples[i - 1].m_vOrigin).To2D() / TICKS_TO_TIME(iTicks);
		if (((vAverage - vStart) * TICKS_TO_TIME(iSpan)).Length2DSqr() > 2.f * PLAYER_ORIGIN_COMPRESSION * PLAYER_ORIGIN_COMPRESSION)
			break;
		vStart = vAverage;
		iSpan = iTicks;
		if (iSpan >= MaxRecordGap)
			break;
	}
	if (iSpan == tFrom.m_iTicks)
		return false;
	if (bGround && vStart.Length2DSqr() > 0.f)
	{
		const float flCap = GroundCap(tFrom.m_flMaxSpeed, false, false, 0.f) * (tFrom.m_bDucked ? DuckSpeedCrop : 1.f);
		if (fabsf(vStart.Length2D() - flCap) * TICKS_TO_TIME(iSpan) > PLAYER_ORIGIN_COMPRESSION * std::numbers::sqrt2_v<float>)
			return false;
	}

	const Vec3 vExpected = tFrom.m_vOrigin + vStart * TICKS_TO_TIME(tTo.m_iTicks);
	const float flNoise = GapVariance(iSpan, tTo.m_iTicks);
	const float flBaseline = (vExpected - tTo.m_vOrigin).Length2DSqr();
	if (flBaseline <= ChangeEvidence * flNoise)
		return false;

	Vec3 aEyes[MaxRecordGap];
	for (int i = 0; i < tTo.m_iTicks; ++i)
		aEyes[i] = tTo.m_flEyeDelta == 0.f || i + 1 == tTo.m_iTicks ? tTo.m_vEyeDir : YawDirection(tFrom.m_flEyeYaw + tTo.m_flEyeDelta * (i + 1) / tTo.m_iTicks);
	float flBest = std::min(ChangeEvidence * flNoise, flBaseline - ChangeEvidence * flNoise);
	int iBestTicks = 0;
	for (const auto& tKey : aKeys)
	{
		if (!bGround && tKey.m_iModel == MoveModelEnum::None)
			continue;
		const Vec3 vDir = YawDirection(tKey.m_flYaw);
		for (int iTicks = 1; iTicks <= tTo.m_iTicks; ++iTicks)
		{
			const int iPrefix = tTo.m_iTicks - iTicks;
			Vec3 vPosition = tFrom.m_vOrigin + vStart * TICKS_TO_TIME(iPrefix), vVelocity = vStart;
			if (!bGround)
				vVelocity.z = tFrom.m_vVelocity.z - tPhysics.m_flGravity * TICK_INTERVAL * (0.5f * tFrom.m_iTicks + iPrefix);
			for (int n = iPrefix; n < tTo.m_iTicks; ++n)
				StepFit(vPosition, vVelocity, tKey, vDir, bGround, tTo.m_flEyeYaw, &aEyes[n], tTo.m_flMaxSpeed, tTo.m_bDucked, tPhysics);
			const float flError = (vPosition - tTo.m_vOrigin).Length2DSqr();
			if (flError < flBest)
			{
				flBest = flError;
				iBestTicks = iTicks;
				tController = tKey;
				vEndVelocity = vVelocity;
			}
		}
	}
	if (!iBestTicks)
		return false;
	if (tController.m_iModel == MoveModelEnum::None)
		tController.m_iModel = MoveModelEnum::Stop;
	tController.m_flConfidence = FitConfidence(flBest) * EvidenceConfidence(iBestTicks);
	return true;
}

static MoveController_t FitGround(const std::vector<FitSample_t>& vSamples, bool bCurrent, const MovePhysics_t& tPhysics)
{
	int iTotalTicks = 0;
	for (size_t i = 1; i < vSamples.size(); i++)
		iTotalTicks += vSamples[i].m_iTicks;

	const auto& tNewest = vSamples.back();
	const auto& tPrev = vSamples[vSamples.size() - 2];
	if (tNewest.m_iTicks == 1 && tPrev.m_iTicks == 1 && tPrev.m_vVelocity.Length2DSqr() > tNewest.m_vVelocity.Length2DSqr())
	{
		const Vec3 vPreviousStep = vSamples.size() >= 3 ? tPrev.m_vOrigin - vSamples[vSamples.size() - 3].m_vOrigin : tPrev.m_vVelocity * TICK_INTERVAL;
		const Vec3 vDrop = vPreviousStep - (tNewest.m_vOrigin - tPrev.m_vOrigin);
		Vec3 vCoast = tPrev.m_vVelocity.To2D();
		GroundFriction(vCoast, 1.f, tPhysics);
		const float flError = ((vCoast - tNewest.m_vVelocity) * TICK_INTERVAL).Length2DSqr();
		if ((fabsf(vDrop.x) > PLAYER_ORIGIN_COMPRESSION || fabsf(vDrop.y) > PLAYER_ORIGIN_COMPRESSION)
			&& flError <= PLAYER_ORIGIN_COMPRESSION * PLAYER_ORIGIN_COMPRESSION)
			return { MoveModelEnum::Stop, 0.f, 1.f, 0.f, FitConfidence(flError) };
	}
	Vec3 vChordVel = {};
	float flMaxDev = 0.f, flRmsDev = 0.f;
	if (vSamples.size() >= 3 && iTotalTicks >= 5 && FitLine2D(vSamples, vChordVel, flMaxDev, flRmsDev) && flMaxDev <= 0.25f && flRmsDev <= 0.14f)
	{
		const float flChordSpeed = vChordVel.Length2D();
		if (flChordSpeed < 5.f)
		{
			if (tNewest.m_vVelocity.Length2D() < 10.f)
				return { MoveModelEnum::Stop, 0.f, 1.f, 0.f, 1.f };
		}
		else
		{
			const Vec3 vChordDir = vChordVel / flChordSpeed;
			const float flLastProj = tNewest.m_vVelocity.x * vChordDir.x + tNewest.m_vVelocity.y * vChordDir.y;
			bool bChanged = flLastProj < flChordSpeed - std::max(12.f, flChordSpeed * 0.05f);

			if (!bChanged)
			{
				int iRecentTicks = 0;
				size_t iRecent = vSamples.size() - 1;
				while (iRecent > 0 && iRecentTicks < 2)
					iRecentTicks += std::max(vSamples[iRecent--].m_iTicks, 1);
				if (iRecentTicks >= 2)
				{
					const Vec3 vRecentVel = (tNewest.m_vOrigin - vSamples[iRecent].m_vOrigin).To2D() / TICKS_TO_TIME(iRecentTicks);
					const float flRecentProj = vRecentVel.x * vChordDir.x + vRecentVel.y * vChordDir.y;
					const float flRecentOrtho = fabsf(vRecentVel.x * vChordDir.y - vRecentVel.y * vChordDir.x);
					if (flRecentProj < flChordSpeed - std::max(8.f, flChordSpeed * 0.04f) || flRecentOrtho > std::max(12.f, flChordSpeed * 0.08f))
						bChanged = true;
				}
			}

			if (!bChanged)
			{
				const float flCap = GroundCap(tNewest.m_flMaxSpeed, false, false, 0.f) * (tNewest.m_bDucked ? DuckSpeedCrop : 1.f);
				const float flScale = flCap > 0.f ? std::clamp(flChordSpeed / flCap, 0.f, 1.f) : 1.f;
				return { MoveModelEnum::World, Heading(vChordVel), flScale, 0.f, EvidenceConfidence(iTotalTicks) };
			}
		}
	}

	MoveController_t tBest = { MoveModelEnum::Stop };
	float flBest = EvaluateFit(vSamples, true, tBest, tPhysics);
	if (flBest <= 0.05f)
	{
		FitChange(vSamples, true, tPhysics, tBest, flBest, iTotalTicks);
		tBest.m_flConfidence = FitConfidence(flBest) * (tBest.m_iModel == MoveModelEnum::Stop ? 1.f : EvidenceConfidence(iTotalTicks));
		return tBest;
	}

	Vec3 vWorld = {}, vView = {};
	for (size_t i = 1; i < vSamples.size(); i++)
	{
		auto& tFrom = vSamples[i - 1], &tTo = vSamples[i];
		if (tTo.m_iTicks != 1)
			continue;

		Vec3 vPrevious = tFrom.m_vVelocity; vPrevious.z = 0.f;
		GroundFriction(vPrevious, 1.f, tPhysics);
		const Vec3 vDelta = (tTo.m_vVelocity - vPrevious).To2D();
		const float flLength = vDelta.Length2D();
		if (flLength < 4.f)
			continue;

		const Vec3 vWeighted = vDelta * (tTo.m_flWeight / flLength);
		vWorld += vWeighted;
		vView += RelativeDirection(vWeighted, tTo.m_vEyeDir);
	}

	const float flHeading = Heading(tNewest.m_vVelocity);

	float flView;
	MoveController_t tView = OptimizeFit(vSamples, true, {
		{ MoveModelEnum::View, MeanHeading(vView, Math::NormalizeAngle(flHeading - tNewest.m_flEyeYaw)) },
		{ MoveModelEnum::View, Math::NormalizeAngle(flHeading - tNewest.m_flEyeYaw) },
		{ MoveModelEnum::View, 0.f }
	}, true, tPhysics, flView);
	if (flView + 0.05f < flBest * 0.95f)
		tBest = tView, flBest = flView;

	if (bCurrent && flBest > 0.05f)
	{
		float flWorld;
		MoveController_t tWorld = OptimizeFit(vSamples, true, {
			{ MoveModelEnum::World, MeanHeading(vWorld, flHeading) },
			{ MoveModelEnum::World, flHeading }
		}, true, tPhysics, flWorld);
		if (flWorld * 1.1f + 0.05f < flBest)
			tBest = tWorld, flBest = flWorld;
	}

	int iEvidenceTicks = iTotalTicks;
	FitChange(vSamples, true, tPhysics, tBest, flBest, iEvidenceTicks);
	tBest.m_flConfidence = FitConfidence(flBest);
	if (tBest.m_iModel == MoveModelEnum::World || tBest.m_iModel == MoveModelEnum::View)
		tBest.m_flConfidence *= EvidenceConfidence(iEvidenceTicks);
	return tBest;
}

static MoveController_t FitAir(const std::vector<FitSample_t>& vSamples, bool bCurrent, const MovePhysics_t& tPhysics)
{
	int iTotalTicks = 0;
	for (size_t i = 1; i < vSamples.size(); i++)
		iTotalTicks += vSamples[i].m_iTicks;
	MoveController_t tBest = { MoveModelEnum::None };
	if (vSamples.size() < 4 || iTotalTicks < 5)
	{
		float flError = EvaluateFit(vSamples, false, tBest, tPhysics);
		if (bCurrent)
			FitChange(vSamples, false, tPhysics, tBest, flError, iTotalTicks);
		tBest.m_flConfidence = FitConfidence(flError) * (tBest.m_iModel == MoveModelEnum::None ? 1.f : EvidenceConfidence(iTotalTicks));
		return tBest;
	}

	Vec3 vChordVel = {};
	float flMaxDev = 0.f, flRmsDev = 0.f;
	if (FitLine2D(vSamples, vChordVel, flMaxDev, flRmsDev) && flMaxDev <= 0.25f && flRmsDev <= 0.14f)
		return { MoveModelEnum::None, 0.f, 1.f, 0.f, 1.f };

	Vec3 vWorld = {}, vView = {}, vSweep = {};
	for (size_t i = 1; i < vSamples.size(); i++)
	{
		auto& tFrom = vSamples[i - 1], &tTo = vSamples[i];
		const Vec3 vDelta = (tTo.m_vVelocity - tFrom.m_vVelocity).To2D();
		const float flLength = vDelta.Length2D();
		if (flLength < 6.f)
			continue;

		const Vec3 vWeighted = vDelta * (tTo.m_flWeight / flLength);
		vWorld += vWeighted;
		vView += RelativeDirection(vWeighted, tTo.m_vEyeDir);
		const float flSpeed = tFrom.m_vVelocity.Length2D();
		vSweep += flSpeed > 0.f ? RelativeDirection(vWeighted, tFrom.m_vVelocity) / flSpeed : vWeighted;
	}

	float flBest = EvaluateFit(vSamples, false, tBest, tPhysics);

	auto fConsider = [&](const MoveController_t& tController, float flError, float flBias)
		{
			if (flError < 4.f && flError * flBias + 0.08f < flBest * 0.75f)
				tBest = tController, flBest = flError;
		};

	float flError;
	auto tSweep = OptimizeFit(vSamples, false, {
		{ MoveModelEnum::Sweep, MeanHeading(vSweep, 90.f) },
		{ MoveModelEnum::Sweep, 90.f },
		{ MoveModelEnum::Sweep, -90.f }
	}, false, tPhysics, flError);
	fConsider(tSweep, flError, 1.f);

	if (flBest * 0.75f > 0.08f)
	{
		auto tView = OptimizeFit(vSamples, false, {
			{ MoveModelEnum::View, MeanHeading(vView, 0.f) },
			{ MoveModelEnum::View, 90.f },
			{ MoveModelEnum::View, -90.f }
		}, false, tPhysics, flError);
		fConsider(tView, flError, 1.f);
	}

	if (bCurrent && flBest * 0.75f > 0.08f)
	{
		auto tWorld = OptimizeFit(vSamples, false, {
			{ MoveModelEnum::World, MeanHeading(vWorld, Heading(vSamples.back().m_vVelocity)) }
		}, false, tPhysics, flError);
		fConsider(tWorld, flError, 1.1f);
	}
	int iEvidenceTicks = iTotalTicks;
	if (bCurrent && (tBest.m_iModel != MoveModelEnum::Sweep || flBest > 0.08f))
		FitChange(vSamples, false, tPhysics, tBest, flBest, iEvidenceTicks);
	tBest.m_flConfidence = FitConfidence(flBest);
	if (tBest.m_iModel != MoveModelEnum::None && iEvidenceTicks < iTotalTicks)
		tBest.m_flConfidence *= EvidenceConfidence(iEvidenceTicks);
	return tBest;
}

static void FitHop(CTFPlayer* pPlayer, std::deque<MoveData>& vRecords, const MovePhysics_t& tPhysics, MoveFit_t& tFit)
{
	int aStays[16] = {}, iStays = 0, iRun = 0, iRunStart = -1, iCurrent = -1;
	int iElapsed = 0, iLatestHopAge = -1;
	for (int i = 0; i < int(vRecords.size()) && iStays < 16; i++)
	{
		auto& tRecord = vRecords[i];
		if (tRecord.m_iMode == MoveEnum::Ground)
		{
			if (!iRun)
				iRunStart = i;
			iRun += std::max(tRecord.m_iTicks, 1);
			iElapsed += std::max(tRecord.m_iTicks, 1);
			continue;
		}

		if (iRun)
		{
			if (!iRunStart)
				iCurrent = iRun;
			else
			{
				auto& tGround = vRecords[iRunStart];
				auto& tDeparture = vRecords[iRunStart - 1];
				const int iGap = tDeparture.m_iTicks;
				if (tDeparture.m_iMode == MoveEnum::Air && iGap >= 1 && iGap <= 3 && !tDeparture.m_bDucked && !tGround.m_bDucked)
				{
					ResolveWall(pPlayer, tDeparture, tGround);
					if (!tDeparture.m_bWall)
					{
						const float flExpectedRise = TICKS_TO_TIME(iGap) * (tPhysics.m_flJumpVelocity - tPhysics.m_flGravity * TICK_INTERVAL * float(iGap + 1) * 0.5f);
						if (fabsf((tDeparture.m_vOrigin.z - tGround.m_vOrigin.z) - flExpectedRise) <= 0.5f)
						{
							if (iLatestHopAge < 0)
								iLatestHopAge = iElapsed - iRun;
							aStays[iStays++] = iRun;
						}
					}
				}
			}
		}
		iRun = 0;
		iElapsed += std::max(tRecord.m_iTicks, 1);
	}
	if (iRun && !iRunStart)
		iCurrent = iRun;

	if (iStays < 2 || iLatestHopAge < 0 || iLatestHopAge > 45)
		return;

	std::sort(aStays, aStays + iStays);
	const int iHop = aStays[iStays / 2];
	if (iHop > 12 || iCurrent >= 0 && iCurrent > std::max(iHop + 4, iHop * 2))
		return;

	tFit.m_iHopTicks = iHop;
	tFit.m_iGroundTicks = std::max(iCurrent, 0);
	tFit.m_iMaxHops = iStays >= 3 ? 3 : 2;
}

void CMovementSimulation::SetupPhysics(MoveStorage& tMoveStorage)
{
	static auto sv_gravity = H::ConVars.FindVar("sv_gravity");
	static auto sv_friction = H::ConVars.FindVar("sv_friction");
	static auto sv_stopspeed = H::ConVars.FindVar("sv_stopspeed");
	static auto sv_accelerate = H::ConVars.FindVar("sv_accelerate");
	static auto sv_airaccelerate = H::ConVars.FindVar("sv_airaccelerate");
	static auto sv_maxvelocity = H::ConVars.FindVar("sv_maxvelocity");
	static auto sv_stepsize = H::ConVars.FindVar("sv_stepsize");
	static auto tf_parachute_maxspeed_xy = H::ConVars.FindVar("tf_parachute_maxspeed_xy");
	static auto tf_parachute_maxspeed_z = H::ConVars.FindVar("tf_parachute_maxspeed_z");
	static auto tf_movement_aircurrent_friction_mult = H::ConVars.FindVar("tf_movement_aircurrent_friction_mult");
	static auto tf_movement_aircurrent_aircontrol_mult = H::ConVars.FindVar("tf_movement_aircurrent_aircontrol_mult");
	static auto tf_movement_lost_footing_restick = H::ConVars.FindVar("tf_movement_lost_footing_restick");
	static auto tf_movement_lost_footing_friction = H::ConVars.FindVar("tf_movement_lost_footing_friction");
	static auto tf_clamp_back_speed = H::ConVars.FindVar("tf_clamp_back_speed");
	static auto tf_clamp_back_speed_min = H::ConVars.FindVar("tf_clamp_back_speed_min");
	static auto tf_max_charge_speed = H::ConVars.FindVar("tf_max_charge_speed");

	auto pPlayer = tMoveStorage.m_pPlayer;
	auto& tPhysics = tMoveStorage.m_tPhysics;
	auto fGet = [](ConVar* pVar, float flDefault) { return pVar ? pVar->GetFloat() : flDefault; };

	const float flEntityGravity = pPlayer->m_flGravity() ? pPlayer->m_flGravity() : 1.f;
	tPhysics.m_flGravity = fGet(sv_gravity, 800.f) * flEntityGravity;
	float flJump = SDK::AttribHookValue(1.f, "mod_jump_height", pPlayer);
	if (auto pWeapon = pPlayer->m_hActiveWeapon().Get())
		flJump = SDK::AttribHookValue(flJump, "mod_jump_height_from_weapon", pWeapon);
	if (pPlayer->InCond(TF_COND_RUNE_AGILITY))
		flJump *= 1.8f;
	tPhysics.m_flJumpVelocity = 289.f * flJump;
	tPhysics.m_flFriction = fGet(sv_friction, 4.f);
	tPhysics.m_flStopSpeed = fGet(sv_stopspeed, 100.f);
	tPhysics.m_flAccelerate = fGet(sv_accelerate, 10.f);
	tPhysics.m_flAirAccelerate = fGet(sv_airaccelerate, 10.f);
	tPhysics.m_flMaxVelocity = fGet(sv_maxvelocity, 3500.f);
	tPhysics.m_flStepSize = fGet(sv_stepsize, 18.f);
	tPhysics.m_flParachuteXY = fGet(tf_parachute_maxspeed_xy, 300.f);
	tPhysics.m_flParachuteZ = fGet(tf_parachute_maxspeed_z, -100.f);
	tPhysics.m_flAirCurrentFriction = fGet(tf_movement_aircurrent_friction_mult, 1.f);
	tPhysics.m_flAirCurrentControl = fGet(tf_movement_aircurrent_aircontrol_mult, 1.f);
	tPhysics.m_flRestick = fGet(tf_movement_lost_footing_restick, 200.f);
	tPhysics.m_flLostFootingFriction = fGet(tf_movement_lost_footing_friction, 0.1f);
	tPhysics.m_flClampBack = fGet(tf_clamp_back_speed, 0.9f);
	tPhysics.m_flClampBackMin = fGet(tf_clamp_back_speed_min, 100.f);
	tPhysics.m_flChargeSpeed = fGet(tf_max_charge_speed, 750.f);
	tPhysics.m_flAirCap = GetAirSpeedCap(pPlayer);
}

float CMovementSimulation::GetAirSpeedCap(CTFPlayer* pPlayer)
{
	static auto tf_parachute_aircontrol = H::ConVars.FindVar("tf_parachute_aircontrol");

	float flCap = 30.f;
	if (pPlayer->InCond(TF_COND_PARACHUTE_ACTIVE))
		flCap *= tf_parachute_aircontrol ? tf_parachute_aircontrol->GetFloat() : 1.f;
	if (pPlayer->InCond(TF_COND_ROCKETPACK))
		flCap *= 0.5f;
	float flModifier = SDK::AttribHookValue(1.f, "mod_air_control", pPlayer);
	if (pPlayer->InCond(TF_COND_BLASTJUMPING))
		flModifier = SDK::AttribHookValue(flModifier, "mod_air_control_blast_jump", pPlayer);
	return flCap * flModifier;
}

void CMovementSimulation::StoreRecord(CTFPlayer* pPlayer, std::deque<MoveData>& vRecords, MoveData tRecord)
{
	if (!vRecords.empty())
	{
		auto& tLast = vRecords.front();
		const int iTicks = std::max(TIME_TO_TICKS(tRecord.m_flSimTime - tLast.m_flSimTime), 1);

		Vec3 vOrigin = tRecord.m_vOrigin;
		if (tRecord.m_iMode == MoveEnum::Air && tLast.m_iMode == MoveEnum::Air && tRecord.m_bDucked != tLast.m_bDucked)
			vOrigin.z += (tRecord.m_bDucked ? -20.f : 20.f) * pPlayer->m_flModelScale();

		static auto sv_maxvelocity = H::ConVars.FindVar("sv_maxvelocity");
		const float flLimit = (sv_maxvelocity ? sv_maxvelocity->GetFloat() : 3500.f) * 1.8f * TICKS_TO_TIME(iTicks) + 32.f;
		if ((vOrigin - tLast.m_vOrigin).Length() > flLimit)
		{
			vRecords.clear();
			tRecord.m_bWallChecked = true;
		}
		else
		{
			tRecord.m_iTicks = iTicks;
			tRecord.m_vVelocity = (vOrigin - tLast.m_vOrigin) / TICKS_TO_TIME(iTicks);
			tRecord.m_bWall = false;
			tRecord.m_bWallChecked = tLast.m_vVelocity.Length2D() <= 60.f;
		}
	}
	else
		tRecord.m_bWallChecked = true;

	vRecords.push_front(tRecord);
	if (vRecords.size() > MaxRecords)
		vRecords.pop_back();
}

CMovementSimulation::PlayerHistory_t& CMovementSimulation::GetHistory(CTFPlayer* pPlayer, bool bLocal, float flSimTime)
{
	const int iIndex = pPlayer->entindex();
	const int iHandle = pPlayer->GetRefEHandle().ToInt();
	auto& tHistory = m_mHistory[iIndex];
	if (tHistory.m_pPlayer && (tHistory.m_pPlayer != pPlayer || tHistory.m_iHandle != iHandle
		|| tHistory.m_bLocal != bLocal || (!bLocal && flSimTime < tHistory.m_flSimTime)))
	{
		tHistory.m_vRecords.clear();
		tHistory.m_tDeltas = {};
		tHistory.m_tFit = {};
		std::erase_if(m_vCache, [=](const MoveCacheEntry_t& tEntry) { return tEntry.m_iEntIndex == iIndex; });
#ifdef _DEBUG
		F::NeuralPred.ResetPlayer(iIndex);
#endif
	}
	tHistory.m_pPlayer = pPlayer;
	tHistory.m_iHandle = iHandle;
	tHistory.m_bLocal = bLocal;
	tHistory.m_flSimTime = flSimTime;
	return tHistory;
}

void CMovementSimulation::Store()
{
	const int iTick = I::GlobalVars->tickcount;
	const bool bDemo = I::EngineClient->IsPlayingDemo();
	if (bDemo || iTick < m_iLastStoreTick)
	{
#ifdef _DEBUG
		for (const auto& [iIndex, tHistory] : m_mHistory)
			F::NeuralPred.ResetPlayer(iIndex);
#endif
		m_mHistory.clear();
		m_vCache.clear();
	}
	m_iLastStoreTick = iTick;
	if (bDemo)
		return;

	const int iLocalIdx = I::EngineClient->GetLocalPlayer();
	enum { Missing, Updated, Unchanged };
	std::array<int, ABSOLUTE_PLAYER_LIMIT + 1> aState = {};
	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerAll))
	{
		auto pPlayer = pEntity->As<CTFPlayer>();
		const int iIndex = pPlayer->entindex();
		if (iIndex < 0 || iIndex > ABSOLUTE_PLAYER_LIMIT || !pPlayer->IsAlive() || pPlayer->IsAGhost() || pPlayer->IsDormant())
			continue;

		aState[iIndex] = Updated;
		const float flSimTime = pPlayer->m_flSimulationTime();
		auto& tHistory = GetHistory(pPlayer, iIndex == iLocalIdx, flSimTime);
		if (iIndex == iLocalIdx)
			continue;

		auto& vRecords = tHistory.m_vRecords;
		if (!vRecords.empty() && TIME_TO_TICKS(flSimTime) == TIME_TO_TICKS(vRecords.front().m_flSimTime))
		{
			aState[iIndex] = Unchanged;
			continue;
		}

		MoveData tRecord = {};
		tRecord.m_flSimTime = flSimTime;
		tRecord.m_iMode = GetMoveMode(pPlayer);
		tRecord.m_vOrigin = pPlayer->m_vecOrigin();
		tRecord.m_vVelocity = pPlayer->m_vecVelocity();
		tRecord.m_vDirection = tRecord.m_vVelocity.To2D();
		tRecord.m_flEyeYaw = pPlayer->m_angEyeAngles().y;
		tRecord.m_flMaxSpeed = SDK::MaxSpeed(pPlayer);
		tRecord.m_bDucked = pPlayer->IsDucking();
		StoreRecord(pPlayer, vRecords, tRecord);
		if (vRecords.size() == 1)
		{
			tHistory.m_tDeltas = {};
			tHistory.m_tFit = {};
		}
		else
			tHistory.m_tDeltas.Push(H::Entities.GetDeltaTime(iIndex));

#ifdef _DEBUG
		const auto& tNewest = vRecords.front();
		NeuralBaseline_t tBaseline = {};
		const auto& tFit = tHistory.m_tFit;
		if (tFit.m_flSimTime >= 0.f)
		{
			tBaseline.m_iGroundModel = tFit.m_tGround.m_iModel;
			tBaseline.m_flGroundYaw = tFit.m_tGround.m_flYaw;
			tBaseline.m_flGroundScale = tFit.m_tGround.m_flScale;
			tBaseline.m_flGroundTurn = tFit.m_tGround.m_flTurn;
			tBaseline.m_iAirModel = tFit.m_tAir.m_iModel;
			tBaseline.m_flAirYaw = tFit.m_tAir.m_flYaw;
			tBaseline.m_flAirScale = tFit.m_tAir.m_flScale;
			tBaseline.m_flAirTurn = tFit.m_tAir.m_flTurn;
			tBaseline.m_iHopTicks = tFit.m_iHopTicks;
			tBaseline.m_iGroundTicks = tFit.m_iGroundTicks;
		}
		else if (tNewest.m_iMode == MoveEnum::Ground && tNewest.m_vVelocity.Length2D() > 1.f)
		{
			tBaseline.m_iGroundModel = MoveModelEnum::World;
			tBaseline.m_flGroundYaw = Heading(tNewest.m_vVelocity);
			tBaseline.m_flGroundScale = 1.f;
		}
		F::NeuralPred.OnPlayerUpdate(pPlayer, tNewest.m_vOrigin, tNewest.m_vVelocity, flSimTime, tNewest.m_flEyeYaw, tNewest.m_flMaxSpeed, tNewest.m_bDucked, tBaseline);
#endif
	}
	std::erase_if(m_mHistory, [&](const auto& tPair)
	{
		const int iIndex = tPair.first;
		if (iIndex >= 0 && iIndex <= ABSOLUTE_PLAYER_LIMIT && aState[iIndex] != Missing)
			return false;
#ifdef _DEBUG
		F::NeuralPred.ResetPlayer(iIndex);
#endif
		return true;
	});
	std::erase_if(m_vCache, [&](const MoveCacheEntry_t& tEntry)
	{
		return tEntry.m_iEntIndex < 0 || tEntry.m_iEntIndex > ABSOLUTE_PLAYER_LIMIT || aState[tEntry.m_iEntIndex] != Unchanged;
	});
}

void CMovementSimulation::StorePlayer(CTFPlayer* pPlayer, CMoveData& tMoveData, float flTime)
{
	auto& vRecords = GetHistory(pPlayer, true, flTime).m_vRecords;
	if (!pPlayer->IsAlive() || pPlayer->IsAGhost() || pPlayer->IsDormant())
	{
		vRecords.clear();
		return;
	}

	if (!vRecords.empty() && flTime < vRecords.front().m_flSimTime)
		vRecords.clear();
	MoveData tRecord = {};
	tRecord.m_flSimTime = flTime;
	tRecord.m_iMode = GetMoveMode(pPlayer);
	tRecord.m_vOrigin = tMoveData.m_vecAbsOrigin;
	tRecord.m_vVelocity = tMoveData.m_vecVelocity;
	tRecord.m_flEyeYaw = tMoveData.m_vecViewAngles.y;
	tRecord.m_flMaxSpeed = tMoveData.m_flMaxSpeed;
	tRecord.m_bDucked = pPlayer->IsDucking();

	vRecords.push_front(tRecord);
	if (vRecords.size() > MaxRecords)
		vRecords.pop_back();
}

const MoveFit_t& CMovementSimulation::GetFit(CTFPlayer* pPlayer, const MovePhysics_t& tPhysics, const MovementHistory::FitSettings& tSettings)
{
	auto& tHistory = m_mHistory.at(pPlayer->entindex());
	auto& tFit = tHistory.m_tFit;
	auto& vRecords = tHistory.m_vRecords;
	if (vRecords.empty())
	{
		tFit = {};
		return tFit;
	}
	if (tFit.m_flSimTime == vRecords.front().m_flSimTime && tFit.m_tSettings == tSettings)
		return tFit;

	PROJ_ZONE(MoveStrafe);

	tFit = {};
	tFit.m_flSimTime = vRecords.front().m_flSimTime;
	tFit.m_tSettings = tSettings;
	FitHop(pPlayer, vRecords, tPhysics, tFit);

	const bool bFitGround = tSettings.m_bGround && vRecords.front().m_iMode == MoveEnum::Ground;
	const bool bFitAir = tSettings.m_bAir && (vRecords.front().m_iMode == MoveEnum::Air || tFit.m_iHopTicks >= 0);
	std::vector<FitSample_t> vSamples;
	if (bFitGround || bFitAir)
		vSamples.reserve(vRecords.size());
	if (bFitGround && GatherSegment(pPlayer, vRecords, MoveEnum::Ground, tSettings.m_iGroundSamples, tPhysics, vSamples, tFit.m_bGroundCurrent))
	{
		if (!FitLastGap(vSamples, true, tPhysics, tFit.m_tGround, tFit.m_vEndVelocity))
			tFit.m_tGround = FitGround(vSamples, true, tPhysics);
		if (tFit.m_tGround.m_iModel == MoveModelEnum::View)
			tFit.m_tGround.m_flTurn = MovementHistory::ViewTurn(vRecords, vSamples.size(), MoveEnum::Ground, MaxRecordGap, EyeTurnMax);
	}
	if (bFitAir && GatherSegment(pPlayer, vRecords, MoveEnum::Air, tSettings.m_iAirSamples, tPhysics, vSamples, tFit.m_bAirCurrent))
	{
		if (!tFit.m_bAirCurrent || !FitLastGap(vSamples, false, tPhysics, tFit.m_tAir, tFit.m_vEndVelocity))
			tFit.m_tAir = FitAir(vSamples, tFit.m_bAirCurrent, tPhysics);
		if (tFit.m_bAirCurrent && tFit.m_tAir.m_iModel == MoveModelEnum::View)
			tFit.m_tAir.m_flTurn = MovementHistory::ViewTurn(vRecords, vSamples.size(), MoveEnum::Air, MaxRecordGap, EyeTurnMax);
	}

	if (Vars::Debug::Logging.Value)
		SDK::Output("MovementSimulation", std::format("{}: ground {} ({:.2f}, {:.0f}%), air {} ({:.2f}, {:.0f}%), hop {}",
			pPlayer->entindex(), tFit.m_tGround.m_iModel, tFit.m_tGround.m_flYaw, tFit.m_tGround.m_flConfidence * 100,
			tFit.m_tAir.m_iModel, tFit.m_tAir.m_flYaw, tFit.m_tAir.m_flConfidence * 100, tFit.m_iHopTicks).c_str(), { 100, 255, 150 }, Vars::Debug::Logging.Value);

	return tFit;
}

void CMovementSimulation::SetupMoveData(MoveStorage& tMoveStorage, const Vec3* pvOrigin)
{
	auto pPlayer = tMoveStorage.m_pPlayer;
	auto& tMoveData = tMoveStorage.m_MoveData;
	auto& tPhysics = tMoveStorage.m_tPhysics;
	const int iIndex = pPlayer->entindex();
	const bool bLocal = tMoveStorage.m_bLocal;
	auto& vRecords = m_mHistory.at(iIndex).m_vRecords;

	tMoveData = {};
	tMoveData.m_vecAbsOrigin = pvOrigin ? *pvOrigin : pPlayer->m_vecOrigin();
	tMoveData.m_flMaxSpeed = tMoveData.m_flClientMaxSpeed = SDK::MaxSpeed(pPlayer);

	tMoveStorage.m_bOnGround = pPlayer->IsOnGround();
	tMoveStorage.m_bDucked = pPlayer->IsDucking();
	tMoveStorage.m_nMask = pPlayer->SolidMask();
	tMoveStorage.m_iTeam = pPlayer->m_iTeamNum();
	tMoveStorage.m_vMins = pPlayer->m_vecMins(), tMoveStorage.m_vMaxs = pPlayer->m_vecMaxs();
	tMoveStorage.m_vViewOffset = bLocal ? pPlayer->m_vecViewOffset() : pPlayer->GetViewOffset();
	if (!bLocal)
		tMoveStorage.m_vMins += PLAYER_ORIGIN_COMPRESSION, tMoveStorage.m_vMaxs -= PLAYER_ORIGIN_COMPRESSION;

	tMoveStorage.m_iWaterLevel = CheckWater(tMoveStorage);
	tMoveStorage.m_bLostFooting = pPlayer->InCond(TF_COND_LOST_FOOTING);
	tMoveStorage.m_bAirCurrent = pPlayer->InCond(TF_COND_AIR_CURRENT);
	tMoveStorage.m_bParachute = pPlayer->InCond(TF_COND_PARACHUTE_ACTIVE);

	if (bLocal)
	{
		tMoveData.m_vecVelocity = pPlayer->m_vecVelocity();
		tMoveData.m_vecViewAngles = G::CurrentUserCmd ? G::CurrentUserCmd->viewangles : pPlayer->GetEyeAngles();
	}
	else if (pPlayer->IsDormant())
	{
		tMoveData.m_vecVelocity = {};
		tMoveData.m_vecViewAngles = { 0.f, pPlayer->m_angEyeAngles().y, 0.f };
	}
	else
	{
		const bool bRecord = !vRecords.empty() && vRecords.front().m_flSimTime == pPlayer->m_flSimulationTime() && vRecords.size() > 1 && vRecords.front().m_iTicks <= MaxRecordGap;
		const auto pOrigins = H::Entities.GetOrigins(iIndex);
		if (bRecord)
			tMoveData.m_vecVelocity = EstimateVelocity(pPlayer, vRecords, tMoveStorage.m_bOnGround, tMoveStorage.m_bParachute, tPhysics);
		else if (vRecords.size() > 1 && pOrigins && pOrigins->size() >= 2 && H::Entities.GetAvgVelocity(iIndex))
			tMoveData.m_vecVelocity = *H::Entities.GetAvgVelocity(iIndex);
		else
			tMoveData.m_vecVelocity = pPlayer->m_vecVelocity();
		tMoveData.m_vecViewAngles = { 0.f, pPlayer->m_angEyeAngles().y, 0.f };
	}
	if (tMoveStorage.m_bOnGround)
		tMoveData.m_vecVelocity.z = 0.f;
	tMoveStorage.m_flViewYaw = tMoveData.m_vecViewAngles.y;

	tMoveStorage.m_bCharging = (bLocal || !pPlayer->IsDormant()) && pPlayer->InCond(TF_COND_SHIELD_CHARGE) && tMoveStorage.m_iWaterLevel < 2;
	if (tMoveStorage.m_bCharging)
	{
		static auto tf_demoman_charge_drain_time = H::ConVars.FindVar("tf_demoman_charge_drain_time");
		const float flDuration = SDK::AttribHookValue(tf_demoman_charge_drain_time ? tf_demoman_charge_drain_time->GetFloat() : 1.5f, "mod_charge_time", pPlayer);
		tMoveStorage.m_flChargeMeter = std::max(pPlayer->m_flChargeMeter(), 0.f);
		tMoveStorage.m_flChargeDrain = flDuration > 0.f ? 100.f / flDuration * TICK_INTERVAL : 100.f;
		tMoveStorage.m_flChargeExitSpeed = pPlayer->CalculateMaxSpeed(true);
		tMoveStorage.m_flChargeExitCap = tPhysics.m_flAirCap;
		tPhysics.m_flAirCap = tPhysics.m_flChargeSpeed;
	}

	tMoveStorage.m_flPredictedDelta = GetPredictedDelta(pPlayer);
	tMoveStorage.m_flSimTime = pPlayer->m_flSimulationTime();
	tMoveStorage.m_flPredictedSimTime = tMoveStorage.m_flSimTime + tMoveStorage.m_flPredictedDelta;
	tMoveStorage.m_vPredictedOrigin = tMoveData.m_vecAbsOrigin;
}

static int GroundEvidenceTicks(CTFPlayer* pPlayer, std::deque<MoveData>& vRecords, const Vec3& vVelocity)
{
	if (vRecords.size() < 2)
		return 0;

	const float flSpeed = vVelocity.Length2D();
	if (flSpeed <= 1.f)
		return 0;

	const Vec3 vDirection = { vVelocity.x / flSpeed, vVelocity.y / flSpeed, 0.f };
	const auto& tNewest = vRecords.front();
	int iEvidenceTicks = 0;
	for (size_t k = 1; k < vRecords.size(); k++)
	{
		auto& tRecord = vRecords[k - 1];
		const auto& tPrev = vRecords[k];
		if (!MovementHistory::SameSegment(tNewest, tRecord, tPrev, MoveEnum::Ground, MaxRecordGap))
			break;
		ResolveWall(pPlayer, tRecord, tPrev);
		if (tRecord.m_bWall)
			break;

		const float flRecordSpeed = tRecord.m_vVelocity.Length2D();
		if (flRecordSpeed <= 1.f || (tRecord.m_vVelocity.x * vDirection.x + tRecord.m_vVelocity.y * vDirection.y) / flRecordSpeed < 0.82f)
			break;

		iEvidenceTicks += std::max(tRecord.m_iTicks, 1);
		if (iEvidenceTicks >= 24)
			break;
	}
	return iEvidenceTicks;
}

static bool IsGroundDecelerating(CTFPlayer* pPlayer, std::deque<MoveData>& vRecords, float flSpeed, float flCap)
{
	if (vRecords.size() < 2 || flSpeed >= flCap * 0.94f)
		return false;

	const auto& tNewest = vRecords.front();
	int iSpanTicks = 0;
	for (size_t k = 1; k < vRecords.size() && k < 4; k++)
	{
		const auto& tPrev = vRecords[k];
		if (!MovementHistory::SameSegment(tNewest, vRecords[k - 1], tPrev, MoveEnum::Ground, MaxRecordGap))
			break;
		ResolveWall(pPlayer, vRecords[k - 1], tPrev);
		if (vRecords[k - 1].m_bWall)
			break;

		iSpanTicks += std::max(vRecords[k - 1].m_iTicks, 1);
		const float flPrevSpeed = std::min(tPrev.m_vVelocity.Length2D(), flCap);
		if (flPrevSpeed - flSpeed > std::max(8.f, 4.f * float(iSpanTicks)))
			return true;
	}
	return false;
}

bool CMovementSimulation::SetupController(MoveStorage& tMoveStorage, const MovementHistory::FitSettings& tSettings)
{
	auto pPlayer = tMoveStorage.m_pPlayer;
	auto& tMoveData = tMoveStorage.m_MoveData;
	auto& vRecords = m_mHistory.at(pPlayer->entindex()).m_vRecords;

	if (tMoveStorage.m_bCharging)
	{
		tMoveStorage.m_tGround = tMoveStorage.m_tAir = { MoveModelEnum::Charge };
		if (!tMoveStorage.m_bLocal)
			return false;
	}

	if (tMoveStorage.m_bLocal)
	{
		if (!tMoveStorage.m_bCharging)
			tMoveStorage.m_tGround = tMoveStorage.m_tAir = { MoveModelEnum::Input };

		if (G::CurrentUserCmd)
		{
			const auto& tAutoStrafe = F::Misc.m_tAutoStrafe;
			const CUserCmd* pInput = tSettings.m_bAir && tAutoStrafe.m_bStrafed ? &G::OriginalCmd : G::CurrentUserCmd;
			tMoveData.m_flForwardMove = pInput->forwardmove;
			tMoveData.m_flSideMove = pInput->sidemove;
			tMoveData.m_flUpMove = pInput->upmove;
			if (tSettings.m_bAir)
				tMoveStorage.m_iStrafeMode = tAutoStrafe.m_iMode, tMoveStorage.m_flStrafeOffset = tAutoStrafe.m_flOffset;
		}

		if (!tMoveStorage.m_bCharging)
		{
			const float flTurn = MovementHistory::LocalViewTurn(vRecords, EyeTurnMax);
			if (tSettings.m_bGround)
				tMoveStorage.m_tGround.m_flTurn = flTurn;
			if (tSettings.m_bAir)
				tMoveStorage.m_tAir.m_flTurn = flTurn;
		}

		if (Vars::Misc::Movement::Bunnyhop.Value && G::OriginalCmd.buttons & IN_JUMP)
			tMoveStorage.m_bBunnyHop = true, tMoveStorage.m_iHopTicks = 0;
		return false;
	}

	const bool bGround = tSettings.m_bGround;
	const bool bAir = tSettings.m_bAir;
	static const MoveFit_t tEmpty = {};
	const auto& tFit = (bGround || bAir) ? GetFit(pPlayer, tMoveStorage.m_tPhysics, tSettings) : tEmpty;
	if (tFit.m_vEndVelocity && tFit.m_flSimTime == tMoveStorage.m_flSimTime
		&& (tMoveStorage.m_bOnGround ? bGround && tFit.m_bGroundCurrent : bAir && tFit.m_bAirCurrent))
		tMoveData.m_vecVelocity.Set2D(*tFit.m_vEndVelocity);

	const Vec3& vVelocity = tMoveData.m_vecVelocity;
	const float flCap = GroundCap(tMoveData.m_flMaxSpeed, tMoveStorage.m_bLostFooting, false, 0.f) * (tMoveStorage.m_bDucked ? DuckSpeedCrop : 1.f);
	if (bGround && tFit.m_bGroundCurrent && tFit.m_tGround.m_iModel != MoveModelEnum::None)
		tMoveStorage.m_tGround = tFit.m_tGround;
	else if (!tMoveStorage.m_bOnGround)
		tMoveStorage.m_tGround = { MoveModelEnum::None };
	else if (vVelocity.Length2D() > 1.f && !IsGroundDecelerating(pPlayer, vRecords, vVelocity.Length2D(), flCap))
	{
		const float flScale = flCap > 0.f ? std::min(vVelocity.Length2D() / flCap, 1.f) : 1.f;
		const float flConfidence = EvidenceConfidence(GroundEvidenceTicks(pPlayer, vRecords, vVelocity));
		tMoveStorage.m_tGround = { MoveModelEnum::World, Heading(vVelocity), flScale, 0.f, flConfidence };
	}
	else
		tMoveStorage.m_tGround = { MoveModelEnum::Stop };

	tMoveStorage.m_tAir = (bAir && (tFit.m_bAirCurrent || tFit.m_iHopTicks >= 0)) ? tFit.m_tAir : MoveController_t{ MoveModelEnum::None };

	if (bGround || bAir)
		tMoveStorage.m_iHopTicks = tFit.m_iHopTicks, tMoveStorage.m_iGroundTicks = tFit.m_iGroundTicks, tMoveStorage.m_iMaxHops = tFit.m_iMaxHops;

	if (pPlayer->InCond(TF_COND_STUNNED) && (pPlayer->m_iStunFlags() & TF_STUN_CONTROLS || pPlayer->m_iStunFlags() & TF_STUN_MOVEMENT && pPlayer->m_iMovementStunAmount() == 255))
	{
		tMoveStorage.m_tGround = { MoveModelEnum::Stop }, tMoveStorage.m_tAir = { MoveModelEnum::None };
#ifdef _DEBUG
		tMoveStorage.m_bNeuralGround = false;
		tMoveStorage.m_bNeuralAir = false;
#endif
		return false;
	}

#ifdef _DEBUG
	tMoveStorage.m_bNeuralGround = false;
	tMoveStorage.m_bNeuralAir = false;
	tMoveStorage.m_iNeuralStep = 0;
	tMoveStorage.m_iNeuralStartTick = 0;
	tMoveStorage.m_flNeuralBaseYaw = tMoveStorage.m_flViewYaw;
	tMoveStorage.m_tNeural = {};

	const int iNeuralMode = Vars::Aimbot::Projectile::NeuralPrediction.Value;
	if ((bGround || bAir) && iNeuralMode != Vars::Aimbot::Projectile::NeuralPredictionEnum::Off)
	{
		uint32_t uSteamId32 = 0;
		player_info_t tPlayerInfo = {};
		if (I::EngineClient && I::EngineClient->GetPlayerInfo(pPlayer->entindex(), &tPlayerInfo))
			uSteamId32 = tPlayerInfo.friendsID;

		if (F::NeuralPred.GetPrediction(pPlayer->entindex(), uSteamId32, tMoveStorage.m_tNeural))
		{
			const int iAgeTicks = TIME_TO_TICKS(pPlayer->m_flSimulationTime() - tMoveStorage.m_tNeural.m_flSimTime);
			const float flMidSigma = tMoveStorage.m_tNeural.m_aKnots[6].m_flSigmaXY;
			const float flMaxUnc = std::max(Vars::Aimbot::Projectile::NeuralMaxUncertainty.Value, 1.f);
			bool bPassGate = false;
			if (iAgeTicks >= -1 && iAgeTicks <= 4)
			{
				if (iNeuralMode == Vars::Aimbot::Projectile::NeuralPredictionEnum::NeuralOnly)
					bPassGate = true;
				else if (iNeuralMode == Vars::Aimbot::Projectile::NeuralPredictionEnum::PreferNeural)
					bPassGate = !F::NeuralPred.ShouldFallback() && flMidSigma <= flMaxUnc * 1.5f;
				else
					bPassGate = !F::NeuralPred.ShouldFallback() && flMidSigma <= flMaxUnc;
			}

			if (bPassGate)
			{
				tMoveStorage.m_iNeuralStep = std::max(0, iAgeTicks);
				const float flConf = std::clamp(1.f - (flMidSigma / flMaxUnc) * 0.5f, 0.1f, 1.f);
				if (bGround)
				{
					tMoveStorage.m_bNeuralGround = true;
					tMoveStorage.m_tGround = { MoveModelEnum::Neural, 0.f, 1.f, 0.f, flConf };
				}
				if (bAir)
				{
					tMoveStorage.m_bNeuralAir = true;
					tMoveStorage.m_tAir = { MoveModelEnum::Neural, 0.f, 1.f, 0.f, flConf };
				}
			}
		}
	}
	if (tMoveStorage.m_bOnGround ? tMoveStorage.m_bNeuralGround : tMoveStorage.m_bNeuralAir)
		return false;
#endif

	return tMoveStorage.m_bOnGround
		? bGround && tFit.m_bGroundCurrent && tFit.m_tGround.m_iModel != MoveModelEnum::None
		: bAir && tFit.m_bAirCurrent && tFit.m_tAir.m_iModel != MoveModelEnum::None;
}

bool CMovementSimulation::Initialize(CBaseEntity* pEntity, MoveStorage& tMoveStorage, bool bHitchance, bool bStrafe, bool bPredict, const Vec3* pvOrigin)
{
	PROJ_ZONE(MoveInit);

	auto vPath = std::move(tMoveStorage.m_vPath);
	vPath.clear();
	tMoveStorage = {};
	tMoveStorage.m_vPath = std::move(vPath);
	if (!pEntity || !pEntity->IsPlayer() || !pEntity->As<CTFPlayer>()->IsAlive())
	{
		tMoveStorage.m_bInitFailed = tMoveStorage.m_bFailed = true;
		return false;
	}

	auto pPlayer = pEntity->As<CTFPlayer>();
	tMoveStorage.m_pPlayer = pPlayer;
	tMoveStorage.m_bLocal = pPlayer->entindex() == I::EngineClient->GetLocalPlayer();
	if (!tMoveStorage.m_bLocal && pPlayer->IsDormant())
		bStrafe = false;

	const int iEntIndex = pPlayer->entindex();
	const float flSimTime = pPlayer->m_flSimulationTime();
	const Vec3 vStartOrigin = pvOrigin ? *pvOrigin : pPlayer->m_vecOrigin();
	const int iStrafeFlags = bStrafe ? Vars::Aimbot::Projectile::StrafePrediction.Value : 0;
	const MovementHistory::PredictionSettings tSettings = {
		{ (iStrafeFlags & Vars::Aimbot::Projectile::StrafePredictionEnum::Ground) != 0,
		  (iStrafeFlags & Vars::Aimbot::Projectile::StrafePredictionEnum::Air) != 0,
		  Vars::Aimbot::Projectile::GroundSamples.Value, Vars::Aimbot::Projectile::AirSamples.Value },
		Vars::Aimbot::Projectile::DeltaCount.Value, Vars::Aimbot::Projectile::DeltaMode.Value,
#ifdef _DEBUG
		Vars::Aimbot::Projectile::NeuralPrediction.Value, Vars::Aimbot::Projectile::NeuralMaxUncertainty.Value
#endif
	};
	const int iChoke = bPredict ? H::Entities.GetChoke(iEntIndex) : 0;
	const auto& tHistory = GetHistory(pPlayer, tMoveStorage.m_bLocal, flSimTime);
	const int iHandle = tHistory.m_iHandle;

	if (!tMoveStorage.m_bLocal)
	{
		for (int iSlot = 0; iSlot < int(m_vCache.size()); iSlot++)
		{
			const auto& tEntry = m_vCache[iSlot];
			if (tEntry.m_iHandle != iHandle || tEntry.m_tInitState.m_pPlayer != pPlayer || tEntry.m_flSimTime != flSimTime || tEntry.m_vStartOrigin != vStartOrigin
				|| tEntry.m_bStrafe != bStrafe || tEntry.m_bPredict != bPredict || tEntry.m_tSettings != tSettings || tEntry.m_iChoke != iChoke)
				continue;

			if (tEntry.m_bStuckFailed)
			{
				tMoveStorage = tEntry.m_tInitState;
				tMoveStorage.m_bCached = true;
				tMoveStorage.m_iCacheSlot = -1;
				tMoveStorage.m_iCacheStep = 0;
				return true;
			}

			if (bHitchance && bStrafe && Vars::Aimbot::Projectile::HitChance.Value
				&& tEntry.m_bFitted && tEntry.m_flConfidence * 100.f < Vars::Aimbot::Projectile::HitChance.Value)
			{
				if (Vars::Debug::Logging.Value)
					SDK::Output("MovementSimulation", std::format("Hitchance ({}% < {}%)", tEntry.m_flConfidence * 100, Vars::Aimbot::Projectile::HitChance.Value).c_str(), { 80, 200, 120 }, Vars::Debug::Logging.Value);
				tMoveStorage.m_bFailed = true;
				return false;
			}

			tMoveStorage = tEntry.m_tInitState;
			tMoveStorage.m_bCached = true;
			tMoveStorage.m_iCacheSlot = iSlot;
			tMoveStorage.m_iCacheStep = 0;
			tMoveStorage.m_vPath.reserve(256);
			return true;
		}
	}

	SetupPhysics(tMoveStorage);
	SetupMoveData(tMoveStorage, pvOrigin);
	if (CheckStuck(tMoveStorage))
	{
		tMoveStorage.m_bFailed = true;
		if (!tMoveStorage.m_bLocal)
		{
			MoveCacheEntry_t tEntry = {};
			tEntry.m_iEntIndex = iEntIndex;
			tEntry.m_iHandle = iHandle;
			tEntry.m_flSimTime = flSimTime;
			tEntry.m_vStartOrigin = vStartOrigin;
			tEntry.m_bStrafe = bStrafe;
			tEntry.m_bPredict = bPredict;
			tEntry.m_tSettings = tSettings;
			tEntry.m_iChoke = iChoke;
			tEntry.m_bStuckFailed = true;
			tEntry.m_tInitState = tMoveStorage;
			if (m_vCache.size() >= 128)
				m_vCache.erase(m_vCache.begin());
			m_vCache.push_back(std::move(tEntry));
		}
		return true;
	}

	const bool bFitted = SetupController(tMoveStorage, tSettings.m_tFit);
	const float flConfidence = (tMoveStorage.m_bOnGround ? tMoveStorage.m_tGround : tMoveStorage.m_tAir).m_flConfidence;

	tMoveStorage.m_vPath.reserve(256);
	tMoveStorage.m_vPath.push_back(tMoveStorage.m_MoveData.m_vecAbsOrigin);
	tMoveStorage.m_iCacheSlot = -1;
	tMoveStorage.m_iCacheStep = 0;
	tMoveStorage.m_bCached = false;
	for (int i = 0; i < iChoke; i++)
		RunTick(tMoveStorage);

	if (!tMoveStorage.m_bLocal)
	{
		tMoveStorage.m_uCacheId = ++m_uNextCacheId;
		MoveCacheEntry_t tEntry = {};
		tEntry.m_iHandle = iHandle;
		tEntry.m_iEntIndex = iEntIndex;
		tEntry.m_flSimTime = flSimTime;
		tEntry.m_vStartOrigin = vStartOrigin;
		tEntry.m_bStrafe = bStrafe;
		tEntry.m_bPredict = bPredict;
		tEntry.m_tSettings = tSettings;
		tEntry.m_iChoke = iChoke;
		tEntry.m_bStuckFailed = false;
		tEntry.m_bFitted = bFitted;
		tEntry.m_flConfidence = flConfidence;
		tEntry.m_tInitState = tMoveStorage;
		tEntry.m_tFrontier = tMoveStorage;
		tEntry.m_tFrontier.m_iCacheSlot = -1;
		tEntry.m_tFrontier.m_vPath.clear();
		tEntry.m_vSteps.reserve(256);
		if (m_vCache.size() >= 128)
			m_vCache.erase(m_vCache.begin());
		m_vCache.push_back(std::move(tEntry));
		tMoveStorage.m_iCacheSlot = int(m_vCache.size()) - 1;
		tMoveStorage.m_iCacheStep = 0;
		tMoveStorage.m_bCached = false;
	}

	if (bHitchance && bStrafe && Vars::Aimbot::Projectile::HitChance.Value && !tMoveStorage.m_bLocal
		&& bFitted && flConfidence * 100.f < Vars::Aimbot::Projectile::HitChance.Value)
	{
		if (Vars::Debug::Logging.Value)
			SDK::Output("MovementSimulation", std::format("Hitchance ({}% < {}%)", flConfidence * 100, Vars::Aimbot::Projectile::HitChance.Value).c_str(), { 80, 200, 120 }, Vars::Debug::Logging.Value);
		tMoveStorage.m_bFailed = true;
		return false;
	}

	return true;
}

void CMovementSimulation::StepTick(MoveStorage& tMoveStorage, bool bPath, RunTickCallback* pCallback)
{
	PROJ_ZONE(MoveTick);
	PROJ_COUNT(MoveTicks);

	if (tMoveStorage.m_bFailed || !tMoveStorage.m_pPlayer)
		return;

	CartPoseGuard_t tCartGuard;
	if (F::CartSim.HasMovingCarts())
		F::CartSim.PoseCartsNear(TICKS_TO_TIME(tMoveStorage.m_iSimTicks + 1), tMoveStorage.m_MoveData.m_vecAbsOrigin, 160.f);

	auto& tMoveData = tMoveStorage.m_MoveData;
	auto& tPhysics = tMoveStorage.m_tPhysics;
	Vec3& vVelocity = tMoveData.m_vecVelocity;
	const float flHalfGravity = tPhysics.m_flGravity * TICK_INTERVAL * 0.5f;

	if (tMoveStorage.m_bCharging && (tMoveStorage.m_flChargeMeter -= tMoveStorage.m_flChargeDrain) <= 0.f)
	{
		tMoveStorage.m_bCharging = false;
		tMoveData.m_flMaxSpeed = tMoveData.m_flClientMaxSpeed = tMoveStorage.m_flChargeExitSpeed;
		tPhysics.m_flAirCap = tMoveStorage.m_flChargeExitCap;
		if (tMoveStorage.m_tGround.m_iModel == MoveModelEnum::Charge)
			tMoveStorage.m_tGround = { MoveModelEnum::View, 0.f, 1.f };
		if (tMoveStorage.m_tAir.m_iModel == MoveModelEnum::Charge)
			tMoveStorage.m_tAir = { MoveModelEnum::None };
	}

#ifdef _DEBUG
	const bool bNeuralStep = !tMoveStorage.m_bLocal && (tMoveStorage.m_bOnGround ? tMoveStorage.m_bNeuralGround : tMoveStorage.m_bNeuralAir) && tMoveStorage.m_tNeural.m_bValid;
	const NeuralKnot_t tNeuralKnot = bNeuralStep ? tMoveStorage.m_tNeural.SampleAtTick(tMoveStorage.m_iNeuralStep + 1) : NeuralKnot_t{};
#endif

	if (tMoveStorage.m_bOnGround && tMoveStorage.m_iWaterLevel <= 1 && !tMoveStorage.m_bDucked)
	{
		bool bDoJump = false;
		if (tMoveStorage.m_iHopTicks >= 0)
		{
			if (tMoveStorage.m_iGroundTicks >= tMoveStorage.m_iHopTicks)
				bDoJump = true;
			else
				tMoveStorage.m_iGroundTicks++;
		}
#ifdef _DEBUG
		else if (bNeuralStep && tNeuralKnot.m_flJumpProb >= 0.55f)
		{
			bDoJump = true;
		}
#endif
		if (bDoJump)
		{
			vVelocity.z -= flHalfGravity;
			const float flMax = tMoveData.m_flMaxSpeed * 1.2f, flSpeed = vVelocity.Length();
			if (flMax > 0.f && flSpeed > flMax)
				vVelocity *= flMax / flSpeed;
			vVelocity.z += tPhysics.m_flJumpVelocity;
			tMoveStorage.m_bOnGround = false;
			tMoveStorage.m_iGroundTicks = 0;
			if (!tMoveStorage.m_bLocal && !tMoveStorage.m_bBunnyHop && tMoveStorage.m_iHopTicks >= 0)
			{
				tMoveStorage.m_iPredictedHops++;
				if (tMoveStorage.m_iMaxHops > 0 && tMoveStorage.m_iPredictedHops >= tMoveStorage.m_iMaxHops)
					tMoveStorage.m_iHopTicks = -1;
			}
		}
	}

	const bool bSwimming = tMoveStorage.m_iWaterLevel > 1;

	if (tMoveStorage.m_bParachute && !tMoveStorage.m_bOnGround && !bSwimming && vVelocity.z < 0.f)
	{
		vVelocity.z = std::max(vVelocity.z, tPhysics.m_flParachuteZ);
		const float flDrag = tPhysics.m_flParachuteXY;
		const float flReduceX = fabsf(vVelocity.x) > flDrag ? (fabsf(vVelocity.x) - flDrag) / 3.f - 10.f : 0.f;
		const float flReduceY = fabsf(vVelocity.y) > flDrag ? (fabsf(vVelocity.y) - flDrag) / 3.f - 10.f : 0.f;
		vVelocity.x = std::clamp(vVelocity.x, -flDrag - flReduceX, flDrag + flReduceX);
		vVelocity.y = std::clamp(vVelocity.y, -flDrag - flReduceY, flDrag + flReduceY);
	}

	if (!tMoveStorage.m_bOnGround && !bSwimming)
		vVelocity.z -= flHalfGravity;
	ClampVelocity(vVelocity, tPhysics.m_flMaxVelocity);

	if (!bSwimming && tMoveStorage.m_bOnGround)
	{
		vVelocity.z = 0.f;
		GroundFriction(vVelocity, tMoveStorage.m_flSurfaceFriction, tPhysics);
	}

	const bool bWasAirborne = !tMoveStorage.m_bOnGround;
	const float flPreMoveSpeed2D = vVelocity.Length2D();
	const float flInputForward = tMoveData.m_flForwardMove, flInputSide = tMoveData.m_flSideMove;
	if (tMoveStorage.m_iStrafeMode && !tMoveStorage.m_bOnGround && !bSwimming)
	{
		if (tMoveStorage.m_iStrafeMode == Vars::Misc::Movement::AutoStrafeEnum::Legit)
		{
			if (tMoveStorage.m_tAir.m_flTurn)
				tMoveData.m_flForwardMove = 0.f, tMoveData.m_flSideMove = tMoveStorage.m_tAir.m_flTurn > 0.f ? -450.f : 450.f;
		}
		else if (flPreMoveSpeed2D >= 1.f)
		{
			const float flAccel = tPhysics.m_flAirAccelerate * std::min(450.f, tMoveData.m_flMaxSpeed) * TICK_INTERVAL * tMoveStorage.m_flSurfaceFriction;
			const auto tMove = AirMovement::Strafe(vVelocity.x, vVelocity.y, tMoveData.m_vecViewAngles.y + tMoveStorage.m_flStrafeOffset, tMoveData.m_vecViewAngles.y,
				flAccel, tPhysics.m_flAirCap, Vars::Misc::Movement::AutoStrafeRetrack.Value / 100.f);
			tMoveData.m_flForwardMove = tMove.m_flForward;
			tMoveData.m_flSideMove = tMove.m_flSide;
		}
	}
	if (bSwimming)
		WaterMove(tMoveStorage);
	else if (tMoveStorage.m_bOnGround)
		WalkMove(tMoveStorage);
	else
		AirMove(tMoveStorage);
	tMoveData.m_flForwardMove = flInputForward, tMoveData.m_flSideMove = flInputSide;

	CategorizePosition(tMoveStorage);
	if (bWasAirborne && tMoveStorage.m_bOnGround)
	{
		tMoveStorage.m_iGroundTicks = 1;
		if (!tMoveStorage.m_bLocal && !tMoveStorage.m_bCharging && tMoveStorage.m_tGround.m_iModel == MoveModelEnum::None)
		{
			const float flSpeed = vVelocity.Length2D();
			const float flCap = GroundCap(tMoveData.m_flMaxSpeed, tMoveStorage.m_bLostFooting, false, 0.f) * (tMoveStorage.m_bDucked ? DuckSpeedCrop : 1.f);
			const bool bDecelOrLow = flSpeed <= 1.f || tMoveStorage.m_bLostFooting
				|| flSpeed < flPreMoveSpeed2D - 10.f
				|| (tMoveStorage.m_tAir.m_iModel == MoveModelEnum::None && tMoveStorage.m_iHopTicks < 0 && flCap > 0.f && flSpeed < flCap * 0.25f);
			if (bDecelOrLow)
				tMoveStorage.m_tGround = { MoveModelEnum::Stop };
			else
				tMoveStorage.m_tGround = { MoveModelEnum::World, Heading(vVelocity), flCap > 0.f ? std::min(flSpeed / flCap, 1.f) : 1.f };
		}
	}

	if (!bSwimming)
		vVelocity.z -= flHalfGravity;
	if (tMoveStorage.m_bOnGround)
		vVelocity.z = 0.f;
	ClampVelocity(vVelocity, tPhysics.m_flMaxVelocity);

	if (!tMoveStorage.m_bLocal)
	{
#ifdef _DEBUG
		if (bNeuralStep)
		{
			tMoveStorage.m_flViewYaw += tNeuralKnot.m_flTurnRateDeg;
		}
		else
#endif
		{
			auto& tController = tMoveStorage.m_bOnGround ? tMoveStorage.m_tGround : tMoveStorage.m_tAir;
			tMoveStorage.m_flViewYaw += tController.m_flTurn;
			tMoveStorage.m_tGround.m_flTurn *= EyeTurnFade, tMoveStorage.m_tAir.m_flTurn *= EyeTurnFade;
			if (!tMoveStorage.m_bOnGround)
				tMoveStorage.m_flSweepKept *= SweepFade;
			if (tMoveStorage.m_bOnGround && !tMoveStorage.m_bCharging
				&& (tMoveStorage.m_tGround.m_iModel == MoveModelEnum::World || tMoveStorage.m_tGround.m_iModel == MoveModelEnum::View))
			{
				const float flConf = std::clamp(tMoveStorage.m_tGround.m_flConfidence, 0.f, 1.f);
				const int iSteadyTicks = 6 + int(17.f * flConf);
				if (tMoveStorage.m_iSimTicks >= iSteadyTicks)
				{
					tMoveStorage.m_tGround.m_flScale *= 0.900f + 0.096f * flConf;
					if (tMoveStorage.m_tGround.m_flScale < 0.02f)
						tMoveStorage.m_tGround.m_flScale = 0.f;
				}
			}
		}
		tMoveData.m_vecViewAngles.y = tMoveStorage.m_flViewYaw;
	}
	else
	{
		tMoveStorage.m_flViewYaw += (tMoveStorage.m_bOnGround ? tMoveStorage.m_tGround : tMoveStorage.m_tAir).m_flTurn;
		tMoveStorage.m_tGround.m_flTurn *= EyeTurnFade, tMoveStorage.m_tAir.m_flTurn *= EyeTurnFade;
		tMoveData.m_vecViewAngles.y = tMoveStorage.m_flViewYaw;
	}
	tMoveStorage.m_iSimTicks++;
#ifdef _DEBUG
	tMoveStorage.m_iNeuralStep++;
#endif

	if (pCallback)
		(*pCallback)(tMoveData);

	tMoveStorage.m_flSimTime = ROUND_TO_TICKS(tMoveStorage.m_flSimTime + TICK_INTERVAL);
	tMoveStorage.m_bPredictNetworked = TIME_TO_TICKS(tMoveStorage.m_flSimTime) >= TIME_TO_TICKS(tMoveStorage.m_flPredictedSimTime);
	if (tMoveStorage.m_bPredictNetworked)
	{
		tMoveStorage.m_vPredictedOrigin = tMoveData.m_vecAbsOrigin;
		tMoveStorage.m_flPredictedSimTime += tMoveStorage.m_flPredictedDelta;
	}

	if (bPath)
		tMoveStorage.m_vPath.push_back(tMoveData.m_vecAbsOrigin);
}

CMovementSimulation::MoveCacheStep_t CMovementSimulation::MakeCacheStep(const MoveStorage& tMoveStorage)
{
	return {
		tMoveStorage.m_MoveData.m_vecAbsOrigin,
		tMoveStorage.m_MoveData.m_vecVelocity,
		tMoveStorage.m_vPredictedOrigin,
		tMoveStorage.m_tGround,
		tMoveStorage.m_tAir,
		tMoveStorage.m_flViewYaw,
		tMoveStorage.m_flSweepKept,
		tMoveStorage.m_MoveData.m_flMaxSpeed,
		tMoveStorage.m_tPhysics.m_flAirCap,
		tMoveStorage.m_flChargeMeter,
		tMoveStorage.m_flSurfaceFriction,
		tMoveStorage.m_iWaterLevel,
		tMoveStorage.m_iHopTicks,
		tMoveStorage.m_iGroundTicks,
		tMoveStorage.m_iPredictedHops,
		tMoveStorage.m_iSimTicks,
		tMoveStorage.m_bOnGround,
		tMoveStorage.m_bLostFooting,
		tMoveStorage.m_bAirCurrent,
		tMoveStorage.m_bCharging,
		tMoveStorage.m_flSimTime,
		tMoveStorage.m_flPredictedSimTime,
					tMoveStorage.m_bPredictNetworked
#ifdef _DEBUG
					, tMoveStorage.m_iNeuralStep
#endif
	};
}

void CMovementSimulation::ApplyCacheStep(MoveStorage& tMoveStorage, const MoveCacheStep_t& tStep, bool bPath)
{
	tMoveStorage.m_MoveData.m_vecAbsOrigin = tStep.m_vAbsOrigin;
	tMoveStorage.m_MoveData.m_vecVelocity = tStep.m_vVelocity;
	tMoveStorage.m_vPredictedOrigin = tStep.m_vPredictedOrigin;
	tMoveStorage.m_tGround = tStep.m_tGround;
	tMoveStorage.m_tAir = tStep.m_tAir;
	tMoveStorage.m_flViewYaw = tStep.m_flViewYaw;
	tMoveStorage.m_MoveData.m_vecViewAngles.y = tStep.m_flViewYaw;
	tMoveStorage.m_flSweepKept = tStep.m_flSweepKept;
	tMoveStorage.m_MoveData.m_flMaxSpeed = tMoveStorage.m_MoveData.m_flClientMaxSpeed = tStep.m_flMaxSpeed;
	tMoveStorage.m_tPhysics.m_flAirCap = tStep.m_flAirCap;
	tMoveStorage.m_flChargeMeter = tStep.m_flChargeMeter;
	tMoveStorage.m_flSurfaceFriction = tStep.m_flSurfaceFriction;
	tMoveStorage.m_iWaterLevel = tStep.m_iWaterLevel;
	tMoveStorage.m_iHopTicks = tStep.m_iHopTicks;
	tMoveStorage.m_iGroundTicks = tStep.m_iGroundTicks;
	tMoveStorage.m_iPredictedHops = tStep.m_iPredictedHops;
	tMoveStorage.m_iSimTicks = tStep.m_iSimTicks;
	tMoveStorage.m_bOnGround = tStep.m_bOnGround;
	tMoveStorage.m_bLostFooting = tStep.m_bLostFooting;
	tMoveStorage.m_bAirCurrent = tStep.m_bAirCurrent;
	tMoveStorage.m_bCharging = tStep.m_bCharging;
	tMoveStorage.m_flSimTime = tStep.m_flSimTime;
	tMoveStorage.m_flPredictedSimTime = tStep.m_flPredictedSimTime;
	tMoveStorage.m_bPredictNetworked = tStep.m_bPredictNetworked;
#ifdef _DEBUG
	tMoveStorage.m_iNeuralStep = tStep.m_iNeuralStep;
#endif
	if (bPath)
		tMoveStorage.m_vPath.push_back(tStep.m_vAbsOrigin);
}

void CMovementSimulation::RunTick(MoveStorage& tMoveStorage, bool bPath, RunTickCallback* pCallback)
{
	if (tMoveStorage.m_bFailed || !tMoveStorage.m_pPlayer)
		return;

	if (!pCallback && tMoveStorage.m_iCacheSlot >= 0 && tMoveStorage.m_iCacheSlot < int(m_vCache.size()))
	{
		auto& tEntry = m_vCache[tMoveStorage.m_iCacheSlot];
		if (tEntry.m_tInitState.m_uCacheId == tMoveStorage.m_uCacheId && tEntry.m_tInitState.m_pPlayer == tMoveStorage.m_pPlayer)
		{
			if (tMoveStorage.m_iCacheStep < int(tEntry.m_vSteps.size()))
			{
				PROJ_COUNT(MoveTicks);
				PROJ_COUNT(MoveTicksCached);

				ApplyCacheStep(tMoveStorage, tEntry.m_vSteps[tMoveStorage.m_iCacheStep++], bPath);
				return;
			}

			StepTick(tEntry.m_tFrontier, false, nullptr);
			tEntry.m_vSteps.push_back(MakeCacheStep(tEntry.m_tFrontier));
			tMoveStorage.m_iCacheStep++;
			ApplyCacheStep(tMoveStorage, tEntry.m_vSteps.back(), bPath);
			return;
		}
	}

	tMoveStorage.m_iCacheSlot = -1;
	StepTick(tMoveStorage, bPath, pCallback);
}

void CMovementSimulation::RunTick(MoveStorage& tMoveStorage, bool bPath, RunTickCallback fCallback)
{
	RunTick(tMoveStorage, bPath, &fCallback);
}

float CMovementSimulation::GetPredictedDelta(CBaseEntity* pEntity)
{
	const auto it = m_mHistory.find(pEntity->entindex());
	if (it == m_mHistory.end() || it->second.m_pPlayer != pEntity || it->second.m_iHandle != pEntity->GetRefEHandle().ToInt()
		|| pEntity->m_flSimulationTime() < it->second.m_flSimTime)
		return TICK_INTERVAL;
	return it->second.m_tDeltas.Read(Vars::Aimbot::Projectile::DeltaCount.Value, Vars::Aimbot::Projectile::DeltaMode.Value, TICK_INTERVAL);
}

std::pair<float, float> CMovementSimulation::GetUncertaintyAtTick(const MoveStorage& tMoveStorage, int iTick) const
{
#ifdef _DEBUG
	if ((tMoveStorage.m_bNeuralGround || tMoveStorage.m_bNeuralAir) && tMoveStorage.m_tNeural.m_bValid)
	{
		const auto tKnot = tMoveStorage.m_tNeural.SampleAtTick(std::max(iTick, 1));
		return { tKnot.m_flSigmaXY, tKnot.m_flSigmaZ };
	}
#endif
	const auto& tController = tMoveStorage.m_bOnGround ? tMoveStorage.m_tGround : tMoveStorage.m_tAir;
	const float flConf = std::clamp(tController.m_flConfidence, 0.05f, 1.f);
	const float flScale = (1.f - flConf) * 48.f + float(std::max(iTick, 1)) * 0.6f;
	return { flScale, flScale * 0.5f };
}
