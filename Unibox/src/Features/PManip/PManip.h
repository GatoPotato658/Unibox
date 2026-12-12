#pragma once
#include "../../SDK/SDK.h"
#include "Choke/Choke.h"
#include "Desync/Desync.h"

class CPManip
{
public:
	void Run(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, CUserCmd* pCmd);
};

ADD_FEATURE(CPManip, PManip);