#include "Createmove.h"
#include "../../Utils/Profiler/Profiler.h"

#include "../Aimbot/Aimbot.h"
#include "../Aimbot/AimbotGlobal/AimbotGlobal.h"
#include "../Aimbot/AutoDetonate/AutoDetonate.h"
#include "../Backtrack/Backtrack.h"
#include "../CritHack/CritHack.h"
#include "../EnginePrediction/EnginePrediction.h"
#include "../Misc/Misc.h"
#include "../NoSpread/NoSpread.h"
#include "../NoSpread/NoSpreadHitscan/NoSpreadHitscan.h"
#include "../PacketManip/PacketManip.h"
#include "../Resolver/Resolver.h"
#include "../Ticks/Ticks.h"
#include "../Visuals/Visuals.h"
#ifndef TEXTMODE
#include "../Visuals/SkinChanger/SkinChanger.h"
#endif
#include "../Visuals/FakeAngle/FakeAngle.h"
#include "../Spectate/Spectate.h"
#include "../AntiCheatCompatibility/AntiCheatCompatibility.h"
#include "../NavBot/Objectives.h"
#include "../NavBot/NavBotCore.h"
#include "../NavBot/NavEngine.h"
#include "../FollowBot/FollowBot.h"
#include "../AutoJoin/AutoJoin.h"
#include "../Misc/AutoItem/AutoItem.h"
#include "../Misc/AutoVote/AutoVote.h"


void CCreateMove::UpdateInfo(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	G::PSilentAngles = G::SilentAngles = G::Attacking = G::Throwing = false;
	G::LastUserCmd = G::CurrentUserCmd ? G::CurrentUserCmd : pCmd;
	G::CurrentUserCmd = pCmd;
	G::OriginalCmd = *pCmd;

	if (!pWeapon)
		return;

	SDK::CanAttack(pLocal, pWeapon, pCmd, G::CanPrimaryAttack, G::CanSecondaryAttack, G::Reloading);
	G::Attacking = SDK::IsAttacking(pLocal, pWeapon, pCmd);
	G::PrimaryWeaponType = SDK::GetWeaponType(pWeapon, &G::SecondaryWeaponType);
	G::CanHeadshot = pWeapon->CanHeadshot() || pWeapon->AmbassadorCanHeadshot(TICKS_TO_TIME(pLocal->m_nTickBase()));
}

