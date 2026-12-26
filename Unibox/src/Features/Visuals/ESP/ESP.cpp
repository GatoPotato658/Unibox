#include "ESP.h"
#include "../../../Utils/Profiler/Profiler.h"

#include "../Groups/Groups.h"
#include "../../Players/PlayerUtils.h"
#include "../PlayerConditions/PlayerConditions.h"
#include "../../Spectate/Spectate.h"
#include "../../Simulation/MovementSimulation/MovementSimulation.h"
#include "../../Simulation/ProjectileSimulation/ProjectileSimulation.h"
#include "../../ImGui/IndicatorPanel.h"
#include "../../ImGui/Render.h"
#include "../../Aimbot/AimbotProjectile/ProjProfiler.h"
#include "../../Aimbot/AimbotGlobal/AimbotGlobal.h"
#include <cstdarg>
#ifndef TEXTMODE
#include <wrl/client.h>
#include <cstring>
#include <mutex>
#endif

static inline std::string ESPFormat(const char* sFmt, ...)
{
	char sBuf[192];
	va_list args;
	va_start(args, sFmt);
	const int n = vsnprintf(sBuf, sizeof(sBuf), sFmt, args);
	va_end(args);
	if (n <= 0)
		return "";
	return std::string(sBuf, std::min(n, int(sizeof(sBuf)) - 1));
}

static inline int GetTextEdge(int iPosition)
{
	switch (EESPPosition(iPosition))
	{
	case EESPPosition::Right: return ALIGN_TOPRIGHT;
	case EESPPosition::Bottom: return ALIGN_BOTTOM;
	case EESPPosition::Left: return ALIGN_TOPLEFT;
	case EESPPosition::BottomRight: return ALIGN_BOTTOMRIGHT;
	case EESPPosition::BottomLeft: return ALIGN_BOTTOMLEFT;
	}
	return ALIGN_TOP;
}

static inline int GetBarEdge(int iPosition)
{
	switch (EESPPosition(iPosition))
	{
	case EESPPosition::Top: return ALIGN_TOP;
	case EESPPosition::Right: return ALIGN_RIGHT;
	case EESPPosition::Left: return ALIGN_LEFT;
	}
	return ALIGN_BOTTOM;
}

static inline int GetAttachedTextEdge(int iPosition, int iBarPosition, int iFallbackPosition, EESPBar eBarType, EESPBar& eAttachBar)
{
	if (iPosition == int(EESPPosition::OnBar))
	{
		if (iBarPosition < 0)
		{
			eAttachBar = EESPBar::None;
			return GetTextEdge(iFallbackPosition);
		}
		eAttachBar = eBarType;
		return GetBarEdge(iBarPosition);
	}
	eAttachBar = EESPBar::None;
	return GetTextEdge(iPosition);
}

static inline int GetIconEdge(int iPosition)
{
	return iPosition == int(EESPPosition::Top) ? ALIGN_TOP : ALIGN_BOTTOM;
}

static inline Color_t GetESPColor(const Color_t& tCustom, const Color_t& tFallback)
{
	return tCustom.a ? tCustom : tFallback;
}

static inline void AddESPNameText(std::vector<Text_t>& vText, int iMode, std::string sText, const Group_t* pGroup, const Color_t& tFallback)
{
	const auto& tColors = pGroup->m_tESP.Colors;
	const bool bBackground = pGroup->m_tESP.Draw & ESPEnum::NameBackground;
	Text_t& tText = vText.emplace_back(iMode, std::move(sText), GetESPColor(tColors.Name, tFallback), Vars::Menu::Theme::Background.Value, bBackground ? pGroup->m_tESP.BackgroundOpacity : byte(0));
	if (bBackground)
		tText.m_tBackground = tColors.NameBackground;
}

static inline void SetESPHealthBarColors(Bar_t& tBar, const ESPColors_t& tColors)
{
	const auto& tLow = Vars::Colors::IndicatorBad.Value;
	const auto& tHigh = Vars::Colors::IndicatorGood.Value;
	tBar.m_bGradient = tColors.HealthBarGradient;
	if (tBar.m_bGradient)
	{
		tBar.m_tColor = GetESPColor(tColors.HealthBar, tLow);
		tBar.m_tColorEnd = GetESPColor(tColors.HealthBarEnd, tHigh);
	}
	else
	{
		tBar.m_tColor = tColors.HealthBar.a
			? tColors.HealthBar
			: tLow.Lerp(tHigh, std::clamp(tBar.m_flPercent, 0.f, 1.f), LerpEnum::HSV);
		tBar.m_tColorEnd = { 255, 255, 255, 0 };
	}
	tBar.m_tOverfill = GetESPColor(tColors.HealthBarOverheal, Vars::Colors::IndicatorMisc.Value);
	tBar.m_tBackground = GetESPColor(tColors.HealthBarBackground, Color_t(0, 0, 0, 120));
	tBar.m_tDamage = GetESPColor(tColors.HealthBarDamage, tBar.m_tDamage);
}

static inline bool GetDistanceThing(Vector vTargetPos, Vector vLocalPos, const Group_t* pGroup, float& flOut)
{
	const Vec3 vDelta = vTargetPos - vLocalPos;
	const float flDistance = vDelta.Length();
	if (flDistance < pGroup->m_tESP.Start || flDistance > pGroup->m_tESP.End) 
		return false;

	flOut = pGroup->m_tColor.a;
	if (pGroup->m_tESP.SmoothAlpha)
	{
		flOut = Math::RemapVal(flDistance, pGroup->m_tESP.End - 256.f, pGroup->m_tESP.End, flOut, 0.f);
		if (pGroup->m_tESP.Start)
			flOut = Math::RemapVal(flDistance, pGroup->m_tESP.Start + 256.f, pGroup->m_tESP.Start, flOut, 0.f);
	}
	flOut /= 255.f;
	return true;
}

struct ConditionLabel_t
{
	ETFCond m_eFirst;
	ETFCond m_eSecond;
	const char* m_sName;
};

static constexpr ConditionLabel_t s_aBuffLabels[] = {
	{ TF_COND_SODAPOPPER_HYPE, TF_COND_SODAPOPPER_HYPE, "Hype" },
	{ TF_COND_SNIPERCHARGE_RAGE_BUFF, TF_COND_SNIPERCHARGE_RAGE_BUFF, "Focus" },
	{ TF_COND_SPEED_BOOST, TF_COND_HALLOWEEN_SPEED_BOOST, "Speed" },
	{ TF_COND_STEALTHED_USER_BUFF, TF_COND_STEALTHED_USER_BUFF, "Stealth spell" },
};

static constexpr ConditionLabel_t s_aDebuffLabels[] = {
	{ TF_COND_GAS, TF_COND_GAS, "Gas" },
	{ TF_COND_HEALING_DEBUFF, TF_COND_MEDIGUN_DEBUFF, "Heal debuff" },
	{ TF_COND_PLAGUE, TF_COND_PLAGUE, "Plagued" },
	{ TF_COND_SAPPED, TF_COND_SAPPED, "Sapped" },
	{ TF_COND_CANNOT_SWITCH_FROM_MELEE, TF_COND_CANNOT_SWITCH_FROM_MELEE, "Melee only" },
	{ TF_COND_MVM_BOT_STUN_RADIOWAVE, TF_COND_MVM_BOT_STUN_RADIOWAVE, "Radiowaved" },
	{ TF_COND_REPROGRAMMED, TF_COND_REPROGRAMMED, "Reprogrammed" },
};

static constexpr ConditionLabel_t s_aFlagLabels[] = {
	{ TF_COND_BLASTJUMPING, TF_COND_BLASTJUMPING, "Blast jump" },
	{ TF_COND_PARACHUTE_ACTIVE, TF_COND_PARACHUTE_DEPLOYED, "Parachute" },
	{ TF_COND_ROCKETPACK, TF_COND_ROCKETPACK, "Jetpack" },
	{ TF_COND_GRAPPLINGHOOK, TF_COND_GRAPPLINGHOOK_LATCHED, "Grapple" },
	{ TF_COND_KNOCKED_INTO_AIR, TF_COND_KNOCKED_INTO_AIR, "Launched" },
	{ TF_COND_AIR_CURRENT, TF_COND_AIR_CURRENT, "Airblasted" },
	{ TF_COND_SELECTED_TO_TELEPORT, TF_COND_SELECTED_TO_TELEPORT, "Teleporting" },
	{ TF_COND_TELEPORTED, TF_COND_TELEPORTED, "Teleported" },
	{ TF_COND_DISGUISING, TF_COND_DISGUISING, "Disguising" },
	{ TF_COND_HALLOWEEN_GIANT, TF_COND_HALLOWEEN_GIANT, "Giant" },
	{ TF_COND_HALLOWEEN_TINY, TF_COND_HALLOWEEN_TINY, "Tiny" },
	{ TF_COND_BALLOON_HEAD, TF_COND_BALLOON_HEAD, "Big head" },
	{ TF_COND_HALLOWEEN_BOMB_HEAD, TF_COND_HALLOWEEN_BOMB_HEAD, "Bomb head" },
	{ TF_COND_HALLOWEEN_KART, TF_COND_HALLOWEEN_KART, "Kart" },
	{ TF_COND_HALLOWEEN_THRILLER, TF_COND_HALLOWEEN_THRILLER, "Thriller" },
	{ TF_COND_HALLOWEEN_GHOST_MODE, TF_COND_HALLOWEEN_GHOST_MODE, "Ghost" },
	{ TF_COND_SWIMMING_CURSE, TF_COND_SWIMMING_CURSE, "Swimming" },
};

