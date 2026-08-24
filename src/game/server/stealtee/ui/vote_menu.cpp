#include <game/server/stealtee/ui/vote_menu.h>

#include <game/server/stealtee/accounts/account.h>
#include <game/server/stealtee/core/debug.h>
#include <game/server/stealtee/core/definition.h>
#include <game/server/stealtee/core/stealtee.h>

#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <game/server/gamecontext.h>
#include <game/server/entities/character.h>
#include <game/server/player.h>
#include <game/voting.h>

#include <base/str.h>
#include <base/time.h>

#include <algorithm>

static const char *SETTINGS_AUTO_LOGIN = "Автовход";
static const char *SETTINGS_RESPAWN_BASE = "Респавн на базе";
static const char *SETTINGS_LOGOUT = "Выйти из аккаунта";

static const char *SHOP_BASE_PAGE = "База";
static const char *SHOP_WEAPONS_PAGE = "Оружия";
static const char *SHOP_MISC_PAGE = "Прочее";
static const char *SHOP_BASE_SHOTGUN_PAGE = "Дробовик";
static const char *SHOP_BASE_GRENADE_PAGE = "Гранатомёт";
static const char *SHOP_BASE_LASER_PAGE = "Лазер";
static const char *SHOP_BASE_INVISIBLE_PAGE = "Инвизибл";
static const char *SHOP_TRANSFER_PAGE = "Перенос StealTee";
static const char *SHOP_HAMMER_PAGE = "Хаммер";
static const char *SHOP_HAMMER_CRIT_PAGE = "Хаммер-крит";
static const char *SHOP_HAMMER_STRENGTH_PAGE = "Пассивная сила хаммера";
static const char *SHOP_HAMMER_CRIT_CHANCE_PAGE = "Шанс крита хаммера";
static const char *SHOP_HAMMER_CRIT_POWER_PAGE = "Сила крита хаммера";
static const char *SHOP_WEAPON_VACUUM_PAGE = "Пылесос";
static const char *SHOP_WEAPON_SWAPPER_PAGE = "Сваппер";
static const char *SHOP_WEAPON_HELI_PAGE = "Вертолётик";
static const char *SHOP_WEAPON_GORGONE_PAGE = "Горгона";
static const char *SHOP_WEAPON_BURBULATOR_PAGE = "Бурбулятор";
static const char *SHOP_DONATE_PAGE = "Донат";
static const char *SHOP_DONATE_VIP_SERVER_PAGE = "ВИП СЕРВЕР";
static const char *SHOP_DONATE_VIP_PAGE = "VIP";
static const char *SHOP_DONATE_LUCK_PAGE = "Удача";
static const char *SHOP_DONATE_MODERATOR_PAGE = "Модерка";
static const char *SHOP_DONATE_DOOR_KEY_PAGE = "Door Key";
static const char *SHOP_DONATE_UNJAIL_PAGE = "Разджейл";
static const char *SHOP_DONATE_BUY_MODERATOR = "Купить модерку - 500 DDubles";
static const char *SHOP_DONATE_BUY_DOOR_KEY = "Купить Door Key - 50 DDubles";
static const char *SHOP_DONATE_BUY_VIP = "Купить VIP на 30 дней - 200 DDubles";
static const char *SHOP_DONATE_BUY_UNJAIL = "Купить разджейл - 100 DDubles";
static const char *SHOP_DONATE_BUY_LUCK_X2 = "Купить удачу x2 - 25 DDubles";
static const char *SHOP_DONATE_BUY_LUCK_X3 = "Улучшить удачу до x3 - 25 DDubles";
static const char *SHOP_DONATE_BUY_LUCK_X4 = "Улучшить удачу до x4 - 25 DDubles";
static const char *SHOP_DONATE_BUY_LUCK_X5 = "Улучшить удачу до x5 - 25 DDubles";
static const char *SHOP_DONATE_BUY_LUCK_X6 = "Улучшить удачу до x6 - 25 DDubles";
static const char *SHOP_BUY = "Купить";
static const char *INVENTORY_BASE_SHOTGUN = "Дробовик";
static const char *INVENTORY_BASE_GRENADE = "Гранатомёт";
static const char *INVENTORY_BASE_LASER = "Лазер";
static const char *INVENTORY_WEAPON_VACUUM = "Пылесос";
static const char *INVENTORY_WEAPON_SWAPPER = "Сваппер";
static const char *INVENTORY_WEAPON_HELI = "Вертолётик";
static const char *INVENTORY_WEAPON_GORGONE = "Горгона";
static const char *INVENTORY_WEAPON_BURBULATOR = "Бурбулятор";
static const char *INVENTORY_WEAPON_TELEKINESIS = "Телекинез";
static const char *INVENTORY_DOOR_KEY = "Door Key";
static const char *INVENTORY_HAMMER_CRIT = "Хаммер-крит";
static const char *INVENTORY_HAMMER_STRENGTH = "Пассивная сила хаммера";
static const char *INVENTORY_RENEW_HAMMER_CRIT = "Продлить хаммер-крит - 7k";
static const char *INVENTORY_RENEW_HAMMER_STRENGTH = "Продлить пассивный хаммер - 2k";

static const char *ADMIN_VANISH = "Vanish";
static const char *ADMIN_TELEKINESIS = "Telekinesis";
static const char *ADMIN_NO_CUSTOM_WEAPON_COOLDOWN = "No custom weapon cooldown";
static const char *ADMIN_ALL_CUSTOM_WEAPONS = "Выдать все кастомные оружия";
static const char *ADMIN_VACUUM = "Vacuum";
static const char *ADMIN_SWAPPER = "Swap Hammer";
static const char *ADMIN_HELI = "Helicopter";
static const char *ADMIN_GORGONE = "Gorgone";
static const char *MAIN_MENU_PAGE = "Главное меню";
static const char *SERVER_INFO_PAGE = "Инфо сервера";
static const char *REBIRTH_RESET_ALL = "Сбрасывает всё";
static const char *REBIRTH_BUY = "Переродиться";
static const char *BACKPAGE = "Назад";

static const char *SkipVoteMenuPrefixes(const char *pDesc)
{
	if(!pDesc)
		return nullptr;

	static const char *const s_apPrefixes[] = {"* ", "- ", "> ", "| "};
	for(const char *pPrefix : s_apPrefixes)
	{
		if(str_startswith(pDesc, pPrefix))
			return pDesc + str_length(pPrefix);
	}

	if(str_startswith(pDesc, "--- "))
	{
		const char *pEnd = str_find(pDesc + 4, " ---");
		if(pEnd)
			return nullptr;
	}

	if(pDesc[0] == '|')
		return nullptr;

	return pDesc;
}

static bool VoteOptionMatches(const char *pVote, const char *pOption)
{
	if(!pVote || !pOption)
		return false;
	if(str_comp(pVote, pOption) == 0)
		return true;
	return str_endswith(pVote, pOption) != nullptr;
}

static void FormatCompactBalance(int64_t Balance, char *pBuf, int BufSize)
{
	const bool Negative = Balance < 0;
	const uint64_t AbsBalance = Negative ?
		(uint64_t)(-(Balance + 1)) + 1 :
		(uint64_t)Balance;
	if(AbsBalance < 1000000)
	{
		str_format(pBuf, BufSize, "%lld", (long long)Balance);
		return;
	}

	static const char *const s_apSuffixes[] = {"M", "B", "T"};
	uint64_t Divisor = 1000000;
	int Suffix = 0;
	while(Suffix < 2 && AbsBalance >= Divisor * 1000)
	{
		Divisor *= 1000;
		Suffix++;
	}

	const uint64_t Whole = AbsBalance / Divisor;
	const uint64_t Tenths = (AbsBalance % Divisor) * 10 / Divisor;
	if(Whole >= 100 || Tenths == 0)
		str_format(pBuf, BufSize, "%s%llu%s", Negative ? "-" : "", (unsigned long long)Whole, s_apSuffixes[Suffix]);
	else
		str_format(pBuf, BufSize, "%s%llu.%llu%s", Negative ? "-" : "", (unsigned long long)Whole, (unsigned long long)Tenths, s_apSuffixes[Suffix]);
}

static void FormatRemainingTime(int64_t Until, char *pBuf, int BufSize)
{
	const int64_t Left = Until - time_timestamp();
	if(Left <= 0)
	{
		str_copy(pBuf, "0s", BufSize);
		return;
	}

	const int64_t Days = Left / (24 * 60 * 60);
	const int64_t Hours = (Left / (60 * 60)) % 24;
	const int64_t Minutes = (Left / 60) % 60;
	const int64_t Seconds = Left % 60;
	if(Days > 0)
		str_format(pBuf, BufSize, "%lldd %lldh", (long long)Days, (long long)Hours);
	else if(Hours > 0)
		str_format(pBuf, BufSize, "%lldh %lldm", (long long)Hours, (long long)Minutes);
	else if(Minutes > 0)
		str_format(pBuf, BufSize, "%lldm %llds", (long long)Minutes, (long long)Seconds);
	else
		str_format(pBuf, BufSize, "%llds", (long long)Seconds);
}
static const char *MutationName(EStealTeeMutation Mutation)
{
	switch(Mutation)
	{
	case EStealTeeMutation::RAINBOW: return "Радужная";
	case EStealTeeMutation::RADIATION: return "Радиация";
	case EStealTeeMutation::FIRE: return "Огненная";
	case EStealTeeMutation::NONE:
	default: return "Нет";
	}
}

void CStealTeeVoteMenu::Init(CGameContext *pGameContext)
{
	StealTeeDbg("VoteMenu Init");
	m_pGameContext = pGameContext;
	str_copy(m_aPages[PAGE_MAIN], "Главное меню");
	str_copy(m_aPages[PAGE_SETTINGS], "Настройки");
	str_copy(m_aPages[PAGE_SHOP], "Магазин");
	str_copy(m_aPages[PAGE_INVENTORY], "Инвентарь");
	str_copy(m_aPages[PAGE_REBIRTH], "Перерождение");
	str_copy(m_aPages[PAGE_ADMIN], "Админ");
}

int CStealTeeVoteMenu::GetPage(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return PAGE_MAIN;
	return m_aClientData[ClientId].m_Page;
}

int CStealTeeVoteMenu::GetShopSubPage(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return SUB_SHOP_MENU;
	return m_aClientData[ClientId].m_ShopSubPage;
}

void CStealTeeVoteMenu::SetPage(int ClientId, int Page)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || Page < 0 || Page >= NUM_STEALTEE_VOTE_PAGES)
		return;
	StealTeeDbg("VoteMenu SetPage: client %d %d -> %d", ClientId, m_aClientData[ClientId].m_Page, Page);
	m_aClientData[ClientId].m_Page = Page;
	if(Page != PAGE_MAIN)
		m_aClientData[ClientId].m_ShowServerInfo = false;
	if(Page != PAGE_INVENTORY)
		m_aClientData[ClientId].m_SelectedStealTeeSlot = -1;
	if(Page != PAGE_REBIRTH)
		m_aClientData[ClientId].m_RebirthConfirm = false;
}

void CStealTeeVoteMenu::SetShopSubPage(int ClientId, int SubPage)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	StealTeeDbg("VoteMenu SetShopSubPage: client %d %d -> %d", ClientId, m_aClientData[ClientId].m_ShopSubPage, SubPage);
	m_aClientData[ClientId].m_ShopSubPage = SubPage;
}

