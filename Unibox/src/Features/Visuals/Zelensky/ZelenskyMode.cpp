#include "ZelenskyMode.h"

#ifndef TEXTMODE
#include "ZelenskyShaders.h"
#include "../Chams/RenderQueue.h"
#include "../CameraWindow/CameraWindow.h"
#include "../../Configs/Configs.h"
#include "../../../Utils/Log/Log.h"

#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
	using Microsoft::WRL::ComPtr;

	constexpr int kMaxPaletteBones = 72;
	constexpr int kPaletteStartReg = 8;

	std::mutex s_DeviceMutex;

	bool IsViewModelArmsName(std::string_view sName)
	{
		return sName.find("c_engineer_gunslinger") != std::string_view::npos
			|| (sName.find("c_models") != std::string_view::npos && sName.ends_with("_arms.mdl"));
	}

	bool IsViewModelWatchName(std::string_view sName)
	{
		return sName.find("v_watch_") != std::string_view::npos || sName.find("v_ttg_watch") != std::string_view::npos;
	}

	template <class TBuffer>
	bool FillBuffer(TBuffer* pBuffer, const void* pData, UINT uBytes)
	{
		void* pLocked = nullptr;
		if (FAILED(pBuffer->Lock(0, uBytes, &pLocked, 0)))
			return false;
		std::memcpy(pLocked, pData, uBytes);
		pBuffer->Unlock();
		return true;
	}

	bool DecodeImageToTexture(IDirect3DDevice9* pDevice, const std::vector<std::uint8_t>& vBytes, IDirect3DTexture9** ppOut)
	{
		*ppOut = nullptr;
		if (!pDevice || vBytes.empty())
			return false;

		const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		const bool bUninit = (hrInit == S_OK || hrInit == S_FALSE);

		bool bOk = false;
		do
		{
			ComPtr<IWICImagingFactory> pFactory;
			if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFactory))))
				break;

			ComPtr<IWICStream> pStream;
			if (FAILED(pFactory->CreateStream(&pStream)))
				break;
			if (FAILED(pStream->InitializeFromMemory(const_cast<BYTE*>(vBytes.data()), static_cast<DWORD>(vBytes.size()))))
				break;

			ComPtr<IWICBitmapDecoder> pDecoder;
			if (FAILED(pFactory->CreateDecoderFromStream(pStream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &pDecoder)))
				break;

			ComPtr<IWICBitmapFrameDecode> pFrame;
			if (FAILED(pDecoder->GetFrame(0, &pFrame)))
				break;

			ComPtr<IWICFormatConverter> pConv;
			if (FAILED(pFactory->CreateFormatConverter(&pConv)))
				break;
			if (FAILED(pConv->Initialize(pFrame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
				break;

			UINT uW = 0, uH = 0;
			if (FAILED(pConv->GetSize(&uW, &uH)) || uW == 0 || uH == 0 || uW > 4096 || uH > 4096)
				break;

			std::vector<std::uint8_t> vPixels(std::size_t(uW) * std::size_t(uH) * 4u);
			if (FAILED(pConv->CopyPixels(nullptr, uW * 4, static_cast<UINT>(vPixels.size()), vPixels.data())))
				break;

			ComPtr<IDirect3DTexture9> pSysTex;
			if (FAILED(pDevice->CreateTexture(uW, uH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &pSysTex, nullptr)))
				break;

			D3DLOCKED_RECT lr = {};
			if (FAILED(pSysTex->LockRect(0, &lr, nullptr, 0)))
				break;

			const std::size_t uSrcStride = std::size_t(uW) * 4u;
			auto* pDst = static_cast<std::uint8_t*>(lr.pBits);
			for (UINT y = 0; y < uH; ++y)
				std::memcpy(pDst + std::size_t(y) * std::size_t(lr.Pitch), vPixels.data() + std::size_t(y) * uSrcStride, uSrcStride);

			pSysTex->UnlockRect(0);

			ComPtr<IDirect3DTexture9> pGpuTex;
			if (FAILED(pDevice->CreateTexture(uW, uH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &pGpuTex, nullptr)))
				break;
			if (FAILED(pDevice->UpdateTexture(pSysTex.Get(), pGpuTex.Get())))
				break;

			*ppOut = pGpuTex.Detach();
			bOk = true;
		} while (false);

		if (bUninit)
			CoUninitialize();
		return bOk;
	}

	IDirect3DTexture9* CreateSolidTexture(IDirect3DDevice9* pDevice, std::uint32_t uARGB)
	{
		ComPtr<IDirect3DTexture9> pSysTex;
		if (FAILED(pDevice->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &pSysTex, nullptr)))
			return nullptr;
		D3DLOCKED_RECT lr = {};
		if (FAILED(pSysTex->LockRect(0, &lr, nullptr, 0)))
			return nullptr;
		*static_cast<std::uint32_t*>(lr.pBits) = uARGB;
		pSysTex->UnlockRect(0);

		ComPtr<IDirect3DTexture9> pGpuTex;
		if (FAILED(pDevice->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &pGpuTex, nullptr)))
			return nullptr;
		if (FAILED(pDevice->UpdateTexture(pSysTex.Get(), pGpuTex.Get())))
			return nullptr;
		return pGpuTex.Detach();
	}

	bool CaptureCameraMatrices(IMatRenderContext* pCtx, float outVP[4][4], float outEye[4])
	{
		VMatrix view, proj;
		pCtx->GetMatrix(MATERIAL_VIEW, &view);
		pCtx->GetMatrix(MATERIAL_PROJECTION, &proj);
		for (int r = 0; r < 4; ++r)
		{
			for (int c = 0; c < 4; ++c)
			{
				const float v = proj[r][0] * view[0][c] + proj[r][1] * view[1][c]
					+ proj[r][2] * view[2][c] + proj[r][3] * view[3][c];
				if (!std::isfinite(v))
					return false;
				outVP[r][c] = v;
			}
		}
		for (int i = 0; i < 3; ++i)
		{
			const float e = -(view[0][i] * view[0][3] + view[1][i] * view[1][3] + view[2][i] * view[2][3]);
			if (!std::isfinite(e))
				return false;
			outEye[i] = e;
		}
		outEye[3] = 1.f;
		return true;
	}

	// Matches Valve mathlib QuaternionMatrix (verified at 0x1808018B0 in client_build_27429267.dll).
	void QuaternionMatrix(const Quaternion& q, const Vec3& vOrigin, matrix3x4& mMatrix)
	{
		mMatrix[0][0] = 1.f - 2.f * q.y * q.y - 2.f * q.z * q.z;
		mMatrix[0][1] = 2.f * q.x * q.y - 2.f * q.w * q.z;
		mMatrix[0][2] = 2.f * q.x * q.z + 2.f * q.w * q.y;
		mMatrix[1][0] = 2.f * q.x * q.y + 2.f * q.w * q.z;
		mMatrix[1][1] = 1.f - 2.f * q.x * q.x - 2.f * q.z * q.z;
		mMatrix[1][2] = 2.f * q.y * q.z - 2.f * q.w * q.x;
		mMatrix[2][0] = 2.f * q.x * q.z - 2.f * q.w * q.y;
		mMatrix[2][1] = 2.f * q.y * q.z + 2.f * q.w * q.x;
		mMatrix[2][2] = 1.f - 2.f * q.x * q.x - 2.f * q.y * q.y;
		mMatrix[0][3] = vOrigin.x;
		mMatrix[1][3] = vOrigin.y;
		mMatrix[2][3] = vOrigin.z;
	}
}

