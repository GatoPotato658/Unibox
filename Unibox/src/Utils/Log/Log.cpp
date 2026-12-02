#include "Log.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <share.h>

namespace Log
{
	namespace
	{
		constexpr std::uintmax_t MaxLogSizeBytes = 4ull * 1024ull * 1024ull;

		struct State
		{
			std::mutex mutex;
			std::filesystem::path directory;
			std::filesystem::path filePath;
			FILE* file = nullptr;
			bool initialized = false;
			bool sessionWritten = false;
		};

		std::atomic<bool> s_bShutdown = false;

		State& GetState()
		{
			static State* s_pState = new State();
			return *s_pState;
		}

		const char* LevelText(Level eLevel) noexcept
		{
			switch (eLevel)
			{
			case Level::Warn: return "warn";
			case Level::Error: return "error";
			default: return "info";
			}
		}

		std::filesystem::path ResolveDefaultDirectory()
		{
			std::error_code tError;
			const auto tCurrent = std::filesystem::current_path(tError);
			if (!tError && !tCurrent.empty())
				return tCurrent / "unibox";
			return std::filesystem::path("unibox");
		}

		void OpenLogFileLocked(State& tState, bool bRotate)
		{
			if (tState.file)
			{
				std::fclose(tState.file);
				tState.file = nullptr;
			}

			if (tState.directory.empty())
				tState.directory = ResolveDefaultDirectory();

			std::error_code tError;
			std::filesystem::create_directories(tState.directory, tError);
			tState.filePath = tState.directory / "unibox.log";

			if (bRotate && std::filesystem::exists(tState.filePath, tError))
			{
				const auto uSize = std::filesystem::file_size(tState.filePath, tError);
				if (!tError && uSize >= MaxLogSizeBytes)
				{
					const auto tOldPath = tState.directory / "unibox.log.old";
					std::filesystem::remove(tOldPath, tError);
					std::filesystem::rename(tState.filePath, tOldPath, tError);
				}
			}

			tState.file = _wfsopen(tState.filePath.c_str(), L"a", _SH_DENYNO);
			tState.initialized = true;
		}

		void WriteSessionBannerLocked(State& tState)
		{
			if (!tState.file || tState.sessionWritten)
				return;

			SYSTEMTIME tTime{};
			GetLocalTime(&tTime);
			std::fprintf(
				tState.file,
				"=== unibox session started %04u-%02u-%02u %02u:%02u:%02u.%03u (%s %s, built %s %s) ===\n",
				tTime.wYear, tTime.wMonth, tTime.wDay,
				tTime.wHour, tTime.wMinute, tTime.wSecond, tTime.wMilliseconds,
				__CONFIGURATION__, __PLATFORM__, __DATE__, __TIME__);
			std::fflush(tState.file);
			tState.sessionWritten = true;
		}
	}

	void Initialize(const std::filesystem::path& tDirectory)
	{
		if (s_bShutdown.load(std::memory_order_acquire))
			return;

		try
		{
			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			if (!tDirectory.empty())
				tState.directory = tDirectory;
			OpenLogFileLocked(tState, true);
			WriteSessionBannerLocked(tState);
		}
		catch (...) {}
	}

	void Shutdown() noexcept
	{
		if (s_bShutdown.exchange(true, std::memory_order_acq_rel))
			return;

		try
		{
			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			if (tState.file)
			{
				SYSTEMTIME tTime{};
				GetLocalTime(&tTime);
				std::fprintf(
					tState.file,
					"=== unibox session ended %04u-%02u-%02u %02u:%02u:%02u.%03u ===\n",
					tTime.wYear, tTime.wMonth, tTime.wDay,
					tTime.wHour, tTime.wMinute, tTime.wSecond, tTime.wMilliseconds);
				std::fflush(tState.file);
				std::fclose(tState.file);
				tState.file = nullptr;
			}
		}
		catch (...) {}
	}

	void Flush() noexcept
	{
		if (s_bShutdown.load(std::memory_order_acquire))
			return;

		try
		{
			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			if (tState.file)
				std::fflush(tState.file);
		}
		catch (...) {}
	}

	bool Clear() noexcept
	{
		if (s_bShutdown.load(std::memory_order_acquire))
			return false;

		try
		{
			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			if (tState.file)
			{
				std::fclose(tState.file);
				tState.file = nullptr;
			}
			if (tState.directory.empty())
				tState.directory = ResolveDefaultDirectory();
			std::error_code tError;
			std::filesystem::create_directories(tState.directory, tError);
			tState.filePath = tState.directory / "unibox.log";
			tState.file = _wfsopen(tState.filePath.c_str(), L"w", _SH_DENYNO);
			if (!tState.file)
				return false;
			tState.initialized = true;
			tState.sessionWritten = false;
			WriteSessionBannerLocked(tState);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	std::filesystem::path GetPath()
	{
		auto& tState = GetState();
		std::lock_guard tLock(tState.mutex);
		if (!tState.filePath.empty())
			return tState.filePath;
		return (tState.directory.empty() ? ResolveDefaultDirectory() : tState.directory) / "unibox.log";
	}

	void Write(Level eLevel, std::string_view sTag, std::string_view sMessage, bool bDebugOutput) noexcept
	{
		if (s_bShutdown.load(std::memory_order_acquire))
			return;

		try
		{
			SYSTEMTIME tTime{};
			GetLocalTime(&tTime);
			const unsigned long ulTid = GetCurrentThreadId();

			std::string sLine;
			sLine.reserve(sTag.size() + sMessage.size() + 64);
			sLine = std::format(
				"[{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}] [tid:{:04X}] [{}] ",
				tTime.wYear, tTime.wMonth, tTime.wDay,
				tTime.wHour, tTime.wMinute, tTime.wSecond, tTime.wMilliseconds,
				ulTid, LevelText(eLevel));
			if (!sTag.empty())
			{
				sLine += '[';
				sLine += sTag;
				sLine += "] ";
			}
			sLine += sMessage;
			while (!sLine.empty() && (sLine.back() == '\n' || sLine.back() == '\r'))
				sLine.pop_back();
			sLine += '\n';

			if (bDebugOutput)
				OutputDebugStringA(sLine.c_str());

			auto& tState = GetState();
			std::lock_guard tLock(tState.mutex);
			if (!tState.initialized)
			{
				OpenLogFileLocked(tState, true);
				WriteSessionBannerLocked(tState);
			}
			if (!tState.file)
				return;

			std::fwrite(sLine.data(), 1, sLine.size(), tState.file);
			std::fflush(tState.file);
		}
		catch (...) {}
	}
}
