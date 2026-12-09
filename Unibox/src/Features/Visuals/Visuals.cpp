#include "Visuals.h"
#include "../../Utils/Profiler/Profiler.h"

#include "../Simulation/ProjectileSimulation/ProjectileSimulation.h"
#include "../Aimbot/AimbotProjectile/AimbotProjectile.h"
#include "../Aimbot/Aimbot.h"
#include "CameraWindow/CameraWindow.h"
#include "Groups/Groups.h"
#include "Materials/Materials.h"
#include "Chams/Chams.h"
#include "../Backtrack/Backtrack.h"
#include "../Spectate/Spectate.h"
#include "../CritHack/CritHack.h"
#include "../Ticks/Ticks.h"
#include "FakeAngle/FakeAngle.h"
#include "../World/World.h"
#include "../ImGui/IndicatorPanel.h"


enum ECritBoostUpdateType { kCritBoost_Ignore, kCritBoost_ForceRefresh };

void RenderBacktrackModel(IVModelRender* pModelRender, const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, int iFlags)
{
	auto pEntityBase = I::ClientEntityList->GetClientEntity(pInfo.entity_index);
	if (!pEntityBase)
		return;

	auto pEntity = pEntityBase->As<CTFPlayer>();
	if (!pEntity || !pEntity->IsPlayer())
		return;

	static thread_local std::vector<TickRecord*> vRecords;
	F::Backtrack.GetValidRecords(pEntity, vRecords);
	if (vRecords.empty())
		return;

	float flOriginalBlend = I::RenderView->GetBlend();
	auto fDrawModel = [&](Vec3& vOrigin, matrix3x4* pBoneToWorld, float flBlend)
		{
			if (!pBoneToWorld || !SDK::IsOnScreen(pEntity, vOrigin))
				return;

			I::RenderView->SetBlend(flBlend * flOriginalBlend);
			if (F::Chams.RenderMaterial(pState, pInfo, pBoneToWorld))
				return;

			static auto IVModelRender_DrawModelExecute = U::Hooks.Get("IVModelRender_DrawModelExecute");
			IVModelRender_DrawModelExecute->As<DrawModelExecuteFn>()(pModelRender, pState, pInfo, pBoneToWorld);
		};

	Vector vEntityOrigin = pEntity->GetAbsOrigin();
	if (!(iFlags & (BacktrackEnum::Last | BacktrackEnum::First)))
	{
		for (auto pRecord : vRecords)
		{
			if (float flBlend = Math::RemapVal(vEntityOrigin.DistToSqr(pRecord->m_vOrigin), 1.f, 576.f, 0.f, 1.f))
				fDrawModel(pRecord->m_vOrigin, pRecord->GetRenderBones(), flBlend);
		}
	}
	else
	{
		if (iFlags & BacktrackEnum::Last)
		{
			auto pRecord = vRecords.back();
			if (float flBlend = Math::RemapVal(vEntityOrigin.DistToSqr(pRecord->m_vOrigin), 1.f, 576.f, 0.f, 1.f))
				fDrawModel(pRecord->m_vOrigin, pRecord->GetRenderBones(), flBlend);
		}
		if (iFlags & BacktrackEnum::First)
		{
			auto pRecord = vRecords.front();
			if (float flBlend = Math::RemapVal(vEntityOrigin.DistToSqr(pRecord->m_vOrigin), 1.f, 576.f, 0.f, 1.f))
				fDrawModel(pRecord->m_vOrigin, pRecord->GetRenderBones(), flBlend);
		}
	}

	I::RenderView->SetBlend(flOriginalBlend);
}

void RenderBacktrackChams(IVModelRender* pModelRender, const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, int iFlags, const std::vector<CChams::ActiveLayer_t>& vVisible, const std::vector<CChams::ActiveLayer_t>& vOccluded, IMatRenderContext* pRenderContext, int iStencilRef, int iPhase, std::vector<CChams::PendingD3DOccluded_t>* pPendingOccluded, bool* pNeedsPhase2Fallback)
{
	auto pEntityBase = I::ClientEntityList->GetClientEntity(pInfo.entity_index);
	if (!pEntityBase)
		return;

	auto pEntity = pEntityBase->As<CTFPlayer>();
	if (!pEntity || !pEntity->IsPlayer())
		return;

	static thread_local std::vector<TickRecord*> vRecords;
	F::Backtrack.GetValidRecords(pEntity, vRecords);
	if (vRecords.empty())
		return;

	struct BtDrawEntry_t
	{
		matrix3x4* m_pBones = nullptr;
		float m_flBlend = 0.f;
		CD3DMaterials::PoseRef m_pPose;
	};
	static thread_local std::vector<BtDrawEntry_t> vEntries;
	vEntries.clear();

	const Vector vEntityOrigin = pEntity->GetAbsOrigin();
	auto fPushRecord = [&](TickRecord* pRecord)
		{
			matrix3x4* pBones = pRecord->GetRenderBones();
			const float flBlend = Math::RemapVal(vEntityOrigin.DistToSqr(pRecord->m_vOrigin), 1.f, 576.f, 0.f, 1.f);
			if (!pBones || !flBlend || !SDK::IsOnScreen(pEntity, pRecord->m_vOrigin))
				return;
			vEntries.push_back({ pBones, flBlend, {} });
		};

	if (!(iFlags & (BacktrackEnum::Last | BacktrackEnum::First)))
	{
		vEntries.reserve(vRecords.size());
		for (auto pRecord : vRecords)
			fPushRecord(pRecord);
	}
	else
	{
		if (iFlags & BacktrackEnum::Last)
			fPushRecord(vRecords.back());
		if (iFlags & BacktrackEnum::First)
			fPushRecord(vRecords.front());
	}
	if (vEntries.empty())
		return;

	const bool bTwoModel = iStencilRef != 0;
	IMaterial* pInitialMaterial = nullptr;
	OverrideType_t eInitialOverride = OVERRIDE_NORMAL;
	I::ModelRender->GetMaterialOverride(&pInitialMaterial, &eInitialOverride);

	bool bNeedD3D = I::MaterialSystem->GetRenderBackend() == RENDER_BACKEND_D3D9;
	if (bNeedD3D)
	{
		bool bAnyD3D = iPhase == 1 && pPendingOccluded != nullptr;
		if (!bAnyD3D)
		{
			const auto& vActive = iPhase == 1 ? vVisible : vOccluded;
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
	bool bNeedsFallback = false;
	bool bGeomOk = bNeedD3D && F::D3DMaterials.PrepareGeometry(pState, pInfo, pGeometry, bNeedsFallback);
	if (bGeomOk)
	{
		for (auto& tEntry : vEntries)
		{
			if (!F::D3DMaterials.PreparePoses(pGeometry, tEntry.m_pBones, tEntry.m_pPose))
			{
				bGeomOk = false;
				break;
			}
		}
	}

	static auto IVModelRender_DrawModelExecute = U::Hooks.Get("IVModelRender_DrawModelExecute");
	auto fOriginalDME = IVModelRender_DrawModelExecute ? IVModelRender_DrawModelExecute->As<DrawModelExecuteFn>() : nullptr;
	const bool bCanUseD3D = bGeomOk && !bNeedsFallback;

	auto fDrawSourceRecordList = [&](const CChams::ActiveLayer_t& tLayer, bool bOccluded)
		{
			if (!fOriginalDME)
				return;
			F::D3DMaterials.FlushBatch(pRenderContext);
			if (bTwoModel)
				CChams::ConfigureSourceStencil(pRenderContext, bOccluded, iStencilRef, tLayer.m_bBlockOccluded);
			if (bOccluded)
			{
				pRenderContext->OverrideDepthEnable(true, false);
				pRenderContext->DepthRange(0.f, 0.2f);
			}
			F::Materials.SetColor(tLayer.m_pMaterial, tLayer.m_tMaterial.tColor);
			I::ModelRender->ForcedMaterialOverride(
				tLayer.m_pMaterial ? tLayer.m_pMaterial->m_pMaterial : pInitialMaterial,
				tLayer.m_pMaterial ? OVERRIDE_NORMAL : eInitialOverride);
			if (tLayer.m_bInvertCull)
				pRenderContext->CullMode(MATERIAL_CULLMODE_CW);

			const float flOrigBlend = tLayer.m_tMaterial.tColor.a / 255.f;
			for (const auto& tEntry : vEntries)
			{
				I::RenderView->SetBlend(tEntry.m_flBlend * flOrigBlend);
				fOriginalDME(pModelRender, pState, pInfo, tEntry.m_pBones);
			}
			I::RenderView->SetBlend(flOrigBlend);

			if (tLayer.m_bInvertCull)
				pRenderContext->CullMode(MATERIAL_CULLMODE_CCW);
			if (bOccluded)
			{
				pRenderContext->DepthRange(0.f, 1.f);
				pRenderContext->OverrideDepthEnable(false, false);
			}
			if (bTwoModel)
				pRenderContext->SetStencilEnable(false);
		};

	if (iPhase == 1)
	{
		bool bHasSolidD3DVisible = false;
		for (const auto& tLayer : vVisible)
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
				D3DStencilState_t stMask = CChams::MakeD3DStencil(true, false, iStencilRef);
				ChamsMaterial_t tDummy = {};
				tDummy.iEffect = 1;
				for (const auto& tEntry : vEntries)
					F::D3DMaterials.DrawPrepared(pRenderContext, pGeometry, tEntry.m_pPose, tDummy, false, 0, &stMask, true);
			}
			else if (fOriginalDME)
			{
				F::D3DMaterials.FlushBatch(pRenderContext);
				CChams::ConfigureSourceStencil(pRenderContext, false, iStencilRef);
				if (auto pMask = F::Materials.GetMaterial(FNV1A::Hash32Const("None")); pMask && pMask->m_pMaterial)
				{
					pRenderContext->OverrideColorWriteEnable(true, false);
					pRenderContext->OverrideAlphaWriteEnable(true, false);
					I::RenderView->SetBlend(1.f);
					I::ModelRender->ForcedMaterialOverride(pMask->m_pMaterial);
					for (const auto& tEntry : vEntries)
						fOriginalDME(pModelRender, pState, pInfo, tEntry.m_pBones);
					pRenderContext->OverrideColorWriteEnable(false, false);
					pRenderContext->OverrideAlphaWriteEnable(false, false);
				}
				pRenderContext->SetStencilEnable(false);
			}
		}

		for (const auto& tLayer : vVisible)
		{
			if (tLayer.m_tMaterial.iEffect != 0 && bGeomOk)
			{
				D3DStencilState_t stVisible = CChams::MakeD3DStencil(bTwoModel, false, iStencilRef, tLayer.m_bBlockOccluded);
				const float flBaseAlpha = tLayer.m_tMaterial.tColor.a / 255.f;
				for (const auto& tEntry : vEntries)
				{
					ChamsMaterial_t tMat = tLayer.m_tMaterial;
					tMat.tColor.a = static_cast<byte>(std::clamp(tEntry.m_flBlend * flBaseAlpha, 0.f, 1.f) * 255.f);
					if (bNeedsFallback && fOriginalDME)
					{
						F::D3DMaterials.FlushBatch(pRenderContext);
						if (bTwoModel)
							CChams::ConfigureSourceStencil(pRenderContext, false, iStencilRef, tLayer.m_bBlockOccluded);
						I::ModelRender->ForcedMaterialOverride(pInitialMaterial, eInitialOverride);
						fOriginalDME(pModelRender, pState, pInfo, tEntry.m_pBones);
						if (bTwoModel)
							pRenderContext->SetStencilEnable(false);
					}
					F::D3DMaterials.DrawPrepared(pRenderContext, pGeometry, tEntry.m_pPose, tMat, false, tLayer.m_bInvertCull ? 1 : 0, bTwoModel ? &stVisible : nullptr, false);
				}
			}
			else
				fDrawSourceRecordList(tLayer, false);
		}

		if (!vOccluded.empty())
		{
			if (bCanUseD3D && pPendingOccluded)
			{
				CChams::PendingD3DOccluded_t tPending;
				tPending.m_pGeometry = pGeometry;
				tPending.m_bScaleAlpha = true;
				tPending.m_vPoses.reserve(vEntries.size());
				for (const auto& tEntry : vEntries)
					tPending.m_vPoses.push_back({ tEntry.m_pPose, tEntry.m_flBlend });
				pPendingOccluded->push_back(std::move(tPending));
			}
			else if (pNeedsPhase2Fallback)
				*pNeedsPhase2Fallback = true;
		}
		I::ModelRender->ForcedMaterialOverride(pInitialMaterial, eInitialOverride);
		return;
	}

	for (const auto& tLayer : vOccluded)
	{
		if (tLayer.m_tMaterial.iEffect != 0 && bGeomOk)
		{
			D3DStencilState_t stOccluded = CChams::MakeD3DStencil(bTwoModel, true, iStencilRef);
			const float flBaseAlpha = tLayer.m_tMaterial.tColor.a / 255.f;
			for (const auto& tEntry : vEntries)
			{
				ChamsMaterial_t tMat = tLayer.m_tMaterial;
				tMat.tColor.a = static_cast<byte>(std::clamp(tEntry.m_flBlend * flBaseAlpha, 0.f, 1.f) * 255.f);
				if (bNeedsFallback && fOriginalDME)
				{
					F::D3DMaterials.FlushBatch(pRenderContext);
					if (bTwoModel)
						CChams::ConfigureSourceStencil(pRenderContext, true, iStencilRef);
					pRenderContext->OverrideDepthEnable(true, false);
					pRenderContext->DepthRange(0.f, 0.2f);
					I::ModelRender->ForcedMaterialOverride(pInitialMaterial, eInitialOverride);
					fOriginalDME(pModelRender, pState, pInfo, tEntry.m_pBones);
					pRenderContext->DepthRange(0.f, 1.f);
					pRenderContext->OverrideDepthEnable(false, false);
					if (bTwoModel)
						pRenderContext->SetStencilEnable(false);
				}
				F::D3DMaterials.DrawPrepared(pRenderContext, pGeometry, tEntry.m_pPose, tMat, true, tLayer.m_bInvertCull ? 1 : 0, bTwoModel ? &stOccluded : nullptr, false);
			}
		}
		else
			fDrawSourceRecordList(tLayer, true);
	}
	I::ModelRender->ForcedMaterialOverride(pInitialMaterial, eInitialOverride);
}

