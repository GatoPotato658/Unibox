#include "Ticks.h"
#include "../../Utils/Profiler/Profiler.h"

#include "../PacketManip/AntiAim/AntiAim.h"
#include "../EnginePrediction/EnginePrediction.h"
#include "../Aimbot/AutoRocketJump/AutoRocketJump.h"
#include "../AntiCheatCompatibility/AntiCheatCompatibility.h"
#include "../Backtrack/Backtrack.h"
#include "../Createmove/Createmove.h"
#include "../ImGui/IndicatorPanel.h"
#include "../Misc/Misc.h"


void CTicks::Reset()
{
	m_bDoubletap = m_bRecharge = m_bWarp = m_bRechargeQueue = m_bAntiWarp = m_bTimingUnsure = m_bShifted = false;
	m_bGoalReached = true;
	m_bFinalTick = false;
	m_iShiftedTicks = m_iShiftedGoal = m_iShiftStart = 0;
	m_iWait = m_iDeficit = 0;
	m_vShootPos = {};
	m_vShootAngle = std::nullopt;

	m_aFixes = {};
	m_aBatches = {};
	m_iSendTick = 0;
	m_iLastSendTick = -1;
	m_dSendClock = m_dLastSendClock = 0.0;
	m_iServerTick = m_iServerAck = -1;
	m_dOffsetLow = m_dOffsetHigh = 0.0;
	m_bOffsetKnown = false;
}

int TickbaseFix_t::AdjustedTick(int iTickBase) const
{
	if (!m_bMultiplayer)
		return m_iServerTick - m_iSimulationTicks + m_iFrameTicks;

	const int iIdeal = m_iServerTick + m_iCorrectionTicks;
	const int iEstimated = iTickBase + m_iSimulationTicks;
	if (iEstimated > iIdeal + m_iCorrectionTicks || iEstimated < iIdeal - m_iCorrectionTicks)
		return iIdeal - m_iSimulationTicks + m_iFrameTicks;

	return iTickBase;
}

bool TickbaseFix_t::SameFrame(const TickbaseFix_t& tOther) const
{
	return m_iServerTick == tOther.m_iServerTick && m_iFrameTicks == tOther.m_iFrameTicks
		&& m_iCorrectionTicks == tOther.m_iCorrectionTicks && m_bMultiplayer == tOther.m_bMultiplayer;
}

double CTicks::PacketTime(bool bLoopback)
{
	if (bLoopback)
		return *reinterpret_cast<double*>(U::Memory.RelToAbs(S::net_time(), 4));

	static auto Plat_FloatTime = U::Memory.GetModuleExport<double(*)()>("tier0.dll", "Plat_FloatTime");
	return Plat_FloatTime();
}

double CTicks::ClockNow()
{
	auto pNetChan = I::ClientState->m_NetChannel;
	if (!pNetChan || pNetChan->IsLoopback())
		return double(m_iSendTick);

	return PacketTime(false) / TICK_INTERVAL;
}

int CTicks::ArrivalTick(double dClock) const
{
	const double dLands = dClock + (m_dOffsetLow + m_dOffsetHigh) * 0.5;
	const int iTick = int(dLands);
	return iTick < dLands ? iTick + 1 : iTick;
}

int CTicks::ProcessTickLimit()
{
	static auto sv_maxusrcmdprocessticks = H::ConVars.FindVar("sv_maxusrcmdprocessticks");
	const int iLimit = sv_maxusrcmdprocessticks->GetInt();
	return iLimit > 0 && I::GlobalVars->maxClients > 1 ? iLimit : std::numeric_limits<int>::max();
}

void CTicks::LocateOffset()
{
	bool bKnown = false;
	double dLow = 0.0, dHigh = 0.0;

	const int iOldest = std::max(m_iServerAck - MULTIPLAYER_BACKUP, 0);
	for (int iCommand = m_iServerAck; iCommand > iOldest; iCommand--)
	{
		auto& tBatch = m_aBatches[iCommand % MULTIPLAYER_BACKUP];
		if (tBatch.m_iLastCommand != iCommand || tBatch.m_iBy < 0)
			continue;

		const double dEarliest = tBatch.m_iAfter - tBatch.m_dSent;
		const double dLatest = tBatch.m_iBy - tBatch.m_dSent;
		if (bKnown && (dEarliest >= dHigh || dLatest <= dLow))
			break;

		dLow = bKnown ? std::max(dLow, dEarliest) : dEarliest;
		dHigh = bKnown ? std::min(dHigh, dLatest) : dLatest;
		bKnown = true;
	}

	m_dOffsetLow = dLow;
	m_dOffsetHigh = dHigh;
	m_bOffsetKnown = bKnown;
}