std::string CZelenskyMode::GetModelPath() const
{
	return F::Configs.m_sConfigPath + "zelensky.ubxm";
}

void CZelenskyMode::RequestReload()
{
	m_bLoadAttempted = false;
	m_bModelLoaded = false;
	m_mProfiles.clear();
	m_mUpperBodyMasks.clear();
	m_mKazotskySeqCache.clear();
	m_mViewProfiles.clear();
	ReleaseDeviceResources();
	m_sStatus = "Reload pending...";
}

bool CZelenskyMode::ShouldReplaceLocalPlayer(CTFPlayer* pLocal) const
{
	if (!Vars::Visuals::Zelensky::Enabled.Value || G::Unload)
		return false;
	if (!I::EngineClient || !I::EngineClient->IsInGame())
		return false;
	if (!pLocal || !pLocal->IsPlayer() || !pLocal->IsAlive() || pLocal->IsAGhost() || pLocal->IsDormant())
		return false;
	if (!I::MaterialSystem || I::MaterialSystem->GetRenderBackend() != RENDER_BACKEND_D3D9)
		return false;
	if (pLocal->entindex() != I::EngineClient->GetLocalPlayer())
		return false;
	return true;
}

bool CZelenskyMode::ShouldHideLocalWearable(CBaseEntity* pEntity) const
{
	if (!Vars::Visuals::Zelensky::HideCosmetics.Value || !m_bModelLoaded
		|| m_uReadyGeneration.load(std::memory_order_acquire) != m_uGeneration.load(std::memory_order_acquire))
		return false;
	if (!pEntity || pEntity->GetClassID() != ETFClassID::CTFWearable)
		return false;
	auto* pLocal = H::Entities.GetLocal();
	if (!ShouldReplaceLocalPlayer(pLocal))
		return false;
	auto* pOwner = pEntity->GetOwnerEntity();
	if (!pOwner || pOwner != pLocal)
		return false;
	// Don't hide weapons/shields associated with weapon slots
	static const int iAssocOffset = U::NetVars.GetNetVar("CTFWearable", "m_hWeaponAssociatedWith");
	if (iAssocOffset > 0 && reinterpret_cast<const EHANDLE*>(reinterpret_cast<uintptr_t>(pEntity) + iAssocOffset)->IsValid())
		return false;
	return true;
}

bool CZelenskyMode::EnsureModelLoaded()
{
	if (m_bModelLoaded)
		return true;
	if (m_bLoadAttempted)
		return false;

	m_bLoadAttempted = true;
	const std::string sPath = GetModelPath();
	std::error_code ec;
	if (!std::filesystem::exists(sPath, ec))
	{
		m_sStatus = "Missing: unibox/zelensky.ubxm";
		Log::Info("zelensky", "Model file not found: {}", sPath);
		return false;
	}

	const auto uSize = std::filesystem::file_size(sPath, ec);
	if (ec || uSize == 0 || uSize > ZelenskyRetarget::UBXM_MAX_FILE_BYTES)
	{
		m_sStatus = "Invalid file size for zelensky.ubxm";
		Log::Warn("zelensky", "Invalid UBXM size {} for {}", uSize, sPath);
		return false;
	}

	std::ifstream f(sPath, std::ios::binary);
	if (!f)
	{
		m_sStatus = "Failed to open zelensky.ubxm";
		return false;
	}
	std::vector<std::uint8_t> vData(static_cast<std::size_t>(uSize));
	if (!f.read(reinterpret_cast<char*>(vData.data()), static_cast<std::streamsize>(uSize)))
	{
		m_sStatus = "Failed to read zelensky.ubxm";
		return false;
	}

	std::string sErr;
	if (!ZelenskyRetarget::ParseUBXM(vData.data(), vData.size(), m_tModel, &sErr))
	{
		m_sStatus = "Parse error: " + sErr;
		Log::Warn("zelensky", "Failed to parse {}: {}", sPath, sErr);
		return false;
	}

	m_tArmMesh = ZelenskyRetarget::BuildArmMesh(m_tModel);
	m_bModelLoaded = true;
	m_sStatus = std::format("Loaded ({} bones, {} mats, {} tris)",
		m_tModel.bones.size(), m_tModel.materials.size(), m_tModel.indices.size() / 3);
	Log::Info("zelensky", "Loaded {} ({} bones, {} mats, {} submeshes, {} verts, {} tris)",
		sPath, m_tModel.bones.size(), m_tModel.materials.size(),
		m_tModel.submeshes.size(), m_tModel.vertices.size(), m_tModel.indices.size() / 3);
	return true;
}

