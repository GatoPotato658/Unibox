#include "Entities.h"

#include "../../SDK.h"
#include "../../../Utils/Hash/FNV1A.h"
#include "../../../Features/Players/PlayerUtils.h"
#include "../../../Features/Backtrack/Backtrack.h"
#include "../../../Features/Resolver/Resolver.h"
#include "../../../Features/Misc/AutoVote/AutoVote.h"
#include "../../../Features/Configs/Configs.h"
#include "../../../Features/Aimbot/AimbotProjectile/ProjProfiler.h"

static std::array<DormantData, MAX_EDICTS> s_aDormancy = {};
static std::array<bool, MAX_EDICTS> s_aDormancyValid = {};

struct PrecipitationLook_t
{
	float m_flSpeed;
	float m_flWidth;
	float m_flLength;
};

struct PrecipitationConVars_t
{
	ConVar* m_pWindSpeed = nullptr;
	ConVar* m_pWindDirection = nullptr;
	ConVar* m_pRainSpeed = nullptr;
	ConVar* m_pRainWidth = nullptr;
	ConVar* m_pRainLength = nullptr;
	float m_flWindSpeed = 0.f;
	float m_flWindDirection = 0.f;
	float m_flRainSpeed = 0.f;
	float m_flRainWidth = 0.f;
	float m_flRainLength = 0.f;
	bool m_bSaved = false;
};

static PrecipitationConVars_t s_tPrecipitationConVars = {};

static PrecipitationLook_t GetPrecipitationLook(int iType)
{
	if (iType == 1 || iType == 3)
		return { 80.f, 0.7f, 0.1f };
	return { 600.f, 0.5f, 0.1f };
}

static byte GetPrecipitationAlpha(int iType, int iIntensity)
{
	const float flCeiling = std::clamp(255.f * GetPrecipitationLook(iType).m_flSpeed / 600.f, 0.f, 255.f);
	return static_cast<byte>(std::clamp(iIntensity, 0, 100) * flCeiling / 100.f);
}

static void ApplyPrecipitationConVars(int iType)
{
	auto& t = s_tPrecipitationConVars;
	if (!t.m_pWindSpeed)
	{
		t.m_pWindSpeed = H::ConVars.FindVar("cl_windspeed");
		t.m_pWindDirection = H::ConVars.FindVar("cl_winddir");
		t.m_pRainSpeed = H::ConVars.FindVar("r_rainspeed");
		t.m_pRainWidth = H::ConVars.FindVar("r_rainwidth");
		t.m_pRainLength = H::ConVars.FindVar("r_rainlength");
	}

	if (!t.m_bSaved && t.m_pWindSpeed && t.m_pWindDirection && t.m_pRainSpeed && t.m_pRainWidth && t.m_pRainLength)
	{
		t.m_flWindSpeed = t.m_pWindSpeed->GetFloat();
		t.m_flWindDirection = t.m_pWindDirection->GetFloat();
		t.m_flRainSpeed = t.m_pRainSpeed->GetFloat();
		t.m_flRainWidth = t.m_pRainWidth->GetFloat();
		t.m_flRainLength = t.m_pRainLength->GetFloat();
		t.m_bSaved = true;
	}

	const PrecipitationLook_t tLook = GetPrecipitationLook(iType);
	if (t.m_pWindSpeed)
		t.m_pWindSpeed->SetValue(float(Vars::Visuals::World::PrecipitationWindSpeed.Value));
	if (t.m_pWindDirection)
		t.m_pWindDirection->SetValue(float(Vars::Visuals::World::PrecipitationWindDirection.Value));
	if (t.m_pRainSpeed)
		t.m_pRainSpeed->SetValue(tLook.m_flSpeed);
	if (t.m_pRainWidth)
		t.m_pRainWidth->SetValue(tLook.m_flWidth);
	if (t.m_pRainLength)
		t.m_pRainLength->SetValue(tLook.m_flLength);
}

static void RestorePrecipitationConVars()
{
	auto& t = s_tPrecipitationConVars;
	if (!t.m_bSaved)
		return;

	t.m_pWindSpeed->SetValue(t.m_flWindSpeed);
	t.m_pWindDirection->SetValue(t.m_flWindDirection);
	t.m_pRainSpeed->SetValue(t.m_flRainSpeed);
	t.m_pRainWidth->SetValue(t.m_flRainWidth);
	t.m_pRainLength->SetValue(t.m_flRainLength);
	t.m_bSaved = false;
}

