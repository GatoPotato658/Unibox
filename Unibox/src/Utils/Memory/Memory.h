#pragma once
#include "../Macros/Macros.h"
#include <Windows.h>
#include <cstdint>
#include <vector>
#include <string>

inline std::vector<std::string> SplitModuleList(const char* sModules)
{
	std::vector<std::string> vModules;
	const char* pCurrent = sModules;
	while (pCurrent && *pCurrent)
	{
		while (*pCurrent == ',' || *pCurrent == ' ')
			++pCurrent;

		const char* pBegin = pCurrent;
		while (*pCurrent && *pCurrent != ',' && *pCurrent != ' ')
			++pCurrent;

		if (pCurrent != pBegin)
			vModules.emplace_back(pBegin, pCurrent);
	}
	return vModules;
}

class CMemory
{
public:
	std::vector<byte> PatternToByte(const char* szPattern);
	std::vector<int> PatternToInt(const char* szPattern);
	uintptr_t FindSignature(const char* szModule, const char* szPattern);
	uintptr_t FindOptionalSignature(const char* szModule, const char* szPattern);
	uintptr_t FindSignatureAtAddress(uintptr_t uAddress, const char* szPattern, uintptr_t uSkipAddress = 0x0, bool* bRetFound = nullptr);
	uintptr_t FindSignatureAtAddress(uintptr_t uAddress, const std::vector<int>& vPattern, uintptr_t uSkipAddress = 0x0, bool* bRetFound = nullptr);
	PVOID FindInterface(const char* szModule, const char* szObject);
	std::string GetModuleOffset(void* pAddress) { return GetModuleOffset(uintptr_t(pAddress)); };
	std::string GetModuleOffset(uintptr_t uAddress);
	std::string GetModuleName(uintptr_t uAddress);

	inline void* GetVirtual(void* p, size_t i)
	{
		auto vTable = *reinterpret_cast<void***>(p);
		return vTable[i];
	}

	inline void* GetVirtual(uintptr_t u, size_t i)
	{
		auto vTable = *reinterpret_cast<void***>(u);
		return vTable[i];
	}

	template <size_t I, typename T, typename... Args>
	inline T CallVirtual(void* p, Args... args) const
	{
		auto vTable = *reinterpret_cast<void***>(p);
		return reinterpret_cast<T(__fastcall*)(void*, Args...)>(vTable[I])(p, args...);
	}

	template <size_t I, typename T, typename... Args>
	inline T CallVirtual(uintptr_t u, Args... args) const
	{
		auto p = reinterpret_cast<void*>(u);
		auto vTable = *reinterpret_cast<void***>(p);
		return reinterpret_cast<T(__fastcall*)(void*, Args...)>(vTable[I])(p, args...);
	}

	inline uintptr_t RelToAbs(uintptr_t uAddress, uintptr_t uOffset = 3)
	{
		return *reinterpret_cast<int32_t*>(uAddress + uOffset) + uAddress + sizeof(int32_t) + uOffset;
	}

	inline bool ApplySignedOffset(uintptr_t& uAddress, int64_t iOffset) const
	{
		if (iOffset < 0)
		{
			const uintptr_t uOffset = static_cast<uintptr_t>(-(iOffset + 1)) + 1;
			if (uOffset > uAddress)
				return false;

			uAddress -= uOffset;
			return true;
		}

		const uintptr_t uOffset = static_cast<uintptr_t>(iOffset);
		if (uOffset > UINTPTR_MAX - uAddress)
			return false;

		uAddress += uOffset;
		return true;
	}

	template <typename T>
	inline T GetModuleExport(const char* szModule, const char* szExport)
	{
		if (!szModule || !szExport)
			return nullptr;

		if (const auto hModule = GetModuleHandle(szModule))
		{
			if (const auto pProc = GetProcAddress(hModule, szExport))
				return reinterpret_cast<T>(pProc);
		}

		return reinterpret_cast<T>(nullptr);
	}
};

ADD_FEATURE_CUSTOM(CMemory, Memory, U);

#define OFFSET(name, type, offset) inline type& name() \
{ \
	return *reinterpret_cast<type*>(uintptr_t(this) + offset); \
}

#define OFFSET_EMBED(name, type, offset) inline type name() \
{ \
	return reinterpret_cast<type>(uintptr_t(this) + offset); \
}

#define OFFSET_SIG(name, type, sig, readType, sigOffset) inline type& name() \
{ \
	static const int nOffset = S::sig.ReadAt<readType>(sigOffset); \
	return *reinterpret_cast<type*>(uintptr_t(this) + nOffset); \
}

#define OFFSET_SIG_ADD(name, type, sig, readType, sigOffset, add) inline type& name() \
{ \
	static const int nOffset = S::sig.ReadAt<readType>(sigOffset) + add; \
	return *reinterpret_cast<type*>(uintptr_t(this) + nOffset); \
}

#define OFFSET_SIG_EMBED(name, type, sig, readType, sigOffset) inline type name() \
{ \
	static const int nOffset = S::sig.ReadAt<readType>(sigOffset); \
	return reinterpret_cast<type>(uintptr_t(this) + nOffset); \
}

#define CONDGET(name, conditions, cond) inline bool name() \
{ \
	return conditions & cond; \
}

#define VIRTUAL(name, type, index, ...) inline type name() \
{ \
	return U::Memory.CallVirtual<index, type>(##__VA_ARGS__); \
}

#define VIRTUAL_ARGS(name, type, index, args, ...) inline type name##args \
{ \
	return U::Memory.CallVirtual<index, type>(##__VA_ARGS__); \
}
