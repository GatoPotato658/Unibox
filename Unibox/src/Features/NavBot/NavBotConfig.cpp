#include "NavBotConfig.h"

#include "Jobs/NavBotJobs.h"

namespace NavBotConfig
{
	static bool IsDemoknightLoadout()
	{
		if (G::HasWeaponForSlot[SLOT_PRIMARY])
		{
			const int iPrimaryId = G::SavedWepIds[SLOT_PRIMARY];
			if (iPrimaryId == TF_WEAPON_GRENADELAUNCHER || iPrimaryId == TF_WEAPON_CANNON)
				return false;
		}
		if (G::HasWeaponForSlot[SLOT_SECONDARY] && G::SavedWepIds[SLOT_SECONDARY] == TF_WEAPON_PIPEBOMBLAUNCHER)
			return false;
		return true;
	}

	NavBotClassConfig_t Select(CTFPlayer* pLocal)
	{
		if (!pLocal)
			return CONFIG_SOLDIER;

		switch (pLocal->m_iClass())
		{
		case TF_CLASS_SCOUT:
			return CONFIG_SCOUT;
		case TF_CLASS_SOLDIER:
			return CONFIG_SOLDIER;
		case TF_CLASS_PYRO:
			return CONFIG_PYRO;
		case TF_CLASS_DEMOMAN:
			return IsDemoknightLoadout() ? CONFIG_DEMOKNIGHT : CONFIG_DEMOMAN;
		case TF_CLASS_HEAVY:
			return CONFIG_HEAVY;
		case TF_CLASS_ENGINEER:
			if (!F::NavBotEngineer.IsEngieMode(pLocal))
				return CONFIG_GUNSLINGER_ENGINEER;
			return G::SavedDefIndexes[SLOT_MELEE] == Engi_t_TheGunslinger ? CONFIG_GUNSLINGER_ENGINEER : CONFIG_ENGINEER;
		case TF_CLASS_MEDIC:
			return CONFIG_MEDIC;
		case TF_CLASS_SNIPER:
			return G::SavedWepIds[SLOT_PRIMARY] == TF_WEAPON_COMPOUND_BOW ? CONFIG_HUNTSMAN : CONFIG_SNIPER;
		case TF_CLASS_SPY:
			return CONFIG_SPY;
		default:
			return CONFIG_SOLDIER;
		}
	}

	NavBotPersonality_t GetPersonality()
	{
		switch (Vars::Misc::Movement::NavBot::Personality.Value)
		{
		case Vars::Misc::Movement::NavBot::PersonalityEnum::Yolo:
			return { 0.55f, 0.82f, 0.35f, 0.78f, 130.f, 0.45f, 3, true };
		case Vars::Misc::Movement::NavBot::PersonalityEnum::Cautious:
			return { 1.35f, 1.22f, 1.85f, 1.18f, -85.f, 1.55f, 1, false };
		default:
			return { 1.0f, 1.0f, 1.0f, 1.0f, 0.f, 1.0f, 2, false };
		}
	}

	bool IsStealthedSpy(CTFPlayer* pLocal)
	{
		if (!pLocal || pLocal->m_iClass() != TF_CLASS_SPY)
			return false;
		if (pLocal->InCond(TF_COND_BURNING) || pLocal->InCond(TF_COND_URINE) || pLocal->InCond(TF_COND_MAD_MILK))
			return false;
		return pLocal->InCond(TF_COND_STEALTHED) || pLocal->InCond(TF_COND_DISGUISED);
	}
}
