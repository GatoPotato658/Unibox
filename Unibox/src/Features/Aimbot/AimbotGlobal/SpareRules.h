#pragma once

#include <array>
#include <cmath>

namespace SpareRules
{
	constexpr float kSpycrabPitch = -70.f;
	constexpr float kAfkSeconds = 15.f;
	constexpr float kCrouchWindow = 3.f;
	constexpr float kObservationTimeout = 1.f;
	constexpr int kNoobMinDeaths = 5;

	inline float NormalizeAngle(float flAngle)
	{
		flAngle = std::fmod(flAngle, 360.f);
		if (flAngle > 180.f)
			flAngle -= 360.f;
		else if (flAngle < -180.f)
			flAngle += 360.f;
		return flAngle;
	}

	inline bool IsSpycrab(bool bSpy, bool bDisguiseKitOut, bool bDucking, float flPitch)
	{
		return bSpy && bDisguiseKitOut && bDucking && NormalizeAngle(flPitch) <= kSpycrabPitch;
	}

	inline bool IsNoob(int iKills, int iDeaths)
	{
		return iDeaths >= kNoobMinDeaths && iKills * 2 < iDeaths;
	}

	inline bool IsBackTurned(float flEyeYaw, float flToViewerX, float flToViewerY)
	{
		const float flYaw = flEyeYaw * 3.14159265f / 180.f;
		return std::cos(flYaw) * flToViewerX + std::sin(flYaw) * flToViewerY < 0.f;
	}

	struct Activity
	{
		std::array<float, 3> m_aOrigin{};
		std::array<float, 2> m_aAngles{};
		std::array<float, 4> m_aCrouches{};
		int m_iCrouchCount = 0;
		float m_flLastSeen = 0.f;
		float m_flStillSince = 0.f;
		bool m_bDucking = false;
		bool m_bHoovy = false;
		bool m_bKnown = false;
	};

	inline void Observe(Activity& tActivity, float flTime, const std::array<float, 3>& aOrigin, const std::array<float, 2>& aAngles, bool bDucking, bool bSandvichOut)
	{
		if (!tActivity.m_bKnown || flTime < tActivity.m_flLastSeen || flTime - tActivity.m_flLastSeen > kObservationTimeout)
		{
			tActivity = {};
			tActivity.m_bKnown = true;
			tActivity.m_aOrigin = aOrigin;
			tActivity.m_aAngles = aAngles;
			tActivity.m_flLastSeen = flTime;
			tActivity.m_flStillSince = flTime;
			tActivity.m_bDucking = bDucking;
			tActivity.m_bHoovy = bSandvichOut && bDucking;
			return;
		}

		bool bMoved = false;
		for (int i = 0; i < 3; i++)
			bMoved |= std::fabs(aOrigin[i] - tActivity.m_aOrigin[i]) > 1.f;
		for (int i = 0; i < 2; i++)
			bMoved |= std::fabs(NormalizeAngle(aAngles[i] - tActivity.m_aAngles[i])) > 0.5f;
		if (bMoved)
		{
			tActivity.m_aOrigin = aOrigin;
			tActivity.m_aAngles = aAngles;
			tActivity.m_flStillSince = flTime;
		}

		if (bDucking && !tActivity.m_bDucking)
		{
			for (int i = 3; i > 0; i--)
				tActivity.m_aCrouches[i] = tActivity.m_aCrouches[i - 1];
			tActivity.m_aCrouches[0] = flTime;
			if (tActivity.m_iCrouchCount < 4)
				tActivity.m_iCrouchCount++;
		}
		tActivity.m_bDucking = bDucking;
		tActivity.m_bHoovy = bSandvichOut && (tActivity.m_bHoovy || bDucking);
		tActivity.m_flLastSeen = flTime;
	}

	inline bool IsAfk(const Activity& tActivity, float flTime)
	{
		return tActivity.m_bKnown && flTime - tActivity.m_flLastSeen <= kObservationTimeout && flTime - tActivity.m_flStillSince >= kAfkSeconds;
	}

	inline bool IsCrouchSpamming(const Activity& tActivity, float flTime)
	{
		return tActivity.m_bKnown && tActivity.m_iCrouchCount == 4 && flTime - tActivity.m_aCrouches[3] <= kCrouchWindow;
	}
}