bool CEntities::UpdatePlayerDetails(int n, CTFPlayer* pPlayer, int iLag)
{
	bool bDormant = ManageDormancy(n, pPlayer, ETFClassID::CTFPlayer);
	float flSimTime = pPlayer->m_flSimulationTime();

	if (float flOldSimTime = m_aSimTimes[n], flSimTime = m_aSimTimes[n] = pPlayer->m_flSimulationTime(); m_aDeltaTimes[n] = flSimTime > flOldSimTime)
	{
		m_aDeltaTimes[n] = m_aLagTimes[n] = TICKS_TO_TIME(std::clamp(TIME_TO_TICKS(flSimTime - flOldSimTime) - iLag, 1, 24));
		m_aSetTicks[n] = I::GlobalVars->tickcount;
		if (!bDormant)
		{
			m_aOrigins[n].emplace_front(pPlayer->m_vecOrigin() + Vec3(0, 0, pPlayer->GetSize().z), flSimTime);
			if (m_aOrigins[n].size() > (size_t)Vars::Aimbot::Projectile::VelocityAverageCount.Value)
				m_aOrigins[n].pop_back();

			m_aOldAngles[n] = m_aEyeAngles[n], m_aEyeAngles[n] = pPlayer->GetEyeAngles();
		}
	}
	if (!bDormant && pPlayer->IsAlive() && !pPlayer->IsAGhost())
		m_aChokes[n] = std::max(0, I::GlobalVars->tickcount - m_aSetTicks[n]);
	else
	{
		m_aOrigins[n].clear();
		m_aAvgVelocities[n] = {};
		if (bDormant && n >= 0 && n < MAX_EDICTS && s_aDormancyValid[n])
			m_aChokes[n] = std::max(0, TIME_TO_TICKS(I::GlobalVars->curtime - s_aDormancy[n].m_flLastUpdate));
		else
			m_aChokes[n] = 0;
	}
	return !bDormant;
}

void CEntities::UpdatePartyAndLobbyInfo(int nLocalIndex)
{
	static Timer tUpdateTimer{};
	if (!tUpdateTimer.Run(1.0f))
		return;

	auto pResource = GetResource();
	if (!pResource)
	{
		tUpdateTimer -= 1.0f;
		return;
	}

	static std::unordered_map<uint32_t, uint64_t> mParties;
	static std::unordered_map<uint32_t, bool> mF2P;
	static std::unordered_map<uint32_t, int> mLevels;
	static std::map<uint64_t, std::vector<uint32_t>> mPartiesGrouped;
	mParties.clear();
	mF2P.clear();
	mLevels.clear();
	mPartiesGrouped.clear();

	for (int i = 0; i < PriorityTypeEnum::Count; i++)
	{
		m_aIPriorities[i].clear();
		m_aUPriorities[i].clear();
	}
	m_mIFriends.clear();
	m_mUFriends.clear();
	m_mIParty.clear();
	m_mUParty.clear();
	m_mIF2P.clear();
	m_mUF2P.clear();
	m_mILevels.clear();
	m_mULevels.clear();

	if (I::TFGCClientSystem)
	{
		if (auto pLobby = I::TFGCClientSystem->GetLobby())
		{
			auto pGameRules = I::TFGameRules();
			auto pMatchDesc = pGameRules ? pGameRules->GetMatchGroupDescription() : nullptr;

			int iMembers = pLobby->GetNumMembers();
			for (int i = 0; i < iMembers; i++)
			{
				CSteamID tSteamID;
				if (pLobby->GetMember(&tSteamID, i))
				{
					uint32_t uMemberAccountID = tSteamID.GetAccountID();
					ConstTFLobbyPlayer pDetails;
					if (pLobby->GetMemberDetails(&pDetails, i))
					{
						auto pProto = pDetails.Proto();
						mF2P[uMemberAccountID] = pProto->chat_suspension;
						mParties[uMemberAccountID] = pProto->original_party_id;
						if (pMatchDesc && pMatchDesc->m_pProgressionDesc)
							mLevels[uMemberAccountID] = std::max((int)pProto->rank, pMatchDesc->GetLevelForSteamID(&tSteamID));
						else
							mLevels[uMemberAccountID] = pProto->rank;
					}
				}
			}
		}

		if (auto pParty = I::TFGCClientSystem->GetParty())
		{
			int iMembers = pParty->GetNumMembers();
			for (int i = 0; i < iMembers; i++)
			{
				CSteamID tSteamID;
				if (pParty->GetMember(&tSteamID, i))
					mParties[tSteamID.GetAccountID()] = 1;
			}
		}
	}

	for (auto& [uAccountID, uPartyID] : mParties)
	{
		if (uPartyID)
			mPartiesGrouped[uPartyID].push_back(uAccountID);
	}
	mParties.clear();
	uint64_t uPartyCount = 0;
	for (auto& [uPartyID, vAccountIds] : mPartiesGrouped)
	{
		if (vAccountIds.size() <= 1) continue;

		int iPartyIndex = (uPartyID == 1) ? 1 : (++uPartyCount + 1);
		for (auto uAccountID : vAccountIds)
			mParties[uAccountID] = iPartyIndex;
	}
	const int iPartyCount = static_cast<int>(uPartyCount);

	int nMaxClients = I::EngineClient->GetMaxClients();
	uint32_t uAccountID = m_uAccountID;
	for (int n = 1; n <= nMaxClients; n++)
	{
		if (!pResource->m_bValid(n)) continue;

		uint32_t uPlayerAccountID = pResource->m_iAccountID(n);
		bool bLocal = (n == nLocalIndex);
		if (bLocal) uAccountID = uPlayerAccountID;

		const int iPriority = bLocal ? 0 : F::PlayerUtils.GetPriority(uPlayerAccountID, false);

		m_aIPriorities[PriorityTypeEnum::Relationship][n] = m_aUPriorities[PriorityTypeEnum::Relationship][uPlayerAccountID] = iPriority;
		m_aIPriorities[PriorityTypeEnum::Follow][n] = m_aUPriorities[PriorityTypeEnum::Follow][uPlayerAccountID] = !bLocal ? F::PlayerUtils.GetFollowPriority(uPlayerAccountID, false) : 0;
		m_aIPriorities[PriorityTypeEnum::Vote][n] = m_aUPriorities[PriorityTypeEnum::Vote][uPlayerAccountID] = !bLocal ? F::PlayerUtils.GetVotePriority(uPlayerAccountID, false) : -1;

		m_mIFriends[n] = m_mUFriends[uPlayerAccountID] = I::SteamFriends
			&& !pResource->IsFakePlayer(n)
			&& I::SteamFriends->HasFriend({ uPlayerAccountID, 1, k_EUniversePublic, k_EAccountTypeIndividual }, k_EFriendFlagImmediate);
		const auto itParty = mParties.find(uPlayerAccountID);
		m_mIParty[n] = m_mUParty[uPlayerAccountID] = itParty != mParties.end() ? itParty->second : 0;
		const auto itF2P = mF2P.find(uPlayerAccountID);
		m_mIF2P[n] = m_mUF2P[uPlayerAccountID] = itF2P != mF2P.end() ? itF2P->second : false;
		const auto itLevel = mLevels.find(uPlayerAccountID);
		m_mILevels[n] = m_mULevels[uPlayerAccountID] = itLevel != mLevels.end() ? itLevel->second : -2;
	}

	m_uAccountID = uAccountID;
	m_iPartyCount = iPartyCount;
}

