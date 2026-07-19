#include "braintee_account.h"

#include "braintee_debug.h"

#include <engine/external/json-parser/json.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <engine/server.h>

#include <base/hash.h>
#include <base/io.h>
#include <base/log.h>
#include <base/str.h>
#include <base/time.h>

#include <algorithm>

static const char *ACCOUNT_FILE = "braintee_accounts.json";
static constexpr int BRAINTEE_START_BALANCE = 250;
static constexpr int BRAINTEE_BASE_WEAPON_USES_PER_PURCHASE = 50;
static constexpr int64_t BRAINTEE_VIP_DURATION_SECONDS = 30 * 24 * 60 * 60;

bool SBrainTeeAccount::IsVipActive() const
{
	return m_VipUntil > time_timestamp();
}

static EBrainTeeAccountRole ParseAccountRole(const char *pRole)
{
	if(pRole && str_comp_nocase(pRole, "headadmin") == 0)
		return EBrainTeeAccountRole::HEADADMIN;
	if(pRole && str_comp_nocase(pRole, "moderator") == 0)
		return EBrainTeeAccountRole::MODERATOR;
	return EBrainTeeAccountRole::NONE;
}

static const char *AccountRoleName(EBrainTeeAccountRole Role)
{
	switch(Role)
	{
	case EBrainTeeAccountRole::HEADADMIN: return "headadmin";
	case EBrainTeeAccountRole::MODERATOR: return "moderator";
	case EBrainTeeAccountRole::NONE:
	default: return "none";
	}
}

static void FormatClientIp(const NETADDR *pAddr, char *pOut, int OutSize)
{
	if(!pAddr || OutSize <= 0)
	{
		if(OutSize > 0)
			pOut[0] = '\0';
		return;
	}

	NETADDR Addr = *pAddr;
	Addr.port = 0;
	net_addr_str(&Addr, pOut, OutSize, false);
}

static bool IpMatchesStored(const NETADDR *pAddr, const char *pStoredIp)
{
	if(!pAddr || !pStoredIp || !pStoredIp[0])
		return false;

	char aCurrentIp[48];
	FormatClientIp(pAddr, aCurrentIp, sizeof(aCurrentIp));
	return str_comp(aCurrentIp, pStoredIp) == 0;
}

static bool IsActiveSession(const CBrainTeeAccountManager &Accounts, const SBrainTeeAccount &Acc)
{
	if(Acc.m_SessionClientId < 0)
		return false;
	return Accounts.GetByClient(Acc.m_SessionClientId) != nullptr;
}

static bool JsonBool(const json_value *pValue, bool Default = false)
{
	if(!pValue)
		return Default;
	if(pValue->type == json_boolean)
		return json_boolean_get(pValue) != 0;
	if(pValue->type == json_integer)
		return json_int_get(pValue) != 0;
	return Default;
}

static void EscapeAccountJson(char *pOut, int OutSize, const char *pString)
{
	if(OutSize <= 0)
		return;

	pOut[0] = '\0';
	if(!pString)
		return;

	char *pDst = pOut;
	char *pEnd = pOut + OutSize - 1;
	while(*pString && pDst < pEnd)
	{
		const unsigned char c = (unsigned char)*pString++;
		if(c == '"' || c == '\\')
		{
			if(pEnd - pDst < 2)
				break;
			*pDst++ = '\\';
			*pDst++ = (char)c;
		}
		else if(c == '\b' || c == '\n' || c == '\r' || c == '\t')
		{
			if(pEnd - pDst < 2)
				break;
			*pDst++ = '\\';
			*pDst++ = c == '\b' ? 'b' : c == '\n' ? 'n' : c == '\r' ? 'r' : 't';
		}
		else if(c < 0x20)
		{
			if(pEnd - pDst < 6)
				break;
			str_format(pDst, pEnd - pDst + 1, "\\u%04x", c);
			pDst += 6;
		}
		else
		{
			*pDst++ = (char)c;
		}
	}
	*pDst = '\0';
}

void CBrainTeeAccountManager::Init(IStorage *pStorage)
{
	m_pStorage = pStorage;
	LoadFromDisk();
}

void CBrainTeeAccountManager::HashPassword(const char *pPassword, char *pOut, int OutSize) const
{
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "%sbraintee_salt", pPassword);
	const SHA256_DIGEST Digest = sha256(aBuf, str_length(aBuf));
	sha256_str(Digest, pOut, OutSize);
}