bool CStealTeeVoteMenu::IsPageAllowed(int ClientId, int Page) const
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	if(m_pGameContext->Server()->ClientSlotEmpty(ClientId) || !m_pGameContext->m_apPlayers[ClientId])
		return false;
	if(Page < 0 || Page >= NUM_STEALTEE_VOTE_PAGES)
		return false;

	if(Page == PAGE_MAIN || Page == PAGE_SETTINGS)
		return true;

	const bool IsVanished = m_pGameContext->StealTeeManager()->Accounts()->IsVanished(ClientId);
	if(Page == PAGE_SHOP || Page == PAGE_INVENTORY || Page == PAGE_REBIRTH)
		return !IsVanished;

	if(Page == PAGE_ADMIN && m_pGameContext->Server()->GetAuthedState(ClientId) >= AUTHED_MOD)
		return true;

	return false;
}

void CStealTeeVoteMenu::AddVoteImpl(const char *pDesc)
{
	m_vDescriptions.emplace_back(pDesc);
}

void CStealTeeVoteMenu::AddVoteText(const char *pDesc, EStealTeeVotePrefix Prefix)
{
	const char *pPrefixes[] = {"", "> ", "| "};

	if((int)Prefix <= (int)EStealTeeVotePrefix::NONE || (int)Prefix > (int)EStealTeeVotePrefix::LINE)
	{
		AddVoteImpl(pDesc);
		return;
	}

	char aBuf[VOTE_DESC_LENGTH];
	str_format(aBuf, sizeof(aBuf), "%s%s", pPrefixes[(int)Prefix], pDesc);
	AddVoteImpl(aBuf);
}

void CStealTeeVoteMenu::AddVoteSubheader(const char *pDesc)
{
	char aBuf[VOTE_DESC_LENGTH];
	str_format(aBuf, sizeof(aBuf), "--- %s ---", pDesc);
	AddVoteText(aBuf);
}

void CStealTeeVoteMenu::AddVoteCheckBox(const char *pDesc, bool Checked)
{
	char aBuf[VOTE_DESC_LENGTH];
	str_format(aBuf, sizeof(aBuf), "%s %s", Checked ? "[x]" : "[ ]", pDesc);
	AddVoteText(aBuf);
}

void CStealTeeVoteMenu::SendVotes(int ClientId, const std::vector<std::string> &vDescriptions)
{
	const int NumVotesToSend = (int)vDescriptions.size();
	int TotalVotesSent = 0;

	StealTeeDbg("VoteMenu SendVotes: client %d begin count=%d", ClientId, NumVotesToSend);
	CNetMsg_Sv_VoteOptionGroupStart StartMsg;
	m_pGameContext->Server()->SendPackMsg(&StartMsg, MSGFLAG_VITAL, ClientId);

	while(TotalVotesSent < NumVotesToSend)
	{
		const int VotesLeft = std::min(NumVotesToSend - TotalVotesSent, 15);

		CNetMsg_Sv_VoteOptionListAdd OptionMsg;
		OptionMsg.m_pDescription0 = "";
		OptionMsg.m_pDescription1 = "";
		OptionMsg.m_pDescription2 = "";
		OptionMsg.m_pDescription3 = "";
		OptionMsg.m_pDescription4 = "";
		OptionMsg.m_pDescription5 = "";
		OptionMsg.m_pDescription6 = "";
		OptionMsg.m_pDescription7 = "";
		OptionMsg.m_pDescription8 = "";
		OptionMsg.m_pDescription9 = "";
		OptionMsg.m_pDescription10 = "";
		OptionMsg.m_pDescription11 = "";
		OptionMsg.m_pDescription12 = "";
		OptionMsg.m_pDescription13 = "";
		OptionMsg.m_pDescription14 = "";

		for(int i = 0; i < VotesLeft; i++)
		{
			const char *pDesc = vDescriptions.at(TotalVotesSent + i).c_str();
			switch(i)
			{
			case 0: OptionMsg.m_pDescription0 = pDesc; break;
			case 1: OptionMsg.m_pDescription1 = pDesc; break;
			case 2: OptionMsg.m_pDescription2 = pDesc; break;
			case 3: OptionMsg.m_pDescription3 = pDesc; break;
			case 4: OptionMsg.m_pDescription4 = pDesc; break;
			case 5: OptionMsg.m_pDescription5 = pDesc; break;
			case 6: OptionMsg.m_pDescription6 = pDesc; break;
			case 7: OptionMsg.m_pDescription7 = pDesc; break;
			case 8: OptionMsg.m_pDescription8 = pDesc; break;
			case 9: OptionMsg.m_pDescription9 = pDesc; break;
			case 10: OptionMsg.m_pDescription10 = pDesc; break;
			case 11: OptionMsg.m_pDescription11 = pDesc; break;
			case 12: OptionMsg.m_pDescription12 = pDesc; break;
			case 13: OptionMsg.m_pDescription13 = pDesc; break;
			case 14: OptionMsg.m_pDescription14 = pDesc; break;
			}
		}

		OptionMsg.m_NumOptions = VotesLeft;
		StealTeeDbg("VoteMenu SendVotes: client %d sending chunk offset=%d count=%d", ClientId, TotalVotesSent, VotesLeft);
		m_pGameContext->Server()->SendPackMsg(&OptionMsg, MSGFLAG_VITAL, ClientId);
		TotalVotesSent += VotesLeft;
	}

	CNetMsg_Sv_VoteOptionGroupEnd EndMsg;
	m_pGameContext->Server()->SendPackMsg(&EndMsg, MSGFLAG_VITAL | MSGFLAG_FLUSH, ClientId);
	StealTeeDbg("VoteMenu SendVotes: client %d done", ClientId);
}