static std::vector<Vec3> SplashTrace(Vec3 vOrigin, float flRadius, Vec3 vNormal = { 0, 0, 1 }, bool bTrace = true, int iSegments = 100)
{
	if (!flRadius)
		return {};

	Vec3 vAngles = Math::VectorAngles(vNormal);
	Vec3 vRight, vUp; Math::AngleVectors(vAngles, nullptr, &vRight, &vUp);

	std::vector<Vec3> vPoints = {};
	vPoints.reserve(iSegments + 1);
	for (float i = 0.f; i < iSegments; i++)
	{
		Vec3 vPoint = vOrigin + (vRight * cos(2 * Math::PI * i / iSegments) + vUp * sin(2 * Math::PI * i / iSegments)) * flRadius;
		if (bTrace)
		{
			CGameTrace trace = {};
			CTraceFilterWorldAndPropsOnly filter = {};
			SDK::Trace(vOrigin, vPoint, MASK_SHOT, &filter, &trace);
			vPoint = trace.endpos;
		}
		vPoints.push_back(vPoint);
	}
	vPoints.push_back(vPoints.front());

	return vPoints;
}

static bool IsBoundsInView(const Vec3& vMins, const Vec3& vMaxs, const VMatrix& mWorldToProjection)
{
	float flWScale = 0.f;
	for (int i = 0; i < 4; i++)
	{
		for (int j = 0; j < 4; j++)
			if (!std::isfinite(mWorldToProjection[i][j]))
				return true;
		flWScale += std::fabs(mWorldToProjection[3][i]);
	}
	if (flWScale < 1e-6f)
		return true;

	auto fMaxPlane = [&](float a, float b, float c, float d)
	{
		const float x = a >= 0.f ? vMaxs.x : vMins.x;
		const float y = b >= 0.f ? vMaxs.y : vMins.y;
		const float z = c >= 0.f ? vMaxs.z : vMins.z;
		return a * x + b * y + c * z + d;
	};

	auto fOutsidePlane = [&](int iRow, float flSign)
	{
		const float a = mWorldToProjection[3][0] + mWorldToProjection[iRow][0] * flSign;
		const float b = mWorldToProjection[3][1] + mWorldToProjection[iRow][1] * flSign;
		const float c = mWorldToProjection[3][2] + mWorldToProjection[iRow][2] * flSign;
		const float d = mWorldToProjection[3][3] + mWorldToProjection[iRow][3] * flSign;
		const float flMax = fMaxPlane(a, b, c, d);
		return std::isfinite(flMax) && flMax < 0.f;
	};

	if (fOutsidePlane(0, 1.f) || fOutsidePlane(0, -1.f)
		|| fOutsidePlane(1, 1.f) || fOutsidePlane(1, -1.f))
		return false;

	const float flMaxW = fMaxPlane(mWorldToProjection[3][0], mWorldToProjection[3][1],
		mWorldToProjection[3][2], mWorldToProjection[3][3] - 0.001f);
	return !std::isfinite(flMaxW) || flMaxW >= 0.f;
}

