#pragma once
#include "../Macros/Macros.h"
#include <cstdint>

class CSignature
{
private:
	uintptr_t m_dwVal;
	const char* m_sDLLName;
	const char* m_sSignature;
	int8_t m_nOffset;
	const char* m_sName;

public:
	CSignature(const char* sDLLName, const char* sSignature, int8_t nOffset, const char* sName);

	bool Initialize();
	bool Scan();
	void ReportFailure();
	void ReportSlowScan();

	double m_flScanMs = 0.0;
	bool m_bScanOK = false;

	inline uintptr_t operator()()
	{
		return m_dwVal;
	}

	template <typename T>
	inline T As()
	{
		return reinterpret_cast<T>(m_dwVal);
	}

	template <typename T>
	inline T ReadAt(size_t uAt) const
	{
		return *reinterpret_cast<const T*>(m_dwVal + uAt);
	}

	template <typename T, typename... Args>
	inline T Call(Args... args) const
	{
		return reinterpret_cast<T(__fastcall*)(Args...)>(m_dwVal)(args...);
	}
};

#define MAKE_SIGNATURE(name, dll, sig, offset) namespace S { inline CSignature name(dll, sig, offset, #name); }

class CSignatures
{
private:
	bool m_bFailed = false;

public:
	bool Initialize();
};

ADD_FEATURE_CUSTOM(CSignatures, Signatures, U);

#define SIGNATURE(name, type, sig, ...) inline type name() \
{ \
	return S::sig##_##name.Call<type>(##__VA_ARGS__); \
}

#define SIGNATURE_ARGS(name, type, sig, args, ...) inline type name##args \
{ \
	return S::sig##_##name.Call<type>(##__VA_ARGS__); \
}

#include "../../SDK/Signatures.h"
