#include "Resolver.h"

#include "../Backtrack/Backtrack.h"
#include "../Players/PlayerUtils.h"
#include "../Ticks/Ticks.h"
#include "../Output/Output.h"

static constexpr const char* s_aYawNames[] = { "natural", "eye left", "eye right", "eye back", "facing you", "facing away", "your left", "your right" };
static constexpr const char* s_aPitchNames[] = { "flipped", "matching", "level" };

static CTFPlayer* GetPlayerForUserID(int iUserID)
{
	int iEntIndex = I::EngineClient->GetPlayerForUserID(iUserID);
	if (iEntIndex <= 0)
		return nullptr;

	auto pEntity = I::ClientEntityList->GetClientEntity(iEntIndex);
	return pEntity ? pEntity->As<CTFPlayer>() : nullptr;
}

ResolverEntry_t* CResolver::GetEntry(int iEntIndex, int iUserID)
{
	if (iEntIndex <= 0 || iEntIndex >= kMaxPlayers)
		return nullptr;

	auto& tEntry = m_aEntries[iEntIndex];
	if (tEntry.m_iUserID != iUserID)
	{
		tEntry = {};
		tEntry.m_iUserID = iUserID;
	}
	return &tEntry;
}

ResolverEntry_t* CResolver::FindEntryByUserID(int iUserID)
{
	return GetEntry(I::EngineClient->GetPlayerForUserID(iUserID), iUserID);
}

void CResolver::Reset()
{
	m_aEntries = {};
	m_aSniperDots.fill(Vec3{});
	m_aHasSniperDot.fill(false);
	m_aPendingShots = {};
	m_iPendingHead = 0;
}

void CResolver::StoreSniperDots()
{
	m_aHasSniperDot.fill(false);
	for (auto& pEntity : H::Entities.GetGroup(EntityEnum::SniperDots))
	{
		if (auto pOwner = pEntity->m_hOwnerEntity().Get())
		{
			const int iEntIndex = pOwner->entindex();
			if (iEntIndex > 0 && iEntIndex < kMaxPlayers)
			{
				m_aSniperDots[iEntIndex] = pEntity->m_vecOrigin();
				m_aHasSniperDot[iEntIndex] = true;
			}
		}
	}
}

std::optional<float> CResolver::GetPitchForSniperDot(CTFPlayer* pEntity, int iEntIndex)
{
	if (iEntIndex <= 0 || iEntIndex >= kMaxPlayers || !m_aHasSniperDot[iEntIndex])
		return std::nullopt;

	const Vec3 vEyeOrigin = pEntity->m_vecOrigin() + pEntity->GetViewOffset();
	return Math::VectorAngles(m_aSniperDots[iEntIndex] - vEyeOrigin).x;
}

void CResolver::Decide(CTFPlayer* pPlayer, ResolverEntry_t& tEntry)
{
	auto pLocal = H::Entities.GetLocal();
	const float flViewerYaw = pLocal ? Math::CalcAngle(pPlayer->m_vecOrigin(), pLocal->m_vecOrigin()).y : tEntry.m_tModel.m_tLast.m_flEyeYaw;
	tEntry.m_tDecision = tEntry.m_tModel.Resolve(flViewerYaw, true, true);
}

void CResolver::Refresh(CTFPlayer* pPlayer, ResolverEntry_t& tEntry)
{
	if (!pPlayer)
		return;

	Decide(pPlayer, tEntry);
	F::Backtrack.ResolverUpdate(pPlayer);
}

void CResolver::ReportChanges(int iEntIndex, const ResolverEntry_t& tEntry, int iOldYaw, int iOldPitch)
{
	if (tEntry.m_tModel.m_iYawGuess != iOldYaw)
		F::Output.ReportResolver(iEntIndex, "Cycling", "yaw", s_aYawNames[tEntry.m_tModel.m_iYawGuess]);
	if (tEntry.m_tModel.m_iPitchGuess != iOldPitch)
		F::Output.ReportResolver(iEntIndex, "Cycling", "pitch", s_aPitchNames[tEntry.m_tModel.m_iPitchGuess]);
}

