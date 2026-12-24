#include "CBaseAnimating.h"

#include "../../SDK.h"
#include "../../../Features/Aimbot/AimbotProjectile/ProjProfiler.h"
#include "../../../Features/BoneReconst/BoneReconst.h"

struct AimStudioHdr
{
	studiohdr_t* m_pStudioHdr;
};

struct AimActivityTables_t
{
	acttable_t* m_pClient = nullptr;
	int m_iClient = 0;
	acttable_t* m_pServer = nullptr;
	int m_iServer = 0;
	void* m_pItemDefinition = nullptr;
	int m_iTeam = 0;
	bool m_bWinner = false;
};

struct AimPoseMap_t
{
	std::array<int, MAXSTUDIOPOSEPARAM> m_aSource = {};
	int m_iSourceMoveX = -1, m_iSourceMoveY = -1;
	int m_iTargetMoveX = -1, m_iTargetMoveY = -1;
};

static constexpr int STUDIOHDR_SIZE = 232;

static struct
{
	alignas(16) byte m_aStorage[STUDIOHDR_SIZE] = {};
	CStudioHdr* m_pStudio = nullptr;
	studiohdr_t* m_pHeader = nullptr;
	std::unordered_map<int, int> m_mSequences = {};
	std::unordered_map<const studiohdr_t*, AimPoseMap_t> m_mPoseParameters = {};
} s_tAimStudio;

static studiohdr_t* GetSpyStudiomodel()
{
	const int iModel = I::ModelInfoClient->GetModelIndex("models/player/spy.mdl");
	auto pModel = iModel >= 0 ? I::ModelInfoClient->GetModel(iModel) : nullptr;
	if (!pModel)
		return nullptr;

	return I::ModelInfoClient->GetStudiomodel(pModel);
}

CStudioHdr* CBaseAnimating::GetModelPtr()
{
	return S::CBaseAnimating_GetModelPtr.Call<CStudioHdr*, CBaseAnimating*>(this);
}

void CBaseAnimating::ResetAimStudio()
{
	if (s_tAimStudio.m_pStudio)
		S::CStudioHdr_Destructor.Call<void, CStudioHdr*>(s_tAimStudio.m_pStudio);
	s_tAimStudio.m_pStudio = nullptr;
	s_tAimStudio.m_pHeader = nullptr;
	s_tAimStudio.m_mSequences.clear();
	s_tAimStudio.m_mPoseParameters.clear();
}

CStudioHdr* CBaseAnimating::GetAimStudio()
{
	if (!IsPlayer() || As<CTFPlayer>()->m_iClass() != TF_CLASS_SPY)
		return GetModelPtr();

	auto pSpyHeader = GetSpyStudiomodel();
	if (!pSpyHeader)
		return GetModelPtr();

	auto pDisplay = reinterpret_cast<AimStudioHdr*>(GetModelPtr());
	if (pDisplay && pDisplay->m_pStudioHdr == pSpyHeader)
		return GetModelPtr();

	if (!s_tAimStudio.m_pStudio || s_tAimStudio.m_pHeader != pSpyHeader)
	{
		ResetAimStudio();
		s_tAimStudio.m_pStudio = S::CStudioHdr_Constructor.Call<CStudioHdr*, void*, studiohdr_t*, IMDLCache*>(
			s_tAimStudio.m_aStorage, pSpyHeader, I::MDLCache);
		s_tAimStudio.m_pHeader = pSpyHeader;
	}

	return s_tAimStudio.m_pStudio;
}

bool CBaseAnimating::UsesAimStudio()
{
	if (!Vars::Debug::SpyAimModel.Value || !IsPlayer() || As<CTFPlayer>()->m_iClass() != TF_CLASS_SPY)
		return false;

	auto pSourceStudio = GetModelPtr();
	return pSourceStudio && GetAimStudio() != pSourceStudio;
}

static int GetAimActivity(const char* pszName)
{
	return S::ActivityList_IndexForName.Call<int, const char*>(pszName);
}

