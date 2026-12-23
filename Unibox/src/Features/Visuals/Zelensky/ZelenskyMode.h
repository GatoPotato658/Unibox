#pragma once

#include "../../../SDK/SDK.h"

enum class EZelenskyViewModel
{
	Engine,
	Replaced,
	EngineWithBones
};

#ifndef TEXTMODE
#include "ZelenskyRetarget.h"
#include <d3d9.h>
#include <atomic>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class CZelenskyMode
{
public:
	bool IsReplacingViewModelArms(CBaseEntity* pViewModel) const;
	EZelenskyViewModel DrawViewModel(const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, const matrix3x4* pBoneToWorld, matrix3x4* pOutBones);
	bool ShouldReplaceLocalPlayer(CTFPlayer* pLocal) const;
	bool ShouldHideLocalWearable(CBaseEntity* pEntity) const;

	// Called from IVModelRender_DrawModelExecute for the local player entity.
	// Returns true if Zelensky was successfully queued/drawn (caller should skip engine draw).
	bool DrawLocalPlayer(const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, matrix3x4* pBoneToWorld);

	void Initialize(IDirect3DDevice9* pDevice);
	void OnDeviceLost();
	void OnLevelShutdown();
	void Unload();

	const std::string& GetStatus() const { return m_sStatus; }
	bool IsModelLoaded() const { return m_bModelLoaded; }
	bool IsUsingKazotsky() const { return m_bLastKazotsky; }

	std::string GetModelPath() const;
	void RequestReload();

private:
	bool EnsureModelLoaded();
	bool EnsureDeviceResources(IDirect3DDevice9* pDevice);
	bool BuildKazotskyPose(CTFPlayer* pLocal, CStudioHdr* pStudioHdr, const Vec3& vOrigin, const Vec3& vAngles, matrix3x4* pOutBones, int iMaxBones, float flCurTime);
	const ZelenskyRetarget::RetargetProfile* GetProfile(const studiohdr_t* pHeader);
	const std::vector<float>* GetUpperBodyMask(const studiohdr_t* pHeader);
	const ZelenskyRetarget::ViewArmProfile* GetViewProfile(const studiohdr_t* pHeader);
	std::vector<ZelenskyRetarget::TF2BoneInfo> GetSourceBones(const studiohdr_t* pHeader) const;
	bool RequestDeviceResources(IMatRenderContext* pCtx);
	bool QueueMesh(IMatRenderContext* pCtx, bool bArms, bool bFlip, float flAlpha);
	void ReleaseDeviceResources();

	struct GPUMaterial
	{
		IDirect3DTexture9* diffuse = nullptr;
		IDirect3DTexture9* normal = nullptr;
		std::uint32_t flags = 0;
		float alphaCutoff = 0.f;
		float specular = 0.12f;
	};

	struct CameraUniforms
	{
		float viewProjection[4][4] = {};
		float eye[4] = {};
		float ambient[4] = {};
		float sunColor[4] = {};
		float sunDir[4] = {};
		float entityAlpha = 1.f;
	};

	ZelenskyRetarget::UBXMModel m_tModel = {};
	std::unordered_map<const studiohdr_t*, ZelenskyRetarget::RetargetProfile> m_mProfiles = {};
	std::unordered_map<const studiohdr_t*, std::vector<float>> m_mUpperBodyMasks = {};
	std::unordered_map<const studiohdr_t*, int> m_mKazotskySeqCache = {};
	std::unordered_map<const studiohdr_t*, ZelenskyRetarget::ViewArmProfile> m_mViewProfiles = {};
	ZelenskyRetarget::ArmMesh m_tArmMesh = {};

	bool m_bModelLoaded = false;
	bool m_bLoadAttempted = false;
	bool m_bLastKazotsky = false;
	std::string m_sStatus = "Not loaded (unibox/zelensky.ubxm)";

	// D3D9 resources (guarded by mutex, owned for current device generation)
	IDirect3DDevice9* m_pDevice = nullptr;
	IDirect3DVertexShader9* m_pVS = nullptr;
	IDirect3DPixelShader9* m_pPS = nullptr;
	IDirect3DVertexDeclaration9* m_pDecl = nullptr;
	IDirect3DVertexBuffer9* m_pVB = nullptr;
	IDirect3DIndexBuffer9* m_pIB = nullptr;
	IDirect3DVertexBuffer9* m_pArmVB = nullptr;
	IDirect3DIndexBuffer9* m_pArmIB = nullptr;
	IDirect3DStateBlock9* m_pState = nullptr;
	std::vector<GPUMaterial> m_vMaterials = {};
	std::atomic<std::uint64_t> m_uGeneration = 1;
	std::atomic<std::uint64_t> m_uReadyGeneration = 0;
	std::atomic<std::uint64_t> m_uWarmupGeneration = 0;
	std::atomic<std::uint64_t> m_uFailedGeneration = 0;
	std::atomic<bool> m_bLoggedFirstDraw = false;

	// Scratch buffers reused per frame
	std::vector<ZelenskyRetarget::Mat3x4> m_vSkinning = {};
};

ADD_FEATURE(CZelenskyMode, ZelenskyMode);
#else
class CZelenskyMode
{
public:
	bool IsReplacingViewModelArms(CBaseEntity*) const { return false; }
	EZelenskyViewModel DrawViewModel(const DrawModelState_t&, const ModelRenderInfo_t&, const matrix3x4*, matrix3x4*) { return EZelenskyViewModel::Engine; }
	bool ShouldReplaceLocalPlayer(CTFPlayer*) const { return false; }
	bool ShouldHideLocalWearable(CBaseEntity*) const { return false; }
	bool DrawLocalPlayer(const DrawModelState_t&, const ModelRenderInfo_t&, matrix3x4*) { return false; }
	void Initialize(void*) {}
	void OnDeviceLost() {}
	void OnLevelShutdown() {}
	void Unload() {}
	std::string GetModelPath() const { return ""; }
	void RequestReload() {}
};

ADD_FEATURE(CZelenskyMode, ZelenskyMode);
#endif
