#include "ExceptionHandler.h"
#include "../Log/Log.h"

#include "../../Features/Configs/Configs.h"

#include <ImageHlp.h>
#include <Psapi.h>
#include <minidumpapiset.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <sstream>
#include <fstream>
#include <format>
#pragma comment(lib, "imagehlp.lib")

#define STATUS_RUNTIME_ERROR             ((DWORD   )0xE06D7363L)
#define DBG_THREAD_NAMING                ((DWORD   )0x406D1388L)

struct Frame_t
{
	std::string m_sModule = "";
	uintptr_t m_uBase = 0;
	uintptr_t m_uAddress = 0;
	std::string m_sFile = "";
	unsigned int m_uLine = 0;
	std::string m_sName = "";
};

using MiniDumpWriteDump_t = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

static PVOID s_pHandle = nullptr;
static MiniDumpWriteDump_t s_WriteDump = nullptr;
static LPVOID s_lpParam;
static uintptr_t s_uOwnBase = 0;
static uintptr_t s_uOwnSize = 0;
static int s_iExceptions = 0;
static std::atomic<bool> s_bReportActive{ false };
static thread_local bool s_bHandlingException = false;

static void InitializeOwnModule(uintptr_t uBase)
{
	s_uOwnBase = uBase;
	s_uOwnSize = 0;

	if (!uBase)
		return;

	const auto pDosHeader = reinterpret_cast<PIMAGE_DOS_HEADER>(uBase);
	if (pDosHeader->e_magic != IMAGE_DOS_SIGNATURE || pDosHeader->e_lfanew <= 0)
		return;

	const auto pNtHeaders = reinterpret_cast<PIMAGE_NT_HEADERS>(uBase + pDosHeader->e_lfanew);
	if (pNtHeaders->Signature == IMAGE_NT_SIGNATURE)
		s_uOwnSize = pNtHeaders->OptionalHeader.SizeOfImage;
}

static bool IsOwnModuleAddress(uintptr_t uAddress)
{
	return s_uOwnBase && s_uOwnSize && uAddress >= s_uOwnBase && uAddress < s_uOwnBase + s_uOwnSize;
}

static std::string CrashDirectory()
{
	if (!F::Configs.m_sConfigPath.empty())
	{
		if (F::Configs.m_sConfigPath.back() == '\\' || F::Configs.m_sConfigPath.back() == '/')
			return F::Configs.m_sConfigPath;
		return F::Configs.m_sConfigPath + "\\";
	}

	char aTempPath[MAX_PATH] = {};
	const DWORD uLength = GetTempPathA(MAX_PATH, aTempPath);
	if (uLength && uLength < MAX_PATH)
		return aTempPath;
	return {};
}