static AimActivityTables_t GetAimActivityTables(CTFPlayer* pPlayer)
{
	AimActivityTables_t tTables = {};
	tTables.m_iTeam = pPlayer->m_iTeamNum();
	tTables.m_bWinner = pPlayer->InCond(TF_COND_COMPETITIVE_WINNER);

	auto pWeapon = pPlayer->m_hActiveWeapon().Get();
	if (!pWeapon)
		return tTables;

	auto pTFWeapon = pWeapon->As<CTFWeaponBase>();
	tTables.m_pClient = pTFWeapon->ActivityList(tTables.m_iClient);
	G::IgnoreDisguiseShared = pPlayer->m_Shared();
	tTables.m_pServer = pTFWeapon->ActivityList(tTables.m_iServer);
	G::IgnoreDisguiseShared = nullptr;

	auto pItem = reinterpret_cast<void*>(uintptr_t(&pTFWeapon->m_iItemDefinitionIndex()) - 72);
	tTables.m_pItemDefinition = reinterpret_cast<void* (*)(void*)>(U::Memory.RelToAbs(S::CEconItemView_GetStaticData_Call(), 1))(pItem);
	return tTables;
}

static int OverrideAimActivity(int iActivity, const AimActivityTables_t& tTables)
{
	if (!tTables.m_pItemDefinition)
		return iActivity;
	return S::CTFItemDefinition_GetActivityOverride.Call<int, void*, int, int>(tTables.m_pItemDefinition, tTables.m_iTeam, iActivity);
}

static bool IsAimWinnerActivity(int iActivity)
{
	static const int iStandPrimary = GetAimActivity("ACT_MP_STAND_PRIMARY");
	static const int iStandMelee = GetAimActivity("ACT_MP_STAND_MELEE");
	return iActivity == iStandPrimary || iActivity == iStandMelee;
}

static int TranslateAimActivity(int iActivity, const AimActivityTables_t& tTables)
{
	static const int iWinner = GetAimActivity("ACT_MP_COMPETITIVE_WINNERSTATE");
	const bool bClientWinner = tTables.m_bWinner && iActivity == iWinner;

	int iBase = iActivity;
	for (int i = 0; tTables.m_pClient && i < tTables.m_iClient; i++)
	{
		const int iClientActivity = OverrideAimActivity(tTables.m_pClient[i].weaponAct, tTables);
		if (bClientWinner ? IsAimWinnerActivity(iClientActivity) : iClientActivity == iActivity)
		{
			iBase = tTables.m_pClient[i].baseAct;
			break;
		}
	}

	int iServerActivity = iBase;
	for (int i = 0; tTables.m_pServer && i < tTables.m_iServer; i++)
	{
		if (tTables.m_pServer[i].baseAct == iBase)
		{
			iServerActivity = tTables.m_pServer[i].weaponAct;
			break;
		}
	}
	iServerActivity = OverrideAimActivity(iServerActivity, tTables);

	if (tTables.m_bWinner && IsAimWinnerActivity(iServerActivity))
		return iWinner;
	return iServerActivity;
}

static int SelectAimSequence(CStudioHdr* pStudio, int iActivity)
{
	if (iActivity < 0)
		return -1;
	if (auto it = s_tAimStudio.m_mSequences.find(iActivity); it != s_tAimStudio.m_mSequences.end())
		return it->second;

	const int iSequence = S::SelectWeightedSequence.Call<int, CStudioHdr*, int, int>(pStudio, iActivity, -1);
	s_tAimStudio.m_mSequences[iActivity] = iSequence;
	return iSequence;
}

static int MapAimSequence(CStudioHdr* pSource, CStudioHdr* pTarget, int iSequence, const AimActivityTables_t& tTables, bool bMain)
{
	if (!pSource || !pTarget || iSequence < 0)
		return -1;

	int iMapped = -1;
	if (iSequence < S::CStudioHdr_GetNumSeq.Call<int, CStudioHdr*>(pSource))
	{
		auto pDescription = S::CStudioHdr_pSeqdesc.Call<const mstudioseqdesc_t*, CStudioHdr*, int>(pSource, iSequence);
		if (pDescription)
		{
			if (pDescription->activity >= 0)
				iMapped = SelectAimSequence(pTarget, TranslateAimActivity(pDescription->activity, tTables));
			if (iMapped < 0)
				iMapped = S::CStudioHdr_LookupSequence.Call<int, CStudioHdr*, const char*>(pTarget, pDescription->pszLabel());
		}
	}
	if (iMapped < 0 && bMain)
	{
		static const int iStandIdle = GetAimActivity("ACT_MP_STAND_IDLE");
		iMapped = SelectAimSequence(pTarget, TranslateAimActivity(iStandIdle, tTables));
	}
	return iMapped;
}

static const mstudioposeparamdesc_t* GetAimPoseParameter(CStudioHdr* pStudio, int iParameter)
{
	return S::CStudioHdr_pPoseParameter.Call<const mstudioposeparamdesc_t*, CStudioHdr*, int>(pStudio, iParameter);
}

