#include "SpreadFix.h"

#include "SpreadFixProjectile/SpreadFixProjectile.h"
#include "SpreadFixHitscan/SpreadFixHitscan.h"

bool CSpreadFix::ShouldRun(CTFWeaponBase* pWeapon)
{
	if (!Vars::Aim::General::SpreadFix.Value
		|| !pWeapon || G::Attacking != 1)
		return false;

	return true;
}

void CSpreadFix::StoreAngle(CUserCmd* pCmd, bool bFinal)
{
	if (!Vars::Aim::General::SpreadFix.Value)
	{
		m_vOffset = {};
		return;
	}

	if (G::PrimaryWeaponType == EWeaponType::HITSCAN && I::ClientState->chokedcommands && m_vOffset)
		return;

	if (!bFinal)
		m_vAngles = pCmd->viewangles;
	else
		m_vOffset = pCmd->viewangles - m_vAngles;
}

void CSpreadFix::Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd)
{
	StoreAngle(pCmd, false);
	if (!ShouldRun(pWeapon))
		return;

	F::SpreadFixHitscan.Run(pLocal, pWeapon, pCmd);
	F::SpreadFixProjectile.Run(pLocal, pWeapon, pCmd);
	StoreAngle(pCmd, true);
}

Vec3 CSpreadFix::GetOffset()
{
	return m_vOffset;
}