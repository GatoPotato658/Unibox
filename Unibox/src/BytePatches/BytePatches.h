#include "../SDK/SDK.h"
#include "../Utils/Macros/Macros.h"
#include <estra/estra.hpp>

class BytePatch
{
private:
	const char* m_sModule = nullptr;
	const char* m_sSignature = nullptr;
	int m_iOffset = 0x0;
	std::vector<byte> m_vPatch = {};
	size_t m_iSize = 0;
	LPVOID m_pAddress = 0;
	bool m_bIsPatched = false;
	estra::byte_patch m_Hook;

public:
	BytePatch(const char* sModule, const char* sSignature, int iOffset, const char* sPatch);
	BytePatch(const BytePatch&) = delete;
	BytePatch& operator=(const BytePatch&) = delete;
	BytePatch(BytePatch&&) noexcept = default;
	BytePatch& operator=(BytePatch&&) noexcept = default;

	bool Initialize();
	void Unload();
};

class CBytePatches
{
private:
	bool m_bFailed = false;

public:
	bool Initialize();
	void Unload();

	std::vector<BytePatch> m_vPatches = {};
};

ADD_FEATURE_CUSTOM(CBytePatches, BytePatches, U);