void CTicks::ObserveServerTick()
{
	const int iTick = I::ClientState->m_ClockDriftMgr.m_nServerTick;
	if (iTick == m_iServerTick)
		return;

	const int iAck = I::ClientState->command_ack;
	if (m_iServerTick >= 0 && iTick > m_iServerTick && iAck > m_iServerAck)
	{
		const int iOldest = std::max(m_iServerAck, iAck - MULTIPLAYER_BACKUP);
		for (int iCommand = iAck; iCommand > iOldest; iCommand--)
		{
			auto& tBatch = m_aBatches[iCommand % MULTIPLAYER_BACKUP];
			if (tBatch.m_iLastCommand == iCommand)
				tBatch.m_iAfter = m_iServerTick, tBatch.m_iBy = iTick;
		}
	}

	m_iServerTick = iTick;
	m_iServerAck = iAck;
	LocateOffset();
}

bool CTicks::RecordFix(int iCommand, int iCommands)
{
	if (!m_bOffsetKnown || iCommand < 0 || iCommands <= 0)
		return false;

	static auto sv_clockcorrection_msecs = H::ConVars.FindVar("sv_clockcorrection_msecs");
	const float flCorrection = sv_clockcorrection_msecs ? sv_clockcorrection_msecs->GetFloat() : 60.f;
	const bool bLoopback = I::ClientState->m_NetChannel && I::ClientState->m_NetChannel->IsLoopback();

	const TickbaseFix_t tPlan = {
		iCommand,
		std::min(iCommands, ProcessTickLimit()),
		ArrivalTick(m_dSendClock),
		bLoopback ? std::max(I::GlobalVars->simTicksThisFrame, 1) : 1,
		TIME_TO_TICKS(std::clamp(flCorrection / 1000.f, 0.f, 1.f)),
		I::GlobalVars->maxClients > 1
	};

	auto& tSlot = m_aFixes[iCommand % MULTIPLAYER_BACKUP];
	bool bChanged = tSlot.m_iCommand != tPlan.m_iCommand || tSlot.m_iSimulationTicks != tPlan.m_iSimulationTicks || !tSlot.SameFrame(tPlan);
	if (bChanged)
		tSlot = tPlan;

	for (int i = iCommand + 1; i < iCommand + iCommands; i++)
	{
		auto& tInterior = m_aFixes[i % MULTIPLAYER_BACKUP];
		if (tInterior.m_iCommand == i)
		{
			tInterior = {};
			bChanged = true;
		}
	}

	return bChanged;
}

int CTicks::GroupStart(int iCommand)
{
	auto& tCurrent = m_aFixes[iCommand % MULTIPLAYER_BACKUP];
	if (!tCurrent.m_bSent)
		return iCommand;

	const int iLimit = ProcessTickLimit();
	const TickbaseFix_t* pHead = &tCurrent;
	int iFirst = iCommand, iEnd = iCommand, iCommands = 0;

	for (int i = std::max(I::ClientState->last_command_ack + 1, iCommand - MULTIPLAYER_BACKUP + 1); i <= iCommand; i++)
	{
		auto& tPacket = m_aFixes[i % MULTIPLAYER_BACKUP];
		if (tPacket.m_iCommand != i || !tPacket.m_bSent)
			continue;

		if (i != iEnd || !tPacket.SameFrame(*pHead) || iCommands + tPacket.m_iSimulationTicks > iLimit)
			pHead = &tPacket, iFirst = i, iCommands = 0;

		iCommands += tPacket.m_iSimulationTicks;
		iEnd = i + tPacket.m_iSimulationTicks;
	}

	return iFirst;
}

bool CTicks::AdjustTickbase(CTFPlayer* pPlayer, int iCommand)
{
	if (iCommand < 0)
		return false;

	auto& tFix = m_aFixes[iCommand % MULTIPLAYER_BACKUP];
	if (tFix.m_iCommand != iCommand || GroupStart(iCommand) < iCommand)
		return false;

	TickbaseFix_t tGroup = tFix;
	if (tGroup.m_bSent)
	{
		const int iLimit = ProcessTickLimit();
		for (int iNext = iCommand + tGroup.m_iSimulationTicks; tGroup.m_iSimulationTicks < iLimit;)
		{
			auto& tFollowing = m_aFixes[iNext % MULTIPLAYER_BACKUP];
			if (tFollowing.m_iCommand != iNext || !tFollowing.m_bSent || tFollowing.m_iSimulationTicks <= 0
				|| !tFollowing.SameFrame(tGroup) || tGroup.m_iSimulationTicks + tFollowing.m_iSimulationTicks > iLimit)
				break;

			tGroup.m_iSimulationTicks += tFollowing.m_iSimulationTicks;
			iNext += tFollowing.m_iSimulationTicks;
		}
	}

	const int iBefore = pPlayer->m_nTickBase();
	const int iAfter = tGroup.AdjustedTick(iBefore);
	pPlayer->m_nTickBase() = iAfter;
	return iAfter != iBefore;
}

int CTicks::CommandFrame(int iCommand) const
{
	if (iCommand < 0)
		return -1;

	for (int i = iCommand; i > 0 && i > iCommand - MULTIPLAYER_BACKUP; i--)
	{
		const TickbaseFix_t& tBatch = m_aFixes[i % MULTIPLAYER_BACKUP];
		if (tBatch.m_iCommand != i)
			continue;
		if (tBatch.m_bSent && iCommand < i + tBatch.m_iSimulationTicks)
			return tBatch.m_iServerTick;
		break;
	}

	if (!m_bOffsetKnown)
		return -1;

	return ArrivalTick(m_dSendClock);
}

