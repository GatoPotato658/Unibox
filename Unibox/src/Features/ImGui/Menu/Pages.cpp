#include "Pages.h"

#ifndef TEXTMODE

#include "Components.h"
#include "../../AntiCheatCompatibility/AntiCheatCompatibility.h"
#include "../../Configs/Configs.h"
#include "../../Binds/Binds.h"
#include "../../Players/PlayerUtils.h"
#include "../../Misc/AutoQueue/MvmQueue.h"
#include "../../Misc/Radio/Radio.h"
#include "../../Visuals/Zelensky/ZelenskyMode.h"
#include "../../Simulation/ProjectileSimulation/ProjectileSimulation.h"
#include "../../../Utils/Log/Log.h"
#include "../../../Utils/Profiler/Profiler.h"
#if __has_include("../../Misc/ProfileStalker/ProfileStalker.h")
#include "../../Misc/ProfileStalker/ProfileStalker.h"
#define MENU_PROFILE_STALKER
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <unordered_set>

#pragma comment(lib, "comdlg32.lib")

using namespace ImGui;

static bool DebugRow(const char* sLabel)
{
	FLabel(sLabel);
	return FPopupButton(sLabel);
}

static std::atomic<bool> s_bFontDialogOpen = false, s_bFontDialogReady = false;
static std::string s_sFontDialogPath;

static DWORD WINAPI FontDialogThread(LPVOID pOwner)
{
	char sFile[MAX_PATH] = {};
	OPENFILENAMEA tOpen = {};
	tOpen.lStructSize = sizeof(tOpen);
	tOpen.hwndOwner = static_cast<HWND>(pOwner);
	tOpen.lpstrFilter = "Font files (*.ttf;*.otf)\0*.ttf;*.otf\0All files (*.*)\0*.*\0";
	tOpen.lpstrFile = sFile;
	tOpen.nMaxFile = MAX_PATH;
	tOpen.lpstrTitle = "Select font file";
	tOpen.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
	if (GetOpenFileNameA(&tOpen))
	{
		s_sFontDialogPath = sFile;
		s_bFontDialogReady = true;
	}
	s_bFontDialogOpen = false;
	HookActivity::Exit();
	return 0;
}

static void FontPicker()
{
	if (s_bFontDialogReady.exchange(false))
		Vars::Menu::CustomFont.Value = s_sFontDialogPath;

	const bool bOpen = s_bFontDialogOpen;
	const bool bSet = !Vars::Menu::CustomFont.Value.empty();
	const std::string sLabel = bOpen ? "Choosing..." : bSet
		? std::format("Font: {}", TruncateText(std::filesystem::path(Vars::Menu::CustomFont.Value).filename().string(), int(GetWindowWidth() / 3)))
		: "Choose custom font";

	PushTransparent(bOpen);
	if (FButton((sLabel + "##CustomFont").c_str(), bSet ? FButtonEnum::Left : FButtonEnum::None) && !bOpen)
	{
		s_bFontDialogOpen = true;
		HookActivity::Enter();
		if (const HANDLE hThread = CreateThread(nullptr, 0, FontDialogThread, GetMainViewport()->PlatformHandleRaw, 0, nullptr))
			CloseHandle(hThread);
		else
		{
			s_bFontDialogOpen = false;
			HookActivity::Exit();
		}
	}
	PopTransparent();
	if (bSet && FButton("Reset font", FButtonEnum::Right))
		Vars::Menu::CustomFont.Value.clear();
}

static void AimbotGeneral()
{
	if (!PageTable("AimbotGeneral", 2))
		return;

	TableNextColumn();
	if (Section("Targeting"))
	{
		FDropdown(Vars::Aimbot::General::AimType);
		FDropdown(Vars::Aimbot::General::Target);
		FDropdown(Vars::Aimbot::General::Ignore);
		FDropdown(Vars::Aimbot::General::Spare);
		PushTransparent(!(Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Invisible));
		{
			FSlider(Vars::Aimbot::General::IgnoreInvisible);
		}
		PopTransparent();
		PushTransparent(!(Vars::Aimbot::General::Ignore.Value & Vars::Aimbot::General::IgnoreEnum::Unsimulated));
		{
			FSlider(Vars::Aimbot::General::TickTolerance);
		}
		PopTransparent();
		FSlider(Vars::Aimbot::General::MaxTargets);

		Subheader("Selection");
		FDropdown(Vars::Aimbot::General::TargetSelectionHitscan);
		FDropdown(Vars::Aimbot::General::TargetSelectionProjectile);
		FDropdown(Vars::Aimbot::General::TargetSelectionMelee);
	} EndSection();
	if (Section("Aim"))
	{
		FSlider(Vars::Aimbot::General::AimFOV);
		FToggle(Vars::Aimbot::General::FOVCircle);
		PushTransparent(!Vars::Aimbot::General::FOVCircle.Value);
		{
			FColorPicker(Vars::Colors::FOVCircle);
		}
		PopTransparent();
		FDropdown(Vars::Aimbot::General::SmoothCurve);
		FSlider(Vars::Aimbot::General::SmoothCurveAmount);
		FSlider(Vars::Aimbot::General::AssistStrength);
		FToggle(Vars::Aimbot::General::AutoShoot);
		FToggle(Vars::Aimbot::General::LeadAndRestrict);
		PushDisabled(F::AntiCheatCompatibility.Active());
		{
			FToggle(Vars::Aimbot::General::NoSpread);
			FDropdown(Vars::Aimbot::General::NoSpreadMode);
			FTooltip("For remote servers, select Client command (0) when sv_usercmd_custom_random_seed is 0.");
		}
		PopDisabled();
		if (Vars::Aimbot::General::AimType.Value == Vars::Aimbot::General::AimTypeEnum::LegitForBots)
		{
			using namespace Vars::Aimbot::General::LegitForBots;
			FToggle(ShowOptions);
			if (ShowOptions.Value)
			{
				Subheader("legitforbots");
				FSlider(SkillLevel);
				FSlider(ReactionTime);
				FSlider(ReactionVariation);
				FSlider(TrackingSpeed);
				FSlider(FlickSpeed);
				FSlider(AimError);
				FSlider(Overshoot);
				FSlider(FireTolerance);
				FSlider(TriggerDelay);
				FSlider(CorrectionRate);
				FToggle(AvoidFriendlyFire);
			}
		}
	} EndSection();

	TableNextColumn();
	if (Section("Crithack"))
	{
		PushDisabled(F::AntiCheatCompatibility.Active());
		{
			FToggle(Vars::CritHack::ForceCrits);
			FToggle(Vars::CritHack::AvoidRandomCrits);
			FToggle(Vars::CritHack::AlwaysMeleeCrit);
			FToggle(Vars::CritHack::CritEffects);
		}
		PopDisabled();
	} EndSection();
	if (Section("Backtrack"))
	{
		PushDisabled(F::AntiCheatCompatibility.Active());
		{
			FSlider(Vars::Backtrack::Latency);
			FSlider(Vars::Backtrack::Interp);
			FSlider(Vars::Backtrack::Window);
		}
		PopDisabled();
	} EndSection();
	if (Vars::Debug::Options.Value)
	{
		if (Section("Debug##General"))
		{
			if (DebugRow("Aimbot"))
			{
				FDropdown(Vars::Aimbot::General::AimHoldsFire);
				FSlider(Vars::Aimbot::General::MoveSimAccuracy);
				FTooltip("high = cpu rape, low = misswaffen");
				FSlider(Vars::Aimbot::General::NoSpreadOffset);
				FSlider(Vars::Aimbot::General::NoSpreadAverage);
				FSlider(Vars::Aimbot::General::NoSpreadInterval);
				FSlider(Vars::Aimbot::General::NoSpreadBackupInterval);

				EndPopup();
			}
			if (DebugRow("Backtrack"))
			{
				FSlider(Vars::Backtrack::Offset);

				EndPopup();
			}
		} EndSection();
	}

	EndTable();
}

static void AimbotWeapons()
{
	if (!PageTable("AimbotWeapons", 2))
		return;

	TableNextColumn();
	if (Section("Hitscan"))
	{
		FDropdown(Vars::Aimbot::Hitscan::Hitboxes);
		FDropdown(Vars::Aimbot::Hitscan::MultipointHitboxes);
		FSlider(Vars::Aimbot::Hitscan::MultipointScale);
		FDropdown(Vars::Aimbot::Hitscan::Modifiers);
		PushTransparent(!(Vars::Aimbot::Hitscan::Modifiers.Value & Vars::Aimbot::Hitscan::ModifiersEnum::Tapfire));
		{
			FSlider(Vars::Aimbot::Hitscan::TapfireDistance);
		}
		PopTransparent();
		FToggle(Vars::Aimbot::Hitscan::BoneReconstruction);
		FTooltip("Rebuilds target bones from the simulated pose instead of using the engine bone cache.");
		FToggle(Vars::Debug::SpyAimModel);
		FTooltip("Aims at the real spy skeleton of disguised spies instead of the disguise model.");
		FToggle(Vars::Aimbot::Hitscan::ForwardTrack);
		FTooltip("Tries one predicted pose when no recorded pose offers a shot.");
		FToggle(Vars::Aimbot::Hitscan::SpreadOptimization);
		FTooltip("Shifts the aim point so the most pellets of the spread pattern land on the target. Only used when nospread is not correcting the shot.");
		PushTransparent(!Vars::Aimbot::Hitscan::SpreadOptimization.Value);
		{
			FSlider(Vars::Aimbot::Hitscan::SpreadHitChance);
		}
		PopTransparent();
	} EndSection();
	if (Section("Melee"))
	{
		FToggle(Vars::Aimbot::Melee::AutoBackstab);
		FToggle(Vars::Aimbot::Melee::IgnoreRazorback);
		FToggle(Vars::Aimbot::Melee::SwingPrediction);
		FToggle(Vars::Aimbot::Melee::WhipTeam);
	} EndSection();
	if (Vars::Debug::Options.Value)
	{
		if (Section("Debug##Weapons"))
		{
			if (DebugRow("Hitscan"))
			{
				FDropdown(Vars::Aimbot::Hitscan::ForwardTrackMode);
				FToggle(Vars::Aimbot::Hitscan::ForwardTrackAirOnly);
				FDropdown(Vars::Aimbot::Hitscan::PeekCheck, FDropdownEnum::None, 0, &Hovered); FTooltip("Requires the selected aim point to also be visible from the earlier peek position.", Hovered);
				FSlider(Vars::Aimbot::Hitscan::PeekAmount);
				FSlider(Vars::Aimbot::Hitscan::BoneSizeSubtract);
				FSlider(Vars::Aimbot::Hitscan::BoneSizeMinimumScale);

				EndPopup();
			}
			if (DebugRow("Projectile"))
			{
				FSlider(Vars::Aimbot::Projectile::VelocityAverageCount);
				FSlider(Vars::Aimbot::Projectile::VerticalShift);
				FSlider(Vars::Aimbot::Projectile::DragOverride);
				FSlider(Vars::Aimbot::Projectile::TimeOverride);
				FToggle(Vars::Aimbot::Projectile::LobAnglesUnderpredict);
#ifdef PROJ_PROFILER
				FToggle(Vars::Aimbot::Projectile::LagProfile);
				FSlider(Vars::Aimbot::Projectile::LagProfileFPS);
				FTooltip("writes unibox/ProjLag.txt when fps drops below this");
#endif

				Subheader("Huntsman");
				FSlider(Vars::Aimbot::Projectile::HuntsmanLerp);
				FSlider(Vars::Aimbot::Projectile::HuntsmanLerpLow);
				FSlider(Vars::Aimbot::Projectile::HuntsmanAdd);
				FSlider(Vars::Aimbot::Projectile::HuntsmanAddLow);
				FSlider(Vars::Aimbot::Projectile::HuntsmanClamp);
				FToggle(Vars::Aimbot::Projectile::HuntsmanPullPoint);
				FToggle(Vars::Aimbot::Projectile::HuntsmanPullNoZ);

				EndPopup();
			}
			if (DebugRow("Splash"))
			{
				PushTransparent(Vars::Aimbot::Projectile::SplashMode.Value != Vars::Aimbot::Projectile::SplashModeEnum::Trace);
				{
					FSlider(Vars::Aimbot::Projectile::SplashPointsDirect);
					FSlider(Vars::Aimbot::Projectile::SplashPointsArc);
					FSlider(Vars::Aimbot::Projectile::SplashRotateX, FSliderEnum::None, Vars::Aimbot::Projectile::SplashRotateX[DEFAULT_BIND] < 0.f ? "random" : "%g");
					FSlider(Vars::Aimbot::Projectile::SplashRotateY, FSliderEnum::None, Vars::Aimbot::Projectile::SplashRotateY[DEFAULT_BIND] < 0.f ? "random" : "%g");
				}
				PopTransparent();
				PushTransparent(Vars::Aimbot::Projectile::SplashMode.Value != Vars::Aimbot::Projectile::SplashModeEnum::Face);
				{
					FSlider(Vars::Aimbot::Projectile::SplashDensityDirect);
					FSlider(Vars::Aimbot::Projectile::SplashDensityArc);
					FSlider(Vars::Aimbot::Projectile::SplashSamplesCutoff);
				}
				PopTransparent();
				FSlider(Vars::Aimbot::Projectile::SplashAirCount, FSliderEnum::None, !Vars::Aimbot::Projectile::SplashAirCount[DEFAULT_BIND] ? "random" : "%i");

				Subheader("Restrict");
				FSlider(Vars::Aimbot::Projectile::SplashRestrictDirect);
				FSlider(Vars::Aimbot::Projectile::SplashRestrictArc);
				FSlider(Vars::Aimbot::Projectile::SplashRestrictFirst);

				EndPopup();
			}
			if (DebugRow("Strafe"))
			{
				FSlider(Vars::Aimbot::Projectile::GroundSamples);
				FSlider(Vars::Aimbot::Projectile::AirSamples);
#ifdef _DEBUG
				FDropdown(Vars::Aimbot::Projectile::NeuralPrediction);
				PushTransparent(Vars::Aimbot::Projectile::NeuralPrediction.Value == Vars::Aimbot::Projectile::NeuralPredictionEnum::Off);
				{
					FDropdown(Vars::Aimbot::Projectile::NeuralBackend);
					FToggle(Vars::Aimbot::Projectile::NeuralOnlineLearning);
					FSlider(Vars::Aimbot::Projectile::NeuralMaxUncertainty);
					FSlider(Vars::Aimbot::Projectile::NeuralOnlineLR);
					FToggle(Vars::Aimbot::Projectile::NeuralSaveCheckpoints);
				}
				PopTransparent();
#endif

				EndPopup();
			}
			if (DebugRow("Projectile misc"))
			{
				FSlider(Vars::Aimbot::Projectile::DeltaCount);
				FDropdown(Vars::Aimbot::Projectile::DeltaMode);
				FToggle(Vars::Aimbot::Projectile::AccountPing);
				FToggle(Vars::Aimbot::Projectile::AutodetAccountPing);

				EndPopup();
			}
			if (DebugRow("Melee"))
			{
				FSlider(Vars::Aimbot::Melee::SwingTicks);
				FToggle(Vars::Aimbot::Melee::SwingPredictLag);
				FToggle(Vars::Aimbot::Melee::SwingAccountPing);
				FDropdown(Vars::Aimbot::Melee::SwingValidateMode);
				FDropdown(Vars::Aimbot::Melee::BackstabFlags);

				EndPopup();
			}
		} EndSection();
	}

	TableNextColumn();
	if (Section("Projectile"))
	{
		FDropdown(Vars::Aimbot::Projectile::StrafePrediction);
		FDropdown(Vars::Aimbot::Projectile::SplashPrediction);
		FDropdown(Vars::Aimbot::Projectile::Hitboxes);
		FDropdown(Vars::Aimbot::Projectile::SplashMode);
		FDropdown(Vars::Aimbot::Projectile::Modifiers);
		FSlider(Vars::Aimbot::Projectile::MaxSimulationTime);
		FTooltip("Longer = less accuracy, shorter = less shoot candidates");
		PushTransparent(!Vars::Aimbot::Projectile::StrafePrediction.Value);
		{
			FSlider(Vars::Aimbot::Projectile::HitChance);
		}
		PopTransparent();
		FSlider(Vars::Aimbot::Projectile::SplashRadius);
		PushTransparent(!Vars::Aimbot::Projectile::AutoRelease.Value);
		{
			FSlider(Vars::Aimbot::Projectile::AutoRelease);
		}
		PopTransparent();

		Subheader("Utility");
		FDropdown(Vars::Aimbot::Projectile::AutoDetonate);
		FTooltip("WARNING: \"Aim at stickies\" silently snaps your view to stickies so the Scottish Resistance can detonate them. This is a blatant feature.");
		FSlider(Vars::Aimbot::Projectile::AutodetRadius);
		FDropdown(Vars::Aimbot::Projectile::AutoAirblast);
		FToggle(Vars::Aimbot::Projectile::GrapplingHookAim);
		FSlider(Vars::Aimbot::Projectile::AutoSCMetalAmount);
	} EndSection();

	EndTable();
}

