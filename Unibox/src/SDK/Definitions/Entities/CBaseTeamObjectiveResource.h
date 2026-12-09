#pragma once
#include "CBaseEntity.h"

class CBaseTeamObjectiveResource : public CBaseEntity
{
public:
	NETVAR(m_iNumControlPoints, int, "CBaseTeamObjectiveResource", "m_iNumControlPoints");
	NETVAR(m_bPlayingMiniRounds, bool, "CBaseTeamObjectiveResource", "m_bPlayingMiniRounds");
	NETVAR(m_nMannVsMachineMaxWaveCount, int, "CTFObjectiveResource", "m_nMannVsMachineMaxWaveCount");
	NETVAR(m_nMannVsMachineWaveCount, int, "CTFObjectiveResource", "m_nMannVsMachineWaveCount");
	NETVAR(m_bMannVsMachineBetweenWaves, bool, "CTFObjectiveResource", "m_bMannVsMachineBetweenWaves");

	NETVAR_ARRAY(m_vCPPositions, Vector, "CBaseTeamObjectiveResource", "m_vCPPositions[0]");
	NETVAR_ARRAY(m_flLazyCapPerc, float, "CBaseTeamObjectiveResource", "m_flLazyCapPerc");
	NETVAR_ARRAY(m_iBaseControlPoints, int, "CBaseTeamObjectiveResource", "m_iBaseControlPoints");
	NETVAR_ARRAY(m_iPreviousPoints, int, "CBaseTeamObjectiveResource", "m_iPreviousPoints");
	NETVAR_ARRAY(m_iOwner, int, "CBaseTeamObjectiveResource", "m_iOwner");
	NETVAR_ARRAY(m_bCPLocked, bool, "CBaseTeamObjectiveResource", "m_bCPLocked");
	NETVAR_ARRAY(m_flUnlockTimes, float, "CBaseTeamObjectiveResource", "m_flUnlockTimes");
	NETVAR_ARRAY(m_bTeamCanCap, bool, "CBaseTeamObjectiveResource", "m_bTeamCanCap");
	NETVAR_ARRAY(m_bInMiniRound, bool, "CBaseTeamObjectiveResource", "m_bInMiniRound");
	NETVAR_ARRAY(m_flTeamCapTime, float, "CBaseTeamObjectiveResource", "m_flTeamCapTime");
	NETVAR_ARRAY(m_iNumTeamMembers, int, "CBaseTeamObjectiveResource", "m_iNumTeamMembers");
	NETVAR_ARRAY(m_iCappingTeam, int, "CBaseTeamObjectiveResource", "m_iCappingTeam");
	NETVAR_ARRAY(m_iTeamInZone, int, "CBaseTeamObjectiveResource", "m_iTeamInZone");
	NETVAR_ARRAY(m_bBlocked, bool, "CBaseTeamObjectiveResource", "m_bBlocked");
	NETVAR_ARRAY(m_flPathDistance, float, "CBaseTeamObjectiveResource", "m_flPathDistance");
	NETVAR_ARRAY(m_iCPGroup, int, "CBaseTeamObjectiveResource", "m_iCPGroup");
	NETVAR_ARRAY(m_bTrackAlarm, bool, "CBaseTeamObjectiveResource", "m_bTrackAlarm");
};
