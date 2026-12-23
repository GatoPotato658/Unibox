#ifndef TEXTMODE
#include "Direct3DDevice9.h"

#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"
#include "../Features/ImGui/Render.h"
#include "../Features/ImGui/Menu/Menu.h"
#include "../Features/ImGui/Overlay/CaptureOverlay.h"
#include "../Features/Visuals/ESP/ESP.h"
#include "../Features/Players/SteamProfileCache.h"
#include "../Features/Visuals/Chams/D3DMaterials.h"
#include "../Features/Visuals/Glow/Glow.h"
#include "../Features/Visuals/Zelensky/ZelenskyMode.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

MAKE_HOOK(Direct3DDevice9_Present, U::Memory.GetVirtual(I::DirectXDevice, 17), HRESULT,
	IDirect3DDevice9* pDevice, const RECT* pSource, const RECT* pDestination, HWND hDestWindowOverride, const RGNDATA* pDirtyRegion)
{
	DEBUG_RETURN(Direct3DDevice9_Present, pDevice, pSource, pDestination, hDestWindowOverride, pDirtyRegion);

	static thread_local unsigned uPresentDepth = 0;
	++uPresentDepth;
	Profiler::Scope tPresent("Hook.Present");
	if (!G::Unload)
	{
		if (!F::Render.IsConfigStage())
			{ PERF_SCOPE("Render.Materials"); F::D3DMaterials.Initialize(pDevice); F::ZelenskyMode.Initialize(pDevice); }
		F::Render.Render(pDevice);
		SDK::TickCleanScreenshot();
	}
	else
	{
		F::D3DMaterials.Unload();
		F::ZelenskyMode.OnDeviceLost();
		F::Glow.OnDeviceLost();
		F::CaptureOverlay.ReleaseDeviceObjects();
		F::SteamProfileCache.ReleaseTextures();
	}

	HRESULT hResult;
	{
		PERF_SCOPE("Engine.Present");
		hResult = CALL_ORIGINAL(pDevice, pSource, pDestination, hDestWindowOverride, pDirtyRegion);
	}
	tPresent.Close();
	if (!--uPresentDepth && !G::Unload)
		Profiler::EndFrame();
	return hResult;
}

MAKE_HOOK(Direct3DDevice9_Reset, U::Memory.GetVirtual(I::DirectXDevice, 16), HRESULT,
	LPDIRECT3DDEVICE9 pDevice, D3DPRESENT_PARAMETERS* pPresentationParameters)
{
	DEBUG_RETURN(Direct3DDevice9_Reset, pDevice, pPresentationParameters);
	PERF_SCOPE("Hook.DeviceReset");

	F::D3DMaterials.Unload();
	F::ZelenskyMode.OnDeviceLost();
	F::Glow.OnDeviceLost(true);
	F::CaptureOverlay.ReleaseDeviceObjects();
	InvalidateESPIconTextures();
	F::SteamProfileCache.ReleaseTextures();
	F::Render.OnDeviceLost();
	HRESULT Original;
	{
		PERF_ENGINE_SCOPE("Engine.DeviceReset");
		Original = CALL_ORIGINAL(pDevice, pPresentationParameters);
	}
	if (SUCCEEDED(Original))
	{
		F::Glow.OnDeviceReset();
		F::Render.OnDeviceReset();
	}
	return Original;
}

LONG __stdcall WndProc::Func(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	TRACK_HOOK;

	if (G::Unload)
		return CallWindowProc(Original, hWnd, uMsg, wParam, lParam);

	if (F::Menu.m_bIsOpen && F::Menu.m_bInputReady)
	{
		ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam);
		if ((ImGui::GetIO().WantTextInput || F::Menu.m_bInKeybind) && WM_KEYFIRST <= uMsg && uMsg <= WM_KEYLAST)
		{
			I::InputSystem->ResetInputState();
			return 1;
		}

		if (WM_MOUSEFIRST <= uMsg && uMsg <= WM_MOUSELAST)
			return 1;
	}

	return CallWindowProc(Original, hWnd, uMsg, wParam, lParam);
}

MAKE_HOOK(VGuiSurface_LockCursor, U::Memory.GetVirtual(I::MatSystemSurface, 62), void,
	void* rcx)
{
	DEBUG_RETURN(VGuiSurface_LockCursor, rcx);

	if (F::Menu.m_bIsOpen)
		return I::MatSystemSurface->UnlockCursor();

	CALL_ORIGINAL(rcx);
}

MAKE_HOOK(VGuiSurface_SetCursor, U::Memory.GetVirtual(I::MatSystemSurface, 51), void,
	void* rcx, HCursor cursor)
{
	DEBUG_RETURN(VGuiSurface_SetCursor, rcx, cursor);

	if (F::Menu.m_bIsOpen)
	{
		switch (F::Render.Cursor)
		{
		case 0: cursor = 2; break;
		case 1: cursor = 3; break;
		case 2: cursor = 12; break;
		case 3: cursor = 11; break;
		case 4: cursor = 10; break;
		case 5: cursor = 9; break;
		case 6: cursor = 8; break;
		case 7: cursor = 14; break;
		case 8: cursor = 13; break;
		}
	}

	CALL_ORIGINAL(rcx, cursor);
}

void WndProc::Initialize()
{
	hwWindow = SDK::GetTeamFortressWindow();
	Original = nullptr;
	if (!hwWindow)
		return;

	SetLastError(ERROR_SUCCESS);
	Original = reinterpret_cast<WNDPROC>(SetWindowLongPtr(hwWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Func)));
	if ((!Original && GetLastError() != ERROR_SUCCESS) || GetWindowLongPtr(hwWindow, GWLP_WNDPROC) != reinterpret_cast<LONG_PTR>(Func))
	{
		hwWindow = nullptr;
		Original = nullptr;
	}
}

void WndProc::Unload()
{
	if (!hwWindow || !Original || GetWindowLongPtr(hwWindow, GWLP_WNDPROC) != reinterpret_cast<LONG_PTR>(Func))
		return;

	if (SetWindowLongPtr(hwWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Original)))
	{
		hwWindow = nullptr;
		Original = nullptr;
	}
}
#endif
