#include "AudioDevice.h"
#include "../Profiler/Profiler.h"

#include <algorithm>
#include <chrono>

#include <audioclient.h>
#include <mmdeviceapi.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

static constexpr REFERENCE_TIME AudioBufferDuration = 400000;
static constexpr DWORD AudioWait = 10;
static constexpr uint64_t AudioRetryDelay = 1000;
static constexpr uint32_t AudioMinRamp = 10;

bool CAudioDevice::Startup()
{
	if (m_bStarted.exchange(true))
		return m_iReady.load() > 0;

	m_bStop.store(false);
	m_iReady.store(0);
	for (std::atomic<bool>& bReady : m_aVoiceReady)
		bReady.store(false);
	auto CloseEvents = [this]
	{
		for (Voice_t& tVoice : m_aVoices)
		{
			if (tVoice.m_hEvent)
			{
				CloseHandle(tVoice.m_hEvent);
				tVoice.m_hEvent = nullptr;
			}
		}
	};

	for (Voice_t& tVoice : m_aVoices)
	{
		tVoice = {};
		tVoice.m_hEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!tVoice.m_hEvent)
		{
			CloseEvents();
			m_bStarted.store(false);
			return false;
		}
	}

	try
	{
		m_tThread = std::thread(&CAudioDevice::Run, this);
	}
	catch (...)
	{
		CloseEvents();
		m_bStarted.store(false);
		return false;
	}
	while (!m_iReady.load() && !m_bStop.load())
		std::this_thread::sleep_for(std::chrono::milliseconds(1));

	if (m_iReady.load() > 0)
		return true;

	m_bStop.store(true);
	m_tClosed.notify_all();
	if (m_tThread.joinable())
		m_tThread.join();
	CloseEvents();
	m_bStarted.store(false);
	return false;
}

void CAudioDevice::Run()
{
	PERF_THREAD("AudioDevice", true);
	if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
	{
		m_iReady.store(-1);
		return;
	}

	if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&m_pDevices))))
	{
		m_iReady.store(-1);
		CoUninitialize();
		return;
	}

	m_iReady.store(1);

	while (!m_bStop.load())
	{
		HANDLE aEvents[AudioVoiceCount] = {};
		DWORD uCount = 0;

		for (Voice_t& tVoice : m_aVoices)
		{
			if (tVoice.m_bRunning)
				aEvents[uCount++] = tVoice.m_hEvent;
		}

		if (uCount)
			WaitForMultipleObjects(uCount, aEvents, FALSE, AudioWait);
		else
			Sleep(AudioWait);

		for (Voice_t& tVoice : m_aVoices)
			Service(tVoice);
	}

	{
		std::lock_guard tLock(m_tMutex);
		for (size_t i = 0; i < AudioVoiceCount; i++)
		{
			Voice_t& tVoice = m_aVoices[i];
			m_aVoiceReady[i].store(false);
			ReleaseClient(tVoice);
			tVoice.m_iSlot = VoiceSlot_t::Free;
			if (tVoice.m_hEvent)
			{
				CloseHandle(tVoice.m_hEvent);
				tVoice.m_hEvent = nullptr;
			}
		}

		if (m_pDevices)
		{
			m_pDevices->Release();
			m_pDevices = nullptr;
		}
	}
	m_tClosed.notify_all();

	CoUninitialize();
}

void CAudioDevice::Shutdown()
{
	if (!m_bStarted.exchange(false))
		return;

	m_bStop.store(true);
	if (m_tThread.joinable())
		m_tThread.join();
	for (std::atomic<bool>& bReady : m_aVoiceReady)
		bReady.store(false);
	m_iReady.store(0);
}

size_t CAudioDevice::OpenVoice(uint32_t uSampleRate, AudioRenderFunction fRender, void* pUser, float flVolume)
{
	if (!fRender || uSampleRate < 8000 || uSampleRate > 192000)
		return AudioNoVoice;

	std::lock_guard tLock(m_tMutex);
	if (!m_bStarted.load() || m_iReady.load() <= 0)
		return AudioNoVoice;
	return OpenLocked(uSampleRate, fRender, pUser, flVolume);
}