void CEntities::UpdatePlayerAnimations(int nLocalIndex)
{
	PROJ_ZONE(EntityAnimationReplay);
	F::Resolver.FrameStageNotify();

	const auto& vPlayers = m_aGroups[EntityEnum::PlayerAll];
	if (vPlayers.empty()) return;

	bool bDisableinterpolation = Vars::Visuals::Removals::Interpolation.Value;
	if (!bDisableinterpolation && !Vars::Resolver::Enabled.Value)
		return;

	bool bPlayingDemo = I::EngineClient->IsPlayingDemo();

	for (auto pEntity : vPlayers)
	{
		auto pPlayer = pEntity->As<CTFPlayer>();
		if (!pPlayer->IsAlive()) continue;
		if (pPlayer->entindex() == nLocalIndex && !bPlayingDemo) // local player managed in CreateMove
			continue;

		int iDeltaTicks = TIME_TO_TICKS(GetDeltaTime(pPlayer->entindex()));
		float flYaw = 0.f, flPitch = 0.f;
		bool bResolved = iDeltaTicks > 0
			? F::Resolver.GetAngles(pPlayer, &flYaw, &flPitch)
			: F::Resolver.GetAngles(pPlayer);
		if (iDeltaTicks <= 0) continue;
		if (!bDisableinterpolation && !bResolved)
			continue;

		float flOldFrameTime = I::GlobalVars->frametime;
		float flOldCurTime = I::GlobalVars->curtime;
		const float flSimTime = pPlayer->m_flSimulationTime();
		I::GlobalVars->frametime = I::Prediction->m_bEnginePaused ? 0.f : TICK_INTERVAL;

		G::UpdatingAnims = true;
		for (int i = 0; i < iDeltaTicks; i++)
		{
			I::GlobalVars->curtime = flSimTime - TICKS_TO_TIME(iDeltaTicks - 1 - i);
			if (bResolved)
			{
				float flOriginalYaw = pPlayer->m_angEyeAnglesY();
				float flOriginalPitch = pPlayer->m_angEyeAnglesX();

				if (i + 1 == iDeltaTicks)
					pPlayer->m_angEyeAnglesY() = flYaw;
				pPlayer->m_angEyeAnglesX() = flPitch;
					{
						PROJ_ZONE(EntityAnimationReplayTick);
						pPlayer->UpdateClientSideAnimation();
					}
				pPlayer->m_angEyeAnglesY() = flOriginalYaw, pPlayer->m_angEyeAnglesX() = flOriginalPitch;
			}
			else
				{
					PROJ_ZONE(EntityAnimationReplayTick);
					pPlayer->UpdateClientSideAnimation();
				}
		}
		G::UpdatingAnims = false;
		I::GlobalVars->curtime = flOldCurTime;
		I::GlobalVars->frametime = flOldFrameTime;
	}
}

