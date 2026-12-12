#include "ByteFixes.h"

#include "../Core/Core.h"
#include "../Utils/Log/Log.h"
#include <cstring>
#include <format>

ByteFix::ByteFix(const char* sModule, const char* sSignature, int iOffset, const char* sFix)
{
	m_sModule = sModule;
	m_sSignature = sSignature;
	m_iOffset = iOffset;

	m_vFix = U::Memory.PatternToByte(sFix);
	m_iSize = m_vFix.size();
	m_vOriginal.resize(m_iSize);
}

ByteFix::EWriteResult ByteFix::Write(const std::vector<byte>& vBytes)
{
	if (!m_pAddress || !m_iSize || vBytes.size() != m_iSize)
		return EWriteResult::Failed;

	DWORD flOldProtect;
	if (!VirtualProtect(m_pAddress, m_iSize, PAGE_EXECUTE_READWRITE, &flOldProtect))
		return EWriteResult::Failed;

	std::vector<byte> vPrevious(m_iSize);
	std::memcpy(vPrevious.data(), m_pAddress, m_iSize);
	std::memcpy(m_pAddress, vBytes.data(), m_iSize);
	const auto bFlushed = FlushInstructionCache(GetCurrentProcess(), m_pAddress, m_iSize) != FALSE;
	DWORD flRestoredProtect;
	const auto bRestored = VirtualProtect(m_pAddress, m_iSize, flOldProtect, &flRestoredProtect) != FALSE;
	if (bFlushed && bRestored)
		return EWriteResult::Applied;

	DWORD flRollbackProtect;
	bool bRestoredBytes = false;
	if (VirtualProtect(m_pAddress, m_iSize, PAGE_EXECUTE_READWRITE, &flRollbackProtect))
	{
		std::memcpy(m_pAddress, vPrevious.data(), m_iSize);
		FlushInstructionCache(GetCurrentProcess(), m_pAddress, m_iSize);
		DWORD flRollbackRestoredProtect;
		VirtualProtect(m_pAddress, m_iSize, flOldProtect, &flRollbackRestoredProtect);
		bRestoredBytes = std::memcmp(m_pAddress, vPrevious.data(), m_iSize) == 0;
	}

	return bRestoredBytes ? EWriteResult::RolledBack : EWriteResult::Applied;
}

bool ByteFix::Initialize()
{
	if (m_bIsFixed)
		return true;

	const auto Fail = [this]()
	{
		U::Core.AppendFailText(std::format("ByteFix::Initialize() failed to initialize:\n  {}\n  {}", m_sModule ? m_sModule : "", m_sSignature ? m_sSignature : "").c_str());
		return false;
	};
	if (!m_iSize || m_vFix.size() != m_iSize || !m_sModule || !m_sSignature)
		return Fail();

	m_pAddress = LPVOID(U::Memory.FindSignature(m_sModule, m_sSignature));
	if (!m_pAddress)
		return Fail();

	const auto pSignatureAddress = reinterpret_cast<const byte*>(m_pAddress);
	const auto vExpected = U::Memory.PatternToInt(m_sSignature);
	if (vExpected.empty())
		return Fail();
	for (size_t i = 0; i < vExpected.size(); ++i)
	{
		if (vExpected[i] != -1 && pSignatureAddress[i] != vExpected[i])
			return Fail();
	}

	uintptr_t uFixAddress = reinterpret_cast<uintptr_t>(m_pAddress);
	if (!U::Memory.ApplySignedOffset(uFixAddress, m_iOffset))
		return Fail();

	m_pAddress = reinterpret_cast<LPVOID>(uFixAddress);

	MEMORY_BASIC_INFORMATION tMemoryInfo;
	if (VirtualQuery(m_pAddress, &tMemoryInfo, sizeof(tMemoryInfo)) != sizeof(tMemoryInfo)
		|| tMemoryInfo.State != MEM_COMMIT
		|| !tMemoryInfo.Protect
		|| (tMemoryInfo.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
		return Fail();

	const auto uRegionBase = reinterpret_cast<uintptr_t>(tMemoryInfo.BaseAddress);
	if (uFixAddress < uRegionBase || uFixAddress - uRegionBase >= tMemoryInfo.RegionSize
		|| m_iSize > tMemoryInfo.RegionSize - (uFixAddress - uRegionBase))
		return Fail();

	DWORD flOldProtect;
	if (!VirtualProtect(m_pAddress, m_iSize, PAGE_EXECUTE_READWRITE, &flOldProtect))
		return Fail();

	std::memcpy(m_vOriginal.data(), m_pAddress, m_iSize);
	DWORD flRestoredProtect;
	if (!VirtualProtect(m_pAddress, m_iSize, flOldProtect, &flRestoredProtect))
		return Fail();

	if (Write(m_vFix) != EWriteResult::Applied)
		return Fail();

	return m_bIsFixed = true;
}

void ByteFix::Unload()
{
	if (!m_bIsFixed)
		return;

	if (Write(m_vOriginal) == EWriteResult::Applied)
		m_bIsFixed = false;
	else
		U::Core.AppendFailText(std::format("ByteFix::Unload() failed to unload:\n  {}\n  {}", m_sModule ? m_sModule : "", m_sSignature ? m_sSignature : "").c_str());
}



bool CByteFixes::Initialize()
{
	m_vFixes = {
		ByteFix("engine.dll", "83 78 58 00 4C 89 74 24 48 0F 84 ? ? ? ? 48 8B 01 FF 90 98 04 00 00 4C 8B F0 48 85 C0 0F 84", 0x9, "90 E9"),
		ByteFix("engine.dll", "0F 87 ? ? ? ? 4A 63 84 2F", 0x0, "90 90 90 90 90 90"), // skybox fix
		ByteFix("vguimatsurface.dll", "66 83 FE ? 0F 84", 0x0, "66 83 FE 00"), // include '&' in text size

		ByteFix("client.dll", "40 53 48 81 EC ? ? ? ? 0F B7 DA", 0xe8, "A7"),
		// Removes loadout switch delay
		ByteFix("client.dll", "76 ? 48 8D 0D ? ? ? ? FF 15 ? ? ? ? 32 C0", 0x0, "EB"),
		ByteFix("client.dll", "80 7C 24 20 7B 0F 85 ? ? ? ? 48 8B C8 E8", 0x5, "75 0C 90 90 90 90"),
	};

	bool bFail = false;
	for (auto& tFix : m_vFixes)
	{
		if (!tFix.Initialize())
			bFail = true;
	}

	if (bFail)
		Log::Error("fixes", "ByteFix initialization failed ({} fixes)", m_vFixes.size());
	else
		Log::Info("fixes", "Applied {} byte fixes", m_vFixes.size());

	return !bFail;
}

void CByteFixes::Unload()
{
	for (auto& tFix : m_vFixes)
		tFix.Unload();
}
