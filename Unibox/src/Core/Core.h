#pragma once
#include "../Utils/Macros/Macros.h"

#include <sstream>
#include <fstream>
#include <atomic>

class CCore
{
public:
	enum class UnloadResult_t
	{
		Unloaded,
		Retain
	};

private:
	bool m_bFailed = false;
	bool m_bFailedLate = false;
	std::stringstream m_ssFailStream;

	void FailLoad(const char* sMessage = nullptr, bool bLate = false);

public:
	void Load();
	void Loop();
	UnloadResult_t Unload();

	void AppendFailText(const char* sMessage);
	void LogFailText();

	std::atomic_bool m_bUnload = false;
};

ADD_FEATURE_CUSTOM(CCore, Core, U);