void CEntities::Store()
{
	int nLocalIndex = I::EngineClient->GetLocalPlayer();
	auto pLocalEntity = I::ClientEntityList->GetClientEntity(nLocalIndex);
	if (!pLocalEntity)
		return;

	m_pLocal = pLocalEntity->As<CTFPlayer>();
	if (!m_pLocal)
		return;

	auto pLocalWeapon = m_pLocal->m_hActiveWeapon().Get();
	m_pLocalWeapon = pLocalWeapon ? pLocalWeapon->As<CTFWeaponBase>() : nullptr;

	int iLocalTeam = m_pLocal->m_iTeamNum();

	int iLag;
	{
		static int iStaticTickcout = I::GlobalVars->tickcount;
		iLag = I::GlobalVars->tickcount - iStaticTickcout - 1;
		iStaticTickcout = I::GlobalVars->tickcount;
	}

	int nMaxClients = I::EngineClient->GetMaxClients();
	int nHighestEntity = I::ClientEntityList->GetHighestEntityIndex();

	auto fCacheModel = [&](int nIndex, CBaseEntity* pEnt)
	{
		const model_t* pModel = pEnt->GetModel();
		if (m_aModelPtrs[nIndex] != pModel)
		{
			m_aModelPtrs[nIndex] = pModel;
			m_aModels[nIndex] = pModel ? FNV1A::Hash32(I::ModelInfoClient->GetModelName(pModel)) : 0;
		}
	};

	const int nPlayerMax = std::min(nMaxClients, nHighestEntity);
	for (int n = nMaxClients + 1; n <= nHighestEntity; n++)
	{
		auto pEntityHandle = I::ClientEntityList->GetClientEntity(n);
		if (!pEntityHandle)
			continue;

		auto pEntity = pEntityHandle->As<CBaseEntity>();
		if (!pEntity)
			continue;

		auto nClassID = pEntity->GetClassID();
		switch (nClassID)
		{
		case ETFClassID::CTFObjectiveResource:
			m_pObjectiveResource = pEntity->As<CBaseTeamObjectiveResource>();
			break;
		case ETFClassID::CCaptureFlag:
		case ETFClassID::CCaptureZone:
		case ETFClassID::CPasstimeBall:
		case ETFClassID::CTFPasstimeLogic:
		case ETFClassID::CFuncPasstimeGoal:
		case ETFClassID::CObjectCartDispenser:
		case ETFClassID::CFuncTrackTrain:
			m_aGroups[EntityEnum::WorldObjective].push_back(pEntity);
			break;
		}

		if (!ManageDormancy(n, pEntity, nClassID))
		{
			switch (nClassID)
			{
			case ETFClassID::CTFPlayerResource:
				m_pPlayerResource = pEntity->As<CTFPlayerResource>();
				break;
			case ETFClassID::CObjectSentrygun:
			case ETFClassID::CObjectDispenser:
			case ETFClassID::CObjectTeleporter:
				fCacheModel(n, pEntity);
				m_aGroups[EntityEnum::BuildingAll].push_back(pEntity);
				m_aGroups[pEntity->m_iTeamNum() != iLocalTeam ? EntityEnum::BuildingEnemy : EntityEnum::BuildingTeam].push_back(pEntity);
				break;
			case ETFClassID::CBaseProjectile:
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
			case ETFClassID::CTFBaseRocket:
			case ETFClassID::CTFFlameRocket:
			case ETFClassID::CTFProjectile_Arrow:
			case ETFClassID::CTFProjectile_GrapplingHook:
			case ETFClassID::CTFProjectile_HealingBolt:
			case ETFClassID::CTFProjectile_Rocket:
			case ETFClassID::CTFProjectile_BallOfFire:
			case ETFClassID::CTFProjectile_MechanicalArmOrb:
			case ETFClassID::CTFProjectile_SentryRocket:
			case ETFClassID::CTFProjectile_SpellFireball:
			case ETFClassID::CTFProjectile_SpellLightningOrb:
			case ETFClassID::CTFProjectile_SpellKartOrb:
			case ETFClassID::CTFProjectile_EnergyBall:
			case ETFClassID::CTFProjectile_Flare:
			case ETFClassID::CTFBaseProjectile:
			case ETFClassID::CTFProjectile_EnergyRing:
			{
				if ((nClassID == ETFClassID::CTFProjectile_Cleaver || nClassID == ETFClassID::CTFStunBall) &&
					pEntity->As<CTFGrenadePipebombProjectile>()->m_bTouched())
					break;

				if ((nClassID == ETFClassID::CTFProjectile_Arrow || nClassID == ETFClassID::CTFProjectile_GrapplingHook) &&
					!pEntity->m_MoveType())
					break;

				m_aGroups[EntityEnum::WorldProjectile].push_back(pEntity);

				if (nClassID == ETFClassID::CTFGrenadePipebombProjectile)
				{
					auto pPipebomb = pEntity->As<CTFGrenadePipebombProjectile>();
					if (pPipebomb->m_hThrower().GetEntryIndex() == nLocalIndex && pPipebomb->m_iType() == TF_GL_MODE_REMOTE_DETONATE)
						m_aGroups[EntityEnum::LocalStickies].push_back(pEntity);
				}
				else if (nClassID == ETFClassID::CTFProjectile_Flare && pEntity->m_hOwnerEntity().GetEntryIndex() == nLocalIndex)
				{
					auto pLauncherEntity = pEntity->As<CTFProjectile_Flare>()->m_hLauncher().Get();
					auto pLauncher = pLauncherEntity ? pLauncherEntity->As<CTFWeaponBase>() : nullptr;
					auto pFlareGun = pLauncher ? pLauncher->As<CTFFlareGun>() : nullptr;
					if (pFlareGun && pFlareGun->GetFlareGunType() == FLAREGUN_DETONATE)
						m_aGroups[EntityEnum::LocalFlares].push_back(pEntity);
				}
				break;
			}
			case ETFClassID::CTFBaseBoss:
			case ETFClassID::CTFTankBoss:
			case ETFClassID::CMerasmus:
			case ETFClassID::CEyeballBoss:
			case ETFClassID::CHeadlessHatman:
			case ETFClassID::CZombie:
				m_aGroups[EntityEnum::WorldNPC].push_back(pEntity);
				break;
			case ETFClassID::CTFGenericBomb:
			case ETFClassID::CTFPumpkinBomb:
				m_aGroups[EntityEnum::WorldBomb].push_back(pEntity);
				break;
			case ETFClassID::CBaseAnimating:
				fCacheModel(n, pEntity);
				if (IsHealth(m_aModels[n]))
					m_aGroups[EntityEnum::PickupHealth].push_back(pEntity);
				else if (IsAmmo(m_aModels[n]))
					m_aGroups[EntityEnum::PickupAmmo].push_back(pEntity);
				break;
			case ETFClassID::CTFAmmoPack:
				m_aGroups[EntityEnum::PickupAmmo].push_back(pEntity);
				break;
			case ETFClassID::CCurrencyPack:
				m_aGroups[EntityEnum::PickupMoney].push_back(pEntity);
				break;
			case ETFClassID::CLaserDot:
				if (pEntity->As<CSniperDot>()->m_hOwnerEntity().GetEntryIndex() == nLocalIndex)
					m_pLocalLaserDot = pEntity->As<CSniperDot>();
				break;
			case ETFClassID::CSniperDot:
				m_aGroups[EntityEnum::SniperDots].push_back(pEntity);
				break;
			}
		}
		else if (nClassID == ETFClassID::CObjectSentrygun ||
			nClassID == ETFClassID::CObjectDispenser)
		{
			m_aGroups[EntityEnum::BuildingAll].push_back(pEntity);
			m_aGroups[pEntity->m_iTeamNum() != iLocalTeam ? EntityEnum::BuildingEnemy : EntityEnum::BuildingTeam].push_back(pEntity);
		}
	}

	for (int n = 1; n <= nPlayerMax; n++)
	{
		auto pEntityHandle = I::ClientEntityList->GetClientEntity(n);
		if (!pEntityHandle)
			continue;

		auto pEntity = pEntityHandle->As<CBaseEntity>();
		if (!pEntity || pEntity->GetClassID() != ETFClassID::CTFPlayer)
			continue;

		auto pPlayer = pEntity->As<CTFPlayer>();

		m_aGroups[EntityEnum::PlayerAll].push_back(pPlayer);
		m_aGroups[pPlayer->m_iTeamNum() != iLocalTeam ? EntityEnum::PlayerEnemy : EntityEnum::PlayerTeam].push_back(pPlayer);

		if (n != nLocalIndex)
		{
			if (!UpdatePlayerDetails(n, pPlayer, iLag))
				continue;
		}
		fCacheModel(n, pEntity);
	}

	UpdatePartyAndLobbyInfo(nLocalIndex);
	UpdatePlayerAnimations(nLocalIndex);
}