const ZelenskyRetarget::RetargetProfile* CZelenskyMode::GetProfile(const studiohdr_t* pHeader)
{
	if (!pHeader || !m_bModelLoaded || pHeader->numbones <= 0 || pHeader->numbones > MAXSTUDIOBONES)
		return nullptr;

	if (auto it = m_mProfiles.find(pHeader); it != m_mProfiles.end())
		return it->second.valid ? &it->second : nullptr;

	const auto vSrcBones = GetSourceBones(pHeader);
	if (vSrcBones.empty())
		return nullptr;

	auto [it, _] = m_mProfiles.emplace(pHeader, ZelenskyRetarget::BuildRetargetProfile(m_tModel, vSrcBones));
	Log::Info("zelensky", "Built retarget profile for '{}' (valid={}, srcBones={}, scale={:.3f})",
		pHeader->name ? pHeader->name : "unknown", it->second.valid, it->second.srcCount, it->second.heightScale);
	return it->second.valid ? &it->second : nullptr;
}

std::vector<ZelenskyRetarget::TF2BoneInfo> CZelenskyMode::GetSourceBones(const studiohdr_t* pHeader) const
{
	std::vector<ZelenskyRetarget::TF2BoneInfo> vSrcBones;
	vSrcBones.reserve(pHeader->numbones);
	for (int i = 0; i < pHeader->numbones; ++i)
	{
		auto* pBone = pHeader->pBone(i);
		if (!pBone)
			return {};
		ZelenskyRetarget::TF2BoneInfo info;
		info.name = pBone->pszName() ? pBone->pszName() : "";
		std::memcpy(info.poseToBone.m, pBone->poseToBone, sizeof(info.poseToBone.m));
		vSrcBones.push_back(std::move(info));
	}
	return vSrcBones;
}

const ZelenskyRetarget::ViewArmProfile* CZelenskyMode::GetViewProfile(const studiohdr_t* pHeader)
{
	if (!pHeader || !m_bModelLoaded || pHeader->numbones <= 0 || pHeader->numbones > MAXSTUDIOBONES)
		return nullptr;

	if (auto it = m_mViewProfiles.find(pHeader); it != m_mViewProfiles.end())
		return it->second.valid ? &it->second : nullptr;

	const auto vSrcBones = GetSourceBones(pHeader);
	if (vSrcBones.empty())
		return nullptr;

	auto [it, _] = m_mViewProfiles.emplace(pHeader, ZelenskyRetarget::BuildViewArmProfile(m_tModel, vSrcBones));
	Log::Info("zelensky", "Built viewmodel arm profile for '{}' (left={}, right={})",
		pHeader->name, it->second.side[0].valid, it->second.side[1].valid);
	return it->second.valid ? &it->second : nullptr;
}

const std::vector<float>* CZelenskyMode::GetUpperBodyMask(const studiohdr_t* pHeader)
{
	if (!pHeader || pHeader->numbones <= 0 || pHeader->numbones > MAXSTUDIOBONES)
		return nullptr;

	if (auto it = m_mUpperBodyMasks.find(pHeader); it != m_mUpperBodyMasks.end())
		return &it->second;

	std::vector<ZelenskyRetarget::BoneHierarchyInfo> vHierarchy;
	vHierarchy.reserve(pHeader->numbones);
	for (int i = 0; i < pHeader->numbones; ++i)
	{
		auto* pBone = pHeader->pBone(i);
		if (!pBone)
			return nullptr;
		vHierarchy.push_back({ pBone->pszName() ? pBone->pszName() : "", pBone->parent });
	}
	auto [it, _] = m_mUpperBodyMasks.emplace(pHeader, ZelenskyRetarget::ComputeUpperBodyMask(vHierarchy));
	return &it->second;
}

