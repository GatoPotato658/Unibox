#include "Profiler.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <fstream>
#include <functional>
#include <locale>
#include <memory>
#include <mutex>
#include <string_view>

namespace Profiler
{
	namespace
	{
		struct Counter
		{
			std::atomic_flag locked = ATOMIC_FLAG_INIT;
			std::int64_t self = 0, inclusive = 0;
			std::uint64_t calls = 0;

			void lock() noexcept
			{
				while (locked.test_and_set(std::memory_order_acquire))
					YieldProcessor();
			}

			void unlock() noexcept
			{
				locked.clear(std::memory_order_release);
			}
		};

		struct Node
		{
			std::string name;
			Node* parent = nullptr;
			std::vector<std::unique_ptr<Node>> children;
			Counter counter;
			double sumMs = 0, peakMs = 0, inclusiveSumMs = 0, inclusivePeakMs = 0;
			std::uint64_t totalCalls = 0;
		};
		constexpr size_t HistoryCapacity = 1200;
		constexpr double WindowMs = 500.0;
		constexpr unsigned MaxDepth = 128;

		struct State
		{
			std::mutex mutex;
			std::vector<std::unique_ptr<Node>> roots;
			std::array<Snapshot, HistoryCapacity> history;
			std::uint64_t sequence = 0, cpuAtStart = 0;
			std::int64_t lastFrame = 0;
			double elapsedMs = 0, framePeakMs = 0;
			unsigned frames = 0;
		};

		struct ActiveScope
		{
			Node* node = nullptr;
			std::int64_t start = 0, child = 0;
			std::uint64_t token = 0;
		};

		std::atomic<bool> s_bShutdown = false;
		thread_local std::array<ActiveScope, MaxDepth> s_aScopes = {};
		thread_local unsigned s_iDepth = 0;
		thread_local std::uint64_t s_iToken = 0;
		thread_local std::array<Node*, 64> s_aCache = {};