void CResolver::FrameStageNotify()
{
	if (!Vars::Resolver::Enabled.Value || !I::EngineClient->IsInGame() || I::EngineClient->IsPlayingDemo())
		return;

	auto pResource = H::Entities.GetResource();
	if (!pResource)
		return;

	StoreSniperDots();

	for (auto& pEntity : H::Entities.GetGroup(EntityEnum::PlayerAll))
	{
		auto pPlayer = pEntity->As<CTFPlayer>();
		const int iEntIndex = pPlayer->entindex();
		if (iEntIndex == I::EngineClient->GetLocalPlayer())
			continue;

		auto pEntry = GetEntry(iEntIndex, pResource->m_iUserID(iEntIndex));
		if (!pEntry)
			continue;

		if (pPlayer->IsDormant() || !pPlayer->IsAlive() || pPlayer->IsAGhost())
		{
			pEntry->m_tModel.ClearHistory();
			pEntry->m_tDecision = {};
			continue;
		}

		const auto flDotPitch = GetPitchForSniperDot(pPlayer, iEntIndex);
		pEntry->m_tModel.m_bSniperDot = flDotPitch.has_value();
		pEntry->m_tModel.m_flSniperDotPitch = flDotPitch.value_or(0.f);

		if (const float flDeltaTime = H::Entities.GetDeltaTime(iEntIndex))
		{
			ResolverCore::Observation_t tObservation = {};
			tObservation.m_flEyeYaw = pPlayer->m_angEyeAnglesY();
			tObservation.m_flEyePitch = pPlayer->m_angEyeAnglesX();
			tObservation.m_flSpeed = pPlayer->m_vecVelocity().Length();
			tObservation.m_iChokedTicks = std::max(TIME_TO_TICKS(flDeltaTime) - 1, 0);
			pEntry->m_tModel.Observe(tObservation);
		}

		Decide(pPlayer, *pEntry);
	}
}

CTFPlayer* CResolver::GetPlayerClosestToFOV()
{
	CTFPlayer* pClosest = nullptr;
	float flMinFOV = std::numeric_limits<float>::max();

	const Vec3 vLocalPos = F::Ticks.GetShootPos();
	const Vec3 vLocalAngles = I::EngineClient->GetViewAngles();

	for (auto& pEntity : H::Entities.GetGroup(EntityEnum::PlayerAll))
	{
		if (pEntity->entindex() == I::EngineClient->GetLocalPlayer() || pEntity->IsDormant())
			continue;

		const float flFOV = Math::CalcFov(vLocalAngles, Math::CalcAngle(vLocalPos, pEntity->GetCenter()));
		if (flFOV < flMinFOV)
		{
			pClosest = pEntity->As<CTFPlayer>();
			flMinFOV = flFOV;
		}
	}

	return pClosest;
}

bool CResolver::CycleReady(bool bEnabled, float& flLast)
{
	if (!bEnabled)
	{
		flLast = 0.f;
		return false;
	}
	if (SDK::PlatFloatTime() <= flLast + 0.5f)
		return false;

	flLast = static_cast<float>(SDK::PlatFloatTime());
	return true;
}

