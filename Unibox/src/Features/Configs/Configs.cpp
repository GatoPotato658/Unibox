#include "Configs.h"

#include "Presets.h"

#include "../Binds/Binds.h"
#include "../Players/PlayerUtils.h"
#include "../Visuals/Groups/Groups.h"
#include "../Visuals/Materials/Materials.h"
#include "../Visuals/SkinChanger/SkinChanger.h"
#include "../../Utils/Files/FileName.h"

#include <format>
#include <functional>
#include <fstream>

static std::filesystem::path GetConfigFilePath(const std::string& sDirectory, const std::string& sConfigName, const std::string& sExtension)
{
	if (!FileName::IsSafe(sConfigName))
		return {};

	std::filesystem::path tDirectory = std::filesystem::path(sDirectory).lexically_normal();
	if (!tDirectory.empty() && tDirectory.filename().empty() && tDirectory != tDirectory.root_path())
		tDirectory = tDirectory.parent_path();

	const std::filesystem::path tPath = (tDirectory / (sConfigName + sExtension)).lexically_normal();
	return tPath.parent_path() == tDirectory ? tPath : std::filesystem::path{};
}

using ConfigMapRestore = std::vector<std::function<void()>>;

static void CommitJson(const std::filesystem::path& tPath, std::filesystem::path& tTemp)
{
	if (!MoveFileExW(tTemp.c_str(), tPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
	{
		const std::error_code tError(int(GetLastError()), std::system_category());
		std::error_code tCleanupError;
		std::filesystem::remove(tTemp, tCleanupError);
		throw std::filesystem::filesystem_error("Config replace failed", tTemp, tPath, tError);
	}
}

void CConfigs::WriteJson(const std::filesystem::path& tPath, const boost::property_tree::ptree& tTree) const
{
	std::filesystem::path tTemp = tPath;
	tTemp += ".tmp";

	boost::property_tree::write_json(tTemp.string(), tTree);
	if (!std::filesystem::exists(tTemp))
		throw std::runtime_error("Config was not written");

	CommitJson(tPath, tTemp);
}

void CConfigs::WriteJson(const std::filesystem::path& tPath, const std::string& sJson) const
{
	std::filesystem::path tTemp = tPath;
	tTemp += ".tmp";

	{
		std::ofstream fStream(tTemp, std::ios::out | std::ios::binary | std::ios::trunc);
		if (!fStream)
			throw std::filesystem::filesystem_error("Config temporary file could not be opened", tTemp, std::make_error_code(std::errc::io_error));

		fStream << sJson;
		fStream.flush();
		if (!fStream)
		{
			std::error_code tCleanupError;
			std::filesystem::remove(tTemp, tCleanupError);
			throw std::filesystem::filesystem_error("Config temporary file could not be written", tTemp, std::make_error_code(std::errc::io_error));
		}
	}

	if (!std::filesystem::exists(tTemp))
	{
		throw std::runtime_error("Config was not written");
	}

	CommitJson(tPath, tTemp);
}

struct LoadingScope_t
{
	std::atomic_bool& m_bLoading;
	explicit LoadingScope_t(std::atomic_bool& bLoading) : m_bLoading(bLoading) { m_bLoading = true; }
	~LoadingScope_t() { m_bLoading = false; }
};

template <class T, class F>
static inline bool VisitIfType(BaseVar* pBase, F&& visitor)
{
	if (pBase->m_iType != typeid(T).hash_code())
		return false;
	visitor(pBase->As<T>());
	return true;
}

template <class F>
static inline bool VisitVar(BaseVar* pBase, F&& visitor)
{
	return VisitIfType<bool>(pBase, visitor)
		|| VisitIfType<int>(pBase, visitor)
		|| VisitIfType<float>(pBase, visitor)
		|| VisitIfType<IntRange_t>(pBase, visitor)
		|| VisitIfType<FloatRange_t>(pBase, visitor)
		|| VisitIfType<std::string>(pBase, visitor)
		|| VisitIfType<VA_LIST(std::vector<std::pair<std::string, ChamsMaterial_t>>)>(pBase, visitor)
		|| VisitIfType<Color_t>(pBase, visitor)
		|| VisitIfType<Gradient_t>(pBase, visitor)
		|| VisitIfType<DragBox_t>(pBase, visitor)
		|| VisitIfType<WindowBox_t>(pBase, visitor);
}

static ConfigMapRestore CaptureConfigMaps()
{
	ConfigMapRestore vRestore;
	for (BaseVar* pBase : G::Vars())
	{
		VisitVar(pBase, [&vRestore](auto* pVar)
		{
			auto tMap = pVar->Map;
			vRestore.emplace_back([pVar, tMap = std::move(tMap)]() mutable { pVar->Map = std::move(tMap); });
		});
	}
	return vRestore;
}

static void SaveSkinChanger(boost::property_tree::ptree& tWrite)
{
	boost::property_tree::ptree tSub;
	for (const auto& [iDef, tSkin] : F::SkinChanger.GetSkins())
	{
		if (tSkin.Empty())
			continue;

		boost::property_tree::ptree tChild;
		F::Configs.SaveJson(tChild, "PaintKit", tSkin.iPaintKit);
		F::Configs.SaveJson(tChild, "Wear", tSkin.iWear);
		F::Configs.SaveJson(tChild, "Quality", tSkin.iQuality);
		F::Configs.SaveJson(tChild, "Australium", tSkin.bAustralium);
		F::Configs.SaveJson(tChild, "Festive", tSkin.bFestive);
		F::Configs.SaveJson(tChild, "Killstreak", tSkin.iKillstreak);
		F::Configs.SaveJson(tChild, "Sheen", tSkin.iSheen);
		F::Configs.SaveJson(tChild, "Unusual", tSkin.iUnusual);
		F::Configs.SaveJson(tChild, "KillEffect", tSkin.iKillEffect);
		F::Configs.SaveJson(tChild, "PaintColor", tSkin.iPaintColor);
		F::Configs.SaveJson(tChild, "Seed", tSkin.iSeed);
		F::Configs.SaveJson(tChild, "Botkiller", tSkin.iBotkiller);
		F::Configs.SaveJson(tChild, "StatTrak", tSkin.iStatTrak);
		tSub.put_child(std::to_string(iDef), tChild);
	}
	{
		boost::property_tree::ptree tBackpack;
		for (const auto& tItem : F::SkinChanger.GetBackpack())
		{
			boost::property_tree::ptree tChild;
			tChild.put("Def", tItem.iDef);
			tChild.put("Style", tItem.iStyle);
			if (tItem.iUnusual > 0)
				tChild.put("Unusual", tItem.iUnusual);
			if (tItem.iPaintColor >= 0)
				tChild.put("PaintColor", tItem.iPaintColor);
			if (tItem.iPaintColor2 >= 0)
				tChild.put("PaintColor2", tItem.iPaintColor2);
			tBackpack.put_child(std::to_string(tItem.uSerial), tChild);
		}
		tSub.put_child("Backpack", tBackpack);

		boost::property_tree::ptree tLoadout;
		for (const auto& [iIndex, uItemID] : F::SkinChanger.GetLoadout())
			tLoadout.put(std::to_string(iIndex), std::to_string(uItemID));
		tSub.put_child("Loadout", tLoadout);
	}
	tWrite.put_child("SkinChanger", tSub);
}

static void LoadSkinChanger(const boost::property_tree::ptree& tRead)
{
	std::unordered_map<int, Skin_t> mSkins;
	std::vector<BackpackItem_t> vBackpack;
	std::map<int, uint64_t> mLoadout;
	if (auto tSub = tRead.get_child_optional("SkinChanger"))
	{
		for (const auto& tPair : *tSub)
		{
			int iDef = 0;
			try { iDef = std::stoi(tPair.first); }
			catch (...) { continue; }
			if (iDef < 0)
				continue;

			Skin_t tSkin;
			F::Configs.LoadJson(tPair.second, "PaintKit", tSkin.iPaintKit);
			F::Configs.LoadJson(tPair.second, "Wear", tSkin.iWear);
			F::Configs.LoadJson(tPair.second, "Quality", tSkin.iQuality);
			F::Configs.LoadJson(tPair.second, "Australium", tSkin.bAustralium);
			F::Configs.LoadJson(tPair.second, "Festive", tSkin.bFestive);
			F::Configs.LoadJson(tPair.second, "Killstreak", tSkin.iKillstreak);
			F::Configs.LoadJson(tPair.second, "Sheen", tSkin.iSheen);
			F::Configs.LoadJson(tPair.second, "Unusual", tSkin.iUnusual);
			F::Configs.LoadJson(tPair.second, "KillEffect", tSkin.iKillEffect);
			F::Configs.LoadJson(tPair.second, "PaintColor", tSkin.iPaintColor);
			F::Configs.LoadJson(tPair.second, "Seed", tSkin.iSeed);
			F::Configs.LoadJson(tPair.second, "Botkiller", tSkin.iBotkiller);
			F::Configs.LoadJson(tPair.second, "StatTrak", tSkin.iStatTrak);
			if (!tSkin.Empty())
				mSkins[CSkinChanger::Key(iDef)] = tSkin;
		}

		if (auto tBackpackRead = tSub->get_child_optional("Backpack"))
		{
			for (const auto& tPair : *tBackpackRead)
			{
				try
				{
					const int iKey = std::stoi(tPair.first);
					const int iUnusual = std::max(tPair.second.get<int>("Unusual", 0), 0);
					const int iPaintColor = std::clamp(tPair.second.get<int>("PaintColor", -1), -1, 0xFFFFFF);
					const int iPaintColor2 = std::clamp(tPair.second.get<int>("PaintColor2", -1), -1, 0xFFFFFF);
					const int iStyle = std::clamp(tPair.second.get<int>("Style", 0), 0, 255);
					if (const int iDef = tPair.second.get<int>("Def", 0); iDef > 0 && iDef <= 0xFFFF && iKey > 0)
						vBackpack.push_back({ uint32_t(iKey), uint16_t(iDef), iUnusual, iPaintColor, iPaintColor2, iStyle });
					else if (iKey > 0 && iKey <= 0xFFFF)
					{
						uint32_t uSerial = 1;
						while (std::any_of(vBackpack.begin(), vBackpack.end(), [uSerial](const BackpackItem_t& tItem) { return tItem.uSerial == uSerial; }))
							uSerial++;
						vBackpack.push_back({ uSerial, uint16_t(iKey), iUnusual, iPaintColor, iPaintColor2, iStyle });
					}
				}
				catch (...) {}
			}
		}

		if (auto tLoadoutRead = tSub->get_child_optional("Loadout"))
		{
			for (const auto& tPair : *tLoadoutRead)
			{
				try
				{
					mLoadout[std::stoi(tPair.first)] = std::stoull(tPair.second.data());
				}
				catch (...) {}
			}
		}
	}
	F::SkinChanger.SetBackpack(std::move(vBackpack));
	F::SkinChanger.SetLoadout(std::move(mLoadout));
	F::SkinChanger.SetSkins(std::move(mSkins));
}

template <class T> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const T& v)
{
	t.put(s, v);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const IntRange_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "Min", v.Min);
	SaveJson(tChild, "Max", v.Max);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const FloatRange_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "Min", v.Min);
	SaveJson(tChild, "Max", v.Max);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const Color_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "r", v.r);
	SaveJson(tChild, "g", v.g);
	SaveJson(tChild, "b", v.b);
	SaveJson(tChild, "a", v.a);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const std::vector<std::pair<std::string, ChamsMaterial_t>>& v)
{
	boost::property_tree::ptree tChild;
	for (const auto& [sName, tValue] : v)
	{
		auto tMaterial = tValue;
		tMaterial.Sanitize();
		boost::property_tree::ptree tLayer;
		SaveJson(tLayer, "Material", sName);
		SaveJson(tLayer, "Color", tMaterial.tColor);
		SaveJson(tLayer, "Start", tMaterial.flStart);
		SaveJson(tLayer, "End", tMaterial.flEnd);
		SaveJson(tLayer, "SmoothAlpha", tMaterial.bSmoothAlpha);
		SaveJson(tLayer, "Effect", tMaterial.iEffect);
		SaveJson(tLayer, "Secondary", tMaterial.tSecondary);
		SaveJson(tLayer, "Roughness", tMaterial.flRoughness);
		SaveJson(tLayer, "Reflectivity", tMaterial.flReflectivity);
		SaveJson(tLayer, "Scale", tMaterial.flScale);
		SaveJson(tLayer, "Speed", tMaterial.flSpeed);
		SaveJson(tLayer, "Intensity", tMaterial.flIntensity);
		SaveJson(tLayer, "RimPower", tMaterial.flRimPower);
		SaveJson(tLayer, "Blend", tMaterial.iBlend);
		SaveJson(tLayer, "DepthWrite", tMaterial.bDepthWrite);

		tChild.push_back({ "", tLayer });
	}

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const std::vector<int>& v)
{
	boost::property_tree::ptree tChild;
	for (int iValue : v)
	{
		boost::property_tree::ptree tValue;
		tValue.put("", iValue);
		tChild.push_back({ "", tValue });
	}

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const Gradient_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "StartColor", v.StartColor);
	SaveJson(tChild, "EndColor", v.EndColor);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const DragBox_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "x", v.x);
	SaveJson(tChild, "y", v.y);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const WindowBox_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "x", v.x);
	SaveJson(tChild, "y", v.y);
	SaveJson(tChild, "w", v.w);
	SaveJson(tChild, "h", v.h);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const Chams_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "Visible", v.Visible);
	SaveJson(tChild, "Occluded", v.Occluded);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const Glow_t& v)
{
	auto tGlow = v;
	tGlow.Sanitize();
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "Style", tGlow.Style);
	SaveJson(tChild, "Stencil", tGlow.Stencil);
	SaveJson(tChild, "Blur", tGlow.Blur);
	SaveJson(tChild, "Start", tGlow.Start);
	SaveJson(tChild, "End", tGlow.End);
	SaveJson(tChild, "SmoothAlpha", tGlow.SmoothAlpha);
	SaveJson(tChild, "Intensity", tGlow.Intensity);
	SaveJson(tChild, "Opacity", tGlow.Opacity);
	SaveJson(tChild, "Falloff", tGlow.Falloff);
	SaveJson(tChild, "Bloom", tGlow.Bloom);
	SaveJson(tChild, "Layers", tGlow.Layers);
	SaveJson(tChild, "Blend", tGlow.Blend);
	SaveJson(tChild, "Depth", tGlow.Depth);
	SaveJson(tChild, "CustomOuter", tGlow.CustomOuter);
	SaveJson(tChild, "OuterColor", tGlow.OuterColor);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const ESPPositions_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "Name", v.Name);
	SaveJson(tChild, "Distance", v.Distance);
	SaveJson(tChild, "HealthBar", v.HealthBar);
	SaveJson(tChild, "HealthText", v.HealthText);
	SaveJson(tChild, "UberBar", v.UberBar);
	SaveJson(tChild, "UberText", v.UberText);
	SaveJson(tChild, "ClassIcon", v.ClassIcon);
	SaveJson(tChild, "ClassText", v.ClassText);
	SaveJson(tChild, "WeaponIcon", v.WeaponIcon);
	SaveJson(tChild, "WeaponText", v.WeaponText);
	SaveJson(tChild, "Priority", v.Priority);
	SaveJson(tChild, "Labels", v.Labels);
	SaveJson(tChild, "Buffs", v.Buffs);
	SaveJson(tChild, "Debuffs", v.Debuffs);
	SaveJson(tChild, "Flags", v.Flags);
	SaveJson(tChild, "LagComp", v.LagComp);
	SaveJson(tChild, "Ping", v.Ping);
	SaveJson(tChild, "KDR", v.KDR);
	SaveJson(tChild, "Mafia", v.Mafia);
	SaveJson(tChild, "Owner", v.Owner);
	SaveJson(tChild, "Level", v.Level);
	SaveJson(tChild, "AmmoBar", v.AmmoBar);
	SaveJson(tChild, "AmmoText", v.AmmoText);
	SaveJson(tChild, "IntelReturn", v.IntelReturn);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const ESPColors_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "Name", v.Name);
	SaveJson(tChild, "NameBackground", v.NameBackground);
	SaveJson(tChild, "Box", v.Box);
	SaveJson(tChild, "Distance", v.Distance);
	SaveJson(tChild, "Bones", v.Bones);
	SaveJson(tChild, "HealthBar", v.HealthBar);
	SaveJson(tChild, "HealthBarEnd", v.HealthBarEnd);
	SaveJson(tChild, "HealthBarBackground", v.HealthBarBackground);
	SaveJson(tChild, "HealthBarDamage", v.HealthBarDamage);
	SaveJson(tChild, "HealthBarOverheal", v.HealthBarOverheal);
	SaveJson(tChild, "HealthText", v.HealthText);
	SaveJson(tChild, "UberBar", v.UberBar);
	SaveJson(tChild, "UberBarBackground", v.UberBarBackground);
	SaveJson(tChild, "UberText", v.UberText);
	SaveJson(tChild, "ClassIcon", v.ClassIcon);
	SaveJson(tChild, "ClassText", v.ClassText);
	SaveJson(tChild, "WeaponIcon", v.WeaponIcon);
	SaveJson(tChild, "WeaponText", v.WeaponText);
	SaveJson(tChild, "Priority", v.Priority);
	SaveJson(tChild, "Labels", v.Labels);
	SaveJson(tChild, "Buffs", v.Buffs);
	SaveJson(tChild, "Debuffs", v.Debuffs);
	SaveJson(tChild, "Flags", v.Flags);
	SaveJson(tChild, "LagComp", v.LagComp);
	SaveJson(tChild, "Ping", v.Ping);
	SaveJson(tChild, "KDR", v.KDR);
	SaveJson(tChild, "Mafia", v.Mafia);
	SaveJson(tChild, "Owner", v.Owner);
	SaveJson(tChild, "Level", v.Level);
	SaveJson(tChild, "AmmoBar", v.AmmoBar);
	SaveJson(tChild, "RocketBar", v.RocketBar);
	SaveJson(tChild, "AmmoBarBackground", v.AmmoBarBackground);
	SaveJson(tChild, "AmmoText", v.AmmoText);
	SaveJson(tChild, "IntelReturn", v.IntelReturn);
	SaveJson(tChild, "HealthBarGradient", v.HealthBarGradient);

	t.put_child(s, tChild);
}

