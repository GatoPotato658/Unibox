#pragma once

class Timer
{
private:
	double m_dLast = 0.0;

public:
	Timer();
	bool Check(float flS) const;
	bool Run(float flS);
	void Update();
	double GetLastUpdate() const { return m_dLast; }

	inline void operator-=(float flS)
	{
		m_dLast -= flS;
	}

	inline void operator+=(float flS)
	{
		m_dLast += flS;
	}
};