void CVisuals::ProjectileTrace(CTFPlayer* pPlayer, CTFWeaponBase* pWeapon, const bool bInterp)
{
	if (bInterp)
		F::CameraWindow.m_bShouldDraw = false;
	
	if (bInterp
		? !Vars::Visuals::Simulation::TrajectoryPath.Value && !Vars::Visuals::Simulation::ProjectileCamera.Value && !(Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Enabled)
		: !Vars::Visuals::Simulation::ShotPath.Value)
		return;

	PROJ_FRAME(bInterp ? "Visuals.Trajectory" : "Visuals.ShotPath", pWeapon ? pWeapon->GetWeaponID() : -1);

	Vec3 vAngles = bInterp ? I::EngineClient->GetViewAngles() : G::CurrentUserCmd->viewangles;
	int iFlags = bInterp ? ProjSimEnum::Redirect | ProjSimEnum::InitCheck | ProjSimEnum::Interp : ProjSimEnum::Redirect | ProjSimEnum::InitCheck;
	if (F::Spectate.HasTarget() && bInterp && pPlayer && pPlayer->m_hObserverTarget())
	{
		bool bThirdperson = pPlayer->m_iObserverMode() != OBS_MODE_FIRSTPERSON;
		pPlayer = pPlayer->m_hObserverTarget()->As<CTFPlayer>();
		if (!pPlayer || pPlayer->IsDormant())
			return;

		pWeapon = pPlayer->m_hActiveWeapon()->As<CTFWeaponBase>();
		if (!pWeapon || pWeapon->GetWeaponID() == TF_WEAPON_FLAMETHROWER)
			return;

		pPlayer->m_vecViewOffset() = pPlayer->GetViewOffset();
		if (bThirdperson)
			vAngles = pPlayer->GetEyeAngles();
	}
	else if (!pPlayer || !pWeapon || pWeapon->GetWeaponID() == TF_WEAPON_FLAMETHROWER)
		return;

	ProjectileInfo tProjInfo = {};
	if (!F::ProjSim.GetInfo(pPlayer, pWeapon, vAngles, tProjInfo, iFlags, (bInterp && Vars::Aimbot::Projectile::AutoRelease.Value) ? Vars::Aimbot::Projectile::AutoRelease.Value / 100 : -1.f)
		|| !F::ProjSim.Initialize(tProjInfo))
		return;

	CGameTrace trace = {};
	CBaseEntity* pSkip = tProjInfo.m_uType == FNV1A::Hash32Const("models/buildables/sentry3_rockets.mdl") ? tProjInfo.m_pOwner->GetObjectOfType(OBJ_SENTRYGUN)->As<CBaseEntity>() : tProjInfo.m_pOwner;
	CTraceFilterCollideable filter(pSkip);

	int nMask = MASK_SOLID;
	F::ProjSim.SetupTrace(filter, nMask, pWeapon, 0, bInterp);
	Vec3* pNormal = nullptr;

	SDK::TraceHull(F::ProjSim.GetOrigin(), F::ProjSim.GetOrigin(), -tProjInfo.m_vHull, tProjInfo.m_vHull, nMask, &filter, &trace);
	if (trace.startsolid)
		return;

	int iTicks = TIME_TO_TICKS(std::min(tProjInfo.m_flLifetime, 10.f));

	Vec3 vNew = F::ProjSim.GetOrigin();
	for (int n = 1; n <= iTicks; n++)
	{
		F::ProjSim.RunTick(tProjInfo);

		Vec3 vOld = vNew; vNew = F::ProjSim.GetOrigin();
		SDK::TraceHull(vOld, vNew, -tProjInfo.m_vHull, tProjInfo.m_vHull, nMask, &filter, &trace);
		F::ProjSim.SetupTrace(filter, nMask, pWeapon, n, bInterp);
		if (trace.DidHit())
		{
			pNormal = &trace.plane.normal;
			break;
		}
	}
	if (tProjInfo.m_vPath.empty())
		return;

	tProjInfo.m_vPath.push_back(trace.endpos);

	float flRadius = 0.f;
	Vec3 vEndPos = trace.endpos;
	if (Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Enabled)
	{
		switch (pWeapon->GetWeaponID())
		{
		case TF_WEAPON_ROCKETLAUNCHER:
		case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
		case TF_WEAPON_PARTICLE_CANNON:
		case TF_WEAPON_LASER_POINTER:
			if (Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Rockets)
				flRadius = TF_ROCKET_RADIUS;
			break;
		case TF_WEAPON_PIPEBOMBLAUNCHER:
			if (Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Stickies)
				flRadius = TF_ROCKET_RADIUS;
			break;
		case TF_WEAPON_GRENADELAUNCHER:
			if (Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Pipes)
				flRadius = TF_ROCKET_RADIUS;
			break;
		case TF_WEAPON_FLAREGUN:
		case TF_WEAPON_FLAREGUN_REVENGE:
			if (Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Flares && pWeapon->As<CTFFlareGun>()->GetFlareGunType() == FLAREGUN_SCORCHSHOT)
				flRadius = TF_FLARE_DET_RADIUS;
		}

		if (flRadius)
		{
			flRadius = SDK::AttribHookValue(flRadius, "mult_explosion_radius", pWeapon);
			switch (pWeapon->GetWeaponID())
			{
			case TF_WEAPON_ROCKETLAUNCHER:
			case TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT:
			case TF_WEAPON_PARTICLE_CANNON:
				if (pPlayer->InCond(TF_COND_BLASTJUMPING) && SDK::AttribHookValue(1.f, "rocketjump_attackrate_bonus", pWeapon) != 1.f)
					flRadius *= 0.8f;
				if (pNormal)
					vEndPos += *pNormal;
			}
		}
	}

	if (bInterp)
	{
		float flDistanceSqr = powf(500.f, 2);
		if (Vars::Visuals::Simulation::ProjectileCamera.Value && !I::EngineVGui->IsGameUIVisible() && pPlayer->m_vecOrigin().DistToSqr(trace.endpos) > flDistanceSqr)
		{
			CGameTrace cameraTrace = {};

			auto vAngles = Math::CalcAngle(trace.startpos, trace.endpos);
			Vec3 vForward; Math::AngleVectors(vAngles, &vForward);
			SDK::Trace(trace.endpos, trace.endpos - vForward * 500.f, MASK_SOLID, &filter, &cameraTrace);

			F::CameraWindow.m_bShouldDraw = true;
			F::CameraWindow.m_vCameraOrigin = cameraTrace.endpos;
			F::CameraWindow.m_vCameraAngles = vAngles;
		}

		if (Vars::Visuals::Simulation::TrajectoryPath.Value)
		{
			H::Draw.RenderPath(tProjInfo.m_vPath, Vars::Colors::TrajectoryPathIgnoreZ.Value, false, Vars::Visuals::Simulation::TrajectoryPath.Value);
			H::Draw.RenderPath(tProjInfo.m_vPath, Vars::Colors::TrajectoryPath.Value, true, Vars::Visuals::Simulation::TrajectoryPath.Value);

			if (Vars::Visuals::Simulation::Box.Value && pNormal)
			{
				const float flSize = std::max(tProjInfo.m_vHull.Min(), 1.f);
				const Vec3 vSize = { 1.f, flSize, flSize };
				Vec3 vAngles = Math::VectorAngles(*pNormal);

				H::Draw.RenderWireframeBox(trace.endpos, -vSize, vSize, vAngles, Vars::Colors::TrajectoryPathIgnoreZ.Value);
				H::Draw.RenderWireframeBox(trace.endpos, -vSize, vSize, vAngles, Vars::Colors::TrajectoryPath.Value, true);
			}
		}

		if (flRadius)
		{
			if (!(Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Sphere))
			{
				auto vPoints = SplashTrace(vEndPos, flRadius, pNormal ? *pNormal : Vec3(0, 0, 1), Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Trace);
				H::Draw.RenderPath(vPoints, Vars::Colors::SplashRadiusIgnoreZ.Value, false, Vars::Visuals::Path::StyleEnum::Line);
				H::Draw.RenderPath(vPoints, Vars::Colors::SplashRadius.Value, true, Vars::Visuals::Path::StyleEnum::Line);
			}
			else
			{
				H::Draw.RenderSphere(vEndPos, flRadius, 36, 36, Vars::Colors::SplashRadiusIgnoreZ.Value);
				H::Draw.RenderSphere(vEndPos, flRadius, 36, 36, Vars::Colors::SplashRadius.Value, true);
			}
		}
	}
	else if (Vars::Visuals::Simulation::ShotPath.Value)
	{
		G::BoxStorage.clear();
		G::PathStorage.clear();

		if (Vars::Colors::ShotPathIgnoreZ.Value.a)
			G::PathStorage.emplace_back(tProjInfo.m_vPath, -float(tProjInfo.m_vPath.size()) - TIME_TO_TICKS(F::Backtrack.GetReal()), Vars::Colors::ShotPathIgnoreZ.Value, Vars::Visuals::Simulation::ShotPath.Value);
		if (Vars::Colors::ShotPath.Value.a)
			G::PathStorage.emplace_back(tProjInfo.m_vPath, -float(tProjInfo.m_vPath.size()) - TIME_TO_TICKS(F::Backtrack.GetReal()), Vars::Colors::ShotPath.Value, Vars::Visuals::Simulation::ShotPath.Value, true);

		if (Vars::Visuals::Simulation::Box.Value && pNormal)
		{
			const float flSize = std::max(tProjInfo.m_vHull.x, 1.f);
			const Vec3 vSize = { 1.f, flSize, flSize };
			Vec3 vAngles = Math::VectorAngles(*pNormal);

			if (Vars::Colors::ShotPathIgnoreZ.Value.a)
				G::BoxStorage.emplace_back(trace.endpos, -vSize, vSize, vAngles, I::GlobalVars->curtime + TICKS_TO_TIME(tProjInfo.m_vPath.size()) + F::Backtrack.GetReal(), Vars::Colors::ShotPathIgnoreZ.Value, Color_t(0, 0, 0, 0));
			if (Vars::Colors::ShotPath.Value.a)
				G::BoxStorage.emplace_back(trace.endpos, -vSize, vSize, vAngles, I::GlobalVars->curtime + TICKS_TO_TIME(tProjInfo.m_vPath.size()) + F::Backtrack.GetReal(), Vars::Colors::ShotPath.Value, Color_t(0, 0, 0, 0), true);
		}

		if (flRadius)
		{
			if (!(Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Sphere))
			{
				std::vector<Vec3> vPoints = SplashTrace(vEndPos, flRadius, pNormal ? *pNormal : Vec3(0, 0, 1), Vars::Visuals::Simulation::SplashRadius.Value & Vars::Visuals::Simulation::SplashRadiusEnum::Trace);
				if (Vars::Colors::SplashRadiusIgnoreZ.Value.a)
					G::PathStorage.emplace_back(vPoints, I::GlobalVars->curtime + TICKS_TO_TIME(tProjInfo.m_vPath.size()) + F::Backtrack.GetReal(), Vars::Colors::SplashRadiusIgnoreZ.Value, Vars::Visuals::Path::StyleEnum::Line);
				if (Vars::Colors::SplashRadius.Value.a)
					G::PathStorage.emplace_back(vPoints, I::GlobalVars->curtime + TICKS_TO_TIME(tProjInfo.m_vPath.size()) + F::Backtrack.GetReal(), Vars::Colors::SplashRadius.Value, Vars::Visuals::Path::StyleEnum::Line, true);
			}
			else
			{
				if (Vars::Colors::SplashRadiusIgnoreZ.Value.a)
					G::SphereStorage.emplace_back(vEndPos, flRadius, 36, 36, I::GlobalVars->curtime + TICKS_TO_TIME(tProjInfo.m_vPath.size()) + F::Backtrack.GetReal(), Color_t(), Vars::Colors::SplashRadiusIgnoreZ.Value);
				if (Vars::Colors::SplashRadius.Value.a)
					G::SphereStorage.emplace_back(vEndPos, flRadius, 36, 36, I::GlobalVars->curtime + TICKS_TO_TIME(tProjInfo.m_vPath.size()) + F::Backtrack.GetReal(), Color_t(), Vars::Colors::SplashRadius.Value, true);
			}
		}
	}
}

void CVisuals::SpyCamera(CTFPlayer* pLocal)
{
	F::CameraWindow.m_bShouldDrawSpy = false;
	F::CameraWindow.m_pSpyTarget = nullptr;

	if (!Vars::Visuals::Simulation::SpyCamera.Value || !pLocal || !pLocal->IsAlive() || I::EngineVGui->IsGameUIVisible())
		return;

	CTFPlayer* pClosest = nullptr;
	float flBest = FLT_MAX;
	const Vec3 vLocalPos = pLocal->GetAbsOrigin();
	for (int n = 1; n <= I::EngineClient->GetMaxClients(); n++)
	{
		auto pPlayer = I::ClientEntityList->GetClientEntity(n)->As<CTFPlayer>();
		if (!pPlayer || pPlayer->IsDormant() || !pPlayer->IsAlive() || pPlayer->IsAGhost()
			|| pPlayer->m_iClass() != TF_CLASS_SPY || pPlayer->m_iTeamNum() == pLocal->m_iTeamNum())
			continue;

		const float flDist = pPlayer->GetAbsOrigin().DistToSqr(vLocalPos);
		if (flDist < flBest)
		{
			flBest = flDist;
			pClosest = pPlayer;
		}
	}
	if (!pClosest)
		return;

	F::CameraWindow.m_bShouldDrawSpy = true;
	F::CameraWindow.m_vSpyOrigin = pClosest->GetShootPos();
	F::CameraWindow.m_vSpyAngles = pClosest->GetEyeAngles();
	F::CameraWindow.m_pSpyTarget = pClosest;
}

void CVisuals::DrawPickupTimers()
{
	if (!F::Groups.GroupsActive())
		return;

	for (auto it = m_vPickups.begin(); it != m_vPickups.end();)
	{
		auto& tPickup = *it;

		auto pGroup = F::Groups.GetGroup(tPickup.m_iType, nullptr);
		float flTime = tPickup.m_flTime - I::GlobalVars->curtime;
			if (!pGroup || !pGroup->m_bPickupTimer || flTime < 0.f)
		{
			it = m_vPickups.erase(it);
			continue;
		}

		Vec3 vScreen;
		if (SDK::W2S(tPickup.m_vLocation, vScreen))
			H::Draw.StringOutlined(H::Fonts.GetFont(FONT_ESP), vScreen.x, vScreen.y, pGroup->m_tColor, Vars::Menu::Theme::Background.Value, ALIGN_CENTER, std::format("{:.1f}s", flTime).c_str());

		it++;
	}
}

static bool StoreTriggerBrushSurfaces(TriggerData_t& tTrigger)
{
	return SDK::BuildTriggerGeometry(tTrigger);
}
static bool ShouldShowTrigger(TriggerTypeEnum::TriggerTypeEnum eType)
{
	switch (eType)
	{
	case TriggerTypeEnum::Hurt:
		return Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::Hurt;
	case TriggerTypeEnum::Ignite:
		return Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::Ignite;
	case TriggerTypeEnum::Push:
		return Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::Push;
	case TriggerTypeEnum::Regenerate:
		return Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::Regenerate;
	case TriggerTypeEnum::RespawnRoom:
		return Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::RespawnRoom;
	case TriggerTypeEnum::CaptureArea:
		return Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::CaptureArea;
	case TriggerTypeEnum::Catapult:
		return Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::Catapult;
	case TriggerTypeEnum::ApplyImpulse:
		return Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::ApplyImpulse;
	default:
		break;
	}
	return false;
}
static Color_t GetTriggerColor(TriggerTypeEnum::TriggerTypeEnum eType)
{
	switch (eType)
	{
	case TriggerTypeEnum::Hurt:
		return Vars::Colors::HurtTrigger.Value;
	case TriggerTypeEnum::Ignite:
		return Vars::Colors::IgniteTrigger.Value;
	case TriggerTypeEnum::Push:
		return Vars::Colors::PushTrigger.Value;
	case TriggerTypeEnum::Regenerate:
		return Vars::Colors::RegenerateTrigger.Value;
	case TriggerTypeEnum::RespawnRoom:
		return Vars::Colors::RespawnRoomTrigger.Value;
	case TriggerTypeEnum::CaptureArea:
		return Vars::Colors::CaptureAreaTrigger.Value;
	case TriggerTypeEnum::Catapult:
		return Vars::Colors::CatapultTrigger.Value;
	case TriggerTypeEnum::ApplyImpulse:
		return Vars::Colors::ApplyImpulseTrigger.Value;
	default:
		break;
	}
	return Color_t();
}

