#include "Profiler.h"
#include "../Log/Log.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <fstream>
#include <locale>
#include <memory>
#include <mutex>
#include <sstream>
#include <string_view>

namespace Profiler
{
	namespace
	{
		constexpr size_t HistoryCapacity = 1200;
		constexpr size_t FrameGraphCapacity = 180;
		constexpr double WindowMs = 500.0;
		constexpr unsigned MaxDepth = 128;
		constexpr size_t CacheSize = 256;

		struct AtomicCounter
		{
			std::atomic<std::int64_t> self{ 0 };
			std::atomic<std::int64_t> inclusive{ 0 };
			std::atomic<std::int64_t> maxCall{ 0 };
			std::atomic<std::uint64_t> calls{ 0 };
			std::atomic<std::uint64_t> items{ 0 };
			std::atomic<std::uint64_t> hits{ 0 };
			std::atomic<std::uint64_t> misses{ 0 };
			std::atomic<std::uint64_t> growths{ 0 };

			void UpdateMaxCall(std::int64_t iValue) noexcept
			{
				auto iCur = maxCall.load(std::memory_order_relaxed);
				while (iValue > iCur && !maxCall.compare_exchange_weak(iCur, iValue, std::memory_order_relaxed))
				{
				}
			}
		};

		struct MergedNode;

		struct ThreadNode
		{
			std::string name;
			bool isEngine = false;
			ThreadNode* parent = nullptr;
			std::vector<std::unique_ptr<ThreadNode>> children;
			AtomicCounter pending;
			MergedNode* merged = nullptr;
			const std::vector<std::unique_ptr<MergedNode>>* mergedTarget = nullptr;
		};

		struct MergedNode
		{
			std::string name;
			bool isEngine = false;
			bool isWorker = false;
			std::vector<std::unique_ptr<MergedNode>> children;
			double sumMs = 0, peakMs = 0, sessionPeakMs = 0;
			double inclusiveSumMs = 0, inclusivePeakMs = 0, maxCallMs = 0;
			std::uint64_t totalCalls = 0;
			std::uint64_t intervalsWithCalls = 0, peakCallsPerInterval = 0;
			WorkCounts work = {};
			double intervalSelfMs = 0, intervalInclusiveMs = 0, intervalMaxCallMs = 0;
			std::uint64_t intervalCalls = 0;
			WorkCounts intervalWork = {};
		};

		struct ThreadSlot
		{
			std::mutex treeMutex;
			std::vector<std::unique_ptr<ThreadNode>> roots;
			std::string threadName;
			bool isWorker = false;
			std::uint64_t epoch = 0;
			bool registered = false;

			~ThreadSlot();
		};

		struct ActiveScope
		{
			ThreadNode* node = nullptr;
			std::int64_t start = 0, child = 0;
			std::uint64_t token = 0;
			WorkCounts work = {};
		};

		struct State
		{
			std::mutex mutex;
			std::vector<ThreadSlot*> slots;
			std::vector<std::unique_ptr<MergedNode>> roots;
			std::array<std::shared_ptr<const Snapshot>, HistoryCapacity> history;
			std::array<FrameSample, FrameGraphCapacity> frameGraph;
			size_t frameGraphHead = 0, frameGraphCount = 0;
			std::uint64_t sequence = 0, cpuAtStart = 0, cpuAtLastFrame = 0, totalFrames = 0;
			std::int64_t lastFrame = 0;
			double elapsedMs = 0, framePeakMs = 0, sessionFramePeakMs = 0;
			double sessionElapsedMs = 0, previousCollectionMs = 0, collectionSumMs = 0, collectionPeakMs = 0;
			std::vector<double> frameTimes;
			unsigned frames = 0;
		};

		std::atomic<bool> s_bShutdown = false;
		std::atomic<std::uint64_t> s_uResetEpoch = 1;
		std::atomic<std::uint64_t> s_uDroppedScopes = 0;
		std::atomic<std::uint64_t> s_uCollectorFailures = 0;
		thread_local ThreadSlot s_tSlot = {};
		thread_local std::array<ActiveScope, MaxDepth> s_aScopes = {};
		thread_local unsigned s_iDepth = 0;
		thread_local std::uint64_t s_iToken = 0;
		thread_local std::array<ThreadNode*, CacheSize> s_aCache = {};

		State& GetState()
		{
			static State* s_pState = new State();
			return *s_pState;
		}

		std::int64_t Now() noexcept
		{
			LARGE_INTEGER tCounter = {};
			QueryPerformanceCounter(&tCounter);
			return tCounter.QuadPart;
		}

		double ToMs(std::int64_t iTicks) noexcept
		{
			static const double flMsPerTick = []()
			{
				LARGE_INTEGER tFrequency = {};
				QueryPerformanceFrequency(&tFrequency);
				return tFrequency.QuadPart > 0 ? 1000.0 / double(tFrequency.QuadPart) : 0.0;
			}();
			return double(iTicks) * flMsPerTick;
		}

		std::uint64_t ProcessCpu() noexcept
		{
			FILETIME tCreation = {}, tExit = {}, tKernel = {}, tUser = {};
			if (!GetProcessTimes(GetCurrentProcess(), &tCreation, &tExit, &tKernel, &tUser))
				return 0;
			const auto Ticks = [](const FILETIME& tTime)
			{
				return (std::uint64_t(tTime.dwHighDateTime) << 32) | tTime.dwLowDateTime;
			};
			return Ticks(tKernel) + Ticks(tUser);
		}

