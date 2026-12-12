#include "Events.h"

#include "../../Core/Core.h"
#include "../../Utils/Log/Log.h"
#include "../../Utils/Profiler/Profiler.h"
#include "../../Features/Aimbot/AutoHeal/AutoHeal.h"
#include "../../Features/Backtrack/Backtrack.h"
#include "../../Features/CritHack/CritHack.h"
#include "../../Features/Misc/Misc.h"
#include "../../Features/PacketManip/AntiAim/AntiAim.h"
#include "../../Features/Output/Output.h"
#include "../../Features/Resolver/Resolver.h"
#ifdef _DEBUG
#include "../../Features/Simulation/NeuralPrediction/NeuralPrediction.h"
#endif
#include "../../Features/Visuals/Visuals.h"
#include "../../Features/Visuals/Hitmarker/Hitmarker.h"
#include "../../Features/Killstreak/Killstreak.h"
#include "../../Features/NavBot/NavEngine.h"
#include "../../Features/NavBot/WorldTracker.h"
#include "../../Features/NavBot/Jobs/NavBotJobs.h"
#include "../../Features/Commands/Commands.h"
#ifdef TEXTMODE
#include "../../Features/Misc/NamedPipe/NamedPipe.h"
#endif


bool CEventListener::Initialize()
{
	m_bFailed = false;
	static constexpr const char* s_aEvents[] = {
		"client_beginconnect", "client_connected", "client_disconnect", "game_newmap", "teamplay_round_start", "teamplay_flag_event", "escort_progress", "escort_speed", "escort_recede", "scorestats_accumulated_update", "mvm_reset_stats", "stats_resetround", "mvm_wave_complete", "player_connect_client", "player_spawn", "player_changeclass", "player_hurt", "player_death", "vote_cast", "vote_maps_changed", "item_pickup", "revive_player_notify", "party_chat"
	};

	for (const char* szEvent : s_aEvents)
	{
		I::GameEventManager->AddListener(this, szEvent, false);

		if (!I::GameEventManager->FindListener(this, szEvent))
		{
			if (!strcmp(szEvent, "party_chat")) // depends on game state, not critical
				continue;

			U::Core.AppendFailText(std::format("Failed to add listener: {}", szEvent).c_str());
			m_bFailed = true;
		}
	}

	if (m_bFailed)
		Log::Error("events", "Event listener initialization failed");
	else
		Log::Info("events", "Registered {} game event listeners", sizeof(s_aEvents) / sizeof(s_aEvents[0]));

	return !m_bFailed;
}

void CEventListener::Unload()
{
	I::GameEventManager->RemoveListener(this);
}

