#pragma once
#include "../../../SDK/SDK.h"

class CAngleOffset
{
public:
	void Run(CTFPlayer* pLocal);

	matrix3x4 aBones[MAXSTUDIOBONES];
	bool bBonesSetup = false;

	bool bDrawStyle = false;
};

ADD_FEATURE(CAngleOffset, AngleOffset);