void CStealTeeVoteMenu::PrepareMainMenu(int ClientId)
{
	if(m_aClientData[ClientId].m_ShowServerInfo)
	{
		PrepareServerInfo(ClientId);
		AddVoteSeparator();
		AddVoteText(BACKPAGE, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}

	CStealTeeAccountManager *pAccounts = m_pGameContext->StealTeeManager()->Accounts();
	const SStealTeeAccount *pAcc = pAccounts->GetByClient(ClientId);
	IServer *pServer = m_pGameContext->Server();

	char aBuf[VOTE_DESC_LENGTH];
	if(!pAcc)
	{
		AddVoteText("Вы не вошли в аккаунт.");
		AddVoteSeparator();
		AddVoteText("Используйте /register <логин> <пароль>");
		AddVoteText("Используйте /login <логин> <пароль>");
		AddVoteSeparator();
	}
	else
	{
		char aBalance[32];
		FormatCompactBalance(pAcc->m_Balance, aBalance, sizeof(aBalance));

		AddVoteText("Профиль", EStealTeeVotePrefix::NONE);
		str_format(aBuf, sizeof(aBuf), "Логин: %s", pAcc->m_aLogin);
		AddVoteText(aBuf, EStealTeeVotePrefix::LINE);
		str_format(aBuf, sizeof(aBuf), "Имя: %s", pServer->ClientName(ClientId));
		AddVoteText(aBuf, EStealTeeVotePrefix::LINE);
		str_format(aBuf, sizeof(aBuf), "Баланс: %s", aBalance);
		AddVoteText(aBuf, EStealTeeVotePrefix::LINE);
		AddVoteSeparator();
	}

	for(int i = 0; i < NUM_STEALTEE_VOTE_PAGES; i++)
	{
		if(!IsPageAllowed(ClientId, i) || i == PAGE_MAIN)
			continue;

		char aPage[VOTE_DESC_LENGTH];
		str_copy(aPage, m_aPages[i]);
		AddVoteText(aPage, EStealTeeVotePrefix::ARROWHEAD);
	}
	AddVoteText(SERVER_INFO_PAGE, EStealTeeVotePrefix::ARROWHEAD);
}

void CStealTeeVoteMenu::PrepareServerInfo(int ClientId)
{
	CStealTeeManager *pManager = m_pGameContext->StealTeeManager();
	char aBuf[VOTE_DESC_LENGTH];

	AddVoteSubheader("Инфо сервера");
	char aEliteLeft[32];
	FormatRemainingTime(time_timestamp() + pManager->GuaranteedEliteSpawnSecondsLeft(), aEliteLeft, sizeof(aEliteLeft));
	str_format(aBuf, sizeof(aBuf), "Elite Tee через: %s", aEliteLeft);
	AddVoteText(aBuf);
	AddVoteSeparator();
	const int Luck = pManager->ServerLuckMultiplier();
	if(Luck > 1)
	{
		char aLeft[32];
		FormatRemainingTime(pManager->ServerLuckUntil(), aLeft, sizeof(aLeft));
		str_format(aBuf, sizeof(aBuf), "Удача: x%d", Luck);
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Таймер: %s", aLeft);
		AddVoteText(aBuf);
		AddVoteText("Редкие брейнроты чаще.");
		AddVoteText("Действует на весь сервер.");
	}
	else
	{
		AddVoteText("Удача: нет");
		AddVoteText("Купить: Донат > Удача");
	}
}

void CStealTeeVoteMenu::PrepareSettings(int ClientId)
{
	CStealTeeAccountManager *pAccounts = m_pGameContext->StealTeeManager()->Accounts();
	const SStealTeeAccount *pAcc = pAccounts->GetByClient(ClientId);

	AddVoteSubheader("настройки аккаунта");
	if(pAcc)
	{
		AddVoteCheckBox(SETTINGS_AUTO_LOGIN, pAcc->m_AutoLogin);
		AddVoteCheckBox(SETTINGS_RESPAWN_BASE, pAcc->m_RespawnMode == 1);
		AddVoteSeparator();
		AddVoteText(SETTINGS_LOGOUT);
	}
	else
	{
		AddVoteText("Войдите в аккаунт, чтобы менять настройки.");
		AddVoteSeparator();
		AddVoteText("Используйте /register и /login в чате.");
	}
}

void CStealTeeVoteMenu::PrepareShop(int ClientId)
{
	const int SubPage = GetShopSubPage(ClientId);
	CStealTeeManager *pManager = m_pGameContext->StealTeeManager();
	const bool LoggedIn = pManager->Accounts()->GetByClient(ClientId) != nullptr;

	if(SubPage == SUB_SHOP_BASE)
	{
		AddVoteSubheader("база");
		AddVoteText(SHOP_BASE_SHOTGUN_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_BASE_GRENADE_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_BASE_LASER_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_BASE_INVISIBLE_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}
	if(SubPage == SUB_SHOP_MISC)
	{
		AddVoteSubheader("Прочее");
		AddVoteText(SHOP_TRANSFER_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}
	if(SubPage == SUB_SHOP_MISC_TRANSFER)
	{
		AddVoteSubheader("StealTee transfer");
		AddVoteText("Free and always enabled.");
		AddVoteText("Carry StealTee on your head");
		AddVoteText("after logging in.");
		if(!LoggedIn)
			AddVoteText("Login to use it.");
		return;
	}
	if(SubPage == SUB_SHOP_BASE_SHOTGUN)
	{
		char aBuf[VOTE_DESC_LENGTH];
		char aCost[32];
		char aLeft[32];
		FormatCompactBalance(pManager->BaseShotgunCost(), aCost, sizeof(aCost));
		FormatRemainingTime(pManager->BaseShotgunUntil(ClientId), aLeft, sizeof(aLeft));
		AddVoteSubheader("дробовик");
		AddVoteText("Выдаётся в базе.");
		str_format(aBuf, sizeof(aBuf), "Осталось: %s", aLeft);
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Цена за 12 часов: %s", aCost);
		AddVoteText(aBuf);
		if(LoggedIn)
			AddVoteText(SHOP_BUY, EStealTeeVotePrefix::ARROWHEAD);
		else
			AddVoteText("Войдите в аккаунт, чтобы покупать.");
		return;
	}
	if(SubPage == SUB_SHOP_BASE_GRENADE)
	{
		char aBuf[VOTE_DESC_LENGTH];
		char aCost[32];
		char aLeft[32];
		FormatCompactBalance(pManager->BaseGrenadeCost(), aCost, sizeof(aCost));
		FormatRemainingTime(pManager->BaseGrenadeUntil(ClientId), aLeft, sizeof(aLeft));
		AddVoteSubheader("гранатомёт");
		AddVoteText("Выдаётся в базе.");
		str_format(aBuf, sizeof(aBuf), "Осталось: %s", aLeft);
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Цена за 12 часов: %s", aCost);
		AddVoteText(aBuf);
		if(LoggedIn)
			AddVoteText(SHOP_BUY, EStealTeeVotePrefix::ARROWHEAD);
		else
			AddVoteText("Войдите в аккаунт, чтобы покупать.");
		return;
	}
	if(SubPage == SUB_SHOP_BASE_LASER)
	{
		char aBuf[VOTE_DESC_LENGTH];
		char aCost[32];
		char aLeft[32];
		FormatCompactBalance(pManager->BaseLaserCost(), aCost, sizeof(aCost));
		FormatRemainingTime(pManager->BaseLaserUntil(ClientId), aLeft, sizeof(aLeft));
		AddVoteSubheader("лазер");
		AddVoteText("Выдаётся в базе.");
		str_format(aBuf, sizeof(aBuf), "Осталось: %s", aLeft);
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Цена за 12 часов: %s", aCost);
		AddVoteText(aBuf);
		if(LoggedIn)
			AddVoteText(SHOP_BUY, EStealTeeVotePrefix::ARROWHEAD);
		else
			AddVoteText("Войдите в аккаунт, чтобы покупать.");
		return;
	}
	if(SubPage == SUB_SHOP_HAMMER)
	{
		AddVoteSubheader("хаммер");
		AddVoteText(SHOP_HAMMER_CRIT_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_HAMMER_STRENGTH_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}
	if(SubPage == SUB_SHOP_BASE_INVISIBLE)
	{
		char aBuf[VOTE_DESC_LENGTH];
		char aCost[32];
		char aLeft[32];
		FormatCompactBalance(pManager->BaseInvisibleCost(), aCost, sizeof(aCost));
		const SStealTeeAccount *pAcc = pManager->Accounts()->GetByClient(ClientId);
		FormatRemainingTime(pAcc ? pAcc->m_BaseInvisibleUntil : 0, aLeft, sizeof(aLeft));
		AddVoteSubheader("инвизибл");
		AddVoteText("Защита от фриза в базе.");
		AddVoteText("Вне базы не работает.");
		str_format(aBuf, sizeof(aBuf), "Осталось: %s", aLeft);
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Цена за 12 часов: %s", aCost);
		AddVoteText(aBuf);
		if(LoggedIn)
			AddVoteText(SHOP_BUY, EStealTeeVotePrefix::ARROWHEAD);
		else if(!LoggedIn)
			AddVoteText("Войдите в аккаунт, чтобы покупать.");
		return;
	}
	if(SubPage == SUB_SHOP_HAMMER_CRIT)
	{
		const int ChanceLevel = pManager->HammerCritChanceUpgradeLevel(ClientId);
		const int PowerLevel = pManager->HammerCritPowerUpgradeLevel(ClientId);
		char aBuf[VOTE_DESC_LENGTH];
		char aLeft[32];
		FormatRemainingTime(pManager->HammerCritChanceUntil(ClientId), aLeft, sizeof(aLeft));
		AddVoteSubheader("хаммер-крит");
		if(ChanceLevel <= 0 && PowerLevel <= 0)
		{
			str_format(aBuf, sizeof(aBuf), "Цена покупки: %d", pManager->HammerCritPurchaseCost());
			AddVoteText(aBuf);
			if(LoggedIn)
				AddVoteText(SHOP_BUY, EStealTeeVotePrefix::ARROWHEAD);
		}
		else
		{
			str_format(aBuf, sizeof(aBuf), "Осталось: %s", aLeft);
			AddVoteText(aBuf);
			AddVoteText(SHOP_HAMMER_CRIT_CHANCE_PAGE, EStealTeeVotePrefix::ARROWHEAD);
			AddVoteText(SHOP_HAMMER_CRIT_POWER_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		}
		return;
	}
	if(SubPage == SUB_SHOP_HAMMER_STRENGTH)
	{
		const int Level = pManager->HammerStrengthUpgradeLevel(ClientId);
		const int NextLevel = Level + 1;
		const int Cost = Level == 0 ? pManager->HammerStrengthPurchaseCost() : pManager->HammerStrengthUpgradeCostForLevel(NextLevel);
		char aLeft[32];
		FormatRemainingTime(pManager->HammerStrengthUntil(ClientId), aLeft, sizeof(aLeft));

		char aBuf[VOTE_DESC_LENGTH];
		AddVoteSubheader("пассивная сила хаммера");
		str_format(aBuf, sizeof(aBuf), "Уровень: %d/%d", Level, pManager->MaxHammerUpgradeLevel());
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Сейчас: +%d%%", pManager->HammerStrengthPercentForLevel(Level));
		AddVoteText(aBuf);
		if(Level > 0)
		{
			str_format(aBuf, sizeof(aBuf), "Осталось: %s", aLeft);
			AddVoteText(aBuf);
		}
		if(Cost >= 0 && (Level == 0 || (Level < pManager->MaxHammerUpgradeLevel() && pManager->HammerStrengthUntil(ClientId) > time_timestamp())))
		{
			char aCost[32];
			FormatCompactBalance(Cost, aCost, sizeof(aCost));
			if(Level < pManager->MaxHammerUpgradeLevel())
			{
				str_format(aBuf, sizeof(aBuf), "Следующий: +%d%%", pManager->HammerStrengthPercentForLevel(NextLevel));
				AddVoteText(aBuf);
			}
			str_format(aBuf, sizeof(aBuf), "Цена: %s", aCost);
			AddVoteText(aBuf);
			if(LoggedIn)
				AddVoteText(SHOP_BUY, EStealTeeVotePrefix::ARROWHEAD);
			else
				AddVoteText("Войдите в аккаунт, чтобы покупать.");
		}
		else if(Level >= pManager->MaxHammerUpgradeLevel())
		{
			AddVoteText("Максимальный уровень достигнут.");
		}
		else
			AddVoteText("Срок закончился. Продлите улучшение в инвентаре.");
		return;
	}
	if(SubPage == SUB_SHOP_HAMMER_CRIT_CHANCE)
	{
		const int Level = pManager->HammerCritChanceUpgradeLevel(ClientId);
		const int NextLevel = Level + 1;
		const int Cost = pManager->HammerCritChanceUpgradeCostForLevel(NextLevel);
		char aBuf[VOTE_DESC_LENGTH];
		AddVoteSubheader("шанс крита хаммера");
		str_format(aBuf, sizeof(aBuf), "Уровень: %d/%d", Level, pManager->MaxHammerUpgradeLevel());
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Сейчас: %d%%", pManager->HammerCritChancePercentForLevel(Level));
		AddVoteText(aBuf);
		if(Cost >= 0 && Level < pManager->MaxHammerUpgradeLevel() && pManager->HammerCritChanceUntil(ClientId) > time_timestamp())
		{
			char aCost[32];
			FormatCompactBalance(Cost, aCost, sizeof(aCost));
			str_format(aBuf, sizeof(aBuf), "Следующий: %d%%", pManager->HammerCritChancePercentForLevel(NextLevel));
			AddVoteText(aBuf);
			str_format(aBuf, sizeof(aBuf), "Цена: %s", aCost);
			AddVoteText(aBuf);
			if(LoggedIn)
				AddVoteText(SHOP_BUY, EStealTeeVotePrefix::ARROWHEAD);
			else
				AddVoteText("Войдите в аккаунт, чтобы покупать.");
		}
		else if(Level >= pManager->MaxHammerUpgradeLevel())
		{
			AddVoteText("Максимальный уровень достигнут.");
		}
		else
			AddVoteText("Срок закончился. Продлите хаммер-крит в инвентаре.");
		return;
	}
	if(SubPage == SUB_SHOP_HAMMER_CRIT_POWER)
	{
		const int Level = pManager->HammerCritPowerUpgradeLevel(ClientId);
		const int NextLevel = Level + 1;
		const int Cost = pManager->HammerCritPowerUpgradeCostForLevel(NextLevel);
		char aBuf[VOTE_DESC_LENGTH];
		AddVoteSubheader("сила крита хаммера");
		str_format(aBuf, sizeof(aBuf), "Уровень: %d/%d", Level, pManager->MaxHammerUpgradeLevel());
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Сейчас: +%d%%", pManager->HammerCritPowerPercentForLevel(Level));
		AddVoteText(aBuf);
		if(Cost >= 0 && Level < pManager->MaxHammerUpgradeLevel() && pManager->HammerCritChanceUntil(ClientId) > time_timestamp())
		{
			char aCost[32];
			FormatCompactBalance(Cost, aCost, sizeof(aCost));
			str_format(aBuf, sizeof(aBuf), "Следующий: +%d%%", pManager->HammerCritPowerPercentForLevel(NextLevel));
			AddVoteText(aBuf);
			str_format(aBuf, sizeof(aBuf), "Цена: %s", aCost);
			AddVoteText(aBuf);
			if(LoggedIn)
				AddVoteText(SHOP_BUY, EStealTeeVotePrefix::ARROWHEAD);
			else
				AddVoteText("Войдите в аккаунт, чтобы покупать.");
		}
		else if(Level >= pManager->MaxHammerUpgradeLevel())
		{
			AddVoteText("Максимальный уровень достигнут.");
		}
		else
			AddVoteText("Срок закончился. Продлите хаммер-крит в инвентаре.");
		return;
	}
	if(SubPage == SUB_SHOP_WEAPONS)
	{
		AddVoteSubheader("оружия");
		AddVoteText(SHOP_HAMMER_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_WEAPON_VACUUM_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_WEAPON_SWAPPER_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_WEAPON_HELI_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_WEAPON_GORGONE_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_WEAPON_BURBULATOR_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}
	if(SubPage == SUB_SHOP_WEAPON_BURBULATOR)
	{
		AddVoteSubheader("??????????");
		AddVoteText("?????????? ????????? ?? ?????.");
		AddVoteText("??????? ???????? ?????????.");
		return;
	}
	if(SubPage == SUB_SHOP_WEAPON_VACUUM || SubPage == SUB_SHOP_WEAPON_SWAPPER || SubPage == SUB_SHOP_WEAPON_HELI || SubPage == SUB_SHOP_WEAPON_GORGONE)
	{
		const char *pWeapon = SubPage == SUB_SHOP_WEAPON_VACUUM ? "vacuum" :
				      SubPage == SUB_SHOP_WEAPON_SWAPPER ? "swapper" :
				      SubPage == SUB_SHOP_WEAPON_HELI ? "heli" : SubPage == SUB_SHOP_WEAPON_GORGONE ? "gorgone" : "burbulator";
		const char *pTitle = SubPage == SUB_SHOP_WEAPON_VACUUM ? "пылесос" :
				     SubPage == SUB_SHOP_WEAPON_SWAPPER ? "сваппер" :
				     SubPage == SUB_SHOP_WEAPON_HELI ? "вертолётик" : "горгона";
		char aBuf[VOTE_DESC_LENGTH];
		char aCost[32];
		char aLeft[32];
		FormatCompactBalance(pManager->CustomWeaponCost(pWeapon), aCost, sizeof(aCost));
		FormatRemainingTime(pManager->CustomWeaponUntil(ClientId, pWeapon), aLeft, sizeof(aLeft));
		AddVoteSubheader(pTitle);
		if(SubPage == SUB_SHOP_WEAPON_VACUUM)
			AddVoteText("Затягивает игроков.");
		else if(SubPage == SUB_SHOP_WEAPON_SWAPPER)
			AddVoteText("Меняет вас с целью местами.");
		else if(SubPage == SUB_SHOP_WEAPON_HELI)
			AddVoteText("Самонаводящаяся ракета.");
		else
			AddVoteText("Создаёт зону заморозки.");
		if(pManager->HasCustomWeapon(ClientId, pWeapon))
		{
			str_format(aBuf, sizeof(aBuf), "Осталось: %s", aLeft);
			AddVoteText(aBuf);
		}
		str_format(aBuf, sizeof(aBuf), "Цена (12 часов): %s", aCost);
		AddVoteText(aBuf);
		if(LoggedIn)
			AddVoteText(SHOP_BUY, EStealTeeVotePrefix::ARROWHEAD);
		else
			AddVoteText("Войдите в аккаунт, чтобы покупать оружия.");
		return;
	}
	if(SubPage == SUB_SHOP_DONATE)
	{
		const SStealTeeAccount *pAcc = pManager->Accounts()->GetByClient(ClientId);
		char aBuf[VOTE_DESC_LENGTH];
		AddVoteSubheader("Донат");
		str_format(aBuf, sizeof(aBuf), "DDubles: %d", pAcc ? pAcc->m_Rubles : 0);
		AddVoteText(aBuf);
		if(pAcc && pAcc->IsVipActive())
		{
			char aLeft[32];
			FormatRemainingTime(pAcc->m_VipUntil, aLeft, sizeof(aLeft));
			str_format(aBuf, sizeof(aBuf), "VIP активен %s", aLeft);
		}
		else
			str_copy(aBuf, "VIP: нет", sizeof(aBuf));
		AddVoteText(aBuf);
		AddVoteSeparator();
		AddVoteText("Для покупки DDubles пишите");
		AddVoteText("в Telegram @goder041202 или @larryones");
		AddVoteSeparator();
		AddVoteText(SHOP_DONATE_VIP_SERVER_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_DONATE_VIP_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_DONATE_LUCK_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_DONATE_MODERATOR_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_DONATE_DOOR_KEY_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteText(SHOP_DONATE_UNJAIL_PAGE, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}
	if(SubPage == SUB_SHOP_DONATE_VIP_SERVER)
	{
		AddVoteSubheader("ВИП СЕРВЕР");
		AddVoteText("Личный сервер StealTee");
		AddVoteText("До 6 игроков и отдельный пароль");
		AddVoteText("Вход только по IP");
		AddVoteSeparator();
		AddVoteText("Оплата рублями, не DDubles");
		AddVoteText("Для покупки напишите в Telegram:");
		AddVoteText("@goder041202 или @larryones");
		return;
	}
	if(SubPage == SUB_SHOP_DONATE_VIP)
	{
		const SStealTeeAccount *pAcc = pManager->Accounts()->GetByClient(ClientId);
		char aBuf[VOTE_DESC_LENGTH];
		AddVoteSubheader("VIP");
		str_format(aBuf, sizeof(aBuf), "DDubles: %d", pAcc ? pAcc->m_Rubles : 0);
		AddVoteText(aBuf);
		if(pAcc && pAcc->IsVipActive())
		{
			char aLeft[32];
			FormatRemainingTime(pAcc->m_VipUntil, aLeft, sizeof(aLeft));
			str_format(aBuf, sizeof(aBuf), "VIP активен %s", aLeft);
		}
		else
			str_copy(aBuf, "VIP не активен", sizeof(aBuf));
		AddVoteText(aBuf);
		AddVoteSeparator();
		AddVoteText("-----------------------------");
		AddVoteText("VIP дает:");
		AddVoteText("x2 принос денег от braintee на базе");
		AddVoteText("Оффлайн доход braintee: x0.5");
		AddVoteText("50% стоимости при продаже braintee");
		AddVoteText("+60 секунд к таймеру закрытия двери базы");
		AddVoteText("-----------------------------");
		AddVoteSeparator();
		if(pAcc && pAcc->IsVipActive())
			AddVoteText("VIP уже активен");
		else
			AddVoteText(SHOP_DONATE_BUY_VIP, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}
	if(SubPage == SUB_SHOP_DONATE_LUCK)
	{
		const SStealTeeAccount *pAcc = pManager->Accounts()->GetByClient(ClientId);
		char aBuf[VOTE_DESC_LENGTH];
		AddVoteSubheader("Удача");
		str_format(aBuf, sizeof(aBuf), "DDubles: %d", pAcc ? pAcc->m_Rubles : 0);
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Сейчас: x%d", pManager->ServerLuckMultiplier());
		AddVoteText(aBuf);
		if(pManager->ServerLuckMultiplier() > 1)
		{
			char aLeft[32];
			FormatRemainingTime(pManager->ServerLuckUntil(), aLeft, sizeof(aLeft));
			str_format(aBuf, sizeof(aBuf), "Таймер: %s", aLeft);
			AddVoteText(aBuf);
		}
		AddVoteSeparator();
		AddVoteText("Редкие брейнроты чаще.");
		AddVoteText("x2 запускает таймер на 15 минут.");
		AddVoteText("Апгрейд сохраняет текущий таймер.");
		AddVoteSeparator();
		const int CurrentLuck = pManager->ServerLuckMultiplier();
		if(CurrentLuck <= 1)
			AddVoteText(SHOP_DONATE_BUY_LUCK_X2, EStealTeeVotePrefix::ARROWHEAD);
		else if(CurrentLuck == 2)
			AddVoteText(SHOP_DONATE_BUY_LUCK_X3, EStealTeeVotePrefix::ARROWHEAD);
		else if(CurrentLuck == 3)
			AddVoteText(SHOP_DONATE_BUY_LUCK_X4, EStealTeeVotePrefix::ARROWHEAD);
		else if(CurrentLuck == 4)
			AddVoteText(SHOP_DONATE_BUY_LUCK_X5, EStealTeeVotePrefix::ARROWHEAD);
		else if(CurrentLuck == 5)
			AddVoteText(SHOP_DONATE_BUY_LUCK_X6, EStealTeeVotePrefix::ARROWHEAD);
		else
			AddVoteText("Максимальная удача x6 активна");
		return;
	}
	if(SubPage == SUB_SHOP_DONATE_MODERATOR)
	{
		const SStealTeeAccount *pAcc = pManager->Accounts()->GetByClient(ClientId);
		char aBuf[VOTE_DESC_LENGTH];
		AddVoteSubheader("Модерка");
		str_format(aBuf, sizeof(aBuf), "DDubles: %d", pAcc ? pAcc->m_Rubles : 0);
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Статус: %s", pAcc && pAcc->m_RconRole != EStealTeeAccountRole::NONE ? "уже есть доступ" : "не куплена");
		AddVoteText(aBuf);
		AddVoteSeparator();
		AddVoteText("Дает moderator-доступ к RCON.");
		AddVoteText("Команды: status, ban, unban, kick,");
		AddVoteText("mute/unmute, jail/unjail, vanish.");
		AddVoteSeparator();
		AddVoteText(SHOP_DONATE_BUY_MODERATOR, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}
	if(SubPage == SUB_SHOP_DONATE_DOOR_KEY)
	{
		const SStealTeeAccount *pAcc = pManager->Accounts()->GetByClient(ClientId);
		char aBuf[VOTE_DESC_LENGTH];
		AddVoteSubheader("Door Key");
		str_format(aBuf, sizeof(aBuf), "DDubles: %d", pAcc ? pAcc->m_Rubles : 0);
		AddVoteText(aBuf);
		str_format(aBuf, sizeof(aBuf), "Ваши Door Key: %d", pAcc ? pAcc->m_DoorTokens : 0);
		AddVoteText(aBuf);
		AddVoteSeparator();
		AddVoteText("Одноразовый ключ");
		AddVoteText("для двери базы противника.");
		AddVoteText("Цена: 50 DDubles.");
		AddVoteSeparator();
		AddVoteText(SHOP_DONATE_BUY_DOOR_KEY, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}
	if(SubPage == SUB_SHOP_DONATE_UNJAIL)
	{
		const SStealTeeAccount *pAcc = pManager->Accounts()->GetByClient(ClientId);
		char aBuf[VOTE_DESC_LENGTH];
		AddVoteSubheader("Разджейл");
		str_format(aBuf, sizeof(aBuf), "DDubles: %d", pAcc ? pAcc->m_Rubles : 0);
		AddVoteText(aBuf);
		const int64_t Until = pManager->JailUntil(ClientId);
		if(Until > time_timestamp())
		{
			char aLeft[32];
			FormatRemainingTime(Until, aLeft, sizeof(aLeft));
			str_format(aBuf, sizeof(aBuf), "До освобождения: %s", aLeft);
			AddVoteText(aBuf);
			AddVoteSeparator();
			AddVoteText(SHOP_DONATE_BUY_UNJAIL, EStealTeeVotePrefix::ARROWHEAD);
		}
		else
			AddVoteText("Вы не в jail");
		return;
	}


	AddVoteSubheader("магазин");
	AddVoteText(SHOP_BASE_PAGE, EStealTeeVotePrefix::ARROWHEAD);
	AddVoteText(SHOP_WEAPONS_PAGE, EStealTeeVotePrefix::ARROWHEAD);
	AddVoteText(SHOP_MISC_PAGE, EStealTeeVotePrefix::ARROWHEAD);
	AddVoteText(SHOP_DONATE_PAGE, EStealTeeVotePrefix::ARROWHEAD);
}

void CStealTeeVoteMenu::PrepareInventory(int ClientId)
{
	CStealTeeManager *pManager = m_pGameContext->StealTeeManager();
	const SStealTeeAccount *pAcc = pManager->Accounts()->GetByClient(ClientId);
	if(!pAcc)
	{
		AddVoteSubheader("инвентарь");
		AddVoteText("Войдите в аккаунт, чтобы пользоваться инвентарем.");
		return;
	}

	if(m_aClientData[ClientId].m_SelectedStealTeeSlot >= 0)
	{
		const int SelectedSlot = m_aClientData[ClientId].m_SelectedStealTeeSlot;
		const SStealTeeSavedSlot *pSlot = nullptr;
		for(const SStealTeeSavedSlot &Slot : pAcc->m_SavedBaseStealTees)
		{
			if(Slot.m_SlotIndex == SelectedSlot)
			{
				pSlot = &Slot;
				break;
			}
		}
		if(!pSlot)
		{
			AddVoteText("Брейнти не найден.");
			return;
		}

		const SStealTeeDefinition *pDef = pManager->Registry().FindById(pSlot->m_aDefinitionId);
		if(!pDef)
		{
			AddVoteText("Неизвестный тип брейнти.");
			return;
		}

		char aBuf[VOTE_DESC_LENGTH];
		char aMoney[32];
		AddVoteSubheader(pDef->m_aName);
		str_format(aBuf, sizeof(aBuf), "Слот: %d", pSlot->m_SlotIndex + 1);
		AddVoteText(aBuf);
		FormatCompactBalance(pDef->EffectiveIncome(pSlot->m_Mutation), aMoney, sizeof(aMoney));
		str_format(aBuf, sizeof(aBuf), "Доход: %s/сек", aMoney);
		AddVoteText(aBuf);
		FormatCompactBalance(pDef->EffectiveCost(pSlot->m_Mutation), aMoney, sizeof(aMoney));
		str_format(aBuf, sizeof(aBuf), "Стоимость: %s", aMoney);
		AddVoteText(aBuf);
		FormatCompactBalance(pSlot->m_StoredBalance, aMoney, sizeof(aMoney));
		str_format(aBuf, sizeof(aBuf), "Накоплено: %s", aMoney);
		AddVoteText(aBuf);
		if(pSlot->m_Mutation != EStealTeeMutation::NONE)
		{
			AddVoteSeparator();
			AddVoteSubheader("мутация");
			str_format(aBuf, sizeof(aBuf), "Тип: %s", MutationName(pSlot->m_Mutation));
			AddVoteText(aBuf);
			if(pSlot->m_Mutation == EStealTeeMutation::RAINBOW)
				AddVoteText("Яркий радужный скин. Доход x5, цена x5.");
			else if(pSlot->m_Mutation == EStealTeeMutation::RADIATION)
				AddVoteText("Зеленые лучи радиации. Доход x5, цена x2.");
			else if(pSlot->m_Mutation == EStealTeeMutation::FIRE)
				AddVoteText("Огненные вулканические брызги. Доход x3.");
		}
		return;
	}
	AddVoteSubheader("инвентарь");

	bool AnyWeapon = false;
	char aBuf[VOTE_DESC_LENGTH];
	if(pAcc->m_HammerCritChanceUpgradeLevel > 0 || pAcc->m_HammerCritPowerUpgradeLevel > 0)
	{
		if(pManager->HammerCritChanceUntil(ClientId) > time_timestamp())
		{
			AddVoteCheckBox(INVENTORY_HAMMER_CRIT, pManager->HammerMode(ClientId) == 1);
			char aLeft[32];
			FormatRemainingTime(pManager->HammerCritChanceUntil(ClientId), aLeft, sizeof(aLeft));
			str_format(aBuf, sizeof(aBuf), "Хаммер-крит активен: %s", aLeft);
			AddVoteText(aBuf);
		}
		else
			AddVoteText(INVENTORY_RENEW_HAMMER_CRIT, EStealTeeVotePrefix::ARROWHEAD);
		AnyWeapon = true;
	}
	if(pAcc->m_HammerStrengthUpgradeLevel > 0)
	{
		if(pManager->HammerStrengthUntil(ClientId) > time_timestamp())
		{
			AddVoteCheckBox(INVENTORY_HAMMER_STRENGTH, pManager->HammerMode(ClientId) == 2);
			char aLeft[32];
			FormatRemainingTime(pManager->HammerStrengthUntil(ClientId), aLeft, sizeof(aLeft));
			str_format(aBuf, sizeof(aBuf), "Пассивный хаммер активен: %s", aLeft);
			AddVoteText(aBuf);
		}
		else
			AddVoteText(INVENTORY_RENEW_HAMMER_STRENGTH, EStealTeeVotePrefix::ARROWHEAD);
		AnyWeapon = true;
	}
	if(pManager->HasBaseShotgun(ClientId))
	{
		AddVoteCheckBox(INVENTORY_BASE_SHOTGUN, pAcc->m_BaseShotgunEnabled);
		char aLeft[32];
		FormatRemainingTime(pManager->BaseShotgunUntil(ClientId), aLeft, sizeof(aLeft));
		str_format(aBuf, sizeof(aBuf), "Дробовик: %s", aLeft);
		AddVoteText(aBuf);
		AnyWeapon = true;
	}
	if(pManager->HasBaseGrenade(ClientId))
	{
		AddVoteCheckBox(INVENTORY_BASE_GRENADE, pAcc->m_BaseGrenadeEnabled);
		char aLeft[32];
		FormatRemainingTime(pManager->BaseGrenadeUntil(ClientId), aLeft, sizeof(aLeft));
		str_format(aBuf, sizeof(aBuf), "Гранатомёт: %s", aLeft);
		AddVoteText(aBuf);
		AnyWeapon = true;
	}
	if(pManager->HasBaseLaser(ClientId))
	{
		AddVoteCheckBox(INVENTORY_BASE_LASER, pAcc->m_BaseLaserEnabled);
		char aLeft[32];
		FormatRemainingTime(pManager->BaseLaserUntil(ClientId), aLeft, sizeof(aLeft));
		str_format(aBuf, sizeof(aBuf), "Лазер: %s", aLeft);
		AddVoteText(aBuf);
		AnyWeapon = true;
	}
	if(pManager->HasCustomWeapon(ClientId, "vacuum"))
	{
		AddVoteCheckBox(INVENTORY_WEAPON_VACUUM, pAcc->m_WeaponVacuumEnabled);
		AnyWeapon = true;
	}
	if(pManager->HasCustomWeapon(ClientId, "swapper"))
	{
		AddVoteCheckBox(INVENTORY_WEAPON_SWAPPER, pAcc->m_WeaponSwapperEnabled);
		AnyWeapon = true;
	}
	if(pManager->HasCustomWeapon(ClientId, "heli"))
	{
		AddVoteCheckBox(INVENTORY_WEAPON_HELI, pAcc->m_WeaponHeliEnabled);
		AnyWeapon = true;
	}
	if(pManager->HasCustomWeapon(ClientId, "gorgone"))
	{
		AddVoteCheckBox(INVENTORY_WEAPON_GORGONE, pAcc->m_WeaponGorgoneEnabled);
		AnyWeapon = true;
	}
	if(pManager->HasCustomWeapon(ClientId, "telekinesis"))
	{
		AddVoteCheckBox(INVENTORY_WEAPON_TELEKINESIS, pAcc->m_WeaponTelekinesisEnabled);
		AnyWeapon = true;
	}
	if(pManager->HasCustomWeapon(ClientId, "burbulator"))
	{
		AddVoteCheckBox(INVENTORY_WEAPON_BURBULATOR, pAcc->m_WeaponBurbulatorEnabled);
		AnyWeapon = true;
	}
	if(pAcc->m_DoorTokens > 0)
	{
		AddVoteCheckBox(INVENTORY_DOOR_KEY, pAcc->m_DoorTokenEnabled);
		str_format(aBuf, sizeof(aBuf), "Door Key tokens: %d", pAcc->m_DoorTokens);
		AddVoteText(aBuf);
		AnyWeapon = true;
	}
	if(!AnyWeapon)
		AddVoteText("Сначала купите оружия в магазине.");

	AddVoteSeparator();
	AddVoteSubheader("брейнти");
	if(pAcc->m_SavedBaseStealTees.empty())
	{
		AddVoteText("На аккаунте нет сохраненных брейнти.");
		return;
	}
	for(const SStealTeeSavedSlot &Slot : pAcc->m_SavedBaseStealTees)
	{
		const SStealTeeDefinition *pDef = pManager->Registry().FindById(Slot.m_aDefinitionId);
		char aBuf[VOTE_DESC_LENGTH];
		str_format(aBuf, sizeof(aBuf), "Брейнти: %s", pDef ? pDef->m_aName : Slot.m_aDefinitionId);
		for(int i = 0; i <= Slot.m_SlotIndex; i++)
			str_append(aBuf, " ", sizeof(aBuf));
		AddVoteText(aBuf, EStealTeeVotePrefix::ARROWHEAD);
	}
}

void CStealTeeVoteMenu::PrepareRebirth(int ClientId)
{
	CStealTeeManager *pManager = m_pGameContext->StealTeeManager();
	const SStealTeeAccount *pAcc = pManager->Accounts()->GetByClient(ClientId);
	AddVoteSubheader("перерождение");
	if(!pAcc)
	{
		AddVoteText("Сначала войдите в аккаунт.");
		return;
	}
	char aBuf[VOTE_DESC_LENGTH];
	const int Rebirths = pManager->RebirthCount(ClientId);
	str_format(aBuf, sizeof(aBuf), "Перерождения: %d/%d", Rebirths, pManager->MaxRebirths());
	AddVoteText(aBuf);
	str_format(aBuf, sizeof(aBuf), "Таймер базы: +%d сек", Rebirths * 15);
	AddVoteText(aBuf);
	str_format(aBuf, sizeof(aBuf), "Доход StealTee: x%.1f", pManager->RebirthIncomeMultiplier(ClientId));
	AddVoteText(aBuf);

	const int Cost = pManager->RebirthCost(ClientId);
	if(Cost < 0)
	{
		AddVoteSeparator();
		AddVoteText("Достигнут максимум.");
		return;
	}

	char aCost[32];
	FormatCompactBalance(Cost, aCost, sizeof(aCost));
	str_format(aBuf, sizeof(aBuf), "Цена: %s", aCost);
	AddVoteText(aBuf);
	AddVoteSeparator();

	if(!m_aClientData[ClientId].m_RebirthConfirm)
	{
		AddVoteText(REBIRTH_RESET_ALL, EStealTeeVotePrefix::ARROWHEAD);
		return;
	}

	AddVoteText("Будут сброшены:");
	AddVoteText("| Баланс до 250");
	AddVoteText("| Все StealTee");
	AddVoteText("| Недонатный инвентарь");
	AddVoteText("| Улучшения и аренда");
	AddVoteSeparator();
	AddVoteText("Сохраняются:");
	AddVoteText("| VIP, DDubles, Door Key");
	AddVoteText("| Модератор и команда");
	AddVoteSeparator();
	AddVoteText(REBIRTH_BUY, EStealTeeVotePrefix::ARROWHEAD);
}

void CStealTeeVoteMenu::PrepareAdmin(int ClientId)
{
	if(!IsPageAllowed(ClientId, PAGE_ADMIN))
	{
		m_aClientData[ClientId].m_Page = PAGE_MAIN;
		return;
	}

	const SStealTeeAccount *pAcc = m_pGameContext->StealTeeManager()->Accounts()->GetByClient(ClientId);
	AddVoteSubheader("Admin");
	const bool IsModerator = m_pGameContext->Server()->GetAuthedState(ClientId) >= AUTHED_MOD ||
		(pAcc && pAcc->m_RconRole != EStealTeeAccountRole::NONE);
	const bool IsHeadAdmin = m_pGameContext->Server()->GetAuthedState(ClientId) == AUTHED_ADMIN ||
				 (pAcc && pAcc->m_RconRole == EStealTeeAccountRole::HEADADMIN);
	if(!pAcc || !IsModerator)
	{
		AddVoteText("Vanish доступен после входа в moderator-аккаунт.");
		return;
	}
	AddVoteCheckBox(ADMIN_VANISH, pAcc->m_Vanish);
	if(IsHeadAdmin)
	{
		CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
		AddVoteCheckBox(ADMIN_VACUUM, pChr && pChr->HasVacuumWeapon());
		AddVoteCheckBox(ADMIN_SWAPPER, pChr && pChr->HasSwapHammerWeapon());
		AddVoteCheckBox(ADMIN_HELI, pChr && m_pGameContext->m_apPlayers[ClientId]->m_HasHeliCompanion);
		AddVoteCheckBox(ADMIN_GORGONE, pChr && pChr->HasGorgoneWeapon());
		AddVoteCheckBox(ADMIN_TELEKINESIS, pChr && pChr->HasTelekinesisWeapon());
		AddVoteCheckBox(ADMIN_NO_CUSTOM_WEAPON_COOLDOWN, m_pGameContext->StealTeeManager()->AdminCustomWeaponCooldownDisabled(ClientId));
		AddVoteText(ADMIN_ALL_CUSTOM_WEAPONS, EStealTeeVotePrefix::ARROWHEAD);
	}
}

void CStealTeeVoteMenu::PrepareVoteOptions(int ClientId)
{
	StealTeeDbg("VoteMenu PrepareVoteOptions: client %d begin", ClientId);
	if(!m_pGameContext)
		return;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
	{
		StealTeeDbg("VoteMenu PrepareVoteOptions: client %d invalid id", ClientId);
		return;
	}
	if(m_pGameContext->Server()->ClientSlotEmpty(ClientId) || !m_pGameContext->m_apPlayers[ClientId])
	{
		StealTeeDbg("VoteMenu PrepareVoteOptions: client %d empty slot/player", ClientId);
		return;
	}
	if(!m_pGameContext->Server()->ClientIngame(ClientId))
	{
		StealTeeDbg("VoteMenu PrepareVoteOptions: client %d not ingame", ClientId);
		return;
	}

	CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
	if(!pPlayer->m_IsReady)
	{
		StealTeeDbg("VoteMenu PrepareVoteOptions: client %d not ready", ClientId);
		return;
	}

	const int Page = GetPage(ClientId);
	if(Page < 0 || Page >= NUM_STEALTEE_VOTE_PAGES)
	{
		StealTeeDbg("VoteMenu PrepareVoteOptions: client %d invalid page=%d", ClientId, Page);
		return;
	}

	m_vDescriptions.clear();
	StealTeeDbg("VoteMenu PrepareVoteOptions: client %d page=%d shop=%d", ClientId, Page, GetShopSubPage(ClientId));

	if(Page != PAGE_MAIN)
	{
		AddVoteText(BACKPAGE, EStealTeeVotePrefix::ARROWHEAD);
		AddVoteSeparator();
	}

	switch(Page)
	{
	case PAGE_MAIN: PrepareMainMenu(ClientId); break;
	case PAGE_SETTINGS: PrepareSettings(ClientId); break;
	case PAGE_SHOP: PrepareShop(ClientId); break;
	case PAGE_INVENTORY: PrepareInventory(ClientId); break;
	case PAGE_REBIRTH: PrepareRebirth(ClientId); break;
	case PAGE_ADMIN: PrepareAdmin(ClientId); break;
	default: break;
	}

	StealTeeDbg("VoteMenu PrepareVoteOptions: client %d prepared count=%d", ClientId, (int)m_vDescriptions.size());
	SendVotes(ClientId, m_vDescriptions);
}

bool CStealTeeVoteMenu::IsCustomVoteOption(const CNetMsg_Cl_CallVote *pMsg, int ClientId)
{
	const int Page = GetPage(ClientId);
	const char *pVote = SkipVoteMenuPrefixes(pMsg->m_pValue);

	if(!pVote || !m_pGameContext->m_apPlayers[ClientId])
		return false;

	if(Page < 0 || Page >= NUM_STEALTEE_VOTE_PAGES)
		return false;

	if(!IsPageAllowed(ClientId, Page))
	{
		SetPage(ClientId, PAGE_MAIN);
		return true;
	}

	if(Page == PAGE_MAIN && m_aClientData[ClientId].m_ShowServerInfo && IsOption(pVote, BACKPAGE))
	{
		m_aClientData[ClientId].m_ShowServerInfo = false;
		return true;
	}

	if(IsOption(pVote, BACKPAGE) && Page == PAGE_SHOP)
	{
		const int SubPage = GetShopSubPage(ClientId);
		if(SubPage == SUB_SHOP_BASE_SHOTGUN || SubPage == SUB_SHOP_BASE_GRENADE || SubPage == SUB_SHOP_BASE_LASER || SubPage == SUB_SHOP_BASE_INVISIBLE)
		{
			SetShopSubPage(ClientId, SUB_SHOP_BASE);
			return true;
		}
		if(SubPage == SUB_SHOP_MISC_TRANSFER)
		{
			SetShopSubPage(ClientId, SUB_SHOP_MISC);
			return true;
		}
		if(SubPage == SUB_SHOP_HAMMER_CRIT_CHANCE || SubPage == SUB_SHOP_HAMMER_CRIT_POWER)
		{
			SetShopSubPage(ClientId, SUB_SHOP_HAMMER_CRIT);
			return true;
		}
		if(SubPage == SUB_SHOP_HAMMER_CRIT || SubPage == SUB_SHOP_HAMMER_STRENGTH)
		{
			SetShopSubPage(ClientId, SUB_SHOP_HAMMER);
			return true;
		}
		if(SubPage == SUB_SHOP_HAMMER)
		{
			SetShopSubPage(ClientId, SUB_SHOP_WEAPONS);
			return true;
		}
	if(SubPage == SUB_SHOP_WEAPON_BURBULATOR)
	{
		AddVoteSubheader("??????????");
		AddVoteText("?????????? ????????? ?? ?????.");
		AddVoteText("??????? ???????? ?????????.");
		return true;
	}
	if(SubPage == SUB_SHOP_WEAPON_VACUUM || SubPage == SUB_SHOP_WEAPON_SWAPPER || SubPage == SUB_SHOP_WEAPON_HELI || SubPage == SUB_SHOP_WEAPON_GORGONE)
	{
			SetShopSubPage(ClientId, SUB_SHOP_WEAPONS);
			return true;
		}
		if(SubPage == SUB_SHOP_DONATE_VIP_SERVER || SubPage == SUB_SHOP_DONATE_VIP || SubPage == SUB_SHOP_DONATE_LUCK || SubPage == SUB_SHOP_DONATE_MODERATOR || SubPage == SUB_SHOP_DONATE_DOOR_KEY || SubPage == SUB_SHOP_DONATE_UNJAIL)
		{
			SetShopSubPage(ClientId, SUB_SHOP_DONATE);
			return true;
		}
		if(SubPage != SUB_SHOP_MENU)
		{
			SetShopSubPage(ClientId, SUB_SHOP_MENU);
			return true;
		}
	}

	if(IsOption(pVote, BACKPAGE) && Page == PAGE_INVENTORY && m_aClientData[ClientId].m_SelectedStealTeeSlot >= 0)
	{
		m_aClientData[ClientId].m_SelectedStealTeeSlot = -1;
		return true;
	}
	if(IsOption(pVote, BACKPAGE) && Page == PAGE_REBIRTH && m_aClientData[ClientId].m_RebirthConfirm)
	{
		m_aClientData[ClientId].m_RebirthConfirm = false;
		return true;
	}

	if(IsOption(pVote, MAIN_MENU_PAGE) || IsOption(pVote, BACKPAGE))
	{
		m_aClientData[ClientId].m_ShowServerInfo = false;
		SetPage(ClientId, PAGE_MAIN);
		return true;
	}

	CStealTeeAccountManager *pAccounts = m_pGameContext->StealTeeManager()->Accounts();
	SStealTeeAccount *pAcc = pAccounts->GetByClient(ClientId);

	if(Page == PAGE_SETTINGS && pAcc)
	{
		if(VoteOptionMatches(pVote, SETTINGS_AUTO_LOGIN))
		{
			pAccounts->SetAutoLogin(pAcc->m_aLogin, !pAcc->m_AutoLogin);
			m_pGameContext->SendChatTarget(ClientId, pAcc->m_AutoLogin ? "Auto login enabled" : "Auto login disabled");
			return true;
		}
		if(VoteOptionMatches(pVote, SETTINGS_RESPAWN_BASE))
		{
			const int Mode = pAcc->m_RespawnMode == 1 ? 0 : 1;
			pAccounts->SetRespawnMode(pAcc->m_aLogin, Mode);
			m_pGameContext->SendChatTarget(ClientId, Mode == 1 ? "Respawn: base" : "Respawn: map spawn");
			return true;
		}
		if(VoteOptionMatches(pVote, SETTINGS_LOGOUT))
		{
			std::string Error;
			if(m_pGameContext->StealTeeManager()->RequestLogout(ClientId, Error))
			{
				m_pGameContext->SendChatTarget(ClientId, "Выход из аккаунта начат. Ожидайте 10 секунд");
				SetPage(ClientId, PAGE_MAIN);
			}
			else
				m_pGameContext->SendChatTarget(ClientId, Error.c_str());
			return true;
		}
	}
	else if(Page == PAGE_MAIN)
	{
		if(IsOption(pVote, SERVER_INFO_PAGE))
		{
			m_aClientData[ClientId].m_ShowServerInfo = true;
			return true;
		}
	}
	else if(Page == PAGE_SHOP)
	{
		CStealTeeManager *pManager = m_pGameContext->StealTeeManager();
		const int SubPage = GetShopSubPage(ClientId);

		if(IsOption(pVote, SHOP_BASE_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_BASE);
			return true;
		}
		if(IsOption(pVote, SHOP_MISC_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_MISC);
			return true;
		}
		if(IsOption(pVote, SHOP_BASE_SHOTGUN_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_BASE_SHOTGUN);
			return true;
		}
		if(IsOption(pVote, SHOP_BASE_GRENADE_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_BASE_GRENADE);
			return true;
		}
		if(IsOption(pVote, SHOP_BASE_LASER_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_BASE_LASER);
			return true;
		}
		if(IsOption(pVote, SHOP_BASE_INVISIBLE_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_BASE_INVISIBLE);
			return true;
		}
		if(IsOption(pVote, SHOP_TRANSFER_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_MISC_TRANSFER);
			return true;
		}
		if(IsOption(pVote, SHOP_HAMMER_STRENGTH_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_HAMMER_STRENGTH);
			return true;
		}
		if(IsOption(pVote, SHOP_HAMMER_CRIT_CHANCE_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_HAMMER_CRIT_CHANCE);
			return true;
		}
		if(IsOption(pVote, SHOP_HAMMER_CRIT_POWER_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_HAMMER_CRIT_POWER);
			return true;
		}
		if(IsOption(pVote, SHOP_WEAPON_VACUUM_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_WEAPON_VACUUM);
			return true;
		}
		if(IsOption(pVote, SHOP_WEAPON_SWAPPER_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_WEAPON_SWAPPER);
			return true;
		}
		if(IsOption(pVote, SHOP_WEAPON_HELI_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_WEAPON_HELI);
			return true;
		}
		if(IsOption(pVote, SHOP_WEAPON_GORGONE_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_WEAPON_GORGONE);
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_DONATE);
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_VIP_SERVER_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_DONATE_VIP_SERVER);
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_VIP_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_DONATE_VIP);
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_LUCK_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_DONATE_LUCK);
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_MODERATOR_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_DONATE_MODERATOR);
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_DOOR_KEY_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_DONATE_DOOR_KEY);
			return true;
		}
		if(IsOption(pVote, SHOP_WEAPON_BURBULATOR_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_WEAPON_BURBULATOR);
			return true;
		}
		if(IsOption(pVote, SHOP_WEAPON_BURBULATOR_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_WEAPON_BURBULATOR);
			return true;
		}
		if(IsOption(pVote, SHOP_HAMMER_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_HAMMER);
			return true;
		}
		if(IsOption(pVote, SHOP_HAMMER_CRIT_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_HAMMER_CRIT);
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_UNJAIL_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_DONATE_UNJAIL);
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_BUY_MODERATOR))
		{
			std::string Error;
			const bool Bought = pManager->BuyModeratorWithRubles(ClientId, Error);
			m_pGameContext->SendChatTarget(ClientId, Bought ? "Модерка куплена" : Error.c_str());
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_BUY_VIP))
		{
			std::string Error;
			const bool Bought = pManager->BuyVipWithRubles(ClientId, Error);
			m_pGameContext->SendChatTarget(ClientId, Bought ? "VIP куплен на 30 дней" : Error.c_str());
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_BUY_DOOR_KEY))
		{
			std::string Error;
			const bool Bought = pManager->BuyDoorTokenWithRubles(ClientId, Error);
			m_pGameContext->SendChatTarget(ClientId, Bought ? "Door Key куплен" : Error.c_str());
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_BUY_UNJAIL))
		{
			std::string Error;
			const bool Bought = pManager->BuyUnjailWithRubles(ClientId, Error);
			m_pGameContext->SendChatTarget(ClientId, Bought ? "Вы освобождены из jail" : Error.c_str());
			return true;
		}
		if(IsOption(pVote, SHOP_DONATE_BUY_LUCK_X2) || IsOption(pVote, SHOP_DONATE_BUY_LUCK_X3) || IsOption(pVote, SHOP_DONATE_BUY_LUCK_X4) || IsOption(pVote, SHOP_DONATE_BUY_LUCK_X5) || IsOption(pVote, SHOP_DONATE_BUY_LUCK_X6))
		{
			const int PreviousMultiplier = pManager->ServerLuckMultiplier();
			const int Multiplier = IsOption(pVote, SHOP_DONATE_BUY_LUCK_X2) ? 2 :
					       IsOption(pVote, SHOP_DONATE_BUY_LUCK_X3) ? 3 :
					       IsOption(pVote, SHOP_DONATE_BUY_LUCK_X4) ? 4 :
					       IsOption(pVote, SHOP_DONATE_BUY_LUCK_X5) ? 5 : 6;
			std::string Error;
			const bool Bought = pManager->BuyServerLuckWithRubles(ClientId, Multiplier, Error);
			char aBuf[VOTE_DESC_LENGTH];
			if(PreviousMultiplier <= 1)
				str_format(aBuf, sizeof(aBuf), "Удача сервера x%d активирована на 15 минут", Multiplier);
			else
				str_format(aBuf, sizeof(aBuf), "Удача сервера улучшена до x%d", Multiplier);
			m_pGameContext->SendChatTarget(ClientId, Bought ? aBuf : Error.c_str());
			return true;
		}
		if(IsOption(pVote, SHOP_BUY))
		{
			std::string Error;
			bool Bought = false;
			if(SubPage == SUB_SHOP_BASE_SHOTGUN)
				Bought = pManager->BuyBaseShotgun(ClientId, Error);
			else if(SubPage == SUB_SHOP_BASE_GRENADE)
				Bought = pManager->BuyBaseGrenade(ClientId, Error);
			else if(SubPage == SUB_SHOP_BASE_LASER)
				Bought = pManager->BuyBaseLaser(ClientId, Error);
			else if(SubPage == SUB_SHOP_BASE_INVISIBLE)
				Bought = pManager->BuyBaseInvisible(ClientId, Error);
			else if(SubPage == SUB_SHOP_HAMMER_STRENGTH)
				Bought = pManager->BuyHammerStrengthUpgrade(ClientId, Error);
			else if(SubPage == SUB_SHOP_HAMMER_CRIT)
				Bought = pManager->BuyHammerCrit(ClientId, Error);
			else if(SubPage == SUB_SHOP_HAMMER_CRIT_CHANCE)
				Bought = pManager->BuyHammerCritChanceUpgrade(ClientId, Error);
			else if(SubPage == SUB_SHOP_HAMMER_CRIT_POWER)
				Bought = pManager->BuyHammerCritPowerUpgrade(ClientId, Error);
			else if(SubPage == SUB_SHOP_WEAPON_VACUUM)
				Bought = pManager->BuyCustomWeapon(ClientId, "vacuum", Error);
			else if(SubPage == SUB_SHOP_WEAPON_SWAPPER)
				Bought = pManager->BuyCustomWeapon(ClientId, "swapper", Error);
			else if(SubPage == SUB_SHOP_WEAPON_HELI)
				Bought = pManager->BuyCustomWeapon(ClientId, "heli", Error);
			else if(SubPage == SUB_SHOP_WEAPON_GORGONE)
				Bought = pManager->BuyCustomWeapon(ClientId, "gorgone", Error);
			else if(SubPage == SUB_SHOP_WEAPON_BURBULATOR)
			{
				m_pGameContext->SendChatTarget(ClientId, "?????????? ????????? ?? ?????");
				return true;
			}
			else
				return true;

			m_pGameContext->SendChatTarget(ClientId, Bought ? "Upgrade bought" : Error.c_str());
			return true;
		}
		if(IsOption(pVote, SHOP_WEAPONS_PAGE))
		{
			SetShopSubPage(ClientId, SUB_SHOP_WEAPONS);
			return true;
		}
	}
	else if(Page == PAGE_INVENTORY)
	{
		CStealTeeManager *pManager = m_pGameContext->StealTeeManager();
		std::string Error;
		bool Changed = false;
		if(VoteOptionMatches(pVote, INVENTORY_BASE_SHOTGUN))
			Changed = pManager->ToggleBaseShotgunEnabled(ClientId, Error);
		else if(VoteOptionMatches(pVote, INVENTORY_BASE_GRENADE))
			Changed = pManager->ToggleBaseGrenadeEnabled(ClientId, Error);
		else if(VoteOptionMatches(pVote, INVENTORY_BASE_LASER))
			Changed = pManager->ToggleBaseLaserEnabled(ClientId, Error);
		else if(VoteOptionMatches(pVote, INVENTORY_WEAPON_VACUUM))
			Changed = pManager->ToggleCustomWeaponEnabled(ClientId, "vacuum", Error);
		else if(VoteOptionMatches(pVote, INVENTORY_WEAPON_SWAPPER))
			Changed = pManager->ToggleCustomWeaponEnabled(ClientId, "swapper", Error);
		else if(VoteOptionMatches(pVote, INVENTORY_WEAPON_HELI))
			Changed = pManager->ToggleCustomWeaponEnabled(ClientId, "heli", Error);
		else if(VoteOptionMatches(pVote, INVENTORY_WEAPON_GORGONE))
			Changed = pManager->ToggleCustomWeaponEnabled(ClientId, "gorgone", Error);
		else if(VoteOptionMatches(pVote, INVENTORY_WEAPON_BURBULATOR))
			Changed = pManager->ToggleCustomWeaponEnabled(ClientId, "burbulator", Error);
		else if(VoteOptionMatches(pVote, INVENTORY_WEAPON_TELEKINESIS))
			Changed = pManager->ToggleCustomWeaponEnabled(ClientId, "telekinesis", Error);
		else if(VoteOptionMatches(pVote, INVENTORY_HAMMER_CRIT))
			Changed = pManager->ToggleHammerMode(ClientId, 1, Error);
		else if(VoteOptionMatches(pVote, INVENTORY_HAMMER_STRENGTH))
			Changed = pManager->ToggleHammerMode(ClientId, 2, Error);
		else if(IsOption(pVote, INVENTORY_RENEW_HAMMER_CRIT))
			Changed = pManager->RenewHammerCrit(ClientId, Error);
		else if(IsOption(pVote, INVENTORY_RENEW_HAMMER_STRENGTH))
			Changed = pManager->RenewHammerStrength(ClientId, Error);
		else if(VoteOptionMatches(pVote, INVENTORY_DOOR_KEY) && pAcc)
			Changed = pAccounts->SetDoorTokenEnabled(pAcc->m_aLogin, !pAcc->m_DoorTokenEnabled);
		else if(pAcc)
		{
			for(const SStealTeeSavedSlot &Slot : pAcc->m_SavedBaseStealTees)
			{
				const SStealTeeDefinition *pDef = pManager->Registry().FindById(Slot.m_aDefinitionId);
				char aBuf[VOTE_DESC_LENGTH];
				str_format(aBuf, sizeof(aBuf), "Брейнти: %s", pDef ? pDef->m_aName : Slot.m_aDefinitionId);
				for(int i = 0; i <= Slot.m_SlotIndex; i++)
					str_append(aBuf, " ", sizeof(aBuf));
				if(VoteOptionMatches(pVote, aBuf))
				{
					m_aClientData[ClientId].m_SelectedStealTeeSlot = Slot.m_SlotIndex;
					Changed = true;
					break;
				}
			}
		}

		if(!Changed && !Error.empty())
			m_pGameContext->SendChatTarget(ClientId, Error.c_str());
		return true;
	}
	else if(Page == PAGE_REBIRTH)
	{
		if(IsOption(pVote, REBIRTH_RESET_ALL))
		{
			m_aClientData[ClientId].m_RebirthConfirm = true;
			return true;
		}
		if(IsOption(pVote, REBIRTH_BUY))
		{
			std::string Error;
			const bool Bought = m_pGameContext->StealTeeManager()->BuyRebirth(ClientId, Error);
			m_pGameContext->SendChatTarget(ClientId, Bought ? "Перерождение выполнено" : Error.c_str());
			if(Bought)
				m_aClientData[ClientId].m_RebirthConfirm = false;
			return true;
		}
		return true;
	}
	else if(Page == PAGE_ADMIN)
	{
		const bool IsModerator = m_pGameContext->Server()->GetAuthedState(ClientId) >= AUTHED_MOD ||
			(pAcc && pAcc->m_RconRole != EStealTeeAccountRole::NONE);
		const bool IsHeadAdmin = m_pGameContext->Server()->GetAuthedState(ClientId) == AUTHED_ADMIN ||
					 (pAcc && pAcc->m_RconRole == EStealTeeAccountRole::HEADADMIN);
		if(pAcc && IsModerator && VoteOptionMatches(pVote, ADMIN_VANISH))
		{
			std::string Error;
			if(!m_pGameContext->StealTeeManager()->ToggleVanish(ClientId, Error))
				m_pGameContext->SendChatTarget(ClientId, Error.c_str());
			else
				m_pGameContext->SendChatTarget(ClientId, pAccounts->IsVanished(ClientId) ? "Vanish включен" : "Vanish выключен");
			return true;
		}
		if(IsHeadAdmin && VoteOptionMatches(pVote, ADMIN_TELEKINESIS))
		{
			bool Enabled = false;
			m_pGameContext->StealTeeManager()->ToggleAdminCustomWeapon(ClientId, "telekinesis", Enabled);
			m_pGameContext->SendChatTarget(ClientId, Enabled ? "Telekinesis enabled" : "Telekinesis removed");
			return true;
		}
		if(IsHeadAdmin && (VoteOptionMatches(pVote, ADMIN_VACUUM) || VoteOptionMatches(pVote, ADMIN_SWAPPER) || VoteOptionMatches(pVote, ADMIN_HELI) || VoteOptionMatches(pVote, ADMIN_GORGONE)))
		{
			const char *pWeapon = VoteOptionMatches(pVote, ADMIN_VACUUM) ? "vacuum" : VoteOptionMatches(pVote, ADMIN_SWAPPER) ? "swapper" : VoteOptionMatches(pVote, ADMIN_HELI) ? "heli" : "gorgone";
			bool Enabled = false;
			m_pGameContext->StealTeeManager()->ToggleAdminCustomWeapon(ClientId, pWeapon, Enabled);
			m_pGameContext->SendChatTarget(ClientId, Enabled ? "Custom weapon enabled" : "Custom weapon removed");
			return true;
		}
		if(IsHeadAdmin && VoteOptionMatches(pVote, ADMIN_NO_CUSTOM_WEAPON_COOLDOWN))
		{
			std::string Error;
			CStealTeeManager *pManager = m_pGameContext->StealTeeManager();
			if(!pManager->ToggleAdminCustomWeaponCooldown(ClientId, Error))
				m_pGameContext->SendChatTarget(ClientId, Error.c_str());
			else
				m_pGameContext->SendChatTarget(ClientId, pManager->AdminCustomWeaponCooldownDisabled(ClientId) ? "Custom weapon cooldown disabled" : "Custom weapon cooldown enabled");
			return true;
		}
		if(IsHeadAdmin && IsOption(pVote, ADMIN_ALL_CUSTOM_WEAPONS))
		{
			const bool Granted = m_pGameContext->StealTeeManager()->GiveAllCustomWeapons(ClientId);
			m_pGameContext->SendChatTarget(ClientId, Granted ? "Все кастомные оружия выданы" : "Сначала заспавнитесь");
			return true;
		}
		return true;
	}

	m_pGameContext->ClearVotes(ClientId);
	return true;
}