		bool IsEngineName(std::string_view sName) noexcept
		{
			return sName.starts_with("Engine.") || sName.starts_with("Engine::");
		}

		int RootSortOrder(std::string_view sName, bool bWorker) noexcept
		{
			if (bWorker || sName == "Workers")
				return 900;
			if (sName == "Hook.CL_Move") return 10;
			if (sName == "CreateMove") return 15;
			if (sName == "Engine.RunSimulation") return 20;
			if (sName == "Hook.FrameStageNotify") return 30;
			if (sName == "Hook.VGuiPaint") return 40;
			if (sName == "Hook.PaintTraverse") return 45;
			if (sName == "Hook.PostScreenEffects") return 50;
			if (sName == "Hook.RenderView") return 55;
			if (sName == "Hook.DrawViewModels") return 60;
			if (sName == "Hook.DrawModelExecute") return 70;
			if (sName == "Hook.DrawModelSetup") return 72;
			if (sName == "Hook.SelectLod") return 74;
			if (sName == "Hook.InternalDrawModel") return 76;
			if (sName == "Hook.ViewModelDrawModel") return 78;
			if (sName == "Hook.ForcedMaterialOverride") return 80;
			if (sName == "Hook.Present") return 90;
			if (sName == "Hook.DeviceReset") return 95;
			if (sName.starts_with("Network.")) return 110;
			if (sName == "Hook.DispatchUserMessage") return 120;
			if (sName == "Hook.FireEventClientSide" || sName == "Events.FireGameEvent") return 125;
			if (sName == "Hook.ExecuteCommand") return 130;
			if (sName.starts_with("Hook.")) return 200;
			return 500;
		}

		void EnsureSlotRegistered(ThreadSlot& tSlot)
		{
			if (tSlot.registered || s_bShutdown.load(std::memory_order_acquire))
				return;
			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			if (!tSlot.registered && !s_bShutdown.load(std::memory_order_acquire))
			{
				tState.slots.push_back(&tSlot);
				tSlot.registered = true;
			}
		}

		void EnsureSlotEpoch(ThreadSlot& tSlot)
		{
			const auto uEpoch = s_uResetEpoch.load(std::memory_order_acquire);
			if (tSlot.epoch == uEpoch || s_iDepth != 0)
				return;
			std::lock_guard tLock(tSlot.treeMutex);
			tSlot.roots.clear();
			s_aCache.fill(nullptr);
			tSlot.epoch = uEpoch;
		}

		ThreadNode* FindThreadNode(ThreadSlot& tSlot, ThreadNode* pParent, std::string_view sName, bool bEngine)
		{
			bEngine |= IsEngineName(sName);
			const size_t iHash = std::hash<std::string_view>{}(sName) ^ std::hash<ThreadNode*>{}(pParent) ^ size_t(bEngine);
			auto& pCached = s_aCache[iHash & (CacheSize - 1)];
			if (pCached && pCached->parent == pParent && pCached->name == sName && pCached->isEngine == bEngine)
				return pCached;

			EnsureSlotRegistered(tSlot);
			std::lock_guard tLock(tSlot.treeMutex);
			auto& vNodes = pParent ? pParent->children : tSlot.roots;
			for (const auto& pNode : vNodes)
			{
				if (pNode->name == sName && pNode->isEngine == bEngine)
					return pCached = pNode.get();
			}

			auto pNode = std::make_unique<ThreadNode>();
			pNode->name = sName;
			pNode->isEngine = bEngine;
			pNode->parent = pParent;
			vNodes.push_back(std::move(pNode));
			return pCached = vNodes.back().get();
		}

		MergedNode* FindOrCreateMerged(std::vector<std::unique_ptr<MergedNode>>& vNodes, std::string_view sName, bool bEngine, bool bWorker)
		{
			for (const auto& pNode : vNodes)
			{
				if (pNode->name == sName && pNode->isWorker == bWorker && pNode->isEngine == bEngine)
					return pNode.get();
			}
			auto pNode = std::make_unique<MergedNode>();
			pNode->name = sName;
			pNode->isEngine = bEngine;
			pNode->isWorker = bWorker;
			vNodes.push_back(std::move(pNode));
			return vNodes.back().get();
		}

		struct FrameDrainTotals
		{
			double featuresMs = 0;
			double engineMs = 0;
			double workersMs = 0;
		};

		template <typename T>
		T DrainCounter(std::atomic<T>& tCounter) noexcept
		{
			return tCounter.load(std::memory_order_relaxed) ? tCounter.exchange(0, std::memory_order_relaxed) : 0;
		}