void CVisuals::Triggers(CTFPlayer* pLocal)
{
	if (!Vars::Visuals::World::ShowTriggers.Value || G::TriggerStorage.empty())
		return;

	std::erase_if(G::TriggerStorage, [](auto& tTriggerData)
				  {
					  if (!tTriggerData.m_pModel)
						  return true;

					  if (tTriggerData.m_vBrushSurfaces.empty() && !StoreTriggerBrushSurfaces(tTriggerData))
						  return true;

					  return false;
				  });


	// Should fix rendering issues with huge amounts of triggers
	bool bRenderFar = G::TriggerStorage.size() < 20;
	static Vector vLocalOrigin;
	if (pLocal && pLocal->IsAlive())
		vLocalOrigin = pLocal->GetAbsOrigin();

	bool bIgnoreZ = Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::IgnoreZ;
	for (auto& tTrigger : G::TriggerStorage)
	{
		if (!ShouldShowTrigger(tTrigger.m_eType))
			continue;

		if (!bRenderFar && tTrigger.m_vCenter.DistTo(vLocalOrigin) >= 6000.f)
			continue;

		Color_t tColor = GetTriggerColor(tTrigger.m_eType);
		for (auto& tSurf : tTrigger.m_vBrushSurfaces)
		{
			if (!bRenderFar && tSurf.m_vCenter.DistTo(vLocalOrigin) >= 2000.f)
				continue;

			Vector& vStart = tSurf.m_vPoints.front();
			auto begin = tSurf.m_vPoints.begin() + 1;

			// Dont draw too much or else the game will crash
			bool bTooManyPoints = tSurf.m_vPoints.size() > 10;
			for (auto it = begin, next = it + 1; next != tSurf.m_vPoints.end(); it++, next++)
			{
				Vector& vPoint1 = *it, & vPoint2 = *next;
				H::Draw.RenderTriangle(vPoint1, vPoint2, vStart, tColor, !bIgnoreZ);

				if (!bTooManyPoints && Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::ShowSurfaceCenters)
				{
					if (it == begin)
					{
						auto vAngleToFirst = Math::CalcAngle(tSurf.m_vCenter, vPoint1);
						auto vRotatedFirst = tSurf.m_vCenter + Math::RotatePoint({ 50, 0, 0 }, {}, vAngleToFirst);
						H::Draw.RenderLine(tSurf.m_vCenter, vRotatedFirst, Vars::Colors::TriggerSurfaceCenter.Value, !bIgnoreZ);
					}
					auto vAngleTo = Math::CalcAngle(tSurf.m_vCenter, vPoint2);
					auto vRotated = tSurf.m_vCenter + Math::RotatePoint({ 50, 0, 0 }, {}, vAngleTo);
					H::Draw.RenderLine(tSurf.m_vCenter, vRotated, Vars::Colors::TriggerSurfaceCenter.Value, !bIgnoreZ);
				}
			}

			if (Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::ShowSurfaceCenters)
			{
				if (!bTooManyPoints)
				{
					auto vAngleTo = Math::CalcAngle(tSurf.m_vCenter, vStart);
					auto vRotated = tSurf.m_vCenter + Math::RotatePoint({ 50, 0, 0 }, {}, vAngleTo);
					H::Draw.RenderLine(tSurf.m_vCenter, vRotated, Vars::Colors::TriggerSurfaceCenter.Value, !bIgnoreZ);
				}
				H::Draw.RenderBox(tSurf.m_vCenter, Vector(-1.0f, -1.0f, -1.0f), Vector(1.0f, 1.0f, 1.0f), Vector(), Vars::Colors::TriggerSurfaceCenter.Value, !bIgnoreZ);
				H::Draw.RenderWireframeBox(tSurf.m_vCenter, Vector(-1.0f, -1.0f, -1.0f), Vector(1.0f, 1.0f, 1.0f), Vector(), Vars::Colors::TriggerSurfaceCenter.Value, !bIgnoreZ);
			}
		}
		if (Vars::Visuals::World::ShowTriggers.Value & Vars::Visuals::World::ShowTriggersEnum::ShowAngles &&
			(tTrigger.m_eType == TriggerTypeEnum::Push || tTrigger.m_eType == TriggerTypeEnum::Catapult || tTrigger.m_eType == TriggerTypeEnum::ApplyImpulse))
		{
			auto vRotated = tTrigger.m_vCenter + Math::RotatePoint({ 50, 0, 0 }, {}, tTrigger.m_vAngles);
			H::Draw.RenderLine(tTrigger.m_vCenter, vRotated, Vars::Colors::TriggerAngle.Value, !bIgnoreZ);
		}
	}
}

std::vector<DrawBox_t> CVisuals::GetHitboxes(matrix3x4* aBones, CBaseAnimating* pEntity, std::vector<int> vHitboxes, int iTarget)
{
	if (!Vars::Colors::BoneHitboxEdge.Value.a && !Vars::Colors::BoneHitboxFace.Value.a && !Vars::Colors::BoneHitboxEdgeIgnoreZ.Value.a && !Vars::Colors::BoneHitboxFaceIgnoreZ.Value.a
		&& !Vars::Colors::TargetHitboxEdge.Value.a && !Vars::Colors::TargetHitboxFace.Value.a && !Vars::Colors::TargetHitboxEdgeIgnoreZ.Value.a && !Vars::Colors::TargetHitboxFaceIgnoreZ.Value.a)
		return {};

	auto pSet = pEntity->GetAimHitboxSet();
	if (!pSet)
		return {};

	if (vHitboxes.empty())
	{
		vHitboxes.reserve(pSet->numhitboxes);
		for (int nHitbox = 0; nHitbox < pSet->numhitboxes; nHitbox++)
			vHitboxes.emplace_back(nHitbox);
	}

	std::vector<DrawBox_t> vBoxes = {};
	vBoxes.reserve(vHitboxes.size() * 2);

	for (int nHitbox : vHitboxes)
	{
		auto pBox = pSet->pHitbox(nHitbox);
		if (!pBox)
			continue;

		bool bTargeted = nHitbox == iTarget;
		Vec3 vAngle; Math::MatrixAngles(aBones[pBox->bone], vAngle);
		Vec3 vOrigin; Math::GetMatrixOrigin(aBones[pBox->bone], vOrigin);
		Vec3 vMins = pBox->bbmin * pEntity->m_flModelScale();
		Vec3 vMaxs = pBox->bbmax * pEntity->m_flModelScale();

		if (Vars::Debug::Info.Value)
		{
			float flBoneScale = Vars::Aimbot::Hitscan::BoneSizeMinimumScale.Value;
			float flBoneSubtract = Vars::Aimbot::Hitscan::BoneSizeSubtract.Value;

			if (F::AimbotGlobal.ShouldMultipoint(pEntity, nHitbox, Vars::Aimbot::Hitscan::MultipointHitboxes.Value))
				flBoneScale = std::max(flBoneScale, Vars::Aimbot::Hitscan::MultipointScale.Value / 100.f);

			vMins = (pBox->bbmin + flBoneSubtract / pEntity->m_flModelScale()) * flBoneScale * pEntity->m_flModelScale();
			vMaxs = (pBox->bbmax - flBoneSubtract / pEntity->m_flModelScale()) * flBoneScale * pEntity->m_flModelScale();
		}

		Color_t tEdge = bTargeted ? Vars::Colors::TargetHitboxEdgeIgnoreZ.Value : Vars::Colors::BoneHitboxEdgeIgnoreZ.Value;
		Color_t tFace = bTargeted ? Vars::Colors::TargetHitboxFaceIgnoreZ.Value : Vars::Colors::BoneHitboxFaceIgnoreZ.Value;
		if (tEdge.a || tFace.a)
			vBoxes.emplace_back(vOrigin, vMins, vMaxs, vAngle, I::GlobalVars->curtime + Vars::Visuals::Hitbox::DrawDuration.Value, tEdge, tFace);

		tEdge = bTargeted ? Vars::Colors::TargetHitboxEdge.Value : Vars::Colors::BoneHitboxEdge.Value;
		tFace = bTargeted ? Vars::Colors::TargetHitboxFace.Value : Vars::Colors::BoneHitboxFace.Value;
		if (tEdge.a || tFace.a)
			vBoxes.emplace_back(vOrigin, vMins, vMaxs, vAngle, I::GlobalVars->curtime + Vars::Visuals::Hitbox::DrawDuration.Value, tEdge, tFace, true);
	}

	return vBoxes;
}