		State& GetState()
		{
			static State tState;
			return tState;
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

		Node* FindNode(Node* pParent, std::string_view sName)
		{
			const size_t iHash = std::hash<std::string_view>{}(sName) ^ std::hash<Node*>{}(pParent);
			auto& pCached = s_aCache[iHash % s_aCache.size()];
			if (pCached && pCached->parent == pParent && pCached->name == sName)
				return pCached;

			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			auto& vNodes = pParent ? pParent->children : tState.roots;
			for (const auto& pNode : vNodes)
				if (pNode->name == sName)
					return pCached = pNode.get();

			auto pNode = std::make_unique<Node>();
			pNode->name = sName;
			pNode->parent = pParent;
			vNodes.push_back(std::move(pNode));
			return pCached = vNodes.back().get();
		}

		void Accumulate(Node& tNode, bool bFirstFrame) noexcept
		{
			std::int64_t iSelf, iInclusive;
			std::uint64_t iCalls;
			{
				std::lock_guard tLock(tNode.counter);
				iSelf = tNode.counter.self;
				iInclusive = tNode.counter.inclusive;
				iCalls = tNode.counter.calls;
				tNode.counter.self = tNode.counter.inclusive = 0;
				tNode.counter.calls = 0;
			}
			if (!bFirstFrame)
			{
				const double flSelf = ToMs(iSelf), flInclusive = ToMs(iInclusive);
				tNode.sumMs += flSelf;
				tNode.peakMs = std::max(tNode.peakMs, flSelf);
				tNode.inclusiveSumMs += flInclusive;
				tNode.inclusivePeakMs = std::max(tNode.inclusivePeakMs, flInclusive);
				tNode.totalCalls += iCalls;
			}
			for (const auto& pChild : tNode.children)
				Accumulate(*pChild, bFirstFrame);
		}

		void AppendRows(Snapshot& tSnapshot, const Node& tNode, unsigned iDepth)
		{
			const double flFrames = double(tSnapshot.frames);
			auto& tRow = tSnapshot.rows.emplace_back();
			tRow.name = tNode.name;
			tRow.depth = iDepth;
			tRow.avgMs = tNode.sumMs / flFrames;
			tRow.peakMs = tNode.peakMs;
			tRow.inclusiveAvgMs = tNode.inclusiveSumMs / flFrames;
			tRow.inclusivePeakMs = tNode.inclusivePeakMs;
			tRow.callsPerFrame = double(tNode.totalCalls) / flFrames;
			tRow.totalCalls = tNode.totalCalls;
			tSnapshot.featuresMs += tRow.avgMs;
			for (const auto& pChild : tNode.children)
				AppendRows(tSnapshot, *pChild, iDepth + 1);
		}

		void ResetWindow(Node& tNode) noexcept
		{
			tNode.sumMs = tNode.peakMs = tNode.inclusiveSumMs = tNode.inclusivePeakMs = 0;
			tNode.totalCalls = 0;
			for (const auto& pChild : tNode.children)
				ResetWindow(*pChild);
		}

		void Publish(State& tState)
		{
			Snapshot tSnapshot;
			tSnapshot.sequence = tState.sequence + 1;
			tSnapshot.frames = tState.frames;
			tSnapshot.elapsedMs = tState.elapsedMs;
			tSnapshot.frameMs = tState.elapsedMs / double(tState.frames);
			tSnapshot.framePeakMs = tState.framePeakMs;
			const auto iCpu = ProcessCpu();
			if (tState.cpuAtStart && iCpu >= tState.cpuAtStart)
				tSnapshot.processCpuMs = double(iCpu - tState.cpuAtStart) / 10000.0;
			for (const auto& pNode : tState.roots)
				AppendRows(tSnapshot, *pNode, 0);

			tState.history[tState.sequence % HistoryCapacity] = std::move(tSnapshot);
			++tState.sequence;
			tState.cpuAtStart = iCpu;
			tState.elapsedMs = tState.framePeakMs = 0;
			tState.frames = 0;
			for (const auto& pNode : tState.roots)
				ResetWindow(*pNode);
		}

		void WriteField(std::ostream& tFile, std::string_view sValue)
		{
			tFile << '"';
			for (const char c : sValue)
			{
				if (c == '"')
					tFile << '"';
				tFile << c;
			}
			tFile << '"';
		}

		void WriteRow(std::ostream& tFile, const Snapshot& tSnapshot, const Row& tRow, const std::vector<const Row*>& vParents)
		{
			tFile << tSnapshot.sequence << ',' << tSnapshot.frames << ',' << tSnapshot.elapsedMs << ','
				<< tSnapshot.processCpuMs << ',' << tSnapshot.frameMs << ',' << tSnapshot.framePeakMs << ','
				<< tSnapshot.featuresMs << ',' << tRow.depth << ',';
			WriteField(tFile, tRow.name);
			tFile << ',';
			WriteField(tFile, vParents.empty() ? std::string_view{} : std::string_view(vParents.back()->name));
			tFile << ',';
			std::string sPath;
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
			const double flUsPerCall = tRow.totalCalls ? 1000.0 * double(tSnapshot.frames) / double(tRow.totalCalls) : 0.0;
			tFile << ',' << tRow.avgMs << ',' << tRow.peakMs << ',' << tRow.inclusiveAvgMs << ','
				<< tRow.inclusivePeakMs << ',' << tRow.callsPerFrame << ',' << tRow.totalCalls << ','
				<< tRow.avgMs * flUsPerCall << ',' << tRow.inclusiveAvgMs * flUsPerCall << ','
				<< (tSnapshot.elapsedMs > 0 ? tSnapshot.processCpuMs / tSnapshot.elapsedMs : 0.0) << '\n';
		}
	}

	Scope::Scope(const char* name) noexcept
	{
		if (!name || !*name || s_iDepth == MaxDepth || s_bShutdown.load(std::memory_order_relaxed))
			return;
		try
		{
			auto pNode = FindNode(s_iDepth ? s_aScopes[s_iDepth - 1].node : nullptr, name);
			if (!++s_iToken)
				++s_iToken;
			m_iToken = s_iToken;
			m_iIndex = s_iDepth;
			s_aScopes[s_iDepth++] = { pNode, Now(), 0, m_iToken };
		}
		catch (...)
		{
		}
	}

	void Scope::Close() noexcept
	{
		if (!m_iToken)
			return;
		const auto iToken = m_iToken;
		m_iToken = 0;
		if (s_bShutdown.load(std::memory_order_relaxed) || m_iIndex >= s_iDepth || s_aScopes[m_iIndex].token != iToken)
			return;
		const auto iNow = Now();
		while (s_iDepth > m_iIndex)
		{
			const auto& tScope = s_aScopes[--s_iDepth];
			const auto iInclusive = std::max<std::int64_t>(0, iNow - tScope.start);
			if (s_iDepth)
				s_aScopes[s_iDepth - 1].child += iInclusive;
			auto& tCounter = tScope.node->counter;
			std::lock_guard tLock(tCounter);
			tCounter.self += std::max<std::int64_t>(0, iInclusive - tScope.child);
			tCounter.inclusive += iInclusive;
			++tCounter.calls;
		}
	}

