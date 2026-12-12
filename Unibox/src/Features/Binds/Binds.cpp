#include "Binds.h"

#include "../ImGui/Menu/Menu.h"
#include "../Configs/Configs.h"
#include "../Misc/Radio/Radio.h"
#include <functional>

#define IsType(t) pBase->m_iType == typeid(t).hash_code()

static std::unordered_map<BaseVar*, int> s_mVars = {};

template <class T>
static inline void SetMain(BaseVar*& pBase, int iBind)
{
	auto pVar = pBase->As<T>();

	if (const auto it = pVar->Map.find(iBind); it != pVar->Map.end())
	{
		if (pVar->Value != it->second)
			pVar->Value = it->second;
		if (iBind != DEFAULT_BIND)
			s_mVars.emplace(pBase, iBind);
	}
}
#define Set(t, b) if (IsType(t)) SetMain<t>(pBase, b);

static bool s_bUI = false, s_bMenu = false;
static bool s_bActionInput = false, s_bMainMenu = false;

struct SpectatorState_t
{
	bool m_bChecked = false;
	bool m_bFirst = false;
	bool m_bThird = false;
};

static inline void LoopVars(int iBind, std::vector<BaseVar*>& vVars = G::Vars())
{
	const bool bDefault = iBind == DEFAULT_BIND;
	for (auto pBase : vVars)
	{
		if (s_mVars.contains(pBase) || pBase->m_iFlags & (NOSAVE | NOBIND) && !bDefault)
			continue;

		Set(bool, iBind)
		else Set(int, iBind)
		else Set(float, iBind)
		else Set(IntRange_t, iBind)
		else Set(FloatRange_t, iBind)
		else Set(std::string, iBind)
		else Set(VA_LIST(std::vector<std::pair<std::string, ChamsMaterial_t>>), iBind)
		else Set(Color_t, iBind)
		else Set(Gradient_t, iBind)
		else Set(DragBox_t, iBind)
		else Set(WindowBox_t, iBind)
	}
}