static void InitializeDbgHelp()
{
	if (s_WriteDump)
		return;

	const HMODULE hDbgHelp = LoadLibraryExA("dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (hDbgHelp)
		s_WriteDump = reinterpret_cast<MiniDumpWriteDump_t>(GetProcAddress(hDbgHelp, "MiniDumpWriteDump"));
}

static std::string WriteMiniDump(PEXCEPTION_POINTERS ExceptionInfo)
{
	if (!s_WriteDump)
		return {};

	const std::string sDirectory = CrashDirectory();
	if (sDirectory.empty())
		return {};

	const std::string sPath = std::format("{}unibox_crash_{}_{}.dmp", sDirectory, GetCurrentProcessId(), GetTickCount64());
	const HANDLE hFile = CreateFileA(sPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hFile == INVALID_HANDLE_VALUE)
		return {};

	MINIDUMP_EXCEPTION_INFORMATION tException = {};
	tException.ThreadId = GetCurrentThreadId();
	tException.ExceptionPointers = ExceptionInfo;
	tException.ClientPointers = FALSE;

	const BOOL bWritten = s_WriteDump(GetCurrentProcess(), GetCurrentProcessId(), hFile,
		static_cast<MINIDUMP_TYPE>(MiniDumpWithDataSegs | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules),
		&tException, nullptr, nullptr);
	CloseHandle(hFile);
	return bWritten ? sPath : std::string{};
}

static bool WriteTextFile(const std::string& sPath, const std::string& sText)
{
	std::ofstream file(sPath, std::ios_base::app);
	if (!file.is_open())
		return false;
	file << sText;
	return file.good();
}

#ifndef TEXTMODE
static constexpr int kCrashEditId = 101;
static constexpr int kCrashCopyId = 102;
static constexpr int kCrashCloseId = 103;
static constexpr int kCrashStatusId = 104;

struct CrashWindowState_t
{
	const std::string* m_pText = nullptr;
	HWND m_hEdit = nullptr;
	HWND m_hStatus = nullptr;
	HWND m_hCopy = nullptr;
	HWND m_hClose = nullptr;
	HFONT m_hMonoFont = nullptr;
	HFONT m_hUiFont = nullptr;
};

static std::string NormalizeLineEndings(const std::string& sInput)
{
	std::string sOut;
	sOut.reserve(sInput.size() + sInput.size() / 16);
	for (size_t i = 0; i < sInput.size(); ++i)
	{
		if (sInput[i] == '\n' && (i == 0 || sInput[i - 1] != '\r'))
			sOut.push_back('\r');
		sOut.push_back(sInput[i]);
	}
	return sOut;
}

static bool CopyTextToClipboard(HWND hWnd, const std::string& sText)
{
	if (!OpenClipboard(hWnd))
		return false;

	bool bCopied = false;
	if (EmptyClipboard())
	{
		if (HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, sText.size() + 1))
		{
			if (void* pDst = GlobalLock(hMem))
			{
				std::memcpy(pDst, sText.c_str(), sText.size() + 1);
				GlobalUnlock(hMem);
				if (SetClipboardData(CF_TEXT, hMem))
					bCopied = true;
				else
					GlobalFree(hMem);
			}
			else
				GlobalFree(hMem);
		}
	}

	CloseClipboard();
	return bCopied;
}

static void LayoutCrashWindow(HWND hWnd, CrashWindowState_t* pState)
{
	if (!pState)
		return;

	RECT rc = {};
	GetClientRect(hWnd, &rc);
	const int iWidth = rc.right - rc.left;
	const int iHeight = rc.bottom - rc.top;

	constexpr int kPad = 12;
	constexpr int kBarHeight = 34;
	constexpr int kBtnHeight = 30;
	constexpr int kCopyWidth = 155;
	constexpr int kCloseWidth = 100;

	const int iEditWidth = (std::max)(120, iWidth - kPad * 2);
	const int iEditHeight = (std::max)(120, iHeight - kPad * 3 - kBarHeight);
	const int iBarY = kPad * 2 + iEditHeight + (kBarHeight - kBtnHeight) / 2;
	const int iCloseX = (std::max)(kPad, iWidth - kPad - kCloseWidth);
	const int iCopyX = (std::max)(kPad, iCloseX - 8 - kCopyWidth);
	const int iStatusWidth = (std::max)(0, iCopyX - kPad - 8);

	if (pState->m_hEdit)
		MoveWindow(pState->m_hEdit, kPad, kPad, iEditWidth, iEditHeight, TRUE);
	if (pState->m_hStatus)
		MoveWindow(pState->m_hStatus, kPad, iBarY + 6, iStatusWidth, 20, TRUE);
	if (pState->m_hCopy)
		MoveWindow(pState->m_hCopy, iCopyX, iBarY, kCopyWidth, kBtnHeight, TRUE);
	if (pState->m_hClose)
		MoveWindow(pState->m_hClose, iCloseX, iBarY, kCloseWidth, kBtnHeight, TRUE);
}