template <> void CConfigs::SaveJson(boost::property_tree::ptree& t, const std::string& s, const ESP_t& v)
{
	boost::property_tree::ptree tChild;
	SaveJson(tChild, "Draw", v.Draw);
	SaveJson(tChild, "BoxStyle", v.BoxStyle);
	SaveJson(tChild, "BackgroundOpacity", v.BackgroundOpacity);
	SaveJson(tChild, "Start", v.Start);
	SaveJson(tChild, "End", v.End);
	SaveJson(tChild, "SmoothAlpha", v.SmoothAlpha);
	SaveJson(tChild, "Positions", v.Positions);
	SaveJson(tChild, "Colors", v.Colors);

	t.put_child(s, tChild);
}



template <class T> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, T& v)
{
	if (auto o = t.get_optional<T>(s))
		v = *o;
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, IntRange_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "Min", v.Min);
		LoadJson(*tChild, "Max", v.Max);
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, FloatRange_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "Min", v.Min);
		LoadJson(*tChild, "Max", v.Max);
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, Color_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "r", v.r);
		LoadJson(*tChild, "g", v.g);
		LoadJson(*tChild, "b", v.b);
		LoadJson(*tChild, "a", v.a);
	}
}

static void LoadEffectColor(const boost::property_tree::ptree& t, const std::string& s, Color_t& tColor)
{
	if (auto tChild = t.get_child_optional(s))
	{
		auto fChannel = [&](const char* sChannel, byte& iChannel)
		{
			if (auto o = tChild->get_optional<float>(sChannel); o && std::isfinite(*o))
				iChannel = byte(std::clamp(*o, 0.f, 255.f));
		};
		fChannel("r", tColor.r);
		fChannel("g", tColor.g);
		fChannel("b", tColor.b);
		fChannel("a", tColor.a);
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, std::vector<std::pair<std::string, ChamsMaterial_t>>& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		v.clear();
		for (auto& tLayer : *tChild | std::views::values)
		{
			if (v.size() >= 32)
				break;
			if (auto o = tLayer.get_optional<std::string>("Material"))
			{
				auto uHash = FNV1A::Hash32(o->c_str());
				if (o->empty() || uHash == FNV1A::Hash32Const("None")
					|| (F::Materials.m_bLoaded && uHash != FNV1A::Hash32Const("Original") && !F::Materials.m_mMaterials.contains(uHash))
					|| std::ranges::any_of(v, [&](const auto& tMaterial) { return FNV1A::Hash32(tMaterial.first.c_str()) == uHash; }))
					continue;

				ChamsMaterial_t tMaterial;
				LoadEffectColor(tLayer, "Color", tMaterial.tColor);
				LoadJson(tLayer, "Start", tMaterial.flStart);
				LoadJson(tLayer, "End", tMaterial.flEnd);
				LoadJson(tLayer, "SmoothAlpha", tMaterial.bSmoothAlpha);
				LoadJson(tLayer, "Effect", tMaterial.iEffect);
				LoadEffectColor(tLayer, "Secondary", tMaterial.tSecondary);
				LoadJson(tLayer, "Roughness", tMaterial.flRoughness);
				LoadJson(tLayer, "Reflectivity", tMaterial.flReflectivity);
				LoadJson(tLayer, "Scale", tMaterial.flScale);
				LoadJson(tLayer, "Speed", tMaterial.flSpeed);
				LoadJson(tLayer, "Intensity", tMaterial.flIntensity);
				LoadJson(tLayer, "RimPower", tMaterial.flRimPower);
				LoadJson(tLayer, "Blend", tMaterial.iBlend);
				LoadJson(tLayer, "DepthWrite", tMaterial.bDepthWrite);
				tMaterial.Sanitize();
				v.emplace_back(*o, tMaterial);
			}
		}
	}

	if (v.size() > 32)
		v.resize(32);
	for (auto& tMaterial : v | std::views::values)
		tMaterial.Sanitize();
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, std::vector<int>& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		v.clear();
		for (auto& tValue : *tChild | std::views::values)
			v.push_back(tValue.get_value<int>());
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, Gradient_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "StartColor", v.StartColor);
		LoadJson(*tChild, "EndColor", v.EndColor);
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, DragBox_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "x", v.x);
		LoadJson(*tChild, "y", v.y);
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, WindowBox_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "x", v.x);
		LoadJson(*tChild, "y", v.y);
		LoadJson(*tChild, "w", v.w);
		LoadJson(*tChild, "h", v.h);
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, Chams_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "Visible", v.Visible);
		LoadJson(*tChild, "Occluded", v.Occluded);
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, Glow_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		v = {};
		LoadJson(*tChild, "Style", v.Style);
		LoadJson(*tChild, "Stencil", v.Stencil);
		LoadJson(*tChild, "Blur", v.Blur);
		LoadJson(*tChild, "Start", v.Start);
		LoadJson(*tChild, "End", v.End);
		LoadJson(*tChild, "SmoothAlpha", v.SmoothAlpha);
		LoadJson(*tChild, "Intensity", v.Intensity);
		LoadJson(*tChild, "Opacity", v.Opacity);
		LoadJson(*tChild, "Falloff", v.Falloff);
		LoadJson(*tChild, "Bloom", v.Bloom);
		LoadJson(*tChild, "Layers", v.Layers);
		LoadJson(*tChild, "Blend", v.Blend);
		LoadJson(*tChild, "Depth", v.Depth);
		LoadJson(*tChild, "CustomOuter", v.CustomOuter);
		LoadEffectColor(*tChild, "OuterColor", v.OuterColor);
	}
	v.Sanitize();
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, ESPPositions_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "Name", v.Name);
		LoadJson(*tChild, "Distance", v.Distance);
		LoadJson(*tChild, "HealthBar", v.HealthBar);
		LoadJson(*tChild, "HealthText", v.HealthText);
		LoadJson(*tChild, "UberBar", v.UberBar);
		LoadJson(*tChild, "UberText", v.UberText);
		LoadJson(*tChild, "ClassIcon", v.ClassIcon);
		LoadJson(*tChild, "ClassText", v.ClassText);
		LoadJson(*tChild, "WeaponIcon", v.WeaponIcon);
		LoadJson(*tChild, "WeaponText", v.WeaponText);
		LoadJson(*tChild, "Priority", v.Priority);
		LoadJson(*tChild, "Labels", v.Labels);
		LoadJson(*tChild, "Buffs", v.Buffs);
		LoadJson(*tChild, "Debuffs", v.Debuffs);
		LoadJson(*tChild, "Flags", v.Flags);
		LoadJson(*tChild, "LagComp", v.LagComp);
		LoadJson(*tChild, "Ping", v.Ping);
		LoadJson(*tChild, "KDR", v.KDR);
		LoadJson(*tChild, "Mafia", v.Mafia);
		LoadJson(*tChild, "Owner", v.Owner);
		LoadJson(*tChild, "Level", v.Level);
		LoadJson(*tChild, "AmmoBar", v.AmmoBar);
		LoadJson(*tChild, "AmmoText", v.AmmoText);
		LoadJson(*tChild, "IntelReturn", v.IntelReturn);
	}
	v.Sanitize();
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, ESPColors_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "Name", v.Name);
		LoadJson(*tChild, "NameBackground", v.NameBackground);
		LoadJson(*tChild, "Box", v.Box);
		LoadJson(*tChild, "Distance", v.Distance);
		LoadJson(*tChild, "Bones", v.Bones);
		LoadJson(*tChild, "HealthBar", v.HealthBar);
		LoadJson(*tChild, "HealthBarEnd", v.HealthBarEnd);
		LoadJson(*tChild, "HealthBarBackground", v.HealthBarBackground);
		LoadJson(*tChild, "HealthBarDamage", v.HealthBarDamage);
		LoadJson(*tChild, "HealthBarOverheal", v.HealthBarOverheal);
		LoadJson(*tChild, "HealthText", v.HealthText);
		LoadJson(*tChild, "UberBar", v.UberBar);
		LoadJson(*tChild, "UberBarBackground", v.UberBarBackground);
		LoadJson(*tChild, "UberText", v.UberText);
		LoadJson(*tChild, "ClassIcon", v.ClassIcon);
		LoadJson(*tChild, "ClassText", v.ClassText);
		LoadJson(*tChild, "WeaponIcon", v.WeaponIcon);
		LoadJson(*tChild, "WeaponText", v.WeaponText);
		LoadJson(*tChild, "Priority", v.Priority);
		LoadJson(*tChild, "Labels", v.Labels);
		LoadJson(*tChild, "Buffs", v.Buffs);
		LoadJson(*tChild, "Debuffs", v.Debuffs);
		LoadJson(*tChild, "Flags", v.Flags);
		LoadJson(*tChild, "LagComp", v.LagComp);
		LoadJson(*tChild, "Ping", v.Ping);
		LoadJson(*tChild, "KDR", v.KDR);
		LoadJson(*tChild, "Mafia", v.Mafia);
		LoadJson(*tChild, "Owner", v.Owner);
		LoadJson(*tChild, "Level", v.Level);
		LoadJson(*tChild, "AmmoBar", v.AmmoBar);
		LoadJson(*tChild, "RocketBar", v.RocketBar);
		LoadJson(*tChild, "AmmoBarBackground", v.AmmoBarBackground);
		LoadJson(*tChild, "AmmoText", v.AmmoText);
		LoadJson(*tChild, "IntelReturn", v.IntelReturn);
		LoadJson(*tChild, "HealthBarGradient", v.HealthBarGradient);
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s,ESP_t& v)
{
	if (auto tChild = t.get_child_optional(s))
	{
		LoadJson(*tChild, "Draw", v.Draw);
		LoadJson(*tChild, "BoxStyle", v.BoxStyle);
		v.BoxStyle = std::clamp(v.BoxStyle, 0, 4);
		LoadJson(*tChild, "BackgroundOpacity", v.BackgroundOpacity);
		LoadJson(*tChild, "Start", v.Start);
		LoadJson(*tChild, "End", v.End);
		LoadJson(*tChild, "SmoothAlpha", v.SmoothAlpha);
		LoadJson(*tChild, "Positions", v.Positions);
		LoadJson(*tChild, "Colors", v.Colors);
	}
}