bool CStealTeeVoteMenu::OnCallVote(const CNetMsg_Cl_CallVote *pMsg, int ClientId)
{
	StealTeeDbg("VoteMenu OnCallVote: client %d type='%s' value='%s'", ClientId, pMsg ? pMsg->m_pType : "<null>", pMsg ? pMsg->m_pValue : "<null>");
	if(!m_pGameContext || !m_pGameContext->StealTeeManager()->Registry().IsLoaded())
		return false;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId] || !m_pGameContext->m_apPlayers[ClientId]->m_IsReady || !m_pGameContext->Server()->ClientIngame(ClientId))
		return false;

	if(str_comp_nocase(pMsg->m_pType, "option") != 0)
		return false;

	const char *pVote = SkipVoteMenuPrefixes(pMsg->m_pValue);
	if(!pVote || IsOption(pVote, ""))
		return true;

	for(int i = 0; i < NUM_STEALTEE_VOTE_PAGES; i++)
	{
		if(IsOptionWithSuffix(pVote, m_aPages[i]))
		{
			if(!IsPageAllowed(ClientId, i))
				return true;
			if(i == PAGE_SHOP)
				m_aClientData[ClientId].m_ShopSubPage = SUB_SHOP_MENU;
			if(i == PAGE_INVENTORY)
				m_aClientData[ClientId].m_SelectedStealTeeSlot = -1;
			SetPage(ClientId, i);
			return true;
		}
	}

	if(IsCustomVoteOption(pMsg, ClientId))
	{
		m_pGameContext->ClearVotes(ClientId);
		return true;
	}

	return false;
}

