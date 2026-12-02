#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Profiler
{
	struct Row
	{
		std::string name;
		unsigned depth = 0;
		double avgMs = 0, peakMs = 0;
		double inclusiveAvgMs = 0, inclusivePeakMs = 0;
		double callsPerFrame = 0;
		std::uint64_t totalCalls = 0;
	};

	struct Snapshot
	{
		double frameMs = 0, framePeakMs = 0, featuresMs = 0;
		unsigned frames = 0;
		double elapsedMs = 0, processCpuMs = 0;
		std::uint64_t sequence = 0;
		std::vector<Row> rows;
	};

	class Scope
	{
	public:
		explicit Scope(const char* name) noexcept;
		~Scope() { Close(); }
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;

		void Close() noexcept;

	private:
		std::uint64_t m_iToken = 0;
		unsigned m_iIndex = 0;
	};

	unsigned CaptureDepth() noexcept;
	void RestoreDepth(unsigned depth) noexcept;
	void EndFrame() noexcept;
	Snapshot GetSnapshot();
	bool ExportCSV(const std::filesystem::path& path);
	void Shutdown() noexcept;
}

#define PERF_CAT_(a, b) a##b
#define PERF_CAT(a, b) PERF_CAT_(a, b)
#define PERF_SCOPE(name) Profiler::Scope PERF_CAT(tPerfScope, __COUNTER__)(name)
