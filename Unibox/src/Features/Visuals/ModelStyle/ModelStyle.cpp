#include "ModelStyle.h"
#include "D3DMaterials.h"
#include "../../../Utils/Profiler/Profiler.h"

#include "../Visuals.h"
#include "../Groups/Groups.h"
#include "../Materials/Materials.h"
#include "../AngleOffset/AngleOffset.h"
#include "../../Records/Records.h"
#include <memory>

static inline bool GetDistanceThing(float flDistance, const StyleLayer_t& tMaterial, Color_t& tColorOut)
{
	if (flDistance < tMaterial.flStart || flDistance > tMaterial.flEnd)
		return false;

	if (tMaterial.bSmoothAlpha)
	{
		float flAlpha = std::clamp((tMaterial.flEnd - flDistance) / 256.f, 0.f, 1.f);
		if (tMaterial.flStart > 0.f)
			flAlpha *= std::clamp((flDistance - tMaterial.flStart) / 256.f, 0.f, 1.f);
		tColorOut.a = static_cast<byte>(tColorOut.a * flAlpha);
	}
	return tColorOut.a;
}

void CModelStyle::Reset()
{
	m_vEntities.clear();
	m_vActiveVisible.clear();
	m_vActiveOccluded.clear();
	m_mEntities.clear();
	m_tOriginalColor = {};
	m_flOriginalBlend = 1.f;
	m_pOriginalMaterial = nullptr;
	m_iOriginalOverride = OVERRIDE_NORMAL;
	m_flCurrentDistance = -1.f;
	m_iFlags = 0;
	m_bRendering = false;
	m_bAllowOverride = false;
	m_tCurrentMaterial = {};
	m_bOccludedMaterial = false;
	m_bViewmodelMaterial = false;
	m_iViewmodelCullOverride = -1;
	m_bCurrentBlockOccluded = false;
	m_iCurrentCullOverride = 0;
	m_pActiveRenderContext = nullptr;
	m_iActiveStencilRef = 0;
	m_iActivePhase = 0;
	m_bActiveSingleDraw = false;
	m_pPendingD3DOccluded = nullptr;
	m_pNeedsPhase2Fallback = nullptr;
}

void CModelStyle::ForceMaterialOverride(IMaterial* pMaterial, OverrideType_t eOverride)
{
	if (!I::ModelRender)
		return;

	m_bAllowOverride = true;
	I::ModelRender->ForcedMaterialOverride(pMaterial, eOverride);
	m_bAllowOverride = false;
}

void CModelStyle::Begin()
{
	m_tOriginalColor = I::RenderView->GetColorModulation();
	m_flOriginalBlend = I::RenderView->GetBlend();
	I::ModelRender->GetMaterialOverride(&m_pOriginalMaterial, &m_iOriginalOverride);
}
void CModelStyle::End()
{
	I::RenderView->SetColorModulation(m_tOriginalColor);
	I::RenderView->SetBlend(m_flOriginalBlend);
	ForceMaterialOverride(m_pOriginalMaterial, m_iOriginalOverride);
}

void CModelStyle::DrawSourceLayer(IVModelRender* pModelRender, const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, matrix3x4* pBoneToWorld, const ActiveLayer_t& tLayer, bool bOccluded, bool bTwoModel, int iStencilRef, IMaterial* pFallbackMaterial, OverrideType_t eFallbackOverride)
{
	static auto IVModelRender_DrawModelExecute = U::Hooks.Get("IVModelRender_DrawModelExecute");
	auto fOriginalDME = IVModelRender_DrawModelExecute ? IVModelRender_DrawModelExecute->As<DrawModelExecuteFn>() : nullptr;
	if (!fOriginalDME || !pBoneToWorld)
		return;

	F::D3DMaterials.FlushBatch(m_pActiveRenderContext);
	if (bTwoModel)
		ConfigureSourceStencil(m_pActiveRenderContext, bOccluded, iStencilRef, tLayer.m_bBlockOccluded);
	if (bOccluded)
	{
		m_pActiveRenderContext->OverrideDepthEnable(true, false);
		m_pActiveRenderContext->DepthRange(0.f, 0.2f);
	}

	F::Materials.SetColor(tLayer.m_pMaterial, tLayer.m_tMaterial.tColor);
	ForceMaterialOverride(
		tLayer.m_pMaterial ? tLayer.m_pMaterial->m_pMaterial : pFallbackMaterial,
		tLayer.m_pMaterial ? OVERRIDE_NORMAL : eFallbackOverride);
	if (tLayer.m_bInvertCull)
		m_pActiveRenderContext->CullMode(MATERIAL_CULLMODE_CW);

	fOriginalDME(pModelRender, pState, pInfo, pBoneToWorld);

	if (tLayer.m_bInvertCull)
		m_pActiveRenderContext->CullMode(MATERIAL_CULLMODE_CCW);
	if (bOccluded)
	{
		m_pActiveRenderContext->DepthRange(0.f, 1.f);
		m_pActiveRenderContext->OverrideDepthEnable(false, false);
	}
	if (bTwoModel)
		m_pActiveRenderContext->SetStencilEnable(false);
}