void CStealTeeVoteMenu::OnClientDrop(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	m_aClientData[ClientId] = CClientData();
}

void CStealTeeVoteMenu::UpdatePages(int ClientId)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	if(m_pGameContext->Server()->ClientSlotEmpty(ClientId) || !m_pGameContext->m_apPlayers[ClientId] || !m_pGameContext->m_apPlayers[ClientId]->m_IsReady || !m_pGameContext->Server()->ClientIngame(ClientId))
		return;

	CStealTeeAccountManager *pAccounts = m_pGameContext->StealTeeManager()->Accounts();
	const SStealTeeAccount *pAcc = pAccounts->GetByClient(ClientId);
	CClientData &Data = m_aClientData[ClientId];

	const bool LoggedIn = pAcc != nullptr;
	const int64_t Balance = pAcc ? pAcc->m_Balance : 0;
	const int Rebirths = pAcc ? pAcc->m_Rebirths : 0;
	const int BaseTimerUpgradeLevel = pAcc ? pAcc->m_BaseTimerUpgradeLevel : 0;
	const int HammerStrengthUpgradeLevel = pAcc ? pAcc->m_HammerStrengthUpgradeLevel : 0;
	const int HammerCritChanceUpgradeLevel = pAcc ? pAcc->m_HammerCritChanceUpgradeLevel : 0;
	const int HammerCritPowerUpgradeLevel = pAcc ? pAcc->m_HammerCritPowerUpgradeLevel : 0;
	const bool BaseShotgunPurchased = pAcc ? pAcc->m_BaseShotgunPurchased : false;
	const bool BaseGrenadePurchased = pAcc ? pAcc->m_BaseGrenadePurchased : false;
	const bool BaseLaserPurchased = pAcc ? pAcc->m_BaseLaserPurchased : false;
	const int BaseShotgunUses = pAcc ? pAcc->m_BaseShotgunUses : 0;
	const int BaseGrenadeUses = pAcc ? pAcc->m_BaseGrenadeUses : 0;
	const int BaseLaserUses = pAcc ? pAcc->m_BaseLaserUses : 0;
	const bool BaseShotgunEnabled = pAcc ? pAcc->m_BaseShotgunEnabled : false;
	const bool BaseGrenadeEnabled = pAcc ? pAcc->m_BaseGrenadeEnabled : false;
	const bool BaseLaserEnabled = pAcc ? pAcc->m_BaseLaserEnabled : false;
	const int64_t WeaponVacuumUntil = pAcc ? pAcc->m_WeaponVacuumUntil : 0;
	const int64_t WeaponSwapperUntil = pAcc ? pAcc->m_WeaponSwapperUntil : 0;
	const int64_t WeaponHeliUntil = pAcc ? pAcc->m_WeaponHeliUntil : 0;
	const int64_t WeaponGorgoneUntil = pAcc ? pAcc->m_WeaponGorgoneUntil : 0;
	const bool WeaponVacuumEnabled = pAcc ? pAcc->m_WeaponVacuumEnabled : false;
	const bool WeaponSwapperEnabled = pAcc ? pAcc->m_WeaponSwapperEnabled : false;
	const bool WeaponHeliEnabled = pAcc ? pAcc->m_WeaponHeliEnabled : false;
	const bool WeaponGorgoneEnabled = pAcc ? pAcc->m_WeaponGorgoneEnabled : false;
	const int RespawnMode = pAcc ? pAcc->m_RespawnMode : 0;
	const bool AutoLogin = pAcc ? pAcc->m_AutoLogin : false;
	const bool Vanish = pAcc ? pAcc->m_Vanish : false;

	bool Changes = false;
	if(LoggedIn != Data.m_LoggedIn)
		Changes = true;
	if(Balance != Data.m_Balance)
		Changes = true;
	if(Rebirths != Data.m_Rebirths)
		Changes = true;
	if(BaseTimerUpgradeLevel != Data.m_BaseTimerUpgradeLevel)
		Changes = true;
	if(HammerStrengthUpgradeLevel != Data.m_HammerStrengthUpgradeLevel)
		Changes = true;
	if(HammerCritChanceUpgradeLevel != Data.m_HammerCritChanceUpgradeLevel)
		Changes = true;
	if(HammerCritPowerUpgradeLevel != Data.m_HammerCritPowerUpgradeLevel)
		Changes = true;
	if(BaseShotgunPurchased != Data.m_BaseShotgunPurchased)
		Changes = true;
	if(BaseGrenadePurchased != Data.m_BaseGrenadePurchased)
		Changes = true;
	if(BaseLaserPurchased != Data.m_BaseLaserPurchased)
		Changes = true;
	if(BaseShotgunUses != Data.m_BaseShotgunUses)
		Changes = true;
	if(BaseGrenadeUses != Data.m_BaseGrenadeUses)
		Changes = true;
	if(BaseLaserUses != Data.m_BaseLaserUses)
		Changes = true;
	if(BaseShotgunEnabled != Data.m_BaseShotgunEnabled)
		Changes = true;
	if(BaseGrenadeEnabled != Data.m_BaseGrenadeEnabled)
		Changes = true;
	if(BaseLaserEnabled != Data.m_BaseLaserEnabled)
		Changes = true;
	if(WeaponVacuumUntil != Data.m_WeaponVacuumUntil)
		Changes = true;
	if(WeaponSwapperUntil != Data.m_WeaponSwapperUntil)
		Changes = true;
	if(WeaponHeliUntil != Data.m_WeaponHeliUntil)
		Changes = true;
	if(WeaponGorgoneUntil != Data.m_WeaponGorgoneUntil)
		Changes = true;
	if(WeaponVacuumEnabled != Data.m_WeaponVacuumEnabled)
		Changes = true;
	if(WeaponSwapperEnabled != Data.m_WeaponSwapperEnabled)
		Changes = true;
	if(WeaponHeliEnabled != Data.m_WeaponHeliEnabled)
		Changes = true;
	if(WeaponGorgoneEnabled != Data.m_WeaponGorgoneEnabled)
		Changes = true;
	if(RespawnMode != Data.m_RespawnMode)
		Changes = true;
	if(AutoLogin != Data.m_AutoLogin)
		Changes = true;
	if(Vanish != Data.m_Vanish)
		Changes = true;

	if(Changes)
	{
		Data.m_LoggedIn = LoggedIn;
		Data.m_Balance = Balance;
		Data.m_Rebirths = Rebirths;
		Data.m_BaseTimerUpgradeLevel = BaseTimerUpgradeLevel;
		Data.m_HammerStrengthUpgradeLevel = HammerStrengthUpgradeLevel;
		Data.m_HammerCritChanceUpgradeLevel = HammerCritChanceUpgradeLevel;
		Data.m_HammerCritPowerUpgradeLevel = HammerCritPowerUpgradeLevel;
		Data.m_BaseShotgunPurchased = BaseShotgunPurchased;
		Data.m_BaseGrenadePurchased = BaseGrenadePurchased;
		Data.m_BaseLaserPurchased = BaseLaserPurchased;
		Data.m_BaseShotgunUses = BaseShotgunUses;
		Data.m_BaseGrenadeUses = BaseGrenadeUses;
		Data.m_BaseLaserUses = BaseLaserUses;
		Data.m_BaseShotgunEnabled = BaseShotgunEnabled;
		Data.m_BaseGrenadeEnabled = BaseGrenadeEnabled;
		Data.m_BaseLaserEnabled = BaseLaserEnabled;
		Data.m_WeaponVacuumUntil = WeaponVacuumUntil;
		Data.m_WeaponSwapperUntil = WeaponSwapperUntil;
		Data.m_WeaponHeliUntil = WeaponHeliUntil;
		Data.m_WeaponGorgoneUntil = WeaponGorgoneUntil;
		Data.m_WeaponVacuumEnabled = WeaponVacuumEnabled;
		Data.m_WeaponSwapperEnabled = WeaponSwapperEnabled;
		Data.m_WeaponHeliEnabled = WeaponHeliEnabled;
		Data.m_WeaponGorgoneEnabled = WeaponGorgoneEnabled;
		Data.m_RespawnMode = RespawnMode;
		Data.m_AutoLogin = AutoLogin;
		Data.m_Vanish = Vanish;
		m_pGameContext->ClearVotes(ClientId);
	}
}

