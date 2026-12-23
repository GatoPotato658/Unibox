#include "Interfaces.h"
#include "../Memory/Memory.h"
#include "../../Core/Core.h"
#include "../../SDK/Definitions/Interfaces.h"
#include "../Log/Log.h"
#include <string>
#include <format>
#include <vector>

#pragma warning (disable: 4172)

static std::vector<InterfaceInit_t*>& InterfaceRegistry()
{
	static std::vector<InterfaceInit_t*> vInterfaces;
	return vInterfaces;
}

InterfaceInit_t::InterfaceInit_t(void** pPtr, const char* sSymbol, const char* sDLL, const char* sName, int8_t nType, int8_t nOffset, int8_t nDereferenceCount, bool bNullCheck)
{
	m_pPtr = pPtr;
	m_sSymbol = sSymbol;
	m_sDLL = sDLL;
	m_sName = sName;
	m_nType = nType;
	m_nOffset = nOffset;
	m_nDereferenceCount = nDereferenceCount;
	m_bNullCheck = bNullCheck;

	InterfaceRegistry().push_back(this);
}

bool CInterfaces::Initialize()
{
	m_bFailed = false;
	for (InterfaceInit_t* Interface : InterfaceRegistry())
	{
		if (!Interface || !Interface->m_pPtr || !Interface->m_sDLL || !Interface->m_sName)
		{
			m_bFailed = true;
			continue;
		}

		*Interface->m_pPtr = nullptr;
		const char* sModule = nullptr;
		const auto vModules = SplitModuleList(Interface->m_sDLL);
		if (vModules.size() == 1)
			sModule = vModules.front().c_str();
		else
		{
			for (const auto& sName : vModules)
			{
				if (GetModuleHandle(sName.c_str()))
				{
					sModule = sName.c_str();
					break;
				}
			}
			if (!sModule)
			{
				std::string sModuleList;
				for (const auto& sName : vModules)
				{
					if (!sModuleList.empty())
						sModuleList += ", ";
					sModuleList += sName;
				}

				U::Core.AppendFailText(std::format("CInterfaces::Initialize() failed to find module:\n  {}\n  {}\n  {}", Interface->m_sSymbol, sModuleList, Interface->m_sName).c_str());
				m_bFailed = true;
				continue;
			}
		}
		if (!sModule || !*sModule)
		{
			m_bFailed = true;
			continue;
		}

		switch (Interface->m_nType)
		{
		case 0:
		{
			*Interface->m_pPtr = U::Memory.FindInterface(sModule, Interface->m_sName);
			break;
		}
		case 1:
		{
			*Interface->m_pPtr = U::Memory.GetModuleExport<void*>(sModule, Interface->m_sName);
			break;
		}
		case 2:
		{
			auto dwDest = U::Memory.FindSignature(sModule, Interface->m_sName);
			if (!dwDest)
			{
				U::Core.AppendFailText(std::format("CInterfaces::Initialize() failed to find signature:\n  {}\n  {}\n  {}", Interface->m_sSymbol, sModule, Interface->m_sName).c_str());
				m_bFailed = true;
				break;
			}

			*Interface->m_pPtr = reinterpret_cast<void*>(U::Memory.RelToAbs(dwDest) + Interface->m_nOffset);
			break;
		}
		default:
			m_bFailed = true;
			break;
		}

		if (!*Interface->m_pPtr)
		{
			if (Interface->m_bNullCheck)
			{
				U::Core.AppendFailText(std::format("CInterfaces::Initialize() failed to initialize:\n  {}\n  {}\n  {}", Interface->m_sSymbol, sModule, Interface->m_sName).c_str());
				m_bFailed = true;
			}
			continue;
		}

		bool bDereferenceFailed = false;
		for (int n = 0; n < Interface->m_nDereferenceCount; n++)
		{
			if (!*Interface->m_pPtr)
			{
				bDereferenceFailed = true;
				break;
			}

			*Interface->m_pPtr = *reinterpret_cast<void**>(*Interface->m_pPtr);
		}

		if (bDereferenceFailed || (Interface->m_bNullCheck && !*Interface->m_pPtr))
		{
			U::Core.AppendFailText(std::format("CInterfaces::Initialize() failed to initialize:\n  {}\n  {}\n  {}", Interface->m_sSymbol, sModule, Interface->m_sName).c_str());
			m_bFailed = true;
		}
	}

	m_bFailed = !H::Interfaces.Initialize() || m_bFailed; // initialize any null interfaces

	if (m_bFailed)
		Log::Error("interfaces", "Interface initialization failed ({} registered)", InterfaceRegistry().size());
	else
		Log::Info("interfaces", "Initialized {} interfaces", InterfaceRegistry().size());

	return !m_bFailed;
}