static int GetAimPoseParameterCount(CStudioHdr* pStudio)
{
	return std::min(S::CStudioHdr_GetNumPoseParameters.Call<int, CStudioHdr*>(pStudio), MAXSTUDIOPOSEPARAM);
}

static int FindAimPoseParameter(CStudioHdr* pStudio, const char* pszName)
{
	const int iCount = GetAimPoseParameterCount(pStudio);
	for (int i = 0; i < iCount; i++)
	{
		auto pPose = GetAimPoseParameter(pStudio, i);
		if (pPose && !_stricmp(pPose->pszName(), pszName))
			return i;
	}
	return -1;
}

static float GetAimPoseValue(CStudioHdr* pStudio, int iParameter, float flNormalized)
{
	auto pPose = GetAimPoseParameter(pStudio, iParameter);
	return pPose ? pPose->start + flNormalized * (pPose->end - pPose->start) : 0.f;
}

static float GetAimPoseNormalized(CStudioHdr* pStudio, int iParameter, float flValue)
{
	auto pPose = GetAimPoseParameter(pStudio, iParameter);
	if (!pPose || pPose->end == pPose->start)
		return 0.f;
	return std::clamp((flValue - pPose->start) / (pPose->end - pPose->start), 0.f, 1.f);
}

static float GetAimGroundSpeed(CStudioHdr* pStudio, int iSequence, const float* pPoseParameters)
{
	if (iSequence < 0 || iSequence >= S::CStudioHdr_GetNumSeq.Call<int, CStudioHdr*>(pStudio))
		return 0.f;

	const float flDuration = S::Studio_Duration.Call<float, CStudioHdr*, int, const float*>(pStudio, iSequence, pPoseParameters);
	if (flDuration <= 0.f)
		return 0.f;

	Vec3 vMotion = {};
	S::GetSequenceLinearMotion.Call<void, CStudioHdr*, int, const float*, Vec3*>(pStudio, iSequence, pPoseParameters, &vMotion);
	return vMotion.Length() / flDuration;
}

static const AimPoseMap_t& GetAimPoseMap(CStudioHdr* pSource, CStudioHdr* pTarget)
{
	const studiohdr_t* pSourceHeader = reinterpret_cast<AimStudioHdr*>(pSource)->m_pStudioHdr;
	if (auto it = s_tAimStudio.m_mPoseParameters.find(pSourceHeader); it != s_tAimStudio.m_mPoseParameters.end())
		return it->second;

	AimPoseMap_t tMap = {};
	tMap.m_aSource.fill(-1);
	const int iTargetCount = GetAimPoseParameterCount(pTarget);
	for (int i = 0; i < iTargetCount; i++)
	{
		if (auto pTargetPose = GetAimPoseParameter(pTarget, i))
			tMap.m_aSource[i] = FindAimPoseParameter(pSource, pTargetPose->pszName());
	}
	tMap.m_iSourceMoveX = FindAimPoseParameter(pSource, "move_x");
	tMap.m_iSourceMoveY = FindAimPoseParameter(pSource, "move_y");
	tMap.m_iTargetMoveX = FindAimPoseParameter(pTarget, "move_x");
	tMap.m_iTargetMoveY = FindAimPoseParameter(pTarget, "move_y");
	return s_tAimStudio.m_mPoseParameters.emplace(pSourceHeader, tMap).first->second;
}