template <class T> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, ConfigVar<T>* c, int i)
{
	LoadJson(t, s, c->Map[i]);
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, ConfigVar<int>* c, int i)
{
	auto& v = c->Map[i];

	if (c == &Vars::Visuals::World::Precipitation)
	{
		v = t.get_optional<int>(s).value_or(Vars::Visuals::World::PrecipitationEnum::Off);
		if (!Vars::Visuals::World::IsPrecipitationEnabled(v))
			v = Vars::Visuals::World::PrecipitationEnum::Off;
		return;
	}

	LoadJson(t, s, v);

	if (!c->m_vValues.empty())
	{
		if (c->m_iFlags & DROPDOWN_NOSANITIZATION)
			return;

		if (!(c->m_iFlags & DROPDOWN_MULTI))
			v = std::clamp(v, 0, int(c->m_vValues.size() - 1));
		else
		{
			unsigned int uValue = static_cast<unsigned int>(v);
			for (int i = 0; i < MAX_GROUPS; i++)
			{
				const unsigned int uBit = 1u << i;
				bool bFound = uValue & uBit && static_cast<size_t>(i) < c->m_vValues.size();
				if (!bFound)
					uValue &= ~uBit;
			}
			v = static_cast<int>(uValue);
		}
	}
	else if (c->m_sExtra)
	{
		if (!(c->m_iFlags & SLIDER_PRECISION))
			v = float(v) - fnmodf(float(v) - c->m_unStep.i / 2.f, c->m_unStep.i) + c->m_unStep.i / 2.f;
		if (c->m_iFlags & SLIDER_CLAMP)
			v = std::clamp(v, c->m_unMin.i, c->m_unMax.i);
		else if (c->m_iFlags & SLIDER_MIN)
			v = std::max(v, c->m_unMin.i);
		else if (c->m_iFlags & SLIDER_MAX)
			v = std::min(v, c->m_unMax.i);
	}
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, ConfigVar<float>* c, int i)
{
	auto& v = c->Map[i];
	LoadJson(t, s, v);

	if (!(c->m_iFlags & SLIDER_PRECISION))
		v = v - fnmodf(v - c->m_unStep.f / 2, c->m_unStep.f) + c->m_unStep.f / 2;
	if (c->m_iFlags & SLIDER_CLAMP)
		v = std::clamp(v, c->m_unMin.f, c->m_unMax.f);
	else if (c->m_iFlags & SLIDER_MIN)
		v = std::max(v, c->m_unMin.f);
	else if (c->m_iFlags & SLIDER_MAX)
		v = std::min(v, c->m_unMax.f);
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, ConfigVar<IntRange_t>* c, int i)
{
	auto& v = c->Map[i];
	LoadJson(t, s, v);

	if (!(c->m_iFlags & SLIDER_PRECISION))
	{
		v.Min = float(v.Min) - fnmodf(float(v.Min) - c->m_unStep.i / 2.f, c->m_unStep.i) + c->m_unStep.i / 2.f;
		v.Max = float(v.Max) - fnmodf(float(v.Max) - c->m_unStep.i / 2.f, c->m_unStep.i) + c->m_unStep.i / 2.f;
	}
	if (c->m_iFlags & SLIDER_CLAMP)
	{
		v.Min = std::clamp(v.Min, c->m_unMin.i, c->m_unMax.i - c->m_unStep.i);
		v.Max = std::clamp(v.Max, c->m_unMin.i + c->m_unStep.i, c->m_unMax.i);
	}
	else if (c->m_iFlags & SLIDER_MIN)
	{
		v.Min = std::max(v.Min, c->m_unMin.i);
		v.Max = std::max(v.Max, c->m_unMin.i + c->m_unStep.i);
	}
	else if (c->m_iFlags & SLIDER_MAX)
	{
		v.Min = std::min(v.Min, c->m_unMax.i - c->m_unStep.i);
		v.Max = std::min(v.Max, c->m_unMax.i);
	}
	v.Max = std::max(v.Max, v.Min + c->m_unStep.i);
}

