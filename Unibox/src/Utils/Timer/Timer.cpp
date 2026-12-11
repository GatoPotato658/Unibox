#include "Timer.h"

#include "../../SDK/SDK.h"

Timer::Timer()
{
	m_dLast = SDK::PlatFloatTime();
}

bool Timer::Check(float flS) const
{
	const double dCurrentTime = SDK::PlatFloatTime();
	return dCurrentTime - m_dLast >= flS;
}

bool Timer::Run(float flS)
{
	if (Check(flS))
	{
		Update();
		return true;
	}
	return false;
}

void Timer::Update()
{
	m_dLast = SDK::PlatFloatTime();
}
