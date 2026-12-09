#pragma once
#include "Widgets.h"
#include "../Easings/Easings.h"
#include <unordered_set>

struct NavPage_t
{
	const char* m_sLabel;
	const char* m_sIcon;
	std::vector<const char*> m_vSubs;
};

struct MenuShell_t
{
	const char* m_sTitle = "";
	const char* m_sEditingBind = nullptr;
	const char* m_sBuild = nullptr;
	const char* m_sVariant = nullptr;
	float m_flAnim = 1.f;
	bool m_bIsOpen = true;
	std::function<void(int, int)> m_fPage;
	std::function<void(const std::string&)> m_fSearch;
	std::function<void()> m_fStopEditingBind;
};

namespace Shell
{
	using namespace ImGui;

	inline void TransformDrawList(ImDrawList* pDrawList, ImVec2 vCenter, ImVec2 vScale, float flAlpha, ImVec2 vDisplay)
	{
		if (!pDrawList)
			return;

		if (pDrawList->_Splitter._Count > 1)
			pDrawList->ChannelsMerge();

		for (auto& vtx : pDrawList->VtxBuffer)
		{
			vtx.pos.x = vCenter.x + (vtx.pos.x - vCenter.x) * vScale.x;
			vtx.pos.y = vCenter.y + (vtx.pos.y - vCenter.y) * vScale.y;

			if (flAlpha < 0.999f)
			{
				const ImU32 a = (vtx.col >> IM_COL32_A_SHIFT) & 0xFF;
				const ImU32 new_a = static_cast<ImU32>(a * flAlpha);
				vtx.col = (vtx.col & ~IM_COL32_A_MASK) | (new_a << IM_COL32_A_SHIFT);
			}
		}

		for (auto& cmd : pDrawList->CmdBuffer)
		{
			float x1 = std::clamp(vCenter.x + (cmd.ClipRect.x - vCenter.x) * vScale.x, 0.f, vDisplay.x);
			float y1 = std::clamp(vCenter.y + (cmd.ClipRect.y - vCenter.y) * vScale.y, 0.f, vDisplay.y);
			float x2 = std::clamp(vCenter.x + (cmd.ClipRect.z - vCenter.x) * vScale.x, 0.f, vDisplay.x);
			float y2 = std::clamp(vCenter.y + (cmd.ClipRect.w - vCenter.y) * vScale.y, 0.f, vDisplay.y);
			cmd.ClipRect = ImVec4(std::min(x1, x2), std::min(y1, y2), std::max(x1, x2), std::max(y1, y2));
		}
	}

	inline int Page = 0;
	inline std::vector<int> Subs = {};
	inline std::string SearchText = "";

	inline bool NavRow(const NavPage_t& tPage, bool bActive, float flOpen, float flWidth, float flHeight)
	{
		ImDrawList* pDrawList = GetWindowDrawList();
		const ImVec2 vMin = GetCursorScreenPos();

		PushID(tPage.m_sLabel);
		const bool bClicked = InvisibleButton("##Page", { flWidth, flHeight });
		PopID();
		const bool bHovered = IsItemHovered();
		const ImGuiID uID = GetItemID();
		const float flHover = Anim(uID, 0, bHovered ? 1.f : 0.f), flActive = Anim(uID, 1, bActive ? 1.f : 0.f, 18.f);
		if (bHovered)
			SetMouseCursor(ImGuiMouseCursor_Hand);

		const float flPad = H::Draw.Scale(14), flIcon = F::Render.IconFont->LegacySize;
		const ImU32 uContent = FadeColor(ImLerp(MixColor(F::Render.Inactive, F::Render.Active, 0.5f * flHover), F::Render.Active.Value, flActive));
		pDrawList->AddText(F::Render.IconFont, flIcon, { vMin.x + flPad, floorf(vMin.y + (flHeight - flIcon) / 2) }, uContent, tPage.m_sIcon);
		const float flLabelX = vMin.x + flPad + flIcon + H::Draw.Scale(10), flChevronX = vMin.x + flWidth - flPad - flIcon;
		pDrawList->AddText({ flLabelX, floorf(vMin.y + (flHeight - GetFontSize()) / 2) }, uContent, TruncateText(tPage.m_sLabel, int(flChevronX - flLabelX - H::Draw.Scale(4))).c_str());
		pDrawList->AddText(F::Render.IconFont, flIcon, { flChevronX, floorf(vMin.y + (flHeight - flIcon) / 2) }, FadeColor(F::Render.Inactive, 0.6f + 0.4f * std::max(flHover, flActive)), flOpen > 0.5f ? ICON_MD_EXPAND_LESS : ICON_MD_EXPAND_MORE);

		return bClicked;
	}

