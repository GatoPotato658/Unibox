#include "NavBotJobs.h"
#include "../NavBotCore.h"
#include "../NavBotConfig.h"
#include "../Hazards.h"
#include "../WorldTracker.h"
#include "../../World/World.h"
#include "../../Players/PlayerUtils.h"

struct StalkProfile_t
{
	float m_flPreferredRadius = 420.f;
	float m_flMinRadius = 120.f;
	float m_flMaxRadius = 1200.f;
	float m_flLeadBase = 0.18f;
	float m_flAheadDistance = 0.f;
	float m_flSideDistance = 0.f;
	float m_flRangeWeight = 1.5f;
	float m_flAnchorWeight = 0.85f;
	float m_flTravelWeight = 0.14f;
	float m_flHazardWeight = 0.10f;
	float m_flCoverWeight = 0.55f;
	float m_flHighGroundWeight = 0.f;
	float m_flRepathInterval = 0.45f;
	bool m_bPreferAhead = true;
	bool m_bPreferSightline = true;
	bool m_bPreferBackstab = false;
};

struct StalkCandidate_t
{
	CNavArea* m_pArea = nullptr;
	float m_flScore = 0.f;
};

static StalkProfile_t GetStalkProfile(CTFPlayer* pLocal)
{
	const auto& tCfg = F::NavBotCore.m_tSelectedConfig;
	const auto tPers = NavBotConfig::GetPersonality();

	StalkProfile_t tProfile{};
	tProfile.m_flMinRadius = std::max(30.f, tCfg.m_flMinFullDanger * (tPers.m_flRangeScale < 1.f ? 0.85f : tPers.m_flRangeScale));
	tProfile.m_flPreferredRadius = std::clamp(tCfg.m_flPreferredRange * tPers.m_flRangeScale, tProfile.m_flMinRadius, tCfg.m_flMax);
	tProfile.m_flMaxRadius = std::max(tProfile.m_flPreferredRadius + 180.f, tCfg.m_flMax);
	tProfile.m_flLeadBase = tCfg.m_flLeadBase;
	tProfile.m_flAheadDistance = tCfg.m_flAheadDistance;
	tProfile.m_flSideDistance = tCfg.m_flSideDistance;
	tProfile.m_flRangeWeight = tCfg.m_flRangeWeight;
	tProfile.m_flAnchorWeight = tCfg.m_flAnchorWeight;
	tProfile.m_flTravelWeight = tCfg.m_flTravelWeight;
	tProfile.m_flHazardWeight = tCfg.m_flHazardWeight * tPers.m_flHazardScale;
	tProfile.m_flCoverWeight = tCfg.m_flCoverWeight * tPers.m_flCoverScale;
	tProfile.m_flHighGroundWeight = tCfg.m_flHighGroundWeight;
	tProfile.m_flRepathInterval = tCfg.m_flRepathInterval;
	tProfile.m_bPreferAhead = tCfg.m_bPreferAhead;
	tProfile.m_bPreferSightline = tCfg.m_bPreferSightline;
	tProfile.m_bPreferBackstab = tCfg.m_bPreferBackstab;

	if (pLocal && NavJobUtils::GetHealthFraction(pLocal) < tCfg.m_flBaseRetreatHp + 0.15f)
	{
		tProfile.m_flPreferredRadius = std::min(tProfile.m_flMaxRadius, tProfile.m_flPreferredRadius * 1.25f);
		tProfile.m_flCoverWeight *= 1.4f;
	}

	return tProfile;
}

static float GetStalkLeadTime(const StalkProfile_t& tProfile, float flTargetDistance, float flTargetSpeed)
{
	float flLeadTime = tProfile.m_flLeadBase;
	flLeadTime += std::clamp(flTargetDistance / 2500.f, 0.f, 0.2f);
	if (flTargetSpeed < 25.f)
		flLeadTime *= 0.6f;

	return std::clamp(flLeadTime, 0.08f, 0.50f);
}

static bool TraceVisible(const Vector& vFrom, const Vector& vTo)
{
	CGameTrace trace = {};
	CTraceFilterWorldAndPropsOnly filter = {};
	SDK::Trace(vFrom, vTo, MASK_SHOT | CONTENTS_GRATE, &filter, &trace);
	return trace.fraction == 1.f;
}

