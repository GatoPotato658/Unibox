#include "../SDK/SDK.h"

#include "../Features/Players/PlayerUtils.h"

#include <cctype>

MAKE_HOOK(CBaseHudChatLine_InsertAndColorizeText, S::CBaseHudChatLine_InsertAndColorizeText(), void,
	void* rcx, wchar_t* buf, int clientIndex)
{
	DEBUG_RETURN(CBaseHudChatLine_InsertAndColorizeText, rcx, buf, clientIndex);

#ifndef TEXTMODE
	auto pResource = H::Entities.GetResource();
	if (!pResource || !pResource->IsValid(clientIndex))
		return CALL_ORIGINAL(rcx, buf, clientIndex);

	std::string sMessage = SDK::ConvertWideToUTF8(buf);
	const char* sName = pResource->GetName(clientIndex);
	if (!sName || !*sName)
		return CALL_ORIGINAL(rcx, buf, clientIndex);
	auto iFind = sMessage.find(sName);

	int iType = NameTypeEnum::Player;
	if (const char* sReplace = F::PlayerUtils.GetPlayerName(clientIndex, nullptr, &iType))
	{
		if (iFind != std::string::npos)
			sMessage = sMessage.replace(std::max(int(iFind) - 1, 0), strlen(sName) + 1, std::format("\x3{}\x1", sReplace));
		sName = sReplace;
	}

	if (Vars::Visuals::UI::ChatTags.Value && !(iType & NameTypeEnum::Privacy) && !SDK::CleanScreenshot())
	{
		std::string sTag, cColor;
		if (Vars::Visuals::UI::ChatTags.Value & Vars::Visuals::UI::ChatTagsEnum::Local && clientIndex == I::EngineClient->GetLocalPlayer())
			sTag = "You", cColor = Vars::Colors::Local.Value.ToHexA();
		else if (Vars::Visuals::UI::ChatTags.Value & Vars::Visuals::UI::ChatTagsEnum::Friends && H::Entities.IsFriend(clientIndex))
			sTag = "Friend", cColor = F::PlayerUtils.m_vTags[F::PlayerUtils.TagToIndex(FRIEND_TAG)].m_tColor.ToHexA();
		else if (Vars::Visuals::UI::ChatTags.Value & Vars::Visuals::UI::ChatTagsEnum::Party && H::Entities.InParty(clientIndex))
			sTag = "Party", cColor = F::PlayerUtils.m_vTags[F::PlayerUtils.TagToIndex(PARTY_TAG)].m_tColor.ToHexA();
		else if (Vars::Visuals::UI::ChatTags.Value & Vars::Visuals::UI::ChatTagsEnum::Assigned)
		{
			if (auto pTag = F::PlayerUtils.GetSignificantTag(clientIndex, 0))
				sTag = pTag->m_sName, cColor = pTag->m_tColor.ToHexA();
		}

		if (!sTag.empty())
		{
			if (iFind != std::string::npos && iType == NameTypeEnum::None)
				sMessage = sMessage.replace(std::max(int(iFind) - 1, 0), strlen(sName) + 1, std::format("\x3{}\x1", sName));
			sMessage.insert(0, std::format("{}[{}] ", cColor, sTag));
	}
	}

	if (Vars::Visuals::UI::StreamerMode.Value)
	{
		const int iMaxClients = std::min(I::EngineClient->GetMaxClients(), MAX_PLAYERS);
		std::vector<std::pair<std::string, std::string>> vReplace;
		vReplace.reserve(iMaxClients);
		for (int n = 1; n <= iMaxClients; n++)
		{
			player_info_t tInfo = {};
			if (!I::EngineClient->GetPlayerInfo(n, &tInfo) || tInfo.ishltv || tInfo.isreplay
				|| !pResource->m_bValid(n) || !pResource->m_bConnected(n))
				continue;

			int iType;
			const char* sReplace = F::PlayerUtils.GetPlayerName(n, nullptr, &iType);
			if (!sReplace || !(iType & NameTypeEnum::Privacy))
				continue;

			const char* sFind = pResource->GetName(n);
			if (sFind && *sFind)
				vReplace.emplace_back(sFind, sReplace);
		}

		auto ToLower = [](std::string& sText)
		{
			std::transform(sText.begin(), sText.end(), sText.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		};
		std::string sMessageLower = sMessage;
		ToLower(sMessageLower);
		for (const auto& [sFind, sReplace] : vReplace)
		{
			if (sFind.empty())
				continue;

			std::string sFindLower = sFind;
			std::string sReplaceLower = sReplace;
			ToLower(sFindLower);
			ToLower(sReplaceLower);
			if (sFindLower == sReplaceLower)
				continue;

			size_t iPos = 0;
			while ((iPos = sMessageLower.find(sFindLower, iPos)) != std::string::npos)
			{
				sMessage.replace(iPos, sFindLower.length(), sReplace);
				sMessageLower.replace(iPos, sFindLower.length(), sReplaceLower);
				iPos += sReplace.length();
		}
	}
	}

	CALL_ORIGINAL(rcx, const_cast<wchar_t*>(SDK::ConvertUtf8ToWide(sMessage).c_str()), clientIndex);
#endif
}