	unsigned CaptureDepth() noexcept
	{
		return s_iDepth;
	}

	void RestoreDepth(unsigned depth) noexcept
	{
		s_iDepth = std::min(s_iDepth, depth);
	}

	void EndFrame() noexcept
	{
		if (s_bShutdown.load(std::memory_order_relaxed))
			return;
		try
		{
			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			const auto iNow = Now();
			const bool bFirstFrame = !tState.lastFrame;
			for (const auto& pNode : tState.roots)
				Accumulate(*pNode, bFirstFrame);
			if (bFirstFrame)
			{
				tState.lastFrame = iNow;
				tState.cpuAtStart = ProcessCpu();
				return;
			}
			const double flFrame = ToMs(iNow - tState.lastFrame);
			tState.lastFrame = iNow;
			tState.elapsedMs += flFrame;
			tState.framePeakMs = std::max(tState.framePeakMs, flFrame);
			++tState.frames;
			if (tState.elapsedMs >= WindowMs)
				Publish(tState);
		}
		catch (...)
		{
		}
	}

	Snapshot GetSnapshot()
	{
		auto& tState = GetState();
		std::lock_guard tLock(tState.mutex);
		return tState.sequence ? tState.history[(tState.sequence - 1) % HistoryCapacity] : Snapshot{};
	}

	bool ExportCSV(const std::filesystem::path& path)
	{
		if (path.empty() || s_bShutdown.load(std::memory_order_relaxed))
			return false;
		std::filesystem::path tTemporary;
		bool bTemporaryCreated = false;
		try
		{
			static std::mutex tExportMutex;
			std::lock_guard tExportLock(tExportMutex);
			std::vector<Snapshot> vHistory;
			{
				auto& tState = GetState();
				std::lock_guard tLock(tState.mutex);
				const auto iCount = std::min<std::uint64_t>(tState.sequence, HistoryCapacity);
				vHistory.reserve(size_t(iCount));
				for (auto i = tState.sequence - iCount; i < tState.sequence; ++i)
					vHistory.push_back(tState.history[i % HistoryCapacity]);
			}
			if (vHistory.empty())
				return false;

			tTemporary = path;
			tTemporary += L".tmp";
			std::ofstream tFile(tTemporary, std::ios::binary | std::ios::trunc);
			if (!tFile)
				return false;
			bTemporaryCreated = true;
			tFile.imbue(std::locale::classic());
			tFile.precision(9);
			tFile << "sequence,frames,elapsed_ms,process_cpu_ms,frame_avg_ms,frame_peak_ms,features_avg_ms,depth,section,section_parent,section_path,avg_ms,peak_ms,scope_inclusive_avg_ms,scope_inclusive_peak_ms,calls_per_frame,calls_total,exclusive_us_per_call,inclusive_us_per_call,process_cpu_cores\n";
			std::vector<const Row*> vParents;
			vParents.reserve(MaxDepth);
			for (const auto& tSnapshot : vHistory)
			{
				vParents.clear();
				if (tSnapshot.rows.empty())
					WriteRow(tFile, tSnapshot, Row{}, vParents);
				else
					for (const auto& tRow : tSnapshot.rows)
					{
						vParents.resize(tRow.depth);
						WriteRow(tFile, tSnapshot, tRow, vParents);
						vParents.push_back(&tRow);
					}
			}
			tFile.close();
			if (tFile && MoveFileExW(tTemporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
				return true;
		}
		catch (...)
		{
		}
		if (bTemporaryCreated)
			DeleteFileW(tTemporary.c_str());
		return false;
	}

	void Shutdown() noexcept
	{
		s_bShutdown.store(true, std::memory_order_relaxed);
		auto& tState = GetState();
		std::lock_guard tLock(tState.mutex);
		for (auto& tSnapshot : tState.history)
			tSnapshot = Snapshot{};
		std::vector<std::unique_ptr<Node>>{}.swap(tState.roots);
		tState.sequence = tState.cpuAtStart = 0;
		tState.lastFrame = 0;
		tState.elapsedMs = tState.framePeakMs = 0;
		tState.frames = 0;
		s_iDepth = 0;
		s_aCache = {};
	}
}