void CResolver::CreateMove()
{
	const float flCurTime = I::GlobalVars->curtime;
	for (auto& tShot : m_aPendingShots)
	{
		if (!tShot.m_bActive || tShot.m_flExpireTime > flCurTime)
			continue;

		tShot.m_bActive = false;
		if (tShot.m_bImpactOccluded || !Vars::Resolver::Enabled.Value || !Vars::Resolver::AutoResolve.Value)
			continue;

		if (tShot.m_iEntIndex <= 0 || tShot.m_iEntIndex >= kMaxPlayers)
			continue;

		auto& tEntry = m_aEntries[tShot.m_iEntIndex];
		if (tEntry.m_iUserID != tShot.m_iUserID)
			continue;

		const int iOldYaw = tEntry.m_tModel.m_iYawGuess;
		const int iOldPitch = tEntry.m_tModel.m_iPitchGuess;
		tEntry.m_tModel.Result(tShot.m_tDecision, false);
		Refresh(GetPlayerForUserID(tShot.m_iUserID), tEntry);
		ReportChanges(tShot.m_iEntIndex, tEntry, iOldYaw, iOldPitch);
	}

	if (!Vars::Resolver::Enabled.Value)
		return;

	auto pResource = H::Entities.GetResource();
	if (!pResource)
		return;

	const bool bCycleYaw = CycleReady(Vars::Resolver::CycleYaw.Value != 0.f, m_flLastYawCycle);
	const bool bCyclePitch = CycleReady(Vars::Resolver::CyclePitch.Value != 0.f, m_flLastPitchCycle);
	const bool bCycleView = CycleReady(Vars::Resolver::CycleView.Value, m_flLastViewCycle);
	if (!bCycleYaw && !bCyclePitch && !bCycleView)
		return;

	auto pTarget = GetPlayerClosestToFOV();
	if (!pTarget)
		return;

	const int iEntIndex = pTarget->entindex();
	auto pEntry = GetEntry(iEntIndex, pResource->m_iUserID(iEntIndex));
	if (!pEntry)
		return;
	auto& tModel = pEntry->m_tModel;

	if (bCycleYaw)
	{
		tModel.m_flManualYawOffset = Math::NormalizeAngle(tModel.m_flManualYawOffset + Vars::Resolver::CycleYaw.Value);
		tModel.m_bManualYaw = true;
		F::Output.ReportResolver(iEntIndex, "Cycling", "yaw", tModel.m_flManualYawOffset);
	}

	if (bCyclePitch)
	{
		if (m_aHasSniperDot[iEntIndex])
			F::Output.ReportResolver("Target pitch overridden by sniper dot");
		else
		{
			if (!ResolverCore::IsFakePitch(pTarget->m_angEyeAnglesX()))
				F::Output.ReportResolver("Target not using out of bounds pitch");

			tModel.m_flManualPitch = Math::ClampNormalizeAngle(tModel.m_flManualPitch + Vars::Resolver::CyclePitch.Value, 90.f);
			tModel.m_bManualPitch = true;
			tModel.m_bManualPitchInverse = false;
			F::Output.ReportResolver(iEntIndex, "Cycling", "pitch", tModel.m_flManualPitch);
		}
	}

	if (bCycleView)
	{
		tModel.m_bManualYawViewer = !tModel.m_bManualYawViewer;
		F::Output.ReportResolver(iEntIndex, "Cycling", "view", tModel.m_bManualYawViewer ? "view to local" : "static");
	}

	Refresh(pTarget, *pEntry);
}

void CResolver::HitscanRan(CTFPlayer* pLocal, CTFPlayer* pTarget, CTFWeaponBase* pWeapon, int nHitbox, const Vec3& vShootPos, const Vec3& vTargetPos)
{
	if (!Vars::Resolver::Enabled.Value || !Vars::Resolver::AutoResolve.Value
		|| Vars::Aimbot::General::AimType.Value == Vars::Aimbot::General::AimTypeEnum::Smooth
		|| Vars::Aimbot::General::AimType.Value == Vars::Aimbot::General::AimTypeEnum::SmoothVelocity
		|| Vars::Aimbot::General::AimType.Value == Vars::Aimbot::General::AimTypeEnum::LegitForBots
		|| pLocal->m_iTeamNum() == pTarget->m_iTeamNum())
		return;

	if (Vars::Resolver::AutoResolveCheatersOnly.Value && !F::PlayerUtils.HasTag(pTarget->entindex(), CHEATER_TAG))
		return;

	if (Vars::Resolver::AutoResolveHeadshotOnly.Value && (nHitbox != HITBOX_HEAD || !G::CanHeadshot))
		return;

	if (pWeapon->GetWeaponSpread())
	{
		const float flTimeSinceLastShot = I::GlobalVars->curtime - pWeapon->m_flLastFireTime();
		if (flTimeSinceLastShot <= (pWeapon->GetBulletsPerShot() > 1 ? 0.25f : 1.25f))
			return;
	}

	const int iEntIndex = pTarget->entindex();
	if (iEntIndex <= 0 || iEntIndex >= kMaxPlayers)
		return;

	const auto& tEntry = m_aEntries[iEntIndex];
	const auto& tDecision = tEntry.m_tDecision;
	if (!tDecision.m_bYawOpen && !tDecision.m_bPitchOpen)
		return;

	PendingShot_t& tShot = m_aPendingShots[m_iPendingHead];
	m_iPendingHead = (m_iPendingHead + 1) % kMaxPendingShots;

	tShot = PendingShot_t{};
	tShot.m_iUserID = tEntry.m_iUserID;
	tShot.m_iEntIndex = iEntIndex;
	tShot.m_flFireTime = I::GlobalVars->curtime;
	tShot.m_flExpireTime = I::GlobalVars->curtime + F::Backtrack.GetReal(MAX_FLOWS, false) * 1.5f + 0.1f;
	tShot.m_tDecision = tDecision;
	tShot.m_vShootPos = vShootPos;
	tShot.m_vTargetPos = vTargetPos;
	tShot.m_bActive = true;

	if (nHitbox == HITBOX_HEAD && G::CanHeadshot)
	{
		switch (pWeapon->GetWeaponID())
		{
		case TF_WEAPON_SNIPERRIFLE:
		case TF_WEAPON_SNIPERRIFLE_DECAP:
		case TF_WEAPON_SNIPERRIFLE_CLASSIC:
		case TF_WEAPON_REVOLVER:
			tShot.m_bHeadshotWeapon = true;
			break;
		}
	}
}