static inline void GetBinds(int iParent, CTFPlayer* pLocal, CTFWeaponBase* pWeapon,
	std::vector<Bind_t>& vBinds, SpectatorState_t& tSpectators, bool bManage = true, bool bParentActive = true)
{
	if (vBinds.empty())
		return;

	for (int i = 0; i < vBinds.size(); i++)
	{
		auto& tBind = vBinds[i];
		if (iParent != tBind.m_iParent)
			continue;
		if (!bParentActive || !tBind.m_bEnabled)
		{
			if (bManage)
			{
				if (tBind.m_iType != BindEnum::Key)
					tBind.m_bActive = false;
				GetBinds(i, pLocal, pWeapon, vBinds, tSpectators, bManage, false);
			}
			continue;
		}
		if (bManage)
		{
			const bool bWasActive = tBind.m_bActive;
			switch (tBind.m_iType)
			{
			case BindEnum::Key:
			{
				bool bKey = false;
				switch (tBind.m_iInfo)
				{
				case BindEnum::KeyEnum::Hold: bKey = U::KeyHandler.Down(tBind.m_iKey, false, &tBind.m_tKeyStorage); break;
				case BindEnum::KeyEnum::Toggle: bKey = U::KeyHandler.Pressed(tBind.m_iKey, false, &tBind.m_tKeyStorage); break;
				case BindEnum::KeyEnum::DoubleClick: bKey = U::KeyHandler.Double(tBind.m_iKey, false, &tBind.m_tKeyStorage); break;
				}
				const bool bAllowed = !s_bUI || s_bMenu && (!F::Menu.m_bWindowHovered || tBind.m_iKey != VK_LBUTTON && tBind.m_iKey != VK_RBUTTON); // allow in menu
				const bool bTriggered = tBind.m_iInfo == BindEnum::KeyEnum::Hold
					? (tBind.m_bNot ? tBind.m_tKeyStorage.m_bIsReleased : tBind.m_tKeyStorage.m_bIsPressed)
					: bKey;
				tBind.m_bTriggered = tBind.m_iKey && bTriggered && s_bActionInput && (bAllowed || s_bMainMenu && tBind.m_iKey != VK_LBUTTON && tBind.m_iKey != VK_RBUTTON);
				bKey &= bAllowed;

				switch (tBind.m_iInfo)
				{
				case BindEnum::KeyEnum::Hold:
					tBind.m_bActive = bKey;
					if (tBind.m_bNot)
						tBind.m_bActive = !tBind.m_bActive;
					break;
				case BindEnum::KeyEnum::Toggle:
				case BindEnum::KeyEnum::DoubleClick:
					if (bKey)
						tBind.m_bActive = !tBind.m_bActive;
				}
				break;
			}
			case BindEnum::Class:
			{
				const int iClass = pLocal ? pLocal->m_iClass() : TF_CLASS_UNDEFINED;
				switch (tBind.m_iInfo)
				{
				case BindEnum::ClassEnum::Scout: { tBind.m_bActive = iClass == TF_CLASS_SCOUT; break; }
				case BindEnum::ClassEnum::Soldier: { tBind.m_bActive = iClass == TF_CLASS_SOLDIER; break; }
				case BindEnum::ClassEnum::Pyro: { tBind.m_bActive = iClass == TF_CLASS_PYRO; break; }
				case BindEnum::ClassEnum::Demoman: { tBind.m_bActive = iClass == TF_CLASS_DEMOMAN; break; }
				case BindEnum::ClassEnum::Heavy: { tBind.m_bActive = iClass == TF_CLASS_HEAVY; break; }
				case BindEnum::ClassEnum::Engineer: { tBind.m_bActive = iClass == TF_CLASS_ENGINEER; break; }
				case BindEnum::ClassEnum::Medic: { tBind.m_bActive = iClass == TF_CLASS_MEDIC; break; }
				case BindEnum::ClassEnum::Sniper: { tBind.m_bActive = iClass == TF_CLASS_SNIPER; break; }
				case BindEnum::ClassEnum::Spy: { tBind.m_bActive = iClass == TF_CLASS_SPY; break; }
				}
				if (tBind.m_bNot)
					tBind.m_bActive = !tBind.m_bActive;
				break;
			}
			case BindEnum::WeaponType:
			{
				tBind.m_bActive = tBind.m_iInfo == BindEnum::WeaponTypeEnum::Throwable ? G::Throwing : tBind.m_iInfo + 1 == int(SDK::GetWeaponType(pWeapon));
				if (tBind.m_bNot)
					tBind.m_bActive = !tBind.m_bActive;
				break;
			}
			case BindEnum::ItemSlot:
			{
				tBind.m_bActive = tBind.m_iInfo == (pWeapon ? pWeapon->GetSlot() : -1);
				if (tBind.m_bNot)
					tBind.m_bActive = !tBind.m_bActive;
				break;
			}
			case BindEnum::Misc:
			{
				switch (tBind.m_iInfo)
				{
				case BindEnum::MiscEnum::Spectated:
				case BindEnum::MiscEnum::SpectatedFirst:
				case BindEnum::MiscEnum::SpectatedThird:
				{
					if (!tSpectators.m_bChecked)
					{
						tSpectators.m_bChecked = true;
						if (auto pResource = H::Entities.GetResource())
						{
							const int iLocal = I::EngineClient->GetLocalPlayer();
							const int iMaxClients = I::EngineClient->GetMaxClients();
							if (iLocal >= 1 && iLocal <= iMaxClients)
							{
								const int iTeam = pResource->m_iTeam(iLocal);
								for (int n = 1; n <= iMaxClients; n++)
								{
									auto pEntity = I::ClientEntityList->GetClientEntity(n);
									auto pPlayer = pEntity ? pEntity->As<CTFPlayer>() : nullptr;
									if (iLocal == n || pResource->IsFakePlayer(n)
										|| !pPlayer || !pPlayer->IsPlayer() || pPlayer->IsAlive() || pPlayer->IsDormant()
										|| iTeam != pResource->m_iTeam(n) || pPlayer->m_hObserverTarget().GetEntryIndex() != iLocal)
										continue;
									switch (pPlayer->m_iObserverMode())
									{
									case OBS_MODE_FIRSTPERSON: tSpectators.m_bFirst = true; break;
									case OBS_MODE_THIRDPERSON: tSpectators.m_bThird = true; break;
									}
								}
							}
						}
					}

					switch (tBind.m_iInfo)
					{
					case BindEnum::MiscEnum::Spectated: tBind.m_bActive = tSpectators.m_bFirst || tSpectators.m_bThird; break;
					case BindEnum::MiscEnum::SpectatedFirst: tBind.m_bActive = tSpectators.m_bFirst; break;
					case BindEnum::MiscEnum::SpectatedThird: tBind.m_bActive = tSpectators.m_bThird; break;
					}
					break;
				}
				case BindEnum::MiscEnum::Zoomed:
					tBind.m_bActive = pLocal ? pLocal->InCond(TF_COND_ZOOMED) : false;
					break;
				case BindEnum::MiscEnum::Aiming:
					tBind.m_bActive = pLocal ? pLocal->InCond(TF_COND_AIMING) : false;
					break;
				}
				if (tBind.m_bNot)
					tBind.m_bActive = !tBind.m_bActive;
				break;
			}
			}
			if (tBind.m_iType != BindEnum::Key)
				tBind.m_bTriggered = s_bActionInput && tBind.m_bActive && !bWasActive;
		}

		if (tBind.m_bActive)
		{
			GetBinds(i, pLocal, pWeapon, vBinds, tSpectators, bManage);
			LoopVars(i, tBind.m_vVars);
		}
	}
}