bool CZelenskyMode::BuildKazotskyPose(CTFPlayer* pLocal, CStudioHdr* pStudioHdr, const Vec3& vOrigin, const Vec3& vAngles, matrix3x4* pOutBones, int iMaxBones, float flCurTime)
{
	if (!pLocal || !pStudioHdr || !pOutBones || !I::MDLCache)
		return false;

	auto* pHeader = *reinterpret_cast<studiohdr_t**>(pStudioHdr);
	if (!pHeader || pHeader->numbones <= 0 || pHeader->numbones > MAXSTUDIOBONES || iMaxBones < pHeader->numbones)
		return false;

	CMDLCacheCriticalSection tLock(I::MDLCache);
	if (!S::CStudioHdr_SequencesAvailable.Call<bool, CStudioHdr*>(pStudioHdr))
		return false;

	const int iNumSeq = S::CStudioHdr_GetNumSeq.Call<int, CStudioHdr*>(pStudioHdr);
	int iSeq = -1;
	if (auto it = m_mKazotskySeqCache.find(pHeader); it != m_mKazotskySeqCache.end())
		iSeq = it->second;
	else
	{
		// Verify sequence count first because CStudioHdr::LookupSequence can return 0 when unavailable.
		iSeq = S::CStudioHdr_LookupSequence.Call<int, CStudioHdr*, const char*>(pStudioHdr, "taunt_russian");
		if (iSeq < 0 || iSeq >= iNumSeq)
			iSeq = -1;
		m_mKazotskySeqCache.emplace(pHeader, iSeq);
	}
	if (iSeq < 0)
		return false;

	float aKazotskyPoseParams[MAXSTUDIOPOSEPARAM] = {};
	const float flDuration = S::Studio_Duration.Call<float, CStudioHdr*, int, const float*>(pStudioHdr, iSeq, aKazotskyPoseParams);
	if (!std::isfinite(flDuration) || flDuration <= 0.05f)
		return false;

	// taunt_russian has flags=0x0 in TF2's *_animations.mdl, so wrap cycle explicitly.
	const float flCycle = ZelenskyRetarget::ComputeLoopingCycle(static_cast<double>(flCurTime), flDuration);

	const int iBoneMask = BONE_USED_BY_ANYTHING;
	Vector aKazotskyPos[MAXSTUDIOBONES] = {};
	Quaternion aKazotskyQuat[MAXSTUDIOBONES] = {};
	BoneSetupState tKazotskyState = { pStudioHdr, iBoneMask, aKazotskyPoseParams, nullptr };

	S::BoneSetup_InitPose.Call<void, CStudioHdr*, Vector*, Quaternion*, int>(
		pStudioHdr, aKazotskyPos, aKazotskyQuat, iBoneMask);
	S::BoneSetup_AccumulatePose.Call<void, BoneSetupState*, Vector*, Quaternion*, int, float, float, float, void*>(
		&tKazotskyState, aKazotskyPos, aKazotskyQuat, iSeq, flCycle, 1.f, flCurTime, nullptr);

	BoneSetupState* pKazotskyState = &tKazotskyState;
	S::BoneSetup_CalcAutoplaySequences.Call<void, BoneSetupState**, Vector*, Quaternion*, float, void*>(
		&pKazotskyState, aKazotskyPos, aKazotskyQuat, flCurTime, nullptr);

	matrix3x4 mRoot;
	Math::AngleMatrix(vAngles, mRoot);
	mRoot[0][3] = vOrigin.x;
	mRoot[1][3] = vOrigin.y;
	mRoot[2][3] = vOrigin.z;

	const float flScale = pLocal->m_flModelScale();
	if (std::fabs(flScale - 1.f) > 1e-4f)
	{
		for (int r = 0; r < 3; ++r)
			for (int c = 0; c < 3; ++c)
				mRoot[r][c] *= flScale;
	}

	matrix3x4 mLocal;
	for (int i = 0; i < pHeader->numbones; ++i)
	{
		auto* pBone = pHeader->pBone(i);
		const matrix3x4& mParent = pBone->parent < 0 ? mRoot : pOutBones[pBone->parent];
		QuaternionMatrix(aKazotskyQuat[i], aKazotskyPos[i], mLocal);
		Math::ConcatTransforms(mParent, mLocal, pOutBones[i]);
	}
	return true;
}

void CZelenskyMode::ReleaseDeviceResources()
{
	std::scoped_lock lock(s_DeviceMutex);
	m_uGeneration.fetch_add(1, std::memory_order_acq_rel);
	m_uReadyGeneration.store(0, std::memory_order_release);
	m_uWarmupGeneration.store(0, std::memory_order_release);
	m_uFailedGeneration.store(0, std::memory_order_release);
	m_bLoggedFirstDraw.store(false, std::memory_order_release);

	for (auto& mat : m_vMaterials)
	{
		if (mat.diffuse) { mat.diffuse->Release(); mat.diffuse = nullptr; }
		if (mat.normal) { mat.normal->Release(); mat.normal = nullptr; }
	}
	m_vMaterials.clear();

	if (m_pState) { m_pState->Release(); m_pState = nullptr; }
	if (m_pIB) { m_pIB->Release(); m_pIB = nullptr; }
	if (m_pVB) { m_pVB->Release(); m_pVB = nullptr; }
	if (m_pArmIB) { m_pArmIB->Release(); m_pArmIB = nullptr; }
	if (m_pArmVB) { m_pArmVB->Release(); m_pArmVB = nullptr; }
	if (m_pDecl) { m_pDecl->Release(); m_pDecl = nullptr; }
	if (m_pPS) { m_pPS->Release(); m_pPS = nullptr; }
	if (m_pVS) { m_pVS->Release(); m_pVS = nullptr; }
	m_pDevice = nullptr;
}

void CZelenskyMode::Initialize(IDirect3DDevice9* pDevice)
{
	if (!pDevice || !m_bModelLoaded || !Vars::Visuals::Zelensky::Enabled.Value)
		return;
	const std::uint64_t uGen = m_uGeneration.load(std::memory_order_acquire);
	if (m_uReadyGeneration.load(std::memory_order_acquire) == uGen
		|| m_uFailedGeneration.load(std::memory_order_acquire) == uGen)
		return;
	if (SUCCEEDED(pDevice->TestCooperativeLevel()))
		EnsureDeviceResources(pDevice);
}