static void AimbotSupport()
{
	if (!PageTable("AimbotSupport", 2))
		return;

	TableNextColumn();
	if (Section("Healing"))
	{
		FDropdown(Vars::Aimbot::Healing::HealPriority);
		FDropdown(Vars::Aimbot::Healing::DangerIgnore);
		FToggle(Vars::Aimbot::Healing::AutoHeal);
		FToggle(Vars::Aimbot::Healing::AutoArrow);
		PushTransparent(!Vars::Aimbot::Healing::AutoArrow.Value);
		{
			FToggleSlider(Vars::Aimbot::Healing::AutoSwitch, Vars::Aimbot::Healing::AutoSwitchHealth);
			FTooltip("Automatically switch to crossbow and heal if target is below the selected health percent and has resistance or invulnerability or medigun does not have enough charges.");
		}
		PopTransparent();
		FToggle(Vars::Aimbot::Healing::AutoSandvich);

		Subheader("Activation");
		FToggle(Vars::Aimbot::Healing::AutoVaccinator);
		FToggle(Vars::Aimbot::Healing::ActivateOnVoice);
		FToggle(Vars::Aimbot::Healing::ActivateFriendsOnly);
		FSlider(Vars::Aimbot::Healing::ActivationHealthPercent, FSliderEnum::None, Vars::Aimbot::Healing::ActivationHealthPercent[DEFAULT_BIND] <= 0.f ? "Off" : "%g%%");
	} EndSection();
	if (Vars::Debug::Options.Value)
	{
		if (Section("Debug##Support"))
		{
			if (DebugRow("Vaccinator scales"))
			{
				FSlider(Vars::Aimbot::Healing::AutoVaccinatorBulletScale);
				FSlider(Vars::Aimbot::Healing::AutoVaccinatorBlastScale);
				FSlider(Vars::Aimbot::Healing::AutoVaccinatorFireScale);
				FToggle(Vars::Aimbot::Healing::AutoVaccinatorFlamethrowerDamageOnly);

				EndPopup();
			}
		} EndSection();
	}

	TableNextColumn();
	if (Section("Engineer"))
	{
		FDropdown(Vars::Aimbot::AutoEngie::AutoRepair);
		FDropdown(Vars::Aimbot::AutoEngie::AutoUpgrade);
		FSlider(Vars::Aimbot::AutoEngie::AutoUpgradeSentryLVL);
		FSlider(Vars::Aimbot::AutoEngie::AutoUpgradeDispenserLVL);
		FSlider(Vars::Aimbot::AutoEngie::AutoUpgradeTeleporterLVL);
	} EndSection();
	if (Section("Zombie infection"))
	{
		FDropdown(Vars::Aimbot::Zombie::Abilities);
		FToggle(Vars::Aimbot::Zombie::AutoCast);
		FSlider(Vars::Aimbot::Zombie::MaxDistance, FSliderEnum::None, Vars::Aimbot::Zombie::MaxDistance[DEFAULT_BIND] <= 0.f ? "Auto" : "%g");
		FTooltip("Aims the Sniper spit, Spy EMP, Pyro spew and Heavy rock abilities on zi_ maps. Needs an aim type other than off. Auto = no distance limit besides what the projectile can reach.");
	} EndSection();
	if (Section("Passtime"))
	{
		FDropdown(Vars::Aimbot::Passtime::Mode);
		FDropdown(Vars::Aimbot::Passtime::PassPreference);
		FToggle(Vars::Aimbot::Passtime::AutoThrow);
		FDropdown(Vars::Aimbot::Passtime::Arc);
		FSlider(Vars::Aimbot::Passtime::MaxGoalDistance, FSliderEnum::None, Vars::Aimbot::Passtime::MaxGoalDistance[DEFAULT_BIND] <= 0.f ? "Auto" : "%g");
		FSlider(Vars::Aimbot::Passtime::PreferGoalDistance, FSliderEnum::None, Vars::Aimbot::Passtime::PreferGoalDistance[DEFAULT_BIND] <= 0.f ? "Auto" : "%g");
		FSlider(Vars::Aimbot::Passtime::MinPassGain, FSliderEnum::None, Vars::Aimbot::Passtime::MinPassGain[DEFAULT_BIND] <= 0.f ? "Auto" : "%g");
		FSlider(Vars::Aimbot::Passtime::PressureRange, FSliderEnum::None, Vars::Aimbot::Passtime::PressureRange[DEFAULT_BIND] <= 0.f ? "Auto" : "%g");
		FTooltip("Jack throws: shoots goals when a collision free arc exists, otherwise passes to a teammate the game can lock. Auto values come from the game: max goal distance = whatever the throw can reach, prefer goal within = the class' flat ground throw range (speed^2 / gravity), min pass gain = tf_passtime_ball_seek_range, pressure range = tf_passtime_pack_range.");
	} EndSection();

	EndTable();
}

static void ApplyCurrentTrajectory()
{
	auto pLocal = H::Entities.GetLocal();
	auto pWeapon = H::Entities.GetWeapon();
	if (!pLocal || !pWeapon)
		return;

	ProjectileInfo tProjInfo = {};
	bool bOriginal = Vars::Visuals::Trajectory::Override.Value;
	Vars::Visuals::Trajectory::Override.Value = false;
	bool bSetup = F::ProjSim.GetInfo(pLocal, pWeapon, {}, tProjInfo, ProjSimEnum::Interp)
		&& F::ProjSim.Initialize(tProjInfo, false);
	Vars::Visuals::Trajectory::Override.Value = bOriginal;
	if (!bSetup)
		return;

	Vec3 vLocalEye = pLocal->GetEyePosition();
	Vec3 vOffset = tProjInfo.m_vPos - vLocalEye; vOffset.y *= -1;
	float flForwardRedirect = 0.f, flForwardCutoff = 0.f;
	switch (tProjInfo.m_uType)
	{
	case FNV1A::Hash32Const("models/weapons/w_models/w_rocket.mdl"):
	case FNV1A::Hash32Const("models/weapons/w_models/w_drg_ball.mdl"):
	case FNV1A::Hash32Const("models/weapons/w_models/w_flaregun_shell.mdl"):
	case FNV1A::Hash32Const("models/weapons/w_models/w_arrow.mdl"):
	case FNV1A::Hash32Const("models/weapons/w_models/w_syringe_proj.mdl"):
	case FNV1A::Hash32Const("models/weapons/w_models/w_repair_claw.mdl"):
		flForwardRedirect = 2000.f, flForwardCutoff = 0.1f; break;
	case FNV1A::Hash32Const("models/weapons/c_models/c_flameball/c_flameball.mdl"):
	{
		static auto tf_fireball_distance = H::ConVars.FindVar("tf_fireball_distance");
		flForwardRedirect = tf_fireball_distance ? tf_fireball_distance->GetFloat() : 0.f, flForwardCutoff = 1.f;
	}
	}
	physics_performanceparams_t params = {}; F::ProjSim.m_pEnv->GetPerformanceSettings(&params);
	Vec3 vVelocity, vAngVelocity; F::ProjSim.m_pObj->GetVelocity(&vVelocity, &vAngVelocity);

	Vars::Visuals::Trajectory::OffsetX[DEFAULT_BIND] = vOffset.x;
	Vars::Visuals::Trajectory::OffsetY[DEFAULT_BIND] = vOffset.y;
	Vars::Visuals::Trajectory::OffsetZ[DEFAULT_BIND] = vOffset.z;
	Vars::Visuals::Trajectory::ForwardRedirect[DEFAULT_BIND] = flForwardRedirect;
	Vars::Visuals::Trajectory::ForwardCutoff[DEFAULT_BIND] = flForwardCutoff;
	Vars::Visuals::Trajectory::Hull[DEFAULT_BIND] = tProjInfo.m_vHull.x;
	Vars::Visuals::Trajectory::Speed[DEFAULT_BIND] = vVelocity.x;
	Vars::Visuals::Trajectory::Gravity[DEFAULT_BIND] = tProjInfo.m_flGravity;
	Vars::Visuals::Trajectory::LifeTime[DEFAULT_BIND] = tProjInfo.m_flLifetime;
	Vars::Visuals::Trajectory::UpVelocity[DEFAULT_BIND] = vVelocity.z;
	Vars::Visuals::Trajectory::AngularVelocityX[DEFAULT_BIND] = vAngVelocity.x;
	Vars::Visuals::Trajectory::AngularVelocityY[DEFAULT_BIND] = vAngVelocity.y;
	Vars::Visuals::Trajectory::AngularVelocityZ[DEFAULT_BIND] = vAngVelocity.z;
	Vars::Visuals::Trajectory::Drag[DEFAULT_BIND] = F::ProjSim.m_pObj->m_dragCoefficient;
	Vars::Visuals::Trajectory::DragX[DEFAULT_BIND] = F::ProjSim.m_pObj->m_dragBasis.x;
	Vars::Visuals::Trajectory::DragY[DEFAULT_BIND] = F::ProjSim.m_pObj->m_dragBasis.y;
	Vars::Visuals::Trajectory::DragZ[DEFAULT_BIND] = F::ProjSim.m_pObj->m_dragBasis.z;
	Vars::Visuals::Trajectory::AngularDragX[DEFAULT_BIND] = F::ProjSim.m_pObj->m_angDragBasis.x;
	Vars::Visuals::Trajectory::AngularDragY[DEFAULT_BIND] = F::ProjSim.m_pObj->m_angDragBasis.y;
	Vars::Visuals::Trajectory::AngularDragZ[DEFAULT_BIND] = F::ProjSim.m_pObj->m_angDragBasis.z;
	Vars::Visuals::Trajectory::MaxVelocity[DEFAULT_BIND] = params.maxVelocity;
	Vars::Visuals::Trajectory::MaxAngularVelocity[DEFAULT_BIND] = params.maxAngularVelocity;
}

static void PathColors(ConfigVar<Color_t>& tVisible, ConfigVar<Color_t>& tOccluded)
{
	FColorPicker(tVisible);
	FColorPicker(tOccluded);
}

static void AimbotDraw()
{
	if (!PageTable("AimbotDraw", 2))
		return;

	TableNextColumn();
	if (Section("Line"))
	{
		FToggle(Vars::Visuals::Line::TracersEnabled);
		PathColors(Vars::Colors::Line, Vars::Colors::LineIgnoreZ);
		FSlider(Vars::Visuals::Line::DrawDuration);
	} EndSection();
	if (Section("Hitbox"))
	{
		FDropdown(Vars::Visuals::Hitbox::BonesEnabled);
		FLabel("Target edge");
		PathColors(Vars::Colors::TargetHitboxEdge, Vars::Colors::TargetHitboxEdgeIgnoreZ);
		FLabel("Target face");
		PathColors(Vars::Colors::TargetHitboxFace, Vars::Colors::TargetHitboxFaceIgnoreZ);
		FLabel("Bone edge");
		PathColors(Vars::Colors::BoneHitboxEdge, Vars::Colors::BoneHitboxEdgeIgnoreZ);
		FLabel("Bone face");
		PathColors(Vars::Colors::BoneHitboxFace, Vars::Colors::BoneHitboxFaceIgnoreZ);

		Subheader("Bounds");
		FDropdown(Vars::Visuals::Hitbox::BoundsEnabled);
		FLabel("Bounds edge");
		PathColors(Vars::Colors::BoundHitboxEdge, Vars::Colors::BoundHitboxEdgeIgnoreZ);
		FLabel("Bounds face");
		PathColors(Vars::Colors::BoundHitboxFace, Vars::Colors::BoundHitboxFaceIgnoreZ);
		FSlider(Vars::Visuals::Hitbox::DrawDuration);
	} EndSection();
	if (Section("Hitmarker"))
	{
		FToggle(Vars::Visuals::Hitmarker::Enabled);
		PushTransparent(!Vars::Visuals::Hitmarker::Enabled.Value);
		{
			FDropdown(Vars::Visuals::Hitmarker::Mode);
			FToggle(Vars::Visuals::Hitmarker::ShowDamage);
			FColorPicker(Vars::Colors::Hitmarker);
			FColorPicker(Vars::Colors::HitmarkerCritical);
			FColorPicker(Vars::Colors::HitmarkerKill);
		}
		PopTransparent();
	} EndSection();
	if (Vars::Debug::Options.Value)
	{
		if (Section("Debug##Draw"))
		{
			if (DebugRow("Paths"))
			{
				FDropdown(Vars::Visuals::Prediction::RealPath, FDropdownEnum::None, -56);
				PathColors(Vars::Colors::RealPath, Vars::Colors::RealPathIgnoreZ);
				FSlider(Vars::Visuals::Path::SeparatorSpacing);
				FSlider(Vars::Visuals::Path::SeparatorLength);

				EndPopup();
			}
			if (DebugRow("Trajectory override"))
			{
				FToggle(Vars::Visuals::Trajectory::Override);
				bool bApply = FButton("Apply current");
				FSDropdown(Vars::Visuals::Trajectory::Type);
				FSlider(Vars::Visuals::Trajectory::OffsetX);
				FSlider(Vars::Visuals::Trajectory::OffsetY);
				FSlider(Vars::Visuals::Trajectory::OffsetZ);
				FSlider(Vars::Visuals::Trajectory::ForwardRedirect);
				FSlider(Vars::Visuals::Trajectory::ForwardCutoff);
				FSlider(Vars::Visuals::Trajectory::Hull);
				FSlider(Vars::Visuals::Trajectory::Speed);
				FSlider(Vars::Visuals::Trajectory::Gravity);
				FSlider(Vars::Visuals::Trajectory::LifeTime);
				FSlider(Vars::Visuals::Trajectory::UpVelocity);
				FSlider(Vars::Visuals::Trajectory::AngularVelocityX);
				FSlider(Vars::Visuals::Trajectory::AngularVelocityY);
				FSlider(Vars::Visuals::Trajectory::AngularVelocityZ);
				FSlider(Vars::Visuals::Trajectory::Drag);
				FSlider(Vars::Visuals::Trajectory::DragX);
				FSlider(Vars::Visuals::Trajectory::DragY);
				FSlider(Vars::Visuals::Trajectory::DragZ);
				FSlider(Vars::Visuals::Trajectory::AngularDragX);
				FSlider(Vars::Visuals::Trajectory::AngularDragY);
				FSlider(Vars::Visuals::Trajectory::AngularDragZ);
				FSlider(Vars::Visuals::Trajectory::MaxVelocity);
				FSlider(Vars::Visuals::Trajectory::MaxAngularVelocity);
				if (bApply)
					ApplyCurrentTrajectory();

				EndPopup();
			}
		} EndSection();
	}

	TableNextColumn();
	if (Section("Prediction"))
	{
		FDropdown(Vars::Visuals::Prediction::PlayerPath, FDropdownEnum::None, -56);
		PathColors(Vars::Colors::PlayerPath, Vars::Colors::PlayerPathIgnoreZ);
		FDropdown(Vars::Visuals::Prediction::ProjectilePath, FDropdownEnum::None, -56);
		PathColors(Vars::Colors::ProjectilePath, Vars::Colors::ProjectilePathIgnoreZ);
		FDropdown(Vars::Visuals::Prediction::BestPath, FDropdownEnum::None, -56);
		PathColors(Vars::Colors::BestPath, Vars::Colors::BestPathIgnoreZ);
		PushTransparent(!Vars::Visuals::Prediction::BestPath.Value);
		{
			FToggle(Vars::Visuals::Prediction::BestPathPreview);
		}
		PopTransparent();
		FToggle(Vars::Visuals::Prediction::SwingLines);
		FSlider(Vars::Visuals::Prediction::PlayerDrawDuration, FSliderEnum::None, !Vars::Visuals::Prediction::PlayerDrawDuration[DEFAULT_BIND] ? "timed" : "%g");
		FSlider(Vars::Visuals::Prediction::ProjectileDrawDuration, FSliderEnum::None, !Vars::Visuals::Prediction::ProjectileDrawDuration[DEFAULT_BIND] ? "timed" : "%g");

		Subheader("Aim position");
		FToggle(Vars::Visuals::Prediction::BestAimPos);
		FColorPicker(Vars::Colors::AimPosColor);
		PushTransparent(!Vars::Visuals::Prediction::BestAimPos.Value);
		{
			FDropdown(Vars::Visuals::Prediction::AimPosStyle);
			FSlider(Vars::Visuals::Prediction::AimPosSize);
			FSlider(Vars::Visuals::Prediction::AimPosThickness);
			FToggle(Vars::Visuals::Prediction::AimPosOutline);
		}
		PopTransparent();
	} EndSection();
	if (Section("Simulation"))
	{
		FDropdown(Vars::Visuals::Simulation::TrajectoryPath, FDropdownEnum::None, -56);
		PathColors(Vars::Colors::TrajectoryPath, Vars::Colors::TrajectoryPathIgnoreZ);
		FDropdown(Vars::Visuals::Simulation::ShotPath, FDropdownEnum::None, -56);
		PathColors(Vars::Colors::ShotPath, Vars::Colors::ShotPathIgnoreZ);
		FDropdown(Vars::Visuals::Simulation::SplashRadius, FDropdownEnum::None, -56);
		PathColors(Vars::Colors::SplashRadius, Vars::Colors::SplashRadiusIgnoreZ);
		FToggle(Vars::Visuals::Simulation::ProjectileCamera);
		FToggle(Vars::Visuals::Simulation::SpyCamera);
		FToggle(Vars::Visuals::Simulation::Box);
	} EndSection();

	EndTable();
}

