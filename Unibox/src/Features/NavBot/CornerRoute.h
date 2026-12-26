#pragma once
#include <algorithm>
#include <cmath>

namespace CornerRoute
{
	inline constexpr float HULL_HALF_WIDTHS[] = { 32.f, 27.f, 24.1f };
	inline constexpr float MIN_PROGRESS = 16.f;
	inline constexpr float CLEAR_TOLERANCE = 0.5f;

	template <typename Vec>
	struct Bypass_t
	{
		Vec m_vPoint{};
		bool m_bFound = false;
		bool m_bComplete = false;
	};

	template <typename Vec>
	inline float PlanarDistance(const Vec& vFrom, const Vec& vTo)
	{
		return std::hypot(vTo.x - vFrom.x, vTo.y - vFrom.y);
	}

	template <typename Vec, typename Reach>
	Bypass_t<Vec> FindBypass(const Vec& vFrom, const Vec& vTo, float flCleared, Reach&& fReach)
	{
		constexpr float flSidesteps[] = { 6.f, 14.f, 24.f, 36.f, 52.f, 72.f, 96.f };
		constexpr float flAdvances[] = { 0.f, 26.f, 54.f };

		Bypass_t<Vec> tBest{};
		const float flLength = PlanarDistance(vFrom, vTo);
		if (flLength < 1.f)
			return tBest;

		const float flDirX = (vTo.x - vFrom.x) / flLength, flDirY = (vTo.y - vFrom.y) / flLength, flDirZ = (vTo.z - vFrom.z) / flLength;
		float flBestTravel = 0.f;
		float flBestRemaining = flLength - flCleared - MIN_PROGRESS;
		for (const float flSidestep : flSidesteps)
		{
			for (const float flSide : { flSidestep, -flSidestep })
			{
				for (const float flAdvance : flAdvances)
				{
					const float flAlong = std::min(flCleared + flAdvance, flLength);
					const Vec vPoint{ vFrom.x + flDirX * flAlong - flDirY * flSide, vFrom.y + flDirY * flAlong + flDirX * flSide, vFrom.z + flDirZ * flAlong };
					const float flApproach = PlanarDistance(vFrom, vPoint);
					if (fReach(vFrom, vPoint) < flApproach - CLEAR_TOLERANCE)
						continue;

					const float flOnward = PlanarDistance(vPoint, vTo);
					const float flRemaining = flOnward - fReach(vPoint, vTo);
					const float flTravel = flApproach + flOnward;
					const bool bComplete = flRemaining <= CLEAR_TOLERANCE;
					if (bComplete ? (!tBest.m_bComplete || flTravel < flBestTravel) : (!tBest.m_bComplete && flRemaining < flBestRemaining))
					{
						tBest = { vPoint, true, bComplete };
						flBestTravel = flTravel;
						flBestRemaining = flRemaining;
					}
				}
			}
			if (tBest.m_bComplete)
				break;
		}
		return tBest;
	}

	template <typename Vec>
	inline bool HasPassed(const Vec& vOrigin, const Vec& vPoint, const Vec& vDirection)
	{
		return (vOrigin.x - vPoint.x) * vDirection.x + (vOrigin.y - vPoint.y) * vDirection.y > 0.f;
	}

	template <typename Vec>
	inline Vec StraightenPoint(const Vec& vFrom, const Vec& vPoint, const Vec& vTo)
	{
		const float flX = vTo.x - vFrom.x, flY = vTo.y - vFrom.y;
		const float flLengthSqr = flX * flX + flY * flY;
		if (flLengthSqr < 1.f)
			return vPoint;
		const float t = std::clamp(((vPoint.x - vFrom.x) * flX + (vPoint.y - vFrom.y) * flY) / flLengthSqr, 0.f, 1.f);
		return Vec{ vFrom.x + flX * t, vFrom.y + flY * t, vPoint.z };
	}

	template <typename Vec, typename Fits>
	bool Settle(Vec& vPoint, Fits&& fFits)
	{
		constexpr int iDirections = 16;
		if (fFits(vPoint))
			return true;
		for (float flRadius = 4.f; flRadius <= 32.f; flRadius += 4.f)
		{
			for (int i = 0; i < iDirections; i++)
			{
				const float flYaw = float(i) * 6.2831853f / iDirections;
				const Vec vCandidate{ vPoint.x + std::cos(flYaw) * flRadius, vPoint.y + std::sin(flYaw) * flRadius, vPoint.z };
				if (fFits(vCandidate))
				{
					vPoint = vCandidate;
					return true;
				}
			}
		}
		return false;
	}
}