static LRESULT CALLBACK CrashWindowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	auto* pState = reinterpret_cast<CrashWindowState_t*>(GetWindowLongPtrA(hWnd, GWLP_USERDATA));
	switch (uMsg)
	{
	case WM_NCCREATE:
	{
		const auto* pCreate = reinterpret_cast<const CREATESTRUCTA*>(lParam);
		SetWindowLongPtrA(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pCreate->lpCreateParams));
		return TRUE;
	}
	case WM_CREATE:
	{
		if (!pState)
			return -1;

		const HINSTANCE hInstance = GetModuleHandleA(nullptr);
		pState->m_hMonoFont = CreateFontA(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
			DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
			FIXED_PITCH | FF_MODERN, "Consolas");
		pState->m_hUiFont = CreateFontA(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
			DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
			DEFAULT_PITCH | FF_SWISS, "Segoe UI");

		HFONT hMono = pState->m_hMonoFont ? pState->m_hMonoFont : static_cast<HFONT>(GetStockObject(ANSI_FIXED_FONT));
		HFONT hUi = pState->m_hUiFont ? pState->m_hUiFont : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

		pState->m_hEdit = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
			WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
			0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kCrashEditId)), hInstance, nullptr);
		pState->m_hStatus = CreateWindowExA(0, "STATIC", "Press Ctrl+C to copy full crash log.",
			WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
			0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kCrashStatusId)), hInstance, nullptr);
		pState->m_hCopy = CreateWindowExA(0, "BUTTON", "Copy Log (Ctrl+C)",
			WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kCrashCopyId)), hInstance, nullptr);
		pState->m_hClose = CreateWindowExA(0, "BUTTON", "Close",
			WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kCrashCloseId)), hInstance, nullptr);

		if (pState->m_hEdit)
		{
			SendMessageA(pState->m_hEdit, EM_SETLIMITTEXT, 0, 0);
			SendMessageA(pState->m_hEdit, WM_SETFONT, reinterpret_cast<WPARAM>(hMono), FALSE);
			if (pState->m_pText)
				SetWindowTextA(pState->m_hEdit, pState->m_pText->c_str());
		}
		if (pState->m_hStatus)
			SendMessageA(pState->m_hStatus, WM_SETFONT, reinterpret_cast<WPARAM>(hUi), FALSE);
		if (pState->m_hCopy)
			SendMessageA(pState->m_hCopy, WM_SETFONT, reinterpret_cast<WPARAM>(hUi), FALSE);
		if (pState->m_hClose)
			SendMessageA(pState->m_hClose, WM_SETFONT, reinterpret_cast<WPARAM>(hUi), FALSE);

		LayoutCrashWindow(hWnd, pState);
		return 0;
	}
	case WM_SIZE:
		LayoutCrashWindow(hWnd, pState);
		return 0;
	case WM_GETMINMAXINFO:
	{
		auto* pMinMax = reinterpret_cast<MINMAXINFO*>(lParam);
		pMinMax->ptMinTrackSize.x = 560;
		pMinMax->ptMinTrackSize.y = 360;
		return 0;
	}
	case WM_CTLCOLORSTATIC:
	{
		if (pState && reinterpret_cast<HWND>(lParam) == pState->m_hEdit)
		{
			auto hDc = reinterpret_cast<HDC>(wParam);
			SetTextColor(hDc, GetSysColor(COLOR_WINDOWTEXT));
			SetBkColor(hDc, GetSysColor(COLOR_WINDOW));
			return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
		}
		break;
	}
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case kCrashCopyId:
			if (pState && pState->m_pText)
			{
				const bool bCopied = CopyTextToClipboard(hWnd, *pState->m_pText);
				if (pState->m_hStatus)
					SetWindowTextA(pState->m_hStatus, bCopied ? "Copied full crash log to clipboard." : "Failed to copy crash log to clipboard.");
			}
			return 0;
		case kCrashCloseId:
			DestroyWindow(hWnd);
			return 0;
		}
		break;
	case WM_CLOSE:
		DestroyWindow(hWnd);
		return 0;
	case WM_DESTROY:
		if (pState)
		{
			if (pState->m_hMonoFont)
			{
				DeleteObject(pState->m_hMonoFont);
				pState->m_hMonoFont = nullptr;
			}
			if (pState->m_hUiFont)
			{
				DeleteObject(pState->m_hUiFont);
				pState->m_hUiFont = nullptr;
			}
		}
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcA(hWnd, uMsg, wParam, lParam);
}

