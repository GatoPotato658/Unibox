#pragma once
#include "../../SDK/SDK.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace BoneReconst
{
	constexpr int MAX_LAYERS = 15;
	constexpr int CYCLE_SAMPLES = 6;
	constexpr float CYCLE_ERROR_MIN = 0.03f;

	struct Layer_t
	{
		int m_iSequence = -1;
		float m_flCycle = 0.f;
		float m_flWeight = 0.f;
		int m_iOrder = 0;
	};

	struct Pose_t
	{
		CStudioHdr* m_pStudio = nullptr;
		studiohdr_t* m_pHeader = nullptr;
		Vec3 m_vOrigin = {};
		Vec3 m_vAngles = {};
		float m_aPoseParameters[MAXSTUDIOPOSEPARAM] = {};
		float m_aControllers[MAXSTUDIOBONECTRLS] = {};
		Layer_t m_aLayers[MAX_LAYERS] = {};
		int m_iLayerCount = 0;
		int m_iSequence = 0;
		float m_flCycle = 0.f;
		float m_flCycleError = 0.f;
		float m_flModelScale = 1.f;
		float m_flTime = 0.f;
		bool m_bValid = false;
	};

	struct Job_t
	{
		const Pose_t* m_pPose = nullptr;
		matrix3x4* m_pBones = nullptr;
		int m_nMaxBones = MAXSTUDIOBONES;
		int m_iBoneMask = BONE_USED_BY_HITBOX;
		bool* m_pInvalid = nullptr;
		bool m_bBuilt = false;
	};

	bool UsesReconstruction(CBaseAnimating* pEntity);
	bool CapturePose(CBaseAnimating* pEntity, Pose_t& tPose, const Vec3& vOrigin, float flTime);
	bool BuildBones(const Pose_t& tPose, matrix3x4* pBones, int nMaxBones, int iBoneMask);
	void BuildBonesParallel(std::vector<Job_t>& vJobs);
	void Shutdown();
}