static void VisualsView()
{
	if (!PageTable("VisualsView", 2))
		return;

	TableNextColumn();
	if (Section("Interface"))
	{
		FDropdown(Vars::Visuals::UI::StreamerMode);
		FDropdown(Vars::Visuals::UI::ChatTags, FDropdownEnum::None, -28);
		FColorPicker(Vars::Colors::Local);
		FToggle(Vars::Visuals::UI::RevealScoreboard);
		FToggle(Vars::Visuals::UI::ScoreboardUtility);
		FToggle(Vars::Visuals::UI::ScoreboardColors);
		FToggle(Vars::Visuals::UI::CleanScreenshots);
		FToggle(Vars::Visuals::AntiObs::Enabled);
		FToggle(Vars::Visuals::Other::KillstreakWeapons);
	} EndSection();
	if (Section("Camera"))
	{
		PushTransparent(!Vars::Visuals::UI::FieldOfView.Value);
		{
			FSlider(Vars::Visuals::UI::FieldOfView);
		}
		PopTransparent();
		PushTransparent(!Vars::Visuals::UI::ZoomFieldOfView.Value);
		{
			FSlider(Vars::Visuals::UI::ZoomFieldOfView);
		}
		PopTransparent();
		PushTransparent(!Vars::Visuals::UI::AspectRatio.Value);
		{
			FSlider(Vars::Visuals::UI::AspectRatio);
		}
		PopTransparent();
	} EndSection();
	if (Section("Radar"))
	{
		FToggle(Vars::Radar::Enabled);
		PushTransparent(!Vars::Radar::Enabled.Value);
		{
			FSlider(Vars::Radar::Range);
			FToggle(Vars::Radar::DrawMap);
			FToggle(Vars::Radar::RotateMap);
			FToggle(Vars::Radar::ShowTeammates);
			FDropdown(Vars::Radar::PlayerStyle);
			FSlider(Vars::Radar::IconSize);
		}
		PopTransparent();
	} EndSection();

	TableNextColumn();
	if (Section("Thirdperson"))
	{
		FToggle(Vars::Visuals::Thirdperson::Enabled);
		FToggle(Vars::Visuals::Thirdperson::Crosshair);
		FToggle(Vars::Visuals::Thirdperson::Collision);
		FToggle(Vars::Visuals::Thirdperson::AutoZombie);
		FSlider(Vars::Visuals::Thirdperson::Distance);
		FSlider(Vars::Visuals::Thirdperson::Right);
		FSlider(Vars::Visuals::Thirdperson::Up);
		if (Vars::Debug::Options.Value)
			FToggle(Vars::Visuals::Thirdperson::Scale);
	} EndSection();
	if (Section("Viewmodel"))
	{
		FToggle(Vars::Visuals::Viewmodel::CrosshairAim);
		FToggle(Vars::Visuals::Viewmodel::ViewmodelAim);
		FSlider(Vars::Visuals::Viewmodel::OffsetX);
		FSlider(Vars::Visuals::Viewmodel::OffsetY);
		FSlider(Vars::Visuals::Viewmodel::OffsetZ);
		FSlider(Vars::Visuals::Viewmodel::Pitch);
		FSlider(Vars::Visuals::Viewmodel::Yaw);
		FSlider(Vars::Visuals::Viewmodel::Roll);
		FSlider(Vars::Visuals::Viewmodel::FieldOfView);
		PushTransparent(!Vars::Visuals::Viewmodel::SwayScale.Value || !Vars::Visuals::Viewmodel::SwayInterp.Value);
		{
			FSlider(Vars::Visuals::Viewmodel::SwayScale);
			FSlider(Vars::Visuals::Viewmodel::SwayInterp);
		}
		PopTransparent();
	} EndSection();
	if (Section("Zelensky Mode"))
	{
		FToggle(Vars::Visuals::Zelensky::Enabled);
		PushTransparent(!Vars::Visuals::Zelensky::Enabled.Value);
		{
			FToggle(Vars::Visuals::Zelensky::KazotskyKick);
			FToggle(Vars::Visuals::Zelensky::HideCosmetics);
			FToggle(Vars::Visuals::Zelensky::ViewmodelArms);
			FToggle(Vars::Visuals::Zelensky::AutoScale);
			FSlider(Vars::Visuals::Zelensky::Scale);
		}
		PopTransparent();
		if (FButton("Reload zelensky.ubxm"))
			F::ZelenskyMode.RequestReload();
		TextDisabled("%s", F::ZelenskyMode.GetStatus().c_str());
	} EndSection();

	EndTable();
}

static void VisualsWorld()
{
	if (!PageTable("VisualsWorld", 2))
		return;

	using namespace Vars::Visuals::World;
	auto fModulation = [](ConfigVar<Color_t>& tColor, int iFlag, int iFlags)
	{
		PushTransparent(!(Modulations.Value & iFlag));
		FColorPicker(tColor, iFlags);
		PopTransparent();
	};
	auto fTrigger = [](ConfigVar<Color_t>& tColor, int iFlag, int iFlags)
	{
		PushTransparent(!(ShowTriggers.Value & iFlag));
		FColorPicker(tColor, iFlags);
		PopTransparent();
	};

	TableNextColumn();
	if (Section("World"))
	{
		FSDropdown(WorldTexture);
		FSDropdown(SkyboxChanger);
		FToggle(NearPropFade);
		FToggle(NoPropFade);
		FDropdown(Precipitation, { "Off", "Ash", "Snowfall" }, { PrecipitationEnum::Off, PrecipitationEnum::Ash, PrecipitationEnum::Snowfall });
		PushTransparent(!IsPrecipitationEnabled(Precipitation.Value));
		{
			FSlider(PrecipitationIntensity);
			FSlider(PrecipitationWindSpeed);
			FSlider(PrecipitationWindDirection);
		}
		PopTransparent();

		Subheader("Modulation");
		FDropdown(Modulations);
		fModulation(Vars::Colors::WorldModulation, ModulationsEnum::World, FColorPickerEnum::Left);
		fModulation(Vars::Colors::SkyModulation, ModulationsEnum::Sky, FColorPickerEnum::Right);
		fModulation(Vars::Colors::PropModulation, ModulationsEnum::Prop, FColorPickerEnum::Left);
		fModulation(Vars::Colors::ParticleModulation, ModulationsEnum::Particle, FColorPickerEnum::Right);
		fModulation(Vars::Colors::FogModulation, ModulationsEnum::Fog, FColorPickerEnum::Left);
	} EndSection();
	if (Section("Effects"))
	{
		FSDropdown(Vars::Visuals::Effects::BulletTracer);
		FSDropdown(Vars::Visuals::Effects::CritTracer);
		FSDropdown(Vars::Visuals::Effects::MedigunBeam);
		FSDropdown(Vars::Visuals::Effects::MedigunCharge);
		FSDropdown(Vars::Visuals::Effects::ProjectileTrail);
		FDropdown(Vars::Visuals::Effects::SpellFootsteps, FDropdownEnum::None, -28);
		FColorPicker(Vars::Colors::SpellFootstep, FColorPickerEnum::NoTooltip);
		FDropdown(Vars::Visuals::Effects::RagdollEffects);
		FToggle(Vars::Visuals::Effects::DrawIconsThroughWalls);
		FToggle(Vars::Visuals::Effects::DrawDamageNumbersThroughWalls);
	} EndSection();

	TableNextColumn();
	if (Section("Removals"))
	{
		FToggle(Vars::Visuals::Removals::Interpolation);
		PushTransparent(Vars::Visuals::Removals::Interpolation.Value);
		{
			FToggle(Vars::Visuals::Removals::Lerp);
		}
		PopTransparent();
		FToggle(Vars::Visuals::Removals::Disguises);
		FToggle(Vars::Visuals::Removals::Taunts);
		FToggle(Vars::Visuals::Removals::Scope);
		FToggle(Vars::Visuals::Removals::PostProcessing);
		FToggle(Vars::Visuals::Removals::ScreenOverlays);
		FToggle(Vars::Visuals::Removals::ScreenEffects);
		FToggle(Vars::Visuals::Removals::ViewPunch);
		FToggle(Vars::Visuals::Removals::AngleForcing);
		FToggle(Vars::Visuals::Removals::Ragdolls);
		FToggle(Vars::Visuals::Removals::Gibs);
		FToggle(Vars::Visuals::Removals::MOTD);
	} EndSection();
	if (Section("Ultra Toaster"))
	{
		using namespace Vars::Visuals::UltraToaster;

		FToggle(Enabled);
		FTooltip("Simplifies client-side rendering while playing.");
		PushTransparent(!Enabled.Value);
		{
			FSlider(PlayerLODBias);
			FTooltip("Selects lower-detail geometry for other players before bone setup. Zero uses the game's usual detail.");
			FToggle(PlayerShadows);
			FTooltip("Skips drawing other players into the shadow depth pass.");
			FToggle(PlayerWeapons);
			FTooltip("Hides the third-person weapon models held by other players.");
			FToggle(ModelFlexes);
			FTooltip("Skips facial animation weight setup and flex deformation when drawing models.");
			FToggle(Cosmetics);
			FTooltip("Hides loadout cosmetics in head and misc slots.");
			FToggle(Unusuals);
			FTooltip("Skips new Unusual particles from cosmetics. Existing effects can remain until refreshed.");
			FToggle(WeaponUnusuals);
			FTooltip("Skips new Unusual particles from weapons. Existing effects can remain until refreshed.");
			FToggle(WeaponSkins);
			FTooltip("Uses stock textures for supported weapon skins.");
			FToggle(PropLOD);
			FTooltip("Uses less detailed geometry where a static prop has additional model levels.");
			PushTransparent(Transparent || !PropLOD.Value);
			{
				FSlider(PropLODBias);
				FTooltip("Adds this many levels to the game's distance-based LOD, up to the coarsest geometry.");
			}
			PopTransparent();
			FToggle(PropShadows);
			FTooltip("Skips drawing static props into the shadow depth pass.");
		}
		PopTransparent();
	} EndSection();
	if (Section("Triggers"))
	{
		FDropdown(ShowTriggers);
		fTrigger(Vars::Colors::HurtTrigger, ShowTriggersEnum::Hurt, FColorPickerEnum::Left);
		fTrigger(Vars::Colors::IgniteTrigger, ShowTriggersEnum::Ignite, FColorPickerEnum::Right);
		fTrigger(Vars::Colors::PushTrigger, ShowTriggersEnum::Push, FColorPickerEnum::Left);
		fTrigger(Vars::Colors::RegenerateTrigger, ShowTriggersEnum::Regenerate, FColorPickerEnum::Right);
		fTrigger(Vars::Colors::RespawnRoomTrigger, ShowTriggersEnum::RespawnRoom, FColorPickerEnum::Left);
		fTrigger(Vars::Colors::CaptureAreaTrigger, ShowTriggersEnum::CaptureArea, FColorPickerEnum::Right);
		fTrigger(Vars::Colors::CatapultTrigger, ShowTriggersEnum::Catapult, FColorPickerEnum::Left);
		fTrigger(Vars::Colors::ApplyImpulseTrigger, ShowTriggersEnum::ApplyImpulse, FColorPickerEnum::Right);
		fTrigger(Vars::Colors::TriggerAngle, ShowTriggersEnum::ShowAngles, FColorPickerEnum::Left);
		fTrigger(Vars::Colors::TriggerSurfaceCenter, ShowTriggersEnum::ShowSurfaceCenters, FColorPickerEnum::Right);
	} EndSection();

	EndTable();
}

static void VisualsMenu()
{
	if (!PageTable("VisualsMenu", 2))
		return;

	TableNextColumn();
	if (Section("Theme"))
	{
		FColorPicker(Vars::Menu::Theme::Accent, FColorPickerEnum::Full);
		FColorPicker(Vars::Menu::Theme::Background, FColorPickerEnum::Full);
		FColorPicker(Vars::Menu::Theme::Active, FColorPickerEnum::Full);
		FColorPicker(Vars::Menu::Theme::Inactive, FColorPickerEnum::Full);
		FSlider(Vars::Menu::Theme::Opacity);
	} EndSection();
	if (Section("Menu"))
	{
		FSDropdown(Vars::Menu::CheatTitle);
		FSDropdown(Vars::Menu::CheatTag);
		FSlider(Vars::Menu::Scale);
		FKeybind(Vars::Menu::PrimaryKey, FButtonEnum::None, { Vars::Menu::SecondaryKey[DEFAULT_BIND], VK_LBUTTON, VK_RBUTTON });
		FKeybind(Vars::Menu::SecondaryKey, FButtonEnum::None, { Vars::Menu::PrimaryKey[DEFAULT_BIND], VK_LBUTTON, VK_RBUTTON });
	} EndSection();

	TableNextColumn();
	if (Section("Indicators"))
	{
		FDropdown(Vars::Menu::Indicators);
		if (FSlider(Vars::Menu::IndicatorScale))
			H::Fonts.Reload();
		if (FToggle(Vars::Menu::CheapText))
			H::Fonts.Reload();
	} EndSection();
	if (Vars::Debug::Options.Value)
	{
		if (Section("Debug##Menu"))
		{
			FontPicker();
			if (DebugRow("Indicator colors"))
			{
				FColorPicker(Vars::Colors::IndicatorGood, FColorPickerEnum::Left);
				FColorPicker(Vars::Colors::IndicatorTextGood, FColorPickerEnum::Right);
				FColorPicker(Vars::Colors::IndicatorBad, FColorPickerEnum::Left);
				FColorPicker(Vars::Colors::IndicatorTextBad, FColorPickerEnum::Right);
				FColorPicker(Vars::Colors::IndicatorMid, FColorPickerEnum::Left);
				FColorPicker(Vars::Colors::IndicatorTextMid, FColorPickerEnum::Right);
				FColorPicker(Vars::Colors::IndicatorMisc, FColorPickerEnum::Left);
				FColorPicker(Vars::Colors::IndicatorTextMisc, FColorPickerEnum::Right);

				EndPopup();
			}
		} EndSection();
	}

	EndTable();
}