bool CZelenskyMode::EnsureDeviceResources(IDirect3DDevice9* pDevice)
{
	const std::uint64_t uGen = m_uGeneration.load(std::memory_order_acquire);
	if (m_pDevice == pDevice && m_uReadyGeneration.load(std::memory_order_acquire) == uGen
		&& m_pVS && m_pPS && m_pDecl && m_pVB && m_pIB && m_pState)
		return true;

	std::scoped_lock lock(s_DeviceMutex);
	const std::uint64_t uLockedGen = m_uGeneration.load(std::memory_order_acquire);
	if (m_pDevice == pDevice && m_uReadyGeneration.load(std::memory_order_acquire) == uLockedGen
		&& m_pVS && m_pPS && m_pDecl && m_pVB && m_pIB && m_pState)
		return true;

	if (!pDevice || !m_bModelLoaded)
		return false;

	auto CleanupLocked = [&]() {
		for (auto& mat : m_vMaterials)
		{
			if (mat.diffuse) { mat.diffuse->Release(); mat.diffuse = nullptr; }
			if (mat.normal) { mat.normal->Release(); mat.normal = nullptr; }
		}
		m_vMaterials.clear();
		if (m_pState) { m_pState->Release(); m_pState = nullptr; }
		if (m_pIB) { m_pIB->Release(); m_pIB = nullptr; }
		if (m_pVB) { m_pVB->Release(); m_pVB = nullptr; }
		if (m_pArmIB) { m_pArmIB->Release(); m_pArmIB = nullptr; }
		if (m_pArmVB) { m_pArmVB->Release(); m_pArmVB = nullptr; }
		if (m_pDecl) { m_pDecl->Release(); m_pDecl = nullptr; }
		if (m_pPS) { m_pPS->Release(); m_pPS = nullptr; }
		if (m_pVS) { m_pVS->Release(); m_pVS = nullptr; }
		m_pDevice = nullptr;
		m_uReadyGeneration.store(0, std::memory_order_release);
	};

	auto FailInit = [&](const char* sStep, HRESULT hr) -> bool {
		CleanupLocked();
		m_uFailedGeneration.store(uLockedGen, std::memory_order_release);
		m_sStatus = std::format("D3D9 error in {} (0x{:08X})", sStep, static_cast<unsigned>(hr));
		Log::Warn("zelensky", "EnsureDeviceResources failed at {}: hr=0x{:08X}", sStep, static_cast<unsigned>(hr));
		return false;
	};

	CleanupLocked();

	D3DCAPS9 caps = {};
	HRESULT hr = pDevice->GetDeviceCaps(&caps);
	if (FAILED(hr)
		|| caps.VertexShaderVersion < D3DVS_VERSION(3, 0)
		|| caps.PixelShaderVersion < D3DPS_VERSION(3, 0)
		|| caps.MaxVertexShaderConst < kPaletteStartReg + kMaxPaletteBones * 3)
	{
		return FailInit("GetDeviceCaps", FAILED(hr) ? hr : E_FAIL);
	}

	m_pDevice = pDevice;

	hr = pDevice->CreateVertexShader(reinterpret_cast<const DWORD*>(ZelenskyShaders::VS_Skinned), &m_pVS);
	if (FAILED(hr))
		return FailInit("CreateVertexShader", hr);

	hr = pDevice->CreatePixelShader(reinterpret_cast<const DWORD*>(ZelenskyShaders::PS_Lit), &m_pPS);
	if (FAILED(hr))
		return FailInit("CreatePixelShader", hr);

	const D3DVERTEXELEMENT9 aDecl[] = {
		{ 0,  0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION,     0 },
		{ 0, 12, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL,       0 },
		{ 0, 24, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT,      0 },
		{ 0, 40, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD,     0 },
		{ 0, 48, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BLENDWEIGHT,  0 },
		{ 0, 64, D3DDECLTYPE_UBYTE4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BLENDINDICES, 0 },
		D3DDECL_END()
	};
	hr = pDevice->CreateVertexDeclaration(aDecl, &m_pDecl);
	if (FAILED(hr))
		return FailInit("CreateVertexDeclaration", hr);

	// Use D3DPOOL_DEFAULT (compatible with both D3D9 and D3D9Ex; D3DPOOL_MANAGED fails on D3D9Ex!)
	const UINT uVBBytes = static_cast<UINT>(m_tModel.vertices.size() * sizeof(ZelenskyRetarget::UBXMVertex));
	const UINT uIBBytes = static_cast<UINT>(m_tModel.indices.size() * sizeof(std::uint32_t));
	hr = pDevice->CreateVertexBuffer(uVBBytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &m_pVB, nullptr);
	if (FAILED(hr))
		return FailInit("CreateVertexBuffer", hr);

	hr = pDevice->CreateIndexBuffer(uIBBytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX32, D3DPOOL_DEFAULT, &m_pIB, nullptr);
	if (FAILED(hr))
		return FailInit("CreateIndexBuffer", hr);

	void* pLocked = nullptr;
	hr = m_pVB->Lock(0, uVBBytes, &pLocked, 0);
	if (FAILED(hr))
		return FailInit("VB.Lock", hr);
	std::memcpy(pLocked, m_tModel.vertices.data(), uVBBytes);
	m_pVB->Unlock();

	hr = m_pIB->Lock(0, uIBBytes, &pLocked, 0);
	if (FAILED(hr))
		return FailInit("IB.Lock", hr);
	std::memcpy(pLocked, m_tModel.indices.data(), uIBBytes);
	m_pIB->Unlock();

	if (!m_tArmMesh.indices.empty())
	{
		const UINT uArmVBBytes = static_cast<UINT>(m_tArmMesh.vertices.size() * sizeof(ZelenskyRetarget::UBXMVertex));
		const UINT uArmIBBytes = static_cast<UINT>(m_tArmMesh.indices.size() * sizeof(std::uint32_t));
		hr = pDevice->CreateVertexBuffer(uArmVBBytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &m_pArmVB, nullptr);
		if (FAILED(hr))
			return FailInit("CreateVertexBuffer(arms)", hr);
		hr = pDevice->CreateIndexBuffer(uArmIBBytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX32, D3DPOOL_DEFAULT, &m_pArmIB, nullptr);
		if (FAILED(hr))
			return FailInit("CreateIndexBuffer(arms)", hr);
		if (!FillBuffer(m_pArmVB, m_tArmMesh.vertices.data(), uArmVBBytes) || !FillBuffer(m_pArmIB, m_tArmMesh.indices.data(), uArmIBBytes))
			return FailInit("Lock(arms)", E_FAIL);
	}

	hr = pDevice->CreateStateBlock(D3DSBT_ALL, &m_pState);
	if (FAILED(hr))
		return FailInit("CreateStateBlock", hr);

	m_vMaterials.resize(m_tModel.materials.size());
	int iDecodedDiffuse = 0, iDecodedNormal = 0;
	for (std::size_t i = 0; i < m_tModel.materials.size(); ++i)
	{
		const auto& src = m_tModel.materials[i];
		auto& dst = m_vMaterials[i];
		dst.flags = src.flags;
		dst.alphaCutoff = src.alphaCutoff;
		dst.specular = src.specular;
		if (DecodeImageToTexture(pDevice, src.diffuseBytes, &dst.diffuse))
			++iDecodedDiffuse;
		else
			dst.diffuse = CreateSolidTexture(pDevice, 0xFF808080u);
		if (!src.normalBytes.empty() && DecodeImageToTexture(pDevice, src.normalBytes, &dst.normal))
			++iDecodedNormal;
	}

	m_uReadyGeneration.store(uLockedGen, std::memory_order_release);
	m_sStatus = std::format("Ready ({} tris, {}/{} tex)",
		m_tModel.indices.size() / 3, iDecodedDiffuse, m_tModel.materials.size());
	Log::Info("zelensky", "GPU resources ready: VB={}B IB={}B diffuse={}/{} normal={}",
		uVBBytes, uIBBytes, iDecodedDiffuse, m_tModel.materials.size(), iDecodedNormal);
	return true;
}

