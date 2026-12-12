#pragma once
#include "../../../SDK/SDK.h"
#include <atomic>
#include <memory>
#include <mutex>

Enum(Targets, Players = 1 << 0, Buildings = 1 << 1, Projectiles = 1 << 2, Ragdolls = 1 << 3, Objective = 1 << 4, NPCs = 1 << 5, Health = 1 << 6, Ammo = 1 << 7, Money = 1 << 8, Powerups = 1 << 9, Spellbook = 1 << 10, Bombs = 1 << 11, Gargoyle = 1 << 12, AngleOffset = 1 << 13, ViewmodelWeapon = 1 << 14, ViewmodelHands = 1 << 15, Weapons = 1 << 16, Wearables = 1 << 17, Overlay = ~(Ragdolls | AngleOffset | ViewmodelWeapon | ViewmodelHands | Weapons | Wearables), Occluded = ~(ViewmodelWeapon | ViewmodelHands))
Enum(Conditions, Enemy = 1 << 0, Team = 1 << 1, BLU = 1 << 2, RED = 1 << 3, Local = 1 << 4, Friends = 1 << 5, Party = 1 << 6, Priority = 1 << 7, Target = 1 << 8, Dormant = 1 << 9)
Enum(Player, Scout = 1 << 0, Soldier = 1 << 1, Pyro = 1 << 2, Demoman = 1 << 3, Heavy = 1 << 4, Engineer = 1 << 5, Medic = 1 << 6, Sniper = 1 << 7, Spy = 1 << 8, Invulnerable = 1 << 9, Crits = 1 << 10, Invisible = 1 << 11, Disguise = 1 << 12, Hurt = 1 << 13, NotInvis = 1 << 14, Classes = Scout | Soldier | Pyro | Demoman | Heavy | Engineer | Medic | Sniper | Spy, Conds = Invulnerable | Crits | Invisible | Disguise | Hurt | NotInvis)
Enum(Building, Sentry = 1 << 0, Dispenser = 1 << 1, Teleporter = 1 << 2, Hurt = 1 << 3, Classes = Sentry | Dispenser | Teleporter, Conds = Hurt)
Enum(Projectile, Rocket = 1 << 0, Sticky = 1 << 1, Pipe = 1 << 2, Arrow = 1 << 3, Heal = 1 << 4, Flare = 1 << 5, Fire = 1 << 6, Repair = 1 << 7, Cleaver = 1 << 8, Milk = 1 << 9, Jarate = 1 << 10, Gas = 1 << 11, Bauble = 1 << 12, Baseball = 1 << 13, Energy = 1 << 14, ShortCircuit = 1 << 15, MeteorShower = 1 << 16, Lightning = 1 << 17, Fireball = 1 << 18, Bomb = 1 << 19, Bats = 1 << 20, Pumpkin = 1 << 21, Monoculus = 1 << 22, Skeleton = 1 << 23, Misc = 1 << 24, Crit = 1 << 25, Minicrit = 1 << 26, Classes = Rocket | Sticky | Pipe | Arrow | Heal | Flare | Fire | Repair | Cleaver | Milk | Jarate | Gas | Bauble | Baseball | Energy | ShortCircuit | MeteorShower | Lightning | Fireball | Bomb | Bats | Pumpkin | Monoculus | Skeleton | Misc, Conds = Crit | Minicrit)
Enum(Overlay, Name = 1 << 0, NameBackground = 1 << 1, Box = 1 << 2, Distance = 1 << 3, Bones = 1 << 4, HealthBar = 1 << 5, HealthText = 1 << 6, UberBar = 1 << 7, UberText = 1 << 8, ClassIcon = 1 << 9, ClassText = 1 << 10, WeaponIcon = 1 << 11, WeaponText = 1 << 12, Priority = 1 << 13, Labels = 1 << 14, Buffs = 1 << 15, Debuffs = 1 << 16, Flags = 1 << 17, LagCompensation = 1 << 18, Ping = 1 << 19, KDR = 1 << 20, ThatsHowMafiaWorks = 1 << 21, Owner = 1 << 22, Level = 1 << 23, AmmoBars = 1 << 24, AmmoText = 1 << 25, IntelReturnTime = 1 << 26)
Enum(Records, Enabled = 1 << 0, Last = 1 << 1, First = 1 << 2, Always = 1 << 3)
Enum(Trajectory, Enabled = 1 << 0, IgnoreZ = 1 << 1, Predict = 1 << 2, Radius = 1 << 3, Trace = 1 << 4, Sphere = 1 << 5, Path = 1 << 6)
Enum(Sightlines, Enabled = 1 << 0, IgnoreZ = 1 << 1)