static void HvHTicks()
{
	if (!PageTable("HvHTicks", 2))
		return;

	TableNextColumn();
	if (Section("Doubletap"))
	{
		PushDisabled(F::AntiCheatCompatibility.Active());
		{
			FToggle(Vars::Doubletap::Doubletap);
			FToggle(Vars::Doubletap::Warp);
			FToggle(Vars::Doubletap::RechargeTicks);
			FToggle(Vars::Doubletap::AntiWarp);
			FSlider(Vars::Doubletap::TickLimit);
			FSlider(Vars::Doubletap::WarpRate);
			FSlider(Vars::Doubletap::RechargeLimit);
			FSlider(Vars::Doubletap::PassiveRecharge);
		}
		PopDisabled();
	} EndSection();
	if (Section("Auto peek"))
	{
		FToggle(Vars::AutoPeek::Enabled);
		PushDisabled(F::AntiCheatCompatibility.Active());
		{
			FToggle(Vars::AutoPeek::Warp);
		}
		PopDisabled();
	} EndSection();

	TableNextColumn();
	if (Section("Fakelag"))
	{
		PushDisabled(F::AntiCheatCompatibility.Active());
		{
			FDropdown(Vars::Fakelag::Fakelag);
			FDropdown(Vars::Fakelag::Options);
			PushTransparent(Vars::Fakelag::Fakelag.Value != Vars::Fakelag::FakelagEnum::Plain);
			{
				FSlider(Vars::Fakelag::PlainTicks);
			}
			PopTransparent();
			PushTransparent(Vars::Fakelag::Fakelag.Value != Vars::Fakelag::FakelagEnum::Random);
			{
				FSlider(Vars::Fakelag::RandomTicks);
			}
			PopTransparent();
			FToggle(Vars::Fakelag::UnchokeOnAttack);
			FToggle(Vars::Fakelag::RetainBlastJump);
		}
		PopDisabled();
	} EndSection();

	EndTable();
}

static void HvHAngles()
{
	if (!PageTable("HvHAngles", 2))
		return;

	TableNextColumn();
	if (Section("Antiaim"))
	{
		using namespace Vars::AntiAim;
		const auto fUsesValue = [](int iYaw) { return iYaw == YawEnum::Edge || iYaw == YawEnum::Jitter; };
		const auto fSpins = [](int iYaw) { return iYaw == YawEnum::Spin || iYaw == YawEnum::Tornado || iYaw == YawEnum::Helix; };

		PushDisabled(F::AntiCheatCompatibility.Active());
		{
			FToggle(Enabled);

			Subheader("Real");
			FDropdown(PitchReal);
			FDropdown(YawReal);
			FDropdown(RealYawBase);
			FSlider(RealYawOffset);
			PushTransparent(!fUsesValue(YawReal.Value));
			{
				FSlider(RealYawValue);
			}
			PopTransparent();

			Subheader("Fake");
			FDropdown(PitchFake);
			FDropdown(YawFake);
			FDropdown(FakeYawBase);
			FSlider(FakeYawOffset);
			PushTransparent(!fUsesValue(YawFake.Value));
			{
				FSlider(FakeYawValue);
			}
			PopTransparent();

			Subheader("Other");
			PushTransparent(!fSpins(YawFake.Value) && !fSpins(YawReal.Value));
			{
				FSlider(SpinSpeed);
			}
			PopTransparent();
			FToggle(MinWalk);
			FToggle(AntiOverlap);
			FToggle(HidePitchOnShot);
		}
		PopDisabled();
		FToggle(TauntSpin);
		if (Vars::Debug::Options.Value)
			FToggle(AntiAimLines);
	} EndSection();

	TableNextColumn();
	if (Section("Resolver"))
	{
		FToggle(Vars::Resolver::Enabled);
		PushTransparent(!Vars::Resolver::Enabled.Value);
		{
			FToggle(Vars::Resolver::AutoResolve);
			PushTransparent(Transparent || !Vars::Resolver::AutoResolve.Value);
			{
				FToggle(Vars::Resolver::AutoResolveCheatersOnly);
				FToggle(Vars::Resolver::AutoResolveHeadshotOnly);
			}
			PopTransparent();

			Subheader("Cycle");
			FSlider(Vars::Resolver::CycleYaw);
			FSlider(Vars::Resolver::CyclePitch);
			FToggle(Vars::Resolver::CycleView);
		}
		PopTransparent();
	} EndSection();

	EndTable();
}

static void MiscMain()
{
	if (!PageTable("MiscMain", 2))
		return;

	TableNextColumn();
	if (Section("Movement"))
	{
		using namespace Vars::Misc::Movement;
		FDropdown(AutoStrafe);
		PushTransparent(AutoStrafe.Value == AutoStrafeEnum::Off || AutoStrafe.Value == AutoStrafeEnum::Legit);
		{
			FSlider(AutoStrafeRetrack);
		}
		PopTransparent();
		FDropdown(AutoEdgebug, FDropdownEnum::None, -28);
		FColorPicker(Vars::Colors::EdgebugPath);

		Subheader("Jumping");
		FToggle(Bunnyhop);
		FToggle(EdgeJump);
		FToggle(AutoJumpbug);
		FToggle(BreakJump);
		FToggle(AutoRocketJump);
		FToggle(AutoCTap);
		FToggle(AutoFaNJump);
		FToggle(AutoRevJump);
		PushTransparent(!Bunnyhop.Value);
		{
			FSlider(BunnyhopChance);
		}
		PopTransparent();

		Subheader("Control");
		FToggle(FastStop);
		PushDisabled(F::AntiCheatCompatibility.Active());
		{
			FToggle(FastAccelerate);
			FToggle(DuckSpeed);
		}
		PopDisabled();
		FToggle(MovementLock);
		FToggle(ShieldTurnRate);
		FToggle(NoPush);
	} EndSection();
	if (Vars::Debug::Options.Value)
	{
		if (Section("Debug##Movement"))
		{
			using namespace Vars::Misc::Movement;
			if (DebugRow("Rocket jump"))
			{
				FSlider(AutoRocketJumpChokeGrounded);
				FSlider(AutoRocketJumpChokeAir);
				FSlider(AutoRocketJumpSkipGround);
				FSlider(AutoRocketJumpSkipAir);
				FSlider(AutoRocketJumpTimingOffset);
				FSlider(AutoRocketJumpApplyAbove);

				EndPopup();
			}
			if (DebugRow("FaN jump"))
			{
				FSlider(AutoFaNJumpOnSolidTicks);
				FToggle(AutoFaNJumpCheckCeiling);

				EndPopup();
			}
			if (DebugRow("Edgebug"))
			{
				FSlider(AutoEdgebugStrafeSamples);
				FSlider(AutoEdgebugStrafeMaxDelta);
				FToggle(AutoEdgebugTryNegativeDir);
				FToggle(AutoEdgebugTryRandomMove);

				EndPopup();
			}
		} EndSection();
	}

	TableNextColumn();
	if (Section("Exploits"))
	{
		FToggle(Vars::Misc::Exploits::PureBypass);
		FToggle(Vars::Misc::Exploits::CheatsBypass);
		FToggle(Vars::Misc::Exploits::UnlockCVars);
		FToggle(Vars::Misc::Exploits::EquipRegionUnlock);
		FToggle(Vars::Misc::Exploits::BackpackExpander);
		FToggle(Vars::Misc::Exploits::BreakShootSound);
		FTooltip("breaks weapon shoot sound by switching weapons (soldier only)");
		FToggleSlider(Vars::Misc::Exploits::PingReducer, Vars::Misc::Exploits::PingTarget);
	} EndSection();
	if (Section("Game"))
	{
		FToggle(Vars::Misc::Game::NetworkFix);
		FToggle(Vars::Misc::Game::InsecureBypass);
		FToggle(Vars::Misc::Game::AntiCheatCompatibility);
		if (Vars::Debug::Options.Value)
		{
			FToggle(Vars::Misc::Game::AntiCheatCritHack);
			FDropdown(Vars::Misc::TelemetryBlocker::Mode);
		}
	} EndSection();
	if (Section("Sound"))
	{
		FDropdown(Vars::Misc::Sound::Block);
		FToggle(Vars::Misc::Sound::HitsoundAlways);
		FToggle(Vars::Misc::Sound::RemoveDSP);
		FToggle(Vars::Misc::Sound::GiantWeaponSounds);
	} EndSection();
	if (Section("Radio"))
	{
		using namespace Vars::Misc::Radio;
		FToggle(Enabled);
		FDropdown(Station);
		FSlider(Volume);
		FToggle(ScaleToGameVolume);
		FToggle(MuteUnfocused);
		FSlider(Crossfade);
		FLabel(std::format("{} | {}", F::Radio.NowPlaying(), F::Radio.Status()).c_str());
		if (FButton(F::Radio.Paused() ? "Resume" : "Pause"))
			F::Radio.TogglePaused();
		Subheader("Voice mixing");
		FToggle(DuckOnVoice);
		PushTransparent(!DuckOnVoice.Value);
		{
			FToggle(DuckOnSelf);
			FToggle(DuckOnOthers);
			FSlider(DuckLevel);
		}
		PopTransparent();
		Subheader("Binds");
		FBindAction(Toggle);
		FBindAction(Previous, FButtonEnum::Left);
		FBindAction(Next, FButtonEnum::Right);
		FBindAction(Quieter, FButtonEnum::Left);
		FBindAction(Louder, FButtonEnum::Right);
	} EndSection();

	EndTable();
}

static void MiscAutomation()
{
	if (!PageTable("MiscAutomation", 2))
		return;

	TableNextColumn();
	if (Section("Automation"))
	{
		using namespace Vars::Misc::Automation;
		FDropdown(AntiBackstab);
		FToggle(AcceptItemDrops);
		FToggle(AntiAFK);
		FToggle(AntiAutobalance);
		FToggle(AntiGameBan);
		FToggleSlider(AutoRetry, AutoRetryHealth);
		FToggle(KartControl);
		FToggle(AutoReport);
		FDropdown(AutoDisguise);
		PushTransparent(AutoDisguise.Value != AutoDisguiseEnum::Random);
		{
			FDropdown(AutoDisguiseClasses);
		}
		PopTransparent();
	} EndSection();
	if (Section("Voting"))
	{
		using namespace Vars::Misc::Automation;
		FDropdown(AutoVote);
		PushTransparent(!(AutoVote.Value & AutoVoteEnum::Defend) && !(AutoVote.Value & AutoVoteEnum::Assist));
		{
			FToggle(AutoVoteDelay);
			PushTransparent(Transparent || !AutoVoteDelay.Value);
			{
				FSlider(AutoVoteDelayInterval);
			}
			PopTransparent();
		}
		PopTransparent();
		FToggleSlider(AutoVoteMap, AutoVoteMapOption);
	} EndSection();
	if (Section("Taunts"))
	{
		using namespace Vars::Misc::Automation;
		FToggle(TauntControl);
		FToggleSlider(AutoTaunt, AutoTauntChance);
		PushTransparent(!AutoTaunt.Value);
		{
			FSlider(AutoTauntSlot, FSliderEnum::None, AutoTauntSlot.Value == 0 ? "weapon" : "%i");
		}
		PopTransparent();
	} EndSection();

	TableNextColumn();
	if (Section("Chat"))
	{
		using namespace Vars::Misc::Automation;
		FToggleSlider(ChatSpam::Enable, ChatSpam::Interval, FToggleEnum::None, FSliderEnum::Clamp);
		PushTransparent(!ChatSpam::Enable.Value);
		{
			FToggle(ChatSpam::TeamChat);
			FToggle(ChatSpam::Randomize);
		}
		PopTransparent();
		FToggle(ChatSpam::AutoReply);
		FToggle(ChatSpam::VoteKickReply);
		FToggleSlider(KillSay::Enable, KillSay::Chance);
		PushTransparent(!KillSay::Enable.Value);
		{
			FToggle(KillSay::TeamChat);
		}
		PopTransparent();
		FToggle(AutoTranslate::Enable);
		PushTransparent(!AutoTranslate::Enable.Value);
		{
			FSDropdown(AutoTranslate::TargetLanguage);
			FToggle(AutoTranslate::IgnoreLocal);
			FSDropdown(AutoTranslate::ApiKey);
		}
		PopTransparent();

		Subheader("Spam");
		FDropdown(VoiceCommandSpam);
		FToggle(Micspam);
		FToggle(NoiseSpam);
		FToggle(CallVoteSpam);
		FToggle(AchievementSpam);
		PushTransparent(!AchievementSpam.Value);
		{
			FDropdown(AchievementSpamID, GetAchievementSpamDropdownEntries(), GetAchievementSpamDropdownIDs());
		}
		PopTransparent();
	} EndSection();
	if (Section("Mann vs. Machine"))
	{
		using namespace Vars::Misc::MannVsMachine;
		FToggle(InstantRespawn);
		FToggle(InstantRevive);
		FToggle(AllowInspect);
		FToggle(AutoMvmReadyUp);
		FToggle(AutoAbandonMannUp);
		FToggleSlider(BuyBot, MaxCash);
		FTooltip("WARNING: Works only on Mann Up missions with enough starting cash (600$) before the 1st wave!\nRequirements:\n1. Be a Vaccinator Medic\n2. Ping must be below 80ms\n3. Walk to the upgrade station\nPerforms MVM upgrade station exploit for extra cash.");
		FToggle(BuyBotAutoClass);
		PushTransparent(!BuyBotAutoClass.Value);
		{
			FDropdown(BuyBotClass, { "Scout", "Soldier", "Pyro", "Demoman", "Heavy", "Engineer", "Sniper", "Spy" }, { 1, 3, 7, 4, 6, 9, 2, 8 });
		}
		PopTransparent();
		FDropdown(ChatCommands::Mode);
		FTooltip("Allows running cat_mvm_* commands through party or in-game chat.\nOff - disabled\nParty - party members can use them\nFriends - only friends can use them\nCustom tag - only players with the tag below can use them");
		PushTransparent(ChatCommands::Mode.Value != ChatCommands::ModeEnum::CustomTag);
		{
			std::vector<const char*> vEntries = { "None" };
			std::vector<int> vValues = { -1 };
			for (int i = 0; i < F::PlayerUtils.m_vTags.size(); i++)
			{
				if (!F::PlayerUtils.m_vTags[i].m_bAssignable)
					continue;

				vEntries.push_back(F::PlayerUtils.m_vTags[i].m_sName.c_str());
				vValues.push_back(i);
			}
			FDropdown(ChatCommands::Tag, vEntries, vValues);
		}
		PopTransparent();
	} EndSection();

	EndTable();
}