bool CZelenskyMode::DrawLocalPlayer(const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, matrix3x4* pBoneToWorld)
{
	if (!pBoneToWorld || !pInfo.pRenderable || !I::MaterialSystem || !I::EngineClient || !I::GlobalVars)
		return false;

	auto* pLocal = H::Entities.GetLocal();
	if (!ShouldReplaceLocalPlayer(pLocal))
		return false;
	if (pInfo.entity_index != pLocal->entindex())
		return false;

	// Skip depth/shadow passes cleanly or let engine skip them; don't overwrite render target shadows
	if (pInfo.flags & (STUDIO_SHADOWDEPTHTEXTURE | STUDIO_SSAODEPTHTEXTURE | STUDIO_WIREFRAME))
		return false;

	if (!EnsureModelLoaded())
		return false;

	auto* pStudioHdr = pState.m_pStudioHdr;
	if (!pStudioHdr)
		return false;

	const auto* pProfile = GetProfile(pStudioHdr);
	if (!pProfile)
		return false;

	// Always play full-body Kazotsky Kick (taunt_russian) across all animations when enabled
	const bool bUseKazotsky = ZelenskyRetarget::ShouldUseKazotskyKick(
		Vars::Visuals::Zelensky::Enabled.Value,
		Vars::Visuals::Zelensky::KazotskyKick.Value,
		pLocal->IsAlive(),
		pLocal->IsAGhost());
	m_bLastKazotsky = bUseKazotsky;

	const Vec3 vRenderOrigin = pInfo.origin;
	const Vec3 vRenderAngles = { 0.f, pInfo.angles.y, 0.f };

	matrix3x4 aKazotskyBones[MAXSTUDIOBONES];
	const matrix3x4* pPoseSource = pBoneToWorld;
	if (bUseKazotsky)
	{
		if (auto* pAnimStudio = pLocal->GetModelPtr())
		{
			if (BuildKazotskyPose(pLocal, pAnimStudio, vRenderOrigin, vRenderAngles, aKazotskyBones, MAXSTUDIOBONES, I::GlobalVars->curtime))
				pPoseSource = aKazotskyBones;
		}
	}

	ZelenskyRetarget::RetargetParams tParams;
	tParams.entityOrigin = { vRenderOrigin.x, vRenderOrigin.y, vRenderOrigin.z };
	tParams.entityScale = std::max(0.1f, pLocal->m_flModelScale());
	tParams.extraScale = std::clamp(Vars::Visuals::Zelensky::Scale.Value, 0.5f, 2.0f);
	tParams.autoScale = Vars::Visuals::Zelensky::AutoScale.Value;

	static_assert(sizeof(matrix3x4) == sizeof(ZelenskyRetarget::Mat3x4));
	const auto* pSrcMats = reinterpret_cast<const ZelenskyRetarget::Mat3x4*>(pPoseSource);
	if (!ZelenskyRetarget::RetargetPose(m_tModel, *pProfile, pSrcMats, pStudioHdr->numbones, tParams, m_vSkinning))
		return false;

	auto* pCtx = I::MaterialSystem->GetRenderContext();
	if (!pCtx)
		return false;
	const auto tCtxGuard = std::unique_ptr<IMatRenderContext, void(*)(IMatRenderContext*)>(pCtx, [](auto* p) { p->Release(); });

	return QueueMesh(pCtx, false, false, 1.f);
}

bool CZelenskyMode::IsReplacingViewModelArms(CBaseEntity* pViewModel) const
{
	if (!Vars::Visuals::Zelensky::ViewmodelArms.Value || !pViewModel || !I::ModelInfoClient || !m_pArmVB
		|| m_uReadyGeneration.load(std::memory_order_acquire) != m_uGeneration.load(std::memory_order_acquire)
		|| !ShouldReplaceLocalPlayer(H::Entities.GetLocal()))
		return false;
	const char* sName = I::ModelInfoClient->GetModelName(pViewModel->GetModel());
	return sName && IsViewModelArmsName(sName);
}