		void DrainThreadNode(ThreadNode& tSource, std::vector<std::unique_ptr<MergedNode>>& vTarget, bool bWorker, bool bDiscard)
		{
			const auto iSelf = DrainCounter(tSource.pending.self);
			const auto iInclusive = DrainCounter(tSource.pending.inclusive);
			const auto iMaxCall = DrainCounter(tSource.pending.maxCall);
			const auto iCalls = DrainCounter(tSource.pending.calls);
			const auto iItems = DrainCounter(tSource.pending.items);
			const auto iHits = DrainCounter(tSource.pending.hits);
			const auto iMisses = DrainCounter(tSource.pending.misses);
			const auto iGrowths = DrainCounter(tSource.pending.growths);

			if (tSource.mergedTarget != &vTarget)
			{
				tSource.merged = FindOrCreateMerged(vTarget, tSource.name, tSource.isEngine, bWorker);
				tSource.mergedTarget = &vTarget;
			}
			MergedNode* pMerged = tSource.merged;
			if (!bDiscard && (iCalls || iSelf || iInclusive || iMaxCall || iItems || iHits || iMisses || iGrowths))
			{
				pMerged->intervalSelfMs += ToMs(iSelf);
				pMerged->intervalInclusiveMs += ToMs(iInclusive);
				pMerged->intervalMaxCallMs = std::max(pMerged->intervalMaxCallMs, ToMs(iMaxCall));
				pMerged->intervalCalls += iCalls;
				pMerged->intervalWork.items += iItems;
				pMerged->intervalWork.cacheHits += iHits;
				pMerged->intervalWork.cacheMisses += iMisses;
				pMerged->intervalWork.capacityGrowths += iGrowths;
			}

			for (const auto& pChild : tSource.children)
				DrainThreadNode(*pChild, pMerged->children, bWorker, bDiscard);
		}

		void FinishInterval(MergedNode& tNode, FrameDrainTotals& tTotals) noexcept
		{
			tNode.sumMs += tNode.intervalSelfMs;
			tNode.peakMs = std::max(tNode.peakMs, tNode.intervalSelfMs);
			tNode.sessionPeakMs = std::max(tNode.sessionPeakMs, tNode.intervalSelfMs);
			tNode.inclusiveSumMs += tNode.intervalInclusiveMs;
			tNode.inclusivePeakMs = std::max(tNode.inclusivePeakMs, tNode.intervalInclusiveMs);
			tNode.maxCallMs = std::max(tNode.maxCallMs, tNode.intervalMaxCallMs);
			tNode.totalCalls += tNode.intervalCalls;
			tNode.intervalsWithCalls += tNode.intervalCalls != 0;
			tNode.peakCallsPerInterval = std::max(tNode.peakCallsPerInterval, tNode.intervalCalls);
			tNode.work.items += tNode.intervalWork.items;
			tNode.work.cacheHits += tNode.intervalWork.cacheHits;
			tNode.work.cacheMisses += tNode.intervalWork.cacheMisses;
			tNode.work.capacityGrowths += tNode.intervalWork.capacityGrowths;

			if (tNode.isWorker)
				tTotals.workersMs += tNode.intervalSelfMs;
			else if (tNode.isEngine)
				tTotals.engineMs += tNode.intervalSelfMs;
			else
				tTotals.featuresMs += tNode.intervalSelfMs;

			tNode.intervalSelfMs = tNode.intervalInclusiveMs = tNode.intervalMaxCallMs = 0;
			tNode.intervalCalls = 0;
			tNode.intervalWork = {};
			for (const auto& pChild : tNode.children)
				FinishInterval(*pChild, tTotals);
		}

		void SortMergedRoots(std::vector<std::unique_ptr<MergedNode>>& vRoots)
		{
			std::stable_sort(vRoots.begin(), vRoots.end(), [](const std::unique_ptr<MergedNode>& a, const std::unique_ptr<MergedNode>& b)
			{
				const int iOrderA = RootSortOrder(a->name, a->isWorker);
				const int iOrderB = RootSortOrder(b->name, b->isWorker);
				if (iOrderA != iOrderB)
					return iOrderA < iOrderB;
				return a->name < b->name;
			});
		}

		bool AppendRows(Snapshot& tSnapshot, const MergedNode& tNode, unsigned iDepth)
		{
			const double flFrames = double(std::max(tSnapshot.frames, 1u));
			const size_t iIndex = tSnapshot.rows.size();
			auto& tRow = tSnapshot.rows.emplace_back();
			tRow.name = tNode.name;
			tRow.depth = iDepth;
			tRow.isEngine = tNode.isEngine;
			tRow.isWorker = tNode.isWorker;
			tRow.avgMs = tNode.sumMs / flFrames;
			tRow.peakMs = tNode.peakMs;
			tRow.sessionPeakMs = tNode.sessionPeakMs;
			tRow.inclusiveAvgMs = tNode.inclusiveSumMs / flFrames;
			tRow.inclusivePeakMs = tNode.inclusivePeakMs;
			tRow.maxCallMs = tNode.maxCallMs;
			tRow.callsPerFrame = double(tNode.totalCalls) / flFrames;
			tRow.totalCalls = tNode.totalCalls;
			tRow.intervalsWithCalls = tNode.intervalsWithCalls;
			tRow.peakCallsPerInterval = tNode.peakCallsPerInterval;
			tRow.work = tNode.work;

			if (tNode.isWorker)
				tSnapshot.workersMs += tRow.avgMs;
			else if (tNode.isEngine)
				tSnapshot.engineMs += tRow.avgMs;
			else
				tSnapshot.featuresMs += tRow.avgMs;

			bool bActive = tNode.totalCalls != 0 || tNode.sumMs != 0 || tNode.inclusiveSumMs != 0 ||
				tNode.work.items != 0 || tNode.work.cacheHits != 0 || tNode.work.cacheMisses != 0 || tNode.work.capacityGrowths != 0;
			for (const auto& pChild : tNode.children)
				bActive |= AppendRows(tSnapshot, *pChild, iDepth + 1);
			tSnapshot.rows[iIndex].idle = !bActive;
			return bActive;
		}