void CVisuals::DrawEffects()
{
	PERF_SCOPE("Visuals.DrawEffects");
	auto is_finite_vec3 = [](const Vec3& v) -> bool
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	};

	auto has_sane_extents = [&](const Vec3& vMins, const Vec3& vMaxs) -> bool
	{
		if (!is_finite_vec3(vMins) || !is_finite_vec3(vMaxs))
			return false;

		const Vec3 vSize = vMaxs - vMins;
		return std::isfinite(vSize.x) && std::isfinite(vSize.y) && std::isfinite(vSize.z)
			&& fabsf(vSize.x) <= 16384.0f
			&& fabsf(vSize.y) <= 16384.0f
			&& fabsf(vSize.z) <= 16384.0f;
	};

	std::erase_if(G::LineStorage, [](const auto& tLine) { return tLine.m_flTime < I::GlobalVars->curtime; });
	std::erase_if(G::PathStorage, [](const auto& tPath) { return tPath.m_flTime >= 0.f && tPath.m_flTime < I::GlobalVars->curtime; });
	std::erase_if(G::BoxStorage, [](const auto& tBox) { return tBox.m_flTime < I::GlobalVars->curtime; });
	std::erase_if(G::SphereStorage, [](const auto& tSphere) { return tSphere.m_flTime < I::GlobalVars->curtime; });
	std::erase_if(G::SweptStorage, [](const auto& tSwept) { return tSwept.m_flTime < I::GlobalVars->curtime; });
	std::erase_if(G::TriangleStorage, [](const auto& tTriangle) { return tTriangle.m_flTime < I::GlobalVars->curtime; });

	for (auto& tLine : G::LineStorage)
	{
		if (tLine.m_flTime < I::GlobalVars->curtime)
			continue;
		if (!is_finite_vec3(tLine.m_paOrigin.first) || !is_finite_vec3(tLine.m_paOrigin.second))
			continue;

		H::Draw.RenderLine(tLine.m_paOrigin.first, tLine.m_paOrigin.second, tLine.m_tColor, tLine.m_bZBuffer);
	}
	for (auto& tPath : G::PathStorage)
	{
		bool bTimed = tPath.m_flTime < 0.f;
		if (!bTimed && tPath.m_flTime < I::GlobalVars->curtime)
			continue;

		bool bInvalidPath = false;
		for (const auto& vPoint : tPath.m_vPath)
		{
			if (!is_finite_vec3(vPoint))
			{
				bInvalidPath = true;
				break;
			}
		}
		if (bInvalidPath)
			continue;

		H::Draw.RenderPath(tPath.m_vPath, tPath.m_tColor, tPath.m_bZBuffer, tPath.m_iStyle, tPath.m_flTime);
	}
	for (auto& tBox : G::BoxStorage)
	{
		if (tBox.m_flTime < I::GlobalVars->curtime)
			continue;
		if (!is_finite_vec3(tBox.m_vOrigin) || !is_finite_vec3(tBox.m_vAngles) || !has_sane_extents(tBox.m_vMins, tBox.m_vMaxs))
			continue;

		H::Draw.RenderBox(tBox.m_vOrigin, tBox.m_vMins, tBox.m_vMaxs, tBox.m_vAngles, tBox.m_tColorFace, tBox.m_bZBuffer);
		H::Draw.RenderWireframeBox(tBox.m_vOrigin, tBox.m_vMins, tBox.m_vMaxs, tBox.m_vAngles, tBox.m_tColorEdge, tBox.m_bZBuffer);
	}
	for (auto& tSphere : G::SphereStorage)
	{
		if (tSphere.m_flTime < I::GlobalVars->curtime)
			continue;
		if (!is_finite_vec3(tSphere.m_vOrigin) || !std::isfinite(tSphere.m_flRadius) || tSphere.m_flRadius <= 0.0f || tSphere.m_flRadius > 8192.0f)
			continue;

		H::Draw.RenderSphere(tSphere.m_vOrigin, tSphere.m_flRadius, tSphere.m_nTheta, tSphere.m_nPhi, tSphere.m_tColorFace, tSphere.m_bZBuffer);
		H::Draw.RenderWireframeSphere(tSphere.m_vOrigin, tSphere.m_flRadius, tSphere.m_nTheta, tSphere.m_nPhi, tSphere.m_tColorEdge, tSphere.m_bZBuffer);
	}
	for (auto& tSwept : G::SweptStorage)
	{
		if (tSwept.m_flTime < I::GlobalVars->curtime)
			continue;
		if (!is_finite_vec3(tSwept.m_paOrigin.first) || !is_finite_vec3(tSwept.m_paOrigin.second) || !is_finite_vec3(tSwept.m_vAngles) || !has_sane_extents(tSwept.m_vMins, tSwept.m_vMaxs))
			continue;

		H::Draw.RenderWireframeSweptBox(tSwept.m_paOrigin.first, tSwept.m_paOrigin.second, tSwept.m_vMins, tSwept.m_vMaxs, tSwept.m_vAngles, tSwept.m_tColor, tSwept.m_bZBuffer);
	}
	for (auto& tTriangle : G::TriangleStorage)
	{
		if (tTriangle.m_flTime < I::GlobalVars->curtime)
			continue;

		H::Draw.RenderTriangle(tTriangle.m_aOrigin[0], tTriangle.m_aOrigin[1], tTriangle.m_aOrigin[2], tTriangle.m_tColor, tTriangle.m_bZBuffer);
	}
	for (auto& [tPath, _] :F::Aimbot.m_mRealPaths | std::views::values)
	{
		H::Draw.RenderPath(tPath.m_vPath, Vars::Colors::RealPath.Value, true, tPath.m_iStyle, tPath.m_flTime);
		H::Draw.RenderPath(tPath.m_vPath, Vars::Colors::RealPathIgnoreZ.Value, false, tPath.m_iStyle, tPath.m_flTime);
	}

	for (auto& tSightline : m_vSightLines)
		H::Draw.RenderLine(tSightline.m_vStart, tSightline.m_vEnd, tSightline.m_tColor, tSightline.m_bZBuffer);

	VMatrix mWorldToProjection = {};
	const bool bHasSplashRadius = std::ranges::any_of(m_mProjectiles, [](const auto& tEntry)
		{
			return (tEntry.second.m_iFlags & TrajectoryEnum::Radius) && !(tEntry.second.m_iFlags & TrajectoryEnum::Sphere);
		});
	bool bHasView = false;
	if (bHasSplashRadius)
	{
		CViewSetup tViewSetup = {};
		if (I::Client && I::RenderView && I::Client->GetPlayerView(tViewSetup))
		{
			VMatrix mWorldToView = {}, mViewToProjection = {}, mWorldToPixels = {};
			I::RenderView->GetMatricesForView(tViewSetup, &mWorldToView, &mViewToProjection, &mWorldToProjection, &mWorldToPixels);
			bHasView = true;
		}
	}

	for (auto& [pEntity, tProjectile] : m_mProjectiles)
	{
		if (!tProjectile.m_tColor.a)
			continue;

		bool bZBuffer = !(tProjectile.m_iFlags & TrajectoryEnum::IgnoreZ);
		bool bPredict = tProjectile.m_iFlags & TrajectoryEnum::Predict && tProjectile.m_vPath.size() && tProjectile.m_flTime;

		if (bPredict && tProjectile.m_iFlags & TrajectoryEnum::Path)
			H::Draw.RenderPath(tProjectile.m_vPath, tProjectile.m_tColor, bZBuffer, Vars::Visuals::Path::StyleEnum::Line, tProjectile.m_flTime);

		if (tProjectile.m_iFlags & TrajectoryEnum::Radius)
		{
			Vec3 vOrigin = bPredict ? tProjectile.m_vPath.back() : pEntity->GetAbsOrigin();
			Vec3 vNormal = bPredict ? tProjectile.m_vNormal : Vec3(0, 0, 1);

			if (!(tProjectile.m_iFlags & TrajectoryEnum::Sphere))
			{
					if (bHasView)
					{
						const Vec3 vRadius = Vec3::Get(std::fabs(tProjectile.m_flRadius));
						if (!IsBoundsInView(vOrigin - vRadius, vOrigin + vRadius, mWorldToProjection))
							continue;
					}

				auto vPoints = SplashTrace(vOrigin, tProjectile.m_flRadius, vNormal, tProjectile.m_iFlags & TrajectoryEnum::Trace);
				H::Draw.RenderPath(vPoints, tProjectile.m_tColor, bZBuffer, Vars::Visuals::Path::StyleEnum::Line);
			}
			else
				H::Draw.RenderSphere(vOrigin, tProjectile.m_flRadius, 36, 36, tProjectile.m_tColor, bZBuffer);
		}
	}

	DrawHitboxes();
}

static std::vector<DrawBox_t> s_vHitboxes = {}, s_vLocalHitboxes = {};
static bool s_bHitboxes = false, s_bBounds = false, s_bBoxesHeadOnly = false, s_bBoxesNoAngles = false;
void CVisuals::DrawHitboxes(int iStore)
{
	if (!Vars::Debug::DrawHitboxes.Value)
		return;
	PERF_SCOPE("Visuals.DrawHitboxes");

	switch (iStore)
	{
	case 0:
	{
		for (auto& tBox : s_vHitboxes)
			H::Draw.RenderWireframeBox(tBox.m_vOrigin, tBox.m_vMins, tBox.m_vMaxs, tBox.m_vAngles, tBox.m_tColorEdge, tBox.m_bZBuffer);
		for (auto& tBox : s_vLocalHitboxes)
			H::Draw.RenderWireframeBox(tBox.m_vOrigin, tBox.m_vMins, tBox.m_vMaxs, tBox.m_vAngles, tBox.m_tColorEdge, tBox.m_bZBuffer);
		break;
	}
	case 1:
	{
		s_vHitboxes.clear();

		bool bLocalhost = SDK::IsLoopback();
		for (auto& pEntity : H::Entities.GetGroup(EntityEnum::PlayerAll))
		{
			auto pPlayer = pEntity->As<CTFPlayer>();
			if (pPlayer->entindex() == I::EngineClient->GetLocalPlayer() && !I::Input->CAM_IsThirdPerson() || pPlayer->IsDormant() || !pPlayer->IsAlive())
				continue;

			if (auto aBones = F::Backtrack.GetBones(pEntity))
			{
				auto vBoxes = GetHitboxes(aBones, pPlayer);
				for (auto& tBox : vBoxes)
					tBox.m_tColorEdge = { 255, 255, 255, 255 };
				s_vHitboxes.insert(s_vHitboxes.end(), vBoxes.begin(), vBoxes.end());
			}
			if (bLocalhost) // this ignores latency, beware!!
			{
				s_bHitboxes = true;
				if (auto pPlayer2 = S::UTIL_PlayerByIndex.Call<void*>(pPlayer->entindex()))
					S::CBaseAnimating_DrawServerHitboxes.Call<void>(pPlayer2, 0.f, true);
				s_bHitboxes = false;
			}
		}
		break;
	}
	case 2:
	{
		s_vLocalHitboxes.clear();

		if (!I::Input->CAM_IsThirdPerson())
			break;

		auto pLocal = H::Entities.GetLocal();
			if (!pLocal || !pLocal->SetupBones(F::Backtrack.m_tRecord.m_aBones, MAXSTUDIOBONES, BONE_USED_BY_HITBOX, pLocal->m_flSimulationTime()))
			break;

		auto vBoxes = GetHitboxes(F::Backtrack.m_tRecord.m_aBones, pLocal);
		for (auto& tBox : vBoxes)
			tBox.m_tColorEdge = { 255, 255, 255, 255 };
		s_vLocalHitboxes.insert(s_vLocalHitboxes.end(), vBoxes.begin(), vBoxes.end());
	}
	}
}

void CVisuals::CacheBestAimPos(CTFPlayer* pLocal)
{
	if (!pLocal || !Vars::Visuals::Prediction::BestAimPos.Value || !Vars::Colors::AimPosColor.Value.a || F::AimbotProjectile.m_flAimAnglesSetTime < I::GlobalVars->curtime - TICK_INTERVAL)
	{
		if (!pLocal || I::GlobalVars->curtime - F::AimbotProjectile.m_flAimAnglesSetTime > 0.5f)
			m_vPrevAimAngles = {};
		m_tAimPosCache.Set(AimPos_t{});
		return;
	}

	if (!m_vPrevAimAngles.IsZero())
	{
		float flFov = Math::CalcFov(m_vPrevAimAngles, F::AimbotProjectile.m_vAimAngles);
		m_vPrevAimAngles = m_vPrevAimAngles.LerpAngle(F::AimbotProjectile.m_vAimAngles, Math::RemapVal(flFov, 180.f, 5.f, 0.6f, 0.05f));
	}
	else m_vPrevAimAngles = F::AimbotProjectile.m_vAimAngles;
	
	Vec3 vPoint;
	{
		Vec3 vStartPos = pLocal->GetEyePosition();
		Vec3 vForward; Math::AngleVectors(m_vPrevAimAngles, &vForward);
		Vec3 vEndPos = vStartPos + vForward * 8192;

		CGameTrace trace = {};
		CTraceFilterHitscan filter(pLocal);
		SDK::Trace(vStartPos, vEndPos, MASK_SHOT, &filter, &trace);
		vPoint = trace.endpos;
	}

	Vec3 vScreen;
	if (SDK::W2S(vPoint, vScreen))
		m_tAimPosCache.Set(AimPos_t{ true, vScreen.x, vScreen.y });
	else
		m_tAimPosCache.Set(AimPos_t{});
}