void CModelStyle::RenderActiveModel(IVModelRender* pModelRender, const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, matrix3x4* pBoneToWorld)
{
	if (m_iFlags && pInfo.entity_index != I::EngineClient->GetLocalPlayer())
	{
		RenderRecordsStyle(pModelRender, pState, pInfo, m_iFlags, m_vActiveVisible, m_vActiveOccluded, m_pActiveRenderContext, m_iActiveStencilRef, m_iActivePhase, m_pPendingD3DOccluded, m_pNeedsPhase2Fallback);
		return;
	}

	matrix3x4* pDrawBones = m_iFlags ? F::AngleOffset.aBones : pBoneToWorld;
	if (!pDrawBones)
		return;

	const bool bTwoModel = m_iActiveStencilRef != 0;
	IMaterial* pInitialMaterial = nullptr;
	OverrideType_t eInitialOverride = OVERRIDE_NORMAL;
	I::ModelRender->GetMaterialOverride(&pInitialMaterial, &eInitialOverride);

	bool bNeedD3D = I::MaterialSystem->GetRenderBackend() == RENDER_BACKEND_D3D9;
	if (bNeedD3D)
	{
		bool bAnyD3D = m_iActivePhase == 1 && m_pPendingD3DOccluded != nullptr;
		if (!bAnyD3D)
		{
			const auto& vActive = m_iActivePhase == 1 ? m_vActiveVisible : m_vActiveOccluded;
			for (const auto& tLayer : vActive)
			{
				if (tLayer.m_tMaterial.iEffect != 0)
				{
					bAnyD3D = true;
					break;
				}
			}
		}
		bNeedD3D = bAnyD3D;
	}

	CD3DMaterials::GeometryRef pGeometry;
	CD3DMaterials::PoseRef pPoses;
	bool bNeedsFallback = false;
	const bool bGeomOk = bNeedD3D
		&& F::D3DMaterials.PrepareGeometry(pState, pInfo, pGeometry, bNeedsFallback)
		&& F::D3DMaterials.PreparePoses(pGeometry, pDrawBones, pPoses);
	const bool bCanUseD3D = bGeomOk && !bNeedsFallback;

	static auto IVModelRender_DrawModelExecute = U::Hooks.Get("IVModelRender_DrawModelExecute");
	auto fOriginalDME = IVModelRender_DrawModelExecute ? IVModelRender_DrawModelExecute->As<DrawModelExecuteFn>() : nullptr;

	if (m_iActivePhase == 1)
	{
		bool bHasSolidD3DVisible = false;
		for (const auto& tLayer : m_vActiveVisible)
		{
			if (tLayer.m_tMaterial.iEffect != 0 && tLayer.m_tMaterial.iEffect != 10)
			{
				bHasSolidD3DVisible = true;
				break;
			}
		}

		if (bTwoModel && !(bCanUseD3D && bHasSolidD3DVisible))
		{
			if (bCanUseD3D)
			{
				D3DStencilState_t stMask = MakeD3DStencil(true, false, m_iActiveStencilRef);
				StyleLayer_t tDummy = {};
				tDummy.iEffect = 1;
				F::D3DMaterials.DrawPrepared(m_pActiveRenderContext, pGeometry, pPoses, tDummy, false, 0, &stMask, true);
			}
			else if (fOriginalDME)
			{
				F::D3DMaterials.FlushBatch(m_pActiveRenderContext);
				ConfigureSourceStencil(m_pActiveRenderContext, false, m_iActiveStencilRef);
				if (auto pMask = F::Materials.GetMaterial(FNV1A::Hash32Const("None")); pMask && pMask->m_pMaterial)
				{
					m_pActiveRenderContext->OverrideColorWriteEnable(true, false);
					m_pActiveRenderContext->OverrideAlphaWriteEnable(true, false);
					I::RenderView->SetBlend(1.f);
					ForceMaterialOverride(pMask->m_pMaterial);
					fOriginalDME(pModelRender, pState, pInfo, pDrawBones);
					m_pActiveRenderContext->OverrideColorWriteEnable(false, false);
					m_pActiveRenderContext->OverrideAlphaWriteEnable(false, false);
				}
				m_pActiveRenderContext->SetStencilEnable(false);
			}
		}

		for (const auto& tLayer : m_vActiveVisible)
		{
			if (tLayer.m_tMaterial.iEffect != 0 && bGeomOk)
			{
				if (bNeedsFallback && fOriginalDME)
				{
					F::D3DMaterials.FlushBatch(m_pActiveRenderContext);
					if (bTwoModel)
						ConfigureSourceStencil(m_pActiveRenderContext, false, m_iActiveStencilRef, tLayer.m_bBlockOccluded);
					ForceMaterialOverride(pInitialMaterial, eInitialOverride);
					fOriginalDME(pModelRender, pState, pInfo, pDrawBones);
					if (bTwoModel)
						m_pActiveRenderContext->SetStencilEnable(false);
				}
				D3DStencilState_t stVisible = MakeD3DStencil(bTwoModel, false, m_iActiveStencilRef, tLayer.m_bBlockOccluded);
				F::D3DMaterials.DrawPrepared(m_pActiveRenderContext, pGeometry, pPoses, tLayer.m_tMaterial, false, tLayer.m_bInvertCull ? 1 : 0, bTwoModel ? &stVisible : nullptr, false);
			}
			else
				DrawSourceLayer(pModelRender, pState, pInfo, pDrawBones, tLayer, false, bTwoModel, m_iActiveStencilRef, pInitialMaterial, eInitialOverride);
		}

		if (!m_vActiveOccluded.empty())
		{
			if (bCanUseD3D && m_pPendingD3DOccluded)
				m_pPendingD3DOccluded->push_back({ pGeometry, { { pPoses, 1.f } }, false });
			else if (m_pNeedsPhase2Fallback)
				*m_pNeedsPhase2Fallback = true;
		}
		ForceMaterialOverride(pInitialMaterial, eInitialOverride);
		return;
	}

	for (const auto& tLayer : m_vActiveOccluded)
	{
		if (tLayer.m_tMaterial.iEffect != 0 && bGeomOk)
		{
			if (bNeedsFallback && fOriginalDME)
			{
				F::D3DMaterials.FlushBatch(m_pActiveRenderContext);
				if (bTwoModel)
					ConfigureSourceStencil(m_pActiveRenderContext, true, m_iActiveStencilRef);
				m_pActiveRenderContext->OverrideDepthEnable(true, false);
				m_pActiveRenderContext->DepthRange(0.f, 0.2f);
				ForceMaterialOverride(pInitialMaterial, eInitialOverride);
				fOriginalDME(pModelRender, pState, pInfo, pDrawBones);
				m_pActiveRenderContext->DepthRange(0.f, 1.f);
				m_pActiveRenderContext->OverrideDepthEnable(false, false);
				if (bTwoModel)
					m_pActiveRenderContext->SetStencilEnable(false);
			}
			D3DStencilState_t stOccluded = MakeD3DStencil(bTwoModel, true, m_iActiveStencilRef);
			F::D3DMaterials.DrawPrepared(m_pActiveRenderContext, pGeometry, pPoses, tLayer.m_tMaterial, true, tLayer.m_bInvertCull ? 1 : 0, bTwoModel ? &stOccluded : nullptr, false);
		}
		else
			DrawSourceLayer(pModelRender, pState, pInfo, pDrawBones, tLayer, true, bTwoModel, m_iActiveStencilRef, pInitialMaterial, eInitialOverride);
	}
	ForceMaterialOverride(pInitialMaterial, eInitialOverride);
}