		void ResetWindow(MergedNode& tNode) noexcept
		{
			tNode.sumMs = tNode.peakMs = tNode.inclusiveSumMs = tNode.inclusivePeakMs = tNode.maxCallMs = 0;
			tNode.totalCalls = tNode.intervalsWithCalls = tNode.peakCallsPerInterval = 0;
			tNode.work = {};
			for (const auto& pChild : tNode.children)
				ResetWindow(*pChild);
		}

		Snapshot BuildSnapshotLocked(const State& tState, bool bPartial)
		{
			Snapshot tSnapshot;
			tSnapshot.sequence = tState.sequence + 1;
			tSnapshot.unixTimeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::system_clock::now().time_since_epoch()).count();
			tSnapshot.droppedScopes = s_uDroppedScopes.load(std::memory_order_relaxed);
			tSnapshot.collectorFailures = s_uCollectorFailures.load(std::memory_order_relaxed);
			const auto iArchived = tState.sequence + (bPartial ? 0 : 1);
			tSnapshot.historyOverwritten = iArchived > HistoryCapacity ? iArchived - HistoryCapacity : 0;
			tSnapshot.frames = std::max(tState.frames, 1u);
			tSnapshot.elapsedMs = tState.elapsedMs;
			tSnapshot.frameMs = tState.elapsedMs / double(tSnapshot.frames);
			tSnapshot.framePeakMs = tState.framePeakMs;
			tSnapshot.sessionFramePeakMs = tState.sessionFramePeakMs;
			tSnapshot.partialWindow = bPartial;
			tSnapshot.firstFrame = tState.totalFrames - tState.frames + 1;
			tSnapshot.lastFrame = tState.totalFrames;
			tSnapshot.sessionElapsedMs = tState.sessionElapsedMs;
			tSnapshot.collectorMs = tState.collectionSumMs / double(tSnapshot.frames);
			tSnapshot.collectorPeakMs = tState.collectionPeakMs;
			tSnapshot.processCpuValid = tState.cpuAtStart != 0 && tState.cpuAtLastFrame != 0 &&
				tState.cpuAtLastFrame >= tState.cpuAtStart;
			if (tSnapshot.processCpuValid)
				tSnapshot.processCpuMs = double(tState.cpuAtLastFrame - tState.cpuAtStart) / 10000.0;
			if (!tState.frameTimes.empty())
			{
				auto vTimes = tState.frameTimes;
				std::sort(vTimes.begin(), vTimes.end());
				const auto Percentile = [&](size_t iPercent)
				{
					return vTimes[(vTimes.size() * iPercent + 99) / 100 - 1];
				};
				tSnapshot.frameMinMs = vTimes.front();
				tSnapshot.frameP50Ms = Percentile(50);
				tSnapshot.frameP95Ms = Percentile(95);
				tSnapshot.frameP99Ms = Percentile(99);
			}
			for (const auto& pNode : tState.roots)
				AppendRows(tSnapshot, *pNode, 0);
			return tSnapshot;
		}

		void Publish(State& tState)
		{
			SortMergedRoots(tState.roots);
			tState.history[tState.sequence % HistoryCapacity] = std::make_shared<const Snapshot>(BuildSnapshotLocked(tState, false));
			++tState.sequence;
			tState.cpuAtStart = tState.cpuAtLastFrame;
			tState.elapsedMs = tState.framePeakMs = 0;
			tState.collectionSumMs = tState.collectionPeakMs = 0;
			tState.frameTimes.clear();
			tState.frames = 0;
			for (const auto& pNode : tState.roots)
				ResetWindow(*pNode);
		}

		void WriteField(std::ostream& tFile, std::string_view sValue)
		{
			tFile.put('"');
			while (!sValue.empty())
			{
				const auto iQuote = sValue.find('"');
				const auto iLength = iQuote == std::string_view::npos ? sValue.size() : iQuote;
				tFile.write(sValue.data(), static_cast<std::streamsize>(iLength));
				if (iQuote == std::string_view::npos)
					break;
				tFile.write("\"\"", 2);
				sValue.remove_prefix(iQuote + 1);
			}
			tFile.put('"');
		}

		const char* RowKind(const Row& tRow) noexcept
		{
			if (tRow.isWorker) return "worker";
			if (tRow.isEngine) return "engine";
			return "feature";
		}

