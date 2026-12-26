#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace PathFunnel
{
	struct Point_t
	{
		float x;
		float y;
	};

	struct Rect_t
	{
		Point_t m_vMin;
		Point_t m_vMax;
	};

	struct Portal_t
	{
		Point_t m_vLeft;
		Point_t m_vRight;
	};

	inline constexpr float TOUCH_TOLERANCE = 0.5f;

	inline float GetRepathRadius(float flDistance)
	{
		return std::clamp(flDistance * 0.2f, 40.f, 240.f);
	}

	inline float Cross(const Point_t& vOrigin, const Point_t& a, const Point_t& b)
	{
		return (a.x - vOrigin.x) * (b.y - vOrigin.y) - (a.y - vOrigin.y) * (b.x - vOrigin.x);
	}

	inline bool IsSame(const Point_t& a, const Point_t& b)
	{
		return std::fabs(a.x - b.x) < 0.01f && std::fabs(a.y - b.y) < 0.01f;
	}

	inline bool FindPortal(const Rect_t& tFrom, const Rect_t& tTo, float flMargin, float flMaxGap, Portal_t& tOut)
	{
		const float flMinX = std::max(tFrom.m_vMin.x, tTo.m_vMin.x);
		const float flMaxX = std::min(tFrom.m_vMax.x, tTo.m_vMax.x);
		const float flMinY = std::max(tFrom.m_vMin.y, tTo.m_vMin.y);
		const float flMaxY = std::min(tFrom.m_vMax.y, tTo.m_vMax.y);
		const float flWidth = flMaxX - flMinX;
		const float flHeight = flMaxY - flMinY;

		auto Inset = [flMargin](float& flLow, float& flHigh)
			{
				const float flInset = std::min(flMargin, (flHigh - flLow) * 0.5f);
				flLow += flInset;
				flHigh -= flInset;
			};

		if (flWidth > TOUCH_TOLERANCE && flHeight <= TOUCH_TOLERANCE && -flHeight <= flMaxGap)
		{
			float flLow = flMinX, flHigh = flMaxX;
			Inset(flLow, flHigh);
			const float y = (flMinY + flMaxY) * 0.5f;
			const bool bForward = tTo.m_vMin.y + tTo.m_vMax.y > tFrom.m_vMin.y + tFrom.m_vMax.y;
			tOut = bForward ? Portal_t{ { flLow, y }, { flHigh, y } } : Portal_t{ { flHigh, y }, { flLow, y } };
			return true;
		}
		if (flHeight > TOUCH_TOLERANCE && flWidth <= TOUCH_TOLERANCE && -flWidth <= flMaxGap)
		{
			float flLow = flMinY, flHigh = flMaxY;
			Inset(flLow, flHigh);
			const float x = (flMinX + flMaxX) * 0.5f;
			const bool bForward = tTo.m_vMin.x + tTo.m_vMax.x > tFrom.m_vMin.x + tFrom.m_vMax.x;
			tOut = bForward ? Portal_t{ { x, flHigh }, { x, flLow } } : Portal_t{ { x, flLow }, { x, flHigh } };
			return true;
		}
		return false;
	}

	inline Point_t CrossPortal(const Point_t& vFrom, const Point_t& vTo, const Portal_t& tPortal)
	{
		const Point_t vEdge = { tPortal.m_vRight.x - tPortal.m_vLeft.x, tPortal.m_vRight.y - tPortal.m_vLeft.y };
		const float flLengthSqr = vEdge.x * vEdge.x + vEdge.y * vEdge.y;
		if (flLengthSqr < 0.0001f)
			return tPortal.m_vLeft;

		const float flLeft = Cross(vFrom, vTo, tPortal.m_vLeft);
		const float flRight = Cross(vFrom, vTo, tPortal.m_vRight);
		const float flSpan = flLeft - flRight;
		const float t = std::fabs(flSpan) < 0.01f
			? ((vFrom.x - tPortal.m_vLeft.x) * vEdge.x + (vFrom.y - tPortal.m_vLeft.y) * vEdge.y) / flLengthSqr
			: flLeft / flSpan;
		const float flClamped = std::clamp(t, 0.f, 1.f);
		return { tPortal.m_vLeft.x + vEdge.x * flClamped, tPortal.m_vLeft.y + vEdge.y * flClamped };
	}

	inline std::vector<Point_t> PullTight(const Point_t& vStart, const Point_t& vEnd, const std::vector<Portal_t>& vPortals)
	{
		const size_t nCount = vPortals.size();
		std::vector<Point_t> vCrossings(nCount);

		Point_t vApex = vStart, vLeft = vStart, vRight = vStart;
		size_t nFirst = 0, nLeft = 0, nRight = 0;

		auto TurnAt = [&](Point_t vCorner, size_t nIndex)
			{
				for (size_t i = nFirst; i < nIndex && i < nCount; ++i)
					vCrossings[i] = CrossPortal(vApex, vCorner, vPortals[i]);
				if (nIndex < nCount)
					vCrossings[nIndex] = vCorner;
				vApex = vLeft = vRight = vCorner;
				nFirst = nLeft = nRight = nIndex + 1;
			};

		for (size_t i = 0; i <= nCount; ++i)
		{
			const Portal_t tPortal = i < nCount ? vPortals[i] : Portal_t{ vEnd, vEnd };
			if (Cross(vApex, vRight, tPortal.m_vRight) >= 0.f)
			{
				if (!IsSame(vApex, vRight) && Cross(vApex, vLeft, tPortal.m_vRight) >= 0.f)
				{
					const size_t nCorner = nLeft;
					TurnAt(vLeft, nCorner);
					i = nCorner;
					continue;
				}
				vRight = tPortal.m_vRight;
				nRight = i;
			}
			if (Cross(vApex, vLeft, tPortal.m_vLeft) <= 0.f)
			{
				if (!IsSame(vApex, vLeft) && Cross(vApex, vRight, tPortal.m_vLeft) <= 0.f)
				{
					const size_t nCorner = nRight;
					TurnAt(vRight, nCorner);
					i = nCorner;
					continue;
				}
				vLeft = tPortal.m_vLeft;
				nLeft = i;
			}
		}
		for (size_t i = nFirst; i < nCount; ++i)
			vCrossings[i] = CrossPortal(vApex, vEnd, vPortals[i]);
		return vCrossings;
	}
}
