#pragma once
#include "../../SDK/SDK.h"

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <atomic>
#include <filesystem>

class CConfigs
{
public:
	CConfigs();

	void CreatePresets();
	bool SaveConfig(const std::string& sConfigName, bool bNotify = true);
	bool LoadConfig(const std::string& sConfigName, bool bNotify = true);
	void DeleteConfig(const std::string& sConfigName, bool bNotify = true);
	void ResetConfig(const std::string& sConfigName, bool bNotify = true);
	bool SaveVisual(const std::string& sConfigName, bool bNotify = true);
	bool LoadVisual(const std::string& sConfigName, bool bNotify = true);
	void DeleteVisual(const std::string& sConfigName, bool bNotify = true);
	void ResetVisual(const std::string& sConfigName, bool bNotify = true);
	bool SaveSkins(const std::string& sConfigName, bool bNotify = true);
	bool LoadSkins(const std::string& sConfigName, bool bNotify = true);
	void DeleteSkins(const std::string& sConfigName, bool bNotify = true);
	void ResetSkins(const std::string& sConfigName, bool bNotify = true);

	template <class T> void SaveJson(boost::property_tree::ptree& t, const std::string& s, const T& v);
	template <class T> void LoadJson(const boost::property_tree::ptree& t, const std::string& s, T& v);
	template <class T> void LoadJson(const boost::property_tree::ptree& t, const std::string& s, ConfigVar<T>* c, int i);
	void WriteJson(const std::filesystem::path& tPath, const boost::property_tree::ptree& tTree) const;
	void WriteJson(const std::filesystem::path& tPath, const std::string& sJson) const;

	std::string m_sCurrentConfig = "default";
	std::string m_sCurrentVisuals = "default";
	std::string m_sCurrentSkins = "default";
	std::string m_sConfigPath;
	std::string m_sVisualsPath;
	std::string m_sSkinsPath;
	std::string m_sCorePath;
	std::string m_sMaterialsPath;
	std::string m_sStatePath;
	const std::string m_sConfigExtension = ".json";
	std::atomic_bool m_bConfigLoading = false;
	std::atomic_bool m_bVisualsLoading = false;
	std::atomic_bool m_bSkinsLoading = false;

private:
	void LoadState();
	void SaveState() const;
};

ADD_FEATURE(CConfigs, Configs);