		void WriteRow(std::ostream& tFile, const Snapshot& tSnapshot, const Row& tRow, const std::vector<const Row*>& vParents, std::string& sPath)
		{
			const double flShare = tSnapshot.frameMs > 0.0 ? (tRow.avgMs * 100.0 / tSnapshot.frameMs) : 0.0;
			const double flUsPerCall = tRow.totalCalls ? 1000.0 * double(tSnapshot.frames) / double(tRow.totalCalls) : 0.0;

			tFile << tSnapshot.sequence << ',' << tSnapshot.frames << ',' << tSnapshot.elapsedMs << ','
				<< tSnapshot.processCpuMs << ',';
			if (tSnapshot.processCpuValid && tSnapshot.elapsedMs > 0.0)
				tFile << tSnapshot.processCpuMs / tSnapshot.elapsedMs;
			tFile << ',' << tSnapshot.frameMs << ',' << tSnapshot.framePeakMs << ','
				<< tSnapshot.featuresMs << ',' << tSnapshot.engineMs << ',' << tSnapshot.workersMs << ','
				<< tRow.depth << ',' << RowKind(tRow) << ',';
			WriteField(tFile, tRow.name);
			tFile << ',';
			WriteField(tFile, vParents.empty() ? std::string_view{} : std::string_view(vParents.back()->name));
			tFile << ',';

			sPath.clear();
			const auto AppendName = [&](std::string_view sName)
			{
				if (!sPath.empty())
					sPath += '/';
				for (const char c : sName)
				{
					if (c == '/' || c == '\\')
						sPath += '\\';
					sPath += c;
				}
			};
			for (const auto pParent : vParents)
				AppendName(pParent->name);
			AppendName(tRow.name);
			WriteField(tFile, sPath);

			tFile << ',' << tRow.avgMs << ',' << tRow.peakMs << ',' << tRow.sessionPeakMs << ','
				<< tRow.inclusiveAvgMs << ',' << tRow.inclusivePeakMs << ',' << tRow.maxCallMs << ','
				<< tRow.callsPerFrame << ',' << tRow.totalCalls << ','
				<< tRow.avgMs * flUsPerCall << ',' << tRow.inclusiveAvgMs * flUsPerCall << ','
				<< flShare << ','
				<< tRow.work.items << ',' << tRow.work.cacheHits << ',' << tRow.work.cacheMisses << ',' << tRow.work.capacityGrowths
				<< ",3,";
			WriteField(tFile, __DATE__ " " __TIME__);
			tFile << ',' << tSnapshot.partialWindow << ',' << tSnapshot.firstFrame << ',' << tSnapshot.lastFrame
				<< ',' << tSnapshot.sessionElapsedMs - tSnapshot.elapsedMs << ',' << tSnapshot.sessionElapsedMs
				<< ',' << tSnapshot.frameMinMs << ',' << tSnapshot.frameP50Ms << ',' << tSnapshot.frameP95Ms << ',' << tSnapshot.frameP99Ms
				<< ',' << tSnapshot.sessionFramePeakMs << ',' << tSnapshot.processCpuValid
				<< ',' << tSnapshot.frameMs - tSnapshot.featuresMs - tSnapshot.engineMs
				<< ',' << tSnapshot.collectorMs << ',' << tSnapshot.collectorPeakMs
				<< ',' << tRow.isEngine << ',' << tRow.intervalsWithCalls << ',' << tRow.peakCallsPerInterval
				<< ',' << (tSnapshot.elapsedMs > 0.0 ? 1000.0 * double(tRow.totalCalls) / tSnapshot.elapsedMs : 0.0)
				<< ',' << (tSnapshot.elapsedMs > 0.0 ? 1000.0 * double(tRow.work.items) / tSnapshot.elapsedMs : 0.0)
				<< ',';
			if (tRow.totalCalls)
				tFile << double(tRow.work.items) / double(tRow.totalCalls);
			tFile << ',';
			const double flCacheTotal = double(tRow.work.cacheHits) + double(tRow.work.cacheMisses);
			if (flCacheTotal > 0.0)
				tFile << 100.0 * double(tRow.work.cacheHits) / flCacheTotal;
			tFile << ',' << tSnapshot.unixTimeMs << ',' << tSnapshot.droppedScopes << ','
				<< tSnapshot.collectorFailures << ',' << tSnapshot.historyOverwritten << ','
				<< tRow.idle << ',' << tRow.isWorker << '\n';
		}
	}

	ThreadSlot::~ThreadSlot()
	{
		if (s_bShutdown.load(std::memory_order_acquire))
			return;
		try
		{
			auto& tState = GetState();
			std::lock_guard tStateLock(tState.mutex);
			std::lock_guard tTreeLock(treeMutex);
			std::erase(tState.slots, this);
			registered = false;
			if (s_bShutdown.load(std::memory_order_acquire) || epoch != s_uResetEpoch.load(std::memory_order_acquire))
				return;
			const bool bDiscard = !tState.lastFrame;
			for (const auto& pNode : roots)
			{
				if (isWorker)
				{
					MergedNode* pWorkers = FindOrCreateMerged(tState.roots, "Workers", false, true);
					if (!threadName.empty())
					{
						MergedNode* pThread = FindOrCreateMerged(pWorkers->children, threadName, false, true);
						DrainThreadNode(*pNode, pThread->children, true, bDiscard);
					}
					else
					{
						DrainThreadNode(*pNode, pWorkers->children, true, bDiscard);
					}
				}
				else
				{
					DrainThreadNode(*pNode, tState.roots, false, bDiscard);
				}
			}
		}
		catch (...) { s_uCollectorFailures.fetch_add(1, std::memory_order_relaxed); }
	}

	Scope::Scope(const char* name, bool isEngine) noexcept
	{
		if (!name || !*name || s_bShutdown.load(std::memory_order_acquire))
			return;
		if (s_iDepth == MaxDepth)
		{
			s_uDroppedScopes.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		try
		{
			EnsureSlotEpoch(s_tSlot);
			auto pNode = FindThreadNode(s_tSlot, s_iDepth ? s_aScopes[s_iDepth - 1].node : nullptr, name, isEngine);
			if (!++s_iToken)
				++s_iToken;
			m_iToken = s_iToken;
			m_iIndex = s_iDepth;
			s_aScopes[s_iDepth++] = { pNode, Now(), 0, m_iToken, {} };
		}
		catch (...) { s_uDroppedScopes.fetch_add(1, std::memory_order_relaxed); }
	}

	void Scope::Close() noexcept
	{
		if (!m_iToken)
			return;
		const auto iToken = m_iToken;
		m_iToken = 0;
		if (s_bShutdown.load(std::memory_order_acquire) || m_iIndex >= s_iDepth || s_aScopes[m_iIndex].token != iToken)
			return;
		const auto iNow = Now();
		while (s_iDepth > m_iIndex)
		{
			const auto& tScope = s_aScopes[--s_iDepth];
			const auto iInclusive = std::max<std::int64_t>(0, iNow - tScope.start);
			const auto iSelf = std::max<std::int64_t>(0, iInclusive - tScope.child);
			if (s_iDepth)
				s_aScopes[s_iDepth - 1].child += iInclusive;
			auto& tPending = tScope.node->pending;
			tPending.self.fetch_add(iSelf, std::memory_order_relaxed);
			tPending.inclusive.fetch_add(iInclusive, std::memory_order_relaxed);
			tPending.UpdateMaxCall(iInclusive);
			tPending.calls.fetch_add(1, std::memory_order_relaxed);
			if (tScope.work.items) tPending.items.fetch_add(tScope.work.items, std::memory_order_relaxed);
			if (tScope.work.cacheHits) tPending.hits.fetch_add(tScope.work.cacheHits, std::memory_order_relaxed);
			if (tScope.work.cacheMisses) tPending.misses.fetch_add(tScope.work.cacheMisses, std::memory_order_relaxed);
			if (tScope.work.capacityGrowths) tPending.growths.fetch_add(tScope.work.capacityGrowths, std::memory_order_relaxed);
		}
	}

	void SetThreadInfo(const char* name, bool isWorker) noexcept
	{
		if (s_bShutdown.load(std::memory_order_acquire))
			return;
		try
		{
			{
				std::lock_guard tLock(s_tSlot.treeMutex);
				s_tSlot.threadName = name ? name : "";
				s_tSlot.isWorker = isWorker;
			}
			EnsureSlotRegistered(s_tSlot);
		}
		catch (...) {}
	}

	void AddWork(WorkCounts work) noexcept
	{
		if (!s_iDepth || s_bShutdown.load(std::memory_order_acquire))
			return;
		auto& tWork = s_aScopes[s_iDepth - 1].work;
		tWork.items += work.items;
		tWork.cacheHits += work.cacheHits;
		tWork.cacheMisses += work.cacheMisses;
		tWork.capacityGrowths += work.capacityGrowths;
	}

	unsigned CaptureDepth() noexcept
	{
		return s_iDepth;
	}

	void RestoreDepth(unsigned depth) noexcept
	{
		if (depth < s_iDepth && !s_bShutdown.load(std::memory_order_relaxed) &&
			s_tSlot.epoch == s_uResetEpoch.load(std::memory_order_acquire))
			s_uDroppedScopes.fetch_add(s_iDepth - depth, std::memory_order_relaxed);
		s_iDepth = std::min(s_iDepth, depth);
	}

	void EndFrame() noexcept
	{
		if (s_bShutdown.load(std::memory_order_acquire))
			return;
		try
		{
			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			if (s_bShutdown.load(std::memory_order_acquire))
				return;
			const auto iNow = Now();
			const auto iCpuNow = ProcessCpu();
			const bool bFirstFrame = !tState.lastFrame;

			for (ThreadSlot* pSlot : tState.slots)
			{
				if (!pSlot)
					continue;
				std::lock_guard tTreeLock(pSlot->treeMutex);
				if (pSlot->epoch != s_uResetEpoch.load(std::memory_order_acquire))
					continue;
				for (const auto& pNode : pSlot->roots)
				{
					if (pSlot->isWorker)
					{
						MergedNode* pWorkers = FindOrCreateMerged(tState.roots, "Workers", false, true);
						if (!pSlot->threadName.empty())
						{
							MergedNode* pThread = FindOrCreateMerged(pWorkers->children, pSlot->threadName, false, true);
							DrainThreadNode(*pNode, pThread->children, true, bFirstFrame);
						}
						else
						{
							DrainThreadNode(*pNode, pWorkers->children, true, bFirstFrame);
						}
					}
					else
					{
						DrainThreadNode(*pNode, tState.roots, false, bFirstFrame);
					}
				}
			}

			if (bFirstFrame)
			{
				tState.lastFrame = iNow;
				tState.cpuAtStart = tState.cpuAtLastFrame = iCpuNow;
				tState.previousCollectionMs = ToMs(Now() - iNow);
				return;
			}

			const double flFrame = ToMs(iNow - tState.lastFrame);
			tState.frameTimes.push_back(flFrame);
			FrameDrainTotals tTotals = {};
			for (const auto& pNode : tState.roots)
				FinishInterval(*pNode, tTotals);
			tState.lastFrame = iNow;
			tState.cpuAtLastFrame = iCpuNow;
			tState.elapsedMs += flFrame;
			tState.sessionElapsedMs += flFrame;
			tState.framePeakMs = std::max(tState.framePeakMs, flFrame);
			tState.sessionFramePeakMs = std::max(tState.sessionFramePeakMs, flFrame);
			tState.collectionSumMs += tState.previousCollectionMs;
			tState.collectionPeakMs = std::max(tState.collectionPeakMs, tState.previousCollectionMs);
			++tState.frames;
			++tState.totalFrames;

			tState.frameGraph[tState.frameGraphHead] = { flFrame, tTotals.featuresMs, tTotals.engineMs, tTotals.workersMs };
			tState.frameGraphHead = (tState.frameGraphHead + 1) % FrameGraphCapacity;
			tState.frameGraphCount = std::min(tState.frameGraphCount + 1, FrameGraphCapacity);

			if (tState.elapsedMs >= WindowMs)
				Publish(tState);
			tState.previousCollectionMs = ToMs(Now() - iNow);
		}
		catch (...) { s_uCollectorFailures.fetch_add(1, std::memory_order_relaxed); }
	}

	void Reset() noexcept
	{
		if (s_bShutdown.load(std::memory_order_acquire))
			return;
		try
		{
			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			s_uResetEpoch.fetch_add(1, std::memory_order_acq_rel);
			s_uDroppedScopes.store(0, std::memory_order_relaxed);
			s_uCollectorFailures.store(0, std::memory_order_relaxed);
			tState.roots.clear();
			tState.sequence = tState.totalFrames = 0;
			tState.lastFrame = Now();
			tState.cpuAtStart = tState.cpuAtLastFrame = ProcessCpu();
			tState.elapsedMs = tState.framePeakMs = tState.sessionFramePeakMs = tState.sessionElapsedMs = 0;
			tState.previousCollectionMs = tState.collectionSumMs = tState.collectionPeakMs = 0;
			tState.frameTimes.clear();
			tState.frames = 0;
			tState.frameGraphHead = tState.frameGraphCount = 0;
			for (auto& tSnap : tState.history)
				tSnap.reset();
			Log::Info("profiler", "Profiler counters and history reset");
		}
		catch (...) {}
	}

	std::shared_ptr<const Snapshot> GetSnapshot()
	{
		auto& tState = GetState();
		std::lock_guard tLock(tState.mutex);
		if (tState.sequence)
			return tState.history[(tState.sequence - 1) % HistoryCapacity];
		if (tState.frames)
		{
			SortMergedRoots(tState.roots);
			return std::make_shared<const Snapshot>(BuildSnapshotLocked(tState, true));
		}
		return {};
	}

	std::vector<FrameSample> GetFrameHistory()
	{
		auto& tState = GetState();
		std::lock_guard tLock(tState.mutex);
		std::vector<FrameSample> vOut;
		vOut.reserve(tState.frameGraphCount);
		const size_t iStart = (tState.frameGraphHead + FrameGraphCapacity - tState.frameGraphCount) % FrameGraphCapacity;
		for (size_t i = 0; i < tState.frameGraphCount; ++i)
			vOut.push_back(tState.frameGraph[(iStart + i) % FrameGraphCapacity]);
		return vOut;
	}

	std::string FormatSummary(const Snapshot& tSnapshot, size_t iMaxHotspots)
	{
		if (!tSnapshot.frames)
			return "No profiler data yet.";

		const double flFPS = tSnapshot.frameMs > 0.0 ? 1000.0 / tSnapshot.frameMs : 0.0;
		const double flShare = tSnapshot.frameMs > 0.0 ? 100.0 * tSnapshot.featuresMs / tSnapshot.frameMs : 0.0;
		const std::string sCores = tSnapshot.processCpuValid && tSnapshot.elapsedMs > 0.0
			? std::format("{:.2f}", tSnapshot.processCpuMs / tSnapshot.elapsedMs) : "n/a";

		std::ostringstream tStream;
		tStream.imbue(std::locale::classic());
		tStream << std::format(
			"Frame: {:.2f} ms ({:.0f} FPS) | Peak: {:.2f} ms (Session: {:.2f} ms)\n"
			"Cheat: {:.3f} ms ({:.1f}%) | Engine: {:.2f} ms | Workers: {:.2f} ms | CPU: {} cores\n"
			"Frame min/p50/p95/p99: {:.2f}/{:.2f}/{:.2f}/{:.2f} ms | Collector: {:.3f} ms/f (peak {:.3f})\n"
			"Window #{}{}: frames {}-{} | Lost scopes: {} | Collector failures: {} | History overwritten: {}\n\n",
			tSnapshot.frameMs, flFPS, tSnapshot.framePeakMs, tSnapshot.sessionFramePeakMs,
			tSnapshot.featuresMs, flShare, tSnapshot.engineMs, tSnapshot.workersMs, sCores,
			tSnapshot.frameMinMs, tSnapshot.frameP50Ms, tSnapshot.frameP95Ms, tSnapshot.frameP99Ms,
			tSnapshot.collectorMs, tSnapshot.collectorPeakMs, tSnapshot.sequence,
			tSnapshot.partialWindow ? " (partial)" : "", tSnapshot.firstFrame, tSnapshot.lastFrame,
			tSnapshot.droppedScopes, tSnapshot.collectorFailures, tSnapshot.historyOverwritten);

		const auto AppendHotspots = [&](std::string_view sTitle, bool bEngine, bool bWorker)
		{
			std::vector<const Row*> vHot;
			vHot.reserve(tSnapshot.rows.size());
			for (const auto& tRow : tSnapshot.rows)
			{
				if (tRow.isEngine == bEngine && tRow.isWorker == bWorker && !tRow.idle && tRow.totalCalls)
					vHot.push_back(&tRow);
			}
			std::sort(vHot.begin(), vHot.end(), [](const Row* a, const Row* b) { return a->avgMs > b->avgMs; });
			if (vHot.size() > iMaxHotspots)
				vHot.resize(iMaxHotspots);

			tStream << sTitle << " (self ms/frame):\n";
			for (const Row* pRow : vHot)
			{
				tStream << std::format(
					"  {:<36} avg {:>7.3f}  peak {:>7.3f}  incl {:>7.3f}  max {:>7.3f}  calls/f {:>6.2f}  work {}  hits/misses {}/{}\n",
					pRow->name, pRow->avgMs, pRow->peakMs, pRow->inclusiveAvgMs, pRow->maxCallMs, pRow->callsPerFrame,
					pRow->work.items, pRow->work.cacheHits, pRow->work.cacheMisses);
			}
			tStream << '\n';
		};
		AppendHotspots("Top Cheat Hotspots", false, false);
		AppendHotspots("Top Engine Hotspots", true, false);
		AppendHotspots("Top Worker Hotspots", false, true);
		AppendHotspots("Top Worker Engine Hotspots", true, true);
		return tStream.str();
	}

	bool ExportCSV(const std::filesystem::path& path)
	{
		if (path.empty() || s_bShutdown.load(std::memory_order_acquire))
			return false;

		std::filesystem::path tTemporary;
		bool bTemporaryCreated = false;
		try
		{
			static std::mutex tExportMutex;
			std::lock_guard tExportLock(tExportMutex);

			std::vector<std::shared_ptr<const Snapshot>> vHistory;
			{
				auto& tState = GetState();
				std::lock_guard tLock(tState.mutex);
				const auto iCount = std::min<std::uint64_t>(tState.sequence, HistoryCapacity);
				vHistory.reserve(size_t(iCount) + (tState.frames != 0));
				for (auto i = tState.sequence - iCount; i < tState.sequence; ++i)
					vHistory.push_back(tState.history[i % HistoryCapacity]);
				if (tState.frames)
				{
					SortMergedRoots(tState.roots);
					vHistory.push_back(std::make_shared<const Snapshot>(BuildSnapshotLocked(tState, true)));
				}
			}
			if (vHistory.empty())
				return false;

			std::error_code tError;
			if (path.has_parent_path())
				std::filesystem::create_directories(path.parent_path(), tError);

			tTemporary = path;
			tTemporary += L".tmp";

			std::ofstream tBuffer(tTemporary, std::ios::out | std::ios::binary | std::ios::trunc);
			if (!tBuffer)
				return false;
			bTemporaryCreated = true;
			tBuffer.imbue(std::locale::classic());
			tBuffer.precision(9);
			tBuffer << "sequence,frames,elapsed_ms,process_cpu_ms,process_cpu_cores,frame_avg_ms,frame_peak_ms,features_avg_ms,engine_avg_ms,workers_avg_ms,depth,kind,section,section_parent,section_path,avg_ms,peak_ms,session_peak_ms,scope_inclusive_avg_ms,scope_inclusive_peak_ms,max_call_ms,calls_per_frame,calls_total,exclusive_us_per_call,inclusive_us_per_call,frame_share_pct,items,cache_hits,cache_misses,capacity_growth_observations,"
				"schema_version,profiler_compiled_at,partial_window,first_frame,last_frame,window_start_ms,window_end_ms,frame_min_ms,frame_p50_ms,frame_p95_ms,frame_p99_ms,session_frame_peak_ms,process_cpu_valid,nonworker_unattributed_wall_ms_signed,collector_avg_ms,collector_peak_ms,scope_engine,intervals_with_calls,peak_calls_per_interval,calls_per_second,items_per_second,items_per_call,cache_hit_rate_pct,snapshot_unix_ms,dropped_scope_calls,collector_failures,history_overwritten_windows,scope_idle,scope_worker\n";

			std::vector<const Row*> vParents;
			vParents.reserve(MaxDepth);
			std::string sPath;
			for (const auto& pSnapshot : vHistory)
			{
				const auto& tSnapshot = *pSnapshot;
				vParents.clear();
				if (tSnapshot.rows.empty())
				{
					Row tEmpty;
					tEmpty.idle = true;
					WriteRow(tBuffer, tSnapshot, tEmpty, vParents, sPath);
				}
				else
				{
					for (const auto& tRow : tSnapshot.rows)
					{
						vParents.resize(tRow.depth);
						WriteRow(tBuffer, tSnapshot, tRow, vParents, sPath);
						vParents.push_back(&tRow);
					}
				}
			}

			tBuffer.close();
			if (tBuffer && MoveFileExW(tTemporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
			{
				Log::Info("profiler", "Exported {} window(s) to {}", vHistory.size(), path.string());
				return true;
			}
		}
		catch (...) {}

		if (bTemporaryCreated)
			DeleteFileW(tTemporary.c_str());
		Log::Warn("profiler", "Failed to export profiler CSV to {}", path.string());
		return false;
	}

	void Shutdown() noexcept
	{
		s_bShutdown.store(true, std::memory_order_release);
		try
		{
			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			for (auto& tSnapshot : tState.history)
				tSnapshot.reset();
			std::vector<std::unique_ptr<MergedNode>>{}.swap(tState.roots);
			tState.slots.clear();
			tState.sequence = tState.totalFrames = tState.cpuAtStart = tState.cpuAtLastFrame = 0;
			tState.lastFrame = 0;
			tState.elapsedMs = tState.framePeakMs = tState.sessionFramePeakMs = tState.sessionElapsedMs = 0;
			tState.previousCollectionMs = tState.collectionSumMs = tState.collectionPeakMs = 0;
			std::vector<double>{}.swap(tState.frameTimes);
			tState.frames = 0;
			tState.frameGraphHead = tState.frameGraphCount = 0;
			s_iDepth = 0;
			s_aCache.fill(nullptr);
		}
		catch (...) {}
	}
}
