#pragma once
#include "../../SDK/SDK.h"
#include "../Binds/Binds.h"
#include "../Visuals/Groups/Groups.h"
#include <array>
#include <string>
#include <type_traits>

namespace ConfigPresets
{
	inline constexpr std::array<const char*, 3> Names = { "closet", "rage", "bot" };

#ifdef TEXTMODE
	inline constexpr const char* Startup = "bot";
#else
	inline constexpr const char* Startup = "closet";
#endif

	inline bool IsPreset(const std::string& sName)
	{
		for (const char* sPreset : Names)
		{
			if (sName == sPreset)
				return true;
		}
		return false;
	}

	template <class T>
	inline void Set(ConfigVar<T>& tVar, const std::type_identity_t<T>& tValue, int iBind = DEFAULT_BIND)
	{
		tVar.Map[iBind] = tValue;
		if (iBind != DEFAULT_BIND)
			F::Binds.m_vBinds[iBind].m_vVars.push_back(&tVar);
	}

	inline int AddBind(const std::string& sName, int iType, int iInfo, int iKey = 0)
	{
		Bind_t tBind = {};
		tBind.m_sName = sName;
		tBind.m_iType = iType;
		tBind.m_iInfo = iInfo;
		tBind.m_iKey = iKey;
		F::Binds.m_vBinds.push_back(tBind);
		return int(F::Binds.m_vBinds.size()) - 1;
	}

	inline void AddEnemyGroup(int iDraw, int iStencil)
	{
		Group_t tGroup = {};
		tGroup.m_sName = "Enemies";
		tGroup.m_tColor = Color_t(255, 90, 90, 255);
		tGroup.m_iTargets = TargetsEnum::Players | TargetsEnum::Buildings;
		tGroup.m_iConditions = ConditionsEnum::Enemy;
		tGroup.m_tESP.Draw = iDraw;
		tGroup.m_tGlow.Stencil = iStencil;

		auto tGroupsLock = F::Groups.LockEditable();
		F::Groups.m_vGroups.push_back(tGroup);
	}

	inline void ApplyCloset()
	{
		namespace Aim = Vars::Aimbot;

		const int iAim = AddBind("Aim", BindEnum::Key, BindEnum::KeyEnum::Hold, VK_XBUTTON1);
		const int iSpectated = AddBind("Spectated", BindEnum::Misc, BindEnum::MiscEnum::SpectatedFirst);
		Set(Aim::General::AimType, Aim::General::AimTypeEnum::Off);
		Set(Aim::General::AimType, Aim::General::AimTypeEnum::Assistive, iAim);
		Set(Aim::General::AimType, Aim::General::AimTypeEnum::Off, iSpectated);

		Set(Aim::General::AimFOV, 5.f);
		Set(Aim::General::AssistStrength, 20.f);
		Set(Aim::General::AutoShoot, false);
		Set(Aim::General::FOVCircle, false);
		Set(Aim::General::TargetSelectionHitscan, Aim::General::TargetSelectionHitscanEnum::FOV);
		Set(Aim::General::Ignore, Aim::General::IgnoreEnum::Friends | Aim::General::IgnoreEnum::Party | Aim::General::IgnoreEnum::Invulnerable
			| Aim::General::IgnoreEnum::Invisible | Aim::General::IgnoreEnum::DeadRinger | Aim::General::IgnoreEnum::Disguised | Aim::General::IgnoreEnum::Taunting);
		Set(Aim::Hitscan::Modifiers, Aim::Hitscan::ModifiersEnum::WaitForHeadshot);
		Set(Aim::Melee::AutoBackstab, false);
		Set(Vars::Backtrack::Window, 80);
		Set(Vars::Misc::Movement::Bunnyhop, true);
		Set(Vars::Misc::Movement::BunnyhopChance, 75);

		AddEnemyGroup(ESPEnum::Name | ESPEnum::HealthBar, 0);
	}

