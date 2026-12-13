#include "BytePatches.h"

#include "../Core/Core.h"
#include "../Utils/Log/Log.h"
#include <cstring>
#include <format>

BytePatch::BytePatch(const char* sModule, const char* sSignature, int iOffset, const char* sPatch)
{
	m_sModule = sModule;
	m_sSignature = sSignature;
	m_iOffset = iOffset;

	m_vPatch = U::Memory.PatternToByte(sPatch);
	m_iSize = m_vPatch.size();
}

bool BytePatch::Initialize()
{
	if (m_bIsPatched)
		return true;

	const auto Fail = [this]()
	{
		U::Core.AppendFailText(std::format("BytePatch::Initialize() failed to initialize:\n  {}\n  {}", m_sModule ? m_sModule : "", m_sSignature ? m_sSignature : "").c_str());
		return false;
	};
	if (!m_iSize || m_vPatch.size() != m_iSize || !m_sModule || !m_sSignature)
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

	uintptr_t uPatchAddress = reinterpret_cast<uintptr_t>(m_pAddress);
	if (!U::Memory.ApplySignedOffset(uPatchAddress, m_iOffset))
		return Fail();

	m_pAddress = reinterpret_cast<LPVOID>(uPatchAddress);

	MEMORY_BASIC_INFORMATION tMemoryInfo;
	if (VirtualQuery(m_pAddress, &tMemoryInfo, sizeof(tMemoryInfo)) != sizeof(tMemoryInfo)
		|| tMemoryInfo.State != MEM_COMMIT
		|| !tMemoryInfo.Protect
		|| (tMemoryInfo.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
		return Fail();

	const auto uRegionBase = reinterpret_cast<uintptr_t>(tMemoryInfo.BaseAddress);
	if (uPatchAddress < uRegionBase || uPatchAddress - uRegionBase >= tMemoryInfo.RegionSize
		|| m_iSize > tMemoryInfo.RegionSize - (uPatchAddress - uRegionBase))
		return Fail();

	m_Hook = estra::byte_patch::create(m_pAddress, m_vPatch.data(), m_iSize);
	if (!m_Hook.valid() || !m_Hook.enable())
		return Fail();

	return m_bIsPatched = true;
}

void BytePatch::Unload()
{
	if (!m_bIsPatched)
		return;

	if (m_Hook.disable())
		m_bIsPatched = false;
	else
		U::Core.AppendFailText(std::format("BytePatch::Unload() failed to unload:\n  {}\n  {}", m_sModule ? m_sModule : "", m_sSignature ? m_sSignature : "").c_str());
}



bool CBytePatches::Initialize()
{
	m_vPatches.reserve(6);
	m_vPatches.emplace_back("engine.dll", "83 78 58 00 4C 89 74 24 48 0F 84 ? ? ? ? 48 8B 01 FF 90 98 04 00 00 4C 8B F0 48 85 C0 0F 84", 0x9, "90 E9");
	m_vPatches.emplace_back("engine.dll", "0F 87 ? ? ? ? 4A 63 84 2F", 0x0, "90 90 90 90 90 90"); // skybox fix
	m_vPatches.emplace_back("vguimatsurface.dll", "66 83 FE ? 0F 84", 0x0, "66 83 FE 00"); // include '&' in text size

	m_vPatches.emplace_back("client.dll", "40 53 48 81 EC ? ? ? ? 0F B7 DA", 0xe8, "A7");
	// Removes loadout switch delay
	m_vPatches.emplace_back("client.dll", "76 ? 48 8D 0D ? ? ? ? FF 15 ? ? ? ? 32 C0", 0x0, "EB");
	m_vPatches.emplace_back("client.dll", "80 7C 24 20 7B 0F 85 ? ? ? ? 48 8B C8 E8", 0x5, "75 0C 90 90 90 90");

	bool bFail = false;
	for (auto& tPatch : m_vPatches)
	{
		if (!tPatch.Initialize())
			bFail = true;
	}

	if (bFail)
		Log::Error("patches", "BytePatch initialization failed ({} patches)", m_vPatches.size());
	else
		Log::Info("patches", "Applied {} byte patches", m_vPatches.size());

	return !bFail;
}

void CBytePatches::Unload()
{
	for (auto& tPatch : m_vPatches)
		tPatch.Unload();
}