	inline bool NavSub(const char* sLabel, bool bActive, float flIndent, float flWidth, float flHeight)
	{
		ImDrawList* pDrawList = GetWindowDrawList();
		const ImVec2 vMin = GetCursorScreenPos();

		PushID(sLabel);
		const bool bClicked = InvisibleButton("##Sub", { flWidth, flHeight });
		PopID();
		const bool bHovered = IsItemHovered();
		const ImGuiID uID = GetItemID();
		const float flHover = Anim(uID, 0, bHovered ? 1.f : 0.f), flActive = Anim(uID, 1, bActive ? 1.f : 0.f, 18.f);
		if (bHovered)
			SetMouseCursor(ImGuiMouseCursor_Hand);

		ImFont* pFont = F::Render.FontSmall;
		const ImVec4 tText = ImLerp(MixColor(F::Render.Inactive, F::Render.Active, 0.6f * flHover), F::Render.Accent.Value, flActive);
		pDrawList->AddText(pFont, pFont->LegacySize, { vMin.x + flIndent, floorf(vMin.y + (flHeight - pFont->LegacySize) / 2) }, FadeColor(tText), TruncateText(sLabel, int(flWidth - flIndent - H::Draw.Scale(12)), pFont).c_str());

		return bClicked;
	}

	inline bool SearchField(std::string& sSearch, float flWidth, float flHeight, bool bFocus)
	{
		ImDrawList* pDrawList = GetWindowDrawList();
		const ImVec2 vPos = GetCursorPos();
		const ImVec2 vMin = GetDrawPos() + vPos, vMax = vMin + ImVec2(flWidth, flHeight);
		const float flIconPad = H::Draw.Scale(30);

		const ImGuiID uID = GetID("##Search");
		const bool bHovered = IsWindowHovered() && IsMouseWithin(vMin.x, vMin.y, flWidth, flHeight);
		const float flHover = Anim(uID, 0, bHovered || GetActiveID() == uID ? 1.f : 0.f);
		pDrawList->AddRectFilled(vMin, vMax, F::Render.Background0p5, H::Draw.Scale(4));
		pDrawList->AddRect(vMin, vMax, FadeColor(FieldBorder(flHover)), H::Draw.Scale(4), ImDrawFlags_None, H::Draw.Scale());
		const float flIcon = F::Render.IconFont->LegacySize;
		pDrawList->AddText(F::Render.IconFont, flIcon, { vMin.x + H::Draw.Scale(8), floorf(vMin.y + (flHeight - flIcon) / 2) }, FadeColor(F::Render.FieldText, 0.6f), ICON_MD_SEARCH);

		bool bClear = false;
		if (!sSearch.empty())
		{
			SetCursorPos(vPos + ImVec2(flWidth - flHeight, 0));
			bClear = IconButton(ICON_MD_CLOSE, flHeight, F::Render.FieldText.Value);
		}

		SetCursorPos(vPos + ImVec2(flIconPad, 0));
		PushStyleVar(ImGuiStyleVar_FramePadding, { 0, floorf((flHeight - GetTextLineHeight()) / 2) });
		PushStyleColor(ImGuiCol_FrameBg, ImVec4());
		PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4());
		PushStyleColor(ImGuiCol_FrameBgActive, ImVec4());
		PushStyleColor(ImGuiCol_Text, F::Render.FieldText.Value);
		PushItemWidth(flWidth - flIconPad - (sSearch.empty() ? H::Draw.Scale(8) : flHeight));
		if (bFocus)
			SetKeyboardFocusHere();
		bool bChanged = InputText("##Search", &sSearch, ImGuiInputTextFlags_NoKeyboardNavigate);
		const bool bActive = IsItemActive();
		PopItemWidth();
		PopStyleColor(4);
		PopStyleVar();
		if (IsItemHovered())
			SetMouseCursor(ImGuiMouseCursor_TextInput);

		if (bClear || bActive && U::KeyHandler.Pressed(VK_ESCAPE))
		{
			sSearch.clear();
			bChanged = true;
			if (bActive)
				ClearActiveID();
		}

		if (sSearch.empty() && !bActive)
			pDrawList->AddText({ vMin.x + flIconPad, floorf(vMin.y + (flHeight - GetTextLineHeight()) / 2) }, FadeColor(F::Render.FieldText, 0.55f), "Search features");