inline constexpr int MAX_GROUPS = sizeof(int) * 8;

struct Group_t
{
	std::string m_sName = "";

	Color_t m_tColor = {};
	bool m_bTagsOverrideColor = true;

	int m_iTargets = 0b0;
	int m_iConditions = 0b0;
	std::vector<int> m_vRoles = {};
	int m_iPlayers = 0b0;
	int m_iBuildings = 0b0;
	int m_iProjectiles = 0b0;

	Overlay_t m_tOverlay = {};

	ModelStyle_t m_tModelStyle = {};

	Glow_t m_tGlow = {};

	bool m_bOffscreenArrows = false;
	int m_iOffscreenArrowsOffset = 100;
	float m_flOffscreenArrowsMaxDistance = 1000.f;

	bool m_bPickupTimer = false;

	int m_iRecords = 0b0;
	ModelStyle_t m_tRecordsStyle = { {}, {} };
	Glow_t m_tRecordsGlow = {};

	int m_iTrajectory = 0b0;

	int m_iSightlines = 0b10;
};

class CGroups
{
	public:
	struct RuntimeGroups_t
	{
		using GroupMap_t = std::unordered_map<CBaseEntity*, const Group_t*>;
		std::vector<Group_t> m_vGroups = {};
		GroupMap_t m_mEntities = {};
		GroupMap_t m_mModels = {};
		unsigned int m_iActiveGroups = 0;
		mutable std::mutex m_tModelOnScreenMutex;
		mutable std::unordered_map<CBaseEntity*, bool> m_mModelOnScreen = {};
	};
	using GroupRef_t = std::shared_ptr<const Group_t>;
	using GroupMapRef_t = std::shared_ptr<const RuntimeGroups_t::GroupMap_t>;

private:
	std::recursive_mutex m_tEditableMutex;
	std::vector<std::string> m_vGroupNames;
	std::atomic<std::shared_ptr<const RuntimeGroups_t>> m_spRuntime{ std::make_shared<RuntimeGroups_t>() };
	bool GroupsActive(const RuntimeGroups_t& tGroups) const;

public:
	std::unique_lock<std::recursive_mutex> LockEditable()
	{
		return std::unique_lock<std::recursive_mutex>(m_tEditableMutex);
	}
	std::shared_ptr<const RuntimeGroups_t> GetSnapshot() const
	{
		return m_spRuntime.load(std::memory_order_acquire);
	}
	void UpdateValues();

	void Store(CTFPlayer* pLocal);

	GroupRef_t GetGroup(CBaseEntity* pEntity, bool bModels = true);
	GroupMapRef_t GetGroup(bool bModels = true);

	bool IsModelOnScreen(CBaseEntity* pEntity);
	GroupRef_t GetGroup(int iType, CBaseEntity* pEntity);
	bool GetGroup(int iType);

	Color_t GetColor(CBaseEntity* pEntity, const Group_t* pGroup);
	bool GroupsActive();

	void Move(int i1, int i2);

	std::vector<Group_t> m_vGroups = {}; // loop through this in reverse so back groups have higher priority
};

ADD_FEATURE(CGroups, Groups);
