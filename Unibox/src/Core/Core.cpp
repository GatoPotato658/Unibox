#include "Core.h"

#include "../Features/Players/SteamProfileCache.h"
#include "../Features/Misc/TelemetryBlocker/TelemetryBlocker.h"
#include "../Features/Misc/Radio/Radio.h"
#include "../Features/Misc/AutoTranslate/AutoTranslate.h"

#include "../SDK/SDK.h"
#include "../BytePatches/BytePatches.h"
#include "../Features/Configs/Configs.h"
#include "../Features/ImGui/Menu/Menu.h"
#include "../Features/EnginePrediction/EnginePrediction.h"
#include "../Features/BoneReconst/BoneReconst.h"
#include "../Features/World/World.h"
#ifdef _DEBUG
#include "../Features/Simulation/NeuralPrediction/NeuralPrediction.h"
#endif
#include "../Features/Visuals/Materials/Materials.h"
#ifndef TEXTMODE
#include "../Features/Visuals/SkinChanger/SkinChanger.h"
#endif
#include "../Features/Visuals/Visuals.h"
#include "../Features/Spectate/Spectate.h"
#include "../Features/NavBot/NavEngine.h"
#ifndef TEXTMODE
#include "../Features/ImGui/Overlay/CaptureOverlay.h"
#include "../Features/ImGui/Render.h"
#include "../Features/Visuals/Chams/D3DMaterials.h"
#include "../Features/Visuals/Glow/Glow.h"
#include "../Features/Visuals/Zelensky/ZelenskyMode.h"
#endif
#include "../SDK/Events/Events.h"
#include "../Utils/Hooks/Hooks.h"
#include "../Utils/Log/Log.h"
#ifdef TEXTMODE
#include "../Features/Misc/NamedPipe/NamedPipe.h"
#endif
#include "../Utils/Hash/FNV1A.h"

#include <Psapi.h>
#include <TlHelp32.h>

static inline std::string GetProcessName(DWORD dwProcessID)
{
	HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, dwProcessID);
	if (!hProcess)
		return "";

	char buffer[MAX_PATH] = {};
	const bool bGotName = GetModuleBaseName(hProcess, nullptr, buffer, sizeof(buffer) / sizeof(char)) != 0;
	CloseHandle(hProcess);
	return bGotName ? buffer : "";
}

static inline void CheckDXLevel()
{
	auto mat_dxlevel = H::ConVars.FindVar("mat_dxlevel");
	const int iDXLevel = mat_dxlevel ? mat_dxlevel->GetInt() : SDK::GetActiveDXLevel();
	if (iDXLevel < 90)
	{
		const char* sMessage = "You are running with graphics options that unibox does not support. It is recommended for -dxlevel to be at least 90.";
		F::Menu.ShowDeferredNotification("Graphics Warning", sMessage);
		SDK::Output("unibox", sMessage, WARNING_COLOR, OUTPUT_CONSOLE | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_WARNING);
	}
}

void CCore::FailLoad(const char* sMessage, bool bLate)
{
	m_bUnload = true;
	if (bLate)
		m_bFailedLate = true;
	else
		m_bFailed = true;
	if (sMessage)
		AppendFailText(sMessage);
}

void CCore::AppendFailText(const char* sMessage)
{
	if (m_ssFailStream.str().empty())
	{
		m_ssFailStream << "Built @ " __DATE__ ", " __TIME__ ", " __CONFIGURATION__ "\n";
		m_ssFailStream << std::format("Time @ {}, {}\n", SDK::GetDate(), SDK::GetTime());
		m_ssFailStream << "\n";
	}

	m_ssFailStream << std::format("{}\n", sMessage);
	SDK::Output(sMessage, nullptr, ERROR_COLOR, OUTPUT_DEBUG);
}