static void MapAimPoseParameters(CStudioHdr* pSource, int iSourceSequence, CStudioHdr* pTarget, int iTargetSequence,
	const float* pSourceValues, float flSpeed, float* pTargetValues)
{
	const auto& tMap = GetAimPoseMap(pSource, pTarget);
	const int iTargetCount = GetAimPoseParameterCount(pTarget);

	float aTargetValues[MAXSTUDIOPOSEPARAM] = {};
	for (int i = 0; i < iTargetCount; i++)
	{
		const int j = tMap.m_aSource[i];
		if (j >= 0)
			aTargetValues[i] = GetAimPoseValue(pSource, j, pSourceValues[j]);
	}

	if (tMap.m_iSourceMoveX >= 0 && tMap.m_iSourceMoveY >= 0 && tMap.m_iTargetMoveX >= 0 && tMap.m_iTargetMoveY >= 0)
	{
		const float flMoveX = GetAimPoseValue(pSource, tMap.m_iSourceMoveX, pSourceValues[tMap.m_iSourceMoveX]);
		const float flMoveY = GetAimPoseValue(pSource, tMap.m_iSourceMoveY, pSourceValues[tMap.m_iSourceMoveY]);
		const float flScale = std::max(fabsf(flMoveX), fabsf(flMoveY));
		if (flScale > 0.f)
		{
			const float flUnitX = flMoveX / flScale, flUnitY = flMoveY / flScale;

			float aSourceUnit[MAXSTUDIOPOSEPARAM];
			memcpy(aSourceUnit, pSourceValues, sizeof(aSourceUnit));
			aSourceUnit[tMap.m_iSourceMoveX] = GetAimPoseNormalized(pSource, tMap.m_iSourceMoveX, flUnitX);
			aSourceUnit[tMap.m_iSourceMoveY] = GetAimPoseNormalized(pSource, tMap.m_iSourceMoveY, flUnitY);
			const float flSourceMaxSpeed = GetAimGroundSpeed(pSource, iSourceSequence, aSourceUnit);

			aTargetValues[tMap.m_iTargetMoveX] = flUnitX;
			aTargetValues[tMap.m_iTargetMoveY] = flUnitY;
			float aTargetUnit[MAXSTUDIOPOSEPARAM] = {};
			for (int i = 0; i < iTargetCount; i++)
				aTargetUnit[i] = GetAimPoseNormalized(pTarget, i, aTargetValues[i]);
			const float flTargetMaxSpeed = GetAimGroundSpeed(pTarget, iTargetSequence, aTargetUnit);

			const float flMoveSpeed = flScale < 1.f ? flScale * flSourceMaxSpeed : std::max(flSourceMaxSpeed, flSpeed);
			const float flTargetScale = flTargetMaxSpeed > flMoveSpeed ? flMoveSpeed / flTargetMaxSpeed : 1.f;
			aTargetValues[tMap.m_iTargetMoveX] = flUnitX * flTargetScale;
			aTargetValues[tMap.m_iTargetMoveY] = flUnitY * flTargetScale;
		}
	}

	for (int i = 0; i < iTargetCount; i++)
		pTargetValues[i] = GetAimPoseNormalized(pTarget, i, aTargetValues[i]);
}

bool CBaseAnimating::SetupHitboxBones(matrix3x4* pBoneToWorldOut, int nMaxBones, float currentTime)
{
	// backtrack doesnt need previous render mask there
	const int iOldPreviousBoneMask = m_iPrevBoneMask();
	const int iOldAccumulatedBoneMask = m_iAccumulatedBoneMask();
	InvalidateBoneCache();
	m_iAccumulatedBoneMask() = 0;

	bool bSetup = false;
	{
		PROJ_ZONE(HitboxOnlySetupBones);
		bSetup = SetupBones(pBoneToWorldOut, nMaxBones, BONE_USED_BY_HITBOX, currentTime);
	}

	const int iNewAccumulatedBoneMask = m_iAccumulatedBoneMask();
	if (iNewAccumulatedBoneMask)
		m_iPrevBoneMask() = iOldAccumulatedBoneMask;
	else
	{
		m_iPrevBoneMask() = iOldPreviousBoneMask;
		m_iAccumulatedBoneMask() = iOldAccumulatedBoneMask;
	}

	return bSetup;
}

bool CBaseAnimating::MapAimPose(BoneReconst::Pose_t& tPose)
{
	auto pSource = tPose.m_pStudio;
	auto pTarget = GetAimStudio();
	auto pHeader = pTarget ? reinterpret_cast<AimStudioHdr*>(pTarget)->m_pStudioHdr : nullptr;
	if (!pSource || !pHeader || pHeader->numbones <= 0 || pHeader->numbones > MAXSTUDIOBONES ||
		!S::CStudioHdr_SequencesAvailable.Call<bool, CStudioHdr*>(pTarget))
		return false;

	auto pPlayer = As<CTFPlayer>();
	const auto tTables = GetAimActivityTables(pPlayer);
	const int iSequence = MapAimSequence(pSource, pTarget, tPose.m_iSequence, tTables, true);
	if (iSequence < 0)
		return false;

	float aPoseParameters[MAXSTUDIOPOSEPARAM] = {};
	MapAimPoseParameters(pSource, tPose.m_iSequence, pTarget, iSequence, tPose.m_aPoseParameters,
		pPlayer->m_vecVelocity().Length2D(), aPoseParameters);
	memcpy(tPose.m_aPoseParameters, aPoseParameters, sizeof(aPoseParameters));

	int iLayerCount = 0;
	for (int i = 0; i < tPose.m_iLayerCount; i++)
	{
		auto tLayer = tPose.m_aLayers[i];
		tLayer.m_iSequence = MapAimSequence(pSource, pTarget, tLayer.m_iSequence, tTables, false);
		if (tLayer.m_iSequence >= 0)
			tPose.m_aLayers[iLayerCount++] = tLayer;
	}
	tPose.m_iLayerCount = iLayerCount;

	tPose.m_pStudio = pTarget;
	tPose.m_pHeader = pHeader;
	tPose.m_iSequence = iSequence;
	return true;
}

