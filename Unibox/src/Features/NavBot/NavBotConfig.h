#pragma once
#include "../../SDK/SDK.h"

struct NavBotClassConfig_t
{
	float m_flMinFullDanger = 0.f;
	float m_flMinSlightDanger = 0.f;
	float m_flMax = 0.f;
	bool m_bPreferFar = false;

	float m_flPreferredRange = 420.f;
	float m_flEnemyHazardRadius = 320.f;
	float m_flBaseRetreatHp = 0.42f;
	float m_flLeadBase = 0.18f;
	float m_flAheadDistance = 80.f;
	float m_flSideDistance = 90.f;
	float m_flRepathInterval = 0.45f;
	float m_flRangeWeight = 1.5f;
	float m_flAnchorWeight = 0.85f;
	float m_flTravelWeight = 0.14f;
	float m_flHazardWeight = 0.10f;
	float m_flCoverWeight = 0.55f;
	float m_flHighGroundWeight = 0.f;
	bool m_bPreferAhead = true;
	bool m_bPreferSightline = true;
	bool m_bPreferBackstab = false;
	bool m_bIgnoreLowSentries = false;
};

struct NavBotPersonality_t
{
	float m_flRetreatHpMult = 1.f;
	float m_flRangeScale = 1.f;
	float m_flHazardScale = 1.f;
	float m_flEscapeScoreScale = 1.f;
	float m_flStalkScoreBonus = 0.f;
	float m_flCoverScale = 1.f;
	int m_iOutnumberTolerance = 2;
	bool m_bIgnoreMediumDangerUnlessCritical = false;
};

namespace NavBotConfig
{
	inline constexpr NavBotClassConfig_t CONFIG_SCOUT = {
		90.f, 260.f, 650.f, false,
		220.f, 210.f, 0.44f, 0.13f, 65.f, 115.f, 0.35f,
		1.7f, 0.90f, 0.12f, 0.10f, 0.45f, 0.4f, true, true, false, false
	};

	inline constexpr NavBotClassConfig_t CONFIG_SOLDIER = {
		200.f, 440.f, 1100.f, false,
		440.f, 280.f, 0.35f, 0.21f, 110.f, 100.f, 0.45f,
		1.5f, 0.85f, 0.13f, 0.08f, 0.45f, 1.8f, true, true, false, true
	};

	inline constexpr NavBotClassConfig_t CONFIG_PYRO = {
		40.f, 150.f, 380.f, false,
		125.f, 120.f, 0.32f, 0.12f, 75.f, 55.f, 0.30f,
		2.5f, 1.05f, 0.10f, 0.07f, 0.25f, 0.f, true, true, false, false
	};

	inline constexpr NavBotClassConfig_t CONFIG_DEMOMAN = {
		230.f, 500.f, 1150.f, false,
		520.f, 290.f, 0.38f, 0.23f, 120.f, 125.f, 0.45f,
		1.5f, 0.85f, 0.13f, 0.09f, 0.65f, 1.5f, true, true, false, true
	};

	inline constexpr NavBotClassConfig_t CONFIG_DEMOKNIGHT = {
		40.f, 140.f, 380.f, false,
		110.f, 110.f, 0.28f, 0.12f, 70.f, 50.f, 0.28f,
		2.6f, 1.10f, 0.10f, 0.06f, 0.20f, 0.f, true, true, false, false
	};

	inline constexpr NavBotClassConfig_t CONFIG_HEAVY = {
		100.f, 300.f, 760.f, false,
		280.f, 180.f, 0.28f, 0.16f, 75.f, 70.f, 0.45f,
		1.7f, 0.90f, 0.16f, 0.06f, 0.30f, 0.4f, true, true, false, true
	};

	inline constexpr NavBotClassConfig_t CONFIG_ENGINEER = {
		200.f, 450.f, 1100.f, false,
		400.f, 300.f, 0.52f, 0.16f, 55.f, 100.f, 0.50f,
		1.5f, 0.85f, 0.15f, 0.12f, 0.80f, 0.4f, true, true, false, false
	};

	inline constexpr NavBotClassConfig_t CONFIG_GUNSLINGER_ENGINEER = {
		100.f, 280.f, 720.f, false,
		250.f, 220.f, 0.38f, 0.15f, 65.f, 95.f, 0.40f,
		1.7f, 0.90f, 0.13f, 0.09f, 0.45f, 0.3f, true, true, false, false
	};

	inline constexpr NavBotClassConfig_t CONFIG_MEDIC = {
		260.f, 520.f, 1050.f, true,
		500.f, 420.f, 0.58f, 0.17f, 40.f, 130.f, 0.50f,
		1.4f, 0.75f, 0.14f, 0.18f, 1.25f, 0.3f, false, false, false, false
	};

	inline constexpr NavBotClassConfig_t CONFIG_SNIPER = {
		520.f, 900.f, 2800.f, true,
		1250.f, 520.f, 0.65f, 0.32f, 160.f, 160.f, 0.85f,
		1.1f, 0.65f, 0.10f, 0.14f, 0.45f, 2.0f, true, true, false, false
	};

	inline constexpr NavBotClassConfig_t CONFIG_HUNTSMAN = {
		260.f, 540.f, 1350.f, false,
		600.f, 360.f, 0.48f, 0.25f, 120.f, 130.f, 0.55f,
		1.3f, 0.80f, 0.12f, 0.11f, 0.65f, 1.2f, true, true, false, false
	};

	inline constexpr NavBotClassConfig_t CONFIG_SPY = {
		35.f, 130.f, 420.f, false,
		95.f, 95.f, 0.42f, 0.13f, -75.f, 60.f, 0.25f,
		2.3f, 1.15f, 0.10f, 0.08f, 0.50f, 0.f, false, false, true, false
	};

	inline constexpr NavBotClassConfig_t CONFIG_SHORT_RANGE = CONFIG_SCOUT;
	inline constexpr NavBotClassConfig_t CONFIG_MID_RANGE = CONFIG_SOLDIER;
	inline constexpr NavBotClassConfig_t CONFIG_LONG_RANGE = CONFIG_SNIPER;

	NavBotClassConfig_t Select(CTFPlayer* pLocal);
	NavBotPersonality_t GetPersonality();
	bool IsStealthedSpy(CTFPlayer* pLocal);
}
