#include "Signatures.h"

#include "../Memory/Memory.h"
#include "../../Core/Core.h"
#include "../../SDK/SDK.h"
#include "../Log/Log.h"
#include <string>
#include <format>
#include <vector>

static std::vector<CSignature*>& SignatureRegistry()
{
	static std::vector<CSignature*> vSignatures;
	return vSignatures;
}

CSignature::CSignature(const char* sDLLName, const char* sSignature, int8_t nOffset, const char* sName)
{
	m_dwVal = 0x0;
	m_sDLLName = sDLLName;
	m_sSignature = sSignature;
	m_nOffset = nOffset;
	m_sName = sName;

	SignatureRegistry().push_back(this);
}

bool CSignature::Initialize()
{
	m_dwVal = 0x0;
	const auto Fail = [this]()
	{
		U::Core.AppendFailText(std::format("CSignature::Initialize() failed to initialize:\n  {}\n  {}\n  {}", m_sName ? m_sName : "", m_sDLLName ? m_sDLLName : "", m_sSignature ? m_sSignature : "").c_str());
		return false;
	};

	if (!m_sDLLName || !m_sSignature)
		return Fail();

	const double flScanStart = SDK::InitNowMs();
	const auto vModules = SplitModuleList(m_sDLLName);
	uintptr_t dwAddress = 0;
	for (const auto& sModule : vModules)
	{
		dwAddress = U::Memory.FindSignature(sModule.c_str(), m_sSignature);
		if (dwAddress)
			break;
	}
	const double flScanMs = SDK::InitNowMs() - flScanStart;
	if (flScanMs >= 20.0)
		SDK::LogInitTiming(m_sName ? m_sName : "signature", flScanMs);
	if (!dwAddress)
		return Fail();

	uintptr_t dwValue = dwAddress;
	if (!U::Memory.ApplySignedOffset(dwValue, m_nOffset))
		return Fail();

	if (!dwValue)
		return Fail();

	m_dwVal = dwValue;
	return true;
}

bool CSignatures::Initialize()
{
	SDK::CInitTimingScope tTotal("Signatures.Initialize");

	m_bFailed = false;
	size_t uTotal = 0;
	size_t uFailed = 0;
	for (CSignature* pSignature : SignatureRegistry())
	{
		if (!pSignature)
			continue;

		++uTotal;
		if (!pSignature->Initialize())
		{
			m_bFailed = true;
			++uFailed;
		}
	}

	if (uFailed)
		Log::Error("signatures", "Initialized {}/{} signatures ({} failed)", uTotal - uFailed, uTotal, uFailed);
	else
		Log::Info("signatures", "Initialized {} signatures", uTotal);

	return !m_bFailed;
}