		SetCursorPos(vPos);
		return bChanged;
	}

	inline void Draw(const std::vector<NavPage_t>& vPages, const MenuShell_t& tShell)
	{
		auto ClampMenuPosition = [](const ImVec2& vPosition, const ImVec2& vSize, const ImVec2& vDisplaySize)
		{
			return ImVec2(
				std::clamp(vPosition.x, 0.f, std::max(0.f, vDisplaySize.x - vSize.x)),
				std::clamp(vPosition.y, 0.f, std::max(0.f, vDisplaySize.y - vSize.y))
			);
		};

		static bool bSetPosition = false;
		static bool bDraggingMenu = false;
		static bool bReposition = false;
		static ImVec2 vMenuTargetPos = {};
		static ImVec2 vMenuDragOffset = {};
		const ImVec2 vDisplay = GetIO().DisplaySize;
		const ImVec2 vMinMenuSize = { std::min(H::Draw.Scale(780), vDisplay.x - H::Draw.Scale(16)), std::min(H::Draw.Scale(460), vDisplay.y - H::Draw.Scale(16)) };
		const ImVec2 vDefaultMenuSize = { std::min(H::Draw.Scale(1020), vDisplay.x - H::Draw.Scale(24)), std::min(H::Draw.Scale(640), vDisplay.y - H::Draw.Scale(24)) };
		static ImVec2 vMenuSize = vDefaultMenuSize;
		if (!bSetPosition)
		{
			vMenuTargetPos = ClampMenuPosition((vDisplay - vDefaultMenuSize) / 2, vDefaultMenuSize, vDisplay);
			SetNextWindowPos(vMenuTargetPos, ImGuiCond_Always);
			bSetPosition = true;
		}
		if (bDraggingMenu)
		{
			vMenuTargetPos = ClampMenuPosition(GetMousePos() - vMenuDragOffset, vMenuSize, vDisplay);
			SetNextWindowPos(vMenuTargetPos, ImGuiCond_Always);
		}
		else if (bReposition)
		{
			SetNextWindowPos(vMenuTargetPos, ImGuiCond_Always);
			bReposition = false;
		}
		SetNextWindowSize(vDefaultMenuSize, ImGuiCond_FirstUseEver);
		SetNextWindowSizeConstraints(vMinMenuSize, { std::max(vMinMenuSize.x, vDisplay.x), std::max(vMinMenuSize.y, vDisplay.y) });
		static float flLastScale = H::Draw.Scale(1.f, Scale_None);
		if (const float flScale = H::Draw.Scale(1.f, Scale_None); flScale != flLastScale)
		{
			const ImVec2 vCenter = vMenuTargetPos + vMenuSize / 2;
			vMenuSize = ImFloor(ImClamp(vMenuSize * (flScale / flLastScale), vMinMenuSize, ImMax(vMinMenuSize, vDisplay)));
			vMenuTargetPos = ClampMenuPosition(ImFloor(vCenter - vMenuSize / 2), vMenuSize, vDisplay);
			SetNextWindowSize(vMenuSize, ImGuiCond_Always);
			SetNextWindowPos(vMenuTargetPos, ImGuiCond_Always);
			mLastHeights.clear();
			flLastScale = flScale;
		}

		ImGuiWindowFlags iWindowFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove;
		if (tShell.m_flAnim < 1.0f)
			iWindowFlags |= ImGuiWindowFlags_NoInputs;

		if (!Begin("Main", nullptr, iWindowFlags))
			return End();

		const ImVec2 vWindowSize = GetWindowSize();
		vMenuSize = vWindowSize;
		const ImVec2 vDrawPos = GetDrawPos();
		const ImVec2 vMousePos = GetMousePos();
		ImDrawList* pDrawList = GetWindowDrawList();

		if (const ImVec2 vClamped = ClampMenuPosition(vDrawPos, vWindowSize, vDisplay); vClamped != vDrawPos && !bDraggingMenu)
		{
			vMenuTargetPos = vClamped;
			bReposition = true;
		}

		int& iPage = Page;
		auto& vSubs = Subs;
		auto& sSearch = SearchText;
		vSubs.resize(vPages.size());
		iPage = std::clamp(iPage, 0, int(vPages.size() - 1));
		auto& tPage = vPages[iPage];
		int& iSub = vSubs[iPage];
		iSub = std::clamp(iSub, 0, int(tPage.m_vSubs.size() - 1));
		const bool bSearch = !sSearch.empty();

		const float flRounding = H::Draw.Scale(5);
		const float flGap = H::Draw.Scale(8);
		const float flHeaderHeight = H::Draw.Scale(44);
		const float flFooterHeight = H::Draw.Scale(tShell.m_sEditingBind ? 60 : 36);
		const float flSideWidth = std::clamp(floorf(vWindowSize.x * 0.18f), H::Draw.Scale(160), H::Draw.Scale(196));
		const float flPanelX = flSideWidth + flGap, flPanelWidth = vWindowSize.x - flPanelX;
		const ImVec2 vSideMax = vDrawPos + ImVec2(flSideWidth, vWindowSize.y);
		const ImVec2 vPanelMin = vDrawPos + ImVec2(flPanelX, 0.f), vPanelMax = vDrawPos + vWindowSize;

		auto fSelect = [&](int iNewPage, int iNewSub)
		{
			if (iPage != iNewPage || vSubs[iNewPage] != iNewSub || !sSearch.empty())
				mLastHeights.clear();
			iPage = iNewPage;
			vSubs[iNewPage] = iNewSub;
			sSearch.clear();
		};

		pDrawList->AddRectFilled(vDrawPos, vSideMax, F::Render.Background1, flRounding);
		pDrawList->AddRectFilled(vPanelMin, vPanelMax, F::Render.Background1, flRounding);
		pDrawList->AddRectFilled(vDrawPos + ImVec2(0.f, flHeaderHeight), vSideMax, F::Render.Background0p5, flRounding, ImDrawFlags_RoundCornersBottom);
		pDrawList->AddRectFilled(vPanelMin + ImVec2(0.f, flHeaderHeight), vPanelMax, F::Render.Background0p5, flRounding, ImDrawFlags_RoundCornersBottom);

		{
			ImFont* pFont = F::Render.FontLarge;
			const std::string sTitle = TruncateText(tShell.m_sTitle, int(flSideWidth - H::Draw.Scale(24)), pFont);
			const float flTitleWidth = pFont->CalcTextSizeA(pFont->LegacySize, FLT_MAX, 0.f, sTitle.c_str()).x;
			pDrawList->AddText(pFont, pFont->LegacySize, vDrawPos + ImVec2(floorf((flSideWidth - flTitleWidth) / 2), floorf((flHeaderHeight - pFont->LegacySize) / 2)), FadeColor(F::Render.Active), sTitle.c_str());
		}

		{
			const float flNavTop = flHeaderHeight + H::Draw.Scale(6), flNavBottom = vWindowSize.y - flFooterHeight - H::Draw.Scale(6);
			const float flSubHeight = H::Draw.Scale(26), flSubPad = H::Draw.Scale(6);
			const float flIndent = H::Draw.Scale(24) + F::Render.IconFont->LegacySize;
			const float flOpenFull = bSearch ? 0.f : tPage.m_vSubs.size() * flSubHeight + flSubPad;
			const float flRow = std::clamp(floorf((flNavBottom - flNavTop - flOpenFull) / vPages.size()), H::Draw.Scale(28), H::Draw.Scale(38));

			PushClipRect(vDrawPos + ImVec2(0.f, flNavTop), vDrawPos + ImVec2(flSideWidth, flNavBottom), true);
			float flY = flNavTop;
			for (int i = 0; i < vPages.size(); i++)
			{
				auto& tNavPage = vPages[i];
				const bool bOpen = i == iPage && !bSearch;
				const float flOpen = Anim(GetID(tNavPage.m_sLabel), 0, bOpen ? 1.f : 0.f, 16.f);
				if (i)
					pDrawList->AddRectFilled(vDrawPos + ImVec2(H::Draw.Scale(12), flY), vDrawPos + ImVec2(flSideWidth - H::Draw.Scale(12), flY + H::Draw.Scale()), FadeColor(F::Render.Background2, 0.5f));

				SetCursorPos({ 0.f, flY });
				if (NavRow(tNavPage, bOpen, flOpen, flSideWidth, flRow))
					fSelect(i, vSubs[i]);
				flY += flRow;

				if (flOpen > 0.001f)
				{
					const float flShown = floorf((tNavPage.m_vSubs.size() * flSubHeight + flSubPad) * flOpen);
					PushClipRect(vDrawPos + ImVec2(0.f, flY), vDrawPos + ImVec2(flSideWidth, flY + flShown), true);
					PushID(i);
					for (int j = 0; j < tNavPage.m_vSubs.size(); j++)
					{
						SetCursorPos({ 0.f, flY - H::Draw.Scale(4) + j * flSubHeight });
						if (NavSub(tNavPage.m_vSubs[j], bOpen && j == iSub, flIndent, flSideWidth, flSubHeight))
							fSelect(i, j);
					}
					PopID();
					PopClipRect();
					flY += flShown;
				}
			}
			PopClipRect();
		}

		{
			ImFont* pSmall = F::Render.FontSmall;
			const float flPad = H::Draw.Scale(12);
			if (tShell.m_sEditingBind)
			{
				const float flMargin = H::Draw.Scale(8), flClose = H::Draw.Scale(24);
				const ImVec2 vCardMin = { vDrawPos.x + flMargin, vSideMax.y - flFooterHeight + flMargin }, vCardMax = vSideMax - ImVec2(flMargin, flMargin);
				const float flTextX = vCardMin.x + H::Draw.Scale(10), flTextTop = floorf(vCardMin.y + (vCardMax.y - vCardMin.y - pSmall->LegacySize - GetFontSize() - H::Draw.Scale(3)) / 2);
				pDrawList->AddRectFilled(vCardMin, vCardMax, F::Render.AccentDim, H::Draw.Scale(4));
				pDrawList->AddText(pSmall, pSmall->LegacySize, { flTextX, flTextTop }, F::Render.Accent, "Editing bind");
				pDrawList->AddText({ flTextX, flTextTop + pSmall->LegacySize + H::Draw.Scale(3) }, F::Render.Active, TruncateText(tShell.m_sEditingBind, int(vCardMax.x - flTextX - flClose - H::Draw.Scale(8))).c_str());
				SetCursorScreenPos({ vCardMax.x - flClose - H::Draw.Scale(6), floorf((vCardMin.y + vCardMax.y - flClose) / 2) });
				if (IconButton(ICON_MD_CLOSE, flClose) && tShell.m_fStopEditingBind)
					tShell.m_fStopEditingBind();
			}
			else
			{
				const float flTiny = H::Draw.Scale(10);
				const int iTextWidth = int((flSideWidth - flPad * 2) * pSmall->LegacySize / flTiny);
				float flTextY = vSideMax.y - H::Draw.Scale(10) - flTiny;
				for (const char* sText : { tShell.m_sBuild, tShell.m_sVariant })
				{
					if (!sText)
						continue;
					pDrawList->AddText(pSmall, flTiny, { vDrawPos.x + flPad, flTextY }, FadeColor(F::Render.Inactive), TruncateText(sText, iTextWidth, pSmall).c_str());
					flTextY -= flTiny + H::Draw.Scale(2);
				}
			}
		}

		{
			const float flSearchWidth = std::clamp(floorf(flPanelWidth * 0.26f), H::Draw.Scale(150), H::Draw.Scale(220)), flSearchHeight = H::Draw.Scale(26);
			const float flIcon = F::Render.IconFont->LegacySize;
			const float flTextY = floorf(vDrawPos.y + (flHeaderHeight - GetFontSize()) / 2), flIconY = floorf(vDrawPos.y + (flHeaderHeight - flIcon) / 2);
			const float flRight = vPanelMax.x - flSearchWidth - H::Draw.Scale(24);
			float flX = vPanelMin.x + H::Draw.Scale(14);
			if (bSearch)
			{
				const std::string sResults = std::format("Results for \"{}\"", sSearch);
				pDrawList->AddText({ flX, flTextY }, F::Render.Active, TruncateText(sResults, int(flRight - flX)).c_str());
			}
			else
			{
				pDrawList->AddText({ flX, flTextY }, F::Render.Inactive, tPage.m_sLabel);
				flX += CalcTextSize(tPage.m_sLabel).x + H::Draw.Scale(4);
				pDrawList->AddText(F::Render.IconFont, flIcon, { flX, flIconY }, FadeColor(F::Render.Inactive, 0.7f), ICON_MD_CHEVRON_RIGHT);
				flX += flIcon + H::Draw.Scale(4);
				pDrawList->AddText({ flX, flTextY }, F::Render.Accent, TruncateText(tPage.m_vSubs[iSub], int(flRight - flX)).c_str());
			}

			SetCursorPos({ flPanelX + flPanelWidth - flSearchWidth - H::Draw.Scale(10), floorf((flHeaderHeight - flSearchHeight) / 2) });
			const bool bFocusSearch = U::KeyHandler.Down(VK_CONTROL) && U::KeyHandler.Pressed('F');
			if (SearchField(sSearch, flSearchWidth, flSearchHeight, bFocusSearch))
				mLastHeights.clear();
		}

		if (!IsMouseDown(ImGuiMouseButton_Left) || !tShell.m_bIsOpen)
			bDraggingMenu = false;
		bool bCanDragMenu = tShell.m_flAnim >= 1.0f && IsMouseWithin(vDrawPos.x, vDrawPos.y, vWindowSize.x, vWindowSize.y) && !IsAnyItemHovered() && !IsAnyItemActive() && !IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
		if (bCanDragMenu && IsMouseClicked(ImGuiMouseButton_Left))
		{
			bDraggingMenu = true;
			vMenuTargetPos = vDrawPos;
			vMenuDragOffset = vMousePos - vDrawPos;
		}
		static bool bClickedEmpty = false;
		const bool bInContent = IsMouseWithin(vPanelMin.x, vPanelMin.y + flHeaderHeight, flPanelWidth, vWindowSize.y - flHeaderHeight);
		if (bSearch && IsMouseClicked(ImGuiMouseButton_Left))
			bClickedEmpty = bInContent && !IsAnyItemHovered() && !IsAnyItemActive();
		if (bSearch && bClickedEmpty && IsMouseReleased(ImGuiMouseButton_Left) && bInContent && !IsAnyItemHovered() && !IsAnyItemActive())
			sSearch.clear();
		if (!IsMouseDown(ImGuiMouseButton_Left))
			bClickedEmpty = false;

		const float flInset = H::Draw.Scale(8);
		PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
		PushStyleVar(ImGuiStyleVar_WindowPadding, { H::Draw.Scale(6), H::Draw.Scale(4) });
		PushStyleVar(ImGuiStyleVar_ItemSpacing, { H::Draw.Scale(12), H::Draw.Scale(12) });
		SetCursorPos({ flPanelX + flInset, flHeaderHeight + flInset });
		if (BeginChild("Page", { flPanelWidth - flInset * 2, vWindowSize.y - flHeaderHeight - flInset * 2 }, ImGuiChildFlags_AlwaysUseWindowPadding))
		{
			if (!bSearch)
			{
				if (tShell.m_fPage)
					tShell.m_fPage(iPage, iSub);
			}
			else if (tShell.m_fSearch)
				tShell.m_fSearch(sSearch);
		} EndChild();
		PopStyleVar(3);

		End();

		if (tShell.m_flAnim < 1.0f)
		{
			const float flT = std::clamp(tShell.m_flAnim, 0.0f, 1.0f);
			float flScaleX = 0.f, flScaleY = 0.f;
			if (tShell.m_bIsOpen)
			{
				const float flEaseY = Ease::OutCubic(flT);
				const float flEaseX = Ease::OutCubic(powf(flT, 1.35f));
				const float flPop = 0.04f * sinf(flT * 3.14159265f);
				flScaleY = flEaseY * (1.0f + flPop);
				flScaleX = flEaseX * (1.0f + flPop);
			}
			else
			{
				const float flEaseY = Ease::InCubic(flT);
				const float flEaseX = Ease::InCubic(powf(flT, 1.35f));
				flScaleY = flEaseY;
				flScaleX = flEaseX;
			}
			flScaleX = std::max(0.0001f, flScaleX);
			flScaleY = std::max(0.0001f, flScaleY);
			const float flAlpha = std::clamp(flT * (tShell.m_bIsOpen ? 1.5f : 1.2f), 0.0f, 1.0f);

			const ImVec2 vCenter = vDrawPos + vWindowSize * 0.5f;
			if (ImGuiWindow* pMainWindow = FindWindowByName("Main"))
			{
				std::unordered_set<ImDrawList*> visited;
				auto TransformTree = [&](auto& self, ImGuiWindow* pWindow) -> void
				{
					if (!pWindow || !pWindow->Active)
						return;

					if (pWindow->DrawList && visited.insert(pWindow->DrawList).second)
						TransformDrawList(pWindow->DrawList, vCenter, { flScaleX, flScaleY }, flAlpha, vDisplay);

					for (ImGuiWindow* pChild : pWindow->DC.ChildWindows)
						self(self, pChild);
				};

				TransformTree(TransformTree, pMainWindow);

				ImGuiContext& g = *GImGui;
				for (ImGuiWindow* pWin : g.Windows)
				{
					if (!pWin->Active || pWin == pMainWindow)
						continue;
					if (pWin->RootWindowPopupTree == pMainWindow)
						TransformTree(TransformTree, pWin);
				}
			}
		}
	}
}
