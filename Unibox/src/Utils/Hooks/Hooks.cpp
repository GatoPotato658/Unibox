#include "Hooks.h"

#include "../../Core/Core.h"
#include "../../SDK/SDK.h"
#include "../../Hooks/Direct3DDevice9.h"
#include "../Log/Log.h"
#include <vector>

static std::vector<CHook*>& HookRegistry()
{
	static std::vector<CHook*> vHooks;
	return vHooks;
}

CHook::CHook(const std::string& sName, void* pInitFunc)
{
	m_sName = sName;
	m_pInitFunc = pInitFunc;
	HookRegistry().push_back(this);
}

CHook* CHooks::Get(const std::string& sName) const
{
	for (CHook* pHook : HookRegistry())
	{
		if (pHook && pHook->m_sName == sName)
			return pHook;
	}
	return nullptr;
}

bool CHooks::Initialize()
{
	SDK::CInitTimingScope tTotal("Hooks.Initialize total");

	if (m_bMinHookInitialized || m_bWndProcInstalled || m_bCleanupFailed)
		return false;

	m_bFailed = false;
	m_bInitialized = false;
	if (MH_Initialize() != MH_OK)
	{
		U::Core.AppendFailText("MinHook failed to initialize!");
		return false;
	}
	m_bMinHookInitialized = true;

#ifndef TEXTMODE
	{
		SDK::CInitTimingScope tWnd("Hooks.Initialize WndProc");
		const HWND hWindow = SDK::GetTeamFortressWindow();
		const LONG_PTR pPrevious = hWindow ? GetWindowLongPtr(hWindow, GWLP_WNDPROC) : 0;
		WndProc::Initialize();
		const LONG_PTR pCurrent = hWindow ? GetWindowLongPtr(hWindow, GWLP_WNDPROC) : 0;
		const LONG_PTR pOurProc = reinterpret_cast<LONG_PTR>(WndProc::Func);
		m_bWndProcInstalled = hWindow && pCurrent == pOurProc;
		m_bWndProcMayBeChained = hWindow && pCurrent != pPrevious && pCurrent != pOurProc;
		if (!WndProc::hwWindow || !WndProc::Original || !m_bWndProcInstalled)
			m_bFailed = true;
	}
#endif

	{
		SDK::CInitTimingScope tCreate("Hooks.Initialize create");
		for (CHook* pHook : HookRegistry())
		{
			if (!pHook)
				continue;

			const bool bOK = reinterpret_cast<bool(__cdecl*)()>(pHook->m_pInitFunc)();
			m_bFailed = m_bFailed || !bOK;
		}
	}

	{
		SDK::CInitTimingScope tEnable("Hooks.Initialize MH_EnableHook");
		if (!m_bFailed && MH_EnableHook(MH_ALL_HOOKS) != MH_OK)
			m_bFailed = true;
	}

	if (m_bFailed)
	{
		if (MH_DisableHook(MH_ALL_HOOKS) != MH_OK)
			m_bCleanupFailed = true;
		U::Core.AppendFailText("Hook initialization failed!");
		Log::Error("hooks", "Hook initialization failed ({} registered)", HookRegistry().size());
		return false;
	}

	m_bInitialized = true;
	Log::Info("hooks", "Initialized {} hooks", HookRegistry().size());
	return true;
}

bool CHooks::Unload()
{
	if (!m_bMinHookInitialized && !m_bWndProcInstalled && !m_bWndProcMayBeChained)
		return !m_bCleanupFailed;

	const bool bPreviouslyFailed = m_bCleanupFailed;
	m_bFailed = false;
	m_bInitialized = false;
	if (m_bMinHookInitialized && MH_DisableHook(MH_ALL_HOOKS) != MH_OK)
		m_bFailed = true;
#ifndef TEXTMODE
	if (m_bWndProcInstalled || m_bWndProcMayBeChained)
	{
		if (!WndProc::hwWindow || !WndProc::Original
			|| GetWindowLongPtr(WndProc::hwWindow, GWLP_WNDPROC) != reinterpret_cast<LONG_PTR>(WndProc::Func))
		{
			m_bFailed = true;
		}
		else
		{
			const auto hWindow = WndProc::hwWindow;
			WndProc::Unload();
			if (WndProc::hwWindow || WndProc::Original
				|| GetWindowLongPtr(hWindow, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(WndProc::Func))
				m_bFailed = true;
			else
			{
				m_bWndProcInstalled = false;
				m_bWndProcMayBeChained = false;
			}
		}
	}
#endif
	Sleep(50);
	HookActivity::Wait();
	if (m_bFailed)
	{
		m_bCleanupFailed = true;
		U::Core.AppendFailText("Hook cleanup failed; retaining module!");
		return false;
	}

	if (m_bMinHookInitialized)
	{
		if (MH_Uninitialize() == MH_OK)
			m_bMinHookInitialized = false;
		else
			m_bFailed = true;
	}

	if (bPreviouslyFailed || m_bFailed || m_bMinHookInitialized || m_bWndProcInstalled || m_bWndProcMayBeChained)
	{
		m_bCleanupFailed = true;
		U::Core.AppendFailText("MinHook failed to unload all hooks!");
		Log::Error("hooks", "Failed to unload hooks");
		return false;
	}

	Log::Info("hooks", "Unloaded {} hooks", HookRegistry().size());
	return true;
}