void CEventListener::FireGameEvent(IGameEvent* pEvent)
{
	TRACK_HOOK;
	PERF_SCOPE("Events.FireGameEvent");

	if (!pEvent || G::Unload)
		return;

	static bool bAutoAbandonedMannUp = false;

	auto pLocal = H::Entities.GetLocal();
	auto uHash = FNV1A::Hash32(pEvent->GetName());

	F::Output.Event(pEvent, uHash, pLocal);
	if (I::EngineClient->IsPlayingDemo())
		return;

	F::CritHack.Event(pEvent, uHash, pLocal);
	F::AutoHeal.Event(pEvent, uHash);
	F::Misc.Event(pEvent, uHash);
	F::WorldTracker.OnGameEvent(pEvent, uHash);
#ifndef TEXTMODE
	F::Visuals.Event(pEvent, uHash);
	F::Hitmarker.Event(pEvent, uHash);
#else
	F::NamedPipe.Event(pEvent, uHash);
#endif
	switch (uHash)
	{
	case FNV1A::Hash32Const("client_disconnect"):
		Log::Info("event", "client_disconnect");
#ifdef _DEBUG
		F::NeuralPred.OnLevelChange();
#endif
		bAutoAbandonedMannUp = false;
		return;
	case FNV1A::Hash32Const("game_newmap"):
		Log::Info("event", "game_newmap ({})", pEvent->GetString("mapname"));
#ifdef _DEBUG
		F::NeuralPred.OnLevelChange();
#endif
		bAutoAbandonedMannUp = false;
		return;
	case FNV1A::Hash32Const("teamplay_round_start"):
	case FNV1A::Hash32Const("mvm_reset_stats"):
	{
		bAutoAbandonedMannUp = false;
		return;
	}
	case FNV1A::Hash32Const("mvm_wave_complete"):
	{
		if (!Vars::Misc::MannVsMachine::AutoAbandonMannUp.Value || bAutoAbandonedMannUp || !I::TFGCClientSystem)
			return;

		auto pGameRules = I::TFGameRules();
		if (!pGameRules || !pGameRules->m_bPlayingMannVsMachine() || pGameRules->GetCurrentMatchGroup() != k_eTFMatchGroup_MvM_MannUp)
			return;

		auto pObjectiveResource = H::Entities.GetObjectiveResource();
		if (!pObjectiveResource)
			return;

		int iWave = pObjectiveResource->m_nMannVsMachineWaveCount();
		int iMaxWave = pObjectiveResource->m_nMannVsMachineMaxWaveCount();
		int iCompletedWave = pObjectiveResource->m_bMannVsMachineBetweenWaves() && iWave > 1 ? iWave - 1 : iWave;
		if (iMaxWave <= 1 || iCompletedWave != iMaxWave - 1)
			return;

		bAutoAbandonedMannUp = true;
		I::TFGCClientSystem->AbandonCurrentMatch();
		return;
	}
	case FNV1A::Hash32Const("player_hurt"):
	{
		F::Resolver.PlayerHurt(pEvent);
#ifdef _DEBUG
		const int iVictim = I::EngineClient->GetPlayerForUserID(pEvent->GetInt("userid"));
		if (iVictim > 0 && iVictim < CNeuralPrediction::kMaxPlayers)
			F::NeuralPred.OnPlayerEvent(iVictim, false);
#endif
		return;
	}
	case FNV1A::Hash32Const("player_death"):
	{
#ifdef _DEBUG
		const int iVictim = I::EngineClient->GetPlayerForUserID(pEvent->GetInt("userid"));
		if (iVictim > 0 && iVictim < CNeuralPrediction::kMaxPlayers)
			F::NeuralPred.OnPlayerEvent(iVictim, true);
#endif
		return;
	}
	case FNV1A::Hash32Const("player_spawn"):
	{
		if (I::EngineClient->GetPlayerForUserID(pEvent->GetInt("userid")) != I::EngineClient->GetLocalPlayer())
			return;

		F::Backtrack.SetLerp();
#ifndef TEXTMODE
		F::Killstreak.PlayerSpawn(pEvent);
#endif
		F::NavEngine.CancelPath();
		F::NavBotDanger.ResetSpawn();
		F::NavBotMVMSniper.Reset();
		return;
	}
	case FNV1A::Hash32Const("party_chat"):
	{
		if (pEvent->GetInt("type") != 1) // k_eTFPartyChatType_MemberChat
			return;

		const uint64_t uSteamID = std::strtoull(pEvent->GetString("steamid"), nullptr, 10);
		F::Commands.RunChat(pEvent->GetString("text"), uint32_t(uSteamID & 0xFFFFFFFFull), true);
		return;
	}
	case FNV1A::Hash32Const("revive_player_notify"):
	{
		if (!Vars::Misc::MannVsMachine::InstantRevive.Value || pEvent->GetInt("entindex") != I::EngineClient->GetLocalPlayer())
			return;

		KeyValues* kv = new KeyValues("MVM_Revive_Response");
		kv->SetBool("accepted", true);
		I::EngineClient->ServerCmdKeyValues(kv);
	}
	}
}