void CTicks::OnMoveSent(int iCommand, int iCommands)
{
	if (iCommands <= 0 || iCommand < iCommands)
		return;

	m_dSendClock = m_dLastSendClock = ClockNow();
	m_iLastSendTick = m_iSendTick;
	m_aBatches[iCommand % MULTIPLAYER_BACKUP] = { iCommand, m_dSendClock };

	auto pLocal = H::Entities.GetLocal();
	if (!pLocal || !pLocal->IsAlive())
		return;

	const int iFirst = iCommand - iCommands + 1;
	const bool bChanged = RecordFix(iFirst, iCommands);
	auto& tSent = m_aFixes[iFirst % MULTIPLAYER_BACKUP];
	if (tSent.m_iCommand == iFirst)
		tSent.m_bSent = true;

	if (bChanged || GroupStart(iFirst) < iFirst)
		I::Prediction->m_nCommandsPredicted = 0;
}

void CTicks::Recharge(CTFPlayer* pLocal)
{
	if (!m_bGoalReached)
		return;

	m_bRecharge = false;
	bool bPassive = false;

	static float flPassiveTime = 0.f;
	flPassiveTime = std::max(flPassiveTime - TICK_INTERVAL, -TICK_INTERVAL);
	if (Vars::Doubletap::PassiveRecharge.Value && 0.f >= flPassiveTime)
	{
		bPassive = true;
		flPassiveTime += 1.f / Vars::Doubletap::PassiveRecharge.Value;
	}

	if (m_iDeficit)
	{
		bPassive = true;
		m_iDeficit--;
		m_iShiftedTicks--;
	}

	if (!Vars::Doubletap::RechargeTicks.Value && !bPassive && !m_bRechargeQueue
		|| m_bDoubletap || m_bWarp || m_iShiftedTicks >= m_iMaxShift)
		return;

	m_bRecharge = true;
	m_bRechargeQueue = false;
	m_iShiftedGoal = m_iShiftedTicks + 1;
}

static bool ShouldPeekWarp()
{
	return Vars::AutoPeek::Enabled.Value && Vars::AutoPeek::Warp.Value && F::Misc.IsPeekReturning() && !F::AntiCheatCompatibility.Active();
}

static bool SecondaryReadyForDoubletap(CTFWeaponBase* pWeapon)
{
	if (!pWeapon)
		return true;
	const int iWeaponID = pWeapon->GetWeaponID();
	return (iWeaponID != TF_WEAPON_PIPEBOMBLAUNCHER && iWeaponID != TF_WEAPON_CANNON) || G::CanSecondaryAttack;
}

void CTicks::Warp()
{
	if (!m_bGoalReached)
		return;

	m_bWarp = false;
	if (!m_bFinalTick || !CanSendMove(true))
		return;
	if (!Vars::Doubletap::Warp.Value && !ShouldPeekWarp()
		|| !m_iShiftedTicks || m_bDoubletap || m_bRecharge)
		return;

	m_bWarp = true;
	const int iShift = std::min(Vars::Doubletap::WarpRate.Value, std::max(std::min(m_iMaxUsrCmdProcessTicks, MAX_COMMANDS) - I::ClientState->chokedcommands, 0));
	m_iShiftedGoal = std::max(m_iShiftedTicks - iShift + 1, 0);
}

void CTicks::Doubletap(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	if (!m_bGoalReached)
		return;

	if (m_bDoubletap && m_iShiftedTicks != m_iShiftStart)
		return;
	if (!m_bFinalTick || !CanSendMove(true))
		return;
	if (!Vars::Doubletap::Doubletap.Value
		|| m_iWait || m_bWarp || m_bRecharge)
		return;

	if (auto pWeapon = H::Entities.GetWeapon(); !SecondaryReadyForDoubletap(pWeapon) || !CanShift(pWeapon))
		return;

	bool bAttacking = G::PrimaryWeaponType == EWeaponType::MELEE ? pCmd->buttons & IN_ATTACK : G::Attacking;
	if (!G::CanPrimaryAttack && !G::Reloading || !bAttacking && !m_bDoubletap || F::AutoRocketJump.IsRunning())
		return;

	m_bDoubletap = true;
	const int iShift = std::min(Vars::Doubletap::TickLimit.Value, std::max(std::min(m_iMaxUsrCmdProcessTicks, MAX_COMMANDS) - I::ClientState->chokedcommands, 0));
	m_iShiftedGoal = std::max(m_iShiftedTicks - iShift + 1, 0);
	if (Vars::Doubletap::AntiWarp.Value)
		m_bAntiWarp = pLocal->m_hGroundEntity();
}

