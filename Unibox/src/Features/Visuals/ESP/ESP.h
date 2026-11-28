#pragma once
#include "../../../SDK/SDK.h"
#include "../../ImGui/IndicatorCache.h"

struct ImDrawList;
void InvalidateESPIconTextures();
const char* GetClassIconTexture(int iClassNum);
#ifndef TEXTMODE
void PrepareIconTexture(const std::string& sTexture);
bool DecodeMaterialBgra(const std::string& sMaterialPath, std::vector<byte>& oBgra, int& oW, int& oH);
IDirect3DTexture9* GetIconTexture(const std::string& sTexture);
void PrecacheESPIcons();
#endif

enum class EESPBar
{
	None,
	Health,
	Uber
};

struct Text_t
{
	int m_iMode = ALIGN_TOP;
	std::string m_sText = "";
	Color_t m_tColor = {};
	Color_t m_tOutline = {};
	byte m_ucBackgroundAlpha = 0;
	EESPBar m_eAttachBar = EESPBar::None;
	Color_t m_tBackground = { 255, 255, 255, 0 };

	mutable const void* m_pCachedFont = nullptr;
	mutable float m_flCachedFontSize = 0.f;
	mutable float m_flCachedWidth = 0.f;
	mutable float m_flCachedHeight = 0.f;
};

struct Bar_t
{
	int m_iMode = ALIGN_TOP;
	float m_flPercent = 1.f;
	Color_t m_tColor = {};
	Color_t m_tColorEnd = { 255, 255, 255, 0 };
	Color_t m_tOverfill = {};
	Color_t m_tBackground = Color_t(0, 0, 0, 0);
	Color_t m_tDamage = Color_t(235, 70, 70, 160);
	bool m_bSmooth = false;
	bool m_bGradient = false;
	EESPBar m_eType = EESPBar::None;
};

enum class EESPBadge
{
	None,
	Class,
	Weapon
};

struct Badge_t
{
	EESPBadge m_eType = EESPBadge::None;
	int m_iMode = ALIGN_TOP;
	std::string m_sTexture = "";
	Color_t m_tColor = {};
	float m_flW = 0.f, m_flH = 0.f;
	float m_flU0 = 0.f, m_flV0 = 0.f, m_flU1 = 1.f, m_flV1 = 1.f;
};

struct EntityCache_t
{
	float m_flAlpha = 1.f;
	std::vector<Text_t> m_vText = {};
	Color_t m_tBoxColor = {};
	Color_t m_tBoneColor = {};
	bool m_bBox = false;
	int m_iBoxStyle = 0;
};

struct BuildingCache_t : EntityCache_t
{
	std::vector<Bar_t> m_vBars = {};
	float m_flHealth = 1.f;
};

struct PlayerCache_t : BuildingCache_t
{
	bool m_bBones = false;
	int m_iClassIcon = 0;
	int m_iClassIconMode = ALIGN_TOP;
	CHudTexture* m_pWeaponIcon = nullptr;
	int m_iWeaponIconMode = ALIGN_BOTTOM;
	std::vector<Badge_t> m_vBadges = {};
};

struct ESPDrawEntity_t
{
	const void* m_pKey = nullptr;

	float m_flX = 0.f, m_flY = 0.f, m_flW = 0.f, m_flH = 0.f;

	std::shared_ptr<const PlayerCache_t> m_pContent = {};
	std::vector<std::pair<Vec2, Vec2>> m_vBones = {};
};

struct ESPDrawCache_t
{
	std::vector<ESPDrawEntity_t> m_vPlayers = {};
	std::vector<ESPDrawEntity_t> m_vBuildings = {};
	std::vector<ESPDrawEntity_t> m_vWorld = {};
};

struct ESPAnim_t
{
	float m_flAppear = 0.f;
	float m_flHealthGhost = -1.f;
	std::vector<float> m_vBars = {};
	float m_flLastSeen = 0.f;
};

struct ESPMotion_t
{
	Vec3 m_vPos = {};
	Vec3 m_vVelocity = {};
	Vec3 m_vMins = {};
	Vec3 m_vMaxs = {};
	double m_dTime = 0.0;
};

class CESP
{
private:
	void DrawEntities(ImDrawList* pDrawList, const std::vector<ESPDrawEntity_t>& vEntities, bool bPlayers);

	bool GetDrawBounds(CBaseEntity* pEntity, bool bSmooth, double dNow, Vec3& vOffset, float& x, float& y, float& w, float& h);
	void CacheBones(CTFPlayer* pPlayer, const Vec3& vOffset, ESPDrawEntity_t& tOut);

	ESPAnim_t& GetAnim(const void* pKey);
	void CleanupAnims();

	std::unordered_map<CBaseEntity*, std::shared_ptr<PlayerCache_t>> m_mPlayerCache = {};
	std::unordered_map<CBaseEntity*, std::shared_ptr<PlayerCache_t>> m_mBuildingCache = {};
	std::unordered_map<CBaseEntity*, std::shared_ptr<PlayerCache_t>> m_mEntityCache = {};

	CIndicatorCache<ESPDrawCache_t> m_tDrawCache = {};
	std::unordered_map<const void*, ESPAnim_t> m_mAnims = {};
	float m_flAnimTime = 0.f;
	std::unordered_map<CBaseEntity*, ESPMotion_t> m_mMotion = {};
	int m_iLastStoreTick = -1;
	double m_dLastStoreTime = 0.0;
	bool m_bLastCacheEmpty = true;

public:
	void Store(CTFPlayer* pLocal);
	void CacheDrawInfo(CTFPlayer* pLocal);
	void Draw(ImDrawList* pDrawList);
};

ADD_FEATURE(CESP, ESP);