bool CBaseAnimating::SetupAimBones(matrix3x4* pBoneToWorldOut, int nMaxBones, int boneMask, float currentTime)
{
	if (BoneReconst::UsesReconstruction(this))
	{
		BoneReconst::Pose_t tPose = {};
		if (BoneReconst::CapturePose(this, tPose, m_vecOrigin(), currentTime))
			return BoneReconst::BuildBones(tPose, pBoneToWorldOut, nMaxBones, boneMask);
		if (UsesAimStudio())
			return false;
	}

	return boneMask == BONE_USED_BY_HITBOX
		? SetupHitboxBones(pBoneToWorldOut, nMaxBones, currentTime)
		: SetupBones(pBoneToWorldOut, nMaxBones, boneMask, currentTime);
}

mstudiohitboxset_t* CBaseAnimating::GetHitboxSet()
{
	auto pHDR = GetStudiomodel();
	if (!pHDR)
		return nullptr;

	return pHDR->pHitboxSet(m_nHitboxSet());
}

mstudiohitboxset_t* CBaseAnimating::GetAimHitboxSet()
{
	auto pHDR = GetStudiomodel();
	if (Vars::Debug::SpyAimModel.Value && IsPlayer() && As<CTFPlayer>()->m_iClass() == TF_CLASS_SPY)
	{
		CMDLCacheCriticalSection tLock(I::MDLCache);
		auto pSpyHDR = GetSpyStudiomodel();
		if (pSpyHDR)
			pHDR = pSpyHDR;
	}
	if (!pHDR)
		return nullptr;

	return pHDR->pHitboxSet(m_nHitboxSet());
}

int CBaseAnimating::GetHitboxGroup(int nHitbox)
{
	auto pSet = GetHitboxSet();
	if (!pSet)
		return -1;
	auto pBox = pSet->pHitbox(nHitbox);
	if (!pBox)
		return -1;

	return pBox->group;
}

int CBaseAnimating::GetNumOfHitboxes()
{
	auto pSet = GetHitboxSet();
	if (!pSet)
		return 0;

	return pSet->numhitboxes;
}

Vec3 CBaseAnimating::GetHitboxOrigin(matrix3x4* aBones, int nHitbox, Vec3 vOffset)
{
	auto pSet = GetHitboxSet();
	if (!pSet || pSet->numhitboxes <= nHitbox)
		return {};
	auto pBox = pSet->pHitbox(nHitbox);
	if (!pBox)
		return {};

	Vec3 vOut; Math::VectorTransform(vOffset, aBones[pBox->bone], vOut);
	return vOut;
}

Vec3 CBaseAnimating::GetHitboxCenter(matrix3x4* aBones, int nHitbox, Vec3 vOffset)
{
	auto pSet = GetHitboxSet();
	if (!pSet || pSet->numhitboxes <= nHitbox)
		return {};
	auto pBox = pSet->pHitbox(nHitbox);
	if (!pBox)
		return {};

	Vec3 vOut; Math::VectorTransform((pBox->bbmin + pBox->bbmax) / 2 + vOffset, aBones[pBox->bone], vOut);
	return vOut;
}

void CBaseAnimating::GetHitboxInfo(matrix3x4* aBones, int nHitbox, Vec3* pCenter, Vec3* pMins, Vec3* pMaxs, matrix3x4* pMatrix, Vec3 vOffset)
{
	auto pSet = GetHitboxSet();
	if (!pSet || pSet->numhitboxes <= nHitbox)
		return;
	auto pBox = pSet->pHitbox(nHitbox);
	if (!pBox)
		return;

	if (pMins)
		*pMins = pBox->bbmin;

	if (pMaxs)
		*pMaxs = pBox->bbmax;

	if (pCenter)
		Math::VectorTransform(vOffset, aBones[pBox->bone], *pCenter);

	if (pMatrix)
		memcpy(*pMatrix, aBones[pBox->bone], sizeof(matrix3x4));
}