static Vec3 s_vVelocity = {};
static int s_iMaxTicks = 0;
void CTicks::AntiWarp(CTFPlayer* pLocal, float flYaw, float& flForwardMove, float& flSideMove, int iTicks)
{
	s_iMaxTicks = std::max(iTicks + 1, s_iMaxTicks);

	Vec3 vAngles; Math::VectorAngles(s_vVelocity, vAngles);
	vAngles.y = flYaw - vAngles.y;
	Vec3 vForward; Math::AngleVectors(vAngles, &vForward);
	vForward *= s_vVelocity.Length2D();

	if (iTicks > std::max(s_iMaxTicks - 8, 3))
		flForwardMove = -vForward.x, flSideMove = -vForward.y;
	else if (iTicks > 3)
		flForwardMove = flSideMove = 0.f;
	else
		flForwardMove = vForward.x, flSideMove = vForward.y;
}
void CTicks::AntiWarp(CTFPlayer* pLocal, float flYaw, float& flForwardMove, float& flSideMove)
{
	AntiWarp(pLocal, flYaw, flForwardMove, flSideMove, GetTicks());
}
void CTicks::AntiWarp(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	if (m_bAntiWarp)
		AntiWarp(pLocal, pCmd->viewangles.y, pCmd->forwardmove, pCmd->sidemove);
	else
	{
		s_vVelocity = pLocal->m_vecVelocity();
		s_iMaxTicks = 0;
	}
}

bool CTicks::ValidWeapon(CTFWeaponBase* pWeapon)
{
	switch (pWeapon->GetWeaponID())
	{
	case TF_WEAPON_PDA:
	case TF_WEAPON_PDA_ENGINEER_BUILD:
	case TF_WEAPON_PDA_ENGINEER_DESTROY:
	case TF_WEAPON_PDA_SPY:
	case TF_WEAPON_PDA_SPY_BUILD:
	case TF_WEAPON_BUILDER:
	case TF_WEAPON_INVIS:
	case TF_WEAPON_GRAPPLINGHOOK:
	case TF_WEAPON_JAR_MILK:
	case TF_WEAPON_LUNCHBOX:
	case TF_WEAPON_BUFF_ITEM:
	case TF_WEAPON_ROCKETPACK:
	case TF_WEAPON_JAR_GAS:
	case TF_WEAPON_LASER_POINTER:
	case TF_WEAPON_MEDIGUN:
	case TF_WEAPON_SNIPERRIFLE:
	case TF_WEAPON_SNIPERRIFLE_DECAP:
	case TF_WEAPON_SNIPERRIFLE_CLASSIC:
	case TF_WEAPON_COMPOUND_BOW:
	case TF_WEAPON_JAR:
		return false;
	}

	return true;
}

void CTicks::SendMoveFunc()
{
	PERF_SCOPE("Ticks.SendMoveFunc");
	CLC_Move moveMsg;
	byte data[4000];
	moveMsg.m_DataOut.StartWriting(data, sizeof(data));

	int nCommands = 1 + I::ClientState->chokedcommands;
	moveMsg.m_nNewCommands = std::clamp(nCommands, 0, MAX_NEW_COMMANDS);
	int nExtraCommands = nCommands - moveMsg.m_nNewCommands;
	moveMsg.m_nBackupCommands = std::clamp(nExtraCommands, 2, MAX_BACKUP_COMMANDS);

	int nNumCmds = moveMsg.m_nNewCommands + moveMsg.m_nBackupCommands;
	{
		const int iAllowedNewCommands = std::max(m_iMaxUsrCmdProcessTicks - m_iShiftedTicks, 0);
		const int iCmdCount = nNumCmds - 3;
		if (iCmdCount > iAllowedNewCommands)
		{
			SDK::Output("clc_Move", std::format("{:d} sent <{:d} | {:d}>, max was {:d}.", iCmdCount + 3, moveMsg.m_nNewCommands, moveMsg.m_nBackupCommands, iAllowedNewCommands).c_str(), { 255, 0, 0, 255 });
			m_iDeficit = iCmdCount - iAllowedNewCommands;
		}
	}

	bool bOk = true;
	{
		const int nNextCommandNr = I::ClientState->lastoutgoingcommand + nCommands;
		for (int nFrom = -1, nTo = nNextCommandNr - nNumCmds + 1; nTo <= nNextCommandNr; nTo++)
		{
			const bool bIsNewCmd = nTo >= nNextCommandNr - moveMsg.m_nNewCommands + 1;
			bOk = bOk && I::Client->WriteUsercmdDeltaToBuffer(&moveMsg.m_DataOut, nFrom, nTo, bIsNewCmd);
			nFrom = nTo;
		}
	}

	if (bOk)
	{
		if (nExtraCommands)
			I::ClientState->m_NetChannel->m_nChokedPackets -= nExtraCommands;

		I::ClientState->m_NetChannel->SendNetMsg(moveMsg);
	}
}

bool CTicks::CanSendMove(bool bFinalTick)
{
	if (!I::ClientState->m_NetChannel || I::DemoPlayer->IsPlayingBack())
		return false;

	static auto host_limitlocal = H::ConVars.FindVar("host_limitlocal");
	if (I::ClientState->m_NetChannel->IsLoopback() && !host_limitlocal->GetInt())
		return true;

	return bFinalTick && PacketTime(true) >= I::ClientState->m_flNextCmdTime && I::ClientState->m_NetChannel->CanPacket();
}