static void MiscBots()
{
	if (!PageTable("MiscBots", 2))
		return;

	TableNextColumn();
	if (Section("Nav engine"))
	{
		using namespace Vars::Misc::Movement;
		FToggle(NavEngine::Enabled);
		FToggle(NavEngine::PathInSetup);
		FToggle(NavBot::SmartJump);
		PushTransparent(!NavEngine::Enabled.Value);
		{
			FDropdown(NavEngine::Draw, FDropdownEnum::Multi);
			FColorPicker(Vars::Colors::NavbotPath, FColorPickerEnum::Full);
			FColorPicker(Vars::Colors::NavbotArea, FColorPickerEnum::Left);
			FColorPicker(Vars::Colors::NavbotBlacklist, FColorPickerEnum::Right);

			Subheader("Stuck");
			FSlider(NavEngine::StickyIgnoreTime);
			FSlider(NavEngine::StuckDetectTime);
			FSlider(NavEngine::StuckBlacklistTime);
			FSlider(NavEngine::StuckExpireTime);
			FSlider(NavEngine::StuckTime);

			Subheader("Visibility");
			FToggle(NavEngine::VischeckEnabled);
			FSlider(NavEngine::VischeckTime);
			FSlider(NavEngine::VischeckCacheTime);
			FToggle(NavEngine::HullCheck);
		}
		PopTransparent();
	} EndSection();
	if (Section("Navbot"))
	{
		using namespace Vars::Misc::Movement;
		PushTransparent(!NavEngine::Enabled.Value);
		{
			FToggle(NavBot::Enabled);
			PushTransparent(!NavBot::Enabled.Value || !NavEngine::Enabled.Value);
			{
				FDropdown(NavBot::RechargeDT);
				PushTransparent(Transparent || !NavBot::RechargeDT.Value);
				{
					FSlider(NavBot::RechargeDTDelay);
				}
				PopTransparent();
				FDropdown(NavBot::Preferences);
				FDropdown(NavBot::Personality);
				FSlider(NavBot::MovementVariation);
				FTooltip("Varies route preference and safe path lanes from each bot's identity");
				FDropdown(NavBot::Blacklist);
				PushTransparent(Transparent || !(NavBot::Blacklist.Value & NavBot::BlacklistEnum::NormalThreats));
				{
					FSlider(NavBot::BlacklistDelay);
				}
				PopTransparent();
				PushTransparent(Transparent || !(NavBot::Blacklist.Value & NavBot::BlacklistEnum::DormantThreats));
				{
					FSlider(NavBot::BlacklistDormantDelay);
				}
				PopTransparent();
				PushTransparent(Transparent || !(NavBot::Blacklist.Value & NavBot::BlacklistEnum::NormalThreats) && !(NavBot::Blacklist.Value & NavBot::BlacklistEnum::DormantThreats));
				{
					FSlider(NavBot::BlacklistSlightDangerLimit);
				}
				PopTransparent();
				FSlider(NavBot::MeleeTargetRange);
				FToggleSlider(NavBot::DangerOverlay, NavBot::DangerOverlayMaxDist);
			}
			PopTransparent();
		}
		PopTransparent();
	} EndSection();
	if (Vars::Debug::Options.Value)
	{
		if (Section("Debug##Bots"))
		{
			if (DebugRow("Bot utils"))
			{
				FToggle(Vars::Misc::Movement::BotUtils::AutoScopeUseCachedResults);
				FTooltip("should increase performance of autoscope by only checking every 2nd tick");

				EndPopup();
			}
			if (DebugRow("Navbot"))
			{
				FToggle(Vars::Misc::Movement::NavBot::EscapeSpawn);
				FSlider(Vars::Misc::Movement::NavBot::StickyDangerRange);
				FSlider(Vars::Misc::Movement::NavBot::ProjectileDangerRange);
				FToggle(Vars::Misc::Movement::NavEngine::OffPathRepath);

				EndPopup();
			}
		} EndSection();
	}

	TableNextColumn();
	if (Section("Followbot"))
	{
		using namespace Vars::Misc::Movement::FollowBot;
		FToggle(Enabled);
		PushTransparent(!Vars::Misc::Movement::NavEngine::Enabled.Value);
		{
			FDropdown(UseNav);
			FTooltip("Use nav engine when unable to reach current target.\nNormal - runs in case the target is NOT dormant\nNormal + Dormant - runs regardless of dormancy\nNOTE:\n'+ Dormant' does not make the followbot target players across the whole map. \nIt only prevents followbot from losing current target in case it goes dormant");
		}
		PopTransparent();
		FDropdown(Targets);
		FDropdown(Prefer);
		FDropdown(LookAtPath);
		PushTransparent(!LookAtPath.Value);
		{
			FDropdown(LookAtPathMode);
			FTooltip("Look at path mode:\nPath - look at current path node.\nCopy - use saved target viewangles.\nCopy immediate - use current target viewangles.\nAt target - look at current target.");
			FToggle(LookAtPathNoSnap);
		}
		PopTransparent();

		Subheader("Distances");
		FSlider(MaxNodes);
		FTooltip("Allowed amount of path nodes.\nExceeding that abandons the target.");
		FSlider(MinPriority);
		FTooltip("Minimal priority at which followbot starts to target a player.\nOverrides playerlist follow priority minimum allowing to change which targets followbot selects depending on this config");
		FSlider(ActivationDistance);
		FTooltip("Distance at which followbot starts to follow.\nDoesn't affect anything with nav being active.");
		FSlider(FollowDistance);
		FTooltip("Distance to target which followbot tries to maintain.");
		FSlider(AbandonDistance);
		FTooltip("Distance at which followbot abandons the target (will try to use nav instead).");
		PushTransparent(!UseNav.Value);
		{
			FSlider(NavAbandonDistance);
			FTooltip("Distance at which followbot abandons the target completely.");
		}
		PopTransparent();
		FToggle(DrawPath);
		PathColors(Vars::Colors::FollowbotPathLine, Vars::Colors::FollowbotPathBox);
	} EndSection();
	if (Section("Bot utils"))
	{
		using namespace Vars::Misc::Movement;
		PushTransparent(!NavEngine::Enabled.Value);
		{
			FDropdown(NavEngine::LookAtPath);
		}
		PopTransparent();
		PushTransparent(!NavEngine::LookAtPath.Value && !FollowBot::LookAtPath.Value);
		{
			FSlider(BotUtils::LookAtPathSpeed);
			FTooltip("Higher values turn the visible view faster when using 'Look at path'");
			FToggle(BotUtils::LookAtPathDebug);
		}
		PopTransparent();
		if (NavEngine::LookAtPath.Value == NavEngine::LookAtPathEnum::Legit
			|| NavEngine::LookAtPath.Value == NavEngine::LookAtPathEnum::LegitSilent)
		{
			using namespace Vars::Aimbot::General::LegitForBots;
			FToggle(ShowOptions);
			if (ShowOptions.Value)
			{
				FToggle(ReactToEnemies);
				FToggle(ReactToThreats);
				FToggle(IdleScanning);
				FSlider(TargetMemory);
			}
		}
		FDropdown(Vars::Misc::Automation::ForceClass, { "Off", "Scout", "Soldier", "Pyro", "Demoman", "Heavy", "Engineer", "Medic", "Sniper", "Spy" }, { 0, 1, 3, 7, 4, 6, 9, 5, 2, 8 });
		FToggle(Vars::Misc::Automation::RandomClass);
		PushTransparent(!Vars::Misc::Automation::RandomClass.Value);
		{
			FDropdown(Vars::Misc::Automation::RandomClassExclude, FDropdownEnum::Multi);
			FSlider(Vars::Misc::Automation::RandomClassInterval);
		}
		PopTransparent();
		FDropdown(BotUtils::WeaponSlot);
		FDropdown(BotUtils::AutoScope);
		PushTransparent(!BotUtils::AutoScope.Value);
		{
			FSlider(BotUtils::AutoScopeCancelTime);
		}
		PopTransparent();
		FToggle(BotUtils::AutoHeatmakerFocus);
	} EndSection();
	if (Section("Auto item"))
	{
		using namespace Vars::Misc::Automation::AutoItem;
		FDropdown(Enable);
		FTooltip("Allows you to automatically rent and craft items, very useful for bots.");
		FSlider(Interval);
		FSDropdown(Primary);
		FSDropdown(Secondary);
		FSDropdown(Melee);
		FSDropdown(FirstHat);
		FSDropdown(SecondHat);
		FSDropdown(ThirdHat);
	} EndSection();

	EndTable();
}

static void MiscQueueing()
{
	if (!PageTable("MiscQueueing", 2))
		return;

	using namespace Vars::Misc::Queueing;
	TableNextColumn();
	if (Section("Matchmaking"))
	{
		FToggle(AutoCasualQueue);
		FToggle(AutoCasualJoin);
		FToggle(AutoCompetitiveQueue);
		FToggle(AutoMannUpQueue);
		FSlider(QueueDelay);
		F::MvmQueue.Refresh();
		PushTransparent(!AutoMannUpQueue.Value);
		{
			FDropdown(MannUpTourIndex, F::MvmQueue.m_tTourDropdown.m_vEntries, {}, FDropdownEnum::NoSanitization);
			FToggle(MannUpUncompleted);
		}
		PopTransparent();
		PushTransparent(!AutoBootCampQueue.Value || F::MvmQueue.m_tBootcampDropdown.m_vEntries.empty());
		{
			FDropdown(BootcampMissionBits, F::MvmQueue.m_tBootcampDropdown.m_vEntries, {}, FDropdownEnum::Multi | FDropdownEnum::NoSanitization);
		}
		PopTransparent();
		PushTransparent(!AutoMannUpQueue.Value);
		{
			FToggle(MannUpUncompleted);
		}
		PopTransparent();
	} EndSection();
	if (Section("Casual automation"))
	{
		PushTransparent(!AutoCasualQueue.Value);
		{
			FToggle(AutoAbandonIfNoNavmesh);
			FToggleSlider(AutoDumpProfiles, AutoDumpDelay);
		}
		PopTransparent();
	} EndSection();
	if (Section("Regions"))
	{
		dropdown_with_group_headers(ForceRegions, FDropdownEnum::None, 0,
		{
			{ 0, "North America", ForceRegionsEnum::ATL | ForceRegionsEnum::ORD | ForceRegionsEnum::DFW | ForceRegionsEnum::LAX | ForceRegionsEnum::SEA | ForceRegionsEnum::IAD },
			{ 6, "Europe", ForceRegionsEnum::AMS | ForceRegionsEnum::FSN | ForceRegionsEnum::FRA | ForceRegionsEnum::HEL | ForceRegionsEnum::LHR | ForceRegionsEnum::MAD | ForceRegionsEnum::PAR | ForceRegionsEnum::STO | ForceRegionsEnum::VIE | ForceRegionsEnum::WAW },
			{ 16, "South America", ForceRegionsEnum::EZE | ForceRegionsEnum::LIM | ForceRegionsEnum::SCL | ForceRegionsEnum::GRU },
			{ 20, "Asia", ForceRegionsEnum::MAA | ForceRegionsEnum::DXB | ForceRegionsEnum::HKG | ForceRegionsEnum::BOM | ForceRegionsEnum::SEO | ForceRegionsEnum::SGP | ForceRegionsEnum::TYO },
			{ 27, "Australia", ForceRegionsEnum::SYD },
			{ 28, "Africa", ForceRegionsEnum::JNB }
		});
		FDropdown(ExtendQueue);
	} EndSection();

	TableNextColumn();
	if (Section("Requeue"))
	{
		FToggle(RQif);
		PushTransparent(!RQif.Value);
		{
			FSlider(RQplt);
			FSlider(RQpgt);
			FToggle(RQkick);
			FToggle(RQnoAbandon);
			FToggle(RQIgnoreFriends);
			FToggle(RQLTM);
		}
		PopTransparent();
	} EndSection();
#ifdef MENU_PROFILE_STALKER
	if (Section("Profile stalker"))
	{
		FToggle(StalkerEnable);
		PushTransparent(!StalkerEnable.Value);
		{
			FSlider(StalkerInterval);
			for (auto& sLine : F::ProfileStalker.GetStatusLines())
				FLabel(sLine.c_str());
			if (FButton("Reload"))
				F::ProfileStalker.ForceReload();
		}
		PopTransparent();
	} EndSection();
#endif

	EndTable();
}

static void AnticheatDetection()
{
	if (!PageTable("AnticheatDetection", 2))
		return;

	using namespace Vars::CheatDetection;
	TableNextColumn();
	if (Section("Detection"))
	{
		FToggle(Enabled);
	} EndSection();

	EndTable();
}

static void PlayersLogging()
{
	if (!PageTable("PlayersLogging", 2))
		return;

	using namespace Vars::Logging;
	TableNextColumn();
	if (Section("Logging"))
	{
		FDropdown(Logs);
		FDropdown(NotificationPosition);
		FSlider(NotificationTime);
		FSlider(MaxNotifications);
	} EndSection();

	TableNextColumn();
	if (Section("Destinations"))
	{
		auto fLogTo = [](auto& tVar, int iFlag)
		{
			PushTransparent(!(Logs.Value & iFlag));
			{
				FDropdown(tVar);
			}
			PopTransparent();
		};
		fLogTo(VoteStart::LogTo, LogsEnum::VoteStart);
		fLogTo(VoteCast::LogTo, LogsEnum::VoteCast);
		fLogTo(ClassChange::LogTo, LogsEnum::ClassChanges);
		fLogTo(Damage::LogTo, LogsEnum::Damage);
		fLogTo(CheatDetection::LogTo, LogsEnum::CheatDetection);
		fLogTo(Tags::LogTo, LogsEnum::Tags);
		fLogTo(Aliases::LogTo, LogsEnum::Aliases);
		fLogTo(Resolver::LogTo, LogsEnum::Resolver);
	} EndSection();

	EndTable();
}

