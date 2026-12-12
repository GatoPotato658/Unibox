#include "PManip.h"

#include "../Visuals/AngleOffset/AngleOffset.h"
#include "../Ticks/Ticks.h"
#include "../Misc/Misc.h"

static inline bool DesyncCheck(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	return F::Desync.YawOn() && F::Desync.ShouldRun(pLocal, pWeapon, pCmd) && !F::Ticks.m_bRecharge
		&& !F::Misc.IsDuckSpeedActive()
		&& I::ClientState->chokedcommands < F::Desync.DesyncTicks();
}

void CPManip::Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	F::AngleOffset.bDrawStyle = Vars::Choke::Mode.Value || F::Desync.DesyncOn();

	G::SendPacket = true;
	F::Choke.Run(pLocal, pWeapon, pCmd);
	if (DesyncCheck(pLocal, pWeapon, pCmd))
		G::SendPacket = false;
}