void CEntities::Clear(bool bShutdown)
{
	m_pLocal = nullptr;
	m_pLocalWeapon = nullptr;
	m_pLocalLaserDot = nullptr;
	m_pPlayerResource = nullptr;
	m_pObjectiveResource = nullptr;
	if (bShutdown)
	{
		m_aGroups = {};
		m_aDeltaTimes = {};
		m_aLagTimes = {};
		m_aChokes = {};
		m_aSetTicks = {};
		m_aOldAngles = {};
		m_aEyeAngles = {};
		m_aLagCompensation = {};
		m_aAvgVelocities = {};
		m_aOrigins = {};
		m_aModels = {};
		m_aModelPtrs = {};
		s_aDormancyValid.fill(false);

		for (int i = 0; i < PriorityTypeEnum::Count; i++)
		{
			m_aIPriorities[i].clear();
			m_aUPriorities[i].clear();
		}
		m_mIFriends.clear();			m_mUFriends.clear();
		m_mIParty.clear();				m_mUParty.clear();
		m_mIF2P.clear();				m_mUF2P.clear();
		m_mILevels.clear();				m_mULevels.clear();
	}
	else
	{
		for (auto& vGroup : m_aGroups)
			vGroup.clear();
	}
}

void CEntities::ManualNetwork(const StartSoundParams_t& params)
{
	int n = params.soundsource;
	if (n <= 0 || n > MAX_EDICTS - 1 || !params.origin || n == I::EngineClient->GetLocalPlayer())
		return;

	auto pEntityHandle = I::ClientEntityList->GetClientEntity(n);
	if (!pEntityHandle)
		return;

	auto pEntity = pEntityHandle->As<CBaseEntity>();
	if (!pEntity || !pEntity->IsDormant())
		return;

	switch (pEntity->GetClassID())
	{
	case ETFClassID::CTFPlayer:
		auto pPlayer = pEntity->As<CTFPlayer>();
		if (!pPlayer)
			break;

		const float flLastUpdate = s_aDormancyValid[n] ? s_aDormancy[n].m_flLastUpdate : 0.f;
		float flTime = std::min(I::GlobalVars->curtime - flLastUpdate, 1.f);
		if (flTime <= 0.f)
			break;

		pPlayer->m_vecVelocity() = (params.origin - pEntity->m_vecOrigin()) / flTime;
		pEntity->SetAbsVelocity(pPlayer->m_vecVelocity()); SetAvgVelocity(pEntity->entindex(), pPlayer->m_vecVelocity());
	}
	pEntity->SetAbsOrigin(pEntity->m_vecOrigin() = params.origin);

	s_aDormancy[n] = { params.origin, I::GlobalVars->curtime };
	s_aDormancyValid[n] = true;
}

bool CEntities::ManageDormancy(int nIndex, CBaseEntity* pEntity, ETFClassID nClassID)
{
	bool bDormant = pEntity->IsDormant();

	float flDuration = 0.f;
	switch (nClassID)
	{
	case ETFClassID::CTFPlayer: flDuration = 1.f; break;
	case ETFClassID::CObjectSentrygun:
	case ETFClassID::CObjectDispenser:
	case ETFClassID::CObjectTeleporter: flDuration = 5.f; break;
	}
	if (!flDuration)
		return bDormant;

	if (nIndex < 0 || nIndex >= MAX_EDICTS)
		return bDormant;

	const bool bIsPlayer = nClassID == ETFClassID::CTFPlayer;
	if (bDormant)
	{
		if (bIsPlayer)
		{
			auto pPlayer = pEntity->As<CTFPlayer>();
			if (auto pResource = GetResource())
			{
				pPlayer->m_lifeState() = pResource->m_bAlive(nIndex) ? LIFE_ALIVE : LIFE_DEAD;
				pPlayer->m_iHealth() = pResource->m_iHealth(nIndex);
				if (pPlayer->IsAlive() && pPlayer->m_iObserverMode() != OBS_MODE_NONE)
					pPlayer->m_iObserverMode() = OBS_MODE_NONE;
			}
			if (s_aDormancyValid[nIndex] && !pPlayer->IsAlive())
			{
				s_aDormancyValid[nIndex] = false;
				return bDormant;
			}
		}
		if (s_aDormancyValid[nIndex] && s_aDormancy[nIndex].m_flLastUpdate + flDuration < I::GlobalVars->curtime)
			s_aDormancyValid[nIndex] = false;
	}
	else if (!bIsPlayer || pEntity->As<CTFPlayer>()->IsAlive())
	{
		s_aDormancy[nIndex] = { pEntity->m_vecOrigin(), I::GlobalVars->curtime };
		s_aDormancyValid[nIndex] = true;
	}
	return bDormant;
}

bool CEntities::IsHealth(uint32_t uHash)
{
	switch (uHash)
	{
	case FNV1A::Hash32Const("models/items/banana/plate_banana.mdl"):
	case FNV1A::Hash32Const("models/items/medkit_small.mdl"):
	case FNV1A::Hash32Const("models/items/medkit_medium.mdl"):
	case FNV1A::Hash32Const("models/items/medkit_large.mdl"):
	case FNV1A::Hash32Const("models/items/medkit_small_bday.mdl"):
	case FNV1A::Hash32Const("models/items/medkit_medium_bday.mdl"):
	case FNV1A::Hash32Const("models/items/medkit_large_bday.mdl"):
	case FNV1A::Hash32Const("models/items/plate.mdl"):
	case FNV1A::Hash32Const("models/items/plate_sandwich_xmas.mdl"):
	case FNV1A::Hash32Const("models/items/plate_robo_sandwich.mdl"):
	case FNV1A::Hash32Const("models/props_medieval/medieval_meat.mdl"):
	case FNV1A::Hash32Const("models/workshopweapons/c_models/c_chocolate/plate_chocolate.mdl"):
	case FNV1A::Hash32Const("models/workshopweapons/c_models/c_fishcake/plate_fishcake.mdl"):
	case FNV1A::Hash32Const("models/props_halloween/halloween_medkit_small.mdl"):
	case FNV1A::Hash32Const("models/props_halloween/halloween_medkit_medium.mdl"):
	case FNV1A::Hash32Const("models/props_halloween/halloween_medkit_large.mdl"):
	case FNV1A::Hash32Const("models/items/ld1/mushroom_large.mdl"):
	case FNV1A::Hash32Const("models/items/plate_steak.mdl"):
	case FNV1A::Hash32Const("models/props_brine/foodcan.mdl"):
		return true;
	}
	return false;
}

bool CEntities::IsAmmo(uint32_t uHash)
{
	switch (uHash)
	{
	case FNV1A::Hash32Const("models/items/ammopack_small.mdl"):
	case FNV1A::Hash32Const("models/items/ammopack_medium.mdl"):
	case FNV1A::Hash32Const("models/items/ammopack_large.mdl"):
	case FNV1A::Hash32Const("models/items/ammopack_large_bday.mdl"):
	case FNV1A::Hash32Const("models/items/ammopack_medium_bday.mdl"):
	case FNV1A::Hash32Const("models/items/ammopack_small_bday.mdl"):
		return true;
	}
	return false;
}

bool CEntities::IsPowerup(uint32_t uHash)
{
	switch (uHash)
	{
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_agility.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_crit.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_defense.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_haste.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_king.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_knockout.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_plague.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_precision.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_reflect.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_regen.mdl"):
	//case FNV1A::Hash32Const("models/pickups/pickup_powerup_resistance.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_strength.mdl"):
	//case FNV1A::Hash32Const("models/pickups/pickup_powerup_strength_arm.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_supernova.mdl"):
	//case FNV1A::Hash32Const("models/pickups/pickup_powerup_thorns.mdl"):
	//case FNV1A::Hash32Const("models/pickups/pickup_powerup_uber.mdl"):
	case FNV1A::Hash32Const("models/pickups/pickup_powerup_vampire.mdl"):
		return true;
	}
	return false;
}

bool CEntities::IsSpellbook(uint32_t uHash)
{
	switch (uHash)
	{
	case FNV1A::Hash32Const("models/props_halloween/hwn_spellbook_flying.mdl"):
	case FNV1A::Hash32Const("models/props_halloween/hwn_spellbook_upright.mdl"):
	case FNV1A::Hash32Const("models/props_halloween/hwn_spellbook_upright_major.mdl"):
	case FNV1A::Hash32Const("models/items/crystal_ball_pickup.mdl"):
	case FNV1A::Hash32Const("models/items/crystal_ball_pickup_major.mdl"):
	case FNV1A::Hash32Const("models/props_monster_mash/flask_vial_green.mdl"):
	case FNV1A::Hash32Const("models/props_monster_mash/flask_vial_purple.mdl"): // prop_dynamic in the map, probably won't work
		return true;
	}
	return false;
}

