#include "AutoJoin.h"
#include <array>

void CAutoJoin::Run(CTFPlayer* pLocal)
{
	static Timer tJoinTimer{}, tRandomTimer{};
	static int iRandomClass = 0;

	int iDesiredClass = Vars::Misc::Automation::ForceClass.Value;

	if (Vars::Misc::Automation::RandomClass.Value)
	{
		static float flRandomInterval = 0.f;
		if (!iRandomClass || tRandomTimer.Run(flRandomInterval))
		{
			const int iExclude = Vars::Misc::Automation::RandomClassExclude.Value;
			std::array<int, 9> aAllowedClasses = {};
			size_t nAllowedClasses = 0;
			for (int i = 1; i <= 9; ++i)
			{
				if (!(iExclude & (1 << (i - 1))))
					aAllowedClasses[nAllowedClasses++] = i;
			}
			if (!nAllowedClasses)
			{
				iRandomClass = 0;
				return;
			}
			iRandomClass = aAllowedClasses[SDK::RandomInt(0, static_cast<int>(nAllowedClasses) - 1)];
			flRandomInterval = SDK::RandomFloat(Vars::Misc::Automation::RandomClassInterval.Value.Min, Vars::Misc::Automation::RandomClassInterval.Value.Max) * 60.f;
		}
		iDesiredClass = iRandomClass;
	}
	else
		iRandomClass = 0;

	if (iDesiredClass && tJoinTimer.Run(1.f))
	{
		if (pLocal->IsInValidTeam())
		{
			if (pLocal->IsAlive() && pLocal->m_iClass() == iDesiredClass)
				return;

			I::EngineClient->ClientCmd_Unrestricted(std::format("joinclass {}", m_aClassNames[iDesiredClass - 1]).c_str());
			I::EngineClient->ClientCmd_Unrestricted("menuclosed");
		}
		else
		{
			I::EngineClient->ClientCmd_Unrestricted("team_ui_setup");
			I::EngineClient->ClientCmd_Unrestricted("menuopen");
			I::EngineClient->ClientCmd_Unrestricted("autoteam");
			I::EngineClient->ClientCmd_Unrestricted("menuclosed");
		}
	}
}