EZelenskyViewModel CZelenskyMode::DrawViewModel(const DrawModelState_t& pState, const ModelRenderInfo_t& pInfo, const matrix3x4* pBoneToWorld, matrix3x4* pOutBones)
{
	const studiohdr_t* pStudioHdr = pState.m_pStudioHdr;
	if (!pBoneToWorld || !pStudioHdr || !I::MaterialSystem || !I::EngineClient
		|| !Vars::Visuals::Zelensky::Enabled.Value || !Vars::Visuals::Zelensky::ViewmodelArms.Value)
		return EZelenskyViewModel::Engine;
	if (pInfo.flags & (STUDIO_SHADOWDEPTHTEXTURE | STUDIO_SSAODEPTHTEXTURE | STUDIO_WIREFRAME))
		return EZelenskyViewModel::Engine;

	const std::string_view sName = pStudioHdr->name;
	const bool bArms = IsViewModelArmsName(sName);
	const bool bWatch = !bArms && IsViewModelWatchName(sName);
	if (!bArms && !bWatch)
		return EZelenskyViewModel::Engine;

	auto* pLocal = H::Entities.GetLocal();
	if (!ShouldReplaceLocalPlayer(pLocal) || !EnsureModelLoaded())
		return EZelenskyViewModel::Engine;

	const auto* pProfile = GetViewProfile(pStudioHdr);
	if (!pProfile || !ZelenskyRetarget::RetargetViewArms(m_tModel, *pProfile,
		reinterpret_cast<const ZelenskyRetarget::Mat3x4*>(pBoneToWorld), pStudioHdr->numbones, m_vSkinning))
		return EZelenskyViewModel::Engine;

	auto* pCtx = I::MaterialSystem->GetRenderContext();
	if (!pCtx)
		return EZelenskyViewModel::Engine;
	const auto tCtxGuard = std::unique_ptr<IMatRenderContext, void(*)(IMatRenderContext*)>(pCtx, [](auto* p) { p->Release(); });

	if (!QueueMesh(pCtx, true, G::FlipViewmodels, pLocal->InCond(TF_COND_STEALTHED) ? 0.25f : 1.f))
		return EZelenskyViewModel::Engine;
	if (bArms)
		return EZelenskyViewModel::Replaced;

	for (int i = 0; i < pStudioHdr->numbones; ++i)
	{
		std::memcpy(pOutBones[i], pBoneToWorld[i], sizeof(matrix3x4));
		auto* pBone = pStudioHdr->pBone(i);
		const std::string_view sBone = pBone && pBone->pszName() ? pBone->pszName() : "";
		if (!sBone.starts_with("bip_") && sBone != "Sleeve_Control" && sBone != "Wrist_Control")
			continue;
		for (int r = 0; r < 3; ++r)
		{
			for (int c = 0; c < 3; ++c)
				pOutBones[i][r][c] = 0.f;
			pOutBones[i][r][3] = pBoneToWorld[0][r][3];
		}
	}
	return EZelenskyViewModel::EngineWithBones;
}

bool CZelenskyMode::RequestDeviceResources(IMatRenderContext* pCtx)
{
	const std::uint64_t uExpectedGen = m_uGeneration.load(std::memory_order_acquire);
	if (m_uReadyGeneration.load(std::memory_order_acquire) == uExpectedGen)
		return true;

	if (I::DirectXDevice && m_uFailedGeneration.load(std::memory_order_acquire) != uExpectedGen)
	{
		std::uint64_t uPrev = m_uWarmupGeneration.load(std::memory_order_acquire);
		if (uPrev != uExpectedGen && m_uWarmupGeneration.compare_exchange_strong(uPrev, uExpectedGen, std::memory_order_acq_rel))
		{
			pCtx->Flush(false);
			QueueRenderCall(pCtx, [this, pDev = I::DirectXDevice]() {
				if (!G::Unload && pDev && SUCCEEDED(pDev->TestCooperativeLevel()))
					EnsureDeviceResources(pDev);
			});
		}
	}
	return false;
}