	inline void ApplyRage()
	{
		namespace Aim = Vars::Aimbot;

		const int iCrits = AddBind("Crits", BindEnum::Key, BindEnum::KeyEnum::Hold, VK_XBUTTON1);
		const int iWarp = AddBind("Warp", BindEnum::Key, BindEnum::KeyEnum::Hold, VK_MBUTTON);
		Set(Vars::CritHack::ForceCrits, true, iCrits);
		Set(Vars::Doubletap::Warp, true, iWarp);

		Set(Aim::General::AimType, Aim::General::AimTypeEnum::Silent);
		Set(Aim::General::AimFOV, 180.f);
		Set(Aim::General::AutoShoot, true);
		Set(Aim::General::FOVCircle, false);
		Set(Aim::General::MaxTargets, 4);
		Set(Aim::General::NoSpread, true);
		Set(Aim::General::TargetSelectionHitscan, Aim::General::TargetSelectionHitscanEnum::Hybrid);
		Set(Aim::General::Target, Aim::General::TargetEnum::Players | Aim::General::TargetEnum::Sentry | Aim::General::TargetEnum::Dispenser
			| Aim::General::TargetEnum::Teleporter | Aim::General::TargetEnum::Stickies);
		Set(Aim::General::Ignore, Aim::General::IgnoreEnum::Friends | Aim::General::IgnoreEnum::Party | Aim::General::IgnoreEnum::Invulnerable);
		Set(Aim::Hitscan::Hitboxes, Aim::Hitscan::HitboxesEnum::Head | Aim::Hitscan::HitboxesEnum::Body | Aim::Hitscan::HitboxesEnum::Pelvis | Aim::Hitscan::HitboxesEnum::BodyaimIfLethal);
		Set(Aim::Hitscan::Modifiers, Aim::Hitscan::ModifiersEnum::WaitForHeadshot | Aim::Hitscan::ModifiersEnum::AutoScope | Aim::Hitscan::ModifiersEnum::AutoRev);
		Set(Aim::Hitscan::SpreadOptimization, true);
		Set(Aim::Hitscan::ForwardTrack, true);
		Set(Aim::Projectile::Hitboxes, Aim::Projectile::HitboxesEnum::Auto | Aim::Projectile::HitboxesEnum::Head | Aim::Projectile::HitboxesEnum::Body
			| Aim::Projectile::HitboxesEnum::Feet | Aim::Projectile::HitboxesEnum::BodyaimIfLethal | Aim::Projectile::HitboxesEnum::PrioritizeFeet);
		Set(Aim::Projectile::AutoDetonate, Aim::Projectile::AutoDetonateEnum::Stickies | Aim::Projectile::AutoDetonateEnum::Flares | Aim::Projectile::AutoDetonateEnum::PreventSelfDamage);
		Set(Aim::Projectile::AutoAirblast, Aim::Projectile::AutoAirblastEnum::Enabled | Aim::Projectile::AutoAirblastEnum::Redirect);
		Set(Aim::Healing::AutoHeal, true);
		Set(Aim::Healing::AutoArrow, true);
		Set(Aim::Healing::AutoSandvich, true);
		Set(Aim::Healing::AutoVaccinator, true);
		Set(Vars::CritHack::AlwaysMeleeCrit, true);
		Set(Vars::Doubletap::Doubletap, true);
		Set(Vars::AntiAim::Enabled, true);
		Set(Vars::AntiAim::PitchReal, Vars::AntiAim::PitchRealEnum::Down);
		Set(Vars::AntiAim::YawReal, Vars::AntiAim::YawEnum::Backwards);
		Set(Vars::AntiAim::YawFake, Vars::AntiAim::YawEnum::Sideways);
		Set(Vars::AntiAim::RealYawBase, Vars::AntiAim::YawModeEnum::Target);
		Set(Vars::Misc::Movement::Bunnyhop, true);
		Set(Vars::Misc::Movement::AutoStrafe, Vars::Misc::Movement::AutoStrafeEnum::WASD);

		AddEnemyGroup(ESPEnum::Name | ESPEnum::Box | ESPEnum::HealthBar | ESPEnum::HealthText | ESPEnum::UberBar | ESPEnum::UberText
			| ESPEnum::ClassIcon | ESPEnum::WeaponText | ESPEnum::Buffs | ESPEnum::Debuffs | ESPEnum::Flags, 1);
	}

	inline void ApplyBot()
	{
		namespace Aim = Vars::Aimbot;

		Set(Aim::General::AimType, Aim::General::AimTypeEnum::Silent);
		Set(Aim::General::AimFOV, 180.f);
		Set(Aim::General::AutoShoot, true);
		Set(Aim::General::FOVCircle, false);
		Set(Aim::Hitscan::Modifiers, Aim::Hitscan::ModifiersEnum::WaitForHeadshot | Aim::Hitscan::ModifiersEnum::AutoScope | Aim::Hitscan::ModifiersEnum::AutoRev);
		Set(Aim::Healing::AutoHeal, true);
		Set(Aim::Healing::AutoVaccinator, true);
		Set(Vars::Misc::Movement::NoPush, true);
		Set(Vars::Misc::Movement::NavEngine::Enabled, true);
		Set(Vars::Misc::Movement::NavBot::Enabled, true);
		Set(Vars::Misc::Automation::AntiAFK, true);
		Set(Vars::Misc::Automation::ForceClass, 1);
		Set(Vars::Misc::Queueing::AutoCasualQueue, true);
		Set(Vars::Misc::Queueing::AutoCasualJoin, true);
	}

	inline void Apply(const std::string& sName)
	{
		if (sName == "closet")
			ApplyCloset();
		else if (sName == "rage")
			ApplyRage();
		else if (sName == "bot")
			ApplyBot();
		else
			return;

		F::Groups.UpdateValues();
	}
}