void CBinds::SetVars(CTFPlayer* pLocal, CTFWeaponBase* pWeapon, bool bManage)
{
	std::scoped_lock lock(m_mMutex);
	s_mVars.clear();
	s_bUI = I::EngineVGui->IsGameUIVisible() || I::MatSystemSurface->IsCursorVisible() && !I::EngineClient->IsPlayingDemo();
#ifndef TEXTMODE
	s_bMenu = F::Menu.m_bIsOpen && F::Menu.m_bInputReady && !ImGui::GetIO().WantTextInput && !F::Menu.m_bInKeybind;
#else
	s_bMenu = F::Menu.m_bIsOpen && !F::Menu.m_bInKeybind;
#endif
	s_bActionInput = (s_bMenu || !F::Menu.m_bIsOpen) && !I::EngineClient->Con_IsVisible() && SDK::IsGameWindowInFocus();
	s_bMainMenu = !F::Menu.m_bIsOpen && !I::EngineClient->IsInGame();
	SpectatorState_t tSpectators;
	GetBinds(DEFAULT_BIND, pLocal, pWeapon, m_vBinds, tSpectators, bManage);
	LoopVars(DEFAULT_BIND);

	m_bDisplay = F::Menu.m_bIsOpen || Vars::Menu::BindWindow.Value && !s_bUI;
}

void CBinds::Run()
{
	if (G::Unload)
		return;

	std::scoped_lock lock(m_mMutex);

	auto pLocal = H::Entities.GetLocal();
	auto pWeapon = H::Entities.GetWeapon();

	for (auto& tBind : m_vBinds)
	{	// don't delay inputs for binds
		tBind.m_bTriggered = false;
		if (tBind.m_iType != BindEnum::Key)
			continue;

		auto& tKey = tBind.m_tKeyStorage;

		bool bOldIsDown = tKey.m_bIsDown;
		bool bOldIsPressed = tKey.m_bIsPressed;
		bool bOldIsDouble = tKey.m_bIsDouble;
		bool bOldIsReleased = tKey.m_bIsReleased;

		U::KeyHandler.StoreKey(tBind.m_iKey, &tKey);

		tKey.m_bIsDown = tKey.m_bIsDown || bOldIsDown;
		tKey.m_bIsPressed = tKey.m_bIsPressed || bOldIsPressed;
		tKey.m_bIsDouble = tKey.m_bIsDouble || bOldIsDouble;
		tKey.m_bIsReleased = tKey.m_bIsReleased || bOldIsReleased;
	}

	SetVars(pLocal, pWeapon);
	F::Radio.RunBinds();

	for (auto& tBind : m_vBinds)
	{	// clear inputs for binds
		if (tBind.m_iType != BindEnum::Key)
			continue;

		auto& tKey = tBind.m_tKeyStorage;

		U::KeyHandler.StoreKey(tBind.m_iKey, &tKey);
	}
}