size_t CAudioDevice::OpenLocked(uint32_t uSampleRate, AudioRenderFunction fRender, void* pUser, float flVolume)
{
	for (size_t i = 0; i < AudioVoiceCount; i++)
	{
		Voice_t& tVoice = m_aVoices[i];
		if (tVoice.m_iSlot != VoiceSlot_t::Free)
			continue;

		tVoice.m_iSlot = VoiceSlot_t::Open;
		tVoice.m_fRender = fRender;
		tVoice.m_pUser = pUser;
		tVoice.m_uRate = uSampleRate;
		tVoice.m_bPaused = false;
		tVoice.m_flTarget = flVolume;
		tVoice.m_uRamp = 0;
		tVoice.m_uRetryAt = 0;
		++tVoice.m_uSerial;
		m_aVoiceReady[i].store(false);
		return i;
	}
	return AudioNoVoice;
}

bool CAudioDevice::VoiceReady(size_t uVoice) const
{
	return uVoice < AudioVoiceCount && m_aVoiceReady[uVoice].load();
}

void CAudioDevice::CloseVoice(size_t uVoice)
{
	if (uVoice >= AudioVoiceCount)
		return;

	std::unique_lock tLock(m_tMutex);
	Voice_t& tVoice = m_aVoices[uVoice];
	if (tVoice.m_iSlot == VoiceSlot_t::Free)
		return;

	m_aVoiceReady[uVoice].store(false);
	tVoice.m_iSlot = VoiceSlot_t::Closing;
	m_tClosed.wait(tLock, [&] { return m_iReady.load() <= 0 || tVoice.m_iSlot == VoiceSlot_t::Free; });
}

void CAudioDevice::PauseVoice(size_t uVoice, bool bPaused)
{
	if (uVoice >= AudioVoiceCount)
		return;

	std::lock_guard tLock(m_tMutex);
	m_aVoices[uVoice].m_bPaused = bPaused;
}

void CAudioDevice::SlideVoice(size_t uVoice, float flVolume, uint32_t uMilliseconds)
{
	if (uVoice >= AudioVoiceCount)
		return;

	std::lock_guard tLock(m_tMutex);
	Voice_t& tVoice = m_aVoices[uVoice];
	tVoice.m_flTarget = flVolume;
	tVoice.m_uRamp = uMilliseconds;
	++tVoice.m_uSerial;
}

bool CAudioDevice::OpenClient(Voice_t& tVoice)
{
	IMMDevice* pDevice = nullptr;
	if (FAILED(m_pDevices->GetDefaultAudioEndpoint(eRender, eConsole, &pDevice)))
		return false;

	const HRESULT iActivate = pDevice->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&tVoice.m_pClient));
	pDevice->Release();

	if (FAILED(iActivate))
	{
		tVoice.m_pClient = nullptr;
		return false;
	}

	WAVEFORMATEX tFormat = {};
	tFormat.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
	tFormat.nChannels = AudioChannels;
	tFormat.nSamplesPerSec = tVoice.m_uRate;
	tFormat.wBitsPerSample = sizeof(float) * 8;
	tFormat.nBlockAlign = AudioChannels * sizeof(float);
	tFormat.nAvgBytesPerSec = tVoice.m_uRate * tFormat.nBlockAlign;

	constexpr DWORD iFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
	if (FAILED(tVoice.m_pClient->Initialize(AUDCLNT_SHAREMODE_SHARED, iFlags, AudioBufferDuration, 0, &tFormat, nullptr)) ||
		FAILED(tVoice.m_pClient->SetEventHandle(tVoice.m_hEvent)) ||
		FAILED(tVoice.m_pClient->GetBufferSize(&tVoice.m_uBufferFrames)) ||
		FAILED(tVoice.m_pClient->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&tVoice.m_pOutput))))
	{
		ReleaseClient(tVoice);
		return false;
	}

	return true;
}

void CAudioDevice::ReleaseClient(Voice_t& tVoice)
{
	if (tVoice.m_pOutput)
	{
		tVoice.m_pOutput->Release();
		tVoice.m_pOutput = nullptr;
	}

	if (tVoice.m_pClient)
	{
		tVoice.m_pClient->Stop();
		tVoice.m_pClient->Release();
		tVoice.m_pClient = nullptr;
	}

	tVoice.m_bRunning = false;
}