void CTicks::MoveFunc(float accumulated_extra_samples, bool bFinalTick)
{
	PERF_SCOPE("Ticks.MoveFunc");
	m_iShiftedTicks--;
	if (m_iWait > 0)
		m_iWait--;

	if (!CanShift(H::Entities.GetWeapon()))
		m_iWait = -1;

	m_bGoalReached = bFinalTick && m_iShiftedTicks == m_iShiftedGoal;

	if (I::ClientState->m_nSignonState < SIGNONSTATE_CONNECTED || !S::Host_ShouldRun.Call<bool>())
		return;

	const bool bCanSendPacket = CanSendMove(bFinalTick);
	G::SendPacket = bCanSendPacket;

	if (I::DemoPlayer->IsPlayingBack())
	{
		if (!I::ClientState->ishltv && !I::ClientState->isreplay)
			return;

		G::SendPacket = false;
	}

	double net_time = *reinterpret_cast<double*>(U::Memory.RelToAbs(S::net_time(), 4));

	if (I::ClientState->m_nSignonState == SIGNONSTATE_FULL)
	{
		int nNextCommandNr = I::ClientState->lastoutgoingcommand + I::ClientState->chokedcommands + 1;
		if (RecordFix(I::ClientState->lastoutgoingcommand + 1, I::ClientState->chokedcommands + 1) && I::ClientState->chokedcommands)
			I::Prediction->m_nCommandsPredicted = 0;
		F::CreateMove.Run(nNextCommandNr, TICK_INTERVAL - accumulated_extra_samples);
		if (!bCanSendPacket)
			G::SendPacket = false;
		else if (I::ClientState->chokedcommands >= std::min(m_iMaxUsrCmdProcessTicks, MAX_COMMANDS) - 1)
			G::SendPacket = true;
		else if (m_bDoubletap || m_bWarp && G::Attacking != 1)
			G::SendPacket = bFinalTick && m_iShiftedTicks == m_iShiftedGoal;

		if (I::DemoRecorder->IsRecording())
			I::DemoRecorder->RecordUserInput(nNextCommandNr);

		if (!G::SendPacket)
		{
			I::ClientState->m_NetChannel->SetChoked();
			I::ClientState->chokedcommands++;
		}
		else
			SendMoveFunc();
	}

	if (!G::SendPacket)
		return;

	if (I::ClientState->m_nSignonState == SIGNONSTATE_FULL)
	{
		if (I::ClientState->m_NetChannel->IsTimingOut() && !I::DemoPlayer->IsPlayingBack())
		{
			struct con_nprint_s
			{
				int		index;			// Row #
				float	time_to_live;	// # of seconds before it disappears. -1 means to display for 1 frame then go away.
				float	color[3];		// RGB colors ( 0.0 -> 1.0 scale )
				bool	fixed_width_font;
			} np;

			np.time_to_live = 1.f;
			np.index = 2;
			np.fixed_width_font = false;
			np.color[0] = 1.f;
			np.color[1] = 0.2f;
			np.color[2] = 0.2f;

			float flTimeOut = I::ClientState->m_NetChannel->GetTimeoutSeconds();
			float flRemainingTime = flTimeOut - I::ClientState->m_NetChannel->GetTimeSinceLastReceived();
			S::Con_NXPrintf.Call<void>(&np, "WARNING:  Connection Problem"); np.index = 3;
			S::Con_NXPrintf.Call<void>(&np, "Auto-disconnect in %.1f seconds", flRemainingTime);

			I::ClientState->ForceFullUpdate();
		}

		float host_frametime_unbounded = *reinterpret_cast<float*>(U::Memory.RelToAbs(S::host_frametime_unbounded(), 4));
		float host_frametime_stddeviation = *reinterpret_cast<float*>(U::Memory.RelToAbs(S::host_frametime_stddeviation(), 4));

		NET_Tick tickMsg(I::ClientState->m_nDeltaTick, host_frametime_unbounded, host_frametime_stddeviation);
		I::ClientState->m_NetChannel->SendNetMsg(tickMsg);
	}

	const int iCommands = I::ClientState->chokedcommands + 1;
	I::ClientState->lastoutgoingcommand = I::ClientState->m_NetChannel->SendDatagram(NULL);
	I::ClientState->chokedcommands = 0;
	if (I::ClientState->m_nSignonState == SIGNONSTATE_FULL)
		OnMoveSent(I::ClientState->lastoutgoingcommand, iCommands);

	static auto cl_cmdrate = H::ConVars.FindVar("cl_cmdrate");
	if (I::ClientState->m_nSignonState == SIGNONSTATE_FULL)
	{
		float flCommandInterval = 1.0f / cl_cmdrate->GetFloat();
		float flMaxDelta = std::min(TICK_INTERVAL, flCommandInterval);
		float flDelta = std::clamp((float)(net_time - I::ClientState->m_flNextCmdTime), 0.0f, flMaxDelta);
		I::ClientState->m_flNextCmdTime = net_time + flCommandInterval - flDelta;
	}
	else
		I::ClientState->m_flNextCmdTime = net_time + 0.2f;
}