void CModelStyle::Store(CTFPlayer* pLocal)
{
	PERF_SCOPE("ModelStyle.Store");
	m_vEntities.clear();
	if (!pLocal || !F::Groups.GroupsActive())
		return;

	Vector vLocalOrigin = pLocal->m_vecOrigin();
	auto pGroups = F::Groups.GetGroup();
	for (auto& [pEntity, pGroup] : *pGroups)
	{
		const bool bModelStyle = pGroup->m_tModelStyle();
		const bool bRecordsStyle = (pGroup->m_iRecords & RecordsEnum::Enabled) && pGroup->m_tRecordsStyle(false);
		if (!bModelStyle && !bRecordsStyle)
			continue;

		if (pEntity->IsDormant() || !pEntity->ShouldDraw())
			continue;

		CBaseEntity* pOwner = nullptr;
		Vector vEntOrigin = pEntity->m_vecOrigin();
		bool bWearableOrViewmodel = pEntity->IsBaseCombatWeapon() || pEntity->IsWearable();
		if (bWearableOrViewmodel)
		{
			pOwner = pEntity->m_hOwnerEntity().Get();
			if (pOwner)
				vEntOrigin = pOwner->m_vecOrigin();
		}

		float flDistance = vLocalOrigin.DistTo(vEntOrigin);
		if (bModelStyle && !pEntity->IsWearableVM())
		{
			const bool bOnScreen = F::Groups.IsModelOnScreen(pOwner ? pOwner : pEntity);
			if (bOnScreen)
				m_vEntities.emplace_back(pEntity, std::shared_ptr<const ModelStyle_t>(pGroups, &pGroup->m_tModelStyle), flDistance);
		}

		if (bRecordsStyle && pEntity->IsPlayer() && pEntity != pLocal
			&& (F::Records.GetAddedLatency() || F::Records.GetAddedInterp() > G::Lerp || F::Records.GetWindow()))
		{
			auto pWeapon = H::Entities.GetWeapon();
			if (pWeapon && (pGroup->m_iRecords & RecordsEnum::Always || G::PrimaryWeaponType != EWeaponType::PROJECTILE))
			{
				bool bShowFriendly = false, bShowEnemy = true;
				if (G::PrimaryWeaponType == EWeaponType::MELEE && SDK::AttribHookValue(0, "speed_buff_ally", pWeapon) > 0)
					bShowFriendly = true;
				else if (pWeapon->GetWeaponID() == TF_WEAPON_MEDIGUN)
					bShowFriendly = true, bShowEnemy = false;

				if (bShowEnemy && pEntity->m_iTeamNum() != pLocal->m_iTeamNum() || bShowFriendly && pEntity->m_iTeamNum() == pLocal->m_iTeamNum())
					m_vEntities.emplace_back(pEntity, std::shared_ptr<const ModelStyle_t>(pGroups, &pGroup->m_tRecordsStyle), flDistance, pGroup->m_iRecords);
			}
		}
	}

	auto pGroup = F::Groups.GetGroup(TargetsEnum::AngleOffset, nullptr);
	if (F::AngleOffset.bDrawStyle && F::AngleOffset.bBonesSetup && pGroup && pGroup->m_tModelStyle(false))
	{
		m_vEntities.emplace_back(pLocal, std::shared_ptr<const ModelStyle_t>(pGroup, &pGroup->m_tModelStyle), -1.f, 1);
	}
}