void CVisuals::DrawBestAimPos(ImDrawList* pDrawList)
{
	const auto pCache = m_tAimPosCache.Get();
	if (!pDrawList || !pCache->m_bValid)
		return;

	const Color_t tColor = Vars::Colors::AimPosColor.Value;
	const float flSize = H::Draw.IndicatorScale(Vars::Visuals::Prediction::AimPosSize.Value);
	const float flThickness = std::max(roundf(H::Draw.IndicatorScale(Vars::Visuals::Prediction::AimPosThickness.Value)), 1.f);
	const float flOffset = fmodf(flThickness, 2.f) ? 0.5f : 0.f;
	const float flX = roundf(pCache->m_flX) + flOffset, flY = roundf(pCache->m_flY) + flOffset;
	const auto fnPoint = [&](float flDX, float flDY) -> ImVec2 { return { flX + flDX, flY + flDY }; };

	const auto fnShape = [&](ImU32 uColor, float flGrow)
	{
		const float flWidth = flThickness + flGrow;
		switch (Vars::Visuals::Prediction::AimPosStyle.Value)
		{
		case Vars::Visuals::Prediction::AimPosStyleEnum::Square:
			pDrawList->AddRect(fnPoint(-flSize, -flSize), fnPoint(flSize, flSize), uColor, 0.f, ImDrawFlags_None, flWidth);
			break;
		case Vars::Visuals::Prediction::AimPosStyleEnum::Brackets:
		{
			const float flArm = flSize * 0.6f;
			for (const float flSX : { -1.f, 1.f })
			{
				for (const float flSY : { -1.f, 1.f })
				{
					const ImVec2 aPoints[3] = { fnPoint(flSX * flSize - flSX * flArm, flSY * flSize), fnPoint(flSX * flSize, flSY * flSize), fnPoint(flSX * flSize, flSY * flSize - flSY * flArm) };
					pDrawList->AddPolyline(aPoints, 3, uColor, ImDrawFlags_RoundCornersNone, flWidth);
				}
			}
			break;
		}
		case Vars::Visuals::Prediction::AimPosStyleEnum::Cross:
		{
			const float flGap = flSize * 0.35f;
			pDrawList->AddLine(fnPoint(-flSize, 0.f), fnPoint(-flGap, 0.f), uColor, flWidth);
			pDrawList->AddLine(fnPoint(flGap, 0.f), fnPoint(flSize, 0.f), uColor, flWidth);
			pDrawList->AddLine(fnPoint(0.f, -flSize), fnPoint(0.f, -flGap), uColor, flWidth);
			pDrawList->AddLine(fnPoint(0.f, flGap), fnPoint(0.f, flSize), uColor, flWidth);
			break;
		}
		case Vars::Visuals::Prediction::AimPosStyleEnum::Dot:
			pDrawList->AddCircleFilled(fnPoint(0.f, 0.f), std::max(flSize * 0.4f, 1.5f) + flGrow * 0.5f, uColor, 16);
			break;
		case Vars::Visuals::Prediction::AimPosStyleEnum::Ring:
			pDrawList->AddCircle(fnPoint(0.f, 0.f), flSize, uColor, 24, flWidth);
			break;
		}
	};

	if (Vars::Visuals::Prediction::AimPosOutline.Value)
		fnShape(ColorToU32(Color_t(0, 0, 0, byte(tColor.a * 0.8f))), std::max(roundf(H::Draw.IndicatorScale(2.f)), 2.f));
	fnShape(ColorToU32(tColor), 0.f);
}

MAKE_HOOK(CBaseAnimating_DrawServerHitboxes, S::CBaseAnimating_DrawServerHitboxes(), void,
	void* rcx, float duration, bool monocolor)
{
	DEBUG_RETURN(CBaseAnimating_DrawServerHitboxes, rcx, duration, monocolor);

	if (s_bBoxesHeadOnly)
		monocolor = false;

	CALL_ORIGINAL(rcx, duration, monocolor);
}

MAKE_HOOK(NDebugOverlay_BoxAngles, S::NDebugOverlay_BoxAngles(), void,
	Vector& origin, Vector& mins, Vector& maxs, QAngle& angles, int r, int g, int b, int a, float duration)
{
	DEBUG_RETURN(NDebugOverlay_BoxAngles, origin, mins, maxs, angles, r, g, b, a, duration);

	if (s_bBoxesHeadOnly)
	{
		const auto dwRetAddr = uintptr_t(_ReturnAddress());
		const auto dwDesired = S::CBaseAnimating_DrawServerHitboxes_BoxAngles_Call();

		if (dwRetAddr == dwDesired && (r != 255 || g != 127 || b != 127))
			return;
	}

	if (s_bBoxesNoAngles)
		angles = {};

	if (s_bHitboxes)
	{
		s_vHitboxes.emplace_back(origin, mins, maxs, angles, 0, Color_t(r, g, b, 255 - a), Color_t(0, 0, 0, 0), true);
		return;
	}

	CALL_ORIGINAL(origin, mins, maxs, angles, r, g, b, a, duration);
}



void CVisuals::FOV(CTFPlayer* pLocal, CViewSetup* pView)
{
	static auto fov_desired = H::ConVars.FindVar("fov_desired");
	static auto default_fov = H::ConVars.FindVar("default_fov");
	if (!fov_desired || !default_fov)
		return;

	bool bZoomed = pLocal->InCond(TF_COND_ZOOMED);

	float flRegularFOV = fov_desired->GetFloat();
	float flZoomFOV = TF_WEAPON_ZOOM_FOV;

	float flRegularOverride = Vars::Visuals::UI::FieldOfView.Value;
	float flZoomOverride = Vars::Visuals::UI::ZoomFieldOfView.Value;
	float flViewmodelOverride = Vars::Visuals::Viewmodel::FieldOfView.Value;
	if (SDK::CleanScreenshot())
		flRegularOverride = flZoomOverride = flViewmodelOverride = 0.f;

	if (flRegularOverride || flZoomOverride)
	{
		pView->fov = !bZoomed ? (flRegularOverride ? flRegularOverride : flRegularFOV) : (flZoomOverride ? flZoomOverride : flZoomFOV);
		if (!I::Prediction->InPrediction() && pLocal->m_flFOVRate() && !pLocal->InCond(TF_COND_HALLOWEEN_KART))
		{
			float flDeltaTime = (TICKS_TO_TIME(pLocal->m_nFinalPredictedTick()) - pLocal->m_flFOVTime() + TICKS_TO_TIME(I::GlobalVars->interpolation_amount)) / pLocal->m_flFOVRate();
			if (flDeltaTime < 1.f)
			{
				float flFrom = flRegularOverride && pLocal->m_iFOVStart() == flRegularFOV ? flRegularOverride
					: flZoomOverride && pLocal->m_iFOVStart() == flZoomFOV ? flZoomOverride
					: pLocal->m_iFOVStart();
				float flTo = pView->fov;
				if (flFrom != flTo)
					pView->fov = Math::SimpleSplineRemapVal(flDeltaTime, 0.f, 1.f, flFrom, flTo);
			}
		}
	}

	if (flViewmodelOverride)
		pView->fovViewmodel = flViewmodelOverride;

	G::FOV = pView->fov;
	if (pLocal->IsAlive())
	{
		pLocal->m_iFOV() = ceilf(pView->fov);
		pLocal->m_iDefaultFOV() = ceilf(std::max(flRegularOverride, flRegularFOV));
		default_fov->SetValue(pLocal->m_iDefaultFOV());
	}
}

void CVisuals::ThirdPerson(CTFPlayer* pLocal, CViewSetup* pView)
{
	if (!pLocal->IsAlive() || F::Spectate.HasTarget())
	{
		I::Input->CAM_ToFirstPerson();
		return;
	}

	const bool bForce = pLocal->IsTaunting() || pLocal->IsAGhost() || pLocal->InCond(TF_COND_HALLOWEEN_KART) || pLocal->InCond(TF_COND_STUNNED) && pLocal->m_iStunFlags() & (TF_STUN_CONTROLS | TF_STUN_LOSER_STATE);
	const bool bZombie = Vars::Visuals::Thirdperson::AutoZombie.Value && SDK::GetLevelName().starts_with("zi_") && pLocal->m_iTeamNum() == TF_TEAM_BLUE;

	if (((Vars::Visuals::Thirdperson::Enabled.Value || bZombie) && !SDK::CleanScreenshot()) || bForce)
		I::Input->CAM_ToThirdPerson();
	else
		I::Input->CAM_ToFirstPerson();
	pLocal->ThirdPersonSwitch();

	static auto cam_ideallag = H::ConVars.FindVar("cam_ideallag");
	if (cam_ideallag)
		cam_ideallag->SetValue(0.f);

	if (I::Input->CAM_IsThirdPerson())
	{	// thirdperson offset
		Vec3 vForward, vRight, vUp; Math::AngleVectors(pView->angles, &vForward, &vRight, &vUp);

		Vec3 vOffset;
		float flScale = Vars::Visuals::Thirdperson::Scale.Value ? pLocal->m_flModelScale() : 1.f;
		vOffset += vRight * Vars::Visuals::Thirdperson::Right.Value * flScale;
		vOffset += vUp * Vars::Visuals::Thirdperson::Up.Value * flScale;
		vOffset -= vForward * Vars::Visuals::Thirdperson::Distance.Value * flScale;

		Vec3 vOrigin = pLocal->GetEyePosition(); //pView->origin
		Vec3 vStart = vOrigin;
		Vec3 vEnd = vOrigin + vOffset;

		if (Vars::Visuals::Thirdperson::Collision.Value)
		{
			float flHull = 9.f * flScale;
			Vec3 vMins = { -flHull, -flHull, -flHull }, vMaxs = { flHull, flHull, flHull };

			CGameTrace trace = {};
			CTraceFilterWorldAndPropsOnly filter = {};
			SDK::TraceHull(vStart, vEnd, vMins, vMaxs, MASK_SOLID, &filter, &trace);
			vEnd = trace.endpos;
		}

		pView->origin = vEnd;
	}
}