void CStealTeeVoteMenu::OnTick()
{
	if(!m_pGameContext || !m_pGameContext->StealTeeManager()->Registry().IsLoaded())
		return;

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int RefreshTicks = std::max(1, m_pGameContext->Server()->TickSpeed());
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(m_pGameContext->Server()->ClientSlotEmpty(ClientId) || !m_pGameContext->m_apPlayers[ClientId] || !m_pGameContext->Server()->ClientIngame(ClientId))
			continue;

		CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
		if(!pPlayer->m_IsReady)
			continue;
		const bool InMenu = (pPlayer->m_PlayerFlags & PLAYERFLAG_IN_MENU) != 0;

		if(InMenu && !m_aClientData[ClientId].m_WasInMenu)
			m_pGameContext->ClearVotes(ClientId);

		m_aClientData[ClientId].m_WasInMenu = InMenu;

		if(!InMenu)
		{
			m_aClientData[ClientId].m_LastRefreshTick = 0;
			continue;
		}

		UpdatePages(ClientId);
		if(CurrentTick - m_aClientData[ClientId].m_LastRefreshTick >= RefreshTicks)
		{
			m_aClientData[ClientId].m_LastRefreshTick = CurrentTick;
			m_pGameContext->ClearVotes(ClientId);
		}
	}
}