bool CBrainTeeAccountManager::LoadFromDisk()
{
	BrainTeeDbg("LoadFromDisk: begin");
	m_Accounts.clear();
	m_ClientLogins.clear();
	if(!m_pStorage)
	{
		BrainTeeDbg("LoadFromDisk: no storage");
		return false;
	}

	void *pFileData = nullptr;
	unsigned FileSize = 0;
	if(!m_pStorage->ReadFile(ACCOUNT_FILE, IStorage::TYPE_SAVE_OR_ABSOLUTE, &pFileData, &FileSize))
	{
		BrainTeeDbg("LoadFromDisk: no file '%s', starting empty", ACCOUNT_FILE);
		return true;
	}

	BrainTeeDbg("LoadFromDisk: read %u bytes from '%s'", FileSize, ACCOUNT_FILE);

	json_settings JsonSettings{};
	char aError[256];
	json_value *pRoot = JsonParseEx(&JsonSettings, (const json_char *)pFileData, FileSize, aError);
	free(pFileData);
	if(!pRoot || pRoot->type != json_object)
	{
		if(pRoot)
			json_value_free(pRoot);
		log_error("braintee", "failed to parse '%s': %s; starting with empty accounts", ACCOUNT_FILE, aError[0] ? aError : "invalid json");
		return true;
	}

	bool MigratedLegacyVip = false;
	bool MigratedBaseWeapons = false;
	const json_value *pAccounts = json_object_get(pRoot, "accounts");
	if(pAccounts && pAccounts->type == json_array)
	{
		for(int i = 0; i < json_array_length(pAccounts); i++)
		{
			const json_value *pObj = json_array_get(pAccounts, i);
			if(!pObj || pObj->type != json_object)
				continue;

			SBrainTeeAccount Acc;
			const json_value *pLogin = json_object_get(pObj, "login");
			const json_value *pHash = json_object_get(pObj, "password_hash");
			if(!pLogin || pLogin->type != json_string)
				continue;
			str_copy(Acc.m_aLogin, json_string_get(pLogin));
			if(!Acc.m_aLogin[0])
				continue;
			if(pHash && pHash->type == json_string)
				str_copy(Acc.m_aPasswordHash, json_string_get(pHash));

			const json_value *pBalance = json_object_get(pObj, "balance");
			if(pBalance && pBalance->type == json_integer)
				Acc.m_Balance = (int)json_int_get(pBalance);

			const json_value *pRubles = json_object_get(pObj, "rubles");
			if(pRubles && pRubles->type == json_integer)
				Acc.m_Rubles = std::max(0, (int)json_int_get(pRubles));

			const json_value *pVipUntil = json_object_get(pObj, "vip_until");
			if(pVipUntil && pVipUntil->type == json_integer)
				Acc.m_VipUntil = std::max<int64_t>(0, (int64_t)json_int_get(pVipUntil));
			else
			{
				const json_value *pVip = json_object_get(pObj, "vip");
				if(pVip && (pVip->type == json_boolean || pVip->type == json_integer) && JsonBool(pVip))
				{
					Acc.m_VipUntil = time_timestamp() + BRAINTEE_VIP_DURATION_SECONDS;
					MigratedLegacyVip = true;
				}
			}

			const json_value *pVipPrefixEnabled = json_object_get(pObj, "vip_prefix_enabled");
			if(pVipPrefixEnabled && (pVipPrefixEnabled->type == json_boolean || pVipPrefixEnabled->type == json_integer))
				Acc.m_VipPrefixEnabled = JsonBool(pVipPrefixEnabled);
			if(!Acc.IsVipActive())
				Acc.m_VipPrefixEnabled = false;

			const json_value *pBaseId = json_object_get(pObj, "base_id");
			if(pBaseId && pBaseId->type == json_integer)
				Acc.m_BaseId = (int)json_int_get(pBaseId);

			const json_value *pOwnsBase = json_object_get(pObj, "owns_base");
			if(pOwnsBase && (pOwnsBase->type == json_boolean || pOwnsBase->type == json_integer))
				Acc.m_OwnsBase = JsonBool(pOwnsBase);
			else if(Acc.m_BaseId >= 0)
				Acc.m_OwnsBase = true;

			const json_value *pBaseTimerUpgrade = json_object_get(pObj, "base_timer_upgrade");
			if(pBaseTimerUpgrade && pBaseTimerUpgrade->type == json_integer)
				Acc.m_BaseTimerUpgradeLevel = std::max(0, (int)json_int_get(pBaseTimerUpgrade));

			const json_value *pHammerStrengthUpgrade = json_object_get(pObj, "hammer_strength_upgrade");
			if(pHammerStrengthUpgrade && pHammerStrengthUpgrade->type == json_integer)
				Acc.m_HammerStrengthUpgradeLevel = std::max(0, (int)json_int_get(pHammerStrengthUpgrade));

			const json_value *pHammerCritChanceUpgrade = json_object_get(pObj, "hammer_crit_chance_upgrade");
			if(pHammerCritChanceUpgrade && pHammerCritChanceUpgrade->type == json_integer)
				Acc.m_HammerCritChanceUpgradeLevel = std::max(0, (int)json_int_get(pHammerCritChanceUpgrade));

			const json_value *pHammerCritPowerUpgrade = json_object_get(pObj, "hammer_crit_power_upgrade");
			if(pHammerCritPowerUpgrade && pHammerCritPowerUpgrade->type == json_integer)
				Acc.m_HammerCritPowerUpgradeLevel = std::max(0, (int)json_int_get(pHammerCritPowerUpgrade));

			const json_value *pHammerStrengthUntil = json_object_get(pObj, "hammer_strength_until");
			if(pHammerStrengthUntil && pHammerStrengthUntil->type == json_integer)
				Acc.m_HammerStrengthUntil = (int64_t)json_int_get(pHammerStrengthUntil);

			const json_value *pHammerCritChanceUntil = json_object_get(pObj, "hammer_crit_chance_until");
			if(pHammerCritChanceUntil && pHammerCritChanceUntil->type == json_integer)
				Acc.m_HammerCritChanceUntil = (int64_t)json_int_get(pHammerCritChanceUntil);

			const json_value *pHammerCritPowerUntil = json_object_get(pObj, "hammer_crit_power_until");
			if(pHammerCritPowerUntil && pHammerCritPowerUntil->type == json_integer)
				Acc.m_HammerCritPowerUntil = (int64_t)json_int_get(pHammerCritPowerUntil);

			const json_value *pHammerLevelsV2 = json_object_get(pObj, "hammer_levels_v2");
			if(!pHammerLevelsV2 || !JsonBool(pHammerLevelsV2))
			{
				Acc.m_HammerStrengthUpgradeLevel = std::min(30, Acc.m_HammerStrengthUpgradeLevel * 3);
				Acc.m_HammerCritChanceUpgradeLevel = std::min(30, Acc.m_HammerCritChanceUpgradeLevel * 3);
				Acc.m_HammerCritPowerUpgradeLevel = std::min(30, Acc.m_HammerCritPowerUpgradeLevel * 3);
			}
			const json_value *pHammerMode = json_object_get(pObj, "hammer_mode");
			if(pHammerMode && pHammerMode->type == json_integer)
				Acc.m_HammerMode = std::clamp((int)json_int_get(pHammerMode), 0, 2);
			Acc.m_HammerCritChanceUntil = std::max(Acc.m_HammerCritChanceUntil, Acc.m_HammerCritPowerUntil);
			Acc.m_HammerCritPowerUntil = Acc.m_HammerCritChanceUntil;

			const json_value *pBaseShotgunPurchased = json_object_get(pObj, "base_shotgun_purchased");
			if(pBaseShotgunPurchased && (pBaseShotgunPurchased->type == json_boolean || pBaseShotgunPurchased->type == json_integer))
				Acc.m_BaseShotgunPurchased = JsonBool(pBaseShotgunPurchased);

			const json_value *pBaseGrenadePurchased = json_object_get(pObj, "base_grenade_purchased");
			if(pBaseGrenadePurchased && (pBaseGrenadePurchased->type == json_boolean || pBaseGrenadePurchased->type == json_integer))
				Acc.m_BaseGrenadePurchased = JsonBool(pBaseGrenadePurchased);

			const json_value *pBaseLaserPurchased = json_object_get(pObj, "base_laser_purchased");
			if(pBaseLaserPurchased && (pBaseLaserPurchased->type == json_boolean || pBaseLaserPurchased->type == json_integer))
				Acc.m_BaseLaserPurchased = JsonBool(pBaseLaserPurchased);

			const json_value *pBaseShotgunUses = json_object_get(pObj, "base_shotgun_uses");
			if(pBaseShotgunUses && pBaseShotgunUses->type == json_integer)
				Acc.m_BaseShotgunUses = std::max(0, (int)json_int_get(pBaseShotgunUses));
			else if(Acc.m_BaseShotgunPurchased)
				Acc.m_BaseShotgunUses = BRAINTEE_BASE_WEAPON_USES_PER_PURCHASE;

			const json_value *pBaseGrenadeUses = json_object_get(pObj, "base_grenade_uses");
			if(pBaseGrenadeUses && pBaseGrenadeUses->type == json_integer)
				Acc.m_BaseGrenadeUses = std::max(0, (int)json_int_get(pBaseGrenadeUses));
			else if(Acc.m_BaseGrenadePurchased)
				Acc.m_BaseGrenadeUses = BRAINTEE_BASE_WEAPON_USES_PER_PURCHASE;

			const json_value *pBaseLaserUses = json_object_get(pObj, "base_laser_uses");
			if(pBaseLaserUses && pBaseLaserUses->type == json_integer)
				Acc.m_BaseLaserUses = std::max(0, (int)json_int_get(pBaseLaserUses));
			else if(Acc.m_BaseLaserPurchased)
				Acc.m_BaseLaserUses = BRAINTEE_BASE_WEAPON_USES_PER_PURCHASE;

			Acc.m_BaseShotgunPurchased = Acc.m_BaseShotgunUses > 0;
			Acc.m_BaseGrenadePurchased = Acc.m_BaseGrenadeUses > 0;
			Acc.m_BaseLaserPurchased = Acc.m_BaseLaserUses > 0;

			const json_value *pBaseShotgunUntil = json_object_get(pObj, "base_shotgun_until");
			const json_value *pBaseGrenadeUntil = json_object_get(pObj, "base_grenade_until");
			const json_value *pBaseLaserUntil = json_object_get(pObj, "base_laser_until");
			if(pBaseShotgunUntil && pBaseShotgunUntil->type == json_integer)
				Acc.m_BaseShotgunUntil = std::max<int64_t>(0, json_int_get(pBaseShotgunUntil));
			else if(Acc.m_BaseShotgunUses > 0)
			{
				Acc.m_BaseShotgunUntil = time_timestamp() + 3 * 24 * 60 * 60;
				MigratedBaseWeapons = true;
			}
			if(pBaseGrenadeUntil && pBaseGrenadeUntil->type == json_integer)
				Acc.m_BaseGrenadeUntil = std::max<int64_t>(0, json_int_get(pBaseGrenadeUntil));
			else if(Acc.m_BaseGrenadeUses > 0)
			{
				Acc.m_BaseGrenadeUntil = time_timestamp() + 3 * 24 * 60 * 60;
				MigratedBaseWeapons = true;
			}
			if(pBaseLaserUntil && pBaseLaserUntil->type == json_integer)
				Acc.m_BaseLaserUntil = std::max<int64_t>(0, json_int_get(pBaseLaserUntil));
			else if(Acc.m_BaseLaserUses > 0)
			{
				Acc.m_BaseLaserUntil = time_timestamp() + 3 * 24 * 60 * 60;
				MigratedBaseWeapons = true;
			}

			const json_value *pBaseShotgunEnabled = json_object_get(pObj, "base_shotgun_enabled");
			if(pBaseShotgunEnabled && (pBaseShotgunEnabled->type == json_boolean || pBaseShotgunEnabled->type == json_integer))
				Acc.m_BaseShotgunEnabled = JsonBool(pBaseShotgunEnabled, true);

			const json_value *pBaseGrenadeEnabled = json_object_get(pObj, "base_grenade_enabled");
			if(pBaseGrenadeEnabled && (pBaseGrenadeEnabled->type == json_boolean || pBaseGrenadeEnabled->type == json_integer))
				Acc.m_BaseGrenadeEnabled = JsonBool(pBaseGrenadeEnabled, true);

			const json_value *pBaseLaserEnabled = json_object_get(pObj, "base_laser_enabled");
			if(pBaseLaserEnabled && (pBaseLaserEnabled->type == json_boolean || pBaseLaserEnabled->type == json_integer))
				Acc.m_BaseLaserEnabled = JsonBool(pBaseLaserEnabled, true);

			const json_value *pWeaponVacuumUntil = json_object_get(pObj, "weapon_vacuum_until");
			if(pWeaponVacuumUntil && pWeaponVacuumUntil->type == json_integer)
				Acc.m_WeaponVacuumUntil = (int64_t)json_int_get(pWeaponVacuumUntil);

			const json_value *pWeaponSwapperUntil = json_object_get(pObj, "weapon_swapper_until");
			if(pWeaponSwapperUntil && pWeaponSwapperUntil->type == json_integer)
				Acc.m_WeaponSwapperUntil = (int64_t)json_int_get(pWeaponSwapperUntil);

			const json_value *pWeaponHeliUntil = json_object_get(pObj, "weapon_heli_until");
			if(pWeaponHeliUntil && pWeaponHeliUntil->type == json_integer)
				Acc.m_WeaponHeliUntil = (int64_t)json_int_get(pWeaponHeliUntil);

			const json_value *pWeaponGorgoneUntil = json_object_get(pObj, "weapon_gorgone_until");
			if(pWeaponGorgoneUntil && pWeaponGorgoneUntil->type == json_integer)
				Acc.m_WeaponGorgoneUntil = (int64_t)json_int_get(pWeaponGorgoneUntil);
			const json_value *pWeaponTelekinesisUntil = json_object_get(pObj, "weapon_telekinesis_until");
			if(pWeaponTelekinesisUntil && pWeaponTelekinesisUntil->type == json_integer)
				Acc.m_WeaponTelekinesisUntil = (int64_t)json_int_get(pWeaponTelekinesisUntil);

			const json_value *pWeaponVacuumEnabled = json_object_get(pObj, "weapon_vacuum_enabled");
			if(pWeaponVacuumEnabled && (pWeaponVacuumEnabled->type == json_boolean || pWeaponVacuumEnabled->type == json_integer))
				Acc.m_WeaponVacuumEnabled = JsonBool(pWeaponVacuumEnabled, true);

			const json_value *pWeaponSwapperEnabled = json_object_get(pObj, "weapon_swapper_enabled");
			if(pWeaponSwapperEnabled && (pWeaponSwapperEnabled->type == json_boolean || pWeaponSwapperEnabled->type == json_integer))
				Acc.m_WeaponSwapperEnabled = JsonBool(pWeaponSwapperEnabled, true);

			const json_value *pWeaponHeliEnabled = json_object_get(pObj, "weapon_heli_enabled");
			if(pWeaponHeliEnabled && (pWeaponHeliEnabled->type == json_boolean || pWeaponHeliEnabled->type == json_integer))
				Acc.m_WeaponHeliEnabled = JsonBool(pWeaponHeliEnabled, true);

			const json_value *pWeaponGorgoneEnabled = json_object_get(pObj, "weapon_gorgone_enabled");
			if(pWeaponGorgoneEnabled && (pWeaponGorgoneEnabled->type == json_boolean || pWeaponGorgoneEnabled->type == json_integer))
				Acc.m_WeaponGorgoneEnabled = JsonBool(pWeaponGorgoneEnabled, true);
			const json_value *pWeaponTelekinesisEnabled = json_object_get(pObj, "weapon_telekinesis_enabled");
			if(pWeaponTelekinesisEnabled && (pWeaponTelekinesisEnabled->type == json_boolean || pWeaponTelekinesisEnabled->type == json_integer))
				Acc.m_WeaponTelekinesisEnabled = JsonBool(pWeaponTelekinesisEnabled, true);

			const json_value *pRespawn = json_object_get(pObj, "respawn_mode");
			if(pRespawn && pRespawn->type == json_integer)
				Acc.m_RespawnMode = (int)json_int_get(pRespawn);
			const json_value *pTutorialStage = json_object_get(pObj, "tutorial_stage");
			if(pTutorialStage && pTutorialStage->type == json_integer)
				Acc.m_TutorialStage = std::clamp((int)json_int_get(pTutorialStage), 0, 3);

			const json_value *pAutoLogin = json_object_get(pObj, "auto_login");
			if(pAutoLogin && (pAutoLogin->type == json_boolean || pAutoLogin->type == json_integer))
				Acc.m_AutoLogin = JsonBool(pAutoLogin, true);

			const json_value *pDoorTokens = json_object_get(pObj, "door_tokens");
			if(pDoorTokens && pDoorTokens->type == json_integer)
				Acc.m_DoorTokens = std::max(0, (int)json_int_get(pDoorTokens));

			const json_value *pDoorTokenEnabled = json_object_get(pObj, "door_token_enabled");
			if(pDoorTokenEnabled && (pDoorTokenEnabled->type == json_boolean || pDoorTokenEnabled->type == json_integer))
				Acc.m_DoorTokenEnabled = JsonBool(pDoorTokenEnabled);
			if(Acc.m_DoorTokens <= 0)
				Acc.m_DoorTokenEnabled = false;

			const json_value *pRconRole = json_object_get(pObj, "rcon_role");
			if(pRconRole && pRconRole->type == json_string)
				Acc.m_RconRole = ParseAccountRole(json_string_get(pRconRole));

			const json_value *pVanish = json_object_get(pObj, "vanish");
			if(pVanish && (pVanish->type == json_boolean || pVanish->type == json_integer))
				Acc.m_Vanish = JsonBool(pVanish);
			if(Acc.m_RconRole == EBrainTeeAccountRole::NONE)
				Acc.m_Vanish = false;

			const json_value *pAuthIp = json_object_get(pObj, "auth_ip");
			if(pAuthIp && pAuthIp->type == json_string)
				str_copy(Acc.m_aAuthIp, json_string_get(pAuthIp));

			const json_value *pTimeoutCode = json_object_get(pObj, "timeout_code");
			if(pTimeoutCode && pTimeoutCode->type == json_string)
				str_copy(Acc.m_aTimeoutCode, json_string_get(pTimeoutCode));

			const json_value *pTeamLeader = json_object_get(pObj, "team_leader");
			if(pTeamLeader && pTeamLeader->type == json_string)
				str_copy(Acc.m_aTeamLeaderLogin, json_string_get(pTeamLeader));

			const json_value *pMembers = json_object_get(pObj, "members");
			if(pMembers && pMembers->type == json_array)
			{
				for(int m = 0; m < json_array_length(pMembers); m++)
				{
					const json_value *pMember = json_array_get(pMembers, m);
					if(pMember && pMember->type == json_string)
						Acc.m_Members.emplace_back(json_string_get(pMember));
				}
			}

			const json_value *pBrainTees = json_object_get(pObj, "braintees");
			if(pBrainTees && pBrainTees->type == json_array)
			{
				for(int b = 0; b < json_array_length(pBrainTees); b++)
				{
					const json_value *pSlot = json_array_get(pBrainTees, b);
					if(!pSlot || pSlot->type != json_object)
						continue;

					SBrainTeeSavedSlot Saved;
					const json_value *pId = json_object_get(pSlot, "id");
					if(pId && pId->type == json_string)
						str_copy(Saved.m_aDefinitionId, json_string_get(pId));

					const json_value *pSlotIndex = json_object_get(pSlot, "slot");
					if(pSlotIndex && pSlotIndex->type == json_integer)
						Saved.m_SlotIndex = (int)json_int_get(pSlotIndex);

					const json_value *pPurchased = json_object_get(pSlot, "purchased");
					if(pPurchased && (pPurchased->type == json_boolean || pPurchased->type == json_integer))
						Saved.m_Purchased = JsonBool(pPurchased);

					const json_value *pRainbow = json_object_get(pSlot, "rainbow");
					if(pRainbow && (pRainbow->type == json_boolean || pRainbow->type == json_integer))
						Saved.m_Mutation = JsonBool(pRainbow) ? EBrainTeeMutation::RAINBOW : EBrainTeeMutation::NONE;

					const json_value *pMutation = json_object_get(pSlot, "mutation");
					if(pMutation && pMutation->type == json_string)
					{
						const char *pMutationName = json_string_get(pMutation);
						if(str_comp_nocase(pMutationName, "rainbow") == 0)
							Saved.m_Mutation = EBrainTeeMutation::RAINBOW;
						else if(str_comp_nocase(pMutationName, "radiation") == 0)
							Saved.m_Mutation = EBrainTeeMutation::RADIATION;
						else if(str_comp_nocase(pMutationName, "fire") == 0)
							Saved.m_Mutation = EBrainTeeMutation::FIRE;
						else
							Saved.m_Mutation = EBrainTeeMutation::NONE;
					}

					const json_value *pStored = json_object_get(pSlot, "stored");
					if(pStored && pStored->type == json_integer)
						Saved.m_StoredBalance = (int)json_int_get(pStored);

					if(Saved.m_aDefinitionId[0] && Saved.m_SlotIndex >= 0 && Acc.m_SavedBaseBrainTees.size() < 256)
						Acc.m_SavedBaseBrainTees.push_back(Saved);
				}
			}

			Acc.m_SessionClientId = -1;
			m_Accounts[Acc.m_aLogin] = Acc;
			BrainTeeDbg("LoadFromDisk: account '%s' base_id=%d owns_base=%d braintees=%d balance=%d",
				Acc.m_aLogin, Acc.m_BaseId, Acc.m_OwnsBase ? 1 : 0, (int)Acc.m_SavedBaseBrainTees.size(), Acc.m_Balance);
		}
	}

	json_value_free(pRoot);

	for(auto &Entry : m_Accounts)
	{
		SBrainTeeAccount &Acc = Entry.second;
		if(Acc.m_aTeamLeaderLogin[0])
			continue;
		for(const auto &OwnerEntry : m_Accounts)
		{
			const SBrainTeeAccount &Owner = OwnerEntry.second;
			for(const std::string &Member : Owner.m_Members)
			{
				if(Member == Acc.m_aLogin)
				{
					str_copy(Acc.m_aTeamLeaderLogin, Owner.m_aLogin);
					if(!Acc.m_OwnsBase && Acc.m_BaseId == Owner.m_BaseId)
						Acc.m_BaseId = -1;
					break;
				}
			}
		}
	}

	log_info("braintee", "loaded %d accounts", (int)m_Accounts.size());
	if(MigratedLegacyVip || MigratedBaseWeapons)
	{
		if(MigratedLegacyVip)
			log_info("braintee", "migrating legacy permanent VIP accounts to 30-day VIP");
		if(MigratedBaseWeapons)
			log_info("braintee", "migrating base weapon uses to 3-day rentals");
		SaveToDisk();
	}
	BrainTeeDbg("LoadFromDisk: done (%d accounts)", (int)m_Accounts.size());
	return true;
}