void CCreateMove::Run(int nSequenceNum, float flInputSampleFrametime)
{
	PERF_SCOPE("CreateMove");
	{
		PERF_SCOPE("Engine.CreateMove");
		char autoallow[16];
		S::C_BaseAnimating_AutoAllowBoneAccess.Call<void>(autoallow, true, false);
		I::MDLCache->BeginLock();
		I::Input->CreateMove(nSequenceNum, flInputSampleFrametime, !I::ClientState->IsPaused());
		I::MDLCache->EndLock();
		S::C_BaseAnimating_AutoAllowBoneAccessOnDelete.Call<void>(autoallow);
	}

#ifdef DEBUG_HOOKS
	if (!Vars::Hooks::CHLClient_CreateMove[DEFAULT_BIND])
		return;
#endif

	auto pLocal = H::Entities.GetLocal();
	if (!pLocal)
		return;

	auto pWeapon = H::Entities.GetWeapon();
	CUserCmd* pCmd = &I::Input->m_pCommands[nSequenceNum % MULTIPLAYER_BACKUP];
	{
		PERF_SCOPE("Engine.PredictionUpdate");
		I::Prediction->Update(I::ClientState->m_nDeltaTick, I::ClientState->m_nDeltaTick > 0, I::ClientState->last_command_ack, I::ClientState->lastoutgoingcommand + I::ClientState->chokedcommands);
	}

	UpdateInfo(pLocal, pWeapon, pCmd);
#ifndef TEXTMODE
	{ PERF_SCOPE("Spectate.CreateMove"); F::Spectate.CreateMove(pCmd); }
#endif
	{ PERF_SCOPE("Misc.Pre"); F::Misc.RunPre(pLocal, pCmd); }
	{ PERF_SCOPE("AutoJoin.Run"); F::AutoJoin.Run(pLocal); }
	{ PERF_SCOPE("AutoItem.Run"); F::AutoItem.Run(pLocal); }
	{ PERF_SCOPE("Triggers.Refresh"); SDK::RefreshTriggerStorage(); }
	{ PERF_SCOPE("Objectives.Update"); F::GameObjectiveController.Update(); }
	{ PERF_SCOPE("AimbotGlobal.Observe"); F::AimbotGlobal.ObservePlayers(); }
	{ PERF_SCOPE("BotUtils.Run"); F::BotUtils.Run(pLocal, pWeapon, pCmd); }
	{ PERF_SCOPE("AutoVote.Run"); F::AutoVote.Run(pLocal); }
	{ PERF_SCOPE("Backtrack.CreateMove"); F::Backtrack.CreateMove(pLocal, pWeapon, pCmd); }

	{ PERF_SCOPE("Ticks.Start"); F::Ticks.Start(pLocal, pCmd); }
	{
		PERF_SCOPE("Aimbot.Run");
		F::Aimbot.Run(pLocal, pWeapon, pCmd);
	}
	{ PERF_SCOPE("Ticks.End"); F::Ticks.End(pLocal, pCmd); }
	{
		{ PERF_SCOPE("FollowBot.Run"); F::FollowBot.Run(pLocal, pCmd); }
		{ PERF_SCOPE("NavBot.Run"); F::NavBotCore.Run(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("NavEngine.Run"); F::NavEngine.Run(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("BotUtils.ApplySlot"); F::BotUtils.ApplySlot(pLocal, pCmd); }
		{ PERF_SCOPE("VSHController.RunBoss"); F::VSHController.RunBoss(pLocal, pCmd); }
		{ PERF_SCOPE("ZIController.CreateMove"); F::ZIController.CreateMove(pLocal, pCmd); }
		{ PERF_SCOPE("BotUtils.HandleSmartJump"); F::BotUtils.HandleSmartJump(pLocal, pCmd); }
		{ PERF_SCOPE("CritHack.Run"); F::CritHack.Run(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("CritHack.CacheDrawInfo"); F::CritHack.CacheDrawInfo(pLocal); }
		{ PERF_SCOPE("NoSpread.Run"); F::NoSpread.Run(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("AutoDetonate.Capture"); F::AutoDetonate.Capture(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("Misc.Post"); F::Misc.RunPost(pLocal, pCmd); }
		{ PERF_SCOPE("Misc.AutoFaNJump"); F::Misc.AutoFaNJump(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("PacketManip.Run"); F::PacketManip.Run(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("Ticks.CreateMove"); F::Ticks.CreateMove(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("AntiAim.Run"); F::AntiAim.Run(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("Compatibility.CreateMove"); F::AntiCheatCompatibility.CreateMove(pCmd); }
#ifndef TEXTMODE
		{ PERF_SCOPE("SkinChanger.FakeTauntMove"); F::SkinChanger.FakeTauntMove(pLocal, pCmd); }
#endif
		
#ifndef TEXTMODE
		{ PERF_SCOPE("Visuals.CreateMove"); F::Visuals.CreateMove(pLocal, pWeapon, pCmd); }
		{ PERF_SCOPE("Visuals.LocalAnimations"); F::Visuals.LocalAnimations(pLocal, pWeapon, pCmd); }
#endif
	}
	{ PERF_SCOPE("EnginePrediction.End"); F::EnginePrediction.End(pLocal, pCmd); }
		{ PERF_SCOPE("Resolver.CreateMove"); F::Resolver.CreateMove(); }
		{ PERF_SCOPE("NoSpreadHitscan.AskForPlayerPerf"); F::NoSpreadHitscan.AskForPlayerPerf(); }
	G::Choking = !G::SendPacket, G::LastUserCmd = pCmd;
}
