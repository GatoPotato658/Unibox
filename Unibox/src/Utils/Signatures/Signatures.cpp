#include "Signatures.h"

#include "../Memory/Memory.h"
#include "../../Core/Core.h"
#include "../../SDK/SDK.h"
#include "../Log/Log.h"
#include <string>
#include <format>
#include <vector>
#include <atomic>
#include <thread>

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

bool CSignature::Scan()
{
	m_dwVal = 0x0;
	m_flScanMs = 0.0;
	if (!m_sDLLName || !m_sSignature)
		return false;

	const double flScanStart = SDK::InitNowMs();
	const auto vModules = SplitModuleList(m_sDLLName);
	uintptr_t dwAddress = 0;
	for (const auto& sModule : vModules)
	{
		dwAddress = U::Memory.FindSignature(sModule.c_str(), m_sSignature);
		if (dwAddress)
			break;
	}
	m_flScanMs = SDK::InitNowMs() - flScanStart;
	if (!dwAddress)
		return false;

	uintptr_t dwValue = dwAddress;
	if (!U::Memory.ApplySignedOffset(dwValue, m_nOffset))
		return false;

	if (!dwValue)
		return false;

	m_dwVal = dwValue;
	return true;
}

void CSignature::ReportFailure()
{
	U::Core.AppendFailText(std::format("CSignature::Initialize() failed to initialize:\n  {}\n  {}\n  {}", m_sName ? m_sName : "", m_sDLLName ? m_sDLLName : "", m_sSignature ? m_sSignature : "").c_str());
}

void CSignature::ReportSlowScan()
{
	if (m_flScanMs >= 20.0)
		SDK::LogInitTiming(m_sName ? m_sName : "signature", m_flScanMs);
}

bool CSignature::Initialize()
{
	if (!Scan())
	{
		ReportFailure();
		return false;
	}
	ReportSlowScan();
	return true;
}

bool CSignatures::Initialize()
{
	SDK::CInitTimingScope tTotal("Signatures.Initialize");

	m_bFailed = false;

	auto& vRegistry = SignatureRegistry();
	const size_t uCount = vRegistry.size();

	{
		SDK::CInitTimingScope tScan("Signatures.Initialize scan");
		std::atomic<size_t> uNext{ 0 };
		const auto ScanWork = [&]()
		{
			for (;;)
			{
				const size_t i = uNext.fetch_add(1, std::memory_order_relaxed);
				if (i >= uCount)
					break;
				if (CSignature* pSignature = vRegistry[i])
					pSignature->m_bScanOK = pSignature->Scan();
			}
		};

		const unsigned uHW = std::thread::hardware_concurrency();
		const unsigned uWorkers = uHW > 2 ? uHW - 1 : 1;
		std::vector<std::thread> vPool;
		vPool.reserve(uWorkers);
		for (unsigned i = 1; i < uWorkers; ++i)
			vPool.emplace_back(ScanWork);
		ScanWork();
		for (auto& t : vPool)
			t.join();
	}

	size_t uTotal = 0;
	size_t uFailed = 0;
	for (CSignature* pSignature : vRegistry)
	{
		if (!pSignature)
			continue;

		++uTotal;
		if (!pSignature->m_bScanOK)
		{
			m_bFailed = true;
			++uFailed;
			pSignature->ReportFailure();
			continue;
		}
		pSignature->ReportSlowScan();
	}

	if (uFailed)
		Log::Error("signatures", "Initialized {}/{} signatures ({} failed)", uTotal - uFailed, uTotal, uFailed);
	else
		Log::Info("signatures", "Initialized {} signatures", uTotal);

	return !m_bFailed;
}