void CCore::LogFailText()
{
	try
	{
		std::ofstream file;
		file.open(F::Configs.m_sConfigPath + "fail_log.txt", std::ios_base::app);
		file << m_ssFailStream.str() + "\n\n\n";
		file.close();

		m_ssFailStream << "\n";
		m_ssFailStream << "Ctrl + C to copy. \n";
		m_ssFailStream << "Logged to unibox\\fail_log.txt. ";
	}
	catch (...) {}
#ifndef TEXTMODE
	SDK::Output("Failed to load", m_ssFailStream.str().c_str(), {}, OUTPUT_DEBUG, nullptr, MB_OK | MB_ICONERROR);
#endif
}

static bool ModulesLoaded(const char*& sPending)
{
#ifndef TEXTMODE
	if (!SDK::GetTeamFortressWindow())
	{
		sPending = "TF2 window";
		return false;
	}
#endif

	if (!GetModuleHandleA("client.dll"))
	{
		sPending = "client.dll";
		return false;
	}

	static constexpr const char* s_aRequiredModules[] = {
		"engine.dll", "server.dll", "tier0.dll", "vstdlib.dll", "vgui2.dll",
		"vguimatsurface.dll", "materialsystem.dll", "inputsystem.dll", "vphysics.dll", "steamclient64.dll"
	};
	for (const char* sModule : s_aRequiredModules)
	{
		if (!GetModuleHandleA(sModule))
		{
			sPending = sModule;
			return false;
		}
	}
	if (!GetModuleHandleA("shaderapidx9.dll") && !GetModuleHandleA("shaderapivk.dll"))
	{
		sPending = "shaderapidx9.dll / shaderapivk.dll";
		return false;
	}

	static bool bCheckedClientMode = false;
	static uintptr_t uClientMode = 0;
	if (!bCheckedClientMode)
	{
		bCheckedClientMode = true;
		uClientMode = U::Memory.FindSignature("client.dll", "48 8B 0D ? ? ? ? 48 8B 10 48 8B 19 48 8B C8 FF 92");
	}
	if (uClientMode && !*reinterpret_cast<void**>(U::Memory.RelToAbs(uClientMode)))
	{
		sPending = "ClientModeShared";
		return false;
	}

	static bool bCheckedRandomStream = false;
	static uintptr_t uRandomStream = 0;
	if (!bCheckedRandomStream)
	{
		bCheckedRandomStream = true;
		uRandomStream = U::Memory.FindSignature("client.dll", "48 8B 05 ? ? ? ? 48 8B F9 48 8B 30 48 8B 01 FF 90 40 09 00 00");
	}
	if (uRandomStream && !*reinterpret_cast<void**>(U::Memory.RelToAbs(uRandomStream)))
	{
		sPending = "UniformRandomStream";
		return false;
	}

	return true;
}