void CModelStyle::RenderMain()
{
	PERF_SCOPE("ModelStyle.RenderMain");
	if (m_vEntities.empty())
	{
		m_mEntities.clear();
		return;
	}
	auto pRenderContext = I::MaterialSystem->GetRenderContext();
	if (!pRenderContext)
		return;
	const auto tContext = std::unique_ptr<IMatRenderContext, void(*)(IMatRenderContext*)>(pRenderContext, [](auto p) { p->Release(); });

	m_mEntities.clear();

	auto fCollectLayers = [&](const std::vector<std::pair<std::string, StyleLayer_t>>& vSource, std::vector<ActiveLayer_t>& vOut)
		{
			vOut.clear();
			vOut.reserve(vSource.size());
			for (const auto& [sName, tMaterial] : vSource)
			{
				Color_t tColor = tMaterial.tColor;
				if (m_flCurrentDistance > -1.f && !GetDistanceThing(m_flCurrentDistance, tMaterial, tColor))
					continue;

				auto pMaterial = F::Materials.GetMaterial(FNV1A::Hash32(sName.c_str()));
				ActiveLayer_t tLayer;
				tLayer.m_tMaterial = tMaterial;
				tLayer.m_tMaterial.tColor = tColor;
				tLayer.m_pMaterial = pMaterial;
				tLayer.m_bInvertCull = pMaterial ? pMaterial->m_bInvertCull : false;
				tLayer.m_bBlockOccluded = pMaterial ? pMaterial->m_bBlockOccluded : false;
				vOut.push_back(tLayer);
			}
		};

	static thread_local std::vector<PreparedEntity_t> vPrepared;
	vPrepared.clear();
	vPrepared.reserve(m_vEntities.size());

	bool bUseStencil = false;
	const bool bD3DBackend = I::MaterialSystem->GetRenderBackend() == RENDER_BACKEND_D3D9;
	for (auto& tInfo : m_vEntities)
	{
		auto pEntity = tInfo.m_pEntity;
		if (!pEntity || !pEntity->GetModel())
			continue;

		if (!tInfo.m_iFlags)
			m_mEntities[pEntity->entindex()];

		m_flCurrentDistance = tInfo.m_flDistance;
		const auto& tModelStyle = *tInfo.m_pModelStyle;

			PreparedEntity_t tPrepared;
			tPrepared.m_tInfo = tInfo;
		fCollectLayers(tModelStyle.GetVisible(), tPrepared.m_vVisible);
		if (!tModelStyle.Occluded.empty())
			fCollectLayers(tModelStyle.GetOccluded(), tPrepared.m_vOccluded);

		if (tPrepared.m_vVisible.empty() && tPrepared.m_vOccluded.empty())
			continue;

		bool bOccludedPureD3D = bD3DBackend && !tPrepared.m_vOccluded.empty();
		if (bOccludedPureD3D)
		{
			for (const auto& tLayer : tPrepared.m_vOccluded)
			{
				if (tLayer.m_tMaterial.iEffect == 0)
				{
					bOccludedPureD3D = false;
					break;
				}
			}
		}

		tPrepared.m_bOccludedPureD3D = bOccludedPureD3D;
		bUseStencil |= !tPrepared.m_vOccluded.empty();
		vPrepared.push_back(std::move(tPrepared));
	}

	if (vPrepared.empty())
		return;
	PERF_WORK(vPrepared.size(), 0, 0, 0);

	std::ranges::stable_partition(vPrepared, [](const PreparedEntity_t& tEntry) { return !tEntry.m_tInfo.m_iFlags; });

	if (bUseStencil)
		pRenderContext->ClearBuffers(false, false, true);
	const int iStencilRef = bUseStencil ? 1 : 0;

	F::D3DMaterials.BeginBatch(pRenderContext);

	auto fInvokeDrawModel = [](const StyleInfo_t& tInfo)
		{
			if (!tInfo.m_iFlags)
			{
				tInfo.m_pEntity->DrawModel(STUDIO_RENDER);
				return;
			}
			auto pPlayer = tInfo.m_pEntity->As<CTFPlayer>();
			const float flOldInvisibility = pPlayer->m_flInvisibility();
			pPlayer->m_flInvisibility() = 0.f;
			tInfo.m_pEntity->DrawModel(STUDIO_RENDER);
			pPlayer->m_flInvisibility() = flOldInvisibility;
		};

	for (auto& tPrepared : vPrepared)
	{
		if (tPrepared.m_vVisible.empty() && !bUseStencil)
			continue;

		Begin();
		m_flCurrentDistance = tPrepared.m_tInfo.m_flDistance;
		m_iFlags = tPrepared.m_tInfo.m_iFlags;
		m_pActiveRenderContext = pRenderContext;
		m_iActiveStencilRef = iStencilRef;
		m_iActivePhase = 1;
		m_bActiveSingleDraw = true;
		m_vActiveVisible = tPrepared.m_vVisible;
		m_vActiveOccluded = tPrepared.m_vOccluded;
		m_pPendingD3DOccluded = tPrepared.m_bOccludedPureD3D ? &tPrepared.m_vPendingD3D : nullptr;
		m_pNeedsPhase2Fallback = tPrepared.m_bOccludedPureD3D ? &tPrepared.m_bNeedsPhase2Fallback : nullptr;
		m_bRendering = true;

		fInvokeDrawModel(tPrepared.m_tInfo);

		m_bRendering = false;
		m_bActiveSingleDraw = false;
		m_iActivePhase = 0;
		m_iActiveStencilRef = 0;
		m_pActiveRenderContext = nullptr;
		m_pPendingD3DOccluded = nullptr;
		m_pNeedsPhase2Fallback = nullptr;
		m_iFlags = 0;
		m_vActiveVisible.clear();
		m_vActiveOccluded.clear();
		End();
	}

	if (bUseStencil)
	{
		F::D3DMaterials.FlushBatch(pRenderContext);

		for (auto& tPrepared : vPrepared)
		{
			if (tPrepared.m_vOccluded.empty())
				continue;

			if (tPrepared.m_bOccludedPureD3D && !tPrepared.m_bNeedsPhase2Fallback && !tPrepared.m_vPendingD3D.empty())
			{
				const D3DStencilState_t stOccluded = MakeD3DStencil(true, true, iStencilRef);
				for (const auto& tPending : tPrepared.m_vPendingD3D)
				{
					for (const auto& tLayer : tPrepared.m_vOccluded)
					{
						const float flBaseAlpha = tLayer.m_tMaterial.tColor.a / 255.f;
						for (const auto& tPose : tPending.m_vPoses)
						{
							StyleLayer_t tMat = tLayer.m_tMaterial;
							if (tPending.m_bScaleAlpha)
								tMat.tColor.a = static_cast<byte>(std::clamp(tPose.m_flBlend * flBaseAlpha, 0.f, 1.f) * 255.f);
							F::D3DMaterials.DrawPrepared(pRenderContext, tPending.m_pGeometry, tPose.m_pPose, tMat, true, tLayer.m_bInvertCull ? 1 : 0, &stOccluded, false);
						}
					}
				}
				continue;
			}

			Begin();
			m_flCurrentDistance = tPrepared.m_tInfo.m_flDistance;
			m_iFlags = tPrepared.m_tInfo.m_iFlags;
			m_pActiveRenderContext = pRenderContext;
			m_iActiveStencilRef = iStencilRef;
			m_iActivePhase = 2;
			m_bActiveSingleDraw = true;
			m_vActiveVisible.clear();
			m_vActiveOccluded = tPrepared.m_vOccluded;
			m_pPendingD3DOccluded = nullptr;
			m_pNeedsPhase2Fallback = nullptr;
			m_bRendering = true;

			fInvokeDrawModel(tPrepared.m_tInfo);

			m_bRendering = false;
			m_bActiveSingleDraw = false;
			m_iActivePhase = 0;
			m_iActiveStencilRef = 0;
			m_pActiveRenderContext = nullptr;
			m_iFlags = 0;
			m_vActiveOccluded.clear();
			End();
		}
	}

	F::D3DMaterials.EndBatch(pRenderContext);
	if (bUseStencil)
		pRenderContext->ClearBuffers(false, false, true);
}

