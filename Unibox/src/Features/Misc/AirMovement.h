#pragma once

#include <algorithm>
#include <cmath>

namespace AirMovement
{
	struct Move_t
	{
		float m_flForward;
		float m_flSide;
	};

	struct Jump_t
	{
		bool m_bPressed;
		bool m_bOnGround;
		bool m_bCanGroundJump;
		bool m_bCanAirJump;
		bool m_bMissed;
	};

	inline bool KeepJump(const Jump_t& tJump)
	{
		if (!tJump.m_bOnGround)
			return tJump.m_bPressed && tJump.m_bCanAirJump;
		return tJump.m_bCanGroundJump && !tJump.m_bMissed;
	}

	inline Move_t Strafe(float flVelocityX, float flVelocityY, float flWishYaw, float flViewYaw, float flAccel, float flAirCap, float flRetrack)
	{
		constexpr float flDegrees = 57.29577951308232f;
		const float flSpeed = std::hypot(flVelocityX, flVelocityY);

		auto fTurnRate = [&](float flAngle)
		{
			const float flRad = flAngle / flDegrees;
			const float flAdd = std::clamp(flAirCap - flSpeed * std::cos(flRad), 0.f, flAccel);
			return std::atan2(flAdd * std::sin(flRad), flSpeed + flAdd * std::cos(flRad)) * flDegrees;
		};

		const float flGainAngle = std::acos(std::clamp(std::max(flAirCap - flAccel, 0.f) / flSpeed, 0.f, 1.f)) * flDegrees;
		const float flVelocityYaw = std::atan2(flVelocityY, flVelocityX) * flDegrees;
		const float flDelta = std::remainder(flWishYaw - flVelocityYaw, 360.f);

		float flAngle = flGainAngle;
		if (std::abs(flDelta) > fTurnRate(flGainAngle))
		{
			const float flTurnAngle = std::acos(std::clamp(-flAccel / flSpeed, -1.f, 1.f)) * flDegrees;
			const float flSharpAngle = flGainAngle + (flTurnAngle - flGainAngle) * std::clamp(flRetrack, 0.f, 1.f);
			if (fTurnRate(flSharpAngle) <= std::abs(flDelta))
				flAngle = flSharpAngle;
		}

		const float flMove = std::remainder(flVelocityYaw + (flDelta < 0.f ? -flAngle : flAngle) - flViewYaw, 360.f) / flDegrees;
		return { 450.f * std::cos(flMove), -450.f * std::sin(flMove) };
	}
}