void CCore::Load()
{
	Log::Initialize(F::Configs.m_sConfigPath);
	SDK::Output("unibox", "Starting (built " __DATE__ ", " __TIME__ ", " __CONFIGURATION__ ")", INFO_COLOR, OUTPUT_DEBUG);
	SDK::CInitTimingScope tTotal("Core.Load total");

	if (FNV1A::Hash32(GetProcessName(GetCurrentProcessId()).c_str()) != FNV1A::Hash32Const("tf_win64.exe"))
	{
		FailLoad("Invalid process");
		return;
	}

#ifdef TEXTMODE
	F::NamedPipe.Initialize();
#endif

	{
		SDK::Output("init", "Waiting for TF2 modules and client initialization", INFO_COLOR, OUTPUT_DEBUG);
		SDK::CInitTimingScope tWait("Core.Load wait modules");
		float flTime = 0.f;
		const char* sPending = nullptr;
		while (!ModulesLoaded(sPending))
		{
			Sleep(500);
			flTime += 0.5f;
			if (flTime >= 60.f)
			{
				FailLoad(std::format("Failed to load (timed out waiting for {})", sPending ? sPending : "modules").c_str());
				return;
			}
			if (U::KeyHandler.Down(VK_F11, true))
			{
				FailLoad("Cancelled load");
				return;
			}
		}
	}

	bool bSignaturesInitialized = false;
	{
		SDK::CInitTimingScope tSigs("Core.Load signatures");
		bSignaturesInitialized = U::Signatures.Initialize();
		if (!bSignaturesInitialized)
			SDK::Output("init", "Signature initialization failed", ERROR_COLOR, OUTPUT_DEBUG);
	}
	bool bInterfacesInitialized = false;
	{
		SDK::CInitTimingScope tIfaces("Core.Load interfaces");
		bInterfacesInitialized = U::Interfaces.Initialize();
		if (!bInterfacesInitialized)
			SDK::Output("init", "Interface initialization failed", ERROR_COLOR, OUTPUT_DEBUG);
	}
	if (!bSignaturesInitialized || !bInterfacesInitialized)
	{
		FailLoad();
		return;
	}
	CheckDXLevel();

	SDK::Output("init", std::format("mat_dxlevel {}", SDK::GetActiveDXLevel()).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_DEBUG);

	bool bBytePatchesInitialized = false;
	bool bEventsInitialized = false;
	{
		SDK::CInitTimingScope tPatches("Core.Load bytepatches");
		bBytePatchesInitialized = U::BytePatches.Initialize();
	}
	{
		SDK::CInitTimingScope tEvents("Core.Load events");
		bEventsInitialized = H::Events.Initialize();
	}
	if (!bBytePatchesInitialized || !bEventsInitialized)
	{
		SDK::Output("init", !bBytePatchesInitialized && !bEventsInitialized ? "Byte patch and event initialization failed" : !bBytePatchesInitialized ? "Byte patch initialization failed" : "Event initialization failed", ERROR_COLOR, OUTPUT_DEBUG);
		FailLoad(nullptr, true);
		return;
	}

#ifndef TEXTMODE
	F::Materials.RequestLoad();
#endif
	H::ConVars.Modify(Vars::Misc::Exploits::UnlockCVars.Value);
#ifndef TEXTMODE
	{
		SDK::CInitTimingScope tFonts("Core.Load fonts");
		H::Fonts.Reload();
	}
#endif
	const auto sVisualConfig = F::Configs.m_sCurrentVisuals;
	{
		F::Configs.CreatePresets();
		SDK::CInitTimingScope tConfig("Core.Load config");
		const bool bConfigLoaded = F::Configs.LoadConfig(F::Configs.m_sCurrentConfig, false);
		Log::Info("config", "Loaded config '{}' ({})", F::Configs.m_sCurrentConfig, bConfigLoaded ? "ok" : "failed");
		if (!sVisualConfig.empty())
		{
			const bool bVisualLoaded = F::Configs.LoadVisual(sVisualConfig, false);
			Log::Info("config", "Loaded visual config '{}' ({})", sVisualConfig, bVisualLoaded ? "ok" : "failed");
		}
	}
#ifndef TEXTMODE
	F::Render.SetStartupStage(CRender::StartupStage::Features);
#endif
	F::TelemetryBlocker.Initialize();
#ifdef _DEBUG
	F::NeuralPred.Initialize();
#endif
	if (!F::Radio.Startup())
		SDK::Output("Radio", "Failed to initialize audio output", WARNING_COLOR, OUTPUT_CONSOLE | OUTPUT_DEBUG, ICON_MD_WARNING);
	{
		SDK::CInitTimingScope tHooks("Core.Load hooks");
		if (!U::Hooks.Initialize())
		{
			SDK::Output("init", "Hook initialization failed", ERROR_COLOR, OUTPUT_DEBUG);
			FailLoad(nullptr, true);
			return;
		}
	}
	I::EngineClient->ClientCmd_Unrestricted("exec catexec");
	if (I::EngineClient->IsInGame() && I::BSPData && I::BSPData->numbrushes > 0 && I::MDLCache && I::MDLCache->m_bConnected)
		F::World.Cache();
	SDK::Output("unibox", std::format("Loaded (dxlevel {})", SDK::GetActiveDXLevel()).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
#ifndef TEXTMODE
	F::Render.SetStartupStage(CRender::StartupStage::MenuAssets);
#endif
}

void CCore::Loop()
{
	while (true)
	{
#ifdef TEXTMODE
		if (m_bUnload)
			break;
#else
		const bool bShouldUnload = (U::KeyHandler.Down(VK_F11, true) && SDK::IsGameWindowInFocus()) || m_bUnload;
		if (bShouldUnload)
			break;
#endif
		Sleep(15);
	}
}

CCore::UnloadResult_t CCore::Unload()
{
	SDK::Output("unibox", "Unloading", INFO_COLOR, OUTPUT_DEBUG);
	G::Unload = true;
#ifdef TEXTMODE
	F::NamedPipe.Shutdown();
#endif
	if (m_bFailed)
	{
		SDK::Output("unibox", "Load failed; releasing module", ERROR_COLOR, OUTPUT_DEBUG);
		LogFailText();
		return UnloadResult_t::Unloaded;
	}

	H::Events.Unload();
	bool bUnloadFailed = false;

#ifndef TEXTMODE
	bool bMaterialsUnloaded = !U::Hooks.IsInitialized() || !F::Materials.m_bLoaded;
	if (!bMaterialsUnloaded)
	{
		F::Materials.RequestUnload();
		for (int i = 0; i < 200 && !F::Materials.IsUnloadComplete(); ++i)
			Sleep(10);
		bMaterialsUnloaded = F::Materials.IsUnloadComplete();
	}
#endif
	if (!U::Hooks.Unload())
	{
		SDK::Output("unibox", "Hook cleanup failed; retaining module", ERROR_COLOR, OUTPUT_DEBUG);
		LogFailText();
		return UnloadResult_t::Retain;
	}
	SDK::ShutdownSteamScreenshotHook();
	F::SteamProfileCache.Shutdown();
	HookActivity::Wait();
	BoneReconst::Shutdown();
	F::Radio.Shutdown();
	F::AutoTranslate.Shutdown();
#ifndef TEXTMODE
	if (!bMaterialsUnloaded)
		F::Materials.UnloadMaterials();
	F::D3DMaterials.Unload();
	F::ZelenskyMode.Unload();
	F::Glow.OnDeviceLost();
	F::SteamProfileCache.ReleaseTextures();
	F::Render.Unload();
	F::SkinChanger.Unload();
	if (!F::CaptureOverlay.Shutdown())
	{
		AppendFailText("CaptureOverlay::Shutdown() timed out");
		bUnloadFailed = true;
	}
#endif
	U::BytePatches.Unload();
	F::NavEngine.Shutdown();
#ifdef _DEBUG
	F::NeuralPred.Shutdown();
#endif
	F::TelemetryBlocker.Unload();

	if (F::Menu.m_bIsOpen)
		I::MatSystemSurface->SetCursorAlwaysVisible(false);
	if (auto pSwayInterp = H::ConVars.FindVar("cl_wpn_sway_interp"))
		pSwayInterp->SetValue(0.f);
	if (auto pSwayScale = H::ConVars.FindVar("cl_wpn_sway_scale"))
		pSwayScale->SetValue(0.f);
	F::Visuals.RestoreWorldModulation();
	H::Entities.RemovePrecipitation();
	if (auto pLocal = H::Entities.GetLocal())
	{
		if (F::Spectate.HasTarget())
		{
			F::Spectate.NetUpdateStart(pLocal);
			I::EngineClient->SetViewAngles(F::Spectate.m_vOldView);
		}
		if (I::Input->CAM_IsThirdPerson())
		{
			I::Input->CAM_ToFirstPerson();
			pLocal->ThirdPersonSwitch();
		}
	}

	F::EnginePrediction.Unload();
	H::ConVars.Restore();
	if (m_bFailedLate || bUnloadFailed)
	{
		SDK::Output("unibox", bUnloadFailed ? "Unload failed; retaining module" : "Load failed; releasing module", ERROR_COLOR, OUTPUT_DEBUG);
		LogFailText();
		return bUnloadFailed ? UnloadResult_t::Retain : UnloadResult_t::Unloaded;
	}

	SDK::Output("unibox", "Unloaded", INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_DEBUG);
	return UnloadResult_t::Unloaded;
}