bool CResolver::HasPendingHitscan() const
{
	if (!Vars::Resolver::Enabled.Value)
		return false;

	for (const auto& tShot : m_aPendingShots)
	{
		if (tShot.m_bActive && !tShot.m_bImpactSeen && tShot.m_vTargetPos.LengthSqr() > 0.f)
			return true;
	}
	return false;
}

void CResolver::BulletImpact(const Vec3& vImpact)
{
	if (!Vars::Resolver::Enabled.Value)
		return;

	const float flCurTime = I::GlobalVars->curtime;

	PendingShot_t* pBestShot = nullptr;
	float flBestDelta = std::numeric_limits<float>::max();

	for (auto& tShot : m_aPendingShots)
	{
		if (!tShot.m_bActive || tShot.m_bImpactSeen || tShot.m_vTargetPos.LengthSqr() <= 0.f)
			continue;

		const float flDelta = fabsf(flCurTime - tShot.m_flFireTime);
		if (flDelta < flBestDelta)
		{
			flBestDelta = flDelta;
			pBestShot = &tShot;
		}
	}

	if (!pBestShot)
		return;

	const float flImpactDist = pBestShot->m_vShootPos.DistTo(vImpact);
	const float flTargetDist = pBestShot->m_vShootPos.DistTo(pBestShot->m_vTargetPos);
	pBestShot->m_bImpactSeen = true;
	if (flImpactDist + 18.f < flTargetDist)
		pBestShot->m_bImpactOccluded = true;
}

void CResolver::HintAttacker(int iEntIndex)
{
	if (!Vars::Resolver::AutoResolve.Value || iEntIndex <= 0 || iEntIndex >= kMaxPlayers
		|| iEntIndex == I::EngineClient->GetLocalPlayer())
		return;

	if (Vars::Resolver::AutoResolveCheatersOnly.Value && !F::PlayerUtils.HasTag(iEntIndex, CHEATER_TAG))
		return;

	auto pEntity = I::ClientEntityList->GetClientEntity(iEntIndex);
	auto& tEntry = m_aEntries[iEntIndex];
	const int iOldYaw = tEntry.m_tModel.m_iYawGuess;
	if (!pEntity || !tEntry.m_tModel.HintAttacker())
		return;

	Refresh(pEntity->As<CTFPlayer>(), tEntry);
	ReportChanges(iEntIndex, tEntry, iOldYaw, tEntry.m_tModel.m_iPitchGuess);
}

void CResolver::PlayerHurt(IGameEvent* pEvent)
{
	if (!pEvent || !Vars::Resolver::Enabled.Value)
		return;

	const int iLocal = I::EngineClient->GetLocalPlayer();
	const int iVictimUserID = pEvent->GetInt("userid");
	const int iAttacker = I::EngineClient->GetPlayerForUserID(pEvent->GetInt("attacker"));
	if (I::EngineClient->GetPlayerForUserID(iVictimUserID) == iLocal)
	{
		HintAttacker(iAttacker);
		return;
	}
	if (iAttacker != iLocal)
		return;

	PendingShot_t* pBestShot = nullptr;
	for (auto& tShot : m_aPendingShots)
	{
		if (tShot.m_bActive && tShot.m_iUserID == iVictimUserID && (!pBestShot || tShot.m_flFireTime > pBestShot->m_flFireTime))
			pBestShot = &tShot;
	}

	if (!pBestShot)
		return;

	pBestShot->m_bActive = false;

	auto& tEntry = m_aEntries[pBestShot->m_iEntIndex];
	if (tEntry.m_iUserID != pBestShot->m_iUserID)
		return;

	const int iCustom = pEvent->GetInt("custom");
	const bool bHeadshot = iCustom == TF_DMG_CUSTOM_HEADSHOT || iCustom == TF_DMG_CUSTOM_HEADSHOT_DECAPITATION;
	const bool bConfirmed = !pBestShot->m_bHeadshotWeapon || bHeadshot;

	const int iOldYaw = tEntry.m_tModel.m_iYawGuess;
	const int iOldPitch = tEntry.m_tModel.m_iPitchGuess;
	tEntry.m_tModel.Result(pBestShot->m_tDecision, bConfirmed);
	if (tEntry.m_tModel.m_iYawGuess == iOldYaw && tEntry.m_tModel.m_iPitchGuess == iOldPitch)
		return;

	Refresh(GetPlayerForUserID(iVictimUserID), tEntry);
	ReportChanges(pBestShot->m_iEntIndex, tEntry, iOldYaw, iOldPitch);
}