void CAudioDevice::Service(Voice_t& tVoice)
{
	const size_t uVoice = size_t(&tVoice - m_aVoices);
	VoiceSlot_t iSlot = VoiceSlot_t::Free;
	bool bPaused = false;

	{
		std::lock_guard tLock(m_tMutex);
		iSlot = tVoice.m_iSlot;
		bPaused = tVoice.m_bPaused;
	}

	if (iSlot == VoiceSlot_t::Free)
		return;

	if (iSlot == VoiceSlot_t::Closing)
	{
		m_aVoiceReady[uVoice].store(false);
		ReleaseClient(tVoice);
		tVoice.m_flGain = 0.f;
		tVoice.m_uStepsLeft = 0;

		std::lock_guard tLock(m_tMutex);
		tVoice.m_iSlot = VoiceSlot_t::Free;
		m_tClosed.notify_all();
		return;
	}

	auto Retry = [&]
	{
		m_aVoiceReady[uVoice].store(false);
		ReleaseClient(tVoice);
		tVoice.m_uRetryAt = GetTickCount64() + AudioRetryDelay;
	};

	if (!tVoice.m_pClient)
	{
		const uint64_t uNow = GetTickCount64();
		if (uNow < tVoice.m_uRetryAt)
			return;

		if (!OpenClient(tVoice))
		{
			Retry();
			return;
		}
	}

	if (bPaused)
	{
		if (tVoice.m_bRunning)
		{
			tVoice.m_pClient->Stop();
			tVoice.m_bRunning = false;
		}
		return;
	}

	uint32_t uPadding = 0;
	if (FAILED(tVoice.m_pClient->GetCurrentPadding(&uPadding)) || uPadding > tVoice.m_uBufferFrames)
	{
		Retry();
		return;
	}

	if (const uint32_t uFrames = tVoice.m_uBufferFrames - uPadding)
	{
		BYTE* pBuffer = nullptr;
		if (FAILED(tVoice.m_pOutput->GetBuffer(uFrames, &pBuffer)))
		{
			Retry();
			return;
		}

		float* pOut = reinterpret_cast<float*>(pBuffer);
		{
			std::lock_guard tLock(m_tMutex);
			if (tVoice.m_iSlot != VoiceSlot_t::Open)
				memset(pOut, 0, uFrames * AudioChannels * sizeof(float));
			else
				tVoice.m_fRender(tVoice.m_pUser, pOut, uFrames);
		}

		Ramp(tVoice, pOut, uFrames);
		if (FAILED(tVoice.m_pOutput->ReleaseBuffer(uFrames, 0)))
		{
			Retry();
			return;
		}
	}

	if (!tVoice.m_bRunning)
	{
		if (FAILED(tVoice.m_pClient->Start()))
		{
			Retry();
			return;
		}
		tVoice.m_bRunning = true;
	}

	std::lock_guard tLock(m_tMutex);
	m_aVoiceReady[uVoice].store(tVoice.m_iSlot == VoiceSlot_t::Open);
}

void CAudioDevice::Ramp(Voice_t& tVoice, float* pOut, uint32_t uFrames)
{
	std::lock_guard tLock(m_tMutex);
	if (tVoice.m_uSerial != tVoice.m_uApplied)
	{
		tVoice.m_uApplied = tVoice.m_uSerial;
		tVoice.m_uStepsLeft = uint64_t((std::max)(tVoice.m_uRamp, AudioMinRamp)) * tVoice.m_uRate / 1000;
		tVoice.m_flStep = (tVoice.m_flTarget - tVoice.m_flGain) / float(tVoice.m_uStepsLeft);
		tVoice.m_flGoal = tVoice.m_flTarget;
	}

	const uint32_t uCount = uint32_t((std::min<uint64_t>)(tVoice.m_uStepsLeft, uFrames));
	for (uint32_t i = 0; i < uCount; i++)
	{
		tVoice.m_flGain += tVoice.m_flStep;
		if (i + 1 == tVoice.m_uStepsLeft)
			tVoice.m_flGain = tVoice.m_flGoal;
		pOut[i * AudioChannels] *= tVoice.m_flGain;
		pOut[i * AudioChannels + 1] *= tVoice.m_flGain;
	}

	for (uint32_t i = uCount; i < uFrames; i++)
	{
		pOut[i * AudioChannels] *= tVoice.m_flGoal;
		pOut[i * AudioChannels + 1] *= tVoice.m_flGoal;
	}

	tVoice.m_uStepsLeft -= uCount;
	if (!tVoice.m_uStepsLeft)
		tVoice.m_flGain = tVoice.m_flGoal;
}
