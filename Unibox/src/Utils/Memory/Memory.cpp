#include "Memory.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <format>
#include <Psapi.h>

namespace
{
	bool ParsePattern(const char* szPattern, std::vector<int>& vPattern, bool bAllowWildcards)
	{
		if (!szPattern)
			return false;

		const auto* pCurrent = szPattern;
		while (*pCurrent)
		{
			while (*pCurrent && std::isspace(static_cast<unsigned char>(*pCurrent)))
				++pCurrent;

			if (!*pCurrent)
				break;

			if (*pCurrent == '?')
			{
				if (!bAllowWildcards)
					return false;

				++pCurrent;
				if (*pCurrent == '?')
					++pCurrent;

				if (*pCurrent && !std::isspace(static_cast<unsigned char>(*pCurrent)))
					return false;

				vPattern.push_back(-1);
				continue;
			}

			char* pEnd = nullptr;
			const auto uValue = std::strtoul(pCurrent, &pEnd, 16);
			if (pEnd == pCurrent || uValue > 0xFF || pEnd - pCurrent > 2 || (*pEnd && !std::isspace(static_cast<unsigned char>(*pEnd))))
				return false;

			vPattern.push_back(static_cast<int>(uValue));
			pCurrent = pEnd;
		}

		return !vPattern.empty();
	}

	uintptr_t ScanPattern(const byte* pStart, size_t iRange, const int* pPattern, size_t iPatternSize, uintptr_t uSkipAddress = 0, bool* bRetFound = nullptr)
	{
		if (bRetFound)
			*bRetFound = false;
		if (!pStart || !pPattern || iPatternSize > iRange)
			return 0;

		size_t iAnchor = iPatternSize;
		for (size_t i = 0; i < iPatternSize; ++i)
		{
			if (pPattern[i] != -1)
			{
				iAnchor = i;
				break;
			}
		}

		const size_t iLastMatch = iRange - iPatternSize;
		if (iAnchor == iPatternSize)
		{
			for (size_t i = 0; i <= iLastMatch; ++i)
			{
				const uintptr_t uAddress = uintptr_t(pStart + i);
				if (uAddress == uSkipAddress)
				{
					if (bRetFound)
						*bRetFound = true;
					continue;
				}
				return uAddress;
			}
			return 0;
		}

		const byte iAnchorByte = static_cast<byte>(pPattern[iAnchor]);
		const size_t iLastAnchor = iLastMatch + iAnchor;
		size_t iAnchorPos = iAnchor;
		while (iAnchorPos <= iLastAnchor)
		{
			const auto* pHit = static_cast<const byte*>(std::memchr(pStart + iAnchorPos, iAnchorByte, iLastAnchor - iAnchorPos + 1));
			if (!pHit)
				break;

			const size_t iMatch = size_t(pHit - pStart) - iAnchor;
			bool bFound = true;
			for (size_t i = 0; i < iPatternSize; ++i)
			{
				if (pPattern[i] != -1 && pStart[iMatch + i] != pPattern[i])
				{
					bFound = false;
					break;
				}
			}

			const uintptr_t uAddress = uintptr_t(pStart + iMatch);
			if (uAddress == uSkipAddress)
			{
				if (bRetFound)
					*bRetFound = bFound;
			}
			else if (bFound)
				return uAddress;

			iAnchorPos = iMatch + iAnchor + 1;
		}

		return 0;
	}
}

std::vector<byte> CMemory::PatternToByte(const char* szPattern)
{
	std::vector<int> vParsed;
	if (!ParsePattern(szPattern, vParsed, false))
		return {};

	std::vector<byte> vPattern;
	vPattern.reserve(vParsed.size());
	for (const auto iByte : vParsed)
		vPattern.push_back(static_cast<byte>(iByte));
	return vPattern;
}

std::vector<int> CMemory::PatternToInt(const char* szPattern)
{
	std::vector<int> vPattern;
	if (!ParsePattern(szPattern, vPattern, true))
		return {};
	return vPattern;
}

