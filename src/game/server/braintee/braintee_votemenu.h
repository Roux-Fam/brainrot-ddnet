#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_VOTEMENU_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_VOTEMENU_H

#include <engine/shared/protocol.h>

#include <base/str.h>

#include <array>
#include <cstdint>
#include <vector>

class CGameContext;
struct CNetMsg_Cl_CallVote;

enum EBrainTeeVotePage
{
	PAGE_MAIN = 0,
	PAGE_SETTINGS,
	PAGE_SHOP,
	PAGE_INVENTORY,
	PAGE_REBIRTH,
	PAGE_ADMIN,
	NUM_BRAINTEE_VOTE_PAGES,
};

enum EBrainTeeShopSubPage
{
	SUB_SHOP_MENU = -1,
	SUB_SHOP_BASE = 0,
	SUB_SHOP_WEAPONS,
	SUB_SHOP_MISC,
	SUB_SHOP_HAMMER,
	SUB_SHOP_HAMMER_CRIT,
	SUB_SHOP_BASE_SHOTGUN,
	SUB_SHOP_BASE_GRENADE,
	SUB_SHOP_BASE_LASER,
	SUB_SHOP_BASE_INVISIBLE,
	SUB_SHOP_HAMMER_STRENGTH,
	SUB_SHOP_HAMMER_CRIT_CHANCE,
	SUB_SHOP_HAMMER_CRIT_POWER,
	SUB_SHOP_WEAPON_VACUUM,
	SUB_SHOP_WEAPON_SWAPPER,
	SUB_SHOP_WEAPON_HELI,
	SUB_SHOP_WEAPON_GORGONE,
	SUB_SHOP_WEAPON_BURBULATOR,
	SUB_SHOP_MISC_TRANSFER,
	SUB_SHOP_DONATE,
	SUB_SHOP_DONATE_VIP_SERVER,
	SUB_SHOP_DONATE_VIP,
	SUB_SHOP_DONATE_LUCK,
	SUB_SHOP_DONATE_MODERATOR,
	SUB_SHOP_DONATE_DOOR_KEY,
	SUB_SHOP_DONATE_UNJAIL,
};

enum class EBrainTeeVotePrefix
{
	NONE = 0,
	ARROWHEAD,
	LINE,
};

class CBrainTeeVoteMenu
{
	class CClientData
	{
	public:
		int m_Page = PAGE_MAIN;
		int m_ShopSubPage = SUB_SHOP_MENU;
		bool m_LoggedIn = false;
		int64_t m_Balance = 0;
		int m_Rebirths = 0;
		bool m_RebirthConfirm = false;
		int m_BaseTimerUpgradeLevel = 0;
		int m_HammerStrengthUpgradeLevel = 0;
		int m_HammerCritChanceUpgradeLevel = 0;
		int m_HammerCritPowerUpgradeLevel = 0;
		bool m_BaseShotgunPurchased = false;
		bool m_BaseGrenadePurchased = false;
		bool m_BaseLaserPurchased = false;
		int m_BaseShotgunUses = 0;
		int m_BaseGrenadeUses = 0;
		int m_BaseLaserUses = 0;
		bool m_BaseShotgunEnabled = true;
		bool m_BaseGrenadeEnabled = true;
		bool m_BaseLaserEnabled = true;
		int64_t m_WeaponVacuumUntil = 0;
		int64_t m_WeaponSwapperUntil = 0;
		int64_t m_WeaponHeliUntil = 0;
		int64_t m_WeaponGorgoneUntil = 0;
		int64_t m_WeaponTelekinesisUntil = 0;
		int64_t m_WeaponBurbulatorUntil = 0;
		bool m_WeaponVacuumEnabled = true;
		bool m_WeaponSwapperEnabled = true;
		bool m_WeaponHeliEnabled = true;
		bool m_WeaponGorgoneEnabled = true;
		bool m_WeaponTelekinesisEnabled = true;
		bool m_WeaponBurbulatorEnabled = true;
		int m_SelectedBrainTeeSlot = -1;
		int m_RespawnMode = 0;
		bool m_AutoLogin = false;
		bool m_DoorTokenEnabled = false;
		bool m_Vanish = false;
		bool m_WasInMenu = false;
		bool m_ShowServerInfo = false;
		int m_LastRefreshTick = 0;
	};

	CGameContext *m_pGameContext = nullptr;
	std::array<char[64], NUM_BRAINTEE_VOTE_PAGES> m_aPages;
	CClientData m_aClientData[MAX_CLIENTS];
	std::vector<std::string> m_vDescriptions;

	bool IsOption(const char *pDesc, const char *pWantedOption) const { return !str_comp(pDesc, pWantedOption); }
	bool IsOptionWithSuffix(const char *pDesc, const char *pWantedOption) const { return str_startswith(pDesc, pWantedOption) != 0; }

	void AddVoteImpl(const char *pDesc);
	void AddVoteText(const char *pDesc, EBrainTeeVotePrefix Prefix = EBrainTeeVotePrefix::NONE);
	void AddVoteSeparator() { m_vDescriptions.emplace_back(" "); }
	void AddVoteSubheader(const char *pDesc);
	void AddVoteCheckBox(const char *pDesc, bool Checked);

	void SendVotes(int ClientId, const std::vector<std::string> &vDescriptions);

	void PrepareMainMenu(int ClientId);
	void PrepareServerInfo(int ClientId);
	void PrepareSettings(int ClientId);
	void PrepareShop(int ClientId);
	void PrepareInventory(int ClientId);
	void PrepareRebirth(int ClientId);
	void PrepareAdmin(int ClientId);

	bool IsPageAllowed(int ClientId, int Page) const;
	void UpdatePages(int ClientId);

public:
	void Init(CGameContext *pGameContext);

	int GetPage(int ClientId) const;
	int GetShopSubPage(int ClientId) const;
	void SetPage(int ClientId, int Page);
	void SetShopSubPage(int ClientId, int SubPage);

	void PrepareVoteOptions(int ClientId);

	bool OnCallVote(const CNetMsg_Cl_CallVote *pMsg, int ClientId);
	bool IsCustomVoteOption(const CNetMsg_Cl_CallVote *pMsg, int ClientId);

	void OnClientDrop(int ClientId);
	void OnTick();
};

#endif