static float GetHidingSpotCoverScore(CNavArea* pArea, const Vector& vTargetOrigin, bool bPreferSightline)
{
	float flScore = 0.f;
	int iChecked = 0;
	for (const auto& tHidingSpot : pArea->m_vHidingSpots)
	{
		if (iChecked++ >= 3)
			break;

		const float flDistance = tHidingSpot.m_vPos.DistTo(pArea->m_vCenter);
		if (flDistance > 220.f)
			continue;

		if (tHidingSpot.HasGoodCover())
			flScore -= bPreferSightline ? 25.f : 90.f;
		if (tHidingSpot.IsGoodSniperSpot())
			flScore += bPreferSightline ? -80.f : 20.f;
		if (tHidingSpot.IsIdealSniperSpot())
			flScore += bPreferSightline ? -130.f : 30.f;
		if (tHidingSpot.IsExposed())
			flScore += bPreferSightline ? 0.f : 80.f;
		if (!TraceVisible(vTargetOrigin, tHidingSpot.m_vPos + Vector(0.f, 0.f, PLAYER_CROUCHED_JUMP_HEIGHT)))
			flScore += bPreferSightline ? 95.f : -65.f;
	}
	return flScore;
}

static float GetFaceCoverScore(std::unordered_map<uint64_t, CoverCache_t>& tCoverCache, int iEntIndex, CNavArea* pArea, const Vector& vTargetOrigin, bool bPreferSightline)
{
	const uint64_t uKey = (static_cast<uint64_t>(iEntIndex) << 32) ^ pArea->m_uId;
	const int iNow = NavRuntime::CurrentTick();
	auto it = tCoverCache.find(uKey);
	if (it != tCoverCache.end() && iNow - it->second.m_iTick <= TIME_TO_TICKS(0.35f))
		return it->second.m_flScore;

	if (tCoverCache.size() > 512)
		std::erase_if(tCoverCache, [iNow](const auto& tEntry) { return iNow - tEntry.second.m_iTick > TIME_TO_TICKS(1.5f); });

	const Vector vMins(pArea->m_vNwCorner.x - 56.f, pArea->m_vNwCorner.y - 56.f, pArea->m_flMinZ);
	const Vector vMaxs(pArea->m_vSeCorner.x + 56.f, pArea->m_vSeCorner.y + 56.f, pArea->m_flMaxZ + PLAYER_CROUCHED_JUMP_HEIGHT);
	CTraceFilterWorldAndPropsOnly filter = {};
	std::vector<Face_t> vFaces = F::World.GetFacesInAABB(vMins, vMaxs, MASK_SOLID, &filter, FaceTypeEnum::Cache);
	Vector vToTarget = NavJobUtils::NormalizePlanar(vTargetOrigin - pArea->m_vCenter);

	float flScore = 0.f;
	for (const auto& tFace : vFaces)
	{
		Vector vNormal = NavJobUtils::NormalizePlanar(tFace.m_vNormal);
		if (vNormal.IsZero() || vToTarget.IsZero())
			continue;

		const float flFacing = vNormal.Dot(vToTarget);
		if (flFacing > 0.25f)
			flScore -= bPreferSightline ? 6.f : 24.f;
		else if (flFacing < -0.25f)
			flScore += bPreferSightline ? 4.f : 12.f;
	}

	flScore = std::clamp(flScore, -140.f, 120.f);
	tCoverCache[uKey] = { iNow, flScore };
	return flScore;
}

static float GetBackstabScore(const Vector& vAreaOrigin, const Vector& vTargetOrigin, const Vector& vTargetForward)
{
	if (vTargetForward.IsZero())
		return 0.f;

	Vector vToArea = NavJobUtils::NormalizePlanar(vAreaOrigin - vTargetOrigin);
	if (vToArea.IsZero())
		return 180.f;

	const float flBehindDot = vToArea.Dot(vTargetForward * -1.f);
	const float flSideDot = std::fabs(vToArea.Dot(Vector(-vTargetForward.y, vTargetForward.x, 0.f)));
	float flPenalty = (1.f - std::clamp(flBehindDot, -1.f, 1.f)) * 340.f + flSideDot * 40.f;
	if (flBehindDot < -0.35f)
		flPenalty += 220.f;
	return flPenalty;
}