uintptr_t CMemory::FindSignature(const char* szModule, const char* szPattern)
{
	if (!szModule || !szPattern)
		return 0x0;

	const auto hModule = GetModuleHandle(szModule);
	if (!hModule)
		return 0x0;

	MODULEINFO lpModuleInfo;
	if (!GetModuleInformation(GetCurrentProcess(), hModule, &lpModuleInfo, sizeof(MODULEINFO)))
		return 0x0;

	const auto iImageSize = static_cast<size_t>(lpModuleInfo.SizeOfImage);
	if (!iImageSize)
		return 0x0;

	const auto vPattern = PatternToInt(szPattern);
	const auto iPatternSize = vPattern.size();
	if (!iPatternSize || iPatternSize > iImageSize)
		return 0x0;

	return ScanPattern(reinterpret_cast<byte*>(hModule), iImageSize, vPattern.data(), iPatternSize);
}

uintptr_t CMemory::FindOptionalSignature(const char* szModule, const char* szPattern)
{
	const auto dwAddress = FindSignature(szModule, szPattern);
	if (!dwAddress || FindSignatureAtAddress(dwAddress, szPattern, dwAddress))
		return 0x0;

	return dwAddress;
}

std::string CMemory::GetModuleName(uintptr_t uAddress)
{
	HMODULE hModule;
	char cModuleName[MAX_PATH] = {};

	if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
		GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		(LPCSTR)uAddress, &hModule))
	{
		if (GetModuleBaseNameA(GetCurrentProcess(), hModule, cModuleName, MAX_PATH))
			return cModuleName;
	}

	return "Unknown";
}

uintptr_t CMemory::FindSignatureAtAddress(uintptr_t uAddress, const char* szPattern, uintptr_t uSkipAddress, bool* bRetFound)
{
	const auto vPattern = PatternToInt(szPattern);
	return FindSignatureAtAddress(uAddress, vPattern, uSkipAddress, bRetFound);
}

uintptr_t CMemory::FindSignatureAtAddress(uintptr_t uAddress, const std::vector<int>& vPattern, uintptr_t uSkipAddress, bool* bRetFound)
{
	if (bRetFound)
		*bRetFound = false;

	if (!uAddress || vPattern.empty())
		return 0x0;
	for (const auto iByte : vPattern)
	{
		if (iByte < -1 || iByte > 0xFF)
			return 0x0;
	}

	HMODULE hMod = nullptr;
	if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCSTR>(uAddress), &hMod))
		return 0x0;

	MODULEINFO lpModuleInfo;
	if (!GetModuleInformation(GetCurrentProcess(), hMod, &lpModuleInfo, sizeof(MODULEINFO)))
		return 0x0;

	const auto uModuleBase = reinterpret_cast<uintptr_t>(hMod);
	const auto iImageSize = static_cast<size_t>(lpModuleInfo.SizeOfImage);
	if (!iImageSize || uAddress < uModuleBase || uAddress - uModuleBase >= iImageSize)
		return 0x0;

	const auto iRemainingSize = iImageSize - (uAddress - uModuleBase);
	return ScanPattern(reinterpret_cast<byte*>(uAddress), iRemainingSize, vPattern.data(), vPattern.size(), uSkipAddress, bRetFound);
}

using CreateInterfaceFn = void*(*)(const char* pName, int* pReturnCode);

PVOID CMemory::FindInterface(const char* szModule, const char* szObject)
{
	const auto CreateInterface = GetModuleExport<CreateInterfaceFn>(szModule, "CreateInterface");
	return CreateInterface ? CreateInterface(szObject, nullptr) : nullptr;
}

std::string CMemory::GetModuleOffset(uintptr_t uAddress)
{
	HMODULE hModule;
	if (!GetModuleHandleEx(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, LPCSTR(uAddress), &hModule))
		return std::format("{:#x}", uAddress);

	uintptr_t uBase = uintptr_t(hModule);
	if (char buffer[MAX_PATH]; GetModuleBaseName(GetCurrentProcess(), hModule, buffer, sizeof(buffer) / sizeof(char)))
		return std::format("{}+{:#x}", buffer, uAddress - uBase);

	return std::format("{:#x}+{:#x}", uBase, uAddress - uBase);
}