static void ShowCrashWindowImpl(const std::string& sLog)
{
	ClipCursor(nullptr);

	const HINSTANCE hInstance = GetModuleHandleA(nullptr);
	constexpr const char* sClassName = "UniboxCrashLogWindow";

	WNDCLASSEXA tClass = {};
	tClass.cbSize = sizeof(tClass);
	tClass.style = CS_HREDRAW | CS_VREDRAW;
	tClass.lpfnWndProc = CrashWindowProc;
	tClass.hInstance = hInstance;
	tClass.hIcon = LoadIconA(nullptr, IDI_ERROR);
	tClass.hCursor = LoadCursorA(nullptr, IDC_ARROW);
	tClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
	tClass.lpszClassName = sClassName;

	const bool bRegistered = RegisterClassExA(&tClass) != 0;

	RECT rcWork = {};
	if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &rcWork, 0))
	{
		rcWork.right = GetSystemMetrics(SM_CXSCREEN);
		rcWork.bottom = GetSystemMetrics(SM_CYSCREEN);
	}
	const int iWorkW = (std::max)(640L, rcWork.right - rcWork.left);
	const int iWorkH = (std::max)(480L, rcWork.bottom - rcWork.top);
	const int iWinW = (std::min)(960, (iWorkW * 9) / 10);
	const int iWinH = (std::min)(720, (iWorkH * 9) / 10);
	const int iWinX = rcWork.left + (iWorkW - iWinW) / 2;
	const int iWinY = rcWork.top + (iWorkH - iWinH) / 2;

	CrashWindowState_t tState = {};
	tState.m_pText = &sLog;

	HWND hWnd = CreateWindowExA(WS_EX_TOPMOST | WS_EX_APPWINDOW, sClassName, "Unibox - Unhandled Exception",
		WS_OVERLAPPEDWINDOW | WS_VISIBLE, iWinX, iWinY, iWinW, iWinH,
		nullptr, nullptr, hInstance, &tState);
	if (!hWnd)
	{
		if (bRegistered)
			UnregisterClassA(sClassName, hInstance);
		MessageBoxA(nullptr, sLog.c_str(), "Unhandled exception", MB_OK | MB_ICONERROR | MB_TOPMOST);
		return;
	}

	ShowWindow(hWnd, SW_SHOWNORMAL);
	UpdateWindow(hWnd);
	SetForegroundWindow(hWnd);
	BringWindowToTop(hWnd);
	if (tState.m_hEdit)
		SetFocus(tState.m_hEdit);

	MSG tMsg = {};
	while (GetMessageA(&tMsg, nullptr, 0, 0) > 0)
	{
		if (tMsg.message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000))
		{
			if (tMsg.wParam == 'C')
			{
				DWORD dwStart = 0;
				DWORD dwEnd = 0;
				if (tState.m_hEdit)
					SendMessageA(tState.m_hEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&dwStart), reinterpret_cast<LPARAM>(&dwEnd));

				if (dwStart != dwEnd && tState.m_hEdit)
				{
					SendMessageA(tState.m_hEdit, WM_COPY, 0, 0);
					if (tState.m_hStatus)
						SetWindowTextA(tState.m_hStatus, "Copied selection to clipboard.");
				}
				else
				{
					const bool bCopied = CopyTextToClipboard(hWnd, sLog);
					if (tState.m_hStatus)
						SetWindowTextA(tState.m_hStatus, bCopied ? "Copied full crash log to clipboard." : "Failed to copy crash log to clipboard.");
				}
				continue;
			}
			if (tMsg.wParam == 'A' && tState.m_hEdit)
			{
				SendMessageA(tState.m_hEdit, EM_SETSEL, 0, -1);
				continue;
			}
		}

		TranslateMessage(&tMsg);
		DispatchMessageA(&tMsg);
	}

	if (bRegistered)
		UnregisterClassA(sClassName, hInstance);
}