static float GetTargetMatchupWeight(int iLocalClass, int iEnemyClass, float flDist)
{
	float flWeight = flDist;
	switch (iLocalClass)
	{
	case TF_CLASS_SPY:
		if (iEnemyClass == TF_CLASS_SNIPER || iEnemyClass == TF_CLASS_HEAVY || iEnemyClass == TF_CLASS_MEDIC)
			flWeight -= 320.f;
		else if (iEnemyClass == TF_CLASS_PYRO)
			flWeight += 420.f;
		break;
	case TF_CLASS_SCOUT:
		if (iEnemyClass == TF_CLASS_SNIPER || iEnemyClass == TF_CLASS_MEDIC || iEnemyClass == TF_CLASS_DEMOMAN)
			flWeight -= 220.f;
		else if (iEnemyClass == TF_CLASS_HEAVY)
			flWeight += 260.f;
		break;
	case TF_CLASS_PYRO:
		if (iEnemyClass == TF_CLASS_SPY || iEnemyClass == TF_CLASS_SOLDIER || iEnemyClass == TF_CLASS_DEMOMAN)
			flWeight -= 180.f;
		else if (iEnemyClass == TF_CLASS_HEAVY)
			flWeight += 280.f;
		break;
	case TF_CLASS_SNIPER:
		if (iEnemyClass == TF_CLASS_HEAVY || iEnemyClass == TF_CLASS_MEDIC || iEnemyClass == TF_CLASS_SNIPER)
			flWeight -= 300.f;
		break;
	default:
		if (iEnemyClass == TF_CLASS_MEDIC)
			flWeight -= 180.f;
		break;
	}
	return flWeight;
}