template <> void CConfigs::LoadJson(const boost::property_tree::ptree& t, const std::string& s, ConfigVar<FloatRange_t>* c, int i)
{
	auto& v = c->Map[i];
	LoadJson(t, s, v);

	if (!(c->m_iFlags & SLIDER_PRECISION))
	{
		v.Min = v.Min - fnmodf(v.Min - c->m_unStep.f / 2, c->m_unStep.f) + c->m_unStep.f / 2;
		v.Max = v.Max - fnmodf(v.Max - c->m_unStep.f / 2, c->m_unStep.f) + c->m_unStep.f / 2;
	}
	if (c->m_iFlags & SLIDER_CLAMP)
	{
		v.Min = std::clamp(v.Min, c->m_unMin.f, c->m_unMax.f - c->m_unStep.f);
		v.Max = std::clamp(v.Max, c->m_unMin.f + c->m_unStep.f, c->m_unMax.f);
	}
	else if (c->m_iFlags & SLIDER_MIN)
	{
		v.Min = std::max(v.Min, c->m_unMin.f);
		v.Max = std::max(v.Max, c->m_unMin.f + c->m_unStep.f);
	}
	else if (c->m_iFlags & SLIDER_MAX)
	{
		v.Min = std::min(v.Min, c->m_unMax.f - c->m_unStep.f);
		v.Max = std::min(v.Max, c->m_unMax.f);
	}
	v.Max = std::max(v.Max, v.Min + c->m_unStep.f);
}



