#include "BoneReconst.h"

namespace BoneReconst
{
	bool UsesReconstruction(CBaseAnimating* pEntity)
	{
		return pEntity && pEntity->IsPlayer() && (Vars::Aimbot::Hitscan::BoneReconstruction.Value || pEntity->UsesAimStudio());
	}

	bool CapturePose(CBaseAnimating* pEntity, Pose_t& tPose, const Vec3& vOrigin, float flTime)
	{
		tPose = {};
		if (!pEntity)
			return false;

		CMDLCacheCriticalSection tLock(I::MDLCache);

		auto pStudio = pEntity->GetModelPtr();
		auto pHeader = pEntity->GetStudiomodel();
		if (!pStudio || !pHeader || pHeader->numbones <= 0 || pHeader->numbones > MAXSTUDIOBONES)
			return false;
		if (!S::CStudioHdr_SequencesAvailable.Call<bool, CStudioHdr*>(pStudio))
			return false;

		const int iSequences = S::CStudioHdr_GetNumSeq.Call<int, CStudioHdr*>(pStudio);
		const int iSequence = pEntity->m_nSequence();
		if (iSequences <= 0 || iSequence < 0 || iSequence >= iSequences)
			return false;

		tPose.m_pStudio = pStudio;
		tPose.m_pHeader = pHeader;
		tPose.m_vOrigin = vOrigin;
		tPose.m_vAngles = pEntity->GetRenderAngles();
		if (pEntity->IsPlayer())
			tPose.m_vAngles.x = tPose.m_vAngles.z = 0.f;
		tPose.m_iSequence = iSequence;
		tPose.m_flCycle = pEntity->m_flCycle();
		if (pEntity->IsPlayer())
			tPose.m_flCycleError = H::Entities.GetCycleError(pEntity->entindex());
		tPose.m_flModelScale = pEntity->m_flModelScale();
		tPose.m_flTime = flTime;

		memcpy(tPose.m_aPoseParameters, pEntity->m_flPoseParameter().data(), sizeof(tPose.m_aPoseParameters));
		memcpy(tPose.m_aControllers, &pEntity->m_flEncodedController(), sizeof(tPose.m_aControllers));

		auto& tOverlays = pEntity->m_AnimOverlay();
		const int iCount = std::min(tOverlays.Count(), MAX_LAYERS);
		for (int i = 0; i < iCount; i++)
		{
			const auto& tLayer = tOverlays[i];
			if (tLayer.m_nSequence < 0 || tLayer.m_nSequence >= iSequences)
				continue;

			auto& tOut = tPose.m_aLayers[tPose.m_iLayerCount++];
			tOut.m_iSequence = tLayer.m_nSequence;
			tOut.m_flCycle = tLayer.m_flCycle;
			tOut.m_flWeight = tLayer.m_flWeight;
			tOut.m_iOrder = tLayer.m_nOrder;
		}

		tPose.m_bValid = !pEntity->UsesAimStudio() || pEntity->MapAimPose(tPose);
		return tPose.m_bValid;
	}

