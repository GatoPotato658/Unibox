#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace MovementHistory
{
	struct FitSettings
	{
		bool m_bGround, m_bAir;
		int m_iGroundSamples, m_iAirSamples;
		bool operator==(const FitSettings&) const = default;
	};

	struct PredictionSettings
	{
		FitSettings m_tFit;
		int m_iDeltaCount, m_iDeltaMode;
#ifdef _DEBUG
		int m_iNeuralMode;
		float m_flMaxUncertainty;
#endif
		bool operator==(const PredictionSettings&) const = default;
	};

	class DeltaWindow
	{
		std::array<float, 5> m_aTimes = {};

	public:
		void Push(float flTime)
		{
			if (!(flTime > 0.f) || !std::isfinite(flTime))
				return;
			std::move_backward(m_aTimes.begin(), m_aTimes.end() - 1, m_aTimes.end());
			m_aTimes.front() = flTime;
		}

		float Read(int iCount, int iMode, float flFallback) const
		{
			if (iCount <= 0 || !m_aTimes.front() || (iMode != 0 && iMode != 1))
				return flFallback;

			iCount = std::min(iCount, int(m_aTimes.size()));
			double flResult = 0.;
			int i = 0;
			for (; i < iCount && m_aTimes[i] > 0.f; ++i)
				flResult = iMode == 0 ? flResult + m_aTimes[i] : std::max(flResult, double(m_aTimes[i]));
			return float(iMode == 0 ? flResult / i : flResult);
		}
	};

	template <typename TRecord>
	bool SameSegment(const TRecord& tNewest, const TRecord& tFrom, const TRecord& tPrev, int iMode, int iMaxGap)
	{
		return tFrom.m_iMode == iMode && tPrev.m_iMode == iMode && tFrom.m_iTicks > 0 && tFrom.m_iTicks <= iMaxGap
			&& tPrev.m_bDucked == tNewest.m_bDucked && std::abs(tPrev.m_flMaxSpeed - tNewest.m_flMaxSpeed) <= 1.f;
	}

	template <typename TRecords>
	float ViewTurn(const TRecords& vRecords, std::size_t iIntervals, int iMode, int iMaxGap, float flMaxTurn)
	{
		float flTurn = 0.f;
		int iTicks = 0;
		for (std::size_t i = 1; i < vRecords.size() && i <= iIntervals && iTicks < 4; ++i)
		{
			const auto& tFrom = vRecords[i - 1];
			const auto& tPrev = vRecords[i];
			if (!SameSegment(vRecords.front(), tFrom, tPrev, iMode, iMaxGap) || tFrom.m_bWall)
				break;
			const float flDelta = tFrom.m_flEyeYaw - tPrev.m_flEyeYaw;
			if (!std::isfinite(flDelta))
				break;
			flTurn += std::remainder(flDelta, 360.f);
			iTicks += tFrom.m_iTicks;
		}
		if (iTicks < 2)
			return 0.f;
		flTurn /= float(iTicks);
		return std::abs(flTurn) < 0.35f ? 0.f : std::clamp(flTurn, -flMaxTurn, flMaxTurn);
	}

	template <typename TRecords>
	float LocalViewTurn(const TRecords& vRecords, float flMaxTurn)
	{
		float flTurn = 0.f;
		int iIntervals = 0;
		for (std::size_t i = 1; i < vRecords.size() && iIntervals < 4; ++i, ++iIntervals)
		{
			const float flDelta = vRecords[i - 1].m_flEyeYaw - vRecords[i].m_flEyeYaw;
			if (!std::isfinite(flDelta))
				break;
			flTurn += std::remainder(flDelta, 360.f);
		}
		if (iIntervals < 2)
			return 0.f;
		flTurn /= float(iIntervals);
		return std::abs(flTurn) < 0.35f ? 0.f : std::clamp(flTurn, -flMaxTurn, flMaxTurn);
	}
}