void CTicks::Move(float accumulated_extra_samples, bool bFinalTick)
{
	m_bFinalTick = bFinalTick;
	m_iSendTick++;
	m_dSendClock = m_iLastSendTick < 0 ? ClockNow() : m_dLastSendClock + (m_iSendTick - m_iLastSendTick);

	MoveManage();

	m_iShiftedTicks = std::min(m_iShiftedTicks, m_iMaxShift);
	m_iShiftedTicks = std::max(m_iShiftedTicks, 0) + 1;

	m_iShiftedGoal = std::clamp(m_iShiftedGoal, 0, m_iMaxShift);
	if (m_iShiftedTicks > m_iShiftedGoal) // normal use/doubletap/teleport
	{
		if (m_bGoalReached)
		{
			m_iShiftStart = m_iShiftedTicks - 1;
			m_bShifted = false;
		}

		int iAvailable = std::max(std::min(m_iMaxUsrCmdProcessTicks, MAX_COMMANDS) - I::ClientState->chokedcommands, 0);
		if (!CanSendMove(bFinalTick))
			iAvailable = std::max(iAvailable - 1, 0);
		int iMade = 0;
		while (m_iShiftedTicks > m_iShiftedGoal && iMade < iAvailable)
		{
			m_bShifted |= m_iShiftedTicks - 1 != m_iShiftedGoal;
			const bool bLast = iMade + 1 == iAvailable || m_iShiftedTicks - 1 == m_iShiftedGoal;
			MoveFunc(accumulated_extra_samples, bFinalTick && bLast);
			iMade++;
		}

		m_bGoalReached = m_iShiftedTicks == m_iShiftedGoal
			&& (!(m_bDoubletap || m_bWarp) || !I::ClientState->chokedcommands);
		if (m_bGoalReached)
		{
			m_bAntiWarp = m_bTimingUnsure = false;
			if (m_bWarp)
				m_iDeficit = 0;

			m_bDoubletap = m_bWarp = false;
		}
	}
	else // else recharge, run once if we have any choked ticks
	{
		if (I::ClientState->chokedcommands
			&& I::ClientState->chokedcommands < std::min(m_iMaxUsrCmdProcessTicks, MAX_COMMANDS) - !CanSendMove(bFinalTick))
			MoveFunc(accumulated_extra_samples, bFinalTick);
	}
}

void CTicks::MoveManage()
{
	PERF_SCOPE("Ticks.MoveManage");
	auto pLocal = H::Entities.GetLocal();
	if (!pLocal)
		return;

	static auto sv_maxusrcmdprocessticks = H::ConVars.FindVar("sv_maxusrcmdprocessticks");
	m_iMaxUsrCmdProcessTicks = sv_maxusrcmdprocessticks->GetInt();
	if (m_iMaxUsrCmdProcessTicks <= 0)
		m_iMaxUsrCmdProcessTicks = MAX_COMMANDS;
	if (F::AntiCheatCompatibility.Active())
		m_iMaxUsrCmdProcessTicks = std::min(m_iMaxUsrCmdProcessTicks, 8);
	m_iMaxShift = std::max(std::min({ m_iMaxUsrCmdProcessTicks - (F::AntiAim.YawOn() ? F::AntiAim.AntiAimTicks() : 0), Vars::Doubletap::RechargeLimit.Value, MAX_COMMANDS }), 1);

	Recharge(pLocal);
	Warp();

	if (!m_bRecharge)
		m_iWait = std::max(m_iWait, 0);
	if (auto pWeapon = H::Entities.GetWeapon(); !pWeapon || !ValidWeapon(pWeapon))
		m_iWait = -1;
}

void CTicks::CreateMove(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	Doubletap(pLocal, pCmd);
	if (G::Attacking && pWeapon && pWeapon->GetWeaponID() != TF_WEAPON_PIPEBOMBLAUNCHER && pWeapon->GetWeaponID() != TF_WEAPON_CANNON)
		m_iWait = Vars::Doubletap::TickLimit.Value;
	const bool bPeekWarp = ShouldPeekWarp();
	if (bPeekWarp && m_bFinalTick && CanSendMove(true) && !m_bDoubletap && !m_bRecharge && !m_bWarp && m_iShiftedTicks > 0)
	{
		m_bWarp = true;
		const int iShift = std::min(Vars::Doubletap::WarpRate.Value, std::max(std::min(m_iMaxUsrCmdProcessTicks, MAX_COMMANDS) - I::ClientState->chokedcommands, 0));
		m_iShiftedGoal = std::max(m_iShiftedTicks - iShift + 1, 0);
	}
	else if (m_bWarp && !Vars::Doubletap::Warp.Value && !bPeekWarp)
		m_iShiftedGoal = m_iShiftedTicks;
	AntiWarp(pLocal, pCmd);
	ManagePacket(pCmd);

	SaveShootPos(pLocal);
	SaveShootAngle(pCmd);

	if (m_bDoubletap && m_iShiftedTicks == m_iShiftStart && pWeapon && pWeapon->IsInReload())
		m_bTimingUnsure = true;
}