void CModelStyle::RenderAngleOffset(IVModelRender* pModelRender, const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo)
{
	if (RenderMaterial(pState, pInfo, F::AngleOffset.aBones))
		return;

	static auto IVModelRender_DrawModelExecute = U::Hooks.Get("IVModelRender_DrawModelExecute");
	IVModelRender_DrawModelExecute->As<DrawModelExecuteFn>()(pModelRender, pState, pInfo, F::AngleOffset.aBones);
}

void CModelStyle::RenderHandler(IVModelRender* pModelRender, const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, matrix3x4* pBoneToWorld)
{
	if (m_bActiveSingleDraw)
	{
		RenderActiveModel(pModelRender, pState, pInfo, pBoneToWorld);
		return;
	}

	if (!m_iFlags)
	{
		if (!pBoneToWorld)
			return;
		if (RenderMaterial(pState, pInfo, pBoneToWorld))
			return;

		static auto IVModelRender_DrawModelExecute = U::Hooks.Get("IVModelRender_DrawModelExecute");
		IVModelRender_DrawModelExecute->As<DrawModelExecuteFn>()(pModelRender, pState, pInfo, pBoneToWorld);
	}
	else
	{
		if (pInfo.entity_index != I::EngineClient->GetLocalPlayer())
			RenderRecordsModel(pModelRender, pState, pInfo, m_iFlags);
		else
			RenderAngleOffset(pModelRender, pState, pInfo);
	}
}