void CVisuals::Event(IGameEvent* pEvent, uint32_t uHash)
{
	switch (uHash)
	{
	case FNV1A::Hash32Const("player_hurt"):
	{
		bool bBones = Vars::Visuals::Hitbox::BonesEnabled.Value & Vars::Visuals::Hitbox::BonesEnabledEnum::OnHit;
		bool bBounds = Vars::Visuals::Hitbox::BoundsEnabled.Value & Vars::Visuals::Hitbox::BoundsEnabledEnum::OnHit;
		if (!bBones && !bBounds)
			return;

		if (I::EngineClient->GetPlayerForUserID(pEvent->GetInt("attacker")) != I::EngineClient->GetLocalPlayer())
			return;

		int iVictim = I::EngineClient->GetPlayerForUserID(pEvent->GetInt("userid"));
		auto pEntity = I::ClientEntityList->GetClientEntity(iVictim)->As<CBaseAnimating>();
		if (!pEntity || iVictim == I::EngineClient->GetLocalPlayer())
			return;

		switch (G::PrimaryWeaponType)
		{
		case EWeaponType::HITSCAN:
		case EWeaponType::MELEE:
		{
			if (!bBones)
				return;

			auto aBones = F::Backtrack.GetBones(pEntity);
			if (!aBones)
				return;

			auto vBoxes = GetHitboxes(aBones, pEntity);
			G::BoxStorage.insert(G::BoxStorage.end(), vBoxes.begin(), vBoxes.end());

			return;
		}
		case EWeaponType::PROJECTILE:
		{
			if (!bBounds)
				return;

			if (Vars::Colors::BoundHitboxEdgeIgnoreZ.Value.a || Vars::Colors::BoundHitboxFaceIgnoreZ.Value.a)
				G::BoxStorage.emplace_back(pEntity->m_vecOrigin(), pEntity->m_vecMins(), pEntity->m_vecMaxs(), Vec3(), I::GlobalVars->curtime + Vars::Visuals::Hitbox::DrawDuration.Value, Vars::Colors::BoundHitboxEdgeIgnoreZ.Value, Vars::Colors::BoundHitboxFaceIgnoreZ.Value);
			if (Vars::Colors::BoundHitboxEdge.Value.a || Vars::Colors::BoundHitboxFace.Value.a)
				G::BoxStorage.emplace_back(pEntity->m_vecOrigin(), pEntity->m_vecMins(), pEntity->m_vecMaxs(), Vec3(), I::GlobalVars->curtime + Vars::Visuals::Hitbox::DrawDuration.Value, Vars::Colors::BoundHitboxEdge.Value, Vars::Colors::BoundHitboxFace.Value, true);
		}
		}

		return;
	}
	case FNV1A::Hash32Const("item_pickup"):
	{
		auto pEntity = I::ClientEntityList->GetClientEntity(I::EngineClient->GetPlayerForUserID(pEvent->GetInt("userid")))->As<CTFPlayer>();
		if (!pEntity || !pEntity->IsPlayer())
			return;

		int iType = 0;
		{
			const char* sItemName = pEvent->GetString("item");
			if (std::strstr(sItemName, "medkit"))
				iType = TargetsEnum::Health;
			else if (std::strstr(sItemName, "ammopack"))
				iType = TargetsEnum::Ammo;
		}

			auto pGroup = F::Groups.GetGroup(iType, pEntity);
			if (!pGroup || !pGroup->m_bPickupTimer)
			return;

		m_vPickups.emplace_back(iType, I::GlobalVars->curtime + 10.f, pEntity->m_vecOrigin());
		return;
	}
	case FNV1A::Hash32Const("client_disconnect"):
	case FNV1A::Hash32Const("client_beginconnect"):
	case FNV1A::Hash32Const("game_newmap"):
	case FNV1A::Hash32Const("teamplay_round_start"):
	{
		m_vPickups.clear();

		G::LineStorage.clear();
		G::BoxStorage.clear();
		G::PathStorage.clear();
		G::SphereStorage.clear();
		G::SweptStorage.clear();
		G::TriangleStorage.clear();
	}
	}
}

void CVisuals::Store()
{
	PERF_SCOPE("Visuals.Store");
	m_vSightLines.clear();
	if (!F::Groups.GroupsActive())
		return;

	{
		static thread_local std::unordered_mapset<CBaseEntity*> mProjectiles;
		mProjectiles.clear();

		for (auto pEntity : H::Entities.GetGroup(EntityEnum::WorldProjectile))
		{
				auto pGroup = F::Groups.GetGroup(pEntity, false);
				if (!pGroup || !(pGroup->m_iTrajectory & TrajectoryEnum::Enabled))
				continue;

			Projectile_t& tProjectile = m_mProjectiles[pEntity];
			mProjectiles[pEntity];

			ProjectileInfo tProjInfo = {};
			F::ProjSim.GetInfo(pEntity, tProjInfo);

				tProjectile.m_tColor = F::Groups.GetColor(pEntity, pGroup.get());
			tProjectile.m_iFlags = pGroup->m_iTrajectory;
			tProjectile.m_flRadius = F::AimbotProjectile.GetSplashRadius(pEntity, tProjInfo.m_pWeapon, tProjInfo.m_pOwner);

			if (tProjInfo.m_flVelocity < 1.5f)
			{
				if (!tProjInfo.m_flVelocity)
					tProjectile.m_flTime = 0.f;
				continue;
			}

			bool bUnreliable = false;
			switch (pEntity->GetClassID())
			{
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
			case ETFClassID::CTFProjectile_SpellFireball:
			case ETFClassID::CTFProjectile_SpellLightningOrb:
				bUnreliable = true;
			}

			if (tProjectile.m_iFlags & TrajectoryEnum::Predict
				&& (tProjectile.m_vPath.size() <= 1 || bUnreliable && tProjectile.m_vPath.size() + int(tProjectile.m_flTime) > TIME_TO_TICKS(0.5f)))
			{
				if (!F::ProjSim.Initialize(tProjInfo, false, true))
					continue;

				CGameTrace trace = {};
				CBaseEntity* pSkip = tProjInfo.m_uType == FNV1A::Hash32Const("models/buildables/sentry3_rockets.mdl") && tProjInfo.m_pOwner ? tProjInfo.m_pOwner->GetObjectOfType(OBJ_SENTRYGUN)->As<CBaseEntity>() : tProjInfo.m_pOwner;
				CTraceFilterCollideable filter(pSkip);
				int nMask = MASK_SOLID;
				F::ProjSim.SetupTrace(filter, nMask, pEntity);

				int iTicks = TIME_TO_TICKS(std::min(tProjInfo.m_flLifetime, 10.f));

				Vec3 vNew = F::ProjSim.GetOrigin();
				for (int n = 1; n <= iTicks; n++)
				{
					F::ProjSim.RunTick(tProjInfo);

					Vec3 vOld = vNew; vNew = F::ProjSim.GetOrigin();
					SDK::TraceHull(vOld, vNew, -tProjInfo.m_vHull, tProjInfo.m_vHull, nMask, &filter, &trace);
					if (trace.DidHit())
					{
						tProjectile.m_vNormal = trace.plane.normal;
						if (trace.startsolid)
							tProjectile.m_vNormal = F::ProjSim.GetVelocity().Normalized();
						break;
					}
				}

				tProjectile.m_vPath = tProjInfo.m_vPath;
				tProjectile.m_flTime = -int(tProjInfo.m_vPath.size());
			}
		}

		for (auto it = m_mProjectiles.begin(); it != m_mProjectiles.end();)
		{
			if (!mProjectiles.contains(it->first))
				it = m_mProjectiles.erase(it);
			else
				++it;
		}
	}

	{
		static thread_local std::unordered_map<IClientEntity*, Vec3> mDots;
		mDots.clear();

		for (auto pEntity : H::Entities.GetGroup(EntityEnum::SniperDots))
		{
			if (auto pOwner = pEntity->m_hOwnerEntity().Get())
				mDots[pOwner] = pEntity->m_vecOrigin();
		}

		int iLocalIndex = I::EngineClient->GetLocalPlayer();
		for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerAll))
		{
			auto pPlayer = pEntity->As<CTFPlayer>();
				auto pGroup = F::Groups.GetGroup(pEntity, false);
			if (pPlayer->entindex() == iLocalIndex || pPlayer->IsDormant() 
					|| !pGroup
				|| !(pGroup->m_iSightlines & SightlinesEnum::Enabled))
				continue;

			auto pWeapon = pPlayer->m_hActiveWeapon()->As<CTFWeaponBase>();
			if (!pPlayer->InCond(TF_COND_AIMING) ||
				!pWeapon || pWeapon->GetWeaponID() == TF_WEAPON_COMPOUND_BOW || pWeapon->GetWeaponID() == TF_WEAPON_MINIGUN)
				continue;

			Vec3 vShootPos = pPlayer->m_vecOrigin() + pPlayer->GetViewOffset();
			Vec3 vForward; Math::AngleVectors(pPlayer->GetEyeAngles(), &vForward);
			auto itDot = mDots.find(pPlayer);
			Vec3 vShootEnd = itDot != mDots.end() ? itDot->second : vShootPos + (vForward * 8192.f);

			CGameTrace trace = {};
			CTraceFilterHitscan filter(pPlayer);
			SDK::Trace(vShootPos, vShootEnd, MASK_SHOT, &filter, &trace);

			m_vSightLines.emplace_back(vShootPos, trace.endpos, F::Groups.GetColor(pPlayer, pGroup.get()), !(pGroup->m_iSightlines & SightlinesEnum::IgnoreZ));
		}
	}
}

void CVisuals::Tick()
{
	for (auto& tPath : G::PathStorage)
	{
		if (tPath.m_flTime < 0.f)
			tPath.m_flTime = std::min(tPath.m_flTime + 1.f, 0.f);
	}

	for (auto& tProjectile : m_mProjectiles | std::views::values)
	{
		if (tProjectile.m_flTime < 0.f)
			tProjectile.m_flTime = std::min(tProjectile.m_flTime + 1.f, 0.f);
	}
}



void CVisuals::OverrideWorldTextures()
{
	auto uHash = FNV1A::Hash32(Vars::Visuals::World::WorldTexture.Value.c_str());
	switch (uHash)
	{
	case FNV1A::Hash32Const("Default"):
	case FNV1A::Hash32Const("Flat"):
		return;
	}

	std::string texture_name;
	std::string extra_vmt;
	switch (uHash)
	{
	case FNV1A::Hash32Const("Dev"):
		texture_name = "dev/dev_measuregeneric01b";
		break;
	case FNV1A::Hash32Const("Camo"):
		texture_name = "patterns/paint_strokes";
		break;
	case FNV1A::Hash32Const("Black"):
		texture_name = "patterns/combat/black";
		break;
	case FNV1A::Hash32Const("White"):
		texture_name = "patterns/combat/white";
		break;
	case FNV1A::Hash32Const("Gray"):
		texture_name = "vgui/white_additive";
		extra_vmt = "\n\t$color2 \"[0.12 0.12 0.15]\"";
		break;
	default:
		texture_name = Vars::Visuals::World::WorldTexture.Value;
	}

	std::string vmt =
		"\"LightmappedGeneric\""
		"\n{"
		"\n\t$basetexture \"" + texture_name + "\"" + extra_vmt +
		"\n}";
	m_v_world_texture_key_values.reserve(m_v_world_texture_key_values.size() + I::MaterialSystem->GetNumMaterials());
	MaterialLock_t material_lock = I::MaterialSystem->Lock();

	for (auto h = I::MaterialSystem->FirstMaterial(); h != I::MaterialSystem->InvalidMaterial(); h = I::MaterialSystem->NextMaterial(h))
	{
		auto pMaterial = I::MaterialSystem->GetMaterial(h);
		if (!pMaterial || pMaterial->IsErrorMaterial() || !pMaterial->IsPrecached() || pMaterial->IsTranslucent() || pMaterial->IsAlphaTested() || pMaterial->IsSpriteCard())
			continue;

		std::string_view sName = pMaterial->GetName();
		std::string_view sGroup = pMaterial->GetTextureGroupName();
		if (!sGroup.starts_with(TEXTURE_GROUP_WORLD)
			|| sName.find("sky") != std::string_view::npos
			|| sName.find("water") != std::string_view::npos)
			continue;

		KeyValues* kv = new KeyValues("LightmappedGeneric");
		if (!kv)
			continue;

		if (!kv->LoadFromBuffer("LightmappedGeneric", vmt.c_str()))
		{
			kv->DeleteThis();
			continue;
		}

		pMaterial->SetShaderAndParams(kv);
		m_v_world_texture_key_values.push_back(kv);
	}

	I::MaterialSystem->Unlock(material_lock);
}

