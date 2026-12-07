#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Profiler
{
	struct WorkCounts
	{
		std::uint64_t items = 0;
		std::uint64_t cacheHits = 0;
		std::uint64_t cacheMisses = 0;
		std::uint64_t capacityGrowths = 0;
	};

	struct Row
	{
		std::string name;
		unsigned depth = 0;
		bool isEngine = false;
		bool isWorker = false;
		bool idle = false;
		double avgMs = 0, peakMs = 0, sessionPeakMs = 0;
		double inclusiveAvgMs = 0, inclusivePeakMs = 0, maxCallMs = 0;
		double callsPerFrame = 0;
		std::uint64_t totalCalls = 0;
		std::uint64_t intervalsWithCalls = 0, peakCallsPerInterval = 0;
		WorkCounts work = {};
	};

	struct Snapshot
	{
		double frameMs = 0, framePeakMs = 0, sessionFramePeakMs = 0;
		double frameMinMs = 0, frameP50Ms = 0, frameP95Ms = 0, frameP99Ms = 0;
		double featuresMs = 0, engineMs = 0, workersMs = 0;
		double collectorMs = 0, collectorPeakMs = 0;
		unsigned frames = 0;
		double elapsedMs = 0, processCpuMs = 0;
		double sessionElapsedMs = 0;
		std::uint64_t sequence = 0;
		std::uint64_t firstFrame = 0, lastFrame = 0;
		std::int64_t unixTimeMs = 0;
		std::uint64_t droppedScopes = 0, collectorFailures = 0, historyOverwritten = 0;
		bool partialWindow = false, processCpuValid = false;
		std::vector<Row> rows;
	};

	struct FrameSample
	{
		double frameMs = 0;
		double featuresMs = 0;
		double engineMs = 0;
		double workersMs = 0;
	};

	class Scope
	{
	public:
		explicit Scope(const char* name, bool isEngine = false) noexcept;
		~Scope() { Close(); }
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;

		void Close() noexcept;

	private:
		std::uint64_t m_iToken = 0;
		unsigned m_iIndex = 0;
	};

	void SetThreadInfo(const char* name, bool isWorker) noexcept;
	void AddWork(WorkCounts work) noexcept;
	unsigned CaptureDepth() noexcept;
	void RestoreDepth(unsigned depth) noexcept;
	void EndFrame() noexcept;
	void Reset() noexcept;
	std::shared_ptr<const Snapshot> GetSnapshot();
	std::vector<FrameSample> GetFrameHistory();
	std::string FormatSummary(const Snapshot& snapshot, size_t maxHotspots = 15);
	bool ExportCSV(const std::filesystem::path& path);
	void Shutdown() noexcept;
}

#define PERF_CAT_(a, b) a##b
#define PERF_CAT(a, b) PERF_CAT_(a, b)
#define PERF_SCOPE(name) Profiler::Scope PERF_CAT(tPerfScope, __COUNTER__)(name, false)
#define PERF_ENGINE_SCOPE(name) Profiler::Scope PERF_CAT(tPerfScope, __COUNTER__)(name, true)
#define PERF_THREAD(name, isWorker) Profiler::SetThreadInfo(name, isWorker)
#define PERF_WORK(items, hits, misses, growths) Profiler::AddWork({ static_cast<std::uint64_t>(items), static_cast<std::uint64_t>(hits), static_cast<std::uint64_t>(misses), static_cast<std::uint64_t>(growths) })
