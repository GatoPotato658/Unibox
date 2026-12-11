#pragma once

#include <filesystem>
#include <string>

namespace FileName
{
	inline bool IsSafe(const std::string& sName)
	{
		if (sName.empty() || sName == "." || sName == ".." || sName.size() > 128)
			return false;

		for (unsigned char c : sName)
		{
			if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*')
				return false;
		}
		if (sName.back() == '.' || sName.back() == ' ')
			return false;

		std::u8string sDevice;
		try
		{
			const std::filesystem::path tPath(sName);
			if (tPath.filename() != tPath)
				return false;
			sDevice = tPath.u8string();
		}
		catch (const std::system_error&)
		{
			return false;
		}

		if (const auto uDot = sDevice.find(u8'.'); uDot != std::u8string::npos)
			sDevice.resize(uDot);
		while (!sDevice.empty() && sDevice.back() == u8' ')
			sDevice.pop_back();
		for (char8_t& c : sDevice)
			if (c >= u8'a' && c <= u8'z')
				c -= u8'a' - u8'A';

		if (sDevice == u8"CON" || sDevice == u8"PRN" || sDevice == u8"AUX" || sDevice == u8"NUL" ||
			sDevice == u8"CONIN$" || sDevice == u8"CONOUT$")
			return false;
		if (sDevice.starts_with(u8"COM") || sDevice.starts_with(u8"LPT"))
		{
			const auto sNumber = sDevice.substr(3);
			if ((sNumber.size() == 1 && sNumber[0] >= u8'1' && sNumber[0] <= u8'9') ||
				sNumber == u8"\u00b9" || sNumber == u8"\u00b2" || sNumber == u8"\u00b3")
				return false;
		}

		return true;
	}
}