	static bool BuildBones(const Pose_t& tPose, float flCycle, matrix3x4* pBones, int nMaxBones, int iBoneMask)
	{
		if (!tPose.m_bValid || !tPose.m_pStudio || !tPose.m_pHeader || !pBones)
			return false;

		CMDLCacheCriticalSection tLock(I::MDLCache);

		auto pHeader = tPose.m_pHeader;
		if (!S::CStudioHdr_SequencesAvailable.Call<bool, CStudioHdr*>(tPose.m_pStudio) ||
			pHeader->numbones <= 0 || pHeader->numbones > MAXSTUDIOBONES || nMaxBones < pHeader->numbones)
			return false;

		Vector aPos[MAXSTUDIOBONES] = {};
		Quaternion aQuat[MAXSTUDIOBONES] = {};
		BoneSetupState tState = { tPose.m_pStudio, iBoneMask, tPose.m_aPoseParameters, nullptr };

		S::BoneSetup_InitPose.Call<void, CStudioHdr*, Vector*, Quaternion*, int>(
			tPose.m_pStudio, aPos, aQuat, iBoneMask);
		S::BoneSetup_AccumulatePose.Call<void, BoneSetupState*, Vector*, Quaternion*, int, float, float, float, void*>(
			&tState, aPos, aQuat, tPose.m_iSequence, flCycle, 1.f, tPose.m_flTime, nullptr);

		int aSorted[MAX_LAYERS];
		for (int i = 0; i < MAX_LAYERS; i++)
			aSorted[i] = -1;

		for (int i = 0; i < tPose.m_iLayerCount; i++)
		{
			const auto& tLayer = tPose.m_aLayers[i];
			if (tLayer.m_flWeight > 0.f && tLayer.m_iSequence >= 0 &&
				tLayer.m_iOrder >= 0 && tLayer.m_iOrder < MAX_LAYERS)
				aSorted[tLayer.m_iOrder] = i;
		}

		for (int i = 0; i < MAX_LAYERS; i++)
		{
			if (aSorted[i] < 0)
				continue;

			const auto& tLayer = tPose.m_aLayers[aSorted[i]];
			S::BoneSetup_AccumulatePose.Call<void, BoneSetupState*, Vector*, Quaternion*, int, float, float, float, void*>(
				&tState, aPos, aQuat, tLayer.m_iSequence, tLayer.m_flCycle, std::min(tLayer.m_flWeight, 1.f), tPose.m_flTime, nullptr);
		}

		BoneSetupState* pState = &tState;
		S::BoneSetup_CalcAutoplaySequences.Call<void, BoneSetupState**, Vector*, Quaternion*, float, void*>(
			&pState, aPos, aQuat, tPose.m_flTime, nullptr);

		if (pHeader->numbonecontrollers > 0)
		{
			S::BoneSetup_CalcBoneAdj.Call<void, CStudioHdr*, Vector*, Quaternion*, const float*, int>(
				tPose.m_pStudio, aPos, aQuat, tPose.m_aControllers, iBoneMask);
		}

		matrix3x4 mRoot;
		Math::AngleMatrix(tPose.m_vAngles, mRoot);
		mRoot[0][3] = tPose.m_vOrigin.x;
		mRoot[1][3] = tPose.m_vOrigin.y;
		mRoot[2][3] = tPose.m_vOrigin.z;

		const float flScale = tPose.m_flModelScale;
		if (flScale < 0.99999988f || flScale > 1.0000001f)
		{
			for (int iRow = 0; iRow < 3; iRow++)
			{
				mRoot[iRow][0] *= flScale;
				mRoot[iRow][1] *= flScale;
				mRoot[iRow][2] *= flScale;
			}
		}

		matrix3x4 mLocal;
		for (int i = 0; i < pHeader->numbones; i++)
		{
			auto pBone = pHeader->pBone(i);
			const matrix3x4& mParent = pBone->parent < 0 ? mRoot : pBones[pBone->parent];
			if (!(pBone->flags & iBoneMask))
			{
				memcpy(pBones[i], mParent, sizeof(matrix3x4));
				continue;
			}

			Math::QuaternionMatrix(aQuat[i], aPos[i], mLocal);
			Math::ConcatTransforms(mParent, mLocal, pBones[i]);
		}

		return true;
	}

	static void Orthogonalize(matrix3x4& mBone, float flScale)
	{
		Vec3 vX = { mBone[0][0], mBone[1][0], mBone[2][0] };
		Vec3 vY = { mBone[0][1], mBone[1][1], mBone[2][1] };
		vX.Normalize();
		vY -= vX * vX.Dot(vY);
		vY.Normalize();
		const Vec3 vZ = vX.Cross(vY);
		for (int iRow = 0; iRow < 3; iRow++)
		{
			mBone[iRow][0] = vX[iRow] * flScale;
			mBone[iRow][1] = vY[iRow] * flScale;
			mBone[iRow][2] = vZ[iRow] * flScale;
		}
	}

	bool BuildBones(const Pose_t& tPose, matrix3x4* pBones, int nMaxBones, int iBoneMask)
	{
		if (tPose.m_flCycleError < CYCLE_ERROR_MIN)
			return BuildBones(tPose, tPose.m_flCycle, pBones, nMaxBones, iBoneMask);

		const int iBones = tPose.m_pHeader ? tPose.m_pHeader->numbones : 0;
		if (iBones <= 0 || iBones > MAXSTUDIOBONES)
			return false;

		matrix3x4 aSample[MAXSTUDIOBONES];
		for (int i = 0; i < CYCLE_SAMPLES; i++)
		{
			float flCycle = tPose.m_flCycle + tPose.m_flCycleError * ((2 * i + 1) / float(CYCLE_SAMPLES) - 1.f);
			flCycle -= std::floor(flCycle);
			if (!BuildBones(tPose, flCycle, i ? aSample : pBones, i ? MAXSTUDIOBONES : nMaxBones, iBoneMask))
				return false;

			for (int iBone = 0; i && iBone < iBones; iBone++)
			{
				for (int iRow = 0; iRow < 3; iRow++)
				{
					for (int iColumn = 0; iColumn < 4; iColumn++)
						pBones[iBone][iRow][iColumn] += aSample[iBone][iRow][iColumn];
				}
			}
		}

		for (int iBone = 0; iBone < iBones; iBone++)
		{
			for (int iRow = 0; iRow < 3; iRow++)
				pBones[iBone][iRow][3] /= CYCLE_SAMPLES;
			Orthogonalize(pBones[iBone], tPose.m_flModelScale);
		}
		return true;
	}

