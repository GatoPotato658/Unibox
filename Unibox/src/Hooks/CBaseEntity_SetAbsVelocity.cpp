#include "../SDK/SDK.h"

#include <algorithm>
#include <array>

class AxisSet
{
public:
	float m_flOldAxisValue = 0.f;
	float m_flOldSimulationTime = 0.f;
	float m_flNewAxisValue = 0.f;
	float m_flNewSimulationTime = 0.f;

public:
	float Get(bool bZ = false) const
	{
		int iDeltaTicks = TIME_TO_TICKS(m_flNewSimulationTime - m_flOldSimulationTime);
		float flGravityCorrection = 0.f;
		if (bZ)
		{
			const float flDeltaTicks = float(iDeltaTicks) + 0.5f;
			flGravityCorrection = flDeltaTicks * (flDeltaTicks - 1.f) * 0.5f * SDK::GetGravity() * TICK_INTERVAL * TICK_INTERVAL;
		}
		float flDeltaValue = m_flNewAxisValue - m_flOldAxisValue;
		float flTickVelocity = flDeltaValue + (flDeltaValue ? PLAYER_ORIGIN_COMPRESSION / 2 * sign(m_flNewAxisValue) : 0.f) - flGravityCorrection;
		return flTickVelocity / TICKS_TO_TIME(iDeltaTicks);
	}
};

class AxisInfo
{
public:
	std::array<AxisSet, 3> m_aAxes = {};

public:
	AxisSet& operator[](int i)
	{
		return m_aAxes[i];
	}

	Vec3 Get(bool bGrounded = false) const
	{
		return { m_aAxes[0].Get(), m_aAxes[1].Get(), m_aAxes[2].Get(!bGrounded) };
	}
};


MAKE_HOOK(CBaseEntity_SetAbsVelocity, S::CBaseEntity_SetAbsVelocity(), void,
	void* rcx, const Vec3& vecAbsVelocity)
{
	DEBUG_RETURN(CBaseEntity_SetAbsVelocity, rcx, vecAbsVelocity);

	const auto dwRetAddr = uintptr_t(_ReturnAddress());
	const auto dwDesired = S::CBasePlayer_PostDataUpdate_SetAbsVelocity_Call();

	if (dwRetAddr != dwDesired || G::Unload)
		return CALL_ORIGINAL(rcx, vecAbsVelocity);
	
	const auto pPlayer = reinterpret_cast<CTFPlayer*>(rcx);
	if (pPlayer->IsDormant())
		return CALL_ORIGINAL(rcx, vecAbsVelocity);

	auto pRecords = H::Entities.GetOrigins(pPlayer->entindex());
	if (!pRecords || pRecords->empty())
		return CALL_ORIGINAL(rcx, vecAbsVelocity);

	auto& tOldRecord = pRecords->front();
	auto tNewRecord = VelFixRecord(pPlayer->m_vecOrigin() + Vec3(0, 0, pPlayer->GetSize().z), pPlayer->m_flSimulationTime());

	int iDeltaTicks = TIME_TO_TICKS(tNewRecord.m_flSimulationTime - tOldRecord.m_flSimulationTime);
	float flDeltaTime = TICKS_TO_TIME(iDeltaTicks);
	if (iDeltaTicks <= 0)
		return;

	static auto sv_lagcompensation_teleport_dist = H::ConVars.FindVar("sv_lagcompensation_teleport_dist");
	float flDist = powf(sv_lagcompensation_teleport_dist->GetFloat(), 2.f) * iDeltaTicks;
	if ((tNewRecord.m_vecOrigin - tOldRecord.m_vecOrigin).Length2DSqr() >= flDist)
	{
		pRecords->clear();
		return;
	}

	bool bGrounded = pPlayer->IsOnGround();

	AxisInfo tAxisInfo = {};
	for (int i = 0; i < 3; i++)
	{
		tAxisInfo[i].m_flOldAxisValue = tOldRecord.m_vecOrigin[i];
		tAxisInfo[i].m_flNewAxisValue = tNewRecord.m_vecOrigin[i];
		tAxisInfo[i].m_flOldSimulationTime = tOldRecord.m_flSimulationTime;
		tAxisInfo[i].m_flNewSimulationTime = tNewRecord.m_flSimulationTime;

		if (i == 2 && bGrounded)
			break;

		float flOldPos1 = tOldRecord.m_vecOrigin[i], flOldPos2 = flOldPos1 + PLAYER_ORIGIN_COMPRESSION * sign(flOldPos1);
		float flNewPos1 = tNewRecord.m_vecOrigin[i], flNewPos2 = flNewPos1 + PLAYER_ORIGIN_COMPRESSION * sign(flNewPos1);
		if (!flOldPos1)
		{
			flOldPos1 = -PLAYER_ORIGIN_COMPRESSION;
			flOldPos2 = PLAYER_ORIGIN_COMPRESSION;
		}
		if (!flNewPos1)
		{
			flNewPos1 = -PLAYER_ORIGIN_COMPRESSION;
			flNewPos2 = PLAYER_ORIGIN_COMPRESSION;
		}

		const auto [flMinDelta, flMaxDelta] = std::minmax({
			flNewPos1 - flOldPos1, flNewPos2 - flOldPos1, flNewPos1 - flOldPos2, flNewPos2 - flOldPos2 });
		const FloatRange_t flVelocityRange = { flMinDelta / flDeltaTime, flMaxDelta / flDeltaTime };

		for (auto& tRecord : *pRecords)
		{
			if (tAxisInfo[i].m_flOldSimulationTime <= tRecord.m_flSimulationTime)
				continue;

			float flRewind = -ROUND_TO_TICKS(tNewRecord.m_flSimulationTime - tRecord.m_flSimulationTime);
			FloatRange_t flPositionRange = { tAxisInfo[i].m_flNewAxisValue + flVelocityRange.Max * flRewind, tAxisInfo[i].m_flNewAxisValue + flVelocityRange.Min * flRewind };
			if (i == 2)
			{
		const float flHalfTickRewind = flRewind + TICK_INTERVAL * 0.5f;
		const float flGravityCorrection = SDK::GetGravity() * flHalfTickRewind * flHalfTickRewind * 0.5f;
				flPositionRange.Min -= flGravityCorrection;
				flPositionRange.Max -= flGravityCorrection;
			}
			if (flPositionRange.Min > tRecord.m_vecOrigin[i] || tRecord.m_vecOrigin[i] > flPositionRange.Max)
				break;

			tAxisInfo[i].m_flOldAxisValue = tRecord.m_vecOrigin[i];
			tAxisInfo[i].m_flOldSimulationTime = tRecord.m_flSimulationTime;
		}
	}

	H::Entities.SetAvgVelocity(pPlayer->entindex(), tAxisInfo.Get(bGrounded));
	CALL_ORIGINAL(rcx, (tNewRecord.m_vecOrigin - tOldRecord.m_vecOrigin) / flDeltaTime);
}