bool CBinds::GetBind(int iID, Bind_t* pBind)
{
	std::scoped_lock lock(m_mMutex);
	if (iID > DEFAULT_BIND && iID < m_vBinds.size())
	{
		*pBind = m_vBinds[iID];
		return true;
	}

	return false;
}

bool CBinds::WasTriggered(const ConfigVar<bool>& tVar) const
{
	const int iApplied = GetAppliedBind(&tVar);
	for (const auto& [iBind, bAction] : tVar.Map)
	{
		if (!bAction || iBind < 0 || iBind >= int(m_vBinds.size()) || !m_vBinds[iBind].m_bTriggered)
			continue;

		if (iApplied != DEFAULT_BIND && iApplied != iBind && !tVar.Value)
		{
			bool bOverriddenByChild = false;
			for (int iParent = iApplied; iParent >= 0 && iParent < int(m_vBinds.size()); iParent = m_vBinds[iParent].m_iParent)
			{
				if (iParent == iBind)
				{
					bOverriddenByChild = true;
					break;
				}
			}
			if (bOverriddenByChild)
				continue;
		}
		return true;
	}
	return false;
}

int CBinds::GetAppliedBind(const BaseVar* pVar) const
{
	const auto it = s_mVars.find(const_cast<BaseVar*>(pVar));
	return it != s_mVars.end() ? it->second : DEFAULT_BIND;
}

void CBinds::AddBind(int iBind, Bind_t& tBind)
{
	std::scoped_lock lock(m_mMutex);
	if (iBind == DEFAULT_BIND || iBind >= m_vBinds.size())
		m_vBinds.push_back(tBind);
	else
		m_vBinds[iBind] = tBind;
}

#define HasType(t, b) IsType(t) && pBase->As<t>()->contains(b)

template <class T>
static inline void RemoveMain(BaseVar*& pBase, int iBind)
{
	auto pVar = pBase->As<T>();

	std::unordered_map<int, T> mMap = {};
	for (auto it = pVar->Map.begin(); it != pVar->Map.end(); it++)
	{
		int iKey = it->first;
		auto tVal = it->second;
		if (iBind == iKey)
			continue;
		else if (iBind < iKey)
			iKey--;
		mMap[iKey] = tVal;
	}
	pVar->Map = mMap;
}
#define Remove(t, b) if (IsType(t)) RemoveMain<t>(pBase, b);

void CBinds::RemoveBind(int iBind, bool bForce)
{
	std::scoped_lock lock(m_mMutex);
	if (!bForce)
	{
		for (auto& pBase : G::Vars())
		{
			if (HasType(bool, iBind)
				|| HasType(int, iBind)
				|| HasType(float, iBind)
				|| HasType(IntRange_t, iBind)
				|| HasType(FloatRange_t, iBind)
				|| HasType(std::string, iBind)
				|| HasType(VA_LIST(std::vector<std::pair<std::string, ChamsMaterial_t>>), iBind)
				|| HasType(Color_t, iBind)
				|| HasType(Gradient_t, iBind)
				|| HasType(Vec3, iBind)
				|| HasType(DragBox_t, iBind)
				|| HasType(WindowBox_t, iBind))
				return;
		}
		for (auto& tBind : F::Binds.m_vBinds)
		{
			if (tBind.m_iParent == iBind)
				return;
		}
	}

	std::vector<int> vErases = {};
	std::function<void(int)> fSearchBinds = [&](int iIndex)
	{
		for (int iBind = 0; iBind < m_vBinds.size(); iBind++)
		{
			auto& tBind = m_vBinds[iBind];
			if (iIndex == tBind.m_iParent && iIndex != iBind)
				fSearchBinds(iBind);
		}
		vErases.push_back(iIndex);
	};
	auto fRemoveBind = [&](int iIndex)
	{
		if (iIndex < m_vBinds.size())
			m_vBinds.erase(std::next(m_vBinds.begin(), iIndex));
		for (auto& tBind : m_vBinds)
		{
			if (tBind.m_iParent != DEFAULT_BIND && tBind.m_iParent > iIndex)
				tBind.m_iParent--;
		}

		for (auto& pBase : G::Vars())
		{
			Remove(bool, iIndex)
			else Remove(int, iIndex)
			else Remove(float, iIndex)
			else Remove(IntRange_t, iIndex)
			else Remove(FloatRange_t, iIndex)
			else Remove(std::string, iIndex)
			else Remove(VA_LIST(std::vector<std::pair<std::string, ChamsMaterial_t>>), iIndex)
			else Remove(Color_t, iIndex)
			else Remove(Gradient_t, iIndex)
			else Remove(Vec3, iIndex)
			else Remove(DragBox_t, iIndex)
			else Remove(WindowBox_t, iIndex)
		}
	};
	fSearchBinds(iBind);
	std::sort(vErases.begin(), vErases.end(), [&](const int a, const int b) -> bool
	{
		return a > b;
	});
	for (auto iIndex : vErases)
		fRemoveBind(iIndex);
}

