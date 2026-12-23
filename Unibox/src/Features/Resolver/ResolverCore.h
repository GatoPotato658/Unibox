#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace ResolverCore
{
	constexpr float kFakePitchThreshold = 89.6f;
	constexpr float kMovingSpeed = 1.f;
	constexpr float kFeetClamp = 45.f;
	constexpr int kChokeWindow = 8;
	constexpr int kChokeEvidence = 4;
	constexpr int kMaxChokedTicks = 24;
	constexpr int kScoreLimit = 8;

	enum class EYawGuess : uint8_t
	{
		Natural = 0,
		EyeLeft,
		EyeRight,
		EyeBack,
		ViewerFacing,
		ViewerBack,
		ViewerLeft,
		ViewerRight,
		Count
	};

	enum class EPitchGuess : uint8_t
	{
		Flipped = 0,
		Matching,
		Level,
		Count
	};

	constexpr int kYawGuessCount = static_cast<int>(EYawGuess::Count);
	constexpr int kPitchGuessCount = static_cast<int>(EPitchGuess::Count);

	inline float NormalizeYaw(float flAngle)
	{
		if (!std::isfinite(flAngle))
			return 0.f;
		float flOut = std::fmod(flAngle, 360.f);
		if (flOut > 180.f)
			flOut -= 360.f;
		else if (flOut < -180.f)
			flOut += 360.f;
		return flOut;
	}

	inline float AnimationEyeYaw(float flEye, float flFeet)
	{
		return NormalizeYaw(flFeet + std::clamp(NormalizeYaw(flEye - flFeet), -kFeetClamp, kFeetClamp));
	}

	inline bool IsFakePitch(float flPitch)
	{
		return std::fabs(flPitch) >= kFakePitchThreshold;
	}

	inline float GuessFeetYaw(EYawGuess eGuess, float flEyeYaw, float flViewerYaw)
	{
		switch (eGuess)
		{
		case EYawGuess::EyeLeft: return NormalizeYaw(flEyeYaw + 90.f);
		case EYawGuess::EyeRight: return NormalizeYaw(flEyeYaw - 90.f);
		case EYawGuess::EyeBack: return NormalizeYaw(flEyeYaw + 180.f);
		case EYawGuess::ViewerFacing: return NormalizeYaw(flViewerYaw);
		case EYawGuess::ViewerBack: return NormalizeYaw(flViewerYaw + 180.f);
		case EYawGuess::ViewerLeft: return NormalizeYaw(flViewerYaw + 90.f);
		case EYawGuess::ViewerRight: return NormalizeYaw(flViewerYaw - 90.f);
		default: return NormalizeYaw(flEyeYaw);
		}
	}

	struct Observation_t
	{
		float m_flEyeYaw = 0.f;
		float m_flEyePitch = 0.f;
		float m_flSpeed = 0.f;
		int m_iChokedTicks = 0;
	};

	struct Decision_t
	{
		bool m_bPitch = false;
		float m_flPitch = 0.f;
		bool m_bFeet = false;
		float m_flFeetYaw = 0.f;
		bool m_bYawOpen = false;
		bool m_bPitchOpen = false;
		EYawGuess m_eYaw = EYawGuess::Natural;
		EPitchGuess m_ePitch = EPitchGuess::Flipped;
	};

	struct Player_t
	{
		Observation_t m_tLast = {};
		std::array<int, kChokeWindow> m_aChoke = {};
		int m_iChokeHead = 0;
		int m_iChokeCount = 0;

		int m_iYawGuess = 0;
		int m_iPitchGuess = 0;
		std::array<int, kYawGuessCount> m_aYawScore = {};
		std::array<int, kPitchGuessCount> m_aPitchScore = {};
		bool m_bYawLocked = false;
		bool m_bPitchLocked = false;
		int m_iYawStrikes = 0;
		int m_iPitchStrikes = 0;

		bool m_bManualYaw = false;
		bool m_bManualYawViewer = false;
		float m_flManualYawOffset = 0.f;
		bool m_bManualPitch = false;
		bool m_bManualPitchInverse = false;
		float m_flManualPitch = 0.f;

		bool m_bSniperDot = false;
		float m_flSniperDotPitch = 0.f;

		void Observe(const Observation_t& tObservation)
		{
			m_tLast = tObservation;
			m_aChoke[m_iChokeHead] = std::clamp(tObservation.m_iChokedTicks, 0, kMaxChokedTicks);
			m_iChokeHead = (m_iChokeHead + 1) % kChokeWindow;
			m_iChokeCount = std::min(m_iChokeCount + 1, kChokeWindow);
		}

		void ClearHistory()
		{
			m_tLast = {};
			m_aChoke = {};
			m_iChokeHead = 0;
			m_iChokeCount = 0;
			m_bSniperDot = false;
		}

		bool Choking() const
		{
			int iChoked = 0;
			for (int i = 0; i < m_iChokeCount; i++)
				iChoked += m_aChoke[i] > 0 ? 1 : 0;
			return iChoked >= kChokeEvidence;
		}

		bool YawOpen() const { return !m_bManualYaw && m_tLast.m_flSpeed <= kMovingSpeed && Choking(); }
		bool PitchOpen() const { return !m_bManualPitch && !m_bSniperDot && IsFakePitch(m_tLast.m_flEyePitch); }

		Decision_t Resolve(float flViewerYaw, bool bResolveYaw, bool bResolvePitch) const
		{
			Decision_t tOut = {};
			tOut.m_eYaw = static_cast<EYawGuess>(m_iYawGuess);
			tOut.m_ePitch = static_cast<EPitchGuess>(m_iPitchGuess);
			tOut.m_flPitch = m_tLast.m_flEyePitch;
			tOut.m_flFeetYaw = NormalizeYaw(m_tLast.m_flEyeYaw);

			if (m_bSniperDot)
			{
				tOut.m_bPitch = true;
				tOut.m_flPitch = std::clamp(m_flSniperDotPitch, -89.f, 89.f);
			}
			else if (m_bManualPitch || m_bManualPitchInverse)
			{
				tOut.m_bPitch = true;
				tOut.m_flPitch = std::clamp(m_bManualPitchInverse ? -m_tLast.m_flEyePitch : m_flManualPitch, -89.f, 89.f);
			}
			else if (bResolvePitch && PitchOpen())
			{
				const float flSide = m_tLast.m_flEyePitch > 0.f ? 89.f : -89.f;
				tOut.m_bPitch = true;
				tOut.m_bPitchOpen = true;
				tOut.m_flPitch = tOut.m_ePitch == EPitchGuess::Flipped ? -flSide : (tOut.m_ePitch == EPitchGuess::Matching ? flSide : 0.f);
			}

			if (m_bManualYaw)
			{
				tOut.m_bFeet = true;
				tOut.m_flFeetYaw = NormalizeYaw((m_bManualYawViewer ? flViewerYaw : m_tLast.m_flEyeYaw) + m_flManualYawOffset);
			}
			else if (bResolveYaw && YawOpen())
			{
				tOut.m_bYawOpen = true;
				if (tOut.m_eYaw != EYawGuess::Natural)
				{
					tOut.m_bFeet = true;
					tOut.m_flFeetYaw = GuessFeetYaw(tOut.m_eYaw, m_tLast.m_flEyeYaw, flViewerYaw);
				}
			}
			return tOut;
		}

		void Result(const Decision_t& tShot, bool bHit)
		{
			if (bHit)
			{
				if (tShot.m_bPitchOpen)
					Confirm(m_aPitchScore, m_iPitchGuess, m_bPitchLocked, m_iPitchStrikes, static_cast<int>(tShot.m_ePitch));
				if (tShot.m_bYawOpen)
					Confirm(m_aYawScore, m_iYawGuess, m_bYawLocked, m_iYawStrikes, static_cast<int>(tShot.m_eYaw));
				return;
			}

			if (tShot.m_bPitchOpen)
			{
				if (static_cast<int>(tShot.m_ePitch) != m_iPitchGuess)
					return;
				if (!Reject(m_aPitchScore, m_iPitchGuess, m_bPitchLocked, m_iPitchStrikes))
					return;
				if (tShot.m_bYawOpen && !RoundComplete(m_aPitchScore))
					return;
			}

			if (tShot.m_bYawOpen && static_cast<int>(tShot.m_eYaw) == m_iYawGuess)
				Reject(m_aYawScore, m_iYawGuess, m_bYawLocked, m_iYawStrikes);
		}

		bool HintAttacker()
		{
			if (!YawOpen() || m_bYawLocked)
				return false;
			m_iYawGuess = static_cast<int>(EYawGuess::ViewerFacing);
			return true;
		}

	private:
		template <size_t N> static void Confirm(std::array<int, N>& aScore, int& iGuess, bool& bLocked, int& iStrikes, int iHitGuess)
		{
			aScore[iHitGuess] = std::min(aScore[iHitGuess] + 2, kScoreLimit);
			iGuess = iHitGuess;
			bLocked = true;
			iStrikes = 0;
		}

		template <size_t N> static bool Reject(std::array<int, N>& aScore, int& iGuess, bool& bLocked, int& iStrikes)
		{
			if (bLocked)
			{
				if (++iStrikes < 2)
					return false;
				bLocked = false;
			}
			iStrikes = 0;
			aScore[iGuess] = std::max(aScore[iGuess] - 1, -kScoreLimit);

			int iBest = iGuess;
			int iBestScore = -kScoreLimit - 1;
			for (int iStep = 1; iStep < static_cast<int>(N); iStep++)
			{
				const int iCandidate = (iGuess + iStep) % static_cast<int>(N);
				if (aScore[iCandidate] > iBestScore)
				{
					iBest = iCandidate;
					iBestScore = aScore[iCandidate];
				}
			}
			iGuess = iBest;
			return true;
		}

		template <size_t N> static bool RoundComplete(const std::array<int, N>& aScore)
		{
			return std::all_of(aScore.begin(), aScore.end(), [&](int iValue) { return iValue == aScore.front(); });
		}
	};
}