void CResolver::SetYaw(int iUserID, float flValue, bool bAuto)
{
	auto pEntry = FindEntryByUserID(iUserID);
	if (!pEntry)
		return;

	pEntry->m_tModel.m_bManualYaw = !bAuto;
	const int iEntIndex = I::EngineClient->GetPlayerForUserID(iUserID);
	if (bAuto)
		F::Output.ReportResolver(iEntIndex, "Set", "yaw", "auto");
	else
	{
		pEntry->m_tModel.m_flManualYawOffset = flValue;
		F::Output.ReportResolver(iEntIndex, "Set", "yaw", flValue);
	}

	Refresh(GetPlayerForUserID(iUserID), *pEntry);
}

void CResolver::SetPitch(int iUserID, float flValue, bool bInverse, bool bAuto)
{
	auto pEntry = FindEntryByUserID(iUserID);
	if (!pEntry)
		return;

	pEntry->m_tModel.m_bManualPitchInverse = !bAuto && bInverse;
	pEntry->m_tModel.m_bManualPitch = !bAuto && !bInverse;
	const int iEntIndex = I::EngineClient->GetPlayerForUserID(iUserID);
	auto pPlayer = GetPlayerForUserID(iUserID);
	if (bAuto)
		F::Output.ReportResolver(iEntIndex, "Set", "pitch", "auto");
	else if (bInverse)
		F::Output.ReportResolver(iEntIndex, "Set", "pitch", "inverse");
	else
	{
		if (pPlayer && !ResolverCore::IsFakePitch(pPlayer->m_angEyeAnglesX()))
			F::Output.ReportResolver("Target not using out of bounds pitch");

		pEntry->m_tModel.m_flManualPitch = flValue;
		F::Output.ReportResolver(iEntIndex, "Set", "pitch", flValue);
	}

	Refresh(pPlayer, *pEntry);
}

void CResolver::SetView(int iUserID, bool bValue)
{
	auto pEntry = FindEntryByUserID(iUserID);
	if (!pEntry)
		return;

	pEntry->m_tModel.m_bManualYawViewer = bValue;
	F::Output.ReportResolver(I::EngineClient->GetPlayerForUserID(iUserID), "Set", "view", bValue ? "view to local" : "static");
	Refresh(GetPlayerForUserID(iUserID), *pEntry);
}

const ResolverCore::Decision_t* CResolver::GetDecision(CTFPlayer* pPlayer) const
{
	if (!Vars::Resolver::Enabled.Value || !pPlayer || I::EngineClient->IsPlayingDemo())
		return nullptr;

	const int iEntIndex = pPlayer->entindex();
	if (iEntIndex <= 0 || iEntIndex >= kMaxPlayers || iEntIndex == I::EngineClient->GetLocalPlayer()
		|| pPlayer->IsDormant() || !pPlayer->IsAlive() || pPlayer->IsAGhost())
		return nullptr;

	const auto& tDecision = m_aEntries[iEntIndex].m_tDecision;
	return tDecision.m_bPitch || tDecision.m_bFeet ? &tDecision : nullptr;
}

Vec3 CResolver::GetBoneAngles(CTFPlayer* pPlayer) const
{
	const auto pDecision = GetDecision(pPlayer);
	return pDecision && pDecision->m_bFeet ? Vec3(0.f, pDecision->m_flFeetYaw, 0.f) : pPlayer->m_angRotation();
}