static DWORD WINAPI CrashWindowThreadProc(LPVOID lpParam)
{
	if (const auto* pLog = static_cast<const std::string*>(lpParam))
		ShowCrashWindowImpl(*pLog);
	return 0;
}

static void ShowCrashWindow(const std::string& sLog)
{
	const std::string sNormalized = NormalizeLineEndings(sLog);
	if (HANDLE hThread = CreateThread(nullptr, 0, CrashWindowThreadProc, const_cast<std::string*>(&sNormalized), 0, nullptr))
	{
		WaitForSingleObject(hThread, INFINITE);
		CloseHandle(hThread);
		return;
	}
	ShowCrashWindowImpl(sNormalized);
}
#endif

static inline std::deque<Frame_t> StackTrace(PCONTEXT pContext)
{
	std::deque<Frame_t> vTrace = {};

	HANDLE hProcess = GetCurrentProcess();
	HANDLE hThread = GetCurrentThread();

	if (!SymInitialize(hProcess, nullptr, TRUE))
		return vTrace;

	SymSetOptions(SYMOPT_LOAD_LINES);

	STACKFRAME64 tStackFrame = {};
	tStackFrame.AddrPC.Offset = pContext->Rip;
	tStackFrame.AddrFrame.Offset = pContext->Rbp;
	tStackFrame.AddrStack.Offset = pContext->Rsp;
	tStackFrame.AddrPC.Mode = AddrModeFlat;
	tStackFrame.AddrFrame.Mode = AddrModeFlat;
	tStackFrame.AddrStack.Mode = AddrModeFlat;

	CONTEXT tContext = *pContext;

	constexpr size_t uMaxFrames = 48;
	constexpr DWORD uWalkTimeoutMs = 2000;
	const DWORD uWalkStart = GetTickCount();
	while (vTrace.size() < uMaxFrames && GetTickCount() - uWalkStart < uWalkTimeoutMs
		&& StackWalk64(IMAGE_FILE_MACHINE_AMD64, hProcess, hThread, &tStackFrame, &tContext, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr))
	{
		const uintptr_t uAddress = static_cast<uintptr_t>(tStackFrame.AddrPC.Offset);
		if (!uAddress)
			break;

		bool bDuplicate = false;
		for (const Frame_t& tExisting : vTrace)
		{
			if (tExisting.m_uAddress == uAddress)
			{
				bDuplicate = true;
				break;
			}
		}
		if (bDuplicate)
			break;

		vTrace.push_back({ .m_uAddress = uAddress });
		Frame_t& tFrame = vTrace.back();

		if (IsOwnModuleAddress(tStackFrame.AddrPC.Offset))
		{
			tFrame.m_uBase = s_uOwnBase;
			tFrame.m_sModule = "unibox";
		}
		else if (auto hBase = HINSTANCE(SymGetModuleBase64(hProcess, tStackFrame.AddrPC.Offset)))
		{
			tFrame.m_uBase = uintptr_t(hBase);

			char buffer[MAX_PATH];
			if (GetModuleBaseName(hProcess, hBase, buffer, sizeof(buffer) / sizeof(char)))
				tFrame.m_sModule = buffer;
			else
				tFrame.m_sModule = std::format("{:#x}", tFrame.m_uBase);
		}

		{
			DWORD dwOffset = 0;
			IMAGEHLP_LINE64 line = {};
			line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
			if (SymGetLineFromAddr64(hProcess, tStackFrame.AddrPC.Offset, &dwOffset, &line) && line.FileName)
			{
				tFrame.m_sFile = line.FileName;
				tFrame.m_uLine = line.LineNumber;
				auto iFind = tFrame.m_sFile.rfind("\\");
				if (iFind != std::string::npos)
					tFrame.m_sFile.replace(0, iFind + 1, "");
			}
		}

		{
			DWORD64 dwOffset = 0;
			char buf[sizeof(IMAGEHLP_SYMBOL64) + 255];
			auto symbol = PIMAGEHLP_SYMBOL64(buf);
			symbol->SizeOfStruct = sizeof(IMAGEHLP_SYMBOL64);
			symbol->MaxNameLength = 255;
			if (SymGetSymFromAddr64(hProcess, tStackFrame.AddrPC.Offset, &dwOffset, symbol))
				tFrame.m_sName = symbol->Name;
		}
	}

	SymCleanup(hProcess);

	return vTrace;
}

