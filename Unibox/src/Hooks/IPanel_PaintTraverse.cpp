#include "../SDK/SDK.h"
#include "../Utils/Profiler/Profiler.h"

MAKE_HOOK(IPanel_PaintTraverse, U::Memory.GetVirtual(I::Panel, 41), void,
	void* rcx, VPANEL vguiPanel, bool forceRepaint, bool allowForce)
{
	DEBUG_RETURN(IPanel_PaintTraverse, rcx, vguiPanel, forceRepaint, allowForce);
	PERF_SCOPE("Hook.PaintTraverse");

#ifdef TEXTMODE
	{
		PERF_ENGINE_SCOPE("Engine.PaintTraverse");
		CALL_ORIGINAL(rcx, vguiPanel, forceRepaint, allowForce);
	}
#else
	if (G::Unload || !vguiPanel)
	{
		PERF_ENGINE_SCOPE("Engine.PaintTraverse");
		return CALL_ORIGINAL(rcx, vguiPanel, forceRepaint, allowForce);
	}

	if (!Vars::Visuals::UI::StreamerMode.Value)
	{
		PERF_ENGINE_SCOPE("Engine.PaintTraverse");
		return CALL_ORIGINAL(rcx, vguiPanel, forceRepaint, allowForce);
	}

	const char* szName = I::Panel->GetName(vguiPanel);
	if (!szName)
	{
		PERF_ENGINE_SCOPE("Engine.PaintTraverse");
		return CALL_ORIGINAL(rcx, vguiPanel, forceRepaint, allowForce);
	}

	switch (FNV1A::Hash32(szName))
	{
	case FNV1A::Hash32Const("SteamFriendsList"):
	case FNV1A::Hash32Const("avatar"):
	case FNV1A::Hash32Const("RankPanel"):
	case FNV1A::Hash32Const("ModelContainer"):
	case FNV1A::Hash32Const("ServerLabelNew"):
		return;
	}

	{
		PERF_ENGINE_SCOPE("Engine.PaintTraverse");
		CALL_ORIGINAL(rcx, vguiPanel, forceRepaint, allowForce);
	}
#endif
}