static inline void ApplyModulation(Color_t tColor, bool bSky = false)
{
	for (auto h = I::MaterialSystem->FirstMaterial(); h != I::MaterialSystem->InvalidMaterial(); h = I::MaterialSystem->NextMaterial(h))
	{
		auto pMaterial = I::MaterialSystem->GetMaterial(h);
		if (!pMaterial || pMaterial->IsErrorMaterial() || !pMaterial->IsPrecached())
			continue;

		std::string_view sName = pMaterial->GetName();
		std::string_view sGroup = pMaterial->GetTextureGroupName();
		if (!bSky)
		{
			if (!sGroup.starts_with(TEXTURE_GROUP_WORLD)
				|| sName.find("sky") != std::string_view::npos)
				continue;
		}
		else
		{
			if (!sGroup.starts_with(TEXTURE_GROUP_SKYBOX)
				&& sName.find("sky") == std::string_view::npos)
				continue;
		}

		pMaterial->ColorModulate(tColor.r / 255.f, tColor.g / 255.f, tColor.b / 255.f);
	}
}

void CVisuals::Modulate()
{
	const bool bScreenshot = SDK::CleanScreenshot();
	const bool bWorldModulation = Vars::Visuals::World::Modulations.Value & Vars::Visuals::World::ModulationsEnum::World && !bScreenshot;
	const bool bSkyModulation = Vars::Visuals::World::Modulations.Value & Vars::Visuals::World::ModulationsEnum::Sky && !bScreenshot;

	bool bWorldChanged, bSkyChanged, bWorldColorChanged, bSkyColorChanged, bSkyboxChanged, bConnectionChanged;
	{
		static bool bStaticWorld = false, bStaticSky = false;
		bWorldChanged = bWorldModulation != bStaticWorld;
		bSkyChanged = bSkyModulation != bStaticSky;
		bStaticWorld = bWorldModulation;
		bStaticSky = bSkyModulation;
	}
	{
		static Color_t tStaticWorld = {}, tStaticSky = {};
		bWorldColorChanged = Vars::Colors::WorldModulation.Value != tStaticWorld;
		bSkyColorChanged = Vars::Colors::SkyModulation.Value != tStaticSky;
		tStaticWorld = Vars::Colors::WorldModulation.Value;
		tStaticSky = Vars::Colors::SkyModulation.Value;
	}
	{
		static uint32_t uStaticHash = 0;
		const uint32_t uCurrHash = FNV1A::Hash32(Vars::Visuals::World::SkyboxChanger.Value.c_str());
		bSkyboxChanged = uCurrHash != uStaticHash;
		uStaticHash = uCurrHash;
	}
	{
		static bool bStaticConnected = false;
		const bool bCurrConnected = I::EngineClient->IsConnected() && I::EngineClient->IsInGame();
		bConnectionChanged = bCurrConnected != bStaticConnected;
		bStaticConnected = bCurrConnected;
	}

	if (bWorldChanged || bWorldColorChanged || bSkyboxChanged || bConnectionChanged)
	{
		if (bWorldModulation)
			ApplyModulation(Vars::Colors::WorldModulation.Value);
		else
			ApplyModulation({ 255, 255, 255, 255 });
	}
	if (bSkyChanged || bSkyColorChanged || bSkyboxChanged || bConnectionChanged)
	{
		if (bSkyModulation)
			ApplyModulation(Vars::Colors::SkyModulation.Value, true);
		else
			ApplyModulation({ 255, 255, 255, 255 }, true);
	}
}

void CVisuals::RestoreWorldModulation()
{
	ApplyModulation({ 255, 255, 255, 255 });
	ApplyModulation({ 255, 255, 255, 255 }, true);
}

#ifdef WORLD_DEBUG
class CEntityEnumerator : public IPartitionEnumerator
{
public:
	IterationRetval_t EnumElement(IHandleEntity* pHandleEntity)
	{
		m_vEntities.push_back(pHandleEntity);
		return ITERATION_CONTINUE;
	}

	std::vector<IHandleEntity*>	m_vEntities = {};
};
#endif

void CVisuals::CreateMove(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	if (Vars::Visuals::Simulation::ShotPath.Value && G::Attacking == 1 && F::Aimbot.m_eRanType != EWeaponType::PROJECTILE)
	{
		switch (pWeapon->GetWeaponID())
		{
		case TF_WEAPON_MECHANICAL_ARM:
		case TF_WEAPON_LASER_POINTER:
			if (pCmd->buttons & IN_ATTACK2 && G::CanSecondaryAttack)
				F::Visuals.ProjectileTrace(pLocal, pWeapon, false);
			break;

		case TF_WEAPON_BAT_WOOD:
		case TF_WEAPON_BAT_GIFTWRAP:
			if (!G::Throwing)
				break;
			[[fallthrough]];
		default:
			F::Visuals.ProjectileTrace(pLocal, pWeapon, false);
		}
	}

	bool bEffects = F::CritHack.ShouldForceEffects(pLocal);
	if (!bEffects && !pLocal->IsCritBoosted() && pLocal->m_pCritBoostSoundLoop())
		S::CTFPlayerShared_UpdateCritBoostEffect.Call<void>(pLocal->m_Shared(), kCritBoost_Ignore);
	else if (bEffects && !pLocal->m_pCritBoostSoundLoop())
	{
		int iOriginalCond = pLocal->m_nPlayerCondEx();
		pLocal->AddCond(TF_COND_CRITBOOSTED_USER_BUFF);
		S::CTFPlayerShared_UpdateCritBoostEffect.Call<void>(pLocal->m_Shared(), kCritBoost_Ignore);
		pLocal->m_nPlayerCondEx() = iOriginalCond;
	}
	
	static uint32_t uOldHashBeam = 0, uOldHashCharge = 0;
	auto uHashBeam = FNV1A::Hash32(Vars::Visuals::Effects::MedigunBeam.Value.c_str()), uHashCharge = FNV1A::Hash32(Vars::Visuals::Effects::MedigunCharge.Value.c_str());
	if (uOldHashBeam != uHashBeam || uOldHashCharge != uHashCharge)
	{
		if (pWeapon && pWeapon->GetWeaponID() == TF_WEAPON_MEDIGUN)
		{
			auto pMedigun = pWeapon->As<CWeaponMedigun>();
			pMedigun->UpdateEffects();
			pMedigun->StopChargeEffect(false);
			pMedigun->ManageChargeEffect();
		}

		uOldHashBeam = uHashBeam, uOldHashCharge = uHashCharge;
	}

	const bool bLocalPlayer = pLocal && pLocal->IsAlive() && !pLocal->IsDormant() && I::EngineClient->IsConnected() && I::EngineClient->IsInGame();

	if (Vars::Visuals::Effects::SpellFootsteps.Value && (F::Ticks.m_bDoubletap || F::Ticks.m_bWarp) && bLocalPlayer)
		pLocal->FireEvent(pLocal->GetAbsOrigin(), QAngle(), 7001, nullptr);

	DrawHitboxes(2);
	
#ifdef WORLD_DEBUG
	if (auto pLocal = H::Entities.GetLocal(); Vars::World::Faces.Value && pLocal && I::Input->CAM_IsThirdPerson())
	{
		Vec3 vOrigin = pLocal->m_vecOrigin();
		Vec3 vMins = vOrigin + pLocal->m_vecMins();
		Vec3 vMaxs = vOrigin + pLocal->m_vecMaxs();

		G::LineStorage.clear(); G::BoxStorage.clear(); G::TriangleStorage.clear();
		G::BoxStorage.emplace_back(Vec3(), vMins, vMaxs, Vec3(), I::GlobalVars->curtime + 60.f, Color_t(255, 255, 255), Color_t(0, 0, 0, 0), true);
		CTraceFilterWorldAndPropsOnly filter = {};
		std::vector<Face_t> vFaces = F::World.GetFacesInAABB(vMins, vMaxs, MASK_SOLID, &filter, Vars::World::Faces.Value);
		SDK::Output("Faces", std::format("{}", vFaces.size()).c_str(), {}, OUTPUT_CONSOLE);

		if (Vars::World::Draw.Value)
		{
			for (auto& tFace : vFaces)
			{
				if (Vars::World::Offset.Value)
					Math::OffsetPolygon(tFace.m_vVertices, tFace.m_vNormal, Vars::World::Offset.Value);
				if (Vars::World::Resize.Value)
					Math::ExpandPolygon(tFace.m_vVertices, tFace.m_vNormal, Vars::World::Resize.Value);

				F::World.DrawFace(tFace, Vars::World::Draw.Value);

			}
		}
	}
#endif
}

void CVisuals::LocalAnimations(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	if (!pLocal->IsAlive())
	{
		m_vAngles.clear();
		return;
	}

	m_vAngles.push_back(pCmd->viewangles);
	if (pWeapon)
		pWeapon->UpdateAllViewmodelAddons();

	auto pAnimState = pLocal->m_PlayerAnimState();
	if (!pAnimState)
	{
		m_vAngles.clear();
		return;
	}
	if (!G::SendPacket)
		return;

	float flOldFrametime = I::GlobalVars->frametime;
	float flOldCurtime = I::GlobalVars->curtime;
	I::GlobalVars->frametime = TICK_INTERVAL;
	I::GlobalVars->curtime = TICKS_TO_TIME(pLocal->m_nTickBase());
	for (auto& vAngle : m_vAngles)
	{
		if (pLocal->IsTaunting() && pLocal->m_bAllowMoveDuringTaunt())
			pLocal->m_flTauntYaw() = vAngle.y;
		pAnimState->Update(pAnimState->m_flEyeYaw = vAngle.y, vAngle.x);
		pLocal->FrameAdvance(TICK_INTERVAL);
	}
	I::GlobalVars->frametime = flOldFrametime;
	I::GlobalVars->curtime = flOldCurtime;
	m_vAngles.clear();

	F::FakeAngle.Run(pLocal);
}

void CVisuals::Precipitation()
{
	if (!Vars::Visuals::World::Precipitation.Value)
	{
		H::Entities.RemovePrecipitation();
		return;
	}

	const int iType = Vars::Visuals::World::Precipitation.Value - 1;
	H::Entities.GetPrecipitation(iType, Vars::Visuals::World::PrecipitationIntensity.Value);
}