static bool ContainsCaseInsensitive(std::string_view sHaystack, std::string_view sNeedle)
{
	if (sNeedle.empty())
		return true;
	auto it = std::search(
		sHaystack.begin(), sHaystack.end(),
		sNeedle.begin(), sNeedle.end(),
		[](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
	return it != sHaystack.end();
}

static ImU32 HeatTextColor(const Profiler::Row& tRow, bool bGroup)
{
	if (bGroup)
		return GetColorU32(F::Render.Active.Value);
	if (tRow.idle)
		return GetColorU32(F::Render.Inactive.Value);
	if (tRow.avgMs >= 3.0 || tRow.peakMs >= 8.0)
		return GetColorU32(F::Render.Danger.Value);
	if (tRow.avgMs >= 0.75 || tRow.peakMs >= 2.0)
		return IM_COL32(255, 200, 80, 255);
	return GetColorU32(F::Render.Active.Value);
}

static void DrawProfilerGraph(const std::vector<Profiler::FrameSample>& vSamples)
{
	const float flHeight = H::Draw.Scale(46.f);
	const float flWidth = std::max(GetContentRegionAvail().x, H::Draw.Scale(120.f));
	const ImVec2 vPos = GetCursorScreenPos();
	const ImVec2 vMax = { vPos.x + flWidth, vPos.y + flHeight };
	ImDrawList* pDraw = GetWindowDrawList();

	pDraw->AddRectFilled(vPos, vMax, GetColorU32(F::Render.Background0p5.Value), H::Draw.Scale(4.f));
	pDraw->AddRect(vPos, vMax, GetColorU32(F::Render.Outline.Value), H::Draw.Scale(4.f));

	if (vSamples.empty())
	{
		Dummy({ flWidth, flHeight });
		return;
	}

	double flScaleMax = 16.67;
	for (const auto& tSample : vSamples)
		flScaleMax = std::max(flScaleMax, tSample.frameMs);
	flScaleMax = std::min(flScaleMax, 100.0);

	const auto DrawRefLine = [&](double flMs, ImU32 uCol)
	{
		if (flMs >= flScaleMax)
			return;
		const float y = vMax.y - float(flMs / flScaleMax) * (flHeight - 4.f) - 2.f;
		pDraw->AddLine({ vPos.x + 1.f, y }, { vMax.x - 1.f, y }, uCol, 1.f);
	};
	DrawRefLine(6.94, IM_COL32(120, 220, 140, 50));
	DrawRefLine(16.67, IM_COL32(255, 200, 80, 55));

	const size_t uCount = vSamples.size();
	const float flInnerW = flWidth - 4.f;
	const float flInnerH = flHeight - 4.f;
	const float flBarW = std::max(flInnerW / float(std::max<size_t>(uCount, 1)), 1.f);
	const ImU32 uFrameCol = IM_COL32(170, 175, 190, 65);
	ImVec4 vAccent = F::Render.Accent.Value;
	vAccent.w = 0.85f;
	const ImU32 uCheatCol = GetColorU32(vAccent);

	for (size_t i = 0; i < uCount; ++i)
	{
		const auto& tS = vSamples[i];
		const float x0 = vPos.x + 2.f + float(i) * (flInnerW / float(uCount));
		const float x1 = std::min(x0 + std::max(flBarW - 0.5f, 1.f), vMax.x - 2.f);
		const float hFrame = std::clamp(float(tS.frameMs / flScaleMax), 0.f, 1.f) * flInnerH;
		const float hCheat = std::clamp(float(tS.featuresMs / flScaleMax), 0.f, 1.f) * flInnerH;
		if (hFrame > 0.5f)
			pDraw->AddRectFilled({ x0, vMax.y - 2.f - hFrame }, { x1, vMax.y - 2.f }, uFrameCol);
		if (hCheat > 0.5f)
			pDraw->AddRectFilled({ x0, vMax.y - 2.f - hCheat }, { x1, vMax.y - 2.f }, uCheatCol);
	}

	InvisibleButton("##PerfGraph", { flWidth, flHeight });
	if (IsItemHovered())
	{
		const float flRel = std::clamp((GetMousePos().x - (vPos.x + 2.f)) / std::max(flInnerW, 1.f), 0.f, 0.9999f);
		const size_t iIdx = size_t(flRel * float(uCount));
		const auto& tS = vSamples[std::min(iIdx, uCount - 1)];
		SetTooltip("Frame: %.2f ms (%.0f FPS)\nCheat: %.3f ms\nEngine: %.2f ms\nWorkers: %.2f ms",
			tS.frameMs, tS.frameMs > 0.0 ? 1000.0 / tS.frameMs : 0.0, tS.featuresMs, tS.engineMs, tS.workersMs);
	}
}

struct IndexedPerfRow
{
	const Profiler::Row* row;
	std::string path;
	bool hasChildren;
	double usPerCall;
	double callsPerSecond;
	double itemsPerSecond;
};

static std::vector<IndexedPerfRow> BuildIndexedRows(const Profiler::Snapshot& tSnapshot)
{
	std::vector<IndexedPerfRow> vOut;
	vOut.reserve(tSnapshot.rows.size());
	std::vector<const Profiler::Row*> vParents;
	for (size_t i = 0; i < tSnapshot.rows.size(); ++i)
	{
		const auto& tRow = tSnapshot.rows[i];
		vParents.resize(tRow.depth);
		std::string sPath;
		for (const auto* pParent : vParents)
		{
			if (!sPath.empty()) sPath += '/';
			sPath += pParent->name;
		}
		if (!sPath.empty()) sPath += '/';
		sPath += tRow.name;
		vParents.push_back(&tRow);

		const bool bHasChildren = (i + 1 < tSnapshot.rows.size()) && (tSnapshot.rows[i + 1].depth > tRow.depth);
		const double flUs = tRow.totalCalls ? tRow.avgMs * 1000.0 * double(tSnapshot.frames) / double(tRow.totalCalls) : 0.0;
		const double flCallsPerSecond = tSnapshot.elapsedMs > 0.0 ? 1000.0 * double(tRow.totalCalls) / tSnapshot.elapsedMs : 0.0;
		const double flItemsPerSecond = tSnapshot.elapsedMs > 0.0 ? 1000.0 * double(tRow.work.items) / tSnapshot.elapsedMs : 0.0;
		vOut.push_back({ &tRow, std::move(sPath), bHasChildren, flUs, flCallsPerSecond, flItemsPerSecond });
	}
	return vOut;
}

static bool MatchesPerfFilter(const IndexedPerfRow& tEntry, const std::string& sFilter, bool bHideIdle, bool bHideEngine, bool bHideWorkers)
{
	const auto& tRow = *tEntry.row;
	if (bHideIdle && tRow.idle)
		return false;
	if (bHideEngine && tRow.isEngine)
		return false;
	if (bHideWorkers && tRow.isWorker)
		return false;
	return ContainsCaseInsensitive(tRow.name, sFilter) || ContainsCaseInsensitive(tEntry.path, sFilter);
}

static void DrawCellBar(const Profiler::Snapshot& tSnapshot, const Profiler::Row& tRow, ImU32 uBarColor)
{
	if (tSnapshot.frameMs <= 0.0 || tRow.avgMs <= 0.0)
		return;
	const ImRect tRect = TableGetCellBgRect(GetCurrentTable(), 0);
	const float flRatio = std::clamp(float(tRow.avgMs / tSnapshot.frameMs), 0.f, 1.f);
	const float flBarW = std::max((tRect.Max.x - tRect.Min.x) * flRatio, 2.f);
	GetWindowDrawList()->AddRectFilled({ tRect.Min.x, tRect.Min.y + 1.f }, { tRect.Min.x + flBarW, tRect.Max.y - 1.f }, uBarColor);
}

static void DrawScopeTooltip(const IndexedPerfRow& tEntry)
{
	if (!IsItemHovered())
		return;
	const auto& tRow = *tEntry.row;
	const double flCacheTotal = double(tRow.work.cacheHits) + double(tRow.work.cacheMisses);
	SetTooltip("%s\nSelf: %.3f ms (peak %.3f ms, session %.3f ms)\nIncl: %.3f ms (peak %.3f ms, max call %.3f ms)\nCalls: %.2f/f (%llu total, %.1f us/call)\nActive frames: %llu (peak %llu calls/frame)\nWork: %llu items, %llu hits, %llu misses, %llu growths\nThroughput: %.1f calls/s, %.1f items/s, %.2f items/call\nCache hit rate: %s",
		tEntry.path.c_str(), tRow.avgMs, tRow.peakMs, tRow.sessionPeakMs,
		tRow.inclusiveAvgMs, tRow.inclusivePeakMs, tRow.maxCallMs,
		tRow.callsPerFrame, static_cast<unsigned long long>(tRow.totalCalls), tEntry.usPerCall,
		static_cast<unsigned long long>(tRow.intervalsWithCalls), static_cast<unsigned long long>(tRow.peakCallsPerInterval),
		static_cast<unsigned long long>(tRow.work.items), static_cast<unsigned long long>(tRow.work.cacheHits),
		static_cast<unsigned long long>(tRow.work.cacheMisses), static_cast<unsigned long long>(tRow.work.capacityGrowths),
		tEntry.callsPerSecond, tEntry.itemsPerSecond, tRow.totalCalls ? double(tRow.work.items) / double(tRow.totalCalls) : 0.0,
		flCacheTotal ? std::format("{:.1f}%", 100.0 * double(tRow.work.cacheHits) / flCacheTotal).c_str() : "n/a");
}

static ImU32 PerfBarColor()
{
	ImVec4 vBar = F::Render.Accent.Value;
	vBar.w = 0.24f;
	return GetColorU32(vBar);
}

static void DrawOverviewColumns(const Profiler::Snapshot& tSnapshot, const std::vector<IndexedPerfRow>& vIndexed, const std::string& sFilter, bool bHideIdle, bool bHideEngine, bool bHideWorkers)
{
	struct OverviewItem
	{
		const IndexedPerfRow* entry;
		bool group;
	};
	struct OverviewBlock
	{
		std::vector<OverviewItem> items;
	};

	std::vector<OverviewBlock> vBlocks;
	for (const auto& tEntry : vIndexed)
	{
		const bool bVisible = MatchesPerfFilter(tEntry, sFilter, bHideIdle, bHideEngine, bHideWorkers);
		if (tEntry.row->depth == 0)
		{
			vBlocks.emplace_back();
			if (bVisible)
				vBlocks.back().items.push_back({ &tEntry, true });
		}
		else if (bVisible)
		{
			if (vBlocks.empty())
				vBlocks.emplace_back();
			vBlocks.back().items.push_back({ &tEntry, false });
		}
	}

	std::erase_if(vBlocks, [](const OverviewBlock& b) { return b.items.empty(); });
	if (vBlocks.empty())
	{
		TextDisabled("No scopes match the current filter.");
		return;
	}

	std::vector<std::vector<const OverviewBlock*>> aCols(2);
	size_t aLines[2] = { 0, 0 };
	for (const auto& tBlock : vBlocks)
	{
		const int iCol = aLines[0] <= aLines[1] ? 0 : 1;
		aCols[iCol].push_back(&tBlock);
		aLines[iCol] += tBlock.items.size() + 1;
	}

	const float flHeight = std::max(GetContentRegionAvail().y, float(H::Draw.Scale(180)));
	if (BeginChild("##PerfOverviewScroll", { 0.f, flHeight }, false))
	{
		if (BeginTable("##PerfOverviewCols", 2, ImGuiTableFlags_SizingStretchSame))
		{
			TableNextRow();
			const ImU32 uBarColor = PerfBarColor();
			const ImU32 uGroupBg = GetColorU32(F::Render.Background1.Value);

			for (int iCol = 0; iCol < 2; ++iCol)
			{
				TableSetColumnIndex(iCol);
				const std::string sTableId = std::format("##PerfCol{}", iCol);
				if (BeginTable(sTableId.c_str(), 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit))
				{
					const float flAvail = std::max(GetContentRegionAvail().x, H::Draw.Scale(260));
					const float flNumW = H::Draw.Scale(46.f);
					const float flCallsW = H::Draw.Scale(42.f);
					TableSetupColumn("Feature", ImGuiTableColumnFlags_WidthFixed, std::max(flAvail - flNumW * 2.f - flCallsW - H::Draw.Scale(12), H::Draw.Scale(110)));
					TableSetupColumn("Calls", ImGuiTableColumnFlags_WidthFixed, flCallsW);
					TableSetupColumn("Avg", ImGuiTableColumnFlags_WidthFixed, flNumW);
					TableSetupColumn("Peak", ImGuiTableColumnFlags_WidthFixed, flNumW);
					TableHeadersRow();

					for (const OverviewBlock* pBlock : aCols[iCol])
					{
						for (const auto& tItem : pBlock->items)
						{
							const auto& tRow = *tItem.entry->row;
							TableNextRow();
							if (tItem.group)
								TableSetBgColor(ImGuiTableBgTarget_RowBg0, uGroupBg);

							TableSetColumnIndex(0);
							DrawCellBar(tSnapshot, tRow, uBarColor);

							const float flIndent = H::Draw.Scale(8.f) * float(std::min<unsigned>(tRow.depth, 5));
							if (flIndent > 0.f)
								Indent(flIndent);
							PushStyleColor(ImGuiCol_Text, HeatTextColor(tRow, tItem.group));
							TextUnformatted(tRow.name.c_str());
							PopStyleColor();
							DrawScopeTooltip(*tItem.entry);
							if (flIndent > 0.f)
								Unindent(flIndent);

							PushStyleColor(ImGuiCol_Text, HeatTextColor(tRow, false));
							TableSetColumnIndex(1);
							if (tRow.idle) TextUnformatted("-");
							else if (tRow.callsPerFrame >= 10.0) Text("%.0f", tRow.callsPerFrame);
							else Text("%.1f", tRow.callsPerFrame);

							TableSetColumnIndex(2);
							if (tRow.idle) TextUnformatted("-");
							else Text("%.3f", tRow.avgMs);

							TableSetColumnIndex(3);
							if (tRow.idle) TextUnformatted("-");
							else Text("%.3f", tRow.peakMs);
							PopStyleColor();
						}
					}
					EndTable();
				}
			}
			EndTable();
		}
	}
	EndChild();
}

static void DrawTreeTable(const Profiler::Snapshot& tSnapshot, const std::vector<IndexedPerfRow>& vEntries, const std::string& sFilter, bool bHideIdle, bool bHideEngine, bool bHideWorkers)
{
	static std::unordered_set<std::string> s_setCollapsed;

	const bool bFiltering = !sFilter.empty();
	const float flHeight = std::max(GetContentRegionAvail().y, float(H::Draw.Scale(180)));
	const ImGuiTableFlags iFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Resizable;
	if (BeginTable("##PerformanceTree", 14, iFlags, { 0.f, flHeight }))
	{
		TableSetupColumn("Scope", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(280));
		TableSetupColumn("Self avg", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(62));
		TableSetupColumn("Self peak", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(64));
		TableSetupColumn("Sess. peak", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(68));
		TableSetupColumn("Incl. avg", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(64));
		TableSetupColumn("Incl. peak", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(66));
		TableSetupColumn("Max call", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(62));
		TableSetupColumn("us/call", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(62));
		TableSetupColumn("Calls/f", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(58));
		TableSetupColumn("Total", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(66));
		TableSetupColumn("Work", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(90));
		TableSetupColumn("Growth", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(64));
		TableSetupColumn("Active", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(64));
		TableSetupColumn("Peak calls/f", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(80));
		TableSetupScrollFreeze(1, 1);
		TableHeadersRow();

		const ImU32 uBarColor = PerfBarColor();
		const ImU32 uRootBg = GetColorU32(F::Render.Background1.Value);

		unsigned iHiddenAboveDepth = UINT_MAX;
		std::vector<const IndexedPerfRow*> vRows;
		vRows.reserve(vEntries.size());
		for (const auto& tEntry : vEntries)
		{
			const auto& tRow = *tEntry.row;
			if (!bFiltering)
			{
				if (tRow.depth > iHiddenAboveDepth)
					continue;
				iHiddenAboveDepth = UINT_MAX;
				if (tEntry.hasChildren && s_setCollapsed.contains(tEntry.path))
					iHiddenAboveDepth = tRow.depth;
			}

			if (!MatchesPerfFilter(tEntry, sFilter, bHideIdle, bHideEngine, bHideWorkers))
				continue;

			vRows.push_back(&tEntry);
		}

		ImGuiListClipper tClipper;
		tClipper.Begin(static_cast<int>(vRows.size()));
		while (tClipper.Step())
		for (int i = tClipper.DisplayStart; i < tClipper.DisplayEnd; ++i)
		{
			const auto& tEntry = *vRows[i];
			const auto& tRow = *tEntry.row;
			TableNextRow();
			if (tRow.depth == 0)
				TableSetBgColor(ImGuiTableBgTarget_RowBg0, uRootBg);

			TableSetColumnIndex(0);
			DrawCellBar(tSnapshot, tRow, uBarColor);

			const float flIndent = H::Draw.Scale(12.f) * float(tRow.depth);
			if (flIndent > 0.f)
				Indent(flIndent);
			PushID(tEntry.path.c_str());
			const bool bCollapsed = !bFiltering && tEntry.hasChildren && s_setCollapsed.contains(tEntry.path);
			std::string sLabel = tEntry.hasChildren && !bFiltering ? (bCollapsed ? "> " : "v ") : "  ";
			sLabel += tRow.name;
			if (tRow.isEngine)
				sLabel += " [E]";
			else if (tRow.isWorker && tRow.depth > 0)
				sLabel += " [W]";

			PushStyleColor(ImGuiCol_Text, HeatTextColor(tRow, tRow.depth == 0));
			if (Selectable(sLabel.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
			{
				if (tEntry.hasChildren && !bFiltering)
				{
					if (bCollapsed)
						s_setCollapsed.erase(tEntry.path);
					else
						s_setCollapsed.insert(tEntry.path);
				}
			}
			PopStyleColor();
			PopID();
			DrawScopeTooltip(tEntry);
			if (flIndent > 0.f)
				Unindent(flIndent);

			PushStyleColor(ImGuiCol_Text, HeatTextColor(tRow, false));
			TableSetColumnIndex(1); if (tRow.idle) TextUnformatted("-"); else Text("%.3f", tRow.avgMs);
			TableSetColumnIndex(2); if (tRow.idle) TextUnformatted("-"); else Text("%.3f", tRow.peakMs);
			TableSetColumnIndex(3); Text("%.3f", tRow.sessionPeakMs);
			TableSetColumnIndex(4); if (tRow.idle) TextUnformatted("-"); else Text("%.3f", tRow.inclusiveAvgMs);
			TableSetColumnIndex(5); if (tRow.idle) TextUnformatted("-"); else Text("%.3f", tRow.inclusivePeakMs);
			TableSetColumnIndex(6); if (tRow.idle) TextUnformatted("-"); else Text("%.3f", tRow.maxCallMs);
			TableSetColumnIndex(7); if (tRow.idle) TextUnformatted("-"); else Text("%.1f", tEntry.usPerCall);
			TableSetColumnIndex(8); if (tRow.idle) TextUnformatted("-"); else Text("%.2f", tRow.callsPerFrame);
			TableSetColumnIndex(9); if (tRow.idle) TextUnformatted("-"); else Text("%llu", static_cast<unsigned long long>(tRow.totalCalls));
			TableSetColumnIndex(10);
			if (tRow.work.items || tRow.work.cacheHits || tRow.work.cacheMisses)
				Text("%llu (%llu/%llu)", static_cast<unsigned long long>(tRow.work.items), static_cast<unsigned long long>(tRow.work.cacheHits), static_cast<unsigned long long>(tRow.work.cacheMisses));
			else
				TextUnformatted("-");
			TableSetColumnIndex(11); Text("%llu", static_cast<unsigned long long>(tRow.work.capacityGrowths));
			TableSetColumnIndex(12); Text("%llu", static_cast<unsigned long long>(tRow.intervalsWithCalls));
			TableSetColumnIndex(13); Text("%llu", static_cast<unsigned long long>(tRow.peakCallsPerInterval));
			PopStyleColor();
		}
		EndTable();
	}
}

static void DrawHotspotsTable(const Profiler::Snapshot& tSnapshot, const std::vector<IndexedPerfRow>& vIndexed, const std::string& sFilter, bool bHideIdle, bool bHideEngine, bool bHideWorkers)
{
	std::vector<const IndexedPerfRow*> vRows;
	vRows.reserve(vIndexed.size());
	for (const auto& tEntry : vIndexed)
	{
		if (MatchesPerfFilter(tEntry, sFilter, bHideIdle, bHideEngine, bHideWorkers))
			vRows.push_back(&tEntry);
	}

	const float flHeight = std::max(GetContentRegionAvail().y, float(H::Draw.Scale(180)));
	const ImGuiTableFlags iFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable;
	if (BeginTable("##PerformanceHotspots", 12, iFlags, { 0.f, flHeight }))
	{
		TableSetupColumn("Scope", ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(260));
		TableSetupColumn("Self avg", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(66));
		TableSetupColumn("Self peak", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(66));
		TableSetupColumn("Sess. peak", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(68));
		TableSetupColumn("Incl. avg", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(66));
		TableSetupColumn("Max call", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(66));
		TableSetupColumn("us/call", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(62));
		TableSetupColumn("Calls/f", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(60));
		TableSetupColumn("Total", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(68));
		TableSetupColumn("Items", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(66));
		TableSetupColumn("Misses", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(66));
		TableSetupColumn("Share %", ImGuiTableColumnFlags_PreferSortDescending | ImGuiTableColumnFlags_WidthFixed, H::Draw.Scale(60));
		TableSetupScrollFreeze(1, 1);
		TableHeadersRow();

		if (const ImGuiTableSortSpecs* pSort = TableGetSortSpecs(); pSort && pSort->SpecsCount > 0)
		{
			const auto& tSpec = pSort->Specs[0];
			const bool bAsc = tSpec.SortDirection == ImGuiSortDirection_Ascending;
			std::sort(vRows.begin(), vRows.end(), [&](const IndexedPerfRow* a, const IndexedPerfRow* b)
			{
				const auto Cmp = [&](auto v1, auto v2) { return bAsc ? (v1 < v2) : (v1 > v2); };
				switch (tSpec.ColumnIndex)
				{
				case 0: return Cmp(a->row->name, b->row->name);
				case 1: return Cmp(a->row->avgMs, b->row->avgMs);
				case 2: return Cmp(a->row->peakMs, b->row->peakMs);
				case 3: return Cmp(a->row->sessionPeakMs, b->row->sessionPeakMs);
				case 4: return Cmp(a->row->inclusiveAvgMs, b->row->inclusiveAvgMs);
				case 5: return Cmp(a->row->maxCallMs, b->row->maxCallMs);
				case 6: return Cmp(a->usPerCall, b->usPerCall);
				case 7: return Cmp(a->row->callsPerFrame, b->row->callsPerFrame);
				case 8: return Cmp(a->row->totalCalls, b->row->totalCalls);
				case 9: return Cmp(a->row->work.items, b->row->work.items);
				case 10: return Cmp(a->row->work.cacheMisses, b->row->work.cacheMisses);
				default: return Cmp(a->row->avgMs, b->row->avgMs);
				}
			});
		}

		const ImU32 uBarColor = PerfBarColor();
		ImGuiListClipper tClipper;
		tClipper.Begin(static_cast<int>(vRows.size()));
		while (tClipper.Step())
		for (int i = tClipper.DisplayStart; i < tClipper.DisplayEnd; ++i)
		{
			const auto* pEntry = vRows[i];
			const auto& tRow = *pEntry->row;
			TableNextRow();
			TableSetColumnIndex(0);
			DrawCellBar(tSnapshot, tRow, uBarColor);

			PushStyleColor(ImGuiCol_Text, HeatTextColor(tRow, false));
			TextUnformatted(tRow.name.c_str());
			DrawScopeTooltip(*pEntry);
			TableSetColumnIndex(1); if (tRow.idle) TextUnformatted("-"); else Text("%.3f", tRow.avgMs);
			TableSetColumnIndex(2); if (tRow.idle) TextUnformatted("-"); else Text("%.3f", tRow.peakMs);
			TableSetColumnIndex(3); Text("%.3f", tRow.sessionPeakMs);
			TableSetColumnIndex(4); if (tRow.idle) TextUnformatted("-"); else Text("%.3f", tRow.inclusiveAvgMs);
			TableSetColumnIndex(5); if (tRow.idle) TextUnformatted("-"); else Text("%.3f", tRow.maxCallMs);
			TableSetColumnIndex(6); if (tRow.idle) TextUnformatted("-"); else Text("%.1f", pEntry->usPerCall);
			TableSetColumnIndex(7); if (tRow.idle) TextUnformatted("-"); else Text("%.2f", tRow.callsPerFrame);
			TableSetColumnIndex(8); if (tRow.idle) TextUnformatted("-"); else Text("%llu", static_cast<unsigned long long>(tRow.totalCalls));
			TableSetColumnIndex(9); Text("%llu", static_cast<unsigned long long>(tRow.work.items));
			TableSetColumnIndex(10); Text("%llu", static_cast<unsigned long long>(tRow.work.cacheMisses));
			TableSetColumnIndex(11);
			if (tRow.idle || tSnapshot.frameMs <= 0.0)
				TextUnformatted("-");
			else
				Text("%.1f%%", tRow.avgMs * 100.0 / tSnapshot.frameMs);
			PopStyleColor();
		}
		EndTable();
	}
}

static void SettingsPerformance()
{
	static bool s_bPaused = false;
	static int s_iViewMode = 0;
	static bool s_bHideIdle = false;
	static bool s_bHideEngine = false;
	static bool s_bHideWorkers = false;
	static std::string s_sFilter;
	static std::string s_sStatus;
	static std::shared_ptr<const Profiler::Snapshot> s_pPausedSnapshot;
	static std::shared_ptr<const Profiler::Snapshot> s_pIndexedSnapshot;
	static std::vector<IndexedPerfRow> s_vIndexed;
	static std::vector<Profiler::FrameSample> s_vPausedGraph = {};

	const auto pLiveSnapshot = Profiler::GetSnapshot();
	const auto vLiveGraph = s_bPaused && !s_vPausedGraph.empty() ? std::vector<Profiler::FrameSample>{} : Profiler::GetFrameHistory();
	const auto pSnapshot = s_bPaused && s_pPausedSnapshot ? s_pPausedSnapshot : pLiveSnapshot;
	static const Profiler::Snapshot tEmptySnapshot;
	const auto& tSnapshot = pSnapshot ? *pSnapshot : tEmptySnapshot;
	const auto& vGraph = (s_bPaused && !s_vPausedGraph.empty()) ? s_vPausedGraph : vLiveGraph;
	const auto tPath = std::filesystem::path(F::Configs.m_sConfigPath) / "profiler-history.csv";

	if (FButton("Export CSV", FButtonEnum::Fit))
	{
		const bool bSaved = Profiler::ExportCSV(tPath);
		s_sStatus = bSaved ? "Saved " + tPath.string() : "Export failed or no data yet";
		SDK::Output("Profiler", s_sStatus.c_str(), bSaved ? INFO_COLOR : WARNING_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_DEBUG);
	}
	if (FButton("Copy summary", FButtonEnum::Fit | FButtonEnum::SameLine))
	{
		SDK::SetClipboard(Profiler::FormatSummary(tSnapshot));
		s_sStatus = "Copied profiler summary to clipboard";
	}
	if (FButton(s_bPaused ? "Resume" : "Pause", FButtonEnum::Fit | FButtonEnum::SameLine | (s_bPaused ? FButtonEnum::Primary : FButtonEnum::None)))
	{
		s_bPaused = !s_bPaused;
		if (s_bPaused)
		{
			s_pPausedSnapshot = pLiveSnapshot;
			s_vPausedGraph = vLiveGraph;
		}
	}
	if (FButton("Reset", FButtonEnum::Fit | FButtonEnum::SameLine))
	{
		Profiler::Reset();
		s_pPausedSnapshot.reset();
		s_pIndexedSnapshot.reset();
		s_vIndexed.clear();
		s_vPausedGraph.clear();
		s_sStatus = "Profiler counters cleared";
	}
	if (FButton("Open folder", FButtonEnum::Fit | FButtonEnum::SameLine))
		ShellExecuteA(nullptr, nullptr, F::Configs.m_sConfigPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	if (FButton("Open log", FButtonEnum::Fit | FButtonEnum::SameLine))
		ShellExecuteW(nullptr, L"open", Log::GetPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);

	const int iOverviewFlags = FButtonEnum::Fit | (s_iViewMode == 0 ? FButtonEnum::Primary : FButtonEnum::None);
	const int iTreeFlags = FButtonEnum::Fit | FButtonEnum::SameLine | (s_iViewMode == 1 ? FButtonEnum::Primary : FButtonEnum::None);
	const int iHotFlags = FButtonEnum::Fit | FButtonEnum::SameLine | (s_iViewMode == 2 ? FButtonEnum::Primary : FButtonEnum::None);
	if (FButton("Overview", iOverviewFlags)) s_iViewMode = 0;
	if (FButton("Tree", iTreeFlags)) s_iViewMode = 1;
	if (FButton("Hotspots", iHotFlags)) s_iViewMode = 2;
	if (FButton(s_bHideIdle ? "Idle: hidden" : "Idle: shown", FButtonEnum::Fit | FButtonEnum::SameLine | (s_bHideIdle ? FButtonEnum::Primary : FButtonEnum::None)))
		s_bHideIdle = !s_bHideIdle;
	if (FButton(s_bHideEngine ? "Engine: hidden" : "Engine: shown", FButtonEnum::Fit | FButtonEnum::SameLine | (s_bHideEngine ? FButtonEnum::Primary : FButtonEnum::None)))
		s_bHideEngine = !s_bHideEngine;
	if (FButton(s_bHideWorkers ? "Workers: hidden" : "Workers: shown", FButtonEnum::Fit | FButtonEnum::SameLine | (s_bHideWorkers ? FButtonEnum::Primary : FButtonEnum::None)))
		s_bHideWorkers = !s_bHideWorkers;
	SameLine();
	FInputText("Filter scopes...", s_sFilter, std::max(GetContentRegionAvail().x, H::Draw.Scale(110.f)));

	if (!tSnapshot.frames)
	{
		TextUnformatted("Waiting for profiler data...");
		return;
	}

	const double flFPS = tSnapshot.frameMs > 0.0 ? 1000.0 / tSnapshot.frameMs : 0.0;
	const double flShare = tSnapshot.frameMs > 0.0 ? 100.0 * tSnapshot.featuresMs / tSnapshot.frameMs : 0.0;
	const double flEngineShare = tSnapshot.frameMs > 0.0 ? 100.0 * tSnapshot.engineMs / tSnapshot.frameMs : 0.0;
	const std::string sCPUCores = tSnapshot.processCpuValid && tSnapshot.elapsedMs > 0.0
		? std::format("{:.2f}", tSnapshot.processCpuMs / tSnapshot.elapsedMs) : "n/a";
	Text("Frame: %.2f ms (%.0f FPS) | Peak: %.2f ms (Session: %.2f ms) | CPU: %s cores",
		tSnapshot.frameMs, flFPS, tSnapshot.framePeakMs, tSnapshot.sessionFramePeakMs, sCPUCores.c_str());
	Text("Frame min/p50/p95/p99: %.2f / %.2f / %.2f / %.2f ms | Collector: %.3f ms/f (peak %.3f)",
		tSnapshot.frameMinMs, tSnapshot.frameP50Ms, tSnapshot.frameP95Ms, tSnapshot.frameP99Ms,
		tSnapshot.collectorMs, tSnapshot.collectorPeakMs);
	Text("Cheat: %.3f ms (%.1f%%) | Engine: %.2f ms (%.1f%%) | Workers: %.2f ms | Win #%llu (%u frames)",
		tSnapshot.featuresMs, flShare, tSnapshot.engineMs, flEngineShare, tSnapshot.workersMs,
		static_cast<unsigned long long>(tSnapshot.sequence), tSnapshot.frames);
	const auto uPublished = tSnapshot.sequence - (tSnapshot.partialWindow ? 1ULL : 0ULL);
	Text("Frame range: %llu-%llu | Window: %.1f ms %s | Retained: %llu/1200 | Overwritten: %llu",
		static_cast<unsigned long long>(tSnapshot.firstFrame), static_cast<unsigned long long>(tSnapshot.lastFrame),
		tSnapshot.elapsedMs, tSnapshot.partialWindow ? "(partial)" : "",
		static_cast<unsigned long long>(std::min<std::uint64_t>(uPublished, 1200)),
		static_cast<unsigned long long>(tSnapshot.historyOverwritten));
	Text("Lost scopes: %llu | Collector failures: %llu | Unattributed non-worker wall: %+.3f ms/f",
		static_cast<unsigned long long>(tSnapshot.droppedScopes), static_cast<unsigned long long>(tSnapshot.collectorFailures),
		tSnapshot.frameMs - tSnapshot.featuresMs - tSnapshot.engineMs);
	TextWrapped("%s", s_sStatus.empty() ? "Self excludes child scopes. [E] = engine original, [W] = worker. Worker time is parallel; unattributed wall can be negative with concurrent non-worker threads. Idle means no activity in this window or its descendants." : s_sStatus.c_str());

	DrawProfilerGraph(vGraph);

	if (s_pIndexedSnapshot != pSnapshot)
	{
		s_vIndexed = BuildIndexedRows(tSnapshot);
		s_pIndexedSnapshot = pSnapshot;
	}
	if (s_iViewMode == 0)
		DrawOverviewColumns(tSnapshot, s_vIndexed, s_sFilter, s_bHideIdle, s_bHideEngine, s_bHideWorkers);
	else if (s_iViewMode == 1)
		DrawTreeTable(tSnapshot, s_vIndexed, s_sFilter, s_bHideIdle, s_bHideEngine, s_bHideWorkers);
	else
		DrawHotspotsTable(tSnapshot, s_vIndexed, s_sFilter, s_bHideIdle, s_bHideEngine, s_bHideWorkers);
}

bool Pages::Draw(int iPage, int iSub)
{
	switch (iPage)
	{
	case MenuPageAimbot:
		F::AntiCheatCompatibility.EnforceSettings();
		switch (iSub)
		{
		case 0: AimbotGeneral(); return true;
		case 1: AimbotWeapons(); return true;
		case 2: AimbotSupport(); return true;
		case 3: AimbotDraw(); return true;
		}
		break;
	case MenuPageVisuals:
		switch (iSub)
		{
		case 1: VisualsView(); return true;
		case 2: VisualsWorld(); return true;
		case 3: VisualsMenu(); return true;
		}
		break;
	case MenuPageHvH:
		F::AntiCheatCompatibility.EnforceSettings();
		switch (iSub)
		{
		case 0: HvHTicks(); return true;
		case 1: HvHAngles(); return true;
		}
		break;
	case MenuPageMisc:
		switch (iSub)
		{
		case 0: MiscMain(); return true;
		case 1: MiscAutomation(); return true;
		case 2: MiscBots(); return true;
		case 3: MiscQueueing(); return true;
		}
		break;
	case MenuPageAnticheat:
		if (iSub == 1)
		{
			AnticheatDetection();
			return true;
		}
		break;
	case MenuPagePlayers:
		if (iSub == 3)
		{
			PlayersLogging();
			return true;
		}
		break;
	case MenuPageSettings:
		if (iSub == 4)
		{
			SettingsPerformance();
			return true;
		}
		break;
	}
	return false;
}

void Pages::Search(const std::string& sSearch)
{
	if (sSearch.empty())
		return;

	static const std::unordered_map<const BaseVar*, BaseVar*> mTogglePairs = []
	{
		std::unordered_map<const BaseVar*, BaseVar*> mPairs;
		const auto fPair = [&mPairs](BaseVar& tToggle, BaseVar& tSlider) { mPairs[&tToggle] = &tSlider; };
		fPair(Vars::Aimbot::Healing::AutoSwitch, Vars::Aimbot::Healing::AutoSwitchHealth);
		fPair(Vars::Misc::Movement::NavBot::DangerOverlay, Vars::Misc::Movement::NavBot::DangerOverlayMaxDist);
		fPair(Vars::Misc::Automation::AutoRetry, Vars::Misc::Automation::AutoRetryHealth);
		fPair(Vars::Misc::Automation::AutoVoteMap, Vars::Misc::Automation::AutoVoteMapOption);
		fPair(Vars::Misc::Automation::AutoTaunt, Vars::Misc::Automation::AutoTauntChance);
		fPair(Vars::Misc::Automation::ChatSpam::Enable, Vars::Misc::Automation::ChatSpam::Interval);
		fPair(Vars::Misc::Automation::KillSay::Enable, Vars::Misc::Automation::KillSay::Chance);
		fPair(Vars::Misc::Queueing::AutoDumpProfiles, Vars::Misc::Queueing::AutoDumpDelay);
		fPair(Vars::Misc::MannVsMachine::BuyBot, Vars::Misc::MannVsMachine::MaxCash);
		fPair(Vars::Misc::Exploits::PingReducer, Vars::Misc::Exploits::PingTarget);
		return mPairs;
	}();

	static std::vector<BaseVar*> vVars = {};
	static uint32_t uStaticHash = 0;
	static bool bStaticDebug = false;
	const bool bDebug = Vars::Debug::Options[DEFAULT_BIND];
	if (const uint32_t uCurrHash = FNV1A::Hash32(sSearch.c_str()); uCurrHash != uStaticHash || bDebug != bStaticDebug)
	{
		const auto fLower = [](std::string sText)
		{
			std::transform(sText.begin(), sText.end(), sText.begin(), [](unsigned char c) { return char(std::tolower(c)); });
			return sText;
		};
		const std::string sSearch2 = fLower(sSearch);

		vVars.clear();
		for (auto& pBase : G::Vars())
		{
			if (!bDebug && pBase->m_iFlags & DEBUGVAR)
				continue;

			if (pBase->As<DragBox_t>() || pBase->As<WindowBox_t>())
				continue;

			std::vector<const char*> vSearch = { pBase->Name(), pBase->Section() };
			vSearch.insert(vSearch.end(), pBase->m_vNames.begin(), pBase->m_vNames.end());
			vSearch.insert(vSearch.end(), pBase->m_vValues.begin(), pBase->m_vValues.end());
			for (auto pSearch : vSearch)
			{
				std::string sSearch3 = pSearch;
				if (auto iFind = sSearch3.find("Vars::"); iFind != std::string::npos)
					sSearch3 = sSearch3.replace(iFind, strlen("Vars::"), "");
				if (auto iFind = sSearch3.find("##"); iFind != std::string::npos)
					sSearch3 = sSearch3.replace(iFind, strlen("##"), "");
				if (fLower(std::move(sSearch3)).find(sSearch2) != std::string::npos)
				{
					vVars.push_back(pBase);
					break;
				}
			}
		}

		uStaticHash = uCurrHash;
		bStaticDebug = bDebug;
	}

	if (vVars.empty())
	{
		const ImVec2 vTextSize = CalcTextSize("No results");
		GetWindowDrawList()->AddText(GetWindowPos() + ImVec2(floorf((GetWindowWidth() - vTextSize.x) * 0.5f), floorf(GetWindowHeight() * 0.4f)), FadeColor(F::Render.Inactive), "No results");
		return;
	}

	struct SearchGroup_t
	{
		std::string m_sLabel;
		std::vector<BaseVar*> m_vVars;
	};
	std::vector<SearchGroup_t> vGroups = {};
	for (auto pBase : vVars)
	{
		if (vGroups.empty() || FNV1A::Hash32(vGroups.back().m_vVars.front()->Section()) != FNV1A::Hash32(pBase->Section()))
			vGroups.push_back({ std::format("{}## {}", pBase->Section(), pBase->Name()), {} });
		vGroups.back().m_vVars.push_back(pBase);
	}

	std::vector<int> vColumns(vGroups.size());
	{
		float vHeights[2] = {};
		for (size_t i = 0; i < vGroups.size(); i++)
		{
			const int iColumn = vHeights[1] < vHeights[0] ? 1 : 0;
			vColumns[i] = iColumn;
			vHeights[iColumn] += GetSectionHeight(vGroups[i].m_sLabel.c_str(), H::Draw.Scale(36 + 34 * vGroups[i].m_vVars.size()));
		}
	}

	std::unordered_set<const BaseVar*> vConsumed = {};
	auto fDrawVar = [&](BaseVar* pBase)
	{
		if (vConsumed.contains(pBase))
			return;

		if (auto pVar = pBase->As<bool>())
		{
			const auto it = mTogglePairs.find(pBase);
			if (it != mTogglePairs.end())
			{
				vConsumed.insert(it->second);
				if (auto pSlider = it->second->As<int>())
					FToggleSlider(*pVar, *pSlider);
				else if (auto pSlider = it->second->As<float>())
					FToggleSlider(*pVar, *pSlider);
				else
					FToggle(*pVar);
			}
			else if (pVar->m_iFlags & ACTIONBIND)
				FBindAction(*pVar);
			else
				FToggle(*pVar);
		}
		else if (auto pVar = pBase->As<int>())
		{
			const uint32_t uHash = FNV1A::Hash32(pVar->Name());
			if (!pVar->m_vValues.empty() || uHash == FNV1A::Hash32Const("Vars::ESP::ActiveGroups"))
			{
				if (uHash == FNV1A::Hash32Const("Vars::Misc::Queueing::ForceRegions"))
				{
					using namespace Vars::Misc::Queueing;
					dropdown_with_group_headers(*pVar, FDropdownEnum::None, 0,
					{
						{ 0, "North America", ForceRegionsEnum::ATL | ForceRegionsEnum::ORD | ForceRegionsEnum::DFW | ForceRegionsEnum::LAX | ForceRegionsEnum::SEA | ForceRegionsEnum::IAD },
						{ 6, "Europe", ForceRegionsEnum::AMS | ForceRegionsEnum::FSN | ForceRegionsEnum::FRA | ForceRegionsEnum::HEL | ForceRegionsEnum::LHR | ForceRegionsEnum::MAD | ForceRegionsEnum::PAR | ForceRegionsEnum::STO | ForceRegionsEnum::VIE | ForceRegionsEnum::WAW },
						{ 16, "South America", ForceRegionsEnum::EZE | ForceRegionsEnum::LIM | ForceRegionsEnum::SCL | ForceRegionsEnum::GRU },
						{ 20, "Asia", ForceRegionsEnum::MAA | ForceRegionsEnum::DXB | ForceRegionsEnum::HKG | ForceRegionsEnum::BOM | ForceRegionsEnum::SEO | ForceRegionsEnum::SGP | ForceRegionsEnum::TYO },
						{ 27, "Australia", ForceRegionsEnum::SYD },
						{ 28, "Africa", ForceRegionsEnum::JNB }
					});
				}
					else if (uHash == FNV1A::Hash32Const("Vars::ESP::ActiveGroups"))
					{
						std::scoped_lock tBindsLock(F::Binds.m_mMutex);
						FDropdown(*pVar);
					}
					else if (pVar == &Vars::Visuals::World::Precipitation)
					{
						using namespace Vars::Visuals::World;
						FDropdown(*pVar, { "Off", "Ash", "Snowfall" }, { PrecipitationEnum::Off, PrecipitationEnum::Ash, PrecipitationEnum::Snowfall });
					}
					else
					FDropdown(*pVar);
			}
			else if (pVar->m_sExtra)
			{
				const char* sFormat = nullptr;
				switch (uHash)
				{
				case FNV1A::Hash32Const("Vars::Aimbot::Projectile::SplashAirCount"):
					if (!pVar->Map[DEFAULT_BIND])
						sFormat = "random";
					break;
				case FNV1A::Hash32Const("Vars::Misc::Automation::AutoTauntSlot"):
					if (!pVar->Map[DEFAULT_BIND])
						sFormat = "weapon";
				}
				FSlider(*pVar, FSliderEnum::None, sFormat);
			}
			else if (pVar->m_iFlags & NOBIND)
			{
				std::vector<int> vIgnore;
				switch (uHash)
				{
				case FNV1A::Hash32Const("Vars::Menu::PrimaryKey"): vIgnore = { Vars::Menu::SecondaryKey[DEFAULT_BIND], VK_LBUTTON, VK_RBUTTON }; break;
				case FNV1A::Hash32Const("Vars::Menu::SecondaryKey"): vIgnore = { Vars::Menu::PrimaryKey[DEFAULT_BIND], VK_LBUTTON, VK_RBUTTON }; break;
				default: vIgnore = { Vars::Menu::PrimaryKey[DEFAULT_BIND], Vars::Menu::SecondaryKey[DEFAULT_BIND] };
				}
				FKeybind(*pVar, FKeybindEnum::None, vIgnore);
			}
			else
			{
				switch (uHash)
				{
				case FNV1A::Hash32Const("Vars::Misc::Automation::AchievementSpamID"):
					FDropdown(*pVar, Vars::Misc::Automation::GetAchievementSpamDropdownEntries(), Vars::Misc::Automation::GetAchievementSpamDropdownIDs());
					break;
				case FNV1A::Hash32Const("Vars::Misc::Automation::ForceClass"):
					FDropdown(*pVar, { "Off", "Scout", "Soldier", "Pyro", "Demoman", "Heavy", "Engineer", "Medic", "Sniper", "Spy" }, { 0, 1, 3, 7, 4, 6, 9, 5, 2, 8 });
					break;
				case FNV1A::Hash32Const("Vars::Misc::MannVsMachine::BuyBotClass"):
					FDropdown(*pVar, { "Scout", "Soldier", "Pyro", "Demoman", "Heavy", "Engineer", "Sniper", "Spy" }, { 1, 3, 7, 4, 6, 9, 2, 8 });
					break;
				case FNV1A::Hash32Const("Vars::Misc::MannVsMachine::ChatCommands::Tag"):
				{
					std::vector<const char*> vEntries = { "None" };
					std::vector<int> vValues = { -1 };
					for (int i = 0; i < F::PlayerUtils.m_vTags.size(); i++)
					{
						if (!F::PlayerUtils.m_vTags[i].m_bAssignable)
							continue;
						vEntries.push_back(F::PlayerUtils.m_vTags[i].m_sName.c_str());
						vValues.push_back(i);
					}
					FDropdown(*pVar, vEntries, vValues);
					break;
				}
				case FNV1A::Hash32Const("Vars::Misc::Queueing::MannUpTourIndex"):
					FDropdown(*pVar, F::MvmQueue.m_tTourDropdown.m_vEntries, {}, FDropdownEnum::NoSanitization);
					break;
				case FNV1A::Hash32Const("Vars::Misc::Queueing::BootcampMissionBits"):
					FDropdown(*pVar, F::MvmQueue.m_tBootcampDropdown.m_vEntries, {}, FDropdownEnum::Multi | FDropdownEnum::NoSanitization);
					break;
				default:
					FSDropdown(*pVar);
				}
			}
		}
		else if (auto pVar = pBase->As<float>())
		{
			const char* sFormat = nullptr;
			switch (FNV1A::Hash32(pVar->Name()))
			{
			case FNV1A::Hash32Const("Vars::Visuals::Prediction::PlayerDrawDuration"):
			case FNV1A::Hash32Const("Vars::Visuals::Prediction::ProjectileDrawDuration"):
				if (!pVar->Map[DEFAULT_BIND])
					sFormat = "timed";
				break;
			case FNV1A::Hash32Const("Vars::Aimbot::Projectile::SplashRotateX"):
			case FNV1A::Hash32Const("Vars::Aimbot::Projectile::SplashRotateY"):
				if (pVar->Map[DEFAULT_BIND] < 0.f)
					sFormat = "random";
				break;
			case FNV1A::Hash32Const("Vars::Aimbot::Zombie::MaxDistance"):
			case FNV1A::Hash32Const("Vars::Aimbot::Passtime::MaxGoalDistance"):
			case FNV1A::Hash32Const("Vars::Aimbot::Passtime::PreferGoalDistance"):
			case FNV1A::Hash32Const("Vars::Aimbot::Passtime::MinPassGain"):
			case FNV1A::Hash32Const("Vars::Aimbot::Passtime::PressureRange"):
				if (pVar->Map[DEFAULT_BIND] <= 0.f)
					sFormat = "Auto";
				break;
			case FNV1A::Hash32Const("Vars::Aimbot::Healing::ActivationHealthPercent"):
				if (pVar->Map[DEFAULT_BIND] <= 0.f)
					sFormat = "Off";
			}
			FSlider(*pVar, FSliderEnum::None, sFormat);
		}
		else if (auto pVar = pBase->As<IntRange_t>())
			FSlider(*pVar);
		else if (auto pVar = pBase->As<FloatRange_t>())
			FSlider(*pVar);
		else if (auto pVar = pBase->As<std::string>())
			FSDropdown(*pVar);
		else if (auto pVar = pBase->As<std::vector<std::pair<std::string, ChamsMaterial_t>>>())
			FMDropdown(*pVar);
		else if (auto pVar = pBase->As<Color_t>())
			FColorPicker(*pVar, FColorPickerEnum::Full);
		else if (auto pVar = pBase->As<Gradient_t>())
		{
			FColorPicker(*pVar, true, FColorPickerEnum::Left);
			FColorPicker(*pVar, false, FColorPickerEnum::Right);
		}
	};

	if (!PageTable("SearchTable", 2))
		return;

	const int iColumns = TableGetColumnCount();
	for (int iColumn = 0; iColumn < iColumns; iColumn++)
	{
		TableNextColumn();
		for (size_t i = 0; i < vGroups.size(); i++)
		{
			if (iColumns > 1 && vColumns[i] != iColumn)
				continue;

			if (Section(vGroups[i].m_sLabel.c_str()))
			{
				for (auto pBase : vGroups[i].m_vVars)
					fDrawVar(pBase);
			} EndSection();
		}
		if (iColumns == 1)
			break;
	}

	EndTable();
}

#endif