bool CModelStyle::RenderMaterial(const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, matrix3x4* pBoneToWorld)
{
	if (!m_bRendering || !m_tCurrentMaterial.iEffect)
		return false;

	auto tMaterial = m_tCurrentMaterial;
	tMaterial.tColor.a = static_cast<byte>(std::clamp(I::RenderView->GetBlend(), 0.f, 1.f) * 255.f);
	if (m_pActiveRenderContext)
	{
		const int iCull = m_bViewmodelMaterial ? m_iViewmodelCullOverride : m_iCurrentCullOverride;
		CD3DMaterials::GeometryRef pGeometry;
		CD3DMaterials::PoseRef pPoses;
		bool bNeedsFallback = false;
		if (!F::D3DMaterials.PrepareGeometry(pState, pInfo, pGeometry, bNeedsFallback)
			|| !F::D3DMaterials.PreparePoses(pGeometry, pBoneToWorld, pPoses))
			return false;

		const bool bUseStencil = !m_bViewmodelMaterial && m_iActiveStencilRef != 0;
		const D3DStencilState_t stState = MakeD3DStencil(bUseStencil, m_bOccludedMaterial, m_iActiveStencilRef, m_bCurrentBlockOccluded);

		if (bNeedsFallback)
		{
			static auto IVModelRender_DrawModelExecute = U::Hooks.Get("IVModelRender_DrawModelExecute");
			auto fOriginal = IVModelRender_DrawModelExecute ? IVModelRender_DrawModelExecute->As<DrawModelExecuteFn>() : nullptr;
			if (!fOriginal || !I::ModelRender)
				return false;
			F::D3DMaterials.FlushBatch(m_pActiveRenderContext);
			ForceMaterialOverride(nullptr);
			if (bUseStencil)
				ConfigureSourceStencil(m_pActiveRenderContext, m_bOccludedMaterial, m_iActiveStencilRef, m_bCurrentBlockOccluded);
			if (m_bOccludedMaterial && !m_bViewmodelMaterial)
			{
				m_pActiveRenderContext->OverrideDepthEnable(true, false);
				m_pActiveRenderContext->DepthRange(0.f, 0.2f);
			}
			fOriginal(I::ModelRender, pState, pInfo, pBoneToWorld);
			if (m_bOccludedMaterial && !m_bViewmodelMaterial)
			{
				m_pActiveRenderContext->DepthRange(0.f, 1.f);
				m_pActiveRenderContext->OverrideDepthEnable(false, false);
			}
			if (bUseStencil && m_bOccludedMaterial)
				m_pActiveRenderContext->SetStencilEnable(false);
		}
		return F::D3DMaterials.DrawPrepared(m_pActiveRenderContext, pGeometry, pPoses, tMaterial, m_bOccludedMaterial, iCull, bUseStencil ? &stState : nullptr, false);
	}
	return F::D3DMaterials.Draw(pState, pInfo, pBoneToWorld, tMaterial, m_bOccludedMaterial, m_bViewmodelMaterial);
}