static inline void StorePlayer(CTFPlayer* pPlayer, CTFPlayer* pLocal, const Group_t* pGroup, std::unordered_map<CBaseEntity*, std::shared_ptr<PlayerCache_t>>& mCache)
{
	int iIndex = pPlayer->entindex();

	if (int iObserverMode = pLocal->m_iObserverMode(); iObserverMode == OBS_MODE_FIRSTPERSON || iObserverMode == OBS_MODE_THIRDPERSON
		? iObserverMode == OBS_MODE_FIRSTPERSON && pLocal->m_hObserverTarget().GetEntryIndex() == iIndex
		: !I::Input->CAM_IsThirdPerson() && iIndex == I::EngineClient->GetLocalPlayer())
		return;

	auto pWeapon = pPlayer->m_hActiveWeapon()->As<CTFWeaponBase>();
	auto pResource = H::Entities.GetResource();
	bool bLocal = pPlayer->entindex() == I::EngineClient->GetLocalPlayer();
	int iClassNum = pPlayer->m_iClass();

	float flAlpha;
	if (!GetDistanceThing(pPlayer->m_vecOrigin(), pLocal->m_vecOrigin(), pGroup, flAlpha)) 
		return;

	PlayerConditionState_t tConditions = {};
	if (pGroup->m_tESP.Draw & (ESPEnum::Buffs | ESPEnum::Debuffs | ESPEnum::Flags))
	{
		uint8_t uConditionGroups = 0;
		if (pGroup->m_tESP.Draw & ESPEnum::Buffs)
			uConditionGroups |= PLAYER_CONDITION_BUFFS;
		if (pGroup->m_tESP.Draw & ESPEnum::Debuffs)
			uConditionGroups |= PLAYER_CONDITION_DEBUFFS;
		if (pGroup->m_tESP.Draw & ESPEnum::Flags)
			uConditionGroups |= PLAYER_CONDITION_FLAGS;
		tConditions = CPlayerConditions::Evaluate(pPlayer, uConditionGroups);
	}

	auto spCache = std::make_shared<PlayerCache_t>();
	mCache[pPlayer] = spCache;
	PlayerCache_t& tCache = *spCache;
	tCache.m_flAlpha = flAlpha;
	const Color_t tBaseColor = F::Groups.GetColor(pPlayer, pGroup).Alpha(255);
	tCache.m_bBox = pGroup->m_tESP.Draw & ESPEnum::Box;
	tCache.m_iBoxStyle = pGroup->m_tESP.BoxStyle;
	tCache.m_bBones = pGroup->m_tESP.Draw & ESPEnum::Bones;
	const auto& tPos = pGroup->m_tESP.Positions;
	const auto& tColors = pGroup->m_tESP.Colors;
	tCache.m_tBoxColor = GetESPColor(tColors.Box, tBaseColor);
	tCache.m_tBoneColor = GetESPColor(tColors.Bones, tBaseColor);

	if (pGroup->m_tESP.Draw & ESPEnum::Distance && !bLocal)
	{
		Vec3 vDelta = pPlayer->m_vecOrigin() - pLocal->m_vecOrigin();
		tCache.m_vText.emplace_back(GetTextEdge(tPos.Distance), ESPFormat("[%.0fM]", vDelta.Length2D() / 41), GetESPColor(tColors.Distance, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
	}

	if (pResource)
	{
		if (pGroup->m_tESP.Draw & ESPEnum::Name)
			AddESPNameText(tCache.m_vText, GetTextEdge(tPos.Name), F::PlayerUtils.GetPlayerName(iIndex, pResource->GetName(iIndex)), pGroup, Vars::Menu::Theme::Active.Value);

		if (pGroup->m_tESP.Draw & (ESPEnum::Labels | ESPEnum::Priority) && !pResource->IsFakePlayer(iIndex))
		{
			uint32_t uAccountID = pResource->m_iAccountID(iIndex);

			if (pGroup->m_tESP.Draw & ESPEnum::Priority)
			{
				if (auto pTag = F::PlayerUtils.GetSignificantTag(uAccountID, 1))
				{
					const Color_t tPriorityColor = GetESPColor(tColors.Priority, pTag->m_tColor);
					tCache.m_vText.emplace_back(GetTextEdge(tPos.Priority), pTag->m_sName, tPriorityColor, tPriorityColor.IsColorDark() ? Color_t(255, 255, 255) : Color_t(0, 0, 0), 255);
				}
			}

			if (pGroup->m_tESP.Draw & ESPEnum::Labels)
			{
				static thread_local std::vector<std::tuple<std::string, Color_t, int>> vTags;
				vTags.clear();
				for (auto& iID : F::PlayerUtils.GetPlayerTags(uAccountID))
				{
					auto pTag = F::PlayerUtils.GetTag(iID);
					if (pTag && pTag->m_bLabel)
						vTags.emplace_back(pTag->m_sName, pTag->m_tColor, pTag->m_iPriority);
				}
				if (H::Entities.IsFriend(uAccountID))
				{
					auto pTag = &F::PlayerUtils.m_vTags[F::PlayerUtils.TagToIndex(FRIEND_TAG)];
					if (pTag->m_bLabel)
						vTags.emplace_back(pTag->m_sName, pTag->m_tColor, pTag->m_iPriority);
				}
				if (auto iParty = H::Entities.GetParty(uAccountID))
				{
					auto pTag = &F::PlayerUtils.m_vTags[F::PlayerUtils.TagToIndex(PARTY_TAG)];
					if (int iPartyCount = H::Entities.GetPartyCount() + 1; pTag->m_bLabel)
					{
						if (!--iParty)
							vTags.emplace_back(pTag->m_sName, pTag->m_tColor, pTag->m_iPriority);
						else
							vTags.emplace_back(ESPFormat("%s: %d", pTag->m_sName.c_str(), iParty), pTag->m_tColor.HueShift(iParty * 360.f / iPartyCount), pTag->m_iPriority);
					}
				}
				if (H::Entities.IsF2P(uAccountID))
				{
					auto pTag = &F::PlayerUtils.m_vTags[F::PlayerUtils.TagToIndex(F2P_TAG)];
					if (pTag->m_bLabel)
						vTags.emplace_back(pTag->m_sName, pTag->m_tColor, pTag->m_iPriority);
				}

				if (!vTags.empty())
				{
					std::sort(vTags.begin(), vTags.end(), [&](const auto a, const auto b) -> bool
					{
						if (std::get<2>(a) != std::get<2>(b))
							return std::get<2>(a) > std::get<2>(b);

						return std::get<0>(a) < std::get<0>(b);
					});

					for (auto& [sName, tColor, _] : vTags)
					{
						const Color_t tLabelColor = GetESPColor(tColors.Labels, tColor);
						tCache.m_vText.emplace_back(GetTextEdge(tPos.Labels), sName, tLabelColor, tLabelColor.IsColorDark() ? Color_t(255, 255, 255) : Color_t(0, 0, 0));
					}
				}
			}
		}
	}

	float flHealth = pPlayer->m_iHealth(), flMaxHealth = pPlayer->GetMaxHealth();
	if (pGroup->m_tESP.Draw & ESPEnum::HealthBar)
	{
		tCache.m_flHealth = flHealth > flMaxHealth
			? 1.f + std::clamp((flHealth - flMaxHealth) / (floorf(flMaxHealth / 10.f) * 5), 0.f, 1.f)
			: std::clamp(flHealth / flMaxHealth, 0.f, 1.f);
			
		Bar_t& tBar = tCache.m_vBars.emplace_back();
		tBar.m_iMode = GetBarEdge(tPos.HealthBar);
		tBar.m_flPercent = tCache.m_flHealth;
		SetESPHealthBarColors(tBar, tColors);
		tBar.m_bSmooth = true;
		tBar.m_eType = EESPBar::Health;
	}
	if (pGroup->m_tESP.Draw & ESPEnum::HealthText)
	{
		EESPBar eAttachBar = EESPBar::None;
		const int iMode = GetAttachedTextEdge(tPos.HealthText, (pGroup->m_tESP.Draw & ESPEnum::HealthBar) ? tPos.HealthBar : -1, int(EESPPosition::Left), EESPBar::Health, eAttachBar);
		tCache.m_vText.emplace_back(iMode, ESPFormat("%.0f", flHealth), GetESPColor(tColors.HealthText, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value, byte(0), eAttachBar);
	}

	if (pGroup->m_tESP.Draw & (ESPEnum::UberBar | ESPEnum::UberText) && iClassNum == TF_CLASS_MEDIC)
	{
		auto pMediGun = pPlayer->GetWeaponFromSlot(SLOT_SECONDARY);
		if (pMediGun && pMediGun->GetClassID() == ETFClassID::CWeaponMedigun)
		{
			float flUber = std::clamp(pMediGun->As<CWeaponMedigun>()->m_flChargeLevel(), 0.f, 1.f);
			if (pGroup->m_tESP.Draw & ESPEnum::UberBar)
			{
				Bar_t& bar = tCache.m_vBars.emplace_back();
				bar.m_iMode = GetBarEdge(tPos.UberBar);
				bar.m_flPercent = flUber;
				bar.m_tColor = GetESPColor(tColors.UberBar, Vars::Colors::IndicatorMisc.Value);
				bar.m_tBackground = GetESPColor(tColors.UberBarBackground, Color_t(0, 0, 0, 120));
				bar.m_bSmooth = false;
				bar.m_eType = EESPBar::Uber;
			}
			if (pGroup->m_tESP.Draw & ESPEnum::UberText)
			{
				EESPBar eAttachBar = EESPBar::None;
				const int iMode = GetAttachedTextEdge(tPos.UberText, (pGroup->m_tESP.Draw & ESPEnum::UberBar) ? tPos.UberBar : -1, int(EESPPosition::BottomRight), EESPBar::Uber, eAttachBar);
				tCache.m_vText.emplace_back(iMode, ESPFormat("%.0f%%", flUber * 100), GetESPColor(tColors.UberText, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value, byte(0), eAttachBar);
			}
		}
	}

	if (pGroup->m_tESP.Draw & ESPEnum::ClassIcon)
	{
		tCache.m_iClassIcon = iClassNum;
		tCache.m_iClassIconMode = GetIconEdge(tPos.ClassIcon);
	}
	if (pGroup->m_tESP.Draw & ESPEnum::ClassText)
		tCache.m_vText.emplace_back(GetTextEdge(tPos.ClassText), SDK::GetClassByIndex(iClassNum, false), GetESPColor(tColors.ClassText, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

	if (pGroup->m_tESP.Draw & ESPEnum::WeaponIcon && pWeapon)
	{
		tCache.m_pWeaponIcon = pWeapon->GetWeaponIcon();
		tCache.m_iWeaponIconMode = GetIconEdge(tPos.WeaponIcon);
	}
	if (pGroup->m_tESP.Draw & ESPEnum::WeaponText && pWeapon)
		tCache.m_vText.emplace_back(GetTextEdge(tPos.WeaponText), SDK::ConvertWideToUTF8(pWeapon->GetWeaponName()), GetESPColor(tColors.WeaponText, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

	if (tCache.m_iClassIcon)
		tCache.m_vBadges.emplace_back(EESPBadge::Class, tCache.m_iClassIconMode, GetClassIconTexture(tCache.m_iClassIcon), GetESPColor(tColors.ClassIcon, Color_t(255, 255, 255, 255)), 18.f, 18.f);
	if (const CHudTexture* pIcon = tCache.m_pWeaponIcon)
	{
		if (pIcon->bRenderUsingFont && pIcon->hFont)
		{
			const unsigned char ucChar = (unsigned char)pIcon->cCharacterInFont;
			int iA = 0, iB = 0, iC = 0;
			I::MatSystemSurface->GetCharABCwide(pIcon->hFont, ucChar, iA, iB, iC);
			const float flW = pIcon->Width() > 0 ? float(pIcon->Width()) : float(std::max(iB, 1));
			const float flH = pIcon->Height() > 0 ? float(pIcon->Height()) : float(std::max(I::MatSystemSurface->GetFontTall(pIcon->hFont), 1));
			tCache.m_vBadges.emplace_back(EESPBadge::Weapon, tCache.m_iWeaponIconMode, ESPFormat("#font:%u:%u", (unsigned)pIcon->hFont, (unsigned)ucChar),
				GetESPColor(tColors.WeaponIcon, Vars::Menu::Theme::Active.Value), flW, flH);
		}
		else if (pIcon->szTextureFile[0])
			tCache.m_vBadges.emplace_back(EESPBadge::Weapon, tCache.m_iWeaponIconMode, pIcon->szTextureFile, GetESPColor(tColors.WeaponIcon, Vars::Menu::Theme::Active.Value),
				float(std::max(pIcon->Width(), 1)), float(std::max(pIcon->Height(), 1)),
				pIcon->texCoords[0], pIcon->texCoords[1], pIcon->texCoords[2], pIcon->texCoords[3]);
	}

	if (pGroup->m_tESP.Draw & ESPEnum::LagCompensation && !pPlayer->IsDormant() && !bLocal)
	{
		if (H::Entities.GetLagCompensation(iIndex))
			tCache.m_vText.emplace_back(GetTextEdge(tPos.LagComp), "Lagcomp", GetESPColor(tColors.LagComp, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Ping && pResource && !bLocal)
	{
		int iPing = pResource->m_iPing(iIndex);
		if (iPing && (iPing >= 200 || iPing <= 5))
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Ping), ESPFormat("%dMS", iPing), GetESPColor(tColors.Ping, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
	}

	if (pGroup->m_tESP.Draw & ESPEnum::KDR && pResource && !bLocal)
	{
		int iKills = pResource->m_iScore(iIndex), iDeaths = pResource->m_iDeaths(iIndex);
		if (iKills >= 20)
		{
			int iKDR = iKills / std::max(iDeaths, 1);
			if (iKDR >= 10)
				tCache.m_vText.emplace_back(GetTextEdge(tPos.KDR), ESPFormat("High KD [%d / %d]", iKills, iDeaths), GetESPColor(tColors.KDR, Vars::Colors::IndicatorTextMid.Value), Vars::Menu::Theme::Background.Value);
		}
	}

	if (pGroup->m_tESP.Draw & ESPEnum::ThatsHowMafiaWorks && pResource && !bLocal)
	{
		int iKills = pResource->m_iScore(iIndex);
		int iDeaths = pResource->m_iDeaths(iIndex);
		int iDamage = pResource->m_iDamage(iIndex);

		int iLevel = 1;
		if (iKills >= 30 && iDamage >= 10000) iLevel = 6;
		else if (iKills >= 20 && iDamage >= 5000) iLevel = 5;
		else if (iKills >= 15 && iDamage >= 3000) iLevel = 4;
		else if (iKills >= 10 && iDamage >= 2000) iLevel = 3;
		else if (iKills >= 5 && iDamage >= 500) iLevel = 2;

		std::string sTitle;
		Color_t tTitleColor;
		switch (iLevel)
		{
		case 1:
			sTitle = "Lv.1 Crook";
				tTitleColor = Color_t(150, 150, 150, 255);
			break;
		case 2:
			sTitle = "Lv.10 Gangster";
				tTitleColor = Color_t(76, 175, 80, 255);
			break;
		case 3:
			sTitle = "Lv.35 Hitman";
				tTitleColor = Color_t(33, 150, 243, 255);
			break;
		case 4:
			sTitle = "Lv.50 Boss";
			tTitleColor = Color_t(156, 39, 176, 255); // Purple
			break;
		case 5:
			sTitle = "Lv.80 Godfather";
				tTitleColor = Color_t(211, 47, 47, 255);
			break;
		case 6:
			sTitle = "Lv.100 BOSS OF ALL BOSSES";
				tTitleColor = Color_t(255, 193, 7, 255);
			break;
		}

		tCache.m_vText.emplace_back(GetTextEdge(tPos.Mafia), sTitle, GetESPColor(tColors.Mafia, tTitleColor), Color_t(0, 0, 0, 200));
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Buffs)
	{
		if (tConditions.m_bInvulnerable)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Uber", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
		else if (tConditions.m_bMegaHeal)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Megaheal", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
		else if (tConditions.m_bPhase)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Bonk", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextMid.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bCrits)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Crits", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
		else if (tConditions.m_bMiniCrits)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Mini-crits", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_eBulletResist == EResistTier::Full)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Bullet+", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
		else if (tConditions.m_eBulletResist == EResistTier::Small)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Bullet", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_eBlastResist == EResistTier::Full)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Blast+", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
		else if (tConditions.m_eBlastResist == EResistTier::Small)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Blast", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_eFireResist == EResistTier::Full)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Fire+", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
		else if (tConditions.m_eFireResist == EResistTier::Small)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Fire", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bOffenseBuff)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Banner", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_eDefenseBuff == EDefenseBuffTier::Normal)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Battalions", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRegenBuff)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Conch", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bRuneStrength)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Strength", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRuneHaste)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Haste", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRuneRegen)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Regen", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRuneResist)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Resistance", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRuneVampire)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Vampire", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRuneReflect)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Reflect", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRunePrecision)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Precision", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRuneAgility)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Agility", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRuneKnockout)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Knockout", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRuneKing)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "King", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRunePlague)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Plague", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bRuneSupernova)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Supernova", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_bPowerupDominant)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Dominant", GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		for (uint8_t i = 0; i < tConditions.m_uSpellCount; i++)
		{
			const char* pSpell = CPlayerConditions::GetSpellName(tConditions.m_aSpells[i]);
			if (!pSpell)
				continue;
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), pSpell, GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		}

		if (tConditions.m_bHeal || tConditions.m_bKingBuffed)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Heal", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextGood.Value), Vars::Menu::Theme::Background.Value);
		else if (tConditions.m_bOverheal)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "HP+", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextGood.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bInvulnerableWearingOff)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Uber fading", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextMid.Value), Vars::Menu::Theme::Background.Value);
		if (tConditions.m_eDefenseBuff == EDefenseBuffTier::High)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), "Mmmph", GetESPColor(tColors.Buffs, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);

		for (const auto& tLabel : s_aBuffLabels)
		{
			if (pPlayer->InCond(tLabel.m_eFirst) || pPlayer->InCond(tLabel.m_eSecond))
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Buffs), tLabel.m_sName, GetESPColor(tColors.Buffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		}
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Debuffs)
	{
		if (tConditions.m_bMarked)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Debuffs), "Marked", GetESPColor(tColors.Debuffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bUrine)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Debuffs), "Jarate", GetESPColor(tColors.Debuffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bMilk)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Debuffs), "Milk", GetESPColor(tColors.Debuffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bStunned)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Debuffs), "Stun", GetESPColor(tColors.Debuffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bBurning)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Debuffs), "Burn", GetESPColor(tColors.Debuffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bBleeding)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Debuffs), "Bleed", GetESPColor(tColors.Debuffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		for (const auto& tLabel : s_aDebuffLabels)
		{
			if (pPlayer->InCond(tLabel.m_eFirst) || pPlayer->InCond(tLabel.m_eSecond))
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Debuffs), tLabel.m_sName, GetESPColor(tColors.Debuffs, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		}
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Flags)
	{
		if (tConditions.m_bFeignDeathReady)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "DR", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		else if (tConditions.m_bFeignDeath)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Feign", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (float flInvis = pPlayer->GetEffectiveInvisibilityLevel())
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), ESPFormat("Invis %.0f%%", flInvis * 100), GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bDisguised)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Disguise", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (tConditions.m_bAiming || tConditions.m_bZoomed)
		{
			switch (pWeapon ? pWeapon->GetWeaponID() : -1)
			{
			case TF_WEAPON_MINIGUN:
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Rev", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
				break;
			case TF_WEAPON_SNIPERRIFLE:
			case TF_WEAPON_SNIPERRIFLE_CLASSIC:
			case TF_WEAPON_SNIPERRIFLE_DECAP:
			{
				if (bLocal)
				{
					tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), ESPFormat("Charging %.0f%%", Math::RemapVal(pWeapon->As<CTFSniperRifle>()->m_flChargedDamage(), 0.f, 150.f, 0.f, 100.f)), GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
					break;
				}
				else
				{
					auto fGetSniperDot = [](CBaseEntity* pEntity) -> CSniperDot*
					{
						for (auto pDot : H::Entities.GetGroup(EntityEnum::SniperDots))
						{
							if (pDot->m_hOwnerEntity().Get() == pEntity)
								return pDot->As<CSniperDot>();
						}
						return nullptr;
					};
					if (CSniperDot* pPlayerDot = fGetSniperDot(pPlayer))
					{
						float flChargeTime = std::max(SDK::AttribHookValue(3.f, "mult_sniper_charge_per_sec", pWeapon), 1.5f);
						tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), ESPFormat("Charging %.0f%%", Math::RemapVal(TICKS_TO_TIME(I::ClientState->m_ClockDriftMgr.m_nServerTick) - pPlayerDot->m_flChargeStartTime() - 0.3f, 0.f, flChargeTime, 0.f, 100.f)), GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
						break;
					}
				}
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Charging", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
				break;
			}
			case TF_WEAPON_COMPOUND_BOW:
				if (bLocal)
				{
					tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), ESPFormat("Charging %.0f%%", Math::RemapVal(TICKS_TO_TIME(I::ClientState->m_ClockDriftMgr.m_nServerTick) - pWeapon->As<CTFPipebombLauncher>()->m_flChargeBeginTime(), 0.f, 1.f, 0.f, 100.f)), GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
					break;
				}
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Charging", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
				break;
			default:
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Charging", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
			}
		}

		if (tConditions.m_bShieldCharge)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Charging", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (Vars::Visuals::Removals::Taunts.Value && tConditions.m_bTaunting)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Taunt", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		for (const auto& tLabel : s_aFlagLabels)
		{
			if (pPlayer->InCond(tLabel.m_eFirst) || pPlayer->InCond(tLabel.m_eSecond))
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), tLabel.m_sName, GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		}

		if (H::Entities.GetModel(iIndex) == FNV1A::Hash32Const("models/bots/demo/bot_sentry_buster.mdl"))
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Sentry buster", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
		if (F::AimbotGlobal.IsSpycrabbing(pPlayer, pLocal))
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Spycrab", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		if (F::AimbotGlobal.IsAfk(pPlayer, pLocal))
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "AFK", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (Vars::Debug::Info.Value && !bLocal)
		{
			int iAverage = TIME_TO_TICKS(F::MoveSim.GetPredictedDelta(pPlayer));
			int iCurrent = H::Entities.GetChoke(iIndex);
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), ESPFormat("Lag %d, %d", iAverage, iCurrent), GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		}
	}
}

