#include "Notifications.h"

#include "../Easings/Easings.h"
#include "../Menu/Components.h"
#include <ImGui/imgui_internal.h>
#include <algorithm>

#define EASE_IN Ease::OutCubic
#define EASE_OUT Ease::OutCubic
#define EASE_Y Ease::InOutCubic

static void PruneExpired(std::deque<Notification_t>& vNotifications, double dTime)
{
	std::erase_if(vNotifications, [dTime](const Notification_t& tNotification)
	{
		return tNotification.m_flCreateTime + tNotification.m_flLifeTime + tNotification.m_flPanTime * 3 < dTime;
	});
}

void CNotifications::Add(const std::string& sText, const char* sIcon, Color_t tColor, float flLifeTime, float flPanTime)
{
	const double dTime = SDK::PlatFloatTime();
	PruneExpired(m_vNotifications, dTime);
	m_vNotifications.emplace_back(sText, sIcon, dTime, flLifeTime, flPanTime, tColor);
	const size_t uMaxNotifications = size_t(std::clamp(Vars::Logging::MaxNotifications.Value, 1, 10));
	if (m_vNotifications.size() > uMaxNotifications)
	{
		for (size_t i = 0; i < m_vNotifications.size() - uMaxNotifications; i++)
		{
			auto& tNotification = m_vNotifications[i];
			if (!tNotification.m_flLifeTime)
				continue;

			tNotification.m_flCreateTime = dTime - tNotification.m_flPanTime;
			tNotification.m_flLifeTime = 0.f;
		}
	}
	while (m_vNotifications.size() > uMaxNotifications * 2)
		m_vNotifications.pop_front();
}

void CNotifications::Add(const std::string& sText, Color_t tColor, float flLifeTime, float flPanTime)
{
	Add(sText, nullptr, tColor, flLifeTime, flPanTime);
}

static inline bool ShouldReverseX()
{
	switch (Vars::Logging::NotificationPosition.Value)
	{
	case Vars::Logging::NotificationPositionEnum::TopLeft:
	case Vars::Logging::NotificationPositionEnum::BottomLeft:
		return false;
	case Vars::Logging::NotificationPositionEnum::TopRight:
	case Vars::Logging::NotificationPositionEnum::BottomRight:
		return true;
	}
	return false;
}
static inline bool ShouldReverseY()
{
	switch (Vars::Logging::NotificationPosition.Value)
	{
	case Vars::Logging::NotificationPositionEnum::TopLeft:
	case Vars::Logging::NotificationPositionEnum::TopRight:
		return false;
	case Vars::Logging::NotificationPositionEnum::BottomLeft:
	case Vars::Logging::NotificationPositionEnum::BottomRight:
		return true;
	}
	return false;
}
static inline int X()
{
	return ShouldReverseX() ? -1 : 1;
}
static inline int Y()
{
	return ShouldReverseY() ? -1 : 1;
}

void CNotifications::Draw()
{
	using namespace ImGui;

	const double dTime = SDK::PlatFloatTime();
	PruneExpired(m_vNotifications, dTime);
	if (m_vNotifications.empty())
		return;

	ImDrawList* pDrawList = GetForegroundDrawList();

	float h = H::Draw.Scale(30);
	float y = ShouldReverseY() ? GetIO().DisplaySize.y - H::Draw.Scale(8) - h : H::Draw.Scale(8);
	for (auto& tNotification : m_vNotifications)
	{
		bool bIcon = tNotification.m_sIcon;

		float w = CalcTextSize(tNotification.m_sText.c_str()).x + H::Draw.Scale(bIcon ? 50 : 26);
		float x = ShouldReverseX() ? GetIO().DisplaySize.x - H::Draw.Scale(8) - w : H::Draw.Scale(8);

		float flEaseX = 1.f, flEaseY = 1.f;
		const double dCreate = tNotification.m_flCreateTime;
		float flPan = tNotification.m_flPanTime;
		float flLife = tNotification.m_flLifeTime + flPan * 2;
		if (flPan)
		{
			if (float flDelta = float(dTime - dCreate); flDelta < flPan)
				flEaseX = EASE_IN(Math::RemapVal(flDelta, 0.f, flPan, 0.f, 1.f));
			else if (float flDelta = float(dCreate + flLife - dTime); flDelta < flPan)
				flEaseX = EASE_OUT(Math::RemapVal(flDelta, 0.f, flPan, 0.f, 1.f));
			if (float flDelta = float(dCreate + flLife + flPan - dTime); flDelta < flPan)
				flEaseY = EASE_Y(Math::RemapVal(flDelta, 0.f, flPan, 0.f, 1.f));
		}
		flLife = Math::RemapVal(float(dCreate + flLife - flPan - dTime), 0.f, flLife, 0.f, 1.f);

		x -= (w + H::Draw.Scale(8)) * (1.f - flEaseX) * X();

		const ImU32 uBackground = FadeColor(F::Render.Background1, 0.92f);
		const ImU32 uActive = F::Render.Active;
		const ImU32 uShadow = IM_COL32(0, 0, 0, 200);
		const ImU32 uAccentOpaque = ColorByteToInt(tNotification.m_tColor.Alpha(255));
		const ImU32 uAccentTransparent = ColorByteToInt(tNotification.m_tColor.Alpha(40));

		const ImVec2 vDrawPos = { floorf(x), floorf(y) };
		const ImVec2 vSize = { w, h };
		const float flBar = H::Draw.Scale(2), flShadow = H::Draw.Scale();

		pDrawList->AddRectFilled(vDrawPos, vDrawPos + vSize, uBackground);
		pDrawList->AddRectFilled(vDrawPos + ImVec2(0, h - flBar), vDrawPos + ImVec2(w, h), uAccentTransparent);
		pDrawList->AddRectFilled(vDrawPos + ImVec2(0, h - flBar), vDrawPos + ImVec2(floorf(w * flLife), h), uAccentOpaque);

		const float flTextY = floorf(vDrawPos.y + (h - flBar - GetFontSize()) / 2);
		float flTextX = vDrawPos.x + H::Draw.Scale(12);
		if (bIcon)
		{
			const float flIcon = F::Render.IconFont->LegacySize;
			pDrawList->AddText(F::Render.IconFont, flIcon, { flTextX, floorf(vDrawPos.y + (h - flBar - flIcon) / 2) }, uAccentOpaque, tNotification.m_sIcon);
			flTextX += flIcon + H::Draw.Scale(8);
		}
		pDrawList->AddText({ flTextX + flShadow, flTextY + flShadow }, uShadow, tNotification.m_sText.c_str());
		pDrawList->AddText({ flTextX, flTextY }, uActive, tNotification.m_sText.c_str());

		y += (h + H::Draw.Scale(4, Scale_Round)) * (flEaseY) * Y();
	}
}