void CTicks::ManagePacket(CUserCmd* pCmd)
{
	if (!m_bDoubletap && !m_bWarp)
	{
		static bool bWasSet = false;
		bool bCanChoke = CanChoke(true); // failsafe
		if (G::PSilentAngles && bCanChoke)
			G::SendPacket = false, bWasSet = true;
		else if (bWasSet || !bCanChoke)
			G::SendPacket = true, bWasSet = false;

		bool bShouldShift = m_iShiftedTicks && m_iShiftedTicks + I::ClientState->chokedcommands >= m_iMaxUsrCmdProcessTicks;
		if (!G::SendPacket && bShouldShift)
			m_iShiftedGoal = std::max(m_iShiftedGoal - 1, 0);
	}
	else
	{
		if (m_bWarp && G::Attacking == 1)
		{
			G::SendPacket = true;
			return;
		}

		G::SendPacket = m_iShiftedGoal == m_iShiftedTicks;
		if (I::ClientState->chokedcommands >= std::min(m_iMaxUsrCmdProcessTicks, MAX_COMMANDS) - 1) // prevent overchoking
			G::SendPacket = true;
	}
}

void CTicks::Start(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	Vec2 vOriginalMove; int iOriginalButtons;
	if (m_bPredictAntiwarp = m_bAntiWarp || GetTicks(H::Entities.GetWeapon()) && Vars::Doubletap::AntiWarp.Value && pLocal->m_hGroundEntity())
	{
		vOriginalMove = { pCmd->forwardmove, pCmd->sidemove };
		iOriginalButtons = pCmd->buttons;

		AntiWarp(pLocal, pCmd->viewangles.y, pCmd->forwardmove, pCmd->sidemove);
	}

	F::EnginePrediction.Start(pLocal, pCmd);

	if (m_bPredictAntiwarp)
	{
		pCmd->forwardmove = vOriginalMove.x, pCmd->sidemove = vOriginalMove.y;
		pCmd->buttons = iOriginalButtons;
	}
}

void CTicks::End(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	if (m_bPredictAntiwarp && !m_bAntiWarp && !G::Attacking)
	{
		F::EnginePrediction.End(pLocal, pCmd);
		F::EnginePrediction.Start(pLocal, pCmd);
	}
}

bool CTicks::CanChoke(bool bCanShift, int iMaxTicks)
{
	bool bCanChoke = I::ClientState->chokedcommands < std::min(m_iMaxUsrCmdProcessTicks, MAX_COMMANDS) - 1;
	if (bCanChoke && !bCanShift)
		bCanChoke = m_iShiftedTicks + I::ClientState->chokedcommands < iMaxTicks;
	return bCanChoke;
}
bool CTicks::CanChoke(bool bCanShift)
{
	return CanChoke(bCanShift, m_iMaxUsrCmdProcessTicks);
}

int CTicks::GetTicks(CTFWeaponBase* pWeapon)
{
	if (m_bDoubletap && m_iShiftedGoal < m_iShiftedTicks)
		return m_iShiftedTicks - m_iShiftedGoal;

	if (!Vars::Doubletap::Doubletap.Value
		|| m_iWait || m_bWarp || m_bRecharge || F::AutoRocketJump.IsRunning()
		|| pWeapon && !G::CanPrimaryAttack && !G::Reloading)
		return 0;

	if (!m_bFinalTick || !CanSendMove(true) || !SecondaryReadyForDoubletap(pWeapon) || !CanShift(pWeapon))
		return 0;

	return std::max(std::min({ Vars::Doubletap::TickLimit.Value - 1, m_iShiftedTicks, m_iMaxShift, m_iMaxUsrCmdProcessTicks - I::ClientState->chokedcommands - 1, MAX_COMMANDS - I::ClientState->chokedcommands - 1 }), 0);
}

bool CTicks::CanShift(CTFWeaponBase* pWeapon)
{
	const int iTicks = std::min({ m_iShiftedTicks + 1, m_iMaxUsrCmdProcessTicks, MAX_COMMANDS });
	return iTicks >= std::min(Vars::Doubletap::TickLimit.Value, MAX_COMMANDS) || pWeapon && iTicks > 0 && GetShotsWithinPacket(pWeapon, iTicks) > 1;
}

int CTicks::GetShotsWithinPacket(CTFWeaponBase* pWeapon, int iTicks)
{
	iTicks = std::min({ m_iMaxShift + 1, iTicks, m_iMaxUsrCmdProcessTicks, MAX_COMMANDS });

	int iDelay = 1;
	switch (pWeapon->GetWeaponID())
	{
	case TF_WEAPON_MINIGUN:
	case TF_WEAPON_PIPEBOMBLAUNCHER:
	case TF_WEAPON_CANNON:
		iDelay = 2;
	}

	const int iFireTicks = static_cast<int>(std::ceilf(pWeapon->GetFireRate() / TICK_INTERVAL));
	if (iFireTicks <= 0)
		return 1;

	return 1 + (iTicks - iDelay) / iFireTicks;
}