	class CWorkerPool
	{
	public:
		using Task_t = std::function<void(std::size_t)>;

		~CWorkerPool() { Stop(); }

		void Run(std::size_t uCount, const Task_t& tTask)
		{
			if (uCount < 2)
			{
				for (std::size_t i = 0; i < uCount; i++)
					tTask(i);
				return;
			}

			if (m_vThreads.empty())
				Start(std::clamp(std::thread::hardware_concurrency() / 4, 1u, 3u));

			if (m_vThreads.empty() || !m_mRun.try_lock())
			{
				for (std::size_t i = 0; i < uCount; i++)
					tTask(i);
				return;
			}
			std::lock_guard<std::mutex> tRunLock(m_mRun, std::adopt_lock);

			{
				std::lock_guard<std::mutex> tStateLock(m_mState);
				m_pTask = &tTask;
				m_uCount = uCount;
				m_uNext.store(0, std::memory_order_relaxed);
				m_uActive = m_vThreads.size();
				++m_uGeneration;
			}
			m_cvWork.notify_all();

			for (;;)
			{
				const std::size_t uIndex = m_uNext.fetch_add(1, std::memory_order_relaxed);
				if (uIndex >= uCount)
					break;
				tTask(uIndex);
			}

			std::unique_lock<std::mutex> tStateLock(m_mState);
			m_cvDone.wait(tStateLock, [&] { return m_uActive == 0; });
			m_pTask = nullptr;
		}

		void Stop()
		{
			std::lock_guard<std::mutex> tRunLock(m_mRun);
			if (m_vThreads.empty())
				return;

			{
				std::lock_guard<std::mutex> tStateLock(m_mState);
				m_bStop = true;
			}
			m_cvWork.notify_all();

			for (auto& tThread : m_vThreads)
			{
				if (tThread.joinable())
					tThread.join();
			}
			m_vThreads.clear();

			std::lock_guard<std::mutex> tStateLock(m_mState);
			m_bStop = false;
			m_pTask = nullptr;
		}

	private:
		void Start(unsigned uThreads)
		{
			for (unsigned i = 0; i < uThreads; i++)
				m_vThreads.emplace_back(&CWorkerPool::WorkerMain, this);
		}

		void WorkerMain()
		{
			unsigned uGeneration = 0;
			std::unique_lock<std::mutex> tStateLock(m_mState);
			while (true)
			{
				m_cvWork.wait(tStateLock, [&] { return m_bStop || m_uGeneration != uGeneration; });
				if (m_bStop)
					return;

				uGeneration = m_uGeneration;
				const Task_t* pTask = m_pTask;
				const std::size_t uCount = m_uCount;
				tStateLock.unlock();

				for (;;)
				{
					const std::size_t uIndex = m_uNext.fetch_add(1, std::memory_order_relaxed);
					if (uIndex >= uCount)
						break;
					(*pTask)(uIndex);
				}

				tStateLock.lock();
				if (--m_uActive == 0)
					m_cvDone.notify_all();
			}
		}

		std::vector<std::thread> m_vThreads = {};
		std::mutex m_mRun = {};
		std::mutex m_mState = {};
		std::condition_variable m_cvWork = {};
		std::condition_variable m_cvDone = {};
		std::atomic<std::size_t> m_uNext{ 0 };
		const Task_t* m_pTask = nullptr;
		std::size_t m_uCount = 0;
		unsigned m_uGeneration = 0;
		std::size_t m_uActive = 0;
		bool m_bStop = false;
	};

	static CWorkerPool s_tPool;

	void BuildBonesParallel(std::vector<Job_t>& vJobs)
	{
		s_tPool.Run(vJobs.size(), [&](std::size_t uIndex)
		{
			auto& tJob = vJobs[uIndex];
			tJob.m_bBuilt = BuildBones(*tJob.m_pPose, tJob.m_pBones, tJob.m_nMaxBones, tJob.m_iBoneMask);
			if (!tJob.m_bBuilt && tJob.m_pInvalid)
				*tJob.m_pInvalid = true;
		});
	}

	void Shutdown()
	{
		s_tPool.Stop();
	}
}