bool CZelenskyMode::QueueMesh(IMatRenderContext* pCtx, bool bArms, bool bFlip, float flAlpha)
{
	if (!RequestDeviceResources(pCtx))
		return false;
	const std::uint64_t uExpectedGen = m_uGeneration.load(std::memory_order_acquire);

	CameraUniforms tCam;
	if (!CaptureCameraMatrices(pCtx, tCam.viewProjection, tCam.eye))
		return false;

	Vec3 vAmbient = { 0.45f, 0.45f, 0.48f };
	I::EngineClient->GetAmbientLightColor(vAmbient);
	tCam.ambient[0] = std::clamp(vAmbient.x * 1.15f + 0.14f, 0.18f, 1.0f);
	tCam.ambient[1] = std::clamp(vAmbient.y * 1.15f + 0.14f, 0.18f, 1.0f);
	tCam.ambient[2] = std::clamp(vAmbient.z * 1.15f + 0.16f, 0.20f, 1.0f);
	tCam.ambient[3] = std::clamp(I::RenderView ? I::RenderView->GetBlend() : 1.f, 0.f, 1.f) * flAlpha;

	tCam.sunColor[0] = 0.85f;
	tCam.sunColor[1] = 0.82f;
	tCam.sunColor[2] = 0.76f;
	tCam.sunColor[3] = 0.25f;

	// Key light from above/front-right
	tCam.sunDir[0] = 0.45f;
	tCam.sunDir[1] = 0.35f;
	tCam.sunDir[2] = 0.82f;
	tCam.sunDir[3] = 0.f;

	// Copy per-frame skinning matrices into a shared buffer for queued execution
	auto pSkinCopy = std::make_shared<std::vector<ZelenskyRetarget::Mat3x4>>(m_vSkinning);

	pCtx->Flush(false);
	return QueueRenderCall(pCtx, [this, tCam, pSkinCopy, uExpectedGen, bArms, bFlip]() {
		if (G::Unload || uExpectedGen != m_uGeneration.load(std::memory_order_acquire)
			|| uExpectedGen != m_uReadyGeneration.load(std::memory_order_acquire))
			return;

		std::scoped_lock lock(s_DeviceMutex);
		IDirect3DDevice9* pDevice = m_pDevice;
		if (!pDevice || FAILED(pDevice->TestCooperativeLevel())
			|| !m_pState || !m_pVS || !m_pPS || !m_pDecl || !m_pVB || !m_pIB || (bArms && (!m_pArmVB || !m_pArmIB)))
			return;
		if (FAILED(m_pState->Capture()))
			return;

		struct StateRestore
		{
			IDirect3DStateBlock9* pState;
			~StateRestore() { pState->Apply(); }
		} tRestore{ m_pState };

		const bool bTranslucent = tCam.ambient[3] < 0.99f;

		pDevice->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
		pDevice->SetRenderState(D3DRS_ZWRITEENABLE, bTranslucent ? FALSE : TRUE);
		pDevice->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		pDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		pDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, bTranslucent ? TRUE : FALSE);
		pDevice->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
		pDevice->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		pDevice->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		pDevice->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		pDevice->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
		pDevice->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
		pDevice->SetRenderState(D3DRS_DEPTHBIAS, 0);
		pDevice->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0);
		pDevice->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		pDevice->SetRenderState(D3DRS_TWOSIDEDSTENCILMODE, FALSE);
		pDevice->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
		pDevice->SetRenderState(D3DRS_LIGHTING, FALSE);
		pDevice->SetRenderState(D3DRS_FOGENABLE, FALSE);
		pDevice->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
		pDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);

		pDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
		pDevice->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
		pDevice->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		pDevice->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
		pDevice->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
		pDevice->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
		pDevice->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
		pDevice->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		pDevice->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
		pDevice->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);

		pDevice->SetVertexShader(m_pVS);
		pDevice->SetPixelShader(m_pPS);
		pDevice->SetVertexDeclaration(m_pDecl);
		pDevice->SetStreamSource(0, bArms ? m_pArmVB : m_pVB, 0, sizeof(ZelenskyRetarget::UBXMVertex));
		pDevice->SetStreamSourceFreq(0, 1);
		pDevice->SetIndices(bArms ? m_pArmIB : m_pIB);

		pDevice->SetVertexShaderConstantF(0, &tCam.viewProjection[0][0], 4);
		pDevice->SetVertexShaderConstantF(4, tCam.eye, 1);

		const UINT uVertCount = static_cast<UINT>(bArms ? m_tArmMesh.vertices.size() : m_tModel.vertices.size());
		float aPalette[kMaxPaletteBones * 3][4] = {};

		int iDraws = 0;
		for (const auto& sm : bArms ? m_tArmMesh.submeshes : m_tModel.submeshes)
		{
			if (sm.materialIndex >= m_vMaterials.size())
				continue;
			const auto& mat = m_vMaterials[sm.materialIndex];
			if (!mat.diffuse)
				continue;

			const std::size_t uPalCount = std::min<std::size_t>(sm.palette.size(), kMaxPaletteBones);
			for (std::size_t pi = 0; pi < uPalCount; ++pi)
			{
				const std::uint16_t gb = sm.palette[pi];
				if (gb < pSkinCopy->size())
					std::memcpy(aPalette[pi * 3], (*pSkinCopy)[gb].m, sizeof(float) * 12);
			}
			pDevice->SetVertexShaderConstantF(kPaletteStartReg, &aPalette[0][0], static_cast<UINT>(uPalCount * 3));

			const bool bAlphaTest = (mat.flags & ZelenskyRetarget::MAT_FLAG_ALPHATEST) != 0;
			const bool bTwoSided = (mat.flags & ZelenskyRetarget::MAT_FLAG_TWOSIDED) != 0;
			const bool bHasNormal = (mat.flags & ZelenskyRetarget::MAT_FLAG_HAS_NORMAL) != 0 && mat.normal != nullptr;

			// Blender CCW triangles are CCW in D3D9 screen space; D3DCULL_CW keeps front faces.
			pDevice->SetRenderState(D3DRS_CULLMODE, bTwoSided ? D3DCULL_NONE : bFlip ? D3DCULL_CCW : D3DCULL_CW);

			float aSunColor[4] = { tCam.sunColor[0], tCam.sunColor[1], tCam.sunColor[2], mat.specular };
			float aSunDir[4] = { tCam.sunDir[0], tCam.sunDir[1], tCam.sunDir[2], bHasNormal ? 1.f : 0.f };
			float aMatParams[4] = { mat.alphaCutoff, bAlphaTest ? 1.f : 0.f, 0.22f, 0.f };

			pDevice->SetPixelShaderConstantF(0, tCam.ambient, 1);
			pDevice->SetPixelShaderConstantF(1, aSunColor, 1);
			pDevice->SetPixelShaderConstantF(2, aSunDir, 1);
			pDevice->SetPixelShaderConstantF(3, aMatParams, 1);

			pDevice->SetTexture(0, mat.diffuse);
			pDevice->SetTexture(1, bHasNormal ? mat.normal : mat.diffuse);

			if (SUCCEEDED(pDevice->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, uVertCount, sm.indexOffset, sm.indexCount / 3)))
				++iDraws;
		}
		if (iDraws > 0 && !m_bLoggedFirstDraw.exchange(true, std::memory_order_acq_rel))
			Log::Info("zelensky", "Rendered first frame ({} submesh draws)", iDraws);
	});
}

void CZelenskyMode::OnDeviceLost()
{
	ReleaseDeviceResources();
}

void CZelenskyMode::OnLevelShutdown()
{
	m_mProfiles.clear();
	m_mUpperBodyMasks.clear();
	m_mKazotskySeqCache.clear();
	m_mViewProfiles.clear();
	m_bLastKazotsky = false;
}

void CZelenskyMode::Unload()
{
	OnLevelShutdown();
	ReleaseDeviceResources();
	m_tModel = {};
	m_tArmMesh = {};
	m_bModelLoaded = false;
	m_bLoadAttempted = false;
}
#endif