template <typename FDraw>
bool CModelStyle::RenderViewmodelMaterial(IMatRenderContext* pRenderContext, const Group_t* pGroup, MaterialCullMode_t restore, FDraw fDraw)
{
	Begin();
	F::D3DMaterials.BeginBatch(pRenderContext);
	m_pActiveRenderContext = pRenderContext;
	m_bViewmodelMaterial = true;
	m_bOccludedMaterial = false;
	for (auto& [sName, tMaterial] : pGroup->m_tModelStyle.Visible)
	{
		auto pMaterial = F::Materials.GetMaterial(FNV1A::Hash32(sName.c_str()));

		m_tCurrentMaterial = tMaterial;
		bool bFlip = pMaterial && pMaterial->m_bInvertCull ? !G::FlipViewmodels : G::FlipViewmodels;
		m_iViewmodelCullOverride = bFlip ? 1 : 0;
		if (tMaterial.iEffect == 0)
			F::D3DMaterials.FlushBatch(pRenderContext);
		F::Materials.SetColor(pMaterial, tMaterial.tColor);
		ForceMaterialOverride(pMaterial ? pMaterial->m_pMaterial : nullptr);
		pRenderContext->CullMode(bFlip ? MATERIAL_CULLMODE_CW : MATERIAL_CULLMODE_CCW);

		m_bRendering = true;
		fDraw();
		m_bRendering = false;
	}
	F::D3DMaterials.EndBatch(pRenderContext);
	m_iViewmodelCullOverride = -1;
	m_pActiveRenderContext = nullptr;
	m_bViewmodelMaterial = false;
	pRenderContext->CullMode(restore);
	End();
	return true;
}