bool CBrainTeeAccountManager::SaveToDisk() const
{
	BrainTeeDbg("SaveToDisk: begin (%d accounts)", (int)m_Accounts.size());
	if(!m_pStorage)
	{
		BrainTeeDbg("SaveToDisk: FAIL no storage");
		return false;
	}

	IOHANDLE File = m_pStorage->OpenFile(ACCOUNT_FILE, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
	{
		BrainTeeDbg("SaveToDisk: FAIL open '%s'", ACCOUNT_FILE);
		return false;
	}

	static const char aHeader[] = "{\n  \"accounts\": [\n";
	io_write(File, aHeader, str_length(aHeader));

	bool First = true;
	for(const auto &Entry : m_Accounts)
	{
		const SBrainTeeAccount &Acc = Entry.second;
		char aLogin[256];
		char aPasswordHash[256];
		char aAuthIp[128];
		char aTimeoutCode[256];
		char aTeamLeader[256];
		EscapeAccountJson(aLogin, sizeof(aLogin), Acc.m_aLogin);
		EscapeAccountJson(aPasswordHash, sizeof(aPasswordHash), Acc.m_aPasswordHash);
		EscapeAccountJson(aAuthIp, sizeof(aAuthIp), Acc.m_aAuthIp);
		EscapeAccountJson(aTimeoutCode, sizeof(aTimeoutCode), Acc.m_aTimeoutCode);
		EscapeAccountJson(aTeamLeader, sizeof(aTeamLeader), Acc.m_aTeamLeaderLogin);
		char aBuf[4096];
		str_format(aBuf, sizeof(aBuf),
			"%s    {\"login\":\"%s\",\"password_hash\":\"%s\",\"balance\":%d,\"rubles\":%d,\"vip\":%s,\"vip_until\":%lld,\"vip_prefix_enabled\":%s,\"base_id\":%d,\"owns_base\":%s,\"base_timer_upgrade\":%d,\"hammer_strength_upgrade\":%d,\"hammer_crit_chance_upgrade\":%d,\"hammer_crit_power_upgrade\":%d,\"hammer_strength_until\":%lld,\"hammer_crit_chance_until\":%lld,\"hammer_crit_power_until\":%lld,\"hammer_levels_v2\":true,\"hammer_mode\":%d,\"base_shotgun_purchased\":%s,\"base_grenade_purchased\":%s,\"base_laser_purchased\":%s,\"base_shotgun_uses\":%d,\"base_grenade_uses\":%d,\"base_laser_uses\":%d,\"base_shotgun_enabled\":%s,\"base_grenade_enabled\":%s,\"base_laser_enabled\":%s,\"weapon_vacuum_until\":%lld,\"weapon_swapper_until\":%lld,\"weapon_heli_until\":%lld,\"weapon_gorgone_until\":%lld,\"weapon_telekinesis_until\":%lld,\"weapon_vacuum_enabled\":%s,\"weapon_swapper_enabled\":%s,\"weapon_heli_enabled\":%s,\"weapon_gorgone_enabled\":%s,\"weapon_telekinesis_enabled\":%s,\"respawn_mode\":%d,\"tutorial_stage\":%d,\"auto_login\":%s,\"door_tokens\":%d,\"door_token_enabled\":%s,\"rcon_role\":\"%s\",\"vanish\":%s,\"auth_ip\":\"%s\",\"timeout_code\":\"%s\",\"team_leader\":\"%s\",\"members\":[",
			First ? "" : ",\n", aLogin, aPasswordHash, Acc.m_Balance, Acc.m_Rubles, Acc.IsVipActive() ? "true" : "false", (long long)Acc.m_VipUntil, Acc.m_VipPrefixEnabled ? "true" : "false", Acc.m_BaseId, Acc.m_OwnsBase ? "true" : "false",
			Acc.m_BaseTimerUpgradeLevel, Acc.m_HammerStrengthUpgradeLevel, Acc.m_HammerCritChanceUpgradeLevel, Acc.m_HammerCritPowerUpgradeLevel,
			(long long)Acc.m_HammerStrengthUntil, (long long)Acc.m_HammerCritChanceUntil, (long long)Acc.m_HammerCritPowerUntil, Acc.m_HammerMode,
			Acc.m_BaseShotgunPurchased ? "true" : "false", Acc.m_BaseGrenadePurchased ? "true" : "false", Acc.m_BaseLaserPurchased ? "true" : "false",
			Acc.m_BaseShotgunUses, Acc.m_BaseGrenadeUses, Acc.m_BaseLaserUses,
			Acc.m_BaseShotgunEnabled ? "true" : "false", Acc.m_BaseGrenadeEnabled ? "true" : "false", Acc.m_BaseLaserEnabled ? "true" : "false",
			(long long)Acc.m_WeaponVacuumUntil, (long long)Acc.m_WeaponSwapperUntil, (long long)Acc.m_WeaponHeliUntil, (long long)Acc.m_WeaponGorgoneUntil, (long long)Acc.m_WeaponTelekinesisUntil,
			Acc.m_WeaponVacuumEnabled ? "true" : "false", Acc.m_WeaponSwapperEnabled ? "true" : "false", Acc.m_WeaponHeliEnabled ? "true" : "false", Acc.m_WeaponGorgoneEnabled ? "true" : "false", Acc.m_WeaponTelekinesisEnabled ? "true" : "false",
			Acc.m_RespawnMode, Acc.m_TutorialStage, Acc.m_AutoLogin ? "true" : "false", Acc.m_DoorTokens, Acc.m_DoorTokenEnabled ? "true" : "false", AccountRoleName(Acc.m_RconRole), Acc.m_Vanish ? "true" : "false",
			aAuthIp, aTimeoutCode, aTeamLeader);
		io_write(File, aBuf, str_length(aBuf));
		First = false;

		for(size_t m = 0; m < Acc.m_Members.size(); m++)
		{
			char aEscapedMember[256];
			EscapeAccountJson(aEscapedMember, sizeof(aEscapedMember), Acc.m_Members[m].c_str());
			char aMember[320];
			str_format(aMember, sizeof(aMember), "%s\"%s\"", m == 0 ? "" : ",", aEscapedMember);
			io_write(File, aMember, str_length(aMember));
		}

		char aBrainTeeHeader[256];
		str_format(aBrainTeeHeader, sizeof(aBrainTeeHeader),
			"],\"base_shotgun_until\":%lld,\"base_grenade_until\":%lld,\"base_laser_until\":%lld,\"braintees\":[",
			(long long)Acc.m_BaseShotgunUntil, (long long)Acc.m_BaseGrenadeUntil, (long long)Acc.m_BaseLaserUntil);
		io_write(File, aBrainTeeHeader, str_length(aBrainTeeHeader));

		for(size_t b = 0; b < Acc.m_SavedBaseBrainTees.size(); b++)
		{
			const SBrainTeeSavedSlot &Slot = Acc.m_SavedBaseBrainTees[b];
			char aEscapedId[256];
			EscapeAccountJson(aEscapedId, sizeof(aEscapedId), Slot.m_aDefinitionId);
			char aSlot[256];
			const char *pMutation = "none";
			if(Slot.m_Mutation == EBrainTeeMutation::RAINBOW)
				pMutation = "rainbow";
			else if(Slot.m_Mutation == EBrainTeeMutation::RADIATION)
				pMutation = "radiation";
			else if(Slot.m_Mutation == EBrainTeeMutation::FIRE)
				pMutation = "fire";
			str_format(aSlot, sizeof(aSlot),
				"%s{\"id\":\"%s\",\"slot\":%d,\"purchased\":%s,\"rainbow\":%s,\"mutation\":\"%s\",\"stored\":%d}",
				b == 0 ? "" : ",", aEscapedId, Slot.m_SlotIndex, Slot.m_Purchased ? "true" : "false",
				Slot.m_Mutation == EBrainTeeMutation::RAINBOW ? "true" : "false", pMutation, Slot.m_StoredBalance);
			io_write(File, aSlot, str_length(aSlot));
		}

		static const char aAccountEnd[] = "]}";
		io_write(File, aAccountEnd, str_length(aAccountEnd));
	}

	static const char aFooter[] = "\n  ]\n}\n";
	io_write(File, aFooter, str_length(aFooter));
	io_close(File);
	BrainTeeDbg("SaveToDisk: done -> '%s'", ACCOUNT_FILE);
	return true;
}

bool CBrainTeeAccountManager::Register(const char *pLogin, const char *pPassword, std::string &ErrorOut)
{
	if(!pLogin || str_length(pLogin) < 3)
	{
		ErrorOut = "Login must be at least 3 characters";
		return false;
	}
	if(!pPassword || str_length(pPassword) < 4)
	{
		ErrorOut = "Password must be at least 4 characters";
		return false;
	}
	if(m_Accounts.find(pLogin) != m_Accounts.end())
	{
		ErrorOut = "Login already exists";
		return false;
	}

	SBrainTeeAccount Acc;
	str_copy(Acc.m_aLogin, pLogin);
	HashPassword(pPassword, Acc.m_aPasswordHash, sizeof(Acc.m_aPasswordHash));
	Acc.m_Balance = BRAINTEE_START_BALANCE;
	Acc.m_BaseId = -1;
	Acc.m_RespawnMode = 0;
	Acc.m_SessionClientId = -1;
	m_Accounts[pLogin] = Acc;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::Login(int ClientId, const char *pLogin, const char *pPassword, std::string &ErrorOut)
{
	auto It = m_Accounts.find(pLogin);
	if(It == m_Accounts.end())
	{
		ErrorOut = "Account not found";
		return false;
	}

	char aHash[128];
	HashPassword(pPassword, aHash, sizeof(aHash));
	if(str_comp(It->second.m_aPasswordHash, aHash) != 0)
	{
		ErrorOut = "Wrong password";
		return false;
	}

	if(It->second.m_SessionClientId >= 0 && It->second.m_SessionClientId != ClientId && IsActiveSession(*this, It->second))
	{
		ErrorOut = "This account is already logged in on the server";
		return false;
	}

	if(It->second.m_SessionClientId >= 0 && It->second.m_SessionClientId != ClientId)
		It->second.m_SessionClientId = -1;

	It->second.m_SessionClientId = ClientId;
	m_ClientLogins[ClientId] = pLogin;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::TryAutoLogin(int ClientId, const NETADDR *pAddr, const char *pTimeoutCode)
{
	if(IsLoggedIn(ClientId) || !pAddr || !pTimeoutCode || !pTimeoutCode[0])
		return false;

	for(auto &Entry : m_Accounts)
	{
		SBrainTeeAccount &Acc = Entry.second;
		if(!Acc.m_aTimeoutCode[0] || !Acc.m_aAuthIp[0])
			continue;
		if(str_comp(Acc.m_aTimeoutCode, pTimeoutCode) != 0)
			continue;
		if(!IpMatchesStored(pAddr, Acc.m_aAuthIp))
			continue;
		if(Acc.m_SessionClientId >= 0 && Acc.m_SessionClientId != ClientId && IsActiveSession(*this, Acc))
			return false;

		if(Acc.m_SessionClientId >= 0 && Acc.m_SessionClientId != ClientId)
			Acc.m_SessionClientId = -1;

		Acc.m_SessionClientId = ClientId;
		m_ClientLogins[ClientId] = Acc.m_aLogin;
		return true;
	}

	return false;
}

void CBrainTeeAccountManager::UpdateSessionCredentials(int ClientId, const NETADDR *pAddr, const char *pTimeoutCode)
{
	SBrainTeeAccount *pAcc = GetByClient(ClientId);
	if(!pAcc || !pAddr)
		return;

	FormatClientIp(pAddr, pAcc->m_aAuthIp, sizeof(pAcc->m_aAuthIp));
	if(pTimeoutCode && pTimeoutCode[0])
		str_copy(pAcc->m_aTimeoutCode, pTimeoutCode);
	SaveToDisk();
}

void CBrainTeeAccountManager::ProcessDuplicateSessions(IServer *pServer)
{
	if(!pServer)
		return;

	std::unordered_map<std::string, int> ActiveLogins;
	for(const auto &Entry : m_ClientLogins)
	{
		const int ClientId = Entry.first;
		const std::string &Login = Entry.second;
		if(!pServer->ClientIngame(ClientId))
			continue;

		auto It = ActiveLogins.find(Login);
		if(It == ActiveLogins.end())
		{
			ActiveLogins[Login] = ClientId;
			continue;
		}

		const int KickId = std::max(It->second, ClientId);
		pServer->Kick(KickId, "Nice Try :D");
		if(It->second == KickId)
			ActiveLogins[Login] = std::min(It->second, ClientId);
	}
}

void CBrainTeeAccountManager::Logout(int ClientId)
{
	auto It = m_ClientLogins.find(ClientId);
	if(It == m_ClientLogins.end())
		return;

	auto AccIt = m_Accounts.find(It->second);
	if(AccIt != m_Accounts.end())
		AccIt->second.m_SessionClientId = -1;

	m_ClientLogins.erase(It);
}

void CBrainTeeAccountManager::OnDisconnect(int ClientId)
{
	Logout(ClientId);
	ClearInvitesForClient(ClientId);
}

const SBrainTeeAccount *CBrainTeeAccountManager::GetByClient(int ClientId) const
{
	auto It = m_ClientLogins.find(ClientId);
	if(It == m_ClientLogins.end())
		return nullptr;
	return GetByLogin(It->second.c_str());
}

SBrainTeeAccount *CBrainTeeAccountManager::GetByClient(int ClientId)
{
	auto It = m_ClientLogins.find(ClientId);
	if(It == m_ClientLogins.end())
		return nullptr;
	return GetByLogin(It->second.c_str());
}

const SBrainTeeAccount *CBrainTeeAccountManager::GetByLogin(const char *pLogin) const
{
	if(!pLogin)
		return nullptr;
	auto It = m_Accounts.find(pLogin);
	return It == m_Accounts.end() ? nullptr : &It->second;
}

SBrainTeeAccount *CBrainTeeAccountManager::GetByLogin(const char *pLogin)
{
	if(!pLogin)
		return nullptr;
	auto It = m_Accounts.find(pLogin);
	return It == m_Accounts.end() ? nullptr : &It->second;
}

bool CBrainTeeAccountManager::IsLoggedIn(int ClientId) const
{
	return GetByClient(ClientId) != nullptr;
}

int CBrainTeeAccountManager::Balance(int ClientId) const
{
	const SBrainTeeAccount *pAcc = GetByClient(ClientId);
	return pAcc ? pAcc->m_Balance : 0;
}

bool CBrainTeeAccountManager::AddBalance(const char *pLogin, int Amount)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_Balance += Amount;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBalance(const char *pLogin, int Amount)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_Balance = std::max(0, Amount);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SpendBalance(const char *pLogin, int Amount)
{
	if(Amount < 0)
		return false;

	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || pAcc->m_Balance < Amount)
		return false;

	pAcc->m_Balance -= Amount;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::AddRubles(const char *pLogin, int Amount)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_Rubles = std::max(0, pAcc->m_Rubles + Amount);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetRubles(const char *pLogin, int Amount)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_Rubles = std::max(0, Amount);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SpendRubles(const char *pLogin, int Amount)
{
	if(Amount < 0)
		return false;

	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || pAcc->m_Rubles < Amount)
		return false;

	pAcc->m_Rubles -= Amount;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetVipUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_VipUntil = std::max<int64_t>(0, Until);
	if(!pAcc->IsVipActive())
		pAcc->m_VipPrefixEnabled = false;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetVipPrefixEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || !pAcc->IsVipActive())
		return false;
	pAcc->m_VipPrefixEnabled = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::AddDoorTokens(const char *pLogin, int Amount)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_DoorTokens = std::max(0, pAcc->m_DoorTokens + Amount);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SpendDoorToken(const char *pLogin)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || pAcc->m_DoorTokens <= 0)
		return false;
	pAcc->m_DoorTokens--;
	if(pAcc->m_DoorTokens <= 0)
		pAcc->m_DoorTokenEnabled = false;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetDoorTokenEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_DoorTokenEnabled = Enabled && pAcc->m_DoorTokens > 0;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::Transfer(const char *pFromLogin, const char *pToLogin, int Amount, std::string &ErrorOut)
{
	if(Amount <= 0)
	{
		ErrorOut = "Amount must be positive";
		return false;
	}
	SBrainTeeAccount *pFrom = GetByLogin(pFromLogin);
	SBrainTeeAccount *pTo = GetByLogin(pToLogin);
	if(!pFrom || !pTo)
	{
		ErrorOut = "Аккаунт не найден";
		return false;
	}
	if(pFrom->m_Balance < Amount)
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	pFrom->m_Balance -= Amount;
	pTo->m_Balance += Amount;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBase(const char *pLogin, int BaseId)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseId = BaseId;
	pAcc->m_OwnsBase = BaseId >= 0;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::ClearBaseOwnership(const char *pLogin)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseId = -1;
	pAcc->m_OwnsBase = false;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetSavedBaseBrainTees(const char *pLogin, const std::vector<SBrainTeeSavedSlot> &Slots)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_SavedBaseBrainTees = Slots;
	SaveToDisk();
	return true;
}

const std::vector<SBrainTeeSavedSlot> *CBrainTeeAccountManager::GetSavedBaseBrainTees(const char *pLogin) const
{
	const SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return nullptr;
	return &pAcc->m_SavedBaseBrainTees;
}

bool CBrainTeeAccountManager::SetBaseTimerUpgradeLevel(const char *pLogin, int Level)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseTimerUpgradeLevel = std::max(0, Level);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetHammerStrengthUpgradeLevel(const char *pLogin, int Level)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerStrengthUpgradeLevel = std::max(0, Level);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetHammerCritChanceUpgradeLevel(const char *pLogin, int Level)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerCritChanceUpgradeLevel = std::max(0, Level);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetHammerCritPowerUpgradeLevel(const char *pLogin, int Level)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerCritPowerUpgradeLevel = std::max(0, Level);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetHammerStrengthUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerStrengthUntil = std::max<int64_t>(0, Until);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetHammerCritChanceUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerCritChanceUntil = std::max<int64_t>(0, Until);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetHammerCritPowerUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerCritPowerUntil = std::max<int64_t>(0, Until);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseShotgunPurchased(const char *pLogin, bool Purchased)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseShotgunPurchased = Purchased;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseGrenadePurchased(const char *pLogin, bool Purchased)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseGrenadePurchased = Purchased;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseLaserPurchased(const char *pLogin, bool Purchased)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseLaserPurchased = Purchased;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseShotgunUses(const char *pLogin, int Uses)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseShotgunUses = std::max(0, Uses);
	pAcc->m_BaseShotgunPurchased = pAcc->m_BaseShotgunUses > 0;
	if(!pAcc->m_BaseShotgunPurchased)
		pAcc->m_BaseShotgunEnabled = false;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseGrenadeUses(const char *pLogin, int Uses)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseGrenadeUses = std::max(0, Uses);
	pAcc->m_BaseGrenadePurchased = pAcc->m_BaseGrenadeUses > 0;
	if(!pAcc->m_BaseGrenadePurchased)
		pAcc->m_BaseGrenadeEnabled = false;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseLaserUses(const char *pLogin, int Uses)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseLaserUses = std::max(0, Uses);
	pAcc->m_BaseLaserPurchased = pAcc->m_BaseLaserUses > 0;
	if(!pAcc->m_BaseLaserPurchased)
		pAcc->m_BaseLaserEnabled = false;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseShotgunEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseShotgunEnabled = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseGrenadeEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseGrenadeEnabled = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseLaserEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseLaserEnabled = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponVacuumUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponVacuumUntil = std::max<int64_t>(0, Until);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponSwapperUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponSwapperUntil = std::max<int64_t>(0, Until);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponHeliUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponHeliUntil = std::max<int64_t>(0, Until);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponGorgoneUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponGorgoneUntil = std::max<int64_t>(0, Until);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponTelekinesisUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponTelekinesisUntil = std::max<int64_t>(0, Until);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponVacuumEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponVacuumEnabled = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponSwapperEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponSwapperEnabled = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponHeliEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponHeliEnabled = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponGorgoneEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponGorgoneEnabled = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetWeaponTelekinesisEnabled(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponTelekinesisEnabled = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetRespawnMode(const char *pLogin, int Mode)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_RespawnMode = Mode;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetTutorialStage(const char *pLogin, int Stage)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_TutorialStage = std::clamp(Stage, 0, 3);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBaseShotgunUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseShotgunUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CBrainTeeAccountManager::SetBaseGrenadeUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseGrenadeUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CBrainTeeAccountManager::SetBaseLaserUntil(const char *pLogin, int64_t Until)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseLaserUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CBrainTeeAccountManager::SetHammerMode(const char *pLogin, int Mode)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerMode = std::clamp(Mode, 0, 2);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetAutoLogin(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_AutoLogin = Enabled;
	if(!Enabled)
	{
		pAcc->m_aAuthIp[0] = '\0';
		pAcc->m_aTimeoutCode[0] = '\0';
	}
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetRconRole(const char *pLogin, EBrainTeeAccountRole Role)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_RconRole = Role;
	if(Role == EBrainTeeAccountRole::NONE)
		pAcc->m_Vanish = false;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetVanish(const char *pLogin, bool Enabled)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_Vanish = Enabled;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::IsVanished(int ClientId) const
{
	const SBrainTeeAccount *pAcc = GetByClient(ClientId);
	return pAcc && pAcc->m_Vanish;
}

bool CBrainTeeAccountManager::AddTeamMember(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut)
{
	SBrainTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	SBrainTeeAccount *pMember = GetByLogin(pMemberLogin);
	if(!pOwner || !pMember)
	{
		ErrorOut = "Account not found";
		return false;
	}
	if(pOwner->m_BaseId < 0)
	{
		ErrorOut = "You don't own a base";
		return false;
	}
	if(pMember->m_aTeamLeaderLogin[0])
	{
		ErrorOut = "That player is already in a team";
		return false;
	}
	for(const std::string &Member : pOwner->m_Members)
	{
		if(Member == pMemberLogin)
			return true;
	}
	pOwner->m_Members.emplace_back(pMemberLogin);
	str_copy(pMember->m_aTeamLeaderLogin, pOwnerLogin);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SendTeamInvite(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut)
{
	const SBrainTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	const SBrainTeeAccount *pMember = GetByLogin(pMemberLogin);
	if(!pOwner || !pMember)
	{
		ErrorOut = "Account not found";
		return false;
	}
	if(pOwner->m_BaseId < 0)
	{
		ErrorOut = "You don't own a base";
		return false;
	}
	if(str_comp(pOwnerLogin, pMemberLogin) == 0)
	{
		ErrorOut = "You can't invite yourself";
		return false;
	}
	if(pMember->m_aTeamLeaderLogin[0])
	{
		ErrorOut = "That player is already in a team";
		return false;
	}
	if(IsTeamMember(pOwnerLogin, pMemberLogin))
	{
		ErrorOut = "That player is already in your team";
		return false;
	}

	const int MemberClientId = FindClientByLogin(pMemberLogin);
	if(MemberClientId < 0)
	{
		ErrorOut = "That player is not online";
		return false;
	}

	for(const SBrainTeeTeamInvite &Invite : m_PendingInvites[MemberClientId])
	{
		if(str_comp(Invite.m_aFromLogin, pOwnerLogin) == 0)
			return true;
	}

	SBrainTeeTeamInvite Invite;
	str_copy(Invite.m_aFromLogin, pOwnerLogin);
	m_PendingInvites[MemberClientId].push_back(Invite);
	return true;
}

bool CBrainTeeAccountManager::AcceptTeamInvite(int ClientId, const char *pFromLogin, std::string &ErrorOut)
{
	const SBrainTeeAccount *pMember = GetByClient(ClientId);
	if(!pMember)
	{
		ErrorOut = "You must be logged in";
		return false;
	}

	auto It = m_PendingInvites.find(ClientId);
	if(It == m_PendingInvites.end() || It->second.empty())
	{
		ErrorOut = "No pending team invites";
		return false;
	}

	int InviteIndex = -1;
	if(pFromLogin && pFromLogin[0])
	{
		for(size_t i = 0; i < It->second.size(); i++)
		{
			if(str_comp(It->second[i].m_aFromLogin, pFromLogin) == 0)
			{
				InviteIndex = (int)i;
				break;
			}
		}
		if(InviteIndex < 0)
		{
			ErrorOut = "No invite from that player";
			return false;
		}
	}
	else
	{
		InviteIndex = (int)It->second.size() - 1;
	}

	const char *pOwnerLogin = It->second[InviteIndex].m_aFromLogin;
	It->second.erase(It->second.begin() + InviteIndex);
	if(It->second.empty())
		m_PendingInvites.erase(It);

	return AddTeamMember(pOwnerLogin, pMember->m_aLogin, ErrorOut);
}

bool CBrainTeeAccountManager::DeclineTeamInvite(int ClientId, const char *pFromLogin, std::string &ErrorOut)
{
	auto It = m_PendingInvites.find(ClientId);
	if(It == m_PendingInvites.end() || It->second.empty())
	{
		ErrorOut = "No pending team invites";
		return false;
	}

	if(pFromLogin && pFromLogin[0])
	{
		bool Erased = false;
		for(auto InviteIt = It->second.begin(); InviteIt != It->second.end(); ++InviteIt)
		{
			if(str_comp(InviteIt->m_aFromLogin, pFromLogin) == 0)
			{
				It->second.erase(InviteIt);
				Erased = true;
				break;
			}
		}
		if(!Erased)
		{
			ErrorOut = "No invite from that player";
			return false;
		}
	}
	else
	{
		It->second.pop_back();
	}

	if(It->second.empty())
		m_PendingInvites.erase(It);
	return true;
}

bool CBrainTeeAccountManager::RemoveTeamMember(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut)
{
	SBrainTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	SBrainTeeAccount *pMember = GetByLogin(pMemberLogin);
	if(!pOwner || !pMember)
	{
		ErrorOut = "Account not found";
		return false;
	}

	bool Found = false;
	for(auto MemberIt = pOwner->m_Members.begin(); MemberIt != pOwner->m_Members.end(); ++MemberIt)
	{
		if(*MemberIt == pMemberLogin)
		{
			pOwner->m_Members.erase(MemberIt);
			Found = true;
			break;
		}
	}
	if(!Found)
	{
		ErrorOut = "That player is not in your team";
		return false;
	}

	if(str_comp(pMember->m_aTeamLeaderLogin, pOwnerLogin) == 0)
		pMember->m_aTeamLeaderLogin[0] = '\0';
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::LeaveTeam(const char *pMemberLogin, std::string &ErrorOut)
{
	SBrainTeeAccount *pMember = GetByLogin(pMemberLogin);
	if(!pMember || !pMember->m_aTeamLeaderLogin[0])
	{
		ErrorOut = "You are not in a team";
		return false;
	}
	return RemoveTeamMember(pMember->m_aTeamLeaderLogin, pMemberLogin, ErrorOut);
}

bool CBrainTeeAccountManager::IsTeammateOf(const char *pOwnerLogin, const char *pMemberLogin) const
{
	if(!pOwnerLogin || !pMemberLogin || !pOwnerLogin[0] || !pMemberLogin[0])
		return false;
	if(str_comp(pOwnerLogin, pMemberLogin) == 0)
		return true;
	return IsTeamMember(pOwnerLogin, pMemberLogin);
}

bool CBrainTeeAccountManager::AreTeammates(const char *pLoginA, const char *pLoginB) const
{
	if(!pLoginA || !pLoginB || !pLoginA[0] || !pLoginB[0])
		return false;
	if(str_comp(pLoginA, pLoginB) == 0)
		return true;
	if(IsTeammateOf(pLoginA, pLoginB) || IsTeammateOf(pLoginB, pLoginA))
		return true;

	const SBrainTeeAccount *pA = GetByLogin(pLoginA);
	const SBrainTeeAccount *pB = GetByLogin(pLoginB);
	if(!pA || !pB)
		return false;

	if(pA->m_aTeamLeaderLogin[0] && pB->m_aTeamLeaderLogin[0] &&
		str_comp(pA->m_aTeamLeaderLogin, pB->m_aTeamLeaderLogin) == 0)
		return true;

	return false;
}

int CBrainTeeAccountManager::FindClientByLogin(const char *pLogin) const
{
	if(!pLogin || !pLogin[0])
		return -1;
	for(const auto &Entry : m_ClientLogins)
	{
		if(Entry.second == pLogin)
			return Entry.first;
	}
	return -1;
}

void CBrainTeeAccountManager::ClearInvitesForClient(int ClientId)
{
	m_PendingInvites.erase(ClientId);
	for(auto &Entry : m_PendingInvites)
	{
		auto &Invites = Entry.second;
		for(auto InviteIt = Invites.begin(); InviteIt != Invites.end();)
		{
			const SBrainTeeAccount *pOwner = GetByLogin(InviteIt->m_aFromLogin);
			if(!pOwner || pOwner->m_SessionClientId == ClientId)
				InviteIt = Invites.erase(InviteIt);
			else
				++InviteIt;
		}
	}
}

bool CBrainTeeAccountManager::IsTeamMember(const char *pOwnerLogin, const char *pMemberLogin) const
{
	const SBrainTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	if(!pOwner)
		return false;
	for(const std::string &Member : pOwner->m_Members)
	{
		if(Member == pMemberLogin)
			return true;
	}
	return false;
}

bool CBrainTeeAccountManager::CanAccessBase(const char *pLogin, int BaseId) const
{
	const SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || !pAcc->m_OwnsBase || pAcc->m_BaseId != BaseId)
		return false;
	return true;
}