CConfigs::CConfigs()
{
	std::error_code tError;
	const auto tCurrent = std::filesystem::current_path(tError);
	if (!tError && !tCurrent.empty())
		m_sConfigPath = (tCurrent / "unibox").string() + "\\";
	else
		m_sConfigPath = "unibox\\";

	m_sVisualsPath = m_sConfigPath + "Visuals\\";
	m_sSkinsPath = m_sConfigPath + "Skins\\";
	m_sCorePath = m_sConfigPath + "Core\\";
	m_sMaterialsPath = m_sConfigPath + "Materials\\";
	m_sStatePath = m_sConfigPath + "active.cfg";

	std::filesystem::create_directories(m_sConfigPath, tError);
	std::filesystem::create_directories(m_sVisualsPath, tError);
	std::filesystem::create_directories(m_sSkinsPath, tError);
	std::filesystem::create_directories(m_sCorePath, tError);
	std::filesystem::create_directories(m_sMaterialsPath, tError);

	m_sCurrentConfig = ConfigPresets::Startup;
	LoadState();
}

void CConfigs::LoadState()
{
	try
	{
		if (!std::filesystem::exists(m_sStatePath))
			return;

		boost::property_tree::ptree tRead;
		read_json(m_sStatePath, tRead);
		const std::string sConfig = tRead.get("Config", m_sCurrentConfig);
		const std::string sVisuals = tRead.get("Visuals", m_sCurrentVisuals);
		const std::string sSkins = tRead.get("Skins", m_sCurrentSkins);
		if (FileName::IsSafe(sConfig))
			m_sCurrentConfig = sConfig;
		if (FileName::IsSafe(sVisuals))
			m_sCurrentVisuals = sVisuals;
		if (FileName::IsSafe(sSkins))
			m_sCurrentSkins = sSkins;
	}
	catch (...) {}
}

void CConfigs::SaveState() const
{
	try
	{
		boost::property_tree::ptree tWrite;
		tWrite.put("Config", m_sCurrentConfig);
		tWrite.put("Skins", m_sCurrentSkins);
		tWrite.put("Visuals", m_sCurrentVisuals);
		WriteJson(m_sStatePath, tWrite);
	}
	catch (...) {}
}

template <class T>
static inline void SaveMain(ConfigVar<T>* pVar, boost::property_tree::ptree& tTree)
{
	boost::property_tree::ptree tMap;
	for (auto& [iBind, tValue] : pVar->Map)
		F::Configs.SaveJson(tMap, std::to_string(iBind), tValue);
	tTree.put_child(pVar->Name(), tMap);
}

