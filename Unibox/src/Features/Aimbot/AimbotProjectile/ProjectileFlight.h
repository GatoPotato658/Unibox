#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace ProjectileFlight
{
	inline bool Arc(double dRangeSqr, double dHeight, double dSpeed, double dGravity, bool bLob, double& dTime)
	{
		if (!(dSpeed > 0.) || !(dRangeSqr >= 0.) || !std::isfinite(dRangeSqr) || !std::isfinite(dHeight)
			|| !std::isfinite(dSpeed) || !std::isfinite(dGravity))
			return false;

		const double dSpeedSqr = dSpeed * dSpeed;
		const double dDistanceSqr = dRangeSqr + dHeight * dHeight;
		if (dGravity == 0.)
		{
			dTime = std::sqrt(dDistanceSqr) / dSpeed;
			return std::isfinite(dTime);
		}

		const double dDisc = dSpeedSqr * dSpeedSqr - dGravity * (dGravity * dRangeSqr + 2. * dHeight * dSpeedSqr);
		if (dDisc < 0.)
			return false;

		const double dSum = dSpeedSqr - dGravity * dHeight + std::sqrt(dDisc);
		if (!(dSum > 0.))
			return false;
		dTime = std::sqrt(bLob ? 2. * dSum / (dGravity * dGravity) : 2. * dDistanceSqr / dSum);
		return std::isfinite(dTime);
	}

	inline bool Angle(double dRange, double dHeight, double dSpeed, double dGravity, bool bLob, float& flPitch, float& flTime)
	{
		double dTime;
		if (!(dRange >= 0.) || !Arc(dRange * dRange, dHeight, dSpeed, dGravity, bLob, dTime))
			return false;
		flPitch = float(std::atan2(dHeight + 0.5 * dGravity * dTime * dTime, dRange));
		flTime = float(dTime);
		return std::isfinite(flPitch) && std::isfinite(flTime);
	}

	template <typename TVector>
	bool Launch(const TVector& vDelta, double dSpeed, const TVector& vAdd, double dGravity, bool bLob,
		TVector& vOut, float& flTime, double dDrag)
	{
		if (!(dSpeed > 0.) || !std::isfinite(dSpeed) || !std::isfinite(dGravity) || !std::isfinite(dDrag)
			|| !std::isfinite(vDelta.x) || !std::isfinite(vDelta.y) || !std::isfinite(vDelta.z)
			|| !std::isfinite(vAdd.x) || !std::isfinite(vAdd.y) || !std::isfinite(vAdd.z))
			return false;

		constexpr double dMaxTime = 6.;
		double dRoot = -1.;
		if (dDrag <= 0. && vAdd.x == 0.f && vAdd.y == 0.f && vAdd.z == 0.f)
		{
			const double dRangeSqr = double(vDelta.x) * vDelta.x + double(vDelta.y) * vDelta.y;
			if ((bLob && dGravity == 0.) || !Arc(dRangeSqr, vDelta.z, dSpeed, dGravity, bLob, dRoot))
				return false;
		}
		else
		{
			struct Sample
			{
				double t, error, slope;
			};
			auto fSample = [&](double t)
			{
				const double x = vDelta.x - vAdd.x * t;
				const double y = vDelta.y - vAdd.y * t;
				const double z = vDelta.z - vAdd.z * t + 0.5 * dGravity * t * t;
				const double dReach = dDrag > 0. ? std::log1p(dDrag * dSpeed * t) / dDrag : dSpeed * t;
				const double dRate = dDrag > 0. ? dSpeed / (1. + dDrag * dSpeed * t) : dSpeed;
				const double dLengthSqr = x * x + y * y + z * z;
				const double dError = dLengthSqr - dReach * dReach;
				const double dTolerance = 32. * std::numeric_limits<double>::epsilon() * (dLengthSqr + dReach * dReach);
				return Sample{ t, std::abs(dError) <= dTolerance ? 0. : dError,
					-x * vAdd.x - y * vAdd.y + z * (dGravity * t - vAdd.z) - dReach * dRate };
			};
			auto fBracket = [&](Sample a, Sample b)
			{
				if (bLob ? a.error >= 0. || b.error < 0. : a.error <= 0. || b.error > 0.)
					return;
				if (b.error == 0.)
				{
					dRoot = b.t;
					return;
				}
				for (int i = 0; i < 32; ++i)
				{
					const auto mid = fSample(0.5 * (a.t + b.t));
					if ((mid.error < 0.) == bLob)
						a = mid;
					else
						b = mid;
				}
				dRoot = 0.5 * (a.t + b.t);
			};

			auto a = fSample(0.);
			constexpr int iSteps = 600;
			for (int i = 1; i <= iSteps; ++i)
			{
				const auto b = fSample(dMaxTime * i / iSteps);
				if ((a.slope < 0. && b.slope >= 0.) || (a.slope > 0. && b.slope <= 0.))
				{
					auto left = a, right = b;
					for (int j = 0; j < 32; ++j)
					{
						const auto mid = fSample(0.5 * (left.t + right.t));
						if ((mid.slope < 0.) == (a.slope < 0.))
							left = mid;
						else
							right = mid;
					}
					const auto extremum = fSample(0.5 * (left.t + right.t));
					if (extremum.error == 0.)
						dRoot = extremum.t;
					else
					{
						fBracket(a, extremum);
						fBracket(extremum, b);
					}
				}
				else
					fBracket(a, b);
				if (!bLob && dRoot > 0.)
					break;
				a = b;
			}
		}

		if (!(dRoot > 0. && dRoot <= dMaxTime))
			return false;
		const double x = vDelta.x - vAdd.x * dRoot;
		const double y = vDelta.y - vAdd.y * dRoot;
		const double z = vDelta.z - vAdd.z * dRoot + 0.5 * dGravity * dRoot * dRoot;
		const double dLength = std::sqrt(x * x + y * y + z * z);
		if (!(dLength > 0.) || !(float(dRoot) > 0.f))
			return false;
		vOut = TVector{ float(x / dLength), float(y / dLength), float(z / dLength) };
		flTime = float(dRoot);
		return true;
	}
}