bool CNavBotStayNear::StayNearTarget(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, int iEntIndex)
{
	auto pEntity = I::ClientEntityList->GetClientEntity(iEntIndex);
	if (!pEntity)
		return false;
	auto pPlayer = pEntity->As<CTFPlayer>();

	Vector vOrigin;
	if (!F::BotUtils.GetDormantOrigin(iEntIndex, &vOrigin))
		return false;

	auto pLocalArea = F::NavEngine.GetLocalNavArea();
	if (!pLocalArea)
		return false;

	const StalkProfile_t tProfile = GetStalkProfile(pLocal);
	vOrigin.z += PLAYER_CROUCHED_JUMP_HEIGHT;
	Vector vTargetOrigin = vOrigin;

	Vector vTargetVelocity{};
	if (const auto* pTracked = F::WorldTracker.GetPlayer(iEntIndex); pTracked && pTracked->IsValid())
		vTargetVelocity = pTracked->m_vVelocity;
	else if (pPlayer && !pPlayer->IsDormant())
		vTargetVelocity = pPlayer->GetAbsVelocity();
	vTargetVelocity.z = 0.f;

	const float flTargetDistance = vTargetOrigin.DistTo(pLocal->GetAbsOrigin());
	const float flTargetSpeed = vTargetVelocity.Length2D();
	const float flLeadTime = GetStalkLeadTime(tProfile, flTargetDistance, flTargetSpeed);
	const Vector vPredictedOrigin = vTargetOrigin + vTargetVelocity * flLeadTime;

	Vector vForward = NavJobUtils::NormalizePlanar(vTargetVelocity);
	if (vForward.IsZero())
		vForward = NavJobUtils::NormalizePlanar(vPredictedOrigin - pLocal->GetAbsOrigin());

	if (tProfile.m_bPreferBackstab && pPlayer && !pPlayer->IsDormant())
	{
		Vec3 vTargetForward;
		Math::AngleVectors(pPlayer->GetEyeAngles(), &vTargetForward);
		vForward = NavJobUtils::NormalizePlanar(vTargetForward);
	}

	Vector vSide(-vForward.y, vForward.x, 0.f);
	if (iEntIndex != m_iLastFlankTarget)
	{
		m_iLastFlankTarget = iEntIndex;
		m_flFlankSide = SDK::RandomFloat(0.f, 1.f) < 0.5f ? -1.f : 1.f;
	}
	const float flSideSign = m_flFlankSide;
	const Vector vAnchor = vPredictedOrigin + vForward * tProfile.m_flAheadDistance + vSide * (tProfile.m_flSideDistance * flSideSign);

	auto pNavMap = F::NavEngine.GetNavMap();
	if (!pNavMap)
		return false;

	const float flSearchRadius = std::min(tProfile.m_flMaxRadius + 220.f, 2200.f);
	std::vector<CNavArea*> vNearAreas;
	pNavMap->CollectAreasAround(vPredictedOrigin, flSearchRadius, vNearAreas);

	std::vector<StalkCandidate_t> vCandidates{};
	vCandidates.reserve(vNearAreas.size());

	for (CNavArea* pArea : vNearAreas)
	{
		if (!pArea || !IsAreaValidForStayNear(vOrigin, pArea, false))
			continue;

		const Vector& vAreaOrigin = pArea->m_vCenter;
		const float flDistToPredicted = vAreaOrigin.DistTo(vPredictedOrigin);
		if (flDistToPredicted < tProfile.m_flMinRadius || flDistToPredicted > tProfile.m_flMaxRadius)
			continue;

		const float flHazardCost = F::Hazards.GetCost(pArea);
		if (!std::isfinite(flHazardCost))
			continue;

		const float flRangePenalty = std::fabs(flDistToPredicted - tProfile.m_flPreferredRadius);
		const float flAnchorPenalty = vAreaOrigin.DistTo(vAnchor) * tProfile.m_flAnchorWeight;
		const float flTravelPenalty = pLocalArea->m_vCenter.DistTo(vAreaOrigin);

		float flAheadPenalty = 0.f;
		if (!vForward.IsZero())
		{
			Vector vToArea = NavJobUtils::NormalizePlanar(vAreaOrigin - vPredictedOrigin);
			float flAheadDot = std::clamp(vToArea.Dot(vForward), -1.f, 1.f);
			flAheadPenalty = tProfile.m_bPreferAhead ? (1.f - flAheadDot) * 90.f : (1.f + flAheadDot) * 90.f;
		}

		float flHighGroundBonus = 0.f;
		if (tProfile.m_flHighGroundWeight > 0.f)
		{
			const float flDeltaZ = std::clamp(vAreaOrigin.z - (vOrigin.z - PLAYER_CROUCHED_JUMP_HEIGHT), -160.f, 220.f);
			flHighGroundBonus = -flDeltaZ * tProfile.m_flHighGroundWeight;
		}

		float flScore = flRangePenalty * tProfile.m_flRangeWeight
			+ flAnchorPenalty
			+ flTravelPenalty * tProfile.m_flTravelWeight
			+ flAheadPenalty
			+ flHighGroundBonus;
		flScore += std::clamp(flHazardCost, 0.f, 6000.f) * tProfile.m_flHazardWeight;
		if (tProfile.m_bPreferBackstab)
			flScore += GetBackstabScore(vAreaOrigin, vPredictedOrigin, vForward);

		vCandidates.push_back({ pArea, flScore });
	}

	if (vCandidates.empty())
		return false;

	const size_t nTraceCandidates = std::min<size_t>(vCandidates.size(), 24);
	std::partial_sort(vCandidates.begin(), vCandidates.begin() + nTraceCandidates, vCandidates.end(), [](const StalkCandidate_t& a, const StalkCandidate_t& b) -> bool
		{
			return a.m_flScore < b.m_flScore;
		});

	std::vector<CNavArea*> vCostTargets;
	vCostTargets.reserve(nTraceCandidates);
	for (size_t i = 0; i < nTraceCandidates; i++)
		vCostTargets.push_back(vCandidates[i].m_pArea);
	std::vector<float> vPathCost;
	F::NavEngine.GetPathCostField(pLocalArea, vPathCost, 6500.f, &vCostTargets);

	for (size_t i = 0; i < nTraceCandidates; i++)
	{
		StalkCandidate_t& tCandidate = vCandidates[i];
		Vector vAreaOrigin = tCandidate.m_pArea->m_vCenter + Vector(0.f, 0.f, PLAYER_CROUCHED_JUMP_HEIGHT);
		const bool bVisible = TraceVisible(vTargetOrigin, vAreaOrigin);
		if (tProfile.m_bPreferSightline)
			tCandidate.m_flScore += bVisible ? -240.f : 260.f;
		else if (tProfile.m_bPreferBackstab)
			tCandidate.m_flScore += bVisible ? -60.f : 40.f;
		else
			tCandidate.m_flScore += bVisible ? 80.f : -90.f;

		if (tProfile.m_flCoverWeight > 0.f)
			tCandidate.m_flScore += GetHidingSpotCoverScore(tCandidate.m_pArea, vTargetOrigin, tProfile.m_bPreferSightline) * tProfile.m_flCoverWeight;

		const float flPathCost = F::NavEngine.GetFieldCost(vPathCost, tCandidate.m_pArea);
		if (!std::isfinite(flPathCost) || flPathCost >= FLT_MAX)
			tCandidate.m_flScore += 100000.f;
		else
			tCandidate.m_flScore += std::clamp(flPathCost, 0.f, 5000.f) * 0.08f;
	}

	std::sort(vCandidates.begin(), vCandidates.begin() + nTraceCandidates, [](const StalkCandidate_t& a, const StalkCandidate_t& b) -> bool
		{
			return a.m_flScore < b.m_flScore;
		});

	const size_t nFaceCandidates = std::min<size_t>(nTraceCandidates, 8);
	for (size_t i = 0; i < nFaceCandidates; i++)
		vCandidates[i].m_flScore += GetFaceCoverScore(mCoverCache, iEntIndex, vCandidates[i].m_pArea, vTargetOrigin, tProfile.m_bPreferSightline) * tProfile.m_flCoverWeight;

	std::vector<NavAreaScore_t> vGoodAreas{};
	vGoodAreas.reserve(nTraceCandidates);
	for (size_t i = 0; i < nTraceCandidates; i++)
		vGoodAreas.push_back({ vCandidates[i].m_pArea, vCandidates[i].m_flScore });

	if (NavJobUtils::TryNavToAreaScores(vGoodAreas, PriorityListEnum::StayNear))
	{
		m_iStayNearTargetIdx = iEntIndex;
		if (auto pPlayerResource = H::Entities.GetResource())
			m_sFollowTargetName = SDK::ConvertUtf8ToWide(pPlayerResource->GetName(iEntIndex));
		return true;
	}

	return false;
}