void CTicks::SaveShootPos(CTFPlayer* pLocal)
{
	if (m_iShiftedTicks == m_iShiftStart)
		m_vShootPos = pLocal->GetShootPos();
}
Vec3 CTicks::GetShootPos()
{
	return m_vShootPos;
}

void CTicks::SaveShootAngle(CUserCmd* pCmd)
{
	static auto sv_maxusrcmdprocessticks_holdaim = H::ConVars.FindVar("sv_maxusrcmdprocessticks_holdaim");

	if (G::SendPacket)
		m_vShootAngle = std::nullopt;
	else if (!m_vShootAngle && G::Attacking == 1 && sv_maxusrcmdprocessticks_holdaim->GetBool())
		m_vShootAngle = pCmd->viewangles;
}
Vec3* CTicks::GetShootAngle()
{
	if (m_vShootAngle && I::ClientState->chokedcommands)
		return &m_vShootAngle.value();
	return nullptr;
}

bool CTicks::IsTimingUnsure()
{	// actually knowing when we'll shoot would be better than this, but this is fine for now
	return m_bTimingUnsure;
}

void CTicks::CacheDrawInfo(CTFPlayer* pLocal)
{
	if (!(Vars::Menu::Indicators.Value & Vars::Menu::IndicatorsEnum::Ticks) || !pLocal || !pLocal->IsAlive())
	{
		m_tDrawCache.Set({});
		return;
	}

	const int iAntiAimTicks = std::clamp(F::AntiAim.YawOn() ? F::AntiAim.AntiAimTicks() : 0, 0, std::max(m_iMaxUsrCmdProcessTicks, 0));
	const int iChokedTicks = std::max(I::ClientState->chokedcommands - iAntiAimTicks, 0);
	const int iMaxTicks = std::clamp(m_iMaxUsrCmdProcessTicks - iAntiAimTicks, 0, MAX_COMMANDS);
	m_tDrawCache.Set({ std::clamp(m_iShiftedTicks + iChokedTicks, 0, iMaxTicks), iMaxTicks, m_iWait != 0, true });
}

void CTicks::Draw()
{
	static float flCurrentProgress = 0.f;
	static IndicatorAnim_t tAnim;
	static std::shared_ptr<const DrawCache_t> s_pLastValidCache;

	const auto pCache = m_tDrawCache.Get();
	if (pCache->m_bValid)
		s_pLastValidCache = pCache;

	const bool bEnabled = (Vars::Menu::Indicators.Value & Vars::Menu::IndicatorsEnum::Ticks) != 0;
	const bool bVisible = bEnabled && I::EngineClient->IsInGame() && pCache->m_bValid;

	bool bOpening = true;
	const float flAnim = tAnim.Update(bVisible, bOpening);
	if (!tAnim.ShouldDraw(bVisible))
	{
		flCurrentProgress = 0.f;
		return;
	}

	const auto& tDraw = pCache->m_bValid ? *pCache : *s_pLastValidCache;
	const float flTargetProgress = tDraw.m_iMaxTicks > 0 ? static_cast<float>(tDraw.m_iTicks) / static_cast<float>(tDraw.m_iMaxTicks) : 0.f;
	flCurrentProgress = std::lerp(flCurrentProgress, flTargetProgress, std::clamp(ImGui::GetIO().DeltaTime * 10.f, 0.f, 1.f));
	if (std::abs(flCurrentProgress - flTargetProgress) < 0.001f)
		flCurrentProgress = flTargetProgress;

	const DragBox_t dtPos = Vars::Menu::TicksDisplay.Value;
	const float flPanelWidth = H::Draw.IndicatorScale(180.f, Scale_Round);
	const float flPanelHeight = H::Draw.IndicatorScale(29.f, Scale_Round);
	const ImVec2 vPanelPos =
	{
		static_cast<float>(dtPos.x) - flPanelWidth / 2.f,
		static_cast<float>(dtPos.y)
	};

	ImDrawList* pDrawList = ImGui::GetBackgroundDrawList();
	const int iVtxStart = pDrawList->VtxBuffer.Size;
	const int iCmdStart = pDrawList->CmdBuffer.Size;

	DrawIndicatorPanel(
		pDrawList,
		vPanelPos,
		flPanelWidth,
		flPanelHeight,
		"Ticks",
		std::format("{} / {}", tDraw.m_iTicks, tDraw.m_iMaxTicks).c_str(),
		Vars::Menu::Theme::Active.Value,
		Vars::Menu::Theme::Active.Value,
		tDraw.m_bWait ? Color_t(255, 150, 0, 255) : Color_t(0, 255, 100, 255),
		flCurrentProgress,
		tDraw.m_bWait,
		"Not Ready");

	TransformIndicatorVertices(pDrawList, iVtxStart, pDrawList->VtxBuffer.Size, iCmdStart, pDrawList->CmdBuffer.Size, flAnim, bOpening, ImGui::GetIO().DisplaySize);
}
