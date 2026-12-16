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

	if (m_bHooksCreated || m_bWndProcInstalled || m_bCleanupFailed)
		return false;

	m_bFailed = false;
	m_bInitialized = false;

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
		{
			U::Core.AppendFailText("Window procedure initialization failed.");
			m_bFailed = true;
		}
	}
#endif

	{
		SDK::CInitTimingScope tCreate("Hooks.Initialize create");
		for (CHook* pHook : HookRegistry())
		{
			if (!pHook)
				continue;

			const bool bOK = reinterpret_cast<bool(__cdecl*)()>(pHook->m_pInitFunc)();
			if (!bOK)
			{
				const auto error = pHook->m_Hook.last_error();
				const char* reason = error == estra::error::ok ? "initializer returned false" : estra::error_text(error);
				U::Core.AppendFailText(std::format("Create {}: {}", pHook->m_sName, reason).c_str());
				m_bFailed = true;
			}
		}
		m_bHooksCreated = true;
	}

	if (!m_bFailed)
	{
		SDK::CInitTimingScope tEnable("Hooks.Initialize enable");
		estra::inline_hook::enable_all();
		for (CHook* pHook : HookRegistry())
		{
			if (pHook && pHook->m_Hook.valid() && !pHook->m_Hook.enabled())
			{
				if (!m_bFailed)
					U::Core.AppendFailText(std::format("First enable failure {}: {}", pHook->m_sName,
						estra::error_text(pHook->m_Hook.last_error())).c_str());
				m_bFailed = true;
			}
		}
	}

	if (m_bFailed)
	{
		for (CHook* pHook : HookRegistry())
		{
			if (pHook && pHook->m_Hook.enabled() && !pHook->Disable())
				m_bCleanupFailed = true;
		}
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
	if (!m_bHooksCreated && !m_bWndProcInstalled && !m_bWndProcMayBeChained)
		return !m_bCleanupFailed;

	const bool bPreviouslyFailed = m_bCleanupFailed;
	m_bFailed = false;
	m_bInitialized = false;
	if (m_bHooksCreated)
	{
		estra::inline_hook::disable_all();
		for (CHook* pHook : HookRegistry())
		{
			if (pHook && pHook->m_Hook.enabled())
				m_bFailed = true;
		}
		m_bHooksCreated = false;
	}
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

	if (bPreviouslyFailed || m_bFailed || m_bHooksCreated || m_bWndProcInstalled || m_bWndProcMayBeChained)
	{
		m_bCleanupFailed = true;
		U::Core.AppendFailText("Failed to unload all hooks!");
		Log::Error("hooks", "Failed to unload hooks");
		return false;
	}

	Log::Info("hooks", "Unloaded {} hooks", HookRegistry().size());
	return true;
}