CTFPlayer* CEntities::GetLocal() { return m_pLocal; }
CTFWeaponBase* CEntities::GetWeapon() { return m_pLocalWeapon; }
CSniperDot* CEntities::GetLaserDot() { return m_pLocalLaserDot; }
CTFPlayerResource* CEntities::GetResource() { return m_pPlayerResource; }
CBaseTeamObjectiveResource* CEntities::GetObjectiveResource( ) { return m_pObjectiveResource; }

CClient_Precipitation* CEntities::GetPrecipitation(int iType, int iIntensity)
{
	if (!I::Client || !I::ClientEntityList || !GetLocal())
		return nullptr;

	const byte uAlpha = GetPrecipitationAlpha(iType, iIntensity);

	static ClientClass* pPrecipitationClass = nullptr;
	if (!pPrecipitationClass)
	{
		for (auto pClass = I::Client->GetAllClasses(); pClass; pClass = pClass->m_pNext)
		{
			if (pClass->m_ClassID == (int)ETFClassID::CPrecipitation)
			{
				pPrecipitationClass = pClass;
				break;
			}
		}
	}

	if (m_hPrecipitation.IsValid() && m_iPrecipitationType == iType)
	{
		IClientNetworkable* pNetworkable = I::ClientEntityList->GetClientNetworkableFromHandle(m_hPrecipitation);
		IClientUnknown* pUnknown = pNetworkable ? pNetworkable->GetIClientUnknown() : nullptr;
		CClient_Precipitation* pPrecipitation = pUnknown ? static_cast<CClient_Precipitation*>(pUnknown->GetBaseEntity()) : nullptr;

		if (pPrecipitation)
		{
			if (m_uPrecipitationAlpha != uAlpha)
			{
				pNetworkable->PreDataUpdate(DATA_UPDATE_DATATABLE_CHANGED);
				pPrecipitation->m_clrRender().a = uAlpha;
				pNetworkable->PostDataUpdate(DATA_UPDATE_DATATABLE_CHANGED);
				m_uPrecipitationAlpha = uAlpha;
			}
			ApplyPrecipitationConVars(iType);
			return pPrecipitation;
		}
	}

	RemovePrecipitation();

	if (!pPrecipitationClass || !pPrecipitationClass->m_pCreateFn)
		return nullptr;
	if (I::ClientEntityList->GetClientNetworkable(MAX_EDICTS - 1) || I::ClientEntityList->GetClientEntity(MAX_EDICTS - 1))
		return nullptr;

	IClientNetworkable* pNetworkable = pPrecipitationClass->m_pCreateFn(MAX_EDICTS - 1, 0);
	if (!pNetworkable)
		return nullptr;

	IClientUnknown* pUnknown = pNetworkable->GetIClientUnknown();
	CClient_Precipitation* pPrecipitation = pUnknown ? static_cast<CClient_Precipitation*>(pUnknown->GetBaseEntity()) : nullptr;
	if (!pPrecipitation)
	{
		pNetworkable->Release();
		return nullptr;
	}

	m_hPrecipitation = pUnknown->GetRefEHandle();
	if (!m_hPrecipitation.IsValid())
	{
		pNetworkable->Release();
		return nullptr;
	}

	pNetworkable->PreDataUpdate(DATA_UPDATE_CREATED);

	pPrecipitation->m_vecOrigin() = {};
	pPrecipitation->SetAbsOrigin({});
	pPrecipitation->m_clrRender().a = uAlpha;
	pPrecipitation->m_nPrecipType() = iType;
	if (iType == PRECIPITATION_TYPE_ASH || iType == PRECIPITATION_TYPE_SNOWFALL)
	{
		if (auto pWorld = I::ClientEntityList->GetClientEntity(0))
		{
			auto pWorldBase = pWorld->As<CBaseEntity>();
			if (pWorldBase)
				pPrecipitation->m_nModelIndex() = pWorldBase->m_nModelIndex();
		}
	}
	pPrecipitation->m_nRenderMode() = kRenderEnvironmental;

	const Vec3 vBounds = Vec3(16384.f, 16384.f, 16384.f);
	pPrecipitation->m_Collision()->SetCollisionBounds(-vBounds, vBounds);

	pNetworkable->PostDataUpdate(DATA_UPDATE_CREATED);
	pNetworkable->NotifyShouldTransmit(SHOULDTRANSMIT_START);
	m_iPrecipitationType = iType;
	m_uPrecipitationAlpha = uAlpha;
	ApplyPrecipitationConVars(iType);
	return pPrecipitation;
}

void CEntities::RemovePrecipitation(bool bRelease)
{
	IClientNetworkable* pNetworkable = bRelease && I::ClientEntityList
		? I::ClientEntityList->GetClientNetworkableFromHandle(m_hPrecipitation)
		: nullptr;

	m_hPrecipitation.Term();
	m_iPrecipitationType = -1;
	m_uPrecipitationAlpha = 0;
	RestorePrecipitationConVars();

	if (pNetworkable)
	{
		pNetworkable->NotifyShouldTransmit(SHOULDTRANSMIT_END);
		pNetworkable->Release();
	}
}