static inline void StoreBuilding(CBaseObject* pBuilding, CTFPlayer* pLocal, const Group_t* pGroup, std::unordered_map<CBaseEntity*, std::shared_ptr<PlayerCache_t>>& mCache)
{
	auto pOwner = pBuilding->m_hBuilder().Get();
	int iIndex = pOwner ? pOwner->entindex() : -1;

	bool bIsMini = pBuilding->m_bMiniBuilding();

	float flAlpha;
	if (!GetDistanceThing(pBuilding->m_vecOrigin(), pLocal->m_vecOrigin(), pGroup, flAlpha)) 
		return;

	auto spCache = std::make_shared<PlayerCache_t>();
	mCache[pBuilding] = spCache;
	PlayerCache_t& tCache = *spCache;
	tCache.m_flAlpha = flAlpha;
	const Color_t tBaseColor = F::Groups.GetColor(pOwner ? pOwner : pBuilding, pGroup).Alpha(255);
	tCache.m_bBox = pGroup->m_tESP.Draw & ESPEnum::Box;
	tCache.m_iBoxStyle = pGroup->m_tESP.BoxStyle;
	const auto& tPos = pGroup->m_tESP.Positions;
	const auto& tColors = pGroup->m_tESP.Colors;
	tCache.m_tBoxColor = GetESPColor(tColors.Box, tBaseColor);
	tCache.m_tBoneColor = GetESPColor(tColors.Bones, tBaseColor);

	if (pGroup->m_tESP.Draw & ESPEnum::Distance)
	{
		Vec3 vDelta = pBuilding->m_vecOrigin() - pLocal->m_vecOrigin();
		tCache.m_vText.emplace_back(GetTextEdge(tPos.Distance), ESPFormat("[%.0fM]", vDelta.Length2D() / 41), GetESPColor(tColors.Distance, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Name)
	{
		const char* sName = "Building";
		switch (pBuilding->GetClassID())
		{
		case ETFClassID::CObjectSentrygun: sName = bIsMini ? "Mini-Sentry" : "Sentry"; break;
		case ETFClassID::CObjectDispenser: sName = "Dispenser"; break;
		case ETFClassID::CObjectTeleporter: sName = pBuilding->m_iObjectMode() ? "Teleporter Exit" : "Teleporter Entrance";
		}
		AddESPNameText(tCache.m_vText, GetTextEdge(tPos.Name), sName, pGroup, Vars::Menu::Theme::Active.Value);
	}

	float flHealth = pBuilding->m_iHealth(), flMaxHealth = pBuilding->m_iMaxHealth();
	if (pGroup->m_tESP.Draw & ESPEnum::HealthBar)
	{
		tCache.m_flHealth = std::clamp(flHealth / flMaxHealth, 0.f, 1.f);
		
		Bar_t& tBar = tCache.m_vBars.emplace_back();
		tBar.m_iMode = GetBarEdge(tPos.HealthBar);
		tBar.m_flPercent = tCache.m_flHealth;
		SetESPHealthBarColors(tBar, tColors);
		tBar.m_bSmooth = true;
		tBar.m_eType = EESPBar::Health;
	}
	if (pGroup->m_tESP.Draw & ESPEnum::HealthText)
	{
		EESPBar eAttachBar = EESPBar::None;
		const int iMode = GetAttachedTextEdge(tPos.HealthText, (pGroup->m_tESP.Draw & ESPEnum::HealthBar) ? tPos.HealthBar : -1, int(EESPPosition::Left), EESPBar::Health, eAttachBar);
		tCache.m_vText.emplace_back(iMode, ESPFormat("%.0f", flHealth), GetESPColor(tColors.HealthText, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value, byte(0), eAttachBar);
	}

	if (pGroup->m_tESP.Draw & (ESPEnum::AmmoBars | ESPEnum::AmmoText) && pBuilding->IsSentrygun() && !pBuilding->m_bBuilding())
	{
		int iShells, iMaxShells, iRockets, iMaxRockets; pBuilding->As<CObjectSentrygun>()->GetAmmoCount(iShells, iMaxShells, iRockets, iMaxRockets);

		if (pGroup->m_tESP.Draw & ESPEnum::AmmoBars)
		{
			Bar_t& shellBar = tCache.m_vBars.emplace_back();
			shellBar.m_iMode = GetBarEdge(tPos.AmmoBar);
			shellBar.m_flPercent = float(iShells) / iMaxShells;
			shellBar.m_tColor = GetESPColor(tColors.AmmoBar, Vars::Menu::Theme::Inactive.Value);
			shellBar.m_tBackground = tColors.AmmoBarBackground;
			shellBar.m_bSmooth = false;
			
			if (iMaxRockets)
			{
				Bar_t& rocketBar = tCache.m_vBars.emplace_back();
				rocketBar.m_iMode = GetBarEdge(tPos.AmmoBar);
				rocketBar.m_flPercent = float(iRockets) / iMaxRockets;
				rocketBar.m_tColor = GetESPColor(tColors.RocketBar, Vars::Menu::Theme::Inactive.Value);
				rocketBar.m_tBackground = tColors.AmmoBarBackground;
				rocketBar.m_bSmooth = false;
			}
		}
		if (pGroup->m_tESP.Draw & ESPEnum::AmmoText)
		{
			tCache.m_vText.emplace_back(GetTextEdge(tPos.AmmoText), ESPFormat("%d", iShells), GetESPColor(tColors.AmmoText, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
			if (iMaxRockets)
				tCache.m_vText.back().m_sText += ESPFormat(", %d", iRockets);
		}
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Owner && !pBuilding->m_bWasMapPlaced() && pOwner)
	{
		if (auto pResource = H::Entities.GetResource(); pResource)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Owner), F::PlayerUtils.GetPlayerName(iIndex, pResource->GetName(iIndex)), GetESPColor(tColors.Owner, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Level && !bIsMini)
		tCache.m_vText.emplace_back(GetTextEdge(tPos.Level), ESPFormat("Level %d", pBuilding->m_iUpgradeLevel()), GetESPColor(tColors.Level, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

	if (pGroup->m_tESP.Draw & ESPEnum::Flags)
	{
		if (!pBuilding->IsDormant() && pBuilding->m_bBuilding())
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), ESPFormat("%.0f%%", pBuilding->m_flPercentageConstructed() * 100), GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);

		if (pBuilding->IsSentrygun() && pBuilding->As<CObjectSentrygun>()->m_bPlayerControlled())
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Wrangled", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);

		if (pBuilding->m_bHasSapper())
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Sapped", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		else if (pBuilding->m_bDisabled())
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Disabled", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
	}
}

static inline const char* GetProjectileName(CBaseEntity* pProjectile)
{
	const char* sReturn = "Projectile";
	switch (pProjectile->GetClassID())
	{
	case ETFClassID::CTFWeaponBaseMerasmusGrenade: sReturn = "Bomb"; break;
	case ETFClassID::CTFGrenadePipebombProjectile: sReturn = pProjectile->As<CTFGrenadePipebombProjectile>()->HasStickyEffects() ? "Sticky" : "Pipe"; break;
	case ETFClassID::CTFStunBall: sReturn = "Baseball"; break;
	case ETFClassID::CTFBall_Ornament: sReturn = "Bauble"; break;
	case ETFClassID::CTFProjectile_Jar: sReturn = "Jarate"; break;
	case ETFClassID::CTFProjectile_Cleaver: sReturn = "Cleaver"; break;
	case ETFClassID::CTFProjectile_JarGas: sReturn = "Gas"; break;
	case ETFClassID::CTFProjectile_JarMilk:
	case ETFClassID::CTFProjectile_ThrowableBreadMonster: sReturn = "Milk"; break;
	case ETFClassID::CTFProjectile_SpellBats:
	case ETFClassID::CTFProjectile_SpellKartBats: sReturn = "Bats"; break;
	case ETFClassID::CTFProjectile_SpellMeteorShower: sReturn = "Meteors"; break;
	case ETFClassID::CTFProjectile_SpellMirv:
	case ETFClassID::CTFProjectile_SpellPumpkin: sReturn = "Pumpkin"; break;
	case ETFClassID::CTFProjectile_SpellSpawnBoss: sReturn = "Monoculus"; break;
	case ETFClassID::CTFProjectile_SpellSpawnHorde:
	case ETFClassID::CTFProjectile_SpellSpawnZombie: sReturn = "Skeleton"; break;
	case ETFClassID::CTFProjectile_SpellTransposeTeleport: sReturn = "Teleport"; break;
	case ETFClassID::CTFProjectile_Arrow: sReturn = pProjectile->As<CTFProjectile_Arrow>()->m_iProjectileType() == TF_PROJECTILE_BUILDING_REPAIR_BOLT ? "Repair" : "Arrow"; break;
	case ETFClassID::CTFProjectile_GrapplingHook: sReturn = "Grapple"; break;
	case ETFClassID::CTFProjectile_HealingBolt: sReturn = "Heal"; break;
	case ETFClassID::CTFProjectile_Rocket:
	case ETFClassID::CTFProjectile_EnergyBall:
	case ETFClassID::CTFProjectile_SentryRocket: sReturn = "Rocket"; break;
	case ETFClassID::CTFProjectile_BallOfFire: sReturn = "Fire"; break;
	case ETFClassID::CTFProjectile_MechanicalArmOrb: sReturn = "Short circuit"; break;
	case ETFClassID::CTFProjectile_SpellFireball: sReturn = "Fireball"; break;
	case ETFClassID::CTFProjectile_SpellLightningOrb: sReturn = "Lightning"; break;
	case ETFClassID::CTFProjectile_SpellKartOrb: sReturn = "Fist"; break;
	case ETFClassID::CTFProjectile_Flare: sReturn = "Flare"; break;
	case ETFClassID::CTFProjectile_EnergyRing: sReturn = "Energy"; break;
	}
	return sReturn;
}
static inline void StoreProjectile(CBaseEntity* pProjectile, CTFPlayer* pLocal, const Group_t* pGroup, std::unordered_map<CBaseEntity*, std::shared_ptr<PlayerCache_t>>& mCache)
{
	auto pOwner = F::ProjSim.GetEntities(pProjectile).second;
	int iIndex = pOwner ? pOwner->entindex() : -1;

	float flAlpha;
	if (!GetDistanceThing(pProjectile->m_vecOrigin(), pLocal->m_vecOrigin(), pGroup, flAlpha)) 
		return;

	auto spCache = std::make_shared<PlayerCache_t>();
	mCache[pProjectile] = spCache;
	PlayerCache_t& tCache = *spCache;
	tCache.m_flAlpha = flAlpha;
	const Color_t tBaseColor = F::Groups.GetColor(pOwner ? pOwner : pProjectile, pGroup).Alpha(255);
	tCache.m_bBox = pGroup->m_tESP.Draw & ESPEnum::Box;
	tCache.m_iBoxStyle = pGroup->m_tESP.BoxStyle;
	const auto& tPos = pGroup->m_tESP.Positions;
	const auto& tColors = pGroup->m_tESP.Colors;
	tCache.m_tBoxColor = GetESPColor(tColors.Box, tBaseColor);
	tCache.m_tBoneColor = GetESPColor(tColors.Bones, tBaseColor);

	if (pGroup->m_tESP.Draw & ESPEnum::Distance)
	{
		Vec3 vDelta = pProjectile->m_vecOrigin() - pLocal->m_vecOrigin();
		tCache.m_vText.emplace_back(GetTextEdge(tPos.Distance), ESPFormat("[%.0fM]", vDelta.Length2D() / 41), GetESPColor(tColors.Distance, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Name)
		AddESPNameText(tCache.m_vText, GetTextEdge(tPos.Name), GetProjectileName(pProjectile), pGroup, Vars::Menu::Theme::Active.Value);

	if (pGroup->m_tESP.Draw & ESPEnum::Owner && pOwner)
	{
		if (auto pResource = H::Entities.GetResource(); pResource)
			tCache.m_vText.emplace_back(GetTextEdge(tPos.Owner), F::PlayerUtils.GetPlayerName(iIndex, pResource->GetName(iIndex)), GetESPColor(tColors.Owner, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Flags)
	{
		switch (pProjectile->GetClassID())
		{
		case ETFClassID::CTFWeaponBaseGrenadeProj:
		case ETFClassID::CTFWeaponBaseMerasmusGrenade:
		case ETFClassID::CTFGrenadePipebombProjectile:
		case ETFClassID::CTFStunBall:
		case ETFClassID::CTFBall_Ornament:
		case ETFClassID::CTFProjectile_Jar:
		case ETFClassID::CTFProjectile_Cleaver:
		case ETFClassID::CTFProjectile_JarGas:
		case ETFClassID::CTFProjectile_JarMilk:
		case ETFClassID::CTFProjectile_SpellBats:
		case ETFClassID::CTFProjectile_SpellKartBats:
		case ETFClassID::CTFProjectile_SpellMeteorShower:
		case ETFClassID::CTFProjectile_SpellMirv:
		case ETFClassID::CTFProjectile_SpellPumpkin:
		case ETFClassID::CTFProjectile_SpellSpawnBoss:
		case ETFClassID::CTFProjectile_SpellSpawnHorde:
		case ETFClassID::CTFProjectile_SpellSpawnZombie:
		case ETFClassID::CTFProjectile_SpellTransposeTeleport:
		case ETFClassID::CTFProjectile_Throwable:
		case ETFClassID::CTFProjectile_ThrowableBreadMonster:
		case ETFClassID::CTFProjectile_ThrowableBrick:
		case ETFClassID::CTFProjectile_ThrowableRepel:
			if (pProjectile->As<CTFWeaponBaseGrenadeProj>()->m_bCritical())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Crit", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			if (pProjectile->As<CTFWeaponBaseGrenadeProj>()->m_iDeflected() && (pProjectile->GetClassID() != ETFClassID::CTFGrenadePipebombProjectile || !pProjectile->GetAbsVelocity().IsZero()))
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Reflected", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			break;
		case ETFClassID::CTFProjectile_Arrow:
		case ETFClassID::CTFProjectile_GrapplingHook:
		case ETFClassID::CTFProjectile_HealingBolt:
			if (pProjectile->As<CTFProjectile_Arrow>()->m_bCritical())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Crit", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			if (pProjectile->As<CTFBaseRocket>()->m_iDeflected())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Reflected", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			if (pProjectile->As<CTFProjectile_Arrow>()->m_bArrowAlight())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Alight", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			break;
		case ETFClassID::CTFProjectile_Rocket:
		case ETFClassID::CTFProjectile_BallOfFire:
		case ETFClassID::CTFProjectile_MechanicalArmOrb:
		case ETFClassID::CTFProjectile_SentryRocket:
		case ETFClassID::CTFProjectile_SpellFireball:
		case ETFClassID::CTFProjectile_SpellLightningOrb:
		case ETFClassID::CTFProjectile_SpellKartOrb:
			if (pProjectile->As<CTFProjectile_Rocket>()->m_bCritical())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Crit", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			if (pProjectile->As<CTFBaseRocket>()->m_iDeflected())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Reflected", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			break;
		case ETFClassID::CTFProjectile_EnergyBall:
			if (pProjectile->As<CTFProjectile_EnergyBall>()->m_bChargedShot())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Charge", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			if (pProjectile->As<CTFBaseRocket>()->m_iDeflected())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Reflected", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			break;
		case ETFClassID::CTFProjectile_Flare:
			if (pProjectile->As<CTFProjectile_Flare>()->m_bCritical())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Crit", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			if (pProjectile->As<CTFBaseRocket>()->m_iDeflected())
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Reflected", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			break;
		}
	}
}

static inline void StoreObjective(CBaseEntity* pObjective, CTFPlayer* pLocal, const Group_t* pGroup, std::unordered_map<CBaseEntity*, std::shared_ptr<PlayerCache_t>>& mCache)
{
	auto pOwner = pObjective->m_hOwnerEntity()->As<CTFPlayer>();
	if (pOwner == pLocal)
		return;

	float flAlpha;
	if (!GetDistanceThing(pObjective->m_vecOrigin(), pLocal->m_vecOrigin(), pGroup, flAlpha)) 
		return;

	auto spCache = std::make_shared<PlayerCache_t>();
	mCache[pObjective] = spCache;
	PlayerCache_t& tCache = *spCache;
	tCache.m_flAlpha = flAlpha;
	const Color_t tBaseColor = F::Groups.GetColor(pObjective, pGroup).Alpha(255);
	tCache.m_bBox = pGroup->m_tESP.Draw & ESPEnum::Box;
	tCache.m_iBoxStyle = pGroup->m_tESP.BoxStyle;
	const auto& tPos = pGroup->m_tESP.Positions;
	const auto& tColors = pGroup->m_tESP.Colors;
	tCache.m_tBoxColor = GetESPColor(tColors.Box, tBaseColor);
	tCache.m_tBoneColor = GetESPColor(tColors.Bones, tBaseColor);

	if (pGroup->m_tESP.Draw & ESPEnum::Distance)
	{
		Vec3 vDelta = pObjective->m_vecOrigin() - pLocal->m_vecOrigin();
		tCache.m_vText.emplace_back(GetTextEdge(tPos.Distance), ESPFormat("[%.0fM]", vDelta.Length2D() / 41), GetESPColor(tColors.Distance, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
	}

	switch (pObjective->GetClassID())
	{
	case ETFClassID::CCaptureFlag:
	{
		auto pIntel = pObjective->As<CCaptureFlag>();

		if (pGroup->m_tESP.Draw & ESPEnum::Name)
			AddESPNameText(tCache.m_vText, GetTextEdge(tPos.Name), "Intel", pGroup, Vars::Menu::Theme::Active.Value);

		if (pGroup->m_tESP.Draw & ESPEnum::Flags)
		{
			switch (pIntel->m_nFlagStatus())
			{
			case TF_FLAGINFO_HOME:
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Home", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
				break;
			case TF_FLAGINFO_DROPPED:
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Dropped", GetESPColor(tColors.Flags, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
				break;
			default:
				tCache.m_vText.emplace_back(GetTextEdge(tPos.Flags), "Stolen", GetESPColor(tColors.Flags, Vars::Colors::IndicatorTextBad.Value), Vars::Menu::Theme::Background.Value);
			}
		}

		if (pGroup->m_tESP.Draw & ESPEnum::IntelReturnTime && pIntel->m_nFlagStatus() == TF_FLAGINFO_DROPPED)
		{
			float flReturnTime = std::max(pIntel->m_flResetTime() - TICKS_TO_TIME(I::ClientState->m_ClockDriftMgr.m_nServerTick), 0.f);
			tCache.m_vText.emplace_back(GetTextEdge(tPos.IntelReturn), ESPFormat("Return %.1fs", flReturnTime), GetESPColor(tColors.IntelReturn, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
		}

		break;
	}
	}
}

static inline void StoreMisc(CBaseEntity* pEntity, CTFPlayer* pLocal, const Group_t* pGroup, std::unordered_map<CBaseEntity*, std::shared_ptr<PlayerCache_t>>& mCache)
{
	float flAlpha;
	if (!GetDistanceThing(pEntity->m_vecOrigin(), pLocal->m_vecOrigin(), pGroup, flAlpha)) 
		return;

	auto spCache = std::make_shared<PlayerCache_t>();
	mCache[pEntity] = spCache;
	PlayerCache_t& tCache = *spCache;
	tCache.m_flAlpha = flAlpha;
	const Color_t tBaseColor = F::Groups.GetColor(pEntity, pGroup).Alpha(255);
	tCache.m_bBox = pGroup->m_tESP.Draw & ESPEnum::Box;
	tCache.m_iBoxStyle = pGroup->m_tESP.BoxStyle;
	const auto& tPos = pGroup->m_tESP.Positions;
	const auto& tColors = pGroup->m_tESP.Colors;
	tCache.m_tBoxColor = GetESPColor(tColors.Box, tBaseColor);
	tCache.m_tBoneColor = GetESPColor(tColors.Bones, tBaseColor);

	if (pGroup->m_tESP.Draw & ESPEnum::Distance)
	{
		Vec3 vDelta = pEntity->m_vecOrigin() - pLocal->m_vecOrigin();
		tCache.m_vText.emplace_back(GetTextEdge(tPos.Distance), ESPFormat("[%.0fM]", vDelta.Length2D() / 41), GetESPColor(tColors.Distance, Vars::Menu::Theme::Active.Value), Vars::Menu::Theme::Background.Value);
	}

	if (pGroup->m_tESP.Draw & ESPEnum::Name)
	{
		const char* sName = "Unknown";
		switch (pEntity->GetClassID())
		{
		case ETFClassID::CTFBaseBoss: sName = "NPC"; break;
		case ETFClassID::CTFTankBoss: sName = "Tank"; break;
		case ETFClassID::CMerasmus: sName = "Merasmus"; break;
		case ETFClassID::CEyeballBoss: sName = "Monoculus"; break;
		case ETFClassID::CHeadlessHatman: sName = "Horseless Headless Horsemann"; break;
		case ETFClassID::CZombie: sName = "Skeleton"; break;
		case ETFClassID::CBaseAnimating:
		{
			auto uHash = H::Entities.GetModel(pEntity->entindex());
			if (H::Entities.IsHealth(uHash))
				sName = "Health";
			else if (H::Entities.IsAmmo(uHash))
				sName = "Ammo";
			else if (H::Entities.IsSpellbook(uHash))
				sName = "Spellbook";
			else if (H::Entities.IsPowerup(uHash))
			{
				sName = "Powerup";
				switch (uHash)
				{
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_agility.mdl"): sName = "Agility"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_crit.mdl"): sName = "Revenge"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_defense.mdl"): sName = "Resistance"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_haste.mdl"): sName = "Haste"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_king.mdl"): sName = "King"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_knockout.mdl"): sName = "Knockout"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_plague.mdl"): sName = "Plague"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_precision.mdl"): sName = "Precision"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_reflect.mdl"): sName = "Reflect"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_regen.mdl"): sName = "Regeneration"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_strength.mdl"): sName = "Strength"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_supernova.mdl"): sName = "Supernova"; break;
				case FNV1A::Hash32Const("models/pickups/pickup_powerup_vampire.mdl"): sName = "Vampire";
				}
			}
			break;
		}
		case ETFClassID::CTFAmmoPack: sName = "Ammo"; break;
		case ETFClassID::CCurrencyPack: sName = "Money"; break;
		case ETFClassID::CTFGenericBomb:
		case ETFClassID::CTFPumpkinBomb: sName = "Bomb"; break;
		case ETFClassID::CHalloweenGiftPickup: sName = "Gargoyle"; break;
		}

		AddESPNameText(tCache.m_vText, GetTextEdge(tPos.Name), sName, pGroup, pGroup->m_tColor.Alpha(255));
	}
}

void CESP::Store(CTFPlayer* pLocal)
{
	PERF_SCOPE("ESP.Store");
	if (!pLocal || !F::Groups.GroupsActive())
	{
		m_mPlayerCache.clear();
		m_mBuildingCache.clear();
		m_mEntityCache.clear();
		m_iLastStoreTick = -1;
		m_dLastStoreTime = 0.0;
		return;
	}

	const int iTick = I::GlobalVars ? I::GlobalVars->tickcount : 0;
	const double dNow = SDK::PlatFloatTime();
	if (iTick == m_iLastStoreTick && dNow - m_dLastStoreTime < 0.25)
		return;
	m_iLastStoreTick = iTick;
	m_dLastStoreTime = dNow;

	m_mPlayerCache.clear();
	m_mBuildingCache.clear();
	m_mEntityCache.clear();

	auto pGroups = F::Groups.GetGroup(false);
	for (auto& [pEntity, pGroup] : *pGroups)
	{
		if (!pGroup->m_tESP.Draw)
			continue;

		if (pEntity->IsPlayer())
			StorePlayer(pEntity->As<CTFPlayer>(), pLocal, pGroup, m_mPlayerCache);
		else if (pEntity->IsBuilding())
			StoreBuilding(pEntity->As<CBaseObject>(), pLocal, pGroup, m_mBuildingCache);
		else if (pEntity->IsProjectile())
			StoreProjectile(pEntity, pLocal, pGroup, m_mEntityCache);
		else if (pEntity->GetClassID() == ETFClassID::CCaptureFlag)
			StoreObjective(pEntity, pLocal, pGroup, m_mEntityCache);
		else
			StoreMisc(pEntity, pLocal, pGroup, m_mEntityCache);
	}
}

static matrix3x4 s_aBones[MAXSTUDIOBONES];
static matrix3x4 s_mTransform = {};

const char* GetClassIconTexture(int iClassNum)
{
	switch (iClassNum)
	{
	case TF_CLASS_SCOUT: return "hud/leaderboard_class_scout.vtf";
	case TF_CLASS_SOLDIER: return "hud/leaderboard_class_soldier.vtf";
	case TF_CLASS_PYRO: return "hud/leaderboard_class_pyro.vtf";
	case TF_CLASS_DEMOMAN: return "hud/leaderboard_class_demo.vtf";
	case TF_CLASS_HEAVY: return "hud/leaderboard_class_heavy.vtf";
	case TF_CLASS_ENGINEER: return "hud/leaderboard_class_engineer.vtf";
	case TF_CLASS_MEDIC: return "hud/leaderboard_class_medic.vtf";
	case TF_CLASS_SNIPER: return "hud/leaderboard_class_sniper.vtf";
	case TF_CLASS_SPY: return "hud/leaderboard_class_spy.vtf";
	}
	return "vgui/glyph_multiplayer.vtf";
}

void CESP::CacheDrawInfo(CTFPlayer* pLocal)
{
	if (!pLocal || (m_mEntityCache.empty() && m_mBuildingCache.empty() && m_mPlayerCache.empty()))
	{
		if (!pLocal)
			m_mMotion.clear();
		else if (!m_mMotion.empty())
		{
			const double dNow = SDK::PlatFloatTime();
			for (auto it = m_mMotion.begin(); it != m_mMotion.end();)
			{
				if (dNow - it->second.m_dTime > 1.0)
					it = m_mMotion.erase(it);
				else
					++it;
			}
		}
		if (!m_bLastCacheEmpty)
		{
			m_bLastCacheEmpty = true;
			m_tDrawCache.Set(ESPDrawCache_t{});
		}
		return;
	}

	ESPDrawCache_t tCache = {};

	Math::AngleMatrix({ 0.f, I::EngineClient->GetViewAngles().y, 0.f }, s_mTransform, false);

	const double dNow = SDK::PlatFloatTime();
	const int iLocal = I::EngineClient->GetLocalPlayer();
	int iObserved = -1;
	switch (pLocal->m_iObserverMode())
	{
	case OBS_MODE_FIRSTPERSON:
	case OBS_MODE_THIRDPERSON:
		iObserved = pLocal->m_hObserverTarget().GetEntryIndex();
	}
	auto fShouldSmooth = [&](CBaseEntity* pEntity)
	{
		const int iIndex = pEntity->entindex();
		return iIndex != iLocal && iIndex != iObserved;
	};

	auto pGroups = F::Groups.GetGroup(false);

	Vec3 vOffset;
	for (auto& [pEntity, spContent] : m_mEntityCache)
	{
			if (pGroups->find(pEntity) == pGroups->end())
			continue;

		float x, y, w, h;
		if (!GetDrawBounds(pEntity, fShouldSmooth(pEntity), dNow, vOffset, x, y, w, h))
			continue;

		ESPDrawEntity_t& tOut = tCache.m_vWorld.emplace_back();
		tOut.m_pKey = pEntity;
		tOut.m_flX = x; tOut.m_flY = y; tOut.m_flW = w; tOut.m_flH = h;
		tOut.m_pContent = spContent;
	}

	for (auto& [pEntity, spContent] : m_mBuildingCache)
	{
			if (pGroups->find(pEntity) == pGroups->end())
			continue;

		float x, y, w, h;
		if (!GetDrawBounds(pEntity, fShouldSmooth(pEntity), dNow, vOffset, x, y, w, h))
			continue;

		ESPDrawEntity_t& tOut = tCache.m_vBuildings.emplace_back();
		tOut.m_pKey = pEntity;
		tOut.m_flX = x; tOut.m_flY = y; tOut.m_flW = w; tOut.m_flH = h;
		tOut.m_pContent = spContent;
	}

	for (auto& [pEntity, spContent] : m_mPlayerCache)
	{
		if (pGroups->find(pEntity) == pGroups->end())
			continue;

		float x, y, w, h;
		if (!GetDrawBounds(pEntity, fShouldSmooth(pEntity), dNow, vOffset, x, y, w, h))
			continue;

		ESPDrawEntity_t& tOut = tCache.m_vPlayers.emplace_back();
		tOut.m_pKey = pEntity;
		tOut.m_flX = x; tOut.m_flY = y; tOut.m_flW = w; tOut.m_flH = h;
		tOut.m_pContent = spContent;

#ifndef TEXTMODE
		for (const auto& tBadge : spContent->m_vBadges)
			PrepareIconTexture(tBadge.m_sTexture);
#endif

		if (spContent->m_bBones)
			CacheBones(pEntity->As<CTFPlayer>(), vOffset, tOut);
	}

	for (auto it = m_mMotion.begin(); it != m_mMotion.end();)
	{
		if (dNow - it->second.m_dTime > 1.0)
			it = m_mMotion.erase(it);
		else
			++it;
	}

	m_bLastCacheEmpty = tCache.m_vPlayers.empty() && tCache.m_vBuildings.empty() && tCache.m_vWorld.empty();
	m_tDrawCache.Set(std::move(tCache));
}

void CESP::CacheBones(CTFPlayer* pPlayer, const Vec3& vOffset, ESPDrawEntity_t& tOut)
{
	{
		PROJ_ZONE(ESPSkeletonBones);
		if (!pPlayer->SetupBones(s_aBones, MAXSTUDIOBONES, BONE_USED_BY_HITBOX, I::GlobalVars->curtime))
			return;
	}

	static constexpr int aHitboxes[] = {
		HITBOX_HEAD, HITBOX_SPINE2, HITBOX_PELVIS,
		HITBOX_LEFT_UPPERARM, HITBOX_LEFT_FOREARM, HITBOX_LEFT_HAND,
		HITBOX_RIGHT_UPPERARM, HITBOX_RIGHT_FOREARM, HITBOX_RIGHT_HAND,
		HITBOX_LEFT_THIGH, HITBOX_LEFT_CALF, HITBOX_LEFT_FOOT,
		HITBOX_RIGHT_THIGH, HITBOX_RIGHT_CALF, HITBOX_RIGHT_FOOT
	};
	static constexpr int aLinks[][2] = {
		{ 1, 0 }, { 2, 1 },
		{ 3, 1 }, { 4, 3 }, { 5, 4 },
		{ 6, 1 }, { 7, 6 }, { 8, 7 },
		{ 9, 2 }, { 10, 9 }, { 11, 10 },
		{ 12, 2 }, { 13, 12 }, { 14, 13 }
	};
	Vec3 aWorld[std::size(aHitboxes)] = {};
	auto pSet = pPlayer->GetHitboxSet();
	for (size_t i = 0; i < std::size(aHitboxes); i++)
	{
		const int iHitbox = pPlayer->GetBaseToHitbox(aHitboxes[i]);
		if (pSet && iHitbox >= 0 && iHitbox < pSet->numhitboxes)
			if (auto pBox = pSet->pHitbox(iHitbox))
				Math::VectorTransform((pBox->bbmin + pBox->bbmax) / 2, s_aBones[pBox->bone], aWorld[i]);
		aWorld[i] += vOffset;
	}

	tOut.m_vBones.reserve(std::size(aLinks));
	for (const auto& aLink : aLinks)
	{
		Vec3 vScreenA, vScreenB;
		if (SDK::ClipSegmentToScreen(aWorld[aLink[0]], aWorld[aLink[1]], vScreenA, vScreenB))
			tOut.m_vBones.emplace_back(Vec2(vScreenA.x, vScreenA.y), Vec2(vScreenB.x, vScreenB.y));
	}
}

static inline float SmoothingAlpha(float flDelta, float flCutoff)
{
	const float flTau = 1.f / (2.f * 3.14159265f * flCutoff);
	return 1.f / (1.f + flTau / flDelta);
}

static inline void UpdateMotion(ESPMotion_t& tMotion, bool bReset, const Vec3& vOrigin, const Vec3& vMins, const Vec3& vMaxs, double dNow)
{
	const float flDelta = float(dNow - tMotion.m_dTime);
	if (bReset || flDelta > 0.25f || tMotion.m_vPos.DistTo(vOrigin) > 64.f)
	{
		tMotion = { vOrigin, {}, vMins, vMaxs, dNow };
		return;
	}
	if (flDelta < 0.0001f)
		return;

	const Vec3 vRawVelocity = (vOrigin - tMotion.m_vPos) / flDelta;
	tMotion.m_vVelocity += (vRawVelocity - tMotion.m_vVelocity) * SmoothingAlpha(flDelta, 1.f);

	const float flCutoff = 3.5f + 0.03f * tMotion.m_vVelocity.Length();
	tMotion.m_vPos += (vOrigin - tMotion.m_vPos) * SmoothingAlpha(flDelta, flCutoff);

	const float flExtents = SmoothingAlpha(flDelta, 4.f);
	tMotion.m_vMins += (vMins - tMotion.m_vMins) * flExtents;
	tMotion.m_vMaxs += (vMaxs - tMotion.m_vMaxs) * flExtents;
	tMotion.m_dTime = dNow;
}

bool CESP::GetDrawBounds(CBaseEntity* pEntity, bool bSmooth, double dNow, Vec3& vOffset, float& x, float& y, float& w, float& h)
{
	const Vec3 vRawOrigin = pEntity->GetAbsOrigin();
	Vec3 vOrigin = vRawOrigin, vMins = pEntity->m_vecMins(), vMaxs = pEntity->m_vecMaxs();
	if (bSmooth)
	{
		auto [it, bNew] = m_mMotion.try_emplace(pEntity);
		UpdateMotion(it->second, bNew, vRawOrigin, vMins, vMaxs, dNow);
		vOrigin = it->second.m_vPos;
		vMins = it->second.m_vMins;
		vMaxs = it->second.m_vMaxs;
	}
	else
		m_mMotion.erase(pEntity);
	vOffset = vOrigin - vRawOrigin;

	Math::MatrixInitialize(s_mTransform, vOrigin, false);

	const Vec3 vPoints[] = {
		Vec3(0.f, 0.f, vMins.z),
		Vec3(0.f, 0.f, vMaxs.z),
		Vec3(vMins.x, vMins.y, (vMins.z + vMaxs.z) * 0.5f),
		Vec3(vMins.x, vMaxs.y, (vMins.z + vMaxs.z) * 0.5f),
		Vec3(vMaxs.x, vMins.y, (vMins.z + vMaxs.z) * 0.5f),
		Vec3(vMaxs.x, vMaxs.y, (vMins.z + vMaxs.z) * 0.5f)
	};

	float flLeft = 0.f, flRight = 0.f, flTop = 0.f, flBottom = 0.f;
	bool bAllProjected = true;
	for (int n = 0; n < 6; n++)
	{
		Vec3 vPoint; Math::VectorTransform(vPoints[n], s_mTransform, vPoint);

		Vec3 vScreen;
		if (!SDK::W2S(vPoint, vScreen))
		{
			bAllProjected = false;
			break;
		}

		flLeft = n ? std::min(flLeft, vScreen.x) : vScreen.x;
		flRight = n ? std::max(flRight, vScreen.x) : vScreen.x;
		flTop = n ? std::max(flTop, vScreen.y) : vScreen.y;
		flBottom = n ? std::min(flBottom, vScreen.y) : vScreen.y;
	}

	if (!bAllProjected)
	{
		Vec3 vCorners[8];
		for (int n = 0; n < 8; n++)
		{
			const Vec3 vLocal(
				(n & 4) ? vMaxs.x : vMins.x,
				(n & 2) ? vMaxs.y : vMins.y,
				(n & 1) ? vMaxs.z : vMins.z
			);
			Math::VectorTransform(vLocal, s_mTransform, vCorners[n]);
		}

		static constexpr int aEdges[][2] = {
			{ 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 },
			{ 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 },
			{ 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 }
		};

		bool bAny = false;
		for (const auto& aEdge : aEdges)
		{
			Vec3 vScreenA, vScreenB;
			if (!SDK::ClipSegmentToScreen(vCorners[aEdge[0]], vCorners[aEdge[1]], vScreenA, vScreenB))
				continue;

			const float flEdgeLeft = std::min(vScreenA.x, vScreenB.x);
			const float flEdgeRight = std::max(vScreenA.x, vScreenB.x);
			const float flEdgeTop = std::max(vScreenA.y, vScreenB.y);
			const float flEdgeBottom = std::min(vScreenA.y, vScreenB.y);

			flLeft = bAny ? std::min(flLeft, flEdgeLeft) : flEdgeLeft;
			flRight = bAny ? std::max(flRight, flEdgeRight) : flEdgeRight;
			flTop = bAny ? std::max(flTop, flEdgeTop) : flEdgeTop;
			flBottom = bAny ? std::min(flBottom, flEdgeBottom) : flEdgeBottom;
			bAny = true;
		}

		if (!bAny)
			return false;
	}

	x = flLeft;
	y = flBottom;
	w = flRight - flLeft;
	h = flTop - flBottom;

	switch (pEntity->GetClassID())
	{
	case ETFClassID::CTFPlayer:
	case ETFClassID::CObjectSentrygun:
	case ETFClassID::CObjectDispenser:
	case ETFClassID::CObjectTeleporter:
		x += w * 0.125f;
		w *= 0.75f;
	}

	return !(x > H::Draw.m_nScreenW || x + w < 0 || y > H::Draw.m_nScreenH || y + h < 0);
}

ESPAnim_t& CESP::GetAnim(const void* pKey)
{
	auto [it, _] = m_mAnims.try_emplace(pKey);
	it->second.m_flLastSeen = m_flAnimTime;
	return it->second;
}

void CESP::CleanupAnims()
{
	for (auto it = m_mAnims.begin(); it != m_mAnims.end();)
	{
		if (m_flAnimTime - it->second.m_flLastSeen > 1.f)
			it = m_mAnims.erase(it);
		else
			++it;
	}
}

static inline Color_t FadeColor(Color_t tColor, float flAlpha)
{
	tColor.a = byte(std::clamp(float(tColor.a) * flAlpha, 0.f, 255.f));
	return tColor;
}

static inline float Approach(float flCurrent, float flTarget, float flRate, float flDelta)
{
	const float flStep = std::clamp(flDelta * flRate, 0.f, 1.f);
	float flOut = std::lerp(flCurrent, flTarget, flStep);
	if (std::fabs(flOut - flTarget) <= 0.001f)
		flOut = flTarget;
	return flOut;
}

static inline float EaseOutCubic(float t)
{
	t = std::clamp(t, 0.f, 1.f);
	const float f = 1.f - t;
	return 1.f - f * f * f;
}

static void DrawSolidBox(ImDrawList* pDrawList, float x, float y, float w, float h, Color_t tColor, float flAlpha)
{
	if (w <= 1.f || h <= 1.f)
		return;

	const float flThickness = std::max(roundf(H::Draw.IndicatorScale(1.f)), 1.f);
	x += 0.5f;
	y += 0.5f;
	pDrawList->AddRect({ x, y }, { x + w, y + h }, ColorToU32(FadeColor(tColor, flAlpha)), 0.f, 0, flThickness);
}

static void DrawOutlineBox(ImDrawList* pDrawList, float x, float y, float w, float h, Color_t tColor, float flAlpha)
{
	if (w <= 1.f || h <= 1.f)
		return;

	const float flThickness = std::max(roundf(H::Draw.IndicatorScale(1.f)), 1.f);
	const ImU32 uBlack = ColorToU32(FadeColor(Color_t(0, 0, 0, 255), flAlpha));
	const ImU32 uMain = ColorToU32(FadeColor(tColor, flAlpha));
	x += 0.5f;
	y += 0.5f;
	pDrawList->AddRect({ x - flThickness, y - flThickness }, { x + w + flThickness, y + h + flThickness }, uBlack, 0.f, 0, flThickness);
	pDrawList->AddRect({ x, y }, { x + w, y + h }, uMain, 0.f, 0, flThickness);
	if (w > flThickness * 2.f && h > flThickness * 2.f)
		pDrawList->AddRect({ x + flThickness, y + flThickness }, { x + w - flThickness, y + h - flThickness }, uBlack, 0.f, 0, flThickness);
}

static void DrawRoundedBox(ImDrawList* pDrawList, float x, float y, float w, float h, Color_t tColor, float flAlpha)
{
	if (w <= 1.f || h <= 1.f)
		return;

	const float flThickness = std::max(roundf(H::Draw.IndicatorScale(1.f)), 1.f);
	const float flRound = std::clamp(std::min(w, h) * 0.15f, H::Draw.IndicatorScale(3.f), H::Draw.IndicatorScale(10.f));
	x += 0.5f;
	y += 0.5f;
	pDrawList->AddRect({ x + 1.f, y + 1.f }, { x + w + 1.f, y + h + 1.f }, ColorToU32(FadeColor(Color_t(0, 0, 0, 180), flAlpha)), flRound, 0, flThickness);
	pDrawList->AddRect({ x, y }, { x + w, y + h }, ColorToU32(FadeColor(tColor, flAlpha)), flRound, 0, flThickness);
}

static void DrawCornerBox(ImDrawList* pDrawList, float x, float y, float w, float h, Color_t tColor, float flAlpha, float flGrow, bool bAccent)
{
	if (w <= 1.f || h <= 1.f)
		return;

	const float flThickness = std::max(roundf(H::Draw.IndicatorScale(1.f)), 1.f);
	const float flLen = std::max(std::min(w, h) * 0.26f, H::Draw.IndicatorScale(4.f)) * flGrow;
	const ImU32 uShadow = ColorToU32(FadeColor(Color_t(0, 0, 0, 190), flAlpha));
	const ImU32 uMain = ColorToU32(FadeColor(tColor, flAlpha));

	x += 0.5f;
	y += 0.5f;
	const float aCorners[4][2] = { { x, y }, { x + w, y }, { x, y + h }, { x + w, y + h } };
	const float aDirs[4][2] = { { 1.f, 1.f }, { -1.f, 1.f }, { 1.f, -1.f }, { -1.f, -1.f } };

	for (int i = 0; i < 4; i++)
	{
		const float cx = aCorners[i][0], cy = aCorners[i][1];
		const float dx = aDirs[i][0], dy = aDirs[i][1];

		pDrawList->AddLine({ cx + 1.f, cy + 1.f }, { cx + flLen * dx + 1.f, cy + 1.f }, uShadow, flThickness);
		pDrawList->AddLine({ cx + 1.f, cy + 1.f }, { cx + 1.f, cy + flLen * dy + 1.f }, uShadow, flThickness);

		pDrawList->AddLine({ cx, cy }, { cx + flLen * dx, cy }, uMain, flThickness);
		pDrawList->AddLine({ cx, cy }, { cx, cy + flLen * dy }, uMain, flThickness);
	}

	if (bAccent)
		pDrawList->AddRect({ x, y }, { x + w, y + h }, ColorToU32(FadeColor(tColor, flAlpha * 0.22f)), H::Draw.IndicatorScale(2.f), 0, flThickness * 0.75f);
}

static Color_t GetESPBarEndColor(const Bar_t& tBar, float flFill, float flHighlight)
{
	if (tBar.m_bGradient)
		return tBar.m_tColor.Lerp(tBar.m_tColorEnd, flFill);
	if (tBar.m_tColorEnd.a)
		return tBar.m_tColorEnd;
	return tBar.m_tColor.Lerp(Color_t(255, 255, 255, tBar.m_tColor.a), flHighlight, LerpEnum::NoAlpha);
}

static void DrawVerticalBar(ImDrawList* pDrawList, float x, float y, float w, float h,
	float flFill, float flGhost, const Bar_t& tBar, float flAlpha, float flTime, bool bPulse)
{
	const float flRound = w * 0.5f;

	if (tBar.m_tBackground.a)
	{
		pDrawList->AddRectFilled({ x - 1.f, y - 1.f }, { x + w + 1.f, y + h + 1.f },
			ColorToU32(FadeColor(tBar.m_tBackground, flAlpha)), flRound + 1.f);
	}

	if (flGhost > flFill)
	{
		const float flGhostH = h * std::clamp(flGhost, 0.f, 1.f);
		const float flFillH = h * std::clamp(flFill, 0.f, 1.f);
		pDrawList->AddRectFilled({ x, y + h - flGhostH }, { x + w, y + h - flFillH },
			ColorToU32(FadeColor(tBar.m_tDamage, flAlpha)), flRound);
	}

	const float flClamped = std::clamp(flFill, 0.f, 1.f);
	if (flClamped > 0.f)
	{
		const float flFillH = std::max(h * flClamped, 1.f);
		const ImU32 uStart = ColorToU32(FadeColor(tBar.m_tColor, flAlpha));
		const ImU32 uEnd = ColorToU32(FadeColor(GetESPBarEndColor(tBar, flClamped, 0.3f), flAlpha));
		pDrawList->AddRectFilledMultiColor({ x, y + h - flFillH }, { x + w, y + h }, uEnd, uEnd, uStart, uStart);
	}

	if (flFill > 1.f && tBar.m_tOverfill.a)
	{
		const float flOverH = std::clamp(flFill - 1.f, 0.f, 1.f) * h;
		pDrawList->AddRectFilled({ x, y + h - flOverH }, { x + w, y + h },
			ColorToU32(FadeColor(tBar.m_tOverfill, flAlpha * 0.85f)), flRound);
	}

	if (bPulse && flClamped >= 0.999f)
	{
		const float flPulse = 0.35f + 0.35f * sinf(flTime * 6.f);
		pDrawList->AddRect({ x - 1.f, y - 1.f }, { x + w + 1.f, y + h + 1.f },
			ColorToU32(FadeColor(Color_t(255, 255, 255, 255), flAlpha * flPulse)), flRound + 1.f, 0, 1.f);
	}
}

static void DrawHorizontalBar(ImDrawList* pDrawList, float x, float y, float w, float h,
	float flFill, float flGhost, const Bar_t& tBar, float flAlpha, float flTime, bool bPulse)
{
	const float flRound = h * 0.5f;

	if (tBar.m_tBackground.a)
	{
		pDrawList->AddRectFilled({ x - 1.f, y - 1.f }, { x + w + 1.f, y + h + 1.f },
			ColorToU32(FadeColor(tBar.m_tBackground, flAlpha)), flRound + 1.f);
	}

	if (flGhost > flFill)
	{
		const float flGhostW = w * std::clamp(flGhost, 0.f, 1.f);
		const float flFillW = w * std::clamp(flFill, 0.f, 1.f);
		pDrawList->AddRectFilled({ x + flFillW, y }, { x + flGhostW, y + h },
			ColorToU32(FadeColor(tBar.m_tDamage, flAlpha)), flRound);
	}

	const float flClamped = std::clamp(flFill, 0.f, 1.f);
	if (flClamped > 0.f)
	{
		const float flFillW = std::max(w * flClamped, 1.f);
		const ImU32 uStart = ColorToU32(FadeColor(tBar.m_tColor, flAlpha));
		const ImU32 uEnd = ColorToU32(FadeColor(GetESPBarEndColor(tBar, flClamped, 0.35f), flAlpha));
		pDrawList->AddRectFilledMultiColor({ x, y }, { x + flFillW, y + h }, uStart, uEnd, uEnd, uStart);
	}

	if (flFill > 1.f && tBar.m_tOverfill.a)
	{
		const float flOverW = std::clamp(flFill - 1.f, 0.f, 1.f) * w;
		pDrawList->AddRectFilled({ x, y }, { x + flOverW, y + h },
			ColorToU32(FadeColor(tBar.m_tOverfill, flAlpha * 0.85f)), flRound);
	}

	if (bPulse && flClamped >= 0.999f)
	{
		const float flPulse = 0.35f + 0.35f * sinf(flTime * 6.f);
		pDrawList->AddRect({ x - 1.f, y - 1.f }, { x + w + 1.f, y + h + 1.f },
			ColorToU32(FadeColor(Color_t(255, 255, 255, 255), flAlpha * flPulse)), flRound + 1.f, 0, 1.f);
	}
}

static inline ImVec2 MeasureESPText(const Text_t& tText)
{
	ImFont* pFont = ImGui::GetFont();
	const float flSize = ImGui::GetFontSize();
	if (tText.m_pCachedFont != pFont || tText.m_flCachedFontSize != flSize)
	{
		const ImVec2 vSize = pFont->CalcTextSizeA(flSize, FLT_MAX, 0.f, tText.m_sText.c_str());
		tText.m_flCachedWidth = vSize.x;
		tText.m_flCachedHeight = vSize.y;
		tText.m_pCachedFont = pFont;
		tText.m_flCachedFontSize = flSize;
	}
	return { tText.m_flCachedWidth, tText.m_flCachedHeight };
}

static void DrawShadowText(ImDrawList* pDrawList, float x, float y, Color_t tColor, Color_t tShadow, EAlign eAlign, const Text_t& tText, float flAlpha)
{
	if (tText.m_sText.empty())
		return;

	const ImVec2 vMeasured = MeasureESPText(tText);
	const char* sText = tText.m_sText.c_str();
	ImVec2 vPos = GetIndicatorTextPos(x, y, sText, eAlign, &vMeasured);
	vPos = { floorf(vPos.x), floorf(vPos.y) };
	const float flOffset = std::max(roundf(H::Draw.IndicatorScale(1.f)), 1.f);
	Color_t tShadowColor = tShadow;
	tShadowColor.a = std::min<byte>(tShadowColor.a, 200);
	pDrawList->AddText({ vPos.x + flOffset, vPos.y + flOffset }, ColorToU32(FadeColor(tShadowColor, flAlpha)), sText);
	pDrawList->AddText(vPos, ColorToU32(FadeColor(tColor, flAlpha)), sText);
}

static void DrawTextPill(ImDrawList* pDrawList, float x, float y, Color_t tColor, Color_t tBackground, EAlign eAlign, const Text_t& tText, float flAlpha)
{
	if (tText.m_sText.empty())
		return;

	const char* sText = tText.m_sText.c_str();
	const ImVec2 vSize = MeasureESPText(tText);
	const float flPadX = H::Draw.IndicatorScale(4.f), flPadY = H::Draw.IndicatorScale(1.f);
	ImVec2 vPos = GetIndicatorTextPos(x, y, sText, eAlign, &vSize);
	switch (eAlign)
	{
	case ALIGN_TOPLEFT:
	case ALIGN_LEFT:
	case ALIGN_BOTTOMLEFT:
		vPos.x += flPadX;
		break;
	case ALIGN_TOPRIGHT:
	case ALIGN_RIGHT:
	case ALIGN_BOTTOMRIGHT:
		vPos.x -= flPadX;
		break;
	}
	vPos = { floorf(vPos.x), floorf(vPos.y) };

	pDrawList->AddRectFilled({ vPos.x - flPadX, vPos.y - flPadY }, { vPos.x + vSize.x + flPadX, vPos.y + vSize.y + flPadY },
		ColorToU32(FadeColor(tBackground, flAlpha)), H::Draw.IndicatorScale(3.f));
	pDrawList->AddText(vPos, ColorToU32(FadeColor(tColor, flAlpha)), sText);
}

static void DrawESPText(ImDrawList* pDrawList, float x, float y, Color_t tColor, Color_t tOutline, byte ucBackgroundAlpha, EAlign eAlign, const Text_t& tText, float flAlpha)
{
	if (ucBackgroundAlpha || tText.m_tBackground.a)
	{
		Color_t tBackground = tText.m_tBackground;
		if (!tBackground.a)
		{
			tBackground = tOutline;
			tBackground.a = ucBackgroundAlpha;
		}
		DrawTextPill(pDrawList, x, y, tColor, tBackground, eAlign, tText, flAlpha);
	}
	else
		DrawShadowText(pDrawList, x, y, tColor, tOutline, eAlign, tText, flAlpha);
}

#ifndef TEXTMODE
struct ESPIcon_t
{
	std::vector<byte> m_vRgba = {};
	int m_iW = 0, m_iH = 0;
	bool m_bReady = false;
	int m_nFails = 0;
	Microsoft::WRL::ComPtr<IDirect3DTexture9> m_pTexture = {};
};

static std::mutex s_tIconMutex;
static IDirect3DDevice9* s_pIconDevice = nullptr;
static std::unordered_map<std::string, ESPIcon_t> s_mIcons = {};

void InvalidateESPIconTextures()
{
	std::lock_guard tLock(s_tIconMutex);
	s_mIcons.clear();
	s_pIconDevice = nullptr;
}

static uint16_t ReadU16(const byte* pData)
{
	return uint16_t(pData[0]) | (uint16_t(pData[1]) << 8);
}

static uint32_t ReadU32(const byte* pData)
{
	return uint32_t(pData[0]) | (uint32_t(pData[1]) << 8) | (uint32_t(pData[2]) << 16) | (uint32_t(pData[3]) << 24);
}

static int VtfImageBytes(int iFormat, int iW, int iH)
{
	iW = std::max(iW, 1);
	iH = std::max(iH, 1);
	const int iBlocksX = (iW + 3) / 4, iBlocksY = (iH + 3) / 4;
	switch (iFormat)
	{
	case IMAGE_FORMAT_RGBA8888:
	case IMAGE_FORMAT_ABGR8888:
	case IMAGE_FORMAT_ARGB8888:
	case IMAGE_FORMAT_BGRA8888:
	case IMAGE_FORMAT_BGRX8888:
		return iW * iH * 4;
	case IMAGE_FORMAT_RGB888:
	case IMAGE_FORMAT_BGR888:
	case IMAGE_FORMAT_RGB888_BLUESCREEN:
	case IMAGE_FORMAT_BGR888_BLUESCREEN:
		return iW * iH * 3;
	case IMAGE_FORMAT_I8:
	case IMAGE_FORMAT_A8:
		return iW * iH;
	case IMAGE_FORMAT_IA88:
		return iW * iH * 2;
	case IMAGE_FORMAT_DXT1:
	case IMAGE_FORMAT_DXT1_ONEBITALPHA:
		return iBlocksX * iBlocksY * 8;
	case IMAGE_FORMAT_DXT3:
	case IMAGE_FORMAT_DXT5:
		return iBlocksX * iBlocksY * 16;
	default:
		return 0;
	}
}

static void Rgb565(uint16_t uColor, byte& r, byte& g, byte& b)
{
	r = byte(((uColor >> 11) & 31) * 255 / 31);
	g = byte(((uColor >> 5) & 63) * 255 / 63);
	b = byte((uColor & 31) * 255 / 31);
}

static void DecodeDxtColor(const byte* pBlock, byte aPx[16][4], bool bAlwaysFour)
{
	const uint16_t uC0 = ReadU16(pBlock), uC1 = ReadU16(pBlock + 2);
	const uint32_t uIdx = ReadU32(pBlock + 4);
	byte aColors[4][4] = {};
	Rgb565(uC0, aColors[0][0], aColors[0][1], aColors[0][2]);
	Rgb565(uC1, aColors[1][0], aColors[1][1], aColors[1][2]);
	aColors[0][3] = aColors[1][3] = 255;
	if (bAlwaysFour || uC0 > uC1)
	{
		for (int i = 0; i < 3; i++)
		{
			aColors[2][i] = byte((2 * int(aColors[0][i]) + aColors[1][i]) / 3);
			aColors[3][i] = byte((int(aColors[0][i]) + 2 * aColors[1][i]) / 3);
		}
		aColors[2][3] = aColors[3][3] = 255;
	}
	else
	{
		for (int i = 0; i < 3; i++)
			aColors[2][i] = byte((int(aColors[0][i]) + aColors[1][i]) / 2);
		aColors[2][3] = 255;
	}

	for (int i = 0; i < 16; i++)
	{
		const int iColor = int((uIdx >> (i * 2)) & 3);
		memcpy(aPx[i], aColors[iColor], 4);
	}
}

static void WriteBlock(std::vector<byte>& oRgba, int iW, int iH, int iBlockX, int iBlockY, const byte aPx[16][4])
{
	for (int i = 0; i < 16; i++)
	{
		const int x = iBlockX * 4 + (i & 3);
		const int y = iBlockY * 4 + (i >> 2);
		if (x >= iW || y >= iH)
			continue;
		memcpy(oRgba.data() + (size_t(y) * iW + x) * 4, aPx[i], 4);
	}
}

static bool DecodeBlocks(const byte* pData, size_t nSize, int iFormat, int iW, int iH, std::vector<byte>& oRgba)
{
	const int iBytes = VtfImageBytes(iFormat, iW, iH);
	if (iBytes <= 0 || size_t(iBytes) > nSize)
		return false;

	oRgba.assign(size_t(iW) * iH * 4, 0);
	const int iBlocksX = (iW + 3) / 4, iBlocksY = (iH + 3) / 4;
	if (iFormat == IMAGE_FORMAT_DXT1 || iFormat == IMAGE_FORMAT_DXT1_ONEBITALPHA)
	{
		for (int iBy = 0; iBy < iBlocksY; iBy++)
			for (int iBx = 0; iBx < iBlocksX; iBx++)
			{
				byte aPx[16][4];
				DecodeDxtColor(pData + (size_t(iBy) * iBlocksX + iBx) * 8, aPx, false);
				WriteBlock(oRgba, iW, iH, iBx, iBy, aPx);
			}
		return true;
	}
	if (iFormat != IMAGE_FORMAT_DXT3 && iFormat != IMAGE_FORMAT_DXT5)
		return false;

	for (int iBy = 0; iBy < iBlocksY; iBy++)
		for (int iBx = 0; iBx < iBlocksX; iBx++)
		{
			const byte* pBlock = pData + (size_t(iBy) * iBlocksX + iBx) * 16;
			byte aPx[16][4];
			DecodeDxtColor(pBlock + 8, aPx, true);
			if (iFormat == IMAGE_FORMAT_DXT5)
			{
				byte aAlpha[8];
				aAlpha[0] = pBlock[0];
				aAlpha[1] = pBlock[1];
				if (aAlpha[0] > aAlpha[1])
				{
					for (int i = 1; i <= 6; i++)
						aAlpha[i + 1] = byte(((7 - i) * aAlpha[0] + i * aAlpha[1]) / 7);
				}
				else
				{
					for (int i = 1; i <= 4; i++)
						aAlpha[i + 1] = byte(((5 - i) * aAlpha[0] + i * aAlpha[1]) / 5);
					aAlpha[6] = 0;
					aAlpha[7] = 255;
				}
				uint64 uBits = 0;
				for (int i = 0; i < 6; i++)
					uBits |= uint64(pBlock[2 + i]) << (8 * i);
				for (int i = 0; i < 16; i++)
					aPx[i][3] = aAlpha[(uBits >> (i * 3)) & 7];
			}
			else
			{
				for (int i = 0; i < 16; i++)
				{
					const byte nNibble = (i & 1) ? (pBlock[i >> 1] >> 4) : (pBlock[i >> 1] & 0xF);
					aPx[i][3] = byte(nNibble * 255 / 15);
				}
			}
			WriteBlock(oRgba, iW, iH, iBx, iBy, aPx);
		}
	return true;
}

static void WriteStraight(std::vector<byte>& oRgba, int iW, int iH, const byte* pData, int iFormat)
{
	oRgba.resize(size_t(iW) * iH * 4);
	for (int i = 0; i < iW * iH; i++)
	{
		byte* pOut = oRgba.data() + size_t(i) * 4;
		switch (iFormat)
		{
		case IMAGE_FORMAT_RGBA8888:
			memcpy(pOut, pData + size_t(i) * 4, 4);
			break;
		case IMAGE_FORMAT_BGRA8888:
		case IMAGE_FORMAT_BGRX8888:
			pOut[0] = pData[i * 4 + 2]; pOut[1] = pData[i * 4 + 1]; pOut[2] = pData[i * 4 + 0];
			pOut[3] = iFormat == IMAGE_FORMAT_BGRX8888 ? 255 : pData[i * 4 + 3];
			break;
		case IMAGE_FORMAT_ARGB8888:
			pOut[0] = pData[i * 4 + 1]; pOut[1] = pData[i * 4 + 2]; pOut[2] = pData[i * 4 + 3]; pOut[3] = pData[i * 4 + 0];
			break;
		case IMAGE_FORMAT_ABGR8888:
			pOut[0] = pData[i * 4 + 3]; pOut[1] = pData[i * 4 + 2]; pOut[2] = pData[i * 4 + 1]; pOut[3] = pData[i * 4 + 0];
			break;
		case IMAGE_FORMAT_RGB888:
		case IMAGE_FORMAT_RGB888_BLUESCREEN:
			pOut[0] = pData[i * 3 + 0]; pOut[1] = pData[i * 3 + 1]; pOut[2] = pData[i * 3 + 2];
			pOut[3] = (iFormat == IMAGE_FORMAT_RGB888_BLUESCREEN && pOut[0] == 0 && pOut[1] == 0 && pOut[2] == 255) ? 0 : 255;
			break;
		case IMAGE_FORMAT_BGR888:
		case IMAGE_FORMAT_BGR888_BLUESCREEN:
			pOut[0] = pData[i * 3 + 2]; pOut[1] = pData[i * 3 + 1]; pOut[2] = pData[i * 3 + 0];
			pOut[3] = (iFormat == IMAGE_FORMAT_BGR888_BLUESCREEN && pOut[2] == 255 && pOut[0] == 0 && pOut[1] == 0) ? 0 : 255;
			break;
		case IMAGE_FORMAT_I8:
			pOut[0] = pOut[1] = pOut[2] = pData[i]; pOut[3] = 255;
			break;
		case IMAGE_FORMAT_A8:
			pOut[0] = pOut[1] = pOut[2] = 255; pOut[3] = pData[i];
			break;
		case IMAGE_FORMAT_IA88:
			pOut[0] = pOut[1] = pOut[2] = pData[i * 2]; pOut[3] = pData[i * 2 + 1];
			break;
		}
	}
}

static bool DecodeVtf(const byte* pData, size_t nSize, std::vector<byte>& oRgba, int& oW, int& oH)
{
	if (!pData || nSize < 64 || memcmp(pData, "VTF", 3) != 0 || pData[3] != 0)
		return false;
	const int iMinor = int(ReadU32(pData + 8));
	if (ReadU32(pData + 4) != 7 || iMinor < 0 || iMinor > 5)
		return false;

	oW = ReadU16(pData + 16);
	oH = ReadU16(pData + 18);
	const uint32_t uFlags = ReadU32(pData + 20);
	const int iFrames = std::max(int(ReadU16(pData + 24)), 1);
	const int iFormat = int(ReadU32(pData + 52));
	const int iMips = std::max(int(pData[56]), 1);
	const int iLowFormat = int(ReadU32(pData + 57));
	const int iLowW = pData[61], iLowH = pData[62];
	if (oW <= 0 || oH <= 0 || oW > 2048 || oH > 2048 || (uFlags & 0x00004000))
		return false;

	const int iDepth = iMinor >= 2 && nSize >= 65 ? std::max(int(ReadU16(pData + 63)), 1) : 1;
	size_t uOffset = 0;
	if (iMinor >= 3)
	{
		if (nSize < 80)
			return false;
		const int nResources = std::clamp(int(ReadU32(pData + 68)), 0, 32);
		bool bFound = false;
		for (int i = 0; i < nResources; i++)
		{
			const size_t uEntry = 80 + size_t(i) * 8;
			if (uEntry + 8 > nSize)
				return false;
			if (pData[uEntry] == 0x30 && pData[uEntry + 1] == 0 && pData[uEntry + 2] == 0 && !(pData[uEntry + 3] & 0x2))
			{
				uOffset = ReadU32(pData + uEntry + 4);
				bFound = true;
				break;
			}
		}
		if (!bFound)
			return false;
	}
	else
	{
		uOffset = ReadU32(pData + 12);
		const int iLowBytes = (iLowW > 0 && iLowH > 0) ? VtfImageBytes(iLowFormat, iLowW, iLowH) : 0;
		if (iLowBytes < 0)
			return false;
		uOffset += size_t(iLowBytes);
	}

	for (int iMip = iMips - 1; iMip >= 1; --iMip)
	{
		const int iBytes = VtfImageBytes(iFormat, std::max(oW >> iMip, 1), std::max(oH >> iMip, 1));
		if (iBytes <= 0)
			return false;
		uOffset += size_t(iBytes) * iFrames * iDepth;
	}
	const int iImageBytes = VtfImageBytes(iFormat, oW, oH);
	if (iImageBytes <= 0 || uOffset + size_t(iImageBytes) > nSize)
		return false;

	const byte* pImage = pData + uOffset;
	switch (iFormat)
	{
	case IMAGE_FORMAT_DXT1:
	case IMAGE_FORMAT_DXT1_ONEBITALPHA:
	case IMAGE_FORMAT_DXT3:
	case IMAGE_FORMAT_DXT5:
		return DecodeBlocks(pImage, nSize - uOffset, iFormat, oW, oH, oRgba);
	case IMAGE_FORMAT_RGBA8888:
	case IMAGE_FORMAT_ABGR8888:
	case IMAGE_FORMAT_ARGB8888:
	case IMAGE_FORMAT_BGRA8888:
	case IMAGE_FORMAT_BGRX8888:
	case IMAGE_FORMAT_RGB888:
	case IMAGE_FORMAT_BGR888:
	case IMAGE_FORMAT_RGB888_BLUESCREEN:
	case IMAGE_FORMAT_BGR888_BLUESCREEN:
	case IMAGE_FORMAT_I8:
	case IMAGE_FORMAT_A8:
	case IMAGE_FORMAT_IA88:
		WriteStraight(oRgba, oW, oH, pImage, iFormat);
		return true;
	default:
		return false;
	}
}

static bool ReadGameFile(const char* sPath, std::vector<byte>& oData)
{
	FileHandle_t hFile = I::FileSystem->Open(sPath, "rb", "GAME");
	if (!hFile)
		return false;
	const unsigned int nSize = I::FileSystem->Size(hFile);
	if (!nSize || nSize > 12 * 1024 * 1024)
	{
		I::FileSystem->Close(hFile);
		return false;
	}
	oData.resize(nSize);
	const int nRead = I::FileSystem->Read(oData.data(), int(nSize), hFile);
	I::FileSystem->Close(hFile);
	oData.resize(std::max(nRead, 0));
	return nRead == int(nSize);
}

static bool DecodeFileIcon(const std::string& sTexture, std::vector<byte>& oRgba, int& oW, int& oH)
{
	if (!I::FileSystem)
		return false;

	std::string sPath = sTexture;
	std::replace(sPath.begin(), sPath.end(), '\\', '/');
	if (sPath.starts_with("materials/"))
		sPath.erase(0, 10);
	if (sPath.ends_with(".vtf"))
		sPath.resize(sPath.size() - 4);
	if (sPath.empty())
		return false;

	const std::string sFile = "materials/" + sPath + ".vtf";
	std::vector<byte> vFile;
	if (!ReadGameFile(sFile.c_str(), vFile) && !ReadGameFile((sPath + ".vtf").c_str(), vFile))
		return false;
	return DecodeVtf(vFile.data(), vFile.size(), oRgba, oW, oH);
}

static bool NextVmtToken(const char*& pCursor, const char* pEnd, std::string& oToken)
{
	oToken.clear();
	while (pCursor < pEnd)
	{
		const char c = *pCursor;
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
		{
			++pCursor;
			continue;
		}
		if (c == '/' && pCursor + 1 < pEnd && pCursor[1] == '/')
		{
			pCursor += 2;
			while (pCursor < pEnd && *pCursor != '\n')
				++pCursor;
			continue;
		}
		if (c == '{' || c == '}')
		{
			oToken.assign(1, c);
			++pCursor;
			return true;
		}
		if (c == '"')
		{
			++pCursor;
			const char* pStart = pCursor;
			while (pCursor < pEnd && *pCursor != '"')
				++pCursor;
			oToken.assign(pStart, pCursor);
			if (pCursor < pEnd && *pCursor == '"')
				++pCursor;
			return true;
		}
		const char* pStart = pCursor;
		while (pCursor < pEnd && *pCursor != ' ' && *pCursor != '\t' && *pCursor != '\r' && *pCursor != '\n' && *pCursor != '{' && *pCursor != '}' && *pCursor != '"')
		{
			if (*pCursor == '/' && pCursor + 1 < pEnd && pCursor[1] == '/')
				break;
			++pCursor;
		}
		oToken.assign(pStart, pCursor);
		return true;
	}
	return false;
}

static bool DecodeMaterialBgraImpl(const std::string& sMaterialPath, std::vector<byte>& oBgra, int& oW, int& oH, int iDepth)
{
	if (!I::FileSystem || sMaterialPath.empty() || iDepth > 4)
		return false;

	std::string sPath = sMaterialPath;
	std::replace(sPath.begin(), sPath.end(), '\\', '/');
	if (sPath.starts_with("materials/"))
		sPath.erase(0, 10);
	if (sPath.ends_with(".vmt"))
		sPath.resize(sPath.size() - 4);
	else if (sPath.ends_with(".vtf"))
		sPath.resize(sPath.size() - 4);
	if (sPath.empty())
		return false;

	auto DecodeAndSwizzle = [&](const std::string& sTex) -> bool
	{
		if (!DecodeFileIcon(sTex, oBgra, oW, oH))
			return false;
		for (size_t i = 0; i + 3 < oBgra.size(); i += 4)
			std::swap(oBgra[i], oBgra[i + 2]);
		return true;
	};

	std::vector<byte> vVmt;
	const std::string sVmtPath = "materials/" + sPath + ".vmt";
	if (ReadGameFile(sVmtPath.c_str(), vVmt) || ReadGameFile((sPath + ".vmt").c_str(), vVmt))
	{
		std::string sToolTexture, sBaseTexture, sInclude;
		const char* pCursor = reinterpret_cast<const char*>(vVmt.data());
		const char* pEnd = pCursor + vVmt.size();
		std::string sKey, sValue;
		bool bHasPrev = NextVmtToken(pCursor, pEnd, sKey);
		while (bHasPrev)
		{
			if (!NextVmtToken(pCursor, pEnd, sValue))
				break;
			if (sKey != "{" && sKey != "}" && sValue != "{" && sValue != "}")
			{
				if (!_stricmp(sKey.c_str(), "%tooltexture"))
					sToolTexture = sValue;
				else if (!_stricmp(sKey.c_str(), "$basetexture") && sBaseTexture.empty())
					sBaseTexture = sValue;
				else if (!_stricmp(sKey.c_str(), "include") && sInclude.empty())
					sInclude = sValue;
				bHasPrev = NextVmtToken(pCursor, pEnd, sKey);
			}
			else
			{
				sKey = std::move(sValue);
			}
		}

		if (!sToolTexture.empty() && DecodeAndSwizzle(sToolTexture))
			return true;
		if (!sBaseTexture.empty() && DecodeAndSwizzle(sBaseTexture))
			return true;
		if (!sInclude.empty() && DecodeMaterialBgraImpl(sInclude, oBgra, oW, oH, iDepth + 1))
			return true;
	}

	return DecodeAndSwizzle(sPath);
}

bool DecodeMaterialBgra(const std::string& sMaterialPath, std::vector<byte>& oBgra, int& oW, int& oH)
{
	return DecodeMaterialBgraImpl(sMaterialPath, oBgra, oW, oH, 0);
}

static bool FaceMatches(HDC hDC, const char* sWanted)
{
	char sFace[128] = {};
	return sWanted && sWanted[0] && GetTextFaceA(hDC, sizeof(sFace), sFace) && _stricmp(sFace, sWanted) == 0;
}

static void EnsureGameIconFonts()
{
	static bool bTried = false;
	if (bTried)
		return;
	bTried = true;

	static std::vector<std::vector<byte>> s_vFontFiles;
	static std::vector<HANDLE> s_vFontResources;
	s_vFontFiles.reserve(8);
	for (const char* sFile : { "resource/tf.ttf", "resource/tf2.ttf", "resource/tf2build.ttf", "resource/tf2professor.ttf", "resource/tf2secondary.ttf" })
	{
		std::vector<byte> vData;
		if (!ReadGameFile(sFile, vData) || vData.size() < 12)
			continue;
		s_vFontFiles.push_back(std::move(vData));
		DWORD nFonts = 0;
		if (HANDLE hRes = AddFontMemResourceEx(s_vFontFiles.back().data(), DWORD(s_vFontFiles.back().size()), nullptr, &nFonts))
			s_vFontResources.push_back(hRes);
	}
}

static bool RasterizeFace(const char* sFace, int iTall, unsigned char ucChar, std::vector<byte>& oRgba, int& oW, int& oH)
{
	if (!sFace || !sFace[0])
		return false;

	HDC hScreen = GetDC(nullptr);
	HDC hDC = hScreen ? CreateCompatibleDC(hScreen) : nullptr;
	HFONT hGdi = CreateFontA(iTall, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
		OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, sFace);
	HFONT hOld = (hDC && hGdi) ? (HFONT)SelectObject(hDC, hGdi) : nullptr;
	bool bOk = false;
	if (hDC && hGdi && FaceMatches(hDC, sFace))
	{
		GLYPHMETRICS tMetrics = {};
		const MAT2 tMat = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
		const DWORD nBytes = GetGlyphOutlineW(hDC, wchar_t(ucChar), GGO_GRAY8_BITMAP, &tMetrics, 0, nullptr, &tMat);
		if (nBytes != GDI_ERROR && nBytes > 0 && nBytes < (1u << 20) && tMetrics.gmBlackBoxX > 0 && tMetrics.gmBlackBoxY > 0
			&& tMetrics.gmBlackBoxX <= 256 && tMetrics.gmBlackBoxY <= 256
			&& nBytes >= DWORD(((int(tMetrics.gmBlackBoxX) + 3) & ~3) * int(tMetrics.gmBlackBoxY)))
		{
			std::vector<byte> vBits(nBytes);
			if (GetGlyphOutlineW(hDC, wchar_t(ucChar), GGO_GRAY8_BITMAP, &tMetrics, nBytes, vBits.data(), &tMat) != GDI_ERROR)
			{
				oW = int(tMetrics.gmBlackBoxX);
				oH = int(tMetrics.gmBlackBoxY);
				const int iPitch = (oW + 3) & ~3;
				oRgba.assign(size_t(oW) * oH * 4, 0);
				bool bInk = false;
				for (int y = 0; y < oH; y++)
				{
					const byte* pRow = vBits.data() + size_t(y) * iPitch;
					for (int x = 0; x < oW; x++)
					{
						const byte nAlpha = byte(std::min(255, int(pRow[x]) * 255 / 64));
						byte* pOut = oRgba.data() + (size_t(y) * oW + x) * 4;
						pOut[0] = pOut[1] = pOut[2] = 255;
						pOut[3] = nAlpha;
						bInk = bInk || nAlpha;
					}
				}
				bOk = bInk;
			}
		}
	}
	if (hDC)
	{
		if (hOld)
			SelectObject(hDC, hOld);
		DeleteDC(hDC);
	}
	if (hGdi)
		DeleteObject(hGdi);
	if (hScreen)
		ReleaseDC(nullptr, hScreen);
	return bOk;
}

static bool PixelsHaveInk(const std::vector<byte>& vRgba)
{
	for (size_t i = 0; i + 3 < vRgba.size(); i += 4)
	{
		if (vRgba[i + 3] || vRgba[i] || vRgba[i + 1] || vRgba[i + 2])
			return true;
	}
	return false;
}

static bool CaptureGlyph(HFont hFont, unsigned char ucChar, std::vector<byte>& oRgba, int& oW, int& oH)
{
	wchar_t sChar[2] = { wchar_t(ucChar), 0 };
	I::MatSystemSurface->DrawSetTextFont(hFont);
	I::MatSystemSurface->PrecacheFontCharacters(hFont, sChar);
	CharRenderInfo tInfo = {};
	if (!I::MatSystemSurface->DrawGetUnicodeCharRenderInfo(sChar[0], tInfo) || !tInfo.valid || !tInfo.verts || tInfo.textureId <= 0)
		return false;

	float u0 = tInfo.verts[0].m_TexCoord.x, v0 = tInfo.verts[0].m_TexCoord.y, u1 = u0, v1 = v0;
	for (int i = 1; i < 4; i++)
	{
		u0 = std::min(u0, tInfo.verts[i].m_TexCoord.x);
		v0 = std::min(v0, tInfo.verts[i].m_TexCoord.y);
		u1 = std::max(u1, tInfo.verts[i].m_TexCoord.x);
		v1 = std::max(v1, tInfo.verts[i].m_TexCoord.y);
	}
	if (u1 <= u0 || v1 <= v0)
		return false;

	IMaterial* pMat = I::MatSystemSurface->DrawGetTextureMaterial(tInfo.textureId);
	if (IsErrorMaterial(pMat))
		return false;
	int iSrcW = 0, iSrcH = 0;
	I::MatSystemSurface->DrawGetTextureSize(tInfo.textureId, iSrcW, iSrcH);
	if (iSrcW <= 0 || iSrcH <= 0)
		return false;

	oW = std::clamp(tInfo.abcB > 0 ? tInfo.abcB : 32, 1, 256);
	oH = std::clamp(tInfo.fontTall > 0 ? tInfo.fontTall : oW, 1, 256);

	static ITexture* s_pRT = nullptr;
	if (!s_pRT)
	{
		s_pRT = I::MaterialSystem->CreateNamedRenderTargetTextureEx("unibox_esp_icon_rt", 256, 256, RT_SIZE_LITERAL, IMAGE_FORMAT_RGBA8888,
			MATERIAL_RT_DEPTH_NONE, TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NODEPTHBUFFER, 0);
		if (s_pRT)
			s_pRT->IncrementReferenceCount();
	}
	if (!s_pRT || s_pRT->IsError())
		return false;

	IMatRenderContext* pCtx = I::MaterialSystem->GetRenderContext();
	if (!pCtx)
		return false;
	pCtx->PushRenderTargetAndViewport(s_pRT, 0, 0, oW, oH);
	pCtx->ClearColor4ub(0, 0, 0, 0);
	pCtx->ClearBuffers(true, false, false);
	pCtx->DrawScreenSpaceRectangle(pMat, 0, 0, oW, oH, u0 * iSrcW, v0 * iSrcH, std::max(u1 * iSrcW - 1.f, u0 * iSrcW), std::max(v1 * iSrcH - 1.f, v0 * iSrcH), iSrcW, iSrcH);
	oRgba.resize(size_t(oW) * oH * 4);
	pCtx->ReadPixels(0, 0, oW, oH, oRgba.data(), IMAGE_FORMAT_RGBA8888);
	pCtx->PopRenderTargetAndViewport();
	pCtx->Release();
	if (!PixelsHaveInk(oRgba))
		return false;

	bool bPartialAlpha = false;
	for (size_t i = 3; i < oRgba.size(); i += 4)
	{
		if (oRgba[i] && oRgba[i] < 250)
		{
			bPartialAlpha = true;
			break;
		}
	}
	if (!bPartialAlpha)
	{
		for (size_t i = 0; i + 3 < oRgba.size(); i += 4)
		{
			const byte n = std::max(oRgba[i], std::max(oRgba[i + 1], oRgba[i + 2]));
			oRgba[i] = oRgba[i + 1] = oRgba[i + 2] = 255;
			oRgba[i + 3] = n;
		}
	}
	return PixelsHaveInk(oRgba);
}

static bool ParseFontKey(const std::string& sKey, HFont& hFont, unsigned char& ucChar)
{
	if (!sKey.starts_with("#font:"))
		return false;
	unsigned long uFont = 0, uChar = 0;
	const char* s = sKey.c_str() + 6;
	if (*s < '0' || *s > '9')
		return false;
	for (; *s && *s != ':'; ++s)
	{
		if (*s < '0' || *s > '9')
			return false;
		uFont = uFont * 10 + unsigned long(*s - '0');
	}
	if (*s != ':')
		return false;
	for (++s; *s; ++s)
	{
		if (*s < '0' || *s > '9')
			return false;
		uChar = uChar * 10 + unsigned long(*s - '0');
	}
	if (!uFont || uChar > 255)
		return false;
	hFont = HFont(uFont);
	ucChar = (unsigned char)uChar;
	return true;
}

static bool DecodeFontIcon(const std::string& sKey, std::vector<byte>& oRgba, int& oW, int& oH, bool bAllowCapture)
{
	HFont hFont = 0;
	unsigned char ucChar = 0;
	if (!ParseFontKey(sKey, hFont, ucChar))
		return false;
	if (bAllowCapture && CaptureGlyph(hFont, ucChar, oRgba, oW, oH))
		return true;

	const int iTall = std::clamp(I::MatSystemSurface->GetFontTall(hFont) * 2, 32, 128);
	const char* sFamily = I::MatSystemSurface->GetFontFamilyName(hFont);
	const char* sName = I::MatSystemSurface->GetFontName(hFont);
	if (RasterizeFace(sFamily, iTall, ucChar, oRgba, oW, oH) || RasterizeFace(sName, iTall, ucChar, oRgba, oW, oH))
		return true;
	EnsureGameIconFonts();
	return RasterizeFace(sFamily, iTall, ucChar, oRgba, oW, oH) || RasterizeFace(sName, iTall, ucChar, oRgba, oW, oH);
}

static bool UploadIcon(IDirect3DDevice9* pDevice, ESPIcon_t& tIcon)
{
	if (!pDevice || tIcon.m_iW <= 0 || tIcon.m_iH <= 0 || tIcon.m_vRgba.size() < size_t(tIcon.m_iW) * tIcon.m_iH * 4)
		return false;

	Microsoft::WRL::ComPtr<IDirect3DTexture9> pTexture;
	bool bDefaultPool = false;
	if (FAILED(pDevice->CreateTexture(tIcon.m_iW, tIcon.m_iH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &pTexture, nullptr)))
	{
		bDefaultPool = true;
		if (FAILED(pDevice->CreateTexture(tIcon.m_iW, tIcon.m_iH, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &pTexture, nullptr)))
			return false;
	}

	D3DLOCKED_RECT tRect = {};
	if (FAILED(pTexture->LockRect(0, &tRect, nullptr, bDefaultPool ? D3DLOCK_DISCARD : 0)))
		return false;
	for (int y = 0; y < tIcon.m_iH; y++)
	{
		const byte* pSource = tIcon.m_vRgba.data() + size_t(y) * tIcon.m_iW * 4;
		byte* pTarget = static_cast<byte*>(tRect.pBits) + size_t(y) * tRect.Pitch;
		for (int x = 0; x < tIcon.m_iW; x++)
		{
			pTarget[x * 4 + 0] = pSource[x * 4 + 2];
			pTarget[x * 4 + 1] = pSource[x * 4 + 1];
			pTarget[x * 4 + 2] = pSource[x * 4 + 0];
			pTarget[x * 4 + 3] = pSource[x * 4 + 3];
		}
	}
	if (FAILED(pTexture->UnlockRect(0)))
		return false;
	tIcon.m_pTexture = std::move(pTexture);
	std::vector<byte>().swap(tIcon.m_vRgba);
	return true;
}

static bool DecodeIconPixelsLocked(ESPIcon_t& tIcon, const std::string& sTexture, bool bAllowCapture)
{
	if (tIcon.m_bReady)
		return true;
	if (tIcon.m_nFails >= 8)
		return false;

	const bool bFont = sTexture.starts_with("#font:");
	const bool bOk = bFont
		? DecodeFontIcon(sTexture, tIcon.m_vRgba, tIcon.m_iW, tIcon.m_iH, bAllowCapture)
		: DecodeFileIcon(sTexture, tIcon.m_vRgba, tIcon.m_iW, tIcon.m_iH);
	if (!bOk)
	{
		if (!bFont || bAllowCapture)
			tIcon.m_nFails++;
		return false;
	}
	tIcon.m_bReady = true;
	return true;
}

void PrepareIconTexture(const std::string& sTexture)
{
	if (sTexture.empty())
		return;

	std::lock_guard tLock(s_tIconMutex);
	auto [it, _] = s_mIcons.try_emplace(sTexture);
	ESPIcon_t& tIcon = it->second;
	if (!tIcon.m_pTexture)
		DecodeIconPixelsLocked(tIcon, sTexture, true);
}

IDirect3DTexture9* GetIconTexture(const std::string& sTexture)
{
	if (sTexture.empty())
		return nullptr;

	std::lock_guard tLock(s_tIconMutex);
	IDirect3DDevice9* pDevice = F::Render.GetDevice();
	if (pDevice && pDevice != s_pIconDevice)
	{
		s_mIcons.clear();
		s_pIconDevice = pDevice;
	}

	auto [it, _] = s_mIcons.try_emplace(sTexture);
	ESPIcon_t& tIcon = it->second;
	if (tIcon.m_pTexture)
		return tIcon.m_pTexture.Get();
	if (!DecodeIconPixelsLocked(tIcon, sTexture, false))
		return nullptr;
	if (!pDevice || !UploadIcon(pDevice, tIcon))
		return nullptr;
	return tIcon.m_pTexture.Get();
}

void PrecacheESPIcons()
{
	EnsureGameIconFonts();
	for (int iClass = TF_CLASS_SCOUT; iClass <= TF_CLASS_ENGINEER; iClass++)
		GetIconTexture(GetClassIconTexture(iClass));
}
#endif

void CESP::Draw(ImDrawList* pDrawList)
{
	if (!pDrawList)
		return;

	const auto pCache = m_tDrawCache.Get();
	m_flAnimTime += std::clamp(ImGui::GetIO().DeltaTime, 0.f, 0.1f);
	PERF_WORK(pCache->m_vPlayers.size() + pCache->m_vBuildings.size() + pCache->m_vWorld.size(), 0, 0, 0);

	if (!pCache->m_vWorld.empty())
		{ PERF_SCOPE("ESP.DrawWorld"); DrawEntities(pDrawList, pCache->m_vWorld, false); }
	if (!pCache->m_vBuildings.empty())
		{ PERF_SCOPE("ESP.DrawBuildings"); DrawEntities(pDrawList, pCache->m_vBuildings, false); }
	if (!pCache->m_vPlayers.empty())
		{ PERF_SCOPE("ESP.DrawPlayers"); DrawEntities(pDrawList, pCache->m_vPlayers, true); }

	CleanupAnims();
}

void CESP::DrawEntities(ImDrawList* pDrawList, const std::vector<ESPDrawEntity_t>& vEntities, bool bPlayers)
{
	if (vEntities.empty())
		return;

	const float flDelta = std::clamp(ImGui::GetIO().DeltaTime, 0.f, 0.1f);
	const float nTall = ImGui::GetTextLineHeight() + H::Draw.IndicatorScale(2.f);

	for (const auto& tEntity : vEntities)
	{
		if (!tEntity.m_pContent)
			continue;
		const PlayerCache_t& tContent = *tEntity.m_pContent;

		ESPAnim_t& tAnim = GetAnim(tEntity.m_pKey);
		tAnim.m_flAppear = Approach(tAnim.m_flAppear, 1.f, 12.f, flDelta);

		const float flEase = EaseOutCubic(tAnim.m_flAppear);
		const float flAlpha = std::clamp(tContent.m_flAlpha, 0.f, 1.f) * flEase;
		if (flAlpha <= 0.004f)
			continue;

		const float flInset = (1.f - flEase) * H::Draw.IndicatorScale(10.f);
		const float x = roundf(tEntity.m_flX + flInset);
		const float y = roundf(tEntity.m_flY + flInset);
		const float w = std::max(roundf(tEntity.m_flW - flInset * 2.f), 1.f);
		const float h = std::max(roundf(tEntity.m_flH - flInset * 2.f), 1.f);

		const float l = x - roundf(H::Draw.IndicatorScale(6.f)), r = x + w + roundf(H::Draw.IndicatorScale(6.f)), m = floorf(x + w / 2.f);
		const float t = y - roundf(H::Draw.IndicatorScale(5.f)), b = y + h + roundf(H::Draw.IndicatorScale(5.f));
		float lOffset = 0.f, rOffset = 0.f, bOffset = 0.f, tOffset = 0.f;

		if (tEntity.m_vBones.size())
		{
			const ImU32 uBone = ColorToU32(FadeColor(tContent.m_tBoneColor, flAlpha * 0.9f));
			const ImU32 uBoneShadow = ColorToU32(FadeColor(Color_t(0, 0, 0, 160), flAlpha));
			const float flBoneThickness = std::max(H::Draw.IndicatorScale(1.2f), 1.f);
			for (const auto& [vFrom, vTo] : tEntity.m_vBones)
			{
				pDrawList->AddLine({ vFrom.x + 1.f, vFrom.y + 1.f }, { vTo.x + 1.f, vTo.y + 1.f }, uBoneShadow, flBoneThickness);
				pDrawList->AddLine({ vFrom.x, vFrom.y }, { vTo.x, vTo.y }, uBone, flBoneThickness);
			}
		}

		if (tContent.m_bBox)
		{
			switch (tContent.m_iBoxStyle)
			{
			case 1: DrawCornerBox(pDrawList, x, y, w, h, tContent.m_tBoxColor, flAlpha, flEase, true); break;
			case 2: DrawCornerBox(pDrawList, x, y, w, h, tContent.m_tBoxColor, flAlpha, flEase, false); break;
			case 3: DrawOutlineBox(pDrawList, x, y, w, h, tContent.m_tBoxColor, flAlpha); break;
			case 4: DrawRoundedBox(pDrawList, x, y, w, h, tContent.m_tBoxColor, flAlpha); break;
			default: DrawSolidBox(pDrawList, x, y, w, h, tContent.m_tBoxColor, flAlpha); break;
			}
		}

		const float flSpace = roundf(H::Draw.IndicatorScale(4.f));
		const float flThickness = std::max(roundf(H::Draw.IndicatorScale(3.f)), 2.f);
		if (tAnim.m_vBars.size() < tContent.m_vBars.size())
			tAnim.m_vBars.resize(tContent.m_vBars.size(), -1.f);

		struct BarAnchor_t
		{
			int m_iMode = -1;
			float m_flY = 0.f;
			float m_flPercent = 1.f;
		};
		BarAnchor_t aBarAnchors[3] = {};
		aBarAnchors[int(EESPBar::Health)].m_flPercent = std::clamp(tContent.m_flHealth, 0.f, 1.f);

		for (size_t i = 0; i < tContent.m_vBars.size(); i++)
		{
			const Bar_t& tBar = tContent.m_vBars[i];

			float flPercent = tBar.m_flPercent;
			if (tBar.m_bSmooth)
			{
				float& flStored = tAnim.m_vBars[i];
				if (flStored < 0.f)
					flStored = flPercent;
				else
					flStored = Approach(flStored, flPercent, 11.f, flDelta);
				flPercent = flStored;

				if (tBar.m_eType == EESPBar::Health)
				{
					if (tAnim.m_flHealthGhost < 0.f)
						tAnim.m_flHealthGhost = flPercent;
					tAnim.m_flHealthGhost = flPercent > tAnim.m_flHealthGhost
						? flPercent
						: Approach(tAnim.m_flHealthGhost, flPercent, 2.2f, flDelta);
				}
			}

			const bool bHealth = tBar.m_eType == EESPBar::Health;
			const float flGhost = bHealth ? tAnim.m_flHealthGhost : flPercent;
			const bool bPulse = !bHealth;
			float flBarY = y;
			switch (tBar.m_iMode)
			{
			case ALIGN_LEFT:
				DrawVerticalBar(pDrawList, x - flSpace - flThickness - lOffset, y, flThickness, h,
					flPercent, flGhost, tBar, flAlpha, m_flAnimTime, bPulse);
				lOffset += flSpace + flThickness;
				break;
			case ALIGN_RIGHT:
				DrawVerticalBar(pDrawList, x + w + flSpace + rOffset, y, flThickness, h,
					flPercent, flGhost, tBar, flAlpha, m_flAnimTime, bPulse);
				rOffset += flSpace + flThickness;
				break;
			case ALIGN_TOP:
				flBarY = y - flSpace - flThickness - tOffset;
				DrawHorizontalBar(pDrawList, x, flBarY, w, flThickness,
					flPercent, flGhost, tBar, flAlpha, m_flAnimTime, bPulse);
				tOffset += flSpace + flThickness;
				break;
			case ALIGN_BOTTOM:
				flBarY = y + h + flSpace + bOffset;
				DrawHorizontalBar(pDrawList, x, flBarY, w, flThickness,
					flPercent, flGhost, tBar, flAlpha, m_flAnimTime, bPulse);
				bOffset += flSpace + flThickness;
				break;
			}
			if (tBar.m_eType != EESPBar::None)
				aBarAnchors[int(tBar.m_eType)] = { tBar.m_iMode, flBarY, std::clamp(flPercent, 0.f, 1.f) };
		}

		int nLeftTop = 0, nLeftMid = 0, nLeftBot = 0;
		int nRightTop = 0, nRightMid = 0, nRightBot = 0;
		bool bPadTop = false, bPadBottom = false;
		for (const auto& tText : tContent.m_vText)
		{
			if (tText.m_eAttachBar != EESPBar::None && (tText.m_iMode == ALIGN_TOP || tText.m_iMode == ALIGN_BOTTOM))
			{
				if (tText.m_iMode == aBarAnchors[int(tText.m_eAttachBar)].m_iMode)
				{
					if (tText.m_iMode == ALIGN_TOP)
						bPadTop = true;
					else
						bPadBottom = true;
				}
				continue;
			}
			switch (tText.m_iMode)
			{
			case ALIGN_TOPLEFT: nLeftTop++; break;
			case ALIGN_LEFT: nLeftMid++; break;
			case ALIGN_BOTTOMLEFT: nLeftBot++; break;
			case ALIGN_TOPRIGHT: nRightTop++; break;
			case ALIGN_RIGHT: nRightMid++; break;
			case ALIGN_BOTTOMRIGHT: nRightBot++; break;
			}
		}
		if (bPadTop)
			tOffset += H::Draw.IndicatorScale(4.f);
		if (bPadBottom)
			bOffset += H::Draw.IndicatorScale(4.f);

		const float flTextPad = H::Draw.IndicatorScale(2.f);
		const float flSideTopY = y - flTextPad;
		const float flLeftBotAnchor = std::max(y + h + flTextPad, flSideTopY + float(nLeftTop + nLeftMid + nLeftBot) * nTall);
		const float flRightBotAnchor = std::max(y + h + flTextPad, flSideTopY + float(nRightTop + nRightMid + nRightBot) * nTall);

		float flLeftTopY = flSideTopY;
		float flLeftMidMinY = flSideTopY + float(nLeftTop) * nTall;
		float flLeftMidMaxY = std::max(flLeftMidMinY, flLeftBotAnchor - float(nLeftBot + nLeftMid) * nTall);
		float flLeftBotY = flLeftBotAnchor;

		float flRightTopY = flSideTopY;
		float flRightMidMinY = flSideTopY + float(nRightTop) * nTall;
		float flRightMidMaxY = std::max(flRightMidMinY, flRightBotAnchor - float(nRightBot + nRightMid) * nTall);
		float flRightBotY = flRightBotAnchor;

		for (const auto& tText : tContent.m_vText)
		{
			const int iMode = tText.m_iMode;
			const Color_t& tColor = tText.m_tColor;
			const Color_t& tOutline = tText.m_tOutline;
			const byte ucBackgroundAlpha = tText.m_ucBackgroundAlpha;
			const EESPBar eAttachBar = tText.m_eAttachBar;
			if (eAttachBar != EESPBar::None && (iMode == ALIGN_TOP || iMode == ALIGN_BOTTOM))
			{
				const auto& tAnchor = aBarAnchors[int(eAttachBar)];
				if (iMode == tAnchor.m_iMode)
				{
					const float flBarX = x + w * tAnchor.m_flPercent;
					DrawESPText(pDrawList, flBarX, tAnchor.m_flY + flThickness * 0.5f, tColor, tOutline, ucBackgroundAlpha, ALIGN_CENTER, tText, flAlpha);
				}
				continue;
			}
			switch (iMode)
			{
			case ALIGN_TOP:
				DrawESPText(pDrawList, m, t - tOffset, tColor, tOutline, ucBackgroundAlpha, ALIGN_BOTTOM, tText, flAlpha);
				tOffset += nTall;
				break;
			case ALIGN_BOTTOM:
				DrawESPText(pDrawList, m, b + bOffset, tColor, tOutline, ucBackgroundAlpha, ALIGN_TOP, tText, flAlpha);
				bOffset += nTall;
				break;
			case ALIGN_TOPLEFT:
				DrawESPText(pDrawList, l - lOffset, flLeftTopY, tColor, tOutline, ucBackgroundAlpha, ALIGN_TOPRIGHT, tText, flAlpha);
				flLeftTopY += nTall;
				break;
			case ALIGN_TOPRIGHT:
				DrawESPText(pDrawList, r + rOffset, flRightTopY, tColor, tOutline, ucBackgroundAlpha, ALIGN_TOPLEFT, tText, flAlpha);
				flRightTopY += nTall;
				break;
			case ALIGN_BOTTOMLEFT:
				DrawESPText(pDrawList, l - lOffset, flLeftBotY, tColor, tOutline, ucBackgroundAlpha, ALIGN_BOTTOMRIGHT, tText, flAlpha);
				flLeftBotY -= nTall;
				break;
			case ALIGN_BOTTOMRIGHT:
				DrawESPText(pDrawList, r + rOffset, flRightBotY, tColor, tOutline, ucBackgroundAlpha, ALIGN_BOTTOMLEFT, tText, flAlpha);
				flRightBotY -= nTall;
				break;
			case ALIGN_LEFT:
			{
				const float flTrack = aBarAnchors[int(eAttachBar)].m_flPercent;
				const float flPos = std::clamp(flSideTopY + h - h * flTrack, flLeftMidMinY, flLeftMidMaxY);
				DrawESPText(pDrawList, l - lOffset, flPos, tColor, tOutline, ucBackgroundAlpha, ALIGN_TOPRIGHT, tText, flAlpha);
				flLeftMidMinY = flPos + nTall;
				flLeftMidMaxY = std::max(flLeftMidMinY, flLeftMidMaxY + nTall);
				break;
			}
			case ALIGN_RIGHT:
			{
				const float flTrack = aBarAnchors[int(eAttachBar)].m_flPercent;
				const float flPos = std::clamp(flSideTopY + h - h * flTrack, flRightMidMinY, flRightMidMaxY);
				DrawESPText(pDrawList, r + rOffset, flPos, tColor, tOutline, ucBackgroundAlpha, ALIGN_TOPLEFT, tText, flAlpha);
				flRightMidMinY = flPos + nTall;
				flRightMidMaxY = std::max(flRightMidMinY, flRightMidMaxY + nTall);
				break;
			}
			}
		}

#ifndef TEXTMODE
		if (bPlayers)
		{
			const float flBadgePad = H::Draw.IndicatorScale(2.f);
			for (const auto& tBadge : tContent.m_vBadges)
			{
				IDirect3DTexture9* pTexture = GetIconTexture(tBadge.m_sTexture);
				if (!pTexture || tBadge.m_flW <= 0.f || tBadge.m_flH <= 0.f)
					continue;
				const ImTextureID pImage = reinterpret_cast<ImTextureID>(pTexture);
				ImVec2 vUV0(tBadge.m_flU0, tBadge.m_flV0), vUV1(tBadge.m_flU1, tBadge.m_flV1);
				if (vUV1.x <= vUV0.x || vUV1.y <= vUV0.y)
					vUV0 = { 0.f, 0.f }, vUV1 = { 1.f, 1.f };
				const ImU32 uTint = ColorToU32(FadeColor(tBadge.m_tColor, flAlpha));

				float flW = 0.f, flH = 0.f;
				if (tBadge.m_eType == EESPBadge::Class)
				{
					flW = flH = roundf(H::Draw.IndicatorScale(18.f));
				}
				else if (tBadge.m_eType == EESPBadge::Weapon)
				{
					const float flScale = H::Draw.IndicatorScale(std::min((w + 40.f) / 2.f, 80.f) / std::max(tBadge.m_flW, tBadge.m_flH * 2.f));
					flW = tBadge.m_flW * flScale;
					flH = tBadge.m_flH * flScale;
				}
				if (flW <= 0.f || flH <= 0.f)
					continue;

				const bool bBottom = tBadge.m_iMode == ALIGN_BOTTOM;
				const float flLeft = floorf(m - flW / 2.f);
				const float flTop = bBottom ? b + bOffset : t - tOffset - flH;
				pDrawList->AddImage(pImage, { flLeft, flTop }, { flLeft + flW, flTop + flH }, vUV0, vUV1, uTint);
				if (bBottom)
					bOffset += flH + flBadgePad;
				else
					tOffset += flH + flBadgePad;
			}
		}
#endif
	}
}