bool CNavBotStayNear::IsAreaValidForStayNear(Vector vEntOrigin, CNavArea* pArea, bool bFixLocalZ)
{
	if (!pArea || NavJobUtils::IsSpawnArea(pArea))
		return false;

	if (bFixLocalZ)
		vEntOrigin.z += PLAYER_CROUCHED_JUMP_HEIGHT;
	auto vAreaOrigin = pArea->m_vCenter;
	vAreaOrigin.z += PLAYER_CROUCHED_JUMP_HEIGHT;

	const auto& tCfg = F::NavBotCore.m_tSelectedConfig;
	const float flDist = vEntOrigin.DistTo(vAreaOrigin);
	if (flDist < tCfg.m_flMinFullDanger * 0.8f || flDist > tCfg.m_flMax)
		return false;

	return !F::Hazards.HasLethalHazard(pArea);
}

bool CNavBotStayNear::IsStayNearTargetValid(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, int iEntIndex)
{
	if (!pLocal || iEntIndex <= 0 || iEntIndex == pLocal->entindex())
		return false;

	if (F::BotUtils.ShouldTarget(pLocal, pWeapon, iEntIndex) != ShouldTargetEnum::Target)
		return false;

	Vector vOrigin;
	if (!F::BotUtils.GetDormantOrigin(iEntIndex, &vOrigin))
		return false;

	if (auto pArea = F::NavEngine.FindClosestNavArea(vOrigin, false); pArea && NavJobUtils::IsSpawnArea(pArea))
		return false;

	return true;
}

void CNavBotStayNear::Reset()
{
	m_iStayNearTargetIdx = -1;
	m_sFollowTargetName.clear();
	mCoverCache.clear();
	m_iLastFlankTarget = -1;
	m_flFlankSide = 1.f;
	m_tCooldown = Timer();
	m_tInvalidTarget = Timer();
	m_tTargetSwitch = Timer();
}