const std::vector<CBaseEntity*>& CEntities::GetGroup(uint8_t iGroup) { return m_aGroups[iGroup]; }

float CEntities::GetDeltaTime(uint16_t iIndex) { return iIndex < MAX_PLAYERS ? m_aDeltaTimes[iIndex] : TICK_INTERVAL; }
float CEntities::GetLagTime(uint16_t iIndex) { return iIndex < MAX_PLAYERS ? m_aLagTimes[iIndex] : TICK_INTERVAL; }
int CEntities::GetChoke(uint16_t iIndex) { return iIndex < MAX_PLAYERS ? m_aChokes[iIndex] : 0; }
Vec3 CEntities::GetEyeAngles(uint16_t iIndex) { return iIndex < MAX_PLAYERS ? m_aEyeAngles[iIndex] : Vec3(); }
Vec3 CEntities::GetDeltaAngles(uint16_t iIndex)
{
	if (iIndex >= MAX_PLAYERS)
		return {};

	const float flLagTime = GetLagTime(iIndex);
	return flLagTime > 0.f ? m_aEyeAngles[iIndex].DeltaAngle(m_aOldAngles[iIndex]) / flLagTime * (F::Backtrack.GetReal() + TICKS_TO_TIME(F::Backtrack.GetAnticipatedChoke())) : Vec3();
}
bool CEntities::GetLagCompensation(uint16_t iIndex) { return iIndex < MAX_PLAYERS ? m_aLagCompensation[iIndex] : false; }
void CEntities::SetLagCompensation(uint16_t iIndex, bool bLagComp) { if (iIndex < MAX_PLAYERS) m_aLagCompensation[iIndex] = bLagComp; }
Vec3* CEntities::GetAvgVelocity(uint16_t iIndex) { return iIndex < MAX_PLAYERS && iIndex != I::EngineClient->GetLocalPlayer() ? &m_aAvgVelocities[iIndex] : nullptr; }
void CEntities::SetAvgVelocity(uint16_t iIndex, Vec3 vAvgVelocity) { if (iIndex < MAX_PLAYERS) m_aAvgVelocities[iIndex] = vAvgVelocity; }
std::deque<VelFixRecord>* CEntities::GetOrigins(uint16_t iIndex) { return iIndex < MAX_PLAYERS ? &m_aOrigins[iIndex] : nullptr; }
uint32_t CEntities::GetModel(unsigned short iIndex) { return iIndex < MAX_EDICTS ? m_aModels[iIndex] : 0; }
DormantData* CEntities::GetDormancy(unsigned short iIndex) { return iIndex < MAX_EDICTS && s_aDormancyValid[iIndex] ? &s_aDormancy[iIndex] : nullptr; }

int CEntities::GetPriority(int iIndex, PriorityTypeEnum::PriorityTypeEnum eType)
{
	const int iType = int(eType);
	if (iType < 0 || iType >= PriorityTypeEnum::Count)
		return 0;
	const auto it = m_aIPriorities[iType].find(iIndex);
	return it != m_aIPriorities[iType].end() ? it->second : 0;
}
int CEntities::GetPriority(uint32_t uAccountID, PriorityTypeEnum::PriorityTypeEnum eType)
{
	const int iType = int(eType);
	if (iType < 0 || iType >= PriorityTypeEnum::Count)
		return 0;
	const auto it = m_aUPriorities[iType].find(uAccountID);
	return it != m_aUPriorities[iType].end() ? it->second : 0;
}
bool CEntities::IsFriend(int iIndex)
{
	const auto it = m_mIFriends.find(iIndex);
	return it != m_mIFriends.end() && it->second;
}
bool CEntities::IsFriend(uint32_t uAccountID)
{
	const auto it = m_mUFriends.find(uAccountID);
	return it != m_mUFriends.end() && it->second;
}
bool CEntities::InParty(int iIndex)
{
	if (iIndex == I::EngineClient->GetLocalPlayer())
		return false;
	const auto it = m_mIParty.find(iIndex);
	return it != m_mIParty.end() && it->second == 1;
}
bool CEntities::InParty(uint32_t uAccountID)
{
	if (uAccountID == m_uAccountID)
		return false;
	const auto it = m_mUParty.find(uAccountID);
	return it != m_mUParty.end() && it->second == 1;
}
bool CEntities::IsF2P(int iIndex)
{
	const auto it = m_mIF2P.find(iIndex);
	return it != m_mIF2P.end() && it->second;
}
bool CEntities::IsF2P(uint32_t uAccountID)
{
	const auto it = m_mUF2P.find(uAccountID);
	return it != m_mUF2P.end() && it->second;
}
int CEntities::GetLevel(int iIndex)
{
	const auto it = m_mILevels.find(iIndex);
	return it != m_mILevels.end() ? it->second : -2;
}
int CEntities::GetLevel(uint32_t uAccountID)
{
	const auto it = m_mULevels.find(uAccountID);
	return it != m_mULevels.end() ? it->second : -2;
}
int CEntities::GetParty(int iIndex)
{
	const auto it = m_mIParty.find(iIndex);
	return it != m_mIParty.end() ? it->second : 0;
}
int CEntities::GetParty(uint32_t uAccountID)
{
	const auto it = m_mUParty.find(uAccountID);
	return it != m_mUParty.end() ? it->second : 0;
}
int CEntities::GetPartyCount() { return m_iPartyCount; }
uint32_t CEntities::GetLocalAccountID() { return m_uAccountID; }
