#include "ExceptionHandler.h"
#include "../Log/Log.h"

#include "../../Features/Configs/Configs.h"

#include <ImageHlp.h>
#include <Psapi.h>
#include <minidumpapiset.h>
#include <atomic>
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

static LPTOP_LEVEL_EXCEPTION_FILTER s_pPreviousFilter = nullptr;
static MiniDumpWriteDump_t s_WriteDump = nullptr;
static bool s_bInstalled = false;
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
	switch (pRecord->ExceptionCode)
	{
	case STATUS_ACCESS_VIOLATION:
	case STATUS_STACK_OVERFLOW:
	case STATUS_HEAP_CORRUPTION:
		MessageBoxA(nullptr, sOutput.c_str(), "Unhandled exception", MB_OK | MB_ICONERROR | MB_TOPMOST);
		break;
	}
#endif
}

static LONG ContinuePreviousFilter(PEXCEPTION_POINTERS ExceptionInfo)
{
	return s_pPreviousFilter ? s_pPreviousFilter(ExceptionInfo) : EXCEPTION_CONTINUE_SEARCH;
}

static LONG APIENTRY ExceptionFilter(PEXCEPTION_POINTERS ExceptionInfo)
{
	if (!ExceptionInfo || !ExceptionInfo->ExceptionRecord)
		return ContinuePreviousFilter(ExceptionInfo);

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
	default: return ContinuePreviousFilter(ExceptionInfo);
	}

	if (!Vars::Debug::CrashLogging.Value || s_bHandlingException)
		return ContinuePreviousFilter(ExceptionInfo);

	bool bExpected = false;
	if (!s_bReportActive.compare_exchange_strong(bExpected, true))
		return ContinuePreviousFilter(ExceptionInfo);

	s_bHandlingException = true;
	__try
	{
		WriteCrashLog(ExceptionInfo, sError, ExceptionInfo->ExceptionRecord->ExceptionCode != STATUS_STACK_OVERFLOW);
	}
	__except (EXCEPTION_EXECUTE_HANDLER) {}
	s_bHandlingException = false;
	s_bReportActive.store(false);

	return ContinuePreviousFilter(ExceptionInfo);
}

void CExceptionHandler::Initialize(LPVOID lpParam)
{
	s_lpParam = lpParam;
	InitializeOwnModule(reinterpret_cast<uintptr_t>(lpParam));
	if (!s_bInstalled)
	{
		InitializeDbgHelp();
		s_pPreviousFilter = SetUnhandledExceptionFilter(ExceptionFilter);
		s_bInstalled = true;
	}
}
void CExceptionHandler::Unload()
{
	if (s_bInstalled)
		SetUnhandledExceptionFilter(s_pPreviousFilter);
	s_pPreviousFilter = nullptr;
	s_bInstalled = false;
}