template <class T>
static inline void LoadMain(ConfigVar<T>* pVar, boost::property_tree::ptree& tTree)
{
	pVar->Map = { { DEFAULT_BIND, pVar->Default } };
	if (auto tMap = tTree.get_child_optional(pVar->Name()))
	{
		for (auto& sKey : *tMap | std::views::keys)
		{
			int iBind = std::stoi(sKey);
			if (iBind == DEFAULT_BIND || iBind >= 0 && F::Binds.m_vBinds.size() > iBind && !(pVar->m_iFlags & NOBIND))
			{
				F::Configs.LoadJson(*tMap, sKey, pVar, iBind);
				if (iBind != DEFAULT_BIND)
					std::next(F::Binds.m_vBinds.begin(), iBind)->m_vVars.push_back(pVar);
			}
		}
	}
	else if (!(pVar->m_iFlags & NOSAVE))
		SDK::Output("unibox", std::format("{} not found", pVar->Name()).c_str(), ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
}

static void SaveGroups(boost::property_tree::ptree& tWrite)
{
	auto tGroupsLock = F::Groups.LockEditable();
	boost::property_tree::ptree tSub;
	for (int iID = 0; iID < F::Groups.m_vGroups.size() && iID < MAX_GROUPS; iID++)
	{
		const auto& tGroup = F::Groups.m_vGroups[iID];
		boost::property_tree::ptree tChild;
		F::Configs.SaveJson(tChild, "Name", tGroup.m_sName);
		F::Configs.SaveJson(tChild, "Color", tGroup.m_tColor);
		F::Configs.SaveJson(tChild, "TagsOverrideColor", tGroup.m_bTagsOverrideColor);
		F::Configs.SaveJson(tChild, "Targets", tGroup.m_iTargets);
		F::Configs.SaveJson(tChild, "Conditions", tGroup.m_iConditions);
		F::Configs.SaveJson(tChild, "Roles", tGroup.m_vRoles);
		F::Configs.SaveJson(tChild, "Players", tGroup.m_iPlayers);
		F::Configs.SaveJson(tChild, "Buildings", tGroup.m_iBuildings);
		F::Configs.SaveJson(tChild, "Projectiles", tGroup.m_iProjectiles);
		F::Configs.SaveJson(tChild, "ESP", tGroup.m_tESP);
		F::Configs.SaveJson(tChild, "Chams", tGroup.m_tChams);
		F::Configs.SaveJson(tChild, "Glow", tGroup.m_tGlow);
		F::Configs.SaveJson(tChild, "OffscreenArrows", tGroup.m_bOffscreenArrows);
		F::Configs.SaveJson(tChild, "OffscreenArrowsOffset", tGroup.m_iOffscreenArrowsOffset);
		F::Configs.SaveJson(tChild, "OffscreenArrowsMaxDistance", tGroup.m_flOffscreenArrowsMaxDistance);
		F::Configs.SaveJson(tChild, "PickupTimer", tGroup.m_bPickupTimer);
		F::Configs.SaveJson(tChild, "Backtrack", tGroup.m_iBacktrack);
		F::Configs.SaveJson(tChild, "BacktrackChams", tGroup.m_tBacktrackChams);
		F::Configs.SaveJson(tChild, "BacktrackGlow", tGroup.m_tBacktrackGlow);
		F::Configs.SaveJson(tChild, "Trajectory", tGroup.m_iTrajectory);
		F::Configs.SaveJson(tChild, "Sightlines", tGroup.m_iSightlines);
		tSub.put_child(std::to_string(iID), tChild);
	}
	tWrite.put_child("Groups", tSub);
}

static void LoadGroups(const boost::property_tree::ptree& tRead)
{
	auto tSub = tRead.get_child_optional("Groups");
	if (!tSub)
	{
		SDK::Output("unibox", "Config groups not found", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
		F::Groups.UpdateValues();
		return;
	}

	{
		auto tGroupsLock = F::Groups.LockEditable();
		for (const auto& tChild : *tSub | std::views::values)
		{
			if (F::Groups.m_vGroups.size() >= MAX_GROUPS)
				break;

			Group_t tGroup = {};
			F::Configs.LoadJson(tChild, "Name", tGroup.m_sName);
			F::Configs.LoadJson(tChild, "Color", tGroup.m_tColor);
			F::Configs.LoadJson(tChild, "TagsOverrideColor", tGroup.m_bTagsOverrideColor);
			F::Configs.LoadJson(tChild, "Targets", tGroup.m_iTargets);
			F::Configs.LoadJson(tChild, "Conditions", tGroup.m_iConditions);
			F::Configs.LoadJson(tChild, "Roles", tGroup.m_vRoles);
			F::Configs.LoadJson(tChild, "Players", tGroup.m_iPlayers);
			F::Configs.LoadJson(tChild, "Buildings", tGroup.m_iBuildings);
			F::Configs.LoadJson(tChild, "Projectiles", tGroup.m_iProjectiles);
			F::Configs.LoadJson(tChild, "ESP", tGroup.m_tESP);
			F::Configs.LoadJson(tChild, "Chams", tGroup.m_tChams);
			F::Configs.LoadJson(tChild, "Glow", tGroup.m_tGlow);
			F::Configs.LoadJson(tChild, "OffscreenArrows", tGroup.m_bOffscreenArrows);
			F::Configs.LoadJson(tChild, "OffscreenArrowsOffset", tGroup.m_iOffscreenArrowsOffset);
			F::Configs.LoadJson(tChild, "OffscreenArrowsMaxDistance", tGroup.m_flOffscreenArrowsMaxDistance);
			F::Configs.LoadJson(tChild, "PickupTimer", tGroup.m_bPickupTimer);
			F::Configs.LoadJson(tChild, "Backtrack", tGroup.m_iBacktrack);
			F::Configs.LoadJson(tChild, "BacktrackChams", tGroup.m_tBacktrackChams);
			F::Configs.LoadJson(tChild, "BacktrackGlow", tGroup.m_tBacktrackGlow);
			F::Configs.LoadJson(tChild, "Trajectory", tGroup.m_iTrajectory);
			F::Configs.LoadJson(tChild, "Sightlines", tGroup.m_iSightlines);
			F::Groups.m_vGroups.push_back(tGroup);
	}
	}
	F::Groups.UpdateValues();
}

bool CConfigs::SaveConfig(const std::string& sConfigName, bool bNotify)
{
	const std::filesystem::path tPath = GetConfigFilePath(m_sConfigPath, sConfigName, m_sConfigExtension);
	if (tPath.empty())
		return false;

	try
	{
		std::scoped_lock lock(F::Binds.m_mMutex);
		boost::property_tree::ptree tWrite;
		{
			boost::property_tree::ptree tSub;
			for (int iID = 0; iID < F::Binds.m_vBinds.size(); iID++)
			{
				auto& tBind = F::Binds.m_vBinds[iID];

				boost::property_tree::ptree tChild;
				SaveJson(tChild, "Name", tBind.m_sName);
				SaveJson(tChild, "Type", tBind.m_iType);
				SaveJson(tChild, "Info", tBind.m_iInfo);
				SaveJson(tChild, "Key", tBind.m_iKey);
				SaveJson(tChild, "Enabled", tBind.m_bEnabled);
				SaveJson(tChild, "Visibility", tBind.m_iVisibility);
				SaveJson(tChild, "Not", tBind.m_bNot);
				SaveJson(tChild, "Active", tBind.m_bActive);
				SaveJson(tChild, "Parent", tBind.m_iParent);

				tSub.put_child(std::to_string(iID), tChild);
			}
			tWrite.put_child("Binds", tSub);
		}

		{
			boost::property_tree::ptree tSub;
			bool bNoSave = !Vars::Config::LoadDebugSettings.Value && !(GetAsyncKeyState(VK_SHIFT) & 0x8000);
			for (auto& pBase : G::Vars())
			{
				if (bNoSave && pBase->m_iFlags & NOSAVE)
					continue;

				VisitVar(pBase, [&tSub](auto* pVar) { SaveMain(pVar, tSub); });
			}
			tWrite.put_child("Vars", tSub);
		}

		SaveGroups(tWrite);

		WriteJson(tPath, tWrite);

		m_sCurrentConfig = sConfigName; m_sCurrentVisuals = "";
		SaveState();
		if (bNotify)
			SDK::Output("unibox", std::format("Config {} saved", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		SDK::Output("unibox", "Save config failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
		return false;
	}

	return true;
}

bool CConfigs::LoadConfig(const std::string& sConfigName, bool bNotify)
{
	LoadingScope_t tLoading(m_bConfigLoading);
	SDK::CInitTimingScope tLoad("Configs.LoadConfig");
	const std::filesystem::path tPath = GetConfigFilePath(m_sConfigPath, sConfigName, m_sConfigExtension);
	if (tPath.empty())
		return false;

	std::vector<Bind_t> vOldBinds;
	std::vector<Group_t> vOldGroups;
	ConfigMapRestore vRestore;
	const std::string sOldCurrentConfig = m_sCurrentConfig;
	const std::string sOldCurrentVisuals = m_sCurrentVisuals;
	bool bTransaction = false;
	try
	{
		if (!std::filesystem::exists(tPath))
		{
			if (sConfigName == "default" || ConfigPresets::IsPreset(sConfigName))
				ResetConfig(sConfigName, false);
			return false;
		}
			std::unique_lock<std::recursive_mutex> tBindsLock(F::Binds.m_mMutex);

		boost::property_tree::ptree tRead;
		read_json(tPath.string(), tRead);
		vOldBinds = F::Binds.m_vBinds;
			{
				auto tGroupsLock = F::Groups.LockEditable();
				vOldGroups = F::Groups.m_vGroups;
			}
		vRestore = CaptureConfigMaps();
		bTransaction = true;

		F::Binds.m_vBinds.clear();
			{
				auto tGroupsLock = F::Groups.LockEditable();
				F::Groups.m_vGroups.clear();
			}
			LoadGroups(tRead);

		if (auto tSub = tRead.get_child_optional("Binds"))
		{
			for (const auto& tChild : *tSub | std::views::values)
			{
				Bind_t tBind = {};
				LoadJson(tChild, "Name", tBind.m_sName);
				LoadJson(tChild, "Type", tBind.m_iType);
				LoadJson(tChild, "Info", tBind.m_iInfo);
				LoadJson(tChild, "Key", tBind.m_iKey);
				LoadJson(tChild, "Enabled", tBind.m_bEnabled);
				LoadJson(tChild, "Visibility", tBind.m_iVisibility);
				LoadJson(tChild, "Not", tBind.m_bNot);
				LoadJson(tChild, "Active", tBind.m_bActive);
				LoadJson(tChild, "Parent", tBind.m_iParent);
				if (tBind.m_iParent < DEFAULT_BIND)
					tBind.m_iParent = DEFAULT_BIND;

				F::Binds.m_vBinds.push_back(tBind);
			}
		}
		else
			SDK::Output("unibox", "Config binds not found", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);

		// Reject self-references and cycles from hand-edited/old configs before
		// bind evaluation can recurse through the graph.
		for (auto& tBind : F::Binds.m_vBinds)
		{
			if (tBind.m_iParent >= F::Binds.m_vBinds.size())
				tBind.m_iParent = DEFAULT_BIND;
		}
		for (int i = 0; i < F::Binds.m_vBinds.size(); i++)
		{
			std::vector<bool> vSeen(F::Binds.m_vBinds.size());
			for (int iBind = i; iBind != DEFAULT_BIND; iBind = F::Binds.m_vBinds[iBind].m_iParent)
			{
				if (iBind < 0 || iBind >= F::Binds.m_vBinds.size() || vSeen[iBind])
				{
					F::Binds.m_vBinds[i].m_iParent = DEFAULT_BIND;
					break;
				}
				vSeen[iBind] = true;
			}
		}
		if (auto tSub = tRead.get_child_optional("Vars");
			tSub || (tSub = tRead.get_child_optional("ConVars")))
		{
			bool bNoSave = !(GetAsyncKeyState(VK_SHIFT) & 0x8000);
			for (auto& pBase : G::Vars())
			{
				if (bNoSave && pBase->m_iFlags & NOSAVE)
					continue;
				
				VisitVar(pBase, [&tSub](auto* pVar) { LoadMain(pVar, *tSub); });

				if (bNoSave && FNV1A::Hash32(pBase->Name()) == FNV1A::Hash32Const("Vars::Config::LoadDebugSettings") && pBase->As<bool>()->Map[DEFAULT_BIND])
					bNoSave = false;
			}
		}
		else
			SDK::Output("unibox", "Config vars not found", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);

		F::Binds.SetVars(nullptr, nullptr, false);
			tBindsLock.unlock();
		H::Fonts.Reload();

			{
				std::scoped_lock lock(F::Binds.m_mMutex);
				m_sCurrentConfig = sConfigName; m_sCurrentVisuals = "";
				SaveState();
				bTransaction = false;
			}
		if (bNotify)
			SDK::Output("unibox", std::format("Config {} loaded", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		if (bTransaction)
		{
			std::scoped_lock lock(F::Binds.m_mMutex);
			F::Binds.m_vBinds = std::move(vOldBinds);
				{
					auto tGroupsLock = F::Groups.LockEditable();
					F::Groups.m_vGroups = std::move(vOldGroups);
				}
			for (auto& fRestore : vRestore)
				fRestore();
			m_sCurrentConfig = sOldCurrentConfig;
			m_sCurrentVisuals = sOldCurrentVisuals;
			F::Binds.SetVars(nullptr, nullptr, false);
		}
		SDK::Output("unibox", "Load config failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
		return false;
	}

	return true;
}

template <class T>
static inline void SaveMiscMain(ConfigVar<T>* pVar, boost::property_tree::ptree& tTree)
{
	F::Configs.SaveJson(tTree, pVar->Name(), pVar->Map[DEFAULT_BIND]);
}

template <class T>
static inline void LoadMiscMain(ConfigVar<T>* pVar, boost::property_tree::ptree& tTree)
{
	F::Configs.LoadJson(tTree, pVar->Name(), pVar, DEFAULT_BIND);
}

bool CConfigs::SaveVisual(const std::string& sConfigName, bool bNotify)
{
	const std::filesystem::path tPath = GetConfigFilePath(m_sVisualsPath, sConfigName, m_sConfigExtension);
	if (tPath.empty())
		return false;

	try
	{
		std::scoped_lock lock(F::Binds.m_mMutex);
		boost::property_tree::ptree tWrite;

		{
			boost::property_tree::ptree tSub;
			bool bNoSave = !(GetAsyncKeyState(VK_SHIFT) & 0x8000);
			for (auto& pBase : G::Vars())
			{
				if (!(pBase->m_iFlags & VISUAL) || bNoSave && pBase->m_iFlags & NOSAVE)
					continue;

				VisitVar(pBase, [&tSub](auto* pVar) { SaveMiscMain(pVar, tSub); });
			}
			tWrite.put_child("Vars", tSub);
		}

		SaveGroups(tWrite);

		WriteJson(tPath, tWrite);
		m_sCurrentVisuals = sConfigName;
		SaveState();

		if (bNotify)
			SDK::Output("unibox", std::format("Visual config {} saved", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		SDK::Output("unibox", "Save visuals failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
		return false;
	}
	return true;
}

bool CConfigs::LoadVisual(const std::string& sConfigName, bool bNotify)
{
	LoadingScope_t tLoading(m_bVisualsLoading);
	const std::filesystem::path tPath = GetConfigFilePath(m_sVisualsPath, sConfigName, m_sConfigExtension);
	if (tPath.empty())
		return false;

	std::vector<Group_t> vOldGroups;
	ConfigMapRestore vRestore;
	const std::string sOldCurrentVisuals = m_sCurrentVisuals;
	bool bTransaction = false;
	try
	{
		std::scoped_lock lock(F::Binds.m_mMutex);
		if (!std::filesystem::exists(tPath))
			return false;

		boost::property_tree::ptree tRead;
		read_json(tPath.string(), tRead);
			{
				auto tGroupsLock = F::Groups.LockEditable();
				vOldGroups = F::Groups.m_vGroups;
			}
		vRestore = CaptureConfigMaps();
		bTransaction = true;

			{
				auto tGroupsLock = F::Groups.LockEditable();
				F::Groups.m_vGroups.clear();
			}
			LoadGroups(tRead);

		if (auto tSub = tRead.get_child_optional("Vars");
			tSub || (tSub = tRead))
		{
			bool bNoSave = !(GetAsyncKeyState(VK_SHIFT) & 0x8000);
			for (auto& pBase : G::Vars())
			{
				if (!(pBase->m_iFlags & VISUAL) || bNoSave && pBase->m_iFlags & NOSAVE)
					continue;

				VisitVar(pBase, [&tSub](auto* pVar) { LoadMiscMain(pVar, *tSub); });
			}
		}
		else
			SDK::Output("unibox", "Config vars not found", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);

		F::Binds.SetVars(nullptr, nullptr, false);

		m_sCurrentVisuals = sConfigName;
		SaveState();
		if (bNotify)
			SDK::Output("unibox", std::format("Visual config {} loaded", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
		bTransaction = false;
	}
	catch (...)
	{
		if (bTransaction)
		{
			std::scoped_lock lock(F::Binds.m_mMutex);
				{
					auto tGroupsLock = F::Groups.LockEditable();
					F::Groups.m_vGroups = std::move(vOldGroups);
				}
			for (auto& fRestore : vRestore)
				fRestore();
			m_sCurrentVisuals = sOldCurrentVisuals;
			F::Binds.SetVars(nullptr, nullptr, false);
		}
		SDK::Output("unibox", "Load visuals failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
		return false;
	}
	return true;
}

template <class T>
static inline void ResetMain(ConfigVar<T>* pVar)
{
	pVar->Map = { { DEFAULT_BIND, pVar->Default } };
}

static void ResetMainConfig(bool bNoSave)
{
	F::Binds.m_vBinds.clear();
	{
		auto tGroupsLock = F::Groups.LockEditable();
		F::Groups.m_vGroups.clear();
	}
	F::Groups.UpdateValues();

	for (auto& pBase : G::Vars())
	{
		if (bNoSave && pBase->m_iFlags & NOSAVE)
			continue;

		VisitVar(pBase, [](auto* pVar) { ResetMain(pVar); });
	}
}

void CConfigs::DeleteConfig(const std::string& sConfigName, bool bNotify)
{
	const std::filesystem::path tPath = GetConfigFilePath(m_sConfigPath, sConfigName, m_sConfigExtension);
	if (tPath.empty())
		return;

	try
	{
		std::filesystem::remove(tPath);
		bool bReloadFonts = false;
		bool bLoadDefault = false;
		{
			std::scoped_lock lock(F::Binds.m_mMutex);
			if (sConfigName == "default")
		{
			ResetMainConfig(false);
			F::Binds.SetVars(nullptr, nullptr, false);
			m_sCurrentConfig = "default";
			m_sCurrentVisuals.clear();
			SaveState();
				bReloadFonts = true;
		}
		else if (m_sCurrentConfig == sConfigName)
				bLoadDefault = true;
		}
		if (bReloadFonts)
			H::Fonts.Reload();
		else if (bLoadDefault)
			LoadConfig(ConfigPresets::Startup, false);

		if (bNotify)
			SDK::Output("unibox", std::format("Config {} deleted", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		SDK::Output("unibox", "Remove config failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
	}
}

void CConfigs::ResetConfig(const std::string& sConfigName, bool bNotify)
{
	if (GetConfigFilePath(m_sConfigPath, sConfigName, m_sConfigExtension).empty())
		return;

	try
	{
		{
			std::scoped_lock lock(F::Binds.m_mMutex);
				const bool bNoSave = sConfigName != "default" && !Vars::Config::LoadDebugSettings.Value && !(GetAsyncKeyState(VK_SHIFT) & 0x8000);
				ResetMainConfig(bNoSave);
				ConfigPresets::Apply(sConfigName);

				SaveConfig(sConfigName, false);
				F::Binds.SetVars(nullptr, nullptr, false);
		}
		H::Fonts.Reload();

		if (bNotify)
			SDK::Output("unibox", std::format("Config {} reset", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		SDK::Output("unibox", "Reset config failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
	}
}

void CConfigs::CreatePresets()
{
	const std::string sCurrentConfig = m_sCurrentConfig;
	const std::string sCurrentVisuals = m_sCurrentVisuals;
	std::error_code tError;
	bool bCreated = false;
	for (const char* sPreset : ConfigPresets::Names)
	{
		if (std::filesystem::exists(GetConfigFilePath(m_sConfigPath, sPreset, m_sConfigExtension), tError))
			continue;

		ResetConfig(sPreset, false);
		bCreated = true;
	}
	if (bCreated)
	{
		std::scoped_lock lock(F::Binds.m_mMutex);
		ResetMainConfig(false);
		F::Binds.SetVars(nullptr, nullptr, false);
	}

	const bool bMissing = sCurrentConfig != "default" && !std::filesystem::exists(GetConfigFilePath(m_sConfigPath, sCurrentConfig, m_sConfigExtension), tError);
	m_sCurrentConfig = bMissing ? std::string(ConfigPresets::Startup) : sCurrentConfig;
	m_sCurrentVisuals = sCurrentVisuals;
	SaveState();
}

void CConfigs::DeleteVisual(const std::string& sConfigName, bool bNotify)
{
	const std::filesystem::path tPath = GetConfigFilePath(m_sVisualsPath, sConfigName, m_sConfigExtension);
	if (tPath.empty())
		return;

	try
	{
		std::filesystem::remove(tPath);

		if (bNotify)
			SDK::Output("unibox", std::format("Visual config {} deleted", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		SDK::Output("unibox", "Remove visuals failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
	}
}

void CConfigs::ResetVisual(const std::string& sConfigName, bool bNotify)
{
	if (GetConfigFilePath(m_sVisualsPath, sConfigName, m_sConfigExtension).empty())
		return;

	try
	{
		std::scoped_lock lock(F::Binds.m_mMutex);
		{
			auto tGroupsLock = F::Groups.LockEditable();
			F::Groups.m_vGroups.clear();
		}
			F::Groups.UpdateValues();

		bool bNoSave = !(GetAsyncKeyState(VK_SHIFT) & 0x8000);
		for (auto& pBase : G::Vars())
		{
			if (!(pBase->m_iFlags & VISUAL) || bNoSave && pBase->m_iFlags & NOSAVE)
				continue;

			VisitVar(pBase, [](auto* pVar) { ResetMain(pVar); });
		}

		SaveVisual(sConfigName, false);
		F::Binds.SetVars(nullptr, nullptr, false);

		if (bNotify)
			SDK::Output("unibox", std::format("Visual config {} reset", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		SDK::Output("unibox", "Reset visuals failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
	}
}

bool CConfigs::SaveSkins(const std::string& sConfigName, bool bNotify)
{
	const std::filesystem::path tPath = GetConfigFilePath(m_sSkinsPath, sConfigName, m_sConfigExtension);
	if (tPath.empty())
		return false;

	try
	{
		boost::property_tree::ptree tWrite;
		SaveSkinChanger(tWrite);
		WriteJson(tPath, tWrite);
		m_sCurrentSkins = sConfigName;
		SaveState();
		if (bNotify)
			SDK::Output("unibox", std::format("Skin config {} saved", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		SDK::Output("unibox", "Save skins failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
		return false;
	}
	return true;
}

bool CConfigs::LoadSkins(const std::string& sConfigName, bool bNotify)
{
	LoadingScope_t tLoading(m_bSkinsLoading);
	const std::filesystem::path tPath = GetConfigFilePath(m_sSkinsPath, sConfigName, m_sConfigExtension);
	if (tPath.empty())
		return false;

	auto mOldSkins = F::SkinChanger.GetSkins();
	auto tOldBackpack = F::SkinChanger.GetBackpack();
	auto mOldLoadout = F::SkinChanger.GetLoadout();
	const std::string sOldCurrentSkins = m_sCurrentSkins;
	bool bTransaction = false;
	try
	{
		if (!std::filesystem::exists(tPath))
			return false;

		boost::property_tree::ptree tRead;
		read_json(tPath.string(), tRead);
		bTransaction = true;

		LoadSkinChanger(tRead);

		m_sCurrentSkins = sConfigName;
		SaveState();
		if (bNotify)
			SDK::Output("unibox", std::format("Skin config {} loaded", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
		bTransaction = false;
	}
	catch (...)
	{
		if (bTransaction)
		{
			F::SkinChanger.SetSkins(std::move(mOldSkins));
			F::SkinChanger.SetBackpack(std::move(tOldBackpack));
			F::SkinChanger.SetLoadout(std::move(mOldLoadout));
			m_sCurrentSkins = sOldCurrentSkins;
		}
		SDK::Output("unibox", "Load skins failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
		return false;
	}
	return true;
}

void CConfigs::DeleteSkins(const std::string& sConfigName, bool bNotify)
{
	const std::filesystem::path tPath = GetConfigFilePath(m_sSkinsPath, sConfigName, m_sConfigExtension);
	if (tPath.empty())
		return;

	try
	{
		std::filesystem::remove(tPath);

		if (bNotify)
			SDK::Output("unibox", std::format("Skin config {} deleted", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		SDK::Output("unibox", "Remove skins failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
	}
}

void CConfigs::ResetSkins(const std::string& sConfigName, bool bNotify)
{
	if (GetConfigFilePath(m_sSkinsPath, sConfigName, m_sConfigExtension).empty())
		return;

	try
	{
		F::SkinChanger.SetSkins({});
		F::SkinChanger.ClearBackpack();
		F::SkinChanger.SetLoadout({});

		SaveSkins(sConfigName, false);

		if (bNotify)
			SDK::Output("unibox", std::format("Skin config {} reset", sConfigName).c_str(), INFO_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_INFO);
	}
	catch (...)
	{
		SDK::Output("unibox", "Reset skins failed", ERROR_COLOR, OUTPUT_CONSOLE | OUTPUT_TOAST | OUTPUT_MENU | OUTPUT_DEBUG, ICON_MD_CANCEL);
	}
}
