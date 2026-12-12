#include "../SDK/SDK.h"
#include "../Utils/Macros/Macros.h"

class ByteFix
{
private:
	enum class EWriteResult
	{
		Failed,
		Applied,
		RolledBack
	};

	const char* m_sModule = nullptr;
	const char* m_sSignature = nullptr;
	int m_iOffset = 0x0;
	std::vector<byte> m_vFix = {};
	std::vector<byte> m_vOriginal = {};
	size_t m_iSize = 0;
	LPVOID m_pAddress = 0;
	bool m_bIsFixed = false;

	EWriteResult Write(const std::vector<byte>& vBytes);

public:
	ByteFix(const char* sModule, const char* sSignature, int iOffset, const char* sFix);

	bool Initialize();
	void Unload();
};

class CByteFixes
{
private:
	bool m_bFailed = false;

public:
	bool Initialize();
	void Unload();

	std::vector<ByteFix> m_vFixes = {};
};

ADD_FEATURE_CUSTOM(CByteFixes, ByteFixes, U);
