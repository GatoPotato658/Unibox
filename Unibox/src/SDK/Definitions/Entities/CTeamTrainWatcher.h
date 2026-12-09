#pragma once
#include "CBaseEntity.h"

class CTeamTrainWatcher : public CBaseEntity
{
public:
	NETVAR(m_flTotalProgress, float, "CTeamTrainWatcher", "m_flTotalProgress");
	NETVAR(m_iTrainSpeedLevel, int, "CTeamTrainWatcher", "m_iTrainSpeedLevel");
	NETVAR(m_flRecedeTime, float, "CTeamTrainWatcher", "m_flRecedeTime");
	NETVAR(m_nNumCappers, int, "CTeamTrainWatcher", "m_nNumCappers");
	NETVAR(m_hGlowEnt, EHANDLE, "CTeamTrainWatcher", "m_hGlowEnt");
};
