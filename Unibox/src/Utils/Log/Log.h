#pragma once

#include <filesystem>
#include <format>
#include <string>
#include <string_view>

namespace Log
{
	enum class Level
	{
		Info,
		Warn,
		Error
	};

	void Initialize(const std::filesystem::path& tDirectory = {});
	void Shutdown() noexcept;
	void Flush() noexcept;
	bool Clear() noexcept;
	std::filesystem::path GetPath();

	void Write(Level eLevel, std::string_view sTag, std::string_view sMessage, bool bDebugOutput = false) noexcept;

	template <class... Args>
	inline void Info(std::string_view sTag, std::format_string<Args...> tFmt, Args&&... args) noexcept
	{
		try
		{
			Write(Level::Info, sTag, std::format(tFmt, std::forward<Args>(args)...), true);
		}
		catch (...) {}
	}

	template <class... Args>
	inline void Warn(std::string_view sTag, std::format_string<Args...> tFmt, Args&&... args) noexcept
	{
		try
		{
			Write(Level::Warn, sTag, std::format(tFmt, std::forward<Args>(args)...), true);
		}
		catch (...) {}
	}

	template <class... Args>
	inline void Error(std::string_view sTag, std::format_string<Args...> tFmt, Args&&... args) noexcept
	{
		try
		{
			Write(Level::Error, sTag, std::format(tFmt, std::forward<Args>(args)...), true);
		}
		catch (...) {}
	}
}