int CBinds::GetParent(int iBind)
{
	std::scoped_lock lock(m_mMutex);
	if (iBind > DEFAULT_BIND && iBind < m_vBinds.size())
		return m_vBinds[iBind].m_iParent;
	return DEFAULT_BIND;
}

bool CBinds::HasChildren(int iBind)
{
	std::scoped_lock lock(m_mMutex);
	auto it = std::ranges::find_if(m_vBinds, [&](const auto& tBind) { return iBind == tBind.m_iParent; });
	return it != m_vBinds.end();
}

bool CBinds::WillBeEnabled(int iBind)
{
	std::scoped_lock lock(m_mMutex);
	Bind_t tBind;
	while (GetBind(iBind, &tBind))
	{
		if (!tBind.m_bEnabled)
			return false;
		iBind = tBind.m_iParent;
	}
	return true;
}

template <class T>
static inline void SwapMain(BaseVar*& pBase, int iBind1, int iBind2)
{
	auto pVar = pBase->As<T>();

	bool bHas1 = pVar->contains(iBind1), bHas2 = pVar->contains(iBind2);
	if (bHas1 && bHas2)
	{
		auto& tVal1 = pVar->Map[iBind1];
		auto& tVal2 = pVar->Map[iBind2];
		auto tTemp = tVal1;
		tVal1 = tVal2;
		tVal2 = tTemp;
	}
	else if (bHas1)
	{
		pVar->Map[iBind2] = pVar->Map[iBind1];
		pVar->Map.erase(iBind1);
	}
	else if (bHas2)
	{
		pVar->Map[iBind1] = pVar->Map[iBind2];
		pVar->Map.erase(iBind2);
	}
}
#define Swap(t, i1, i2) if (IsType(t)) SwapMain<t>(pBase, i1, i2);

void CBinds::Move(int i1, int i2)
{
	std::scoped_lock lock(m_mMutex);
	if (i1 <= DEFAULT_BIND || i2 <= DEFAULT_BIND || i1 >= m_vBinds.size() || i2 >= m_vBinds.size() || i1 == i2)
		return;

	auto& tBind1 = m_vBinds[i1];
	auto& tBind2 = m_vBinds[i2];
	auto tTemp = tBind1;
	tBind1 = tBind2;
	tBind2 = tTemp;

	std::vector<Bind_t*> vBinds1, vBinds2;
	for (auto& tBind : m_vBinds)
	{
		if (tBind.m_iParent == i1)
			vBinds1.push_back(&tBind);
		else if (tBind.m_iParent == i2)
			vBinds2.push_back(&tBind);
	}
	for (auto pBind : vBinds1) pBind->m_iParent = i2;
	for (auto pBind : vBinds2) pBind->m_iParent = i1;

	for (auto& pBase : G::Vars())
	{
		Swap(bool, i1, i2)
		else Swap(int, i1, i2)
		else Swap(float, i1, i2)
		else Swap(IntRange_t, i1, i2)
		else Swap(FloatRange_t, i1, i2)
		else Swap(std::string, i1, i2)
		else Swap(VA_LIST(std::vector<std::pair<std::string, ChamsMaterial_t>>), i1, i2)
		else Swap(Color_t, i1, i2)
		else Swap(Gradient_t, i1, i2)
		else Swap(Vec3, i1, i2)
		else Swap(DragBox_t, i1, i2)
		else Swap(WindowBox_t, i1, i2)
	}
}
