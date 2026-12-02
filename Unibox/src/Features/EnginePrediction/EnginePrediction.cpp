#include "EnginePrediction.h"
#include "../../Utils/Profiler/Profiler.h"

#include "Doors.h"
#include "../Ticks/Ticks.h"
#include "../Simulation/MovementSimulation/MovementSimulation.h"

// account for interp and origin compression when simulating local player
void CEnginePrediction::AdjustPlayers(CBaseEntity* pLocal)
{
	m_vRestore.clear();

	for (auto pEntity : H::Entities.GetGroup(EntityEnum::PlayerAll))
	{
		auto pPlayer = pEntity->As<CTFPlayer>();
		if (pPlayer == pLocal || pPlayer->IsDormant() || !pPlayer->IsAlive() || pPlayer->IsAGhost())
			continue;

		const Vec3 vAbsOrigin = pPlayer->GetAbsOrigin();
		const Vec3 vOrigin = pPlayer->m_vecOrigin();
		const bool bOriginChanged = vAbsOrigin != vOrigin;

		m_vRestore.push_back({ pPlayer, vAbsOrigin, pPlayer->m_vecMins(), pPlayer->m_vecMaxs(), bOriginChanged });

		if (bOriginChanged)
			pPlayer->SetAbsOrigin(vOrigin);
		pPlayer->m_vecMins() += PLAYER_ORIGIN_COMPRESSION;
		pPlayer->m_vecMaxs() -= PLAYER_ORIGIN_COMPRESSION;
	}
}
void CEnginePrediction::RestorePlayers()
{
	for (const auto& tEntry : m_vRestore)
	{
		if (tEntry.m_bOriginChanged)
			tEntry.m_pPlayer->SetAbsOrigin(tEntry.m_vOrigin);
		tEntry.m_pPlayer->m_vecMins() = tEntry.m_vMins;
		tEntry.m_pPlayer->m_vecMaxs() = tEntry.m_vMaxs;
	}
}

void CEnginePrediction::Simulate(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	PERF_SCOPE("Prediction.Simulate");
	const int nOldTickBase = pLocal->m_nTickBase();
	const bool bOldIsFirstPrediction = I::Prediction->m_bFirstTimePredicted;
	const bool bOldInPrediction = I::Prediction->m_bInPrediction;

	I::MoveHelper->SetHost(pLocal);
	pLocal->m_pCurrentCommand() = pCmd;
	G::RandomSeed() = MD5_PseudoRandom(pCmd->command_number) & std::numeric_limits<int>::max();

	I::Prediction->m_bFirstTimePredicted = false;
	I::Prediction->m_bInPrediction = true;
	I::Prediction->SetLocalViewAngles(pCmd->viewangles);

	AdjustPlayers(pLocal);
	F::Doors.Pose(pCmd->command_number);
	I::Prediction->SetupMove(pLocal, pCmd, I::MoveHelper, &m_tMoveData);
	I::GameMovement->ProcessMovement(pLocal, &m_tMoveData);
	I::Prediction->FinishMove(pLocal, pCmd, &m_tMoveData);
	F::Doors.RecordPredicted(pCmd->command_number, pLocal);
	F::Doors.Restore();
	RestorePlayers();
	
	I::MoveHelper->SetHost(nullptr);
	pLocal->m_pCurrentCommand() = nullptr;
	G::RandomSeed() = -1;

	pLocal->m_nTickBase() = nOldTickBase;
	I::Prediction->m_bFirstTimePredicted = bOldIsFirstPrediction;
	I::Prediction->m_bInPrediction = bOldInPrediction;

	if (static int nLastTickBase = 0; nLastTickBase != nOldTickBase)
		F::MoveSim.StorePlayer(pLocal, m_tMoveData, TICKS_TO_TIME(nOldTickBase)), nLastTickBase = nOldTickBase;
}



void CEnginePrediction::Start(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	PERF_SCOPE("Prediction.Start");
	m_bInPrediction = true;
	if (!pLocal->IsAlive())
		return;

	auto pMap = pLocal->GetPredDescMap();
	if (!pMap)
		return;

	m_nOldTickCount = I::GlobalVars->tickcount;
	m_flOldCurrentTime = I::GlobalVars->curtime;
	m_flOldFrameTime = I::GlobalVars->frametime;

	size_t iSize = pLocal->GetIntermediateDataSize();
	if (!m_tLocal.m_pData) 
	{
		m_tLocal.m_pData = reinterpret_cast<byte*>(I::MemAlloc->Alloc(iSize));
		m_tLocal.m_iSize = iSize;
	}
	else if (m_tLocal.m_iSize != iSize)
	{
		m_tLocal.m_pData = reinterpret_cast<byte*>(I::MemAlloc->Realloc(m_tLocal.m_pData, iSize));
		m_tLocal.m_iSize = iSize;
	}

	CPredictionCopy copy = { PC_EVERYTHING, m_tLocal.m_pData, PC_DATA_PACKED, pLocal, PC_DATA_NORMAL };
	copy.TransferData("EnginePredictionStart", pLocal->entindex(), pMap);

	F::Ticks.AdjustTickbase(pLocal, pCmd->command_number);

	I::GlobalVars->tickcount = pLocal->m_nTickBase();
	I::GlobalVars->curtime = TICKS_TO_TIME(I::GlobalVars->tickcount);
	I::GlobalVars->frametime = I::Prediction->m_bEnginePaused ? 0.f : TICK_INTERVAL;

	Simulate(pLocal, pCmd);
}

void CEnginePrediction::End(CTFPlayer* pLocal, CUserCmd* pCmd)
{
	PERF_SCOPE("Prediction.End");
	m_bInPrediction = false;
	if (!pLocal->IsAlive())
		return;

	auto pMap = pLocal->GetPredDescMap();
	if (!pMap)
		return;

	I::GlobalVars->tickcount = m_nOldTickCount;
	I::GlobalVars->curtime = m_flOldCurrentTime;
	I::GlobalVars->frametime = m_flOldFrameTime;

	CPredictionCopy copy = { PC_EVERYTHING, pLocal, PC_DATA_NORMAL, m_tLocal.m_pData, PC_DATA_PACKED };
	copy.TransferData("EnginePredictionEnd", pLocal->entindex(), pMap);
}

void CEnginePrediction::Unload()
{
	if (m_tLocal.m_pData)
	{
		I::MemAlloc->Free(m_tLocal.m_pData);
		m_tLocal = {};
	}
}