bool CModelStyle::RenderViewmodel(CBaseAnimating* rcx, int flags, int* iReturn)
{
	auto pGroup = F::Groups.GetGroup(rcx->IsValid() ? TargetsEnum::ViewmodelHands : TargetsEnum::ViewmodelWeapon, nullptr);
	if (!pGroup || !pGroup->m_tModelStyle(true))
		return false;

	auto pRenderContext = I::MaterialSystem->GetRenderContext();
	if (!pRenderContext)
		return false;
	const auto tContext = std::unique_ptr<IMatRenderContext, void(*)(IMatRenderContext*)>(pRenderContext, [](auto p) { p->Release(); });

	static auto CBaseAnimating_InternalDrawModel = U::Hooks.Get("CBaseAnimating_InternalDrawModel");
	return RenderViewmodelMaterial(pRenderContext, pGroup.get(), G::FlipViewmodels ? MATERIAL_CULLMODE_CW : MATERIAL_CULLMODE_CCW, [&]()
	{
		*iReturn = CBaseAnimating_InternalDrawModel->As<InternalDrawModelFn>()(rcx, flags);
	});
}

bool CModelStyle::RenderViewmodel(IVModelRender* pModelRender, const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, matrix3x4* pBoneToWorld)
{
	auto pGroup = F::Groups.GetGroup(TargetsEnum::ViewmodelWeapon, nullptr);
	if (!pGroup || !pGroup->m_tModelStyle(true))
		return false;

	auto pRenderContext = I::MaterialSystem->GetRenderContext();
	if (!pRenderContext)
		return false;
	const auto tContext = std::unique_ptr<IMatRenderContext, void(*)(IMatRenderContext*)>(pRenderContext, [](auto p) { p->Release(); });

	static auto IVModelRender_DrawModelExecute = U::Hooks.Get("IVModelRender_DrawModelExecute");
	return RenderViewmodelMaterial(pRenderContext, pGroup.get(), MATERIAL_CULLMODE_CCW, [&]()
	{
		if (!RenderMaterial(pState, pInfo, pBoneToWorld))
			IVModelRender_DrawModelExecute->As<DrawModelExecuteFn>()(pModelRender, pState, pInfo, pBoneToWorld);
	});
}