static std::string FormatAddress(uintptr_t uAddress)
{
	if (IsOwnModuleAddress(uAddress))
		return std::format("unibox+{:#x}", uAddress - s_uOwnBase);
	return U::Memory.GetModuleOffset(uAddress);
}

static const char* AccessOperationName(ULONG_PTR uOperation)
{
	switch (uOperation)
	{
	case 0: return "read";
	case 1: return "write";
	case 8: return "execute";
	default: return "unknown";
	}
}

static void WriteCrashLog(PEXCEPTION_POINTERS ExceptionInfo, const char* sError, bool bSafeToWalk)
{
	EXCEPTION_RECORD* pRecord = ExceptionInfo->ExceptionRecord;
	PCONTEXT pContext = ExceptionInfo->ContextRecord;
	if (!pRecord)
		return;

	const std::string sDirectory = CrashDirectory();
	const std::string sDumpPath = bSafeToWalk ? WriteMiniDump(ExceptionInfo) : std::string{};

	std::stringstream ssErrorStream;
	ssErrorStream << std::format("Error: {} (0x{:X}) ({})\n", sError, pRecord->ExceptionCode, ++s_iExceptions);
	ssErrorStream << "Built @ " __DATE__ ", " __TIME__ ", " __CONFIGURATION__ "\n";
	ssErrorStream << std::format("Time @ {}, {}\n", SDK::GetDate(), SDK::GetTime());
	ssErrorStream << std::format("Process: {} Thread: {}\n", GetCurrentProcessId(), GetCurrentThreadId());

	ssErrorStream << "\n";
	if (s_lpParam)
		ssErrorStream << std::format("This: {}\n", FormatAddress(reinterpret_cast<uintptr_t>(s_lpParam)));

	ssErrorStream << std::format("Exception address: {} ({:#x})\n", FormatAddress(reinterpret_cast<uintptr_t>(pRecord->ExceptionAddress)), reinterpret_cast<uintptr_t>(pRecord->ExceptionAddress));
	ssErrorStream << std::format("Exception flags: 0x{:X}\n", pRecord->ExceptionFlags);
	ssErrorStream << std::format("Parameters: {}\n", pRecord->NumberParameters);

	const bool bAccess = pRecord->NumberParameters >= 2 && (pRecord->ExceptionCode == STATUS_ACCESS_VIOLATION || pRecord->ExceptionCode == STATUS_IN_PAGE_ERROR);
	for (DWORD i = 0; i < pRecord->NumberParameters && i < EXCEPTION_MAXIMUM_PARAMETERS; i++)
	{
		ssErrorStream << std::format("  [{}] {:#x}", i, pRecord->ExceptionInformation[i]);
		if (bAccess && i == 0)
			ssErrorStream << std::format(" ({})", AccessOperationName(pRecord->ExceptionInformation[0]));
		ssErrorStream << "\n";
	}

	if (bAccess)
	{
		const uintptr_t uAccessAddress = static_cast<uintptr_t>(pRecord->ExceptionInformation[1]);
		ssErrorStream << std::format("Access: {} at {} ({:#x})\n", AccessOperationName(pRecord->ExceptionInformation[0]), FormatAddress(uAccessAddress), uAccessAddress);
	}

	ssErrorStream << "\n";
	if (pContext)
	{
		ssErrorStream << std::format("RIP: {:#x}\n", pContext->Rip);
		ssErrorStream << std::format("RAX: {:#x}\n", pContext->Rax);
		ssErrorStream << std::format("RCX: {:#x}\n", pContext->Rcx);
		ssErrorStream << std::format("RDX: {:#x}\n", pContext->Rdx);
		ssErrorStream << std::format("RBX: {:#x}\n", pContext->Rbx);
		ssErrorStream << std::format("RSP: {:#x}\n", pContext->Rsp);
		ssErrorStream << std::format("RBP: {:#x}\n", pContext->Rbp);
		ssErrorStream << std::format("RSI: {:#x}\n", pContext->Rsi);
		ssErrorStream << std::format("RDI: {:#x}\n", pContext->Rdi);
		ssErrorStream << std::format("R8:  {:#x}\n", pContext->R8);
		ssErrorStream << std::format("R9:  {:#x}\n", pContext->R9);
		ssErrorStream << std::format("R10: {:#x}\n", pContext->R10);
		ssErrorStream << std::format("R11: {:#x}\n", pContext->R11);
		ssErrorStream << std::format("R12: {:#x}\n", pContext->R12);
		ssErrorStream << std::format("R13: {:#x}\n", pContext->R13);
		ssErrorStream << std::format("R14: {:#x}\n", pContext->R14);
		ssErrorStream << std::format("R15: {:#x}\n", pContext->R15);
		ssErrorStream << std::format("EFLAGS: 0x{:X}\n", pContext->EFlags);

		BYTE aInstruction[16] = {};
		SIZE_T uInstructionBytes = 0;
		if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(pContext->Rip), aInstruction, sizeof(aInstruction), &uInstructionBytes) && uInstructionBytes)
		{
			ssErrorStream << "Instruction bytes:";
			for (SIZE_T i = 0; i < uInstructionBytes; i++)
				ssErrorStream << std::format(" {:02X}", static_cast<unsigned>(aInstruction[i]));
			ssErrorStream << "\n";
		}
	}
	else
		ssErrorStream << "Context unavailable\n";

	ssErrorStream << "\n";
	if (bSafeToWalk && pContext)
	{
		if (auto vTrace = StackTrace(pContext);
			!vTrace.empty())
		{
			for (size_t i = 0; i < vTrace.size(); i++)
			{
				Frame_t& tFrame = vTrace[i];

				ssErrorStream << std::format("{}: ", i + 1);
				if (tFrame.m_uBase)
					ssErrorStream << std::format("{}+{:#x}", tFrame.m_sModule, tFrame.m_uAddress - tFrame.m_uBase);
				else
					ssErrorStream << std::format("{:#x}", tFrame.m_uAddress);
				if (!tFrame.m_sFile.empty())
					ssErrorStream << std::format(" ({} L{})", tFrame.m_sFile, tFrame.m_uLine);
				if (!tFrame.m_sName.empty())
					ssErrorStream << std::format(" ({})", tFrame.m_sName);
				ssErrorStream << "\n";
			}
		}
		else
		{
			ssErrorStream << FormatAddress(reinterpret_cast<uintptr_t>(pRecord->ExceptionAddress));
			ssErrorStream << "\n";
		}
	}

	ssErrorStream << "\n";
	if (!sDumpPath.empty())
		ssErrorStream << std::format("Crash dump: {}\n", sDumpPath);
	else
		ssErrorStream << (bSafeToWalk ? "Crash dump: write failed or unavailable\n" : "Crash dump: skipped on stack overflow\n");

	std::string sLogPath;
	if (!sDirectory.empty())
		sLogPath = sDirectory + "crash_log.txt";
	if (!sLogPath.empty())
		ssErrorStream << std::format("Crash log: {}\n", sLogPath);

	ssErrorStream << "\nCtrl + C to copy.\n";
	const std::string sReport = ssErrorStream.str() + "\n\n";
	const bool bLogWritten = !sLogPath.empty() && WriteTextFile(sLogPath, sReport);
	Log::Error("crash", "{} at {} (dump={}, crash_log={})",
		sError ? sError : "Unhandled exception",
		FormatAddress(reinterpret_cast<uintptr_t>(pRecord->ExceptionAddress)),
		sDumpPath.empty() ? "none" : sDumpPath,
		bLogWritten ? sLogPath : "none");
	Log::Flush();

	std::string sOutput = sReport;
	if (!sLogPath.empty())
		sOutput += std::format("Log write: {} ({})\n", sLogPath, bLogWritten ? "written" : "write failed");
	OutputDebugStringA(sOutput.c_str());