bool CNavBotStayNear::Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon)
{
	if (!NavJobUtils::HasPreference(Vars::Misc::Movement::NavBot::PreferencesEnum::StalkEnemies))
	{
		m_iStayNearTargetIdx = -1;
		F::NavEngine.CancelPathIf(PriorityListEnum::StayNear);
		return false;
	}

	const auto& tCfg = F::NavBotCore.m_tSelectedConfig;
	if (!m_tCooldown.Run(tCfg.m_flRepathInterval))
		return F::NavEngine.m_eCurrentPriority == PriorityListEnum::StayNear;

	if (F::NavEngine.m_eCurrentPriority > PriorityListEnum::StayNear)
	{
		m_iStayNearTargetIdx = -1;
		return false;
	}

	if (IsStayNearTargetValid(pLocal, pWeapon, m_iStayNearTargetIdx))
	{
		m_tInvalidTarget.Update();

		Vector vOrigin;
		if (F::BotUtils.GetDormantOrigin(m_iStayNearTargetIdx, &vOrigin))
		{
			if (F::NavEngine.IsPathing())
			{
				const auto& vCrumbs = F::NavEngine.GetCrumbs();
				if (vCrumbs.size() > 2 && IsAreaValidForStayNear(vOrigin, vCrumbs[vCrumbs.size() - 2].m_pNavArea))
					return true;
			}
			else if (tCfg.m_bPreferFar && IsAreaValidForStayNear(vOrigin, F::NavEngine.GetLocalNavArea()))
			{
				const Vector vEye = pLocal->GetEyePosition();
				const Vector vTargetEye = vOrigin + Vector(0.f, 0.f, PLAYER_CROUCHED_JUMP_HEIGHT);
				if (TraceVisible(vEye, vTargetEye))
					return true;
			}
		}

		if (StayNearTarget(pLocal, pWeapon, m_iStayNearTargetIdx))
			return true;

		if (!m_tInvalidTarget.Check(0.6f))
			return F::NavEngine.m_eCurrentPriority == PriorityListEnum::StayNear;
	}

	m_iStayNearTargetIdx = -1;
	m_tInvalidTarget.Update();

	F::NavEngine.CancelPathIf(PriorityListEnum::StayNear);

	const int iDefaultPriority = F::PlayerUtils.m_vTags[F::PlayerUtils.TagToIndex(DEFAULT_TAG)].m_iPriority;
	const int iLocalClass = pLocal->m_iClass();
	const int iLocalTeam = pLocal->m_iTeamNum();
	const int iLocalIdx = pLocal->entindex();
	const Vector vLocalOrigin = pLocal->GetAbsOrigin();

	std::vector<std::pair<int, float>> vPriorityPlayers{};
	std::vector<std::pair<int, float>> vSortedPlayers{};
	auto TryCandidates = [&](std::vector<std::pair<int, float>>& vCandidates) -> bool
		{
			if (vCandidates.empty())
				return false;

			std::sort(vCandidates.begin(), vCandidates.end(), [](const std::pair<int, float>& a, const std::pair<int, float>& b) -> bool
				{
					return a.second < b.second;
				});

			if (m_iStayNearTargetIdx != -1 && !m_tTargetSwitch.Check(0.8f) && vCandidates.front().first != m_iStayNearTargetIdx)
				return F::NavEngine.m_eCurrentPriority == PriorityListEnum::StayNear;

			for (auto iIdx : vCandidates | std::views::keys)
			{
				if (!StayNearTarget(pLocal, pWeapon, iIdx))
					continue;

				if (m_iStayNearTargetIdx != iIdx)
					m_tTargetSwitch.Update();
				m_iStayNearTargetIdx = iIdx;
				return true;
			}

			return false;
		};

	for (const auto& tTracked : F::WorldTracker.GetPlayers())
	{
		if (!tTracked.IsValid() || tTracked.m_iEntIndex == iLocalIdx || tTracked.m_iTeam == iLocalTeam)
			continue;
		if (tTracked.m_iTeam != TF_TEAM_RED && tTracked.m_iTeam != TF_TEAM_BLUE)
			continue;

		const int iPlayerIdx = tTracked.m_iEntIndex;
		if (!IsStayNearTargetValid(pLocal, pWeapon, iPlayerIdx))
			continue;

		const float flDistance = tTracked.m_vOrigin.DistTo(vLocalOrigin);
		float flScore = GetTargetMatchupWeight(iLocalClass, tTracked.m_iClass, flDistance);
		if (tTracked.m_eSource != TrackSourceEnum::Live)
			flScore += 550.f;

		if (H::Entities.GetPriority(iPlayerIdx) > iDefaultPriority)
			vPriorityPlayers.push_back({ iPlayerIdx, flScore });
		else
			vSortedPlayers.push_back({ iPlayerIdx, flScore });
	}

	if (TryCandidates(vPriorityPlayers) || TryCandidates(vSortedPlayers))
		return true;

	m_tCooldown += 1.5f;
	return false;
}