#ifndef TEXTMODE
	ShowCrashWindow(sOutput);
#endif
}

static LONG APIENTRY ExceptionFilter(PEXCEPTION_POINTERS ExceptionInfo)
{
	if (!ExceptionInfo || !ExceptionInfo->ExceptionRecord)
		return EXCEPTION_CONTINUE_SEARCH;

	const char* sError = nullptr;
	switch (ExceptionInfo->ExceptionRecord->ExceptionCode)
	{
	case STATUS_ACCESS_VIOLATION: sError = "ACCESS VIOLATION"; break;
	case STATUS_IN_PAGE_ERROR: sError = "IN PAGE ERROR"; break;
	case STATUS_STACK_OVERFLOW: sError = "STACK OVERFLOW"; break;
	case STATUS_HEAP_CORRUPTION: sError = "HEAP CORRUPTION"; break;
	case STATUS_ILLEGAL_INSTRUCTION: sError = "ILLEGAL INSTRUCTION"; break;
	case STATUS_PRIVILEGED_INSTRUCTION: sError = "PRIVILEGED INSTRUCTION"; break;
	case STATUS_INTEGER_DIVIDE_BY_ZERO: sError = "INTEGER DIVIDE BY ZERO"; break;
	case STATUS_ARRAY_BOUNDS_EXCEEDED: sError = "ARRAY BOUNDS EXCEEDED"; break;
	case STATUS_DATATYPE_MISALIGNMENT: sError = "DATATYPE MISALIGNMENT"; break;
	case STATUS_STACK_BUFFER_OVERRUN: sError = "STACK BUFFER OVERRUN"; break;
	default: return EXCEPTION_CONTINUE_SEARCH;
	}

	if (!Vars::Debug::CrashLogging.Value || s_bHandlingException)
		return EXCEPTION_CONTINUE_SEARCH;

	bool bExpected = false;
	if (!s_bReportActive.compare_exchange_strong(bExpected, true))
		return EXCEPTION_CONTINUE_SEARCH;

	s_bHandlingException = true;
	__try
	{
		WriteCrashLog(ExceptionInfo, sError, ExceptionInfo->ExceptionRecord->ExceptionCode != STATUS_STACK_OVERFLOW);
	}
	__except (EXCEPTION_EXECUTE_HANDLER) {}
	s_bHandlingException = false;
	s_bReportActive.store(false);

	return EXCEPTION_CONTINUE_SEARCH;
}

void CExceptionHandler::Initialize(LPVOID lpParam)
{
	s_lpParam = lpParam;
	InitializeOwnModule(reinterpret_cast<uintptr_t>(lpParam));
	if (!s_pHandle)
	{
		InitializeDbgHelp();
		s_pHandle = AddVectoredExceptionHandler(1, ExceptionFilter);
	}
}
void CExceptionHandler::Unload()
{
	if (s_pHandle)
	{
		RemoveVectoredExceptionHandler(s_pHandle);
		s_pHandle = nullptr;
	}
}
