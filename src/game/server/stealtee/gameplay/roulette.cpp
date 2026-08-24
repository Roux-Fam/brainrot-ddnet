#include <game/server/stealtee/gameplay/roulette.h>

#include <game/server/stealtee/accounts/account.h>
#include <game/server/stealtee/gameplay/entity.h>
#include <game/server/stealtee/core/stealtee.h>
#include <game/server/stealtee/gameplay/mount.h>
#include <game/server/stealtee/gameplay/tiles.h>

#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <base/io.h>
#include <base/log.h>
#include <base/time.h>

#include <game/prng.h>
#include <game/mapitems.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>

#include <generated/protocol.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iterator>
#include <limits>
#include <sstream>

namespace
{
const int s_aEuropeanWheel[] = {
	0, 32, 15, 19, 4, 21, 2, 25, 17, 34, 6, 27, 13, 36, 11, 30, 8, 23, 10,
	5, 24, 16, 33, 1, 20, 14, 31, 9, 22, 18, 29, 7, 28, 12, 35, 3, 26};

int64_t NormalizeStoredBalance(int64_t Value)
{
	if(Value >= 0)
		return Value;
	if(Value >= std::numeric_limits<int32_t>::min())
		return Value + (int64_t{1} << 32);
	return 0;
}

int64_t MultiplyClamped(int64_t Value, int Multiplier)
{
	if(Value <= 0 || Multiplier <= 0)
		return 0;
	if(Value > std::numeric_limits<int64_t>::max() / Multiplier)
		return std::numeric_limits<int64_t>::max();
	return Value * Multiplier;
}

bool IsRedNumber(int Number)
{
	switch(Number)
	{
	case 1:
	case 3:
	case 5:
	case 7:
	case 9:
	case 12:
	case 14:
	case 16:
	case 18:
	case 19:
	case 21:
	case 23:
	case 25:
	case 27:
	case 30:
	case 32:
	case 34:
	case 36:
		return true;
	default:
		return false;
	}
}

const char *ResultColor(int Number)
{
	if(Number == 0)
		return "зеро";
	return IsRedNumber(Number) ? "красное" : "чёрное";
}

const char *BetName(int Tile)
{
	switch(Tile)
	{
	case TILE_STEALTEE_ROULETTE_1_12: return "1-12";
	case TILE_STEALTEE_ROULETTE_13_24: return "13-24";
	case TILE_STEALTEE_ROULETTE_25_36: return "25-36";
	case TILE_STEALTEE_ROULETTE_ZERO: return "зеро";
	case TILE_STEALTEE_ROULETTE_RED: return "красное";
	case TILE_STEALTEE_ROULETTE_BLACK: return "чёрное";
	case TILE_STEALTEE_ROULETTE_ODD: return "нечётное";
	case TILE_STEALTEE_ROULETTE_EVEN: return "чётное";
	default: return "?";
	}
}
}

bool CStealTeeRoulette::Enabled() const
{
	return m_pManager && m_pManager->GameServer() &&
		g_Config.m_SvStealTeeServerId >= 1 && g_Config.m_SvStealTeeServerId <= 6;
}

void CStealTeeRoulette::Init(CStealTeeManager *pManager)
{
	m_pManager = pManager;
	ResetRuntime();
}

void CStealTeeRoulette::FreeSnapIds()
{
	if(!m_pManager || !m_pManager->GameServer())
		return;
	for(auto &SnapId : m_aArrowSnapIds)
	{
		if(SnapId.has_value())
			m_pManager->GameServer()->Server()->SnapFreeId(SnapId.value());
		SnapId.reset();
	}
}

void CStealTeeRoulette::ResetRuntime()
{
	FreeSnapIds();
	m_vCenters.clear();
	m_MountedRewards.clear();
	m_SpinStartTick = 0;
	m_ForcedResult = -1;
	m_SpinStartAngle = -pi / 2.0f;
	m_IdleAngle = -pi / 2.0f;
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		ClearRuntimeClient(ClientId);
}

void CStealTeeRoulette::ClearRuntimeClient(int ClientId)
{
	if(ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS)
		return;
	m_aSelectionUntilTick[ClientId] = 0;
	m_aLastSelectionMessageTick[ClientId] = -1;
	m_aInsideCasino[ClientId] = false;
	m_MountedRewards.erase(ClientId);
}

void CStealTeeRoulette::OnConfigLoaded()
{
	if(!Enabled())
		return;
	LoadJournal();
	ReconcileCommittingWagers();
	if(m_Phase == EPhase::SPINNING && m_Result >= 0)
	{
		const int TickSpeed = std::max(1, m_pManager->GameServer()->Server()->TickSpeed());
		const int SecondsLeft = std::clamp<int64_t>(m_SpinDeadline - time_timestamp(), 0, SPIN_SECONDS);
		m_SpinStartTick = m_pManager->GameServer()->Server()->Tick() - (SPIN_SECONDS - SecondsLeft) * TickSpeed;
		m_SpinStartAngle = -pi / 2.0f;
		for(int i = 0; i < (int)std::size(s_aEuropeanWheel); i++)
		{
			if(s_aEuropeanWheel[i] == m_Result)
			{
				m_IdleAngle = (float)(2.0 * pi * i / std::size(s_aEuropeanWheel) - pi / 2.0);
				break;
			}
		}
	}
	for(auto &SnapId : m_aArrowSnapIds)
		SnapId = m_pManager->GameServer()->Server()->SnapNewId();
}

void CStealTeeRoulette::OnMapScanBegin()
{
	m_vCenters.clear();
}

void CStealTeeRoulette::OnMapTile(int TileIndex, vec2 Pos)
{
	if(Enabled() && TileIndex == TILE_STEALTEE_ROULETTE_CENTER)
	{
		m_vCenters.push_back(Pos);
		log_info("braintee-roulette", "roulette center tile 201 at %.0f, %.0f", Pos.x, Pos.y);
	}
}

bool CStealTeeRoulette::SaveJournal() const
{
	if(!Enabled() || !m_pManager->GameServer()->Storage())
		return false;

	char aJournal[128];
	str_format(aJournal, sizeof(aJournal), "braintee_roulette_rus%d.txt", g_Config.m_SvStealTeeServerId);
	char aTemp[128];
	str_format(aTemp, sizeof(aTemp), "%s.%d.tmp", aJournal, m_pManager->GameServer()->Server()->Port());
	IOHANDLE File = m_pManager->GameServer()->Storage()->OpenFile(aTemp, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
		return false;

	std::ostringstream Output;
	Output << "roulette 1 " << m_RoundId << ' ' << (int)m_Phase << ' ' << m_BettingDeadline << ' ' << m_SpinDeadline << ' ' << m_Result << '\n';
	for(const SWager &Wager : m_vWagers)
	{
		Output << "wager " << Wager.m_RoundId << ' ' << Wager.m_BetTile << ' ' << (int)Wager.m_State << ' '
		       << Wager.m_TargetBaseId << ' ' << Wager.m_TargetSlotIndex << ' ' << Wager.m_StoredBalance << ' '
		       << (int)Wager.m_Purchased << ' ' << (int)Wager.m_Mutation << ' '
		       << std::quoted(Wager.m_aLogin) << ' ' << std::quoted(Wager.m_aDefinitionId) << '\n';
	}
	const std::string Data = Output.str();
	io_write(File, Data.data(), Data.size());
	io_close(File);
	return m_pManager->GameServer()->Storage()->RenameFile(aTemp, aJournal, IStorage::TYPE_SAVE);
}

void CStealTeeRoulette::LoadJournal()
{
	m_Phase = EPhase::IDLE;
	m_RoundId = 1;
	m_Result = -1;
	m_BettingDeadline = 0;
	m_SpinDeadline = 0;
	m_vWagers.clear();

	char aJournal[128];
	str_format(aJournal, sizeof(aJournal), "braintee_roulette_rus%d.txt", g_Config.m_SvStealTeeServerId);
	IOHANDLE File = m_pManager->GameServer()->Storage()->OpenFile(aJournal, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!File)
		return;
	char *pData = io_read_all_str(File);
	io_close(File);
	if(!pData)
		return;

	std::istringstream Input(pData);
	std::string Type;
	int Version = 0;
	int Phase = 0;
	if(!(Input >> Type >> Version >> m_RoundId >> Phase >> m_BettingDeadline >> m_SpinDeadline >> m_Result) ||
		Type != "roulette" || Version != 1 || Phase < (int)EPhase::IDLE || Phase > (int)EPhase::SPINNING)
	{
		log_error("braintee-roulette", "invalid roulette journal header; preserving file and disabling recovery");
		free(pData);
		m_RoundId = 1;
		m_Phase = EPhase::IDLE;
		return;
	}
	m_Phase = (EPhase)Phase;

	std::string Line;
	std::getline(Input, Line);
	while(std::getline(Input, Line))
	{
		std::istringstream Row(Line);
		SWager Wager;
		int State = 0;
		int Purchased = 0;
		int Mutation = 0;
		std::string Login;
		std::string DefinitionId;
		if(!(Row >> Type >> Wager.m_RoundId >> Wager.m_BetTile >> State >> Wager.m_TargetBaseId >>
			Wager.m_TargetSlotIndex >> Wager.m_StoredBalance >> Purchased >> Mutation >>
			std::quoted(Login) >> std::quoted(DefinitionId)) ||
			Type != "wager" || State < (int)EWagerState::ESCROW || State > (int)EWagerState::COMMITTING ||
			Mutation < (int)EStealTeeMutation::NONE || Mutation > (int)EStealTeeMutation::FIRE ||
			Login.empty() || DefinitionId.empty())
			continue;
		Wager.m_State = (EWagerState)State;
		Wager.m_StoredBalance = NormalizeStoredBalance(Wager.m_StoredBalance);
		Wager.m_Purchased = Purchased != 0;
		Wager.m_Mutation = (EStealTeeMutation)Mutation;
		str_copy(Wager.m_aLogin, Login.c_str());
		str_copy(Wager.m_aDefinitionId, DefinitionId.c_str());
		m_vWagers.push_back(Wager);
	}
	free(pData);
	log_info("braintee-roulette", "recovered round %d with %d journal wagers", m_RoundId, (int)m_vWagers.size());
}

CStealTeeRoulette::SWager *CStealTeeRoulette::FindWager(const char *pLogin, int RoundId)
{
	for(SWager &Wager : m_vWagers)
		if(str_comp(Wager.m_aLogin, pLogin) == 0 && (RoundId < 0 || Wager.m_RoundId == RoundId))
			return &Wager;
	return nullptr;
}

const CStealTeeRoulette::SWager *CStealTeeRoulette::FindWager(const char *pLogin, int RoundId) const
{
	for(const SWager &Wager : m_vWagers)
		if(str_comp(Wager.m_aLogin, pLogin) == 0 && (RoundId < 0 || Wager.m_RoundId == RoundId))
			return &Wager;
	return nullptr;
}

void CStealTeeRoulette::SendCasinoMessage(const char *pMessage, int Sound) const
{
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		if(!m_aInsideCasino[ClientId] || !m_pManager->GameServer()->m_apPlayers[ClientId])
			continue;
		m_pManager->GameServer()->SendChatTarget(ClientId, pMessage);
		if(Sound >= 0)
			m_pManager->GameServer()->CreateSoundGlobal(Sound, ClientId);
	}
}

bool CStealTeeRoulette::SavedSlotMatches(const SWager &Wager) const
{
	if(Wager.m_TargetSlotIndex < 0)
		return false;
	const std::vector<SStealTeeSavedSlot> *pSlots = m_pManager->m_Accounts.GetSavedBaseStealTees(Wager.m_aLogin);
	if(!pSlots)
		return false;
	for(const SStealTeeSavedSlot &Slot : *pSlots)
	{
		if(Slot.m_SlotIndex == Wager.m_TargetSlotIndex &&
			str_comp(Slot.m_aDefinitionId, Wager.m_aDefinitionId) == 0 &&
			Slot.m_Mutation == Wager.m_Mutation && Slot.m_Purchased == Wager.m_Purchased)
			return true;
	}
	return false;
}

void CStealTeeRoulette::ReconcileCommittingWagers()
{
	bool Changed = false;
	for(auto It = m_vWagers.begin(); It != m_vWagers.end();)
	{
		if(It->m_State != EWagerState::COMMITTING)
		{
			++It;
			continue;
		}
		if(SavedSlotMatches(*It))
			It = m_vWagers.erase(It);
		else
		{
			It->m_State = EWagerState::REWARD;
			It->m_TargetBaseId = -1;
			It->m_TargetSlotIndex = -1;
			++It;
		}
		Changed = true;
	}
	if(Changed)
		SaveJournal();
}

bool CStealTeeRoulette::StartSelection(int ClientId, std::string &ErrorOut)
{
	if(!Enabled())
	{
		ErrorOut = "Казино сейчас недоступно";
		return false;
	}
	if(m_Phase == EPhase::SPINNING || (m_Phase == EPhase::BETTING && time_timestamp() >= m_BettingDeadline))
	{
		ErrorOut = "Ставки уже закрыты. Подождите следующий раунд";
		return false;
	}
	CCharacter *pPlayer = m_pManager->GameServer()->GetPlayerChar(ClientId);
	const SStealTeeAccount *pAcc = m_pManager->m_Accounts.GetByClient(ClientId);
	if(!pPlayer || !pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт и заспавньтесь";
		return false;
	}
	const int Tile = m_pManager->MapTileAt((int)std::floor(pPlayer->m_Pos.x / 32.0f), (int)std::floor(pPlayer->m_Pos.y / 32.0f));
	if(!StealTeeTiles::IsRouletteTile(Tile))
	{
		ErrorOut = "Команда /bet работает только внутри казино";
		return false;
	}
	SWager *pExistingWager = FindWager(pAcc->m_aLogin);
	const bool CanRebetReward = pExistingWager && pExistingWager->m_State == EWagerState::REWARD && IsRewardMounted(ClientId);
	if(pExistingWager && !CanRebetReward)
	{
		ErrorOut = "Ваша ставка уже принята. Дождитесь результата";
		return false;
	}
	const SStealTeeMountState *pMount = m_pManager->m_Mount.Get(ClientId);
	if(!pMount || !pMount->m_Active)
	{
		ErrorOut = "Возьмите своего купленного StealTee на голову";
		return false;
	}
	if(!pMount->m_Purchased || pMount->m_IsStolen || !pMount->m_aStealTeeOwnerLogin[0] ||
		str_comp(pMount->m_aStealTeeOwnerLogin, pAcc->m_aLogin) != 0)
	{
		ErrorOut = "Ставить можно только своего купленного StealTee";
		return false;
	}
	if(FindWager(pAcc->m_aLogin, m_RoundId))
	{
		ErrorOut = "В этом раунде от аккаунта уже была ставка";
		return false;
	}

	const int TickSpeed = std::max(1, m_pManager->GameServer()->Server()->TickSpeed());
	m_aSelectionUntilTick[ClientId] = m_pManager->GameServer()->Server()->Tick() + SELECTION_SECONDS * TickSpeed;
	m_aLastSelectionMessageTick[ClientId] = -1;
	m_pManager->GameServer()->SendBroadcast("Выберите ставку и ударьте по ней молотком", ClientId, true);
	return true;
}

bool CStealTeeRoulette::OnHammerFire(CCharacter *pPlayer, vec2 TargetPos)
{
	if(!Enabled() || !pPlayer)
		return false;
	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const int CurrentTick = m_pManager->GameServer()->Server()->Tick();
	if(ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS)
		return false;
	const int PlayerTile = m_pManager->MapTileAt((int)std::floor(pPlayer->m_Pos.x / 32.0f), (int)std::floor(pPlayer->m_Pos.y / 32.0f));
	if(!StealTeeTiles::IsRouletteTile(PlayerTile))
	{
		m_aSelectionUntilTick[ClientId] = 0;
		return false;
	}

	const SStealTeeAccount *pAcc = m_pManager->m_Accounts.GetByClient(ClientId);
	SWager *pExistingWager = pAcc ? FindWager(pAcc->m_aLogin, m_RoundId) : nullptr;
	const bool CanChangeWager = pExistingWager && pExistingWager->m_State == EWagerState::ESCROW &&
		m_Phase == EPhase::BETTING && time_timestamp() < m_BettingDeadline;
	if(!CanChangeWager && m_aSelectionUntilTick[ClientId] <= 0)
		return false;
	if(!CanChangeWager && CurrentTick > m_aSelectionUntilTick[ClientId])
	{
		m_aSelectionUntilTick[ClientId] = 0;
		m_pManager->GameServer()->SendChatTarget(ClientId, "Время вышло. Напишите /bet, когда будете готовы");
		return true;
	}
	if(m_Phase == EPhase::SPINNING || (m_Phase == EPhase::BETTING && time_timestamp() >= m_BettingDeadline))
	{
		m_aSelectionUntilTick[ClientId] = 0;
		m_pManager->GameServer()->SendChatTarget(ClientId, "Ставки уже закрыты. Подождите следующий раунд");
		return true;
	}

	int Tile = m_pManager->MapTileAt((int)std::floor(TargetPos.x / 32.0f), (int)std::floor(TargetPos.y / 32.0f));
	if(!StealTeeTiles::IsRouletteBetTile(Tile))
	{
		if(StealTeeTiles::IsRouletteBetTile(PlayerTile))
			Tile = PlayerTile;
	}
	if(!StealTeeTiles::IsRouletteBetTile(Tile))
	{
		return true;
	}
	const CClientMask EffectMask = pPlayer->TeamMask();
	const auto CreateCursorBetEffect = [&]() {
		m_pManager->GameServer()->CreateDeath(TargetPos, ClientId, EffectMask);
		m_pManager->GameServer()->CreateHammerHit(TargetPos, EffectMask);
		m_pManager->GameServer()->CreateSound(TargetPos, SOUND_PICKUP_ARMOR, EffectMask);
	};

	if(CanChangeWager)
	{
		const int OldTile = pExistingWager->m_BetTile;
		pExistingWager->m_BetTile = Tile;
		if(!SaveJournal())
		{
			pExistingWager->m_BetTile = OldTile;
			m_pManager->GameServer()->SendChatTarget(ClientId, "Не получилось поменять выбор. Старая ставка осталась");
			return true;
		}

		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "Теперь вы ставите на %s", BetName(Tile));
		m_pManager->GameServer()->SendChatTarget(ClientId, aBuf);
		const SStealTeeDefinition *pDefinition = m_pManager->m_Registry.FindById(pExistingWager->m_aDefinitionId);
		m_pManager->GameServer()->StealTeeDiscordLogger()->LogCasinoBet(
			ClientId,
			pAcc->m_aLogin,
			pExistingWager->m_aDefinitionId,
			pDefinition ? pDefinition->m_aName : "<unknown>",
			m_RoundId,
			BetName(Tile));
		CreateCursorBetEffect();
		return true;
	}

	const SStealTeeMountState *pMount = m_pManager->m_Mount.Get(ClientId);
	SWager *pRewardWager = nullptr;
	auto MountedReward = m_MountedRewards.find(ClientId);
	if(pAcc && MountedReward != m_MountedRewards.end() && str_comp(MountedReward->second.c_str(), pAcc->m_aLogin) == 0)
	{
		SWager *pCandidate = FindWager(pAcc->m_aLogin);
		if(pCandidate && pCandidate->m_State == EWagerState::REWARD)
			pRewardWager = pCandidate;
	}
	SWager *pAnyWager = pAcc ? FindWager(pAcc->m_aLogin) : nullptr;
	if(!pAcc || !pMount || !pMount->m_Active || !pMount->m_Purchased || pMount->m_IsStolen ||
		str_comp(pMount->m_aStealTeeOwnerLogin, pAcc->m_aLogin) != 0 || (pAnyWager && pAnyWager != pRewardWager))
	{
		m_aSelectionUntilTick[ClientId] = 0;
		m_pManager->GameServer()->SendChatTarget(ClientId, "Этот StealTee сейчас нельзя поставить");
		return true;
	}

	SWager Wager;
	Wager.m_RoundId = m_RoundId;
	Wager.m_BetTile = Tile;
	Wager.m_State = EWagerState::ESCROW;
	Wager.m_StoredBalance = pMount->m_StoredBalance;
	Wager.m_Purchased = pMount->m_Purchased;
	Wager.m_Mutation = pMount->m_Mutation;
	str_copy(Wager.m_aLogin, pAcc->m_aLogin);
	str_copy(Wager.m_aDefinitionId, pMount->m_Definition.m_aId);
	char aWagerName[STEALTEE_NAME_LENGTH];
	str_copy(aWagerName, pMount->m_Definition.m_aName);
	const EPhase OldPhase = m_Phase;
	const int64_t OldBettingDeadline = m_BettingDeadline;
	const int OldResult = m_Result;
	SWager PreviousReward;
	if(pRewardWager)
	{
		PreviousReward = *pRewardWager;
		*pRewardWager = Wager;
	}
	else
	{
		m_vWagers.push_back(Wager);
	}
	if(m_Phase == EPhase::IDLE)
	{
		m_Phase = EPhase::BETTING;
		m_BettingDeadline = time_timestamp() + BETTING_SECONDS;
		m_Result = -1;
	}
	if(!SaveJournal())
	{
		if(pRewardWager)
			*pRewardWager = PreviousReward;
		else
			m_vWagers.pop_back();
		m_Phase = OldPhase;
		m_BettingDeadline = OldBettingDeadline;
		m_Result = OldResult;
		m_pManager->GameServer()->SendChatTarget(ClientId, "Ставка не сохранилась. Попробуйте ещё раз");
		return true;
	}
	if(pRewardWager)
		m_MountedRewards.erase(MountedReward);

	const vec2 EffectPos = pPlayer->m_Pos + vec2(0.0f, -48.0f);
	m_pManager->GameServer()->CreatePlayerSpawn(EffectPos, EffectMask);
	m_pManager->GameServer()->CreateBirthdayEffect(EffectPos, EffectMask);
	CreateCursorBetEffect();

	const int VirtualId = pMount->m_VirtualClientId;
	m_pManager->m_Mount.Dismount(*m_pManager, ClientId, false);
	if(CStealTeeEntity *pEntity = m_pManager->FindByVirtualClientId(VirtualId))
		pEntity->ScheduleDestroy();
	m_aSelectionUntilTick[ClientId] = 0;

	char aBuf[192];
	const int SecondsLeft = std::max<int64_t>(0, m_BettingDeadline - time_timestamp());
	str_format(aBuf, sizeof(aBuf), "%s поставлен на %s. До запуска %d сек.", aWagerName, BetName(Tile), SecondsLeft);
	m_pManager->GameServer()->SendChatTarget(ClientId, aBuf);
	m_pManager->GameServer()->StealTeeDiscordLogger()->LogCasinoBet(
		ClientId,
		pAcc->m_aLogin,
		Wager.m_aDefinitionId,
		aWagerName,
		m_RoundId,
		BetName(Tile));
	return true;
}

int CStealTeeRoulette::WinningPayout(int BetTile, int Result) const
{
	switch(BetTile)
	{
	case TILE_STEALTEE_ROULETTE_1_12: return Result >= 1 && Result <= 12 ? 3 : 0;
	case TILE_STEALTEE_ROULETTE_13_24: return Result >= 13 && Result <= 24 ? 3 : 0;
	case TILE_STEALTEE_ROULETTE_25_36: return Result >= 25 && Result <= 36 ? 3 : 0;
	case TILE_STEALTEE_ROULETTE_ZERO: return Result == 0 ? 36 : 0;
	case TILE_STEALTEE_ROULETTE_RED: return Result != 0 && IsRedNumber(Result) ? 2 : 0;
	case TILE_STEALTEE_ROULETTE_BLACK: return Result != 0 && !IsRedNumber(Result) ? 2 : 0;
	case TILE_STEALTEE_ROULETTE_ODD: return Result != 0 && Result % 2 == 1 ? 2 : 0;
	case TILE_STEALTEE_ROULETTE_EVEN: return Result != 0 && Result % 2 == 0 ? 2 : 0;
	default: return 0;
	}
}

const SStealTeeDefinition *CStealTeeRoulette::RewardDefinition(const SWager &Wager, int Payout) const
{
	const SStealTeeDefinition *pOriginal = m_pManager->m_Registry.FindById(Wager.m_aDefinitionId);
	if(!pOriginal)
		return nullptr;
	const int64_t TargetCost = MultiplyClamped(pOriginal->m_Cost, Payout);
	const SStealTeeDefinition *pBest = nullptr;
	const SStealTeeDefinition *pNext = nullptr;
	for(const SStealTeeDefinition &Def : m_pManager->m_Registry.Definitions())
	{
		if(Def.m_Cost <= pOriginal->m_Cost)
			continue;
		if(!pNext || Def.m_Cost < pNext->m_Cost ||
			(Def.m_Cost == pNext->m_Cost && Def.m_IncomePerSecond > pNext->m_IncomePerSecond) ||
			(Def.m_Cost == pNext->m_Cost && Def.m_IncomePerSecond == pNext->m_IncomePerSecond && str_comp(Def.m_aId, pNext->m_aId) < 0))
			pNext = &Def;
		if((int64_t)Def.m_Cost <= TargetCost &&
			(!pBest || Def.m_Cost > pBest->m_Cost ||
				(Def.m_Cost == pBest->m_Cost && Def.m_IncomePerSecond > pBest->m_IncomePerSecond) ||
				(Def.m_Cost == pBest->m_Cost && Def.m_IncomePerSecond == pBest->m_IncomePerSecond && str_comp(Def.m_aId, pBest->m_aId) < 0)))
			pBest = &Def;
	}
	return pBest ? pBest : (pNext ? pNext : pOriginal);
}

void CStealTeeRoulette::StartSpin()
{
	if(m_Phase != EPhase::BETTING)
		return;
	if(m_ForcedResult >= 0)
	{
		m_Result = m_ForcedResult;
		m_ForcedResult = -1;
	}
	else
	{
		CPrng *pPrng = m_pManager->GameServer()->m_World.m_Core.m_pPrng;
		if(!pPrng)
			return;
		const uint32_t RejectionThreshold = (uint32_t)(-uint32_t(37)) % 37;
		uint32_t RandomValue;
		do
			RandomValue = pPrng->RandomBits();
		while(RandomValue < RejectionThreshold);
		m_Result = (int)(RandomValue % 37);
	}
	m_Phase = EPhase::SPINNING;
	m_SpinDeadline = time_timestamp() + SPIN_SECONDS;
	m_SpinStartTick = m_pManager->GameServer()->Server()->Tick();
	m_SpinStartAngle = m_IdleAngle;
	for(int i = 0; i < (int)std::size(s_aEuropeanWheel); i++)
	{
		if(s_aEuropeanWheel[i] == m_Result)
		{
			m_IdleAngle = (float)(2.0 * pi * i / std::size(s_aEuropeanWheel) - pi / 2.0);
			break;
		}
	}
	SaveJournal();
	SendCasinoMessage("Крупье: ставки закрыты, колесо крутится");
}

void CStealTeeRoulette::SettleRound()
{
	if(m_Phase != EPhase::SPINNING || m_Result < 0)
		return;

	char aResult[192];
	if(m_Result == 0)
		str_copy(aResult, "Крупье: выпал зеро");
	else
		str_format(aResult, sizeof(aResult), "Крупье: выпало %d. %s, %s", m_Result, ResultColor(m_Result), m_Result % 2 ? "нечётное" : "чётное");
	SendCasinoMessage(aResult, SOUND_CTF_CAPTURE);

	int WagerCount = 0;
	int WinnerCount = 0;
	for(auto It = m_vWagers.begin(); It != m_vWagers.end();)
	{
		if(It->m_RoundId != m_RoundId || It->m_State != EWagerState::ESCROW)
		{
			++It;
			continue;
		}
		WagerCount++;
		const int Payout = WinningPayout(It->m_BetTile, m_Result);
		if(Payout <= 0)
		{
			const int ClientId = m_pManager->m_Accounts.FindClientByLogin(It->m_aLogin);
			if(ClientId >= 0)
				m_pManager->GameServer()->SendChatTarget(ClientId, "Не повезло, ваш StealTee сгорел");
			It = m_vWagers.erase(It);
			continue;
		}
		WinnerCount++;
		const SStealTeeDefinition *pOriginal = m_pManager->m_Registry.FindById(It->m_aDefinitionId);
		if(const SStealTeeDefinition *pReward = RewardDefinition(*It, Payout))
		{
			str_copy(It->m_aDefinitionId, pReward->m_aId);
			if(pOriginal == pReward)
				It->m_Mutation = EStealTeeMutation::RAINBOW;
		}
		It->m_State = EWagerState::REWARD;
		log_info("braintee-roulette", "winner '%s': tile=%d result=%d payout=x%d reward='%s'",
			It->m_aLogin, It->m_BetTile, m_Result, Payout, It->m_aDefinitionId);
		const int ClientId = m_pManager->m_Accounts.FindClientByLogin(It->m_aLogin);
		if(ClientId >= 0)
		{
			char aBuf[192];
			str_format(aBuf, sizeof(aBuf), "Вы выиграли x%d! Новый StealTee уже возвращается на голову", Payout);
			m_pManager->GameServer()->SendChatTarget(ClientId, aBuf);
		}
		++It;
	}
	m_pManager->GameServer()->StealTeeDiscordLogger()->LogCasinoResult(
		m_RoundId,
		m_Result,
		ResultColor(m_Result),
		m_Result == 0 ? "zero" : (m_Result % 2 ? "odd" : "even"),
		WagerCount,
		WinnerCount);

	m_Phase = EPhase::IDLE;
	m_BettingDeadline = 0;
	m_SpinDeadline = 0;
	m_Result = -1;
	m_RoundId++;
	SaveJournal();
}

bool CStealTeeRoulette::MountReward(int ClientId, SWager &Wager)
{
	CCharacter *pPlayer = m_pManager->GameServer()->GetPlayerChar(ClientId);
	if(!pPlayer || !pPlayer->IsAlive() || m_pManager->PlayerCarriesStealTee(ClientId) || m_pManager->PlayerOwnsClaimedStealTee(ClientId))
		return false;
	const SStealTeeAccount *pAcc = m_pManager->m_Accounts.GetByClient(ClientId);
	const SStealTeeDefinition *pDef = m_pManager->m_Registry.FindById(Wager.m_aDefinitionId);
	if(!pAcc || str_comp(pAcc->m_aLogin, Wager.m_aLogin) != 0 || !pDef)
		return false;
	const int VirtualId = m_pManager->AllocateVirtualClientId();
	if(VirtualId < 0)
		return false;

	const int DefIndex = m_pManager->m_Registry.FindIndexById(Wager.m_aDefinitionId);
	CStealTeeEntity *pEntity = new CStealTeeEntity(&m_pManager->GameServer()->m_World, pPlayer->m_Pos, *pDef, DefIndex, VirtualId, Wager.m_Mutation);
	m_pManager->m_vpEntities.push_back(pEntity);
	pEntity->SetPurchased(Wager.m_Purchased);
	if(Wager.m_StoredBalance > 0)
		pEntity->AddStoredIncome(Wager.m_StoredBalance);
	pEntity->SetClaimed(ClientId, Wager.m_aLogin);
	if(!m_pManager->m_Mount.TryMount(pPlayer, pEntity, false))
	{
		pEntity->ScheduleDestroy();
		return false;
	}
	pEntity->SetCarried(ClientId);
	m_MountedRewards[ClientId] = Wager.m_aLogin;
	m_pManager->GameServer()->SendBroadcast("Выигрыш на голове. Можно сразу поставить его снова", ClientId, true);
	m_pManager->GameServer()->SendChatTarget(ClientId, "Выигрыш у вас на голове. Для новой ставки снова напишите /bet");
	return true;
}

void CStealTeeRoulette::DeliverPendingRewards()
{
	for(SWager &Wager : m_vWagers)
	{
		if(Wager.m_State != EWagerState::REWARD)
			continue;
		const int ClientId = m_pManager->m_Accounts.FindClientByLogin(Wager.m_aLogin);
		if(ClientId < 0)
			continue;
		auto Mounted = m_MountedRewards.find(ClientId);
		if(Mounted != m_MountedRewards.end() && str_comp(Mounted->second.c_str(), Wager.m_aLogin) != 0)
			m_MountedRewards.erase(Mounted);
		else if(Mounted != m_MountedRewards.end())
			continue;
		MountReward(ClientId, Wager);
	}
}

bool CStealTeeRoulette::StashMountedReward(int ClientId)
{
	auto Mounted = m_MountedRewards.find(ClientId);
	if(Mounted == m_MountedRewards.end())
		return false;
	SWager *pWager = FindWager(Mounted->second.c_str());
	const SStealTeeMountState *pMount = m_pManager->m_Mount.Get(ClientId);
	if(!pWager || !pMount || !pMount->m_Active)
	{
		m_MountedRewards.erase(Mounted);
		return false;
	}
	pWager->m_StoredBalance = pMount->m_StoredBalance;
	pWager->m_Mutation = pMount->m_Mutation;
	str_copy(pWager->m_aDefinitionId, pMount->m_Definition.m_aId);
	const int VirtualId = pMount->m_VirtualClientId;
	m_pManager->m_Mount.Dismount(*m_pManager, ClientId, false);
	if(CStealTeeEntity *pEntity = m_pManager->FindByVirtualClientId(VirtualId))
		pEntity->ScheduleDestroy();
	pWager->m_State = EWagerState::REWARD;
	pWager->m_TargetBaseId = -1;
	pWager->m_TargetSlotIndex = -1;
	SaveJournal();
	m_MountedRewards.erase(Mounted);
	return true;
}

bool CStealTeeRoulette::IsRewardMounted(int ClientId) const
{
	return m_MountedRewards.find(ClientId) != m_MountedRewards.end();
}

bool CStealTeeRoulette::DiscardAccountWagers(const char *pLogin, int ClientId)
{
	if(!pLogin || !pLogin[0])
		return false;

	bool Changed = false;
	for(auto It = m_vWagers.begin(); It != m_vWagers.end();)
	{
		if(str_comp(It->m_aLogin, pLogin) == 0)
		{
			It = m_vWagers.erase(It);
			Changed = true;
		}
		else
			++It;
	}
	for(auto It = m_MountedRewards.begin(); It != m_MountedRewards.end();)
	{
		if(str_comp(It->second.c_str(), pLogin) == 0)
			It = m_MountedRewards.erase(It);
		else
			++It;
	}
	if(ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS)
		m_aSelectionUntilTick[ClientId] = 0;
	if(!Changed)
		return true;
	if(!SaveJournal())
	{
		log_error("braintee-roulette", "failed to persist wager cleanup after rebirth for '%s'", pLogin);
		return false;
	}
	return true;
}

bool CStealTeeRoulette::PreparePlacement(int ClientId, int BaseId, int SlotIndex)
{
	auto Mounted = m_MountedRewards.find(ClientId);
	if(Mounted == m_MountedRewards.end())
		return true;
	SWager *pWager = FindWager(Mounted->second.c_str());
	if(!pWager || pWager->m_State != EWagerState::REWARD)
		return false;
	pWager->m_State = EWagerState::COMMITTING;
	pWager->m_TargetBaseId = BaseId;
	pWager->m_TargetSlotIndex = SlotIndex;
	if(!SaveJournal())
	{
		pWager->m_State = EWagerState::REWARD;
		pWager->m_TargetBaseId = -1;
		pWager->m_TargetSlotIndex = -1;
		return false;
	}
	return true;
}

void CStealTeeRoulette::PlacementFailed(int ClientId)
{
	auto Mounted = m_MountedRewards.find(ClientId);
	if(Mounted == m_MountedRewards.end())
		return;
	if(SWager *pWager = FindWager(Mounted->second.c_str()))
	{
		pWager->m_State = EWagerState::REWARD;
		pWager->m_TargetBaseId = -1;
		pWager->m_TargetSlotIndex = -1;
		SaveJournal();
	}
}

bool CStealTeeRoulette::PlacementFinished(int ClientId)
{
	auto Mounted = m_MountedRewards.find(ClientId);
	if(Mounted == m_MountedRewards.end())
		return true;
	const std::string Login = Mounted->second;
	for(auto It = m_vWagers.begin(); It != m_vWagers.end(); ++It)
	{
		if(str_comp(It->m_aLogin, Login.c_str()) != 0)
			continue;
		if(SavedSlotMatches(*It))
		{
			m_vWagers.erase(It);
			m_MountedRewards.erase(Mounted);
			SaveJournal();
			return true;
		}
		log_error("braintee-roulette", "reward placement for '%s' was not persisted; rolling back to carried state", Login.c_str());
		It->m_State = EWagerState::REWARD;
		It->m_TargetBaseId = -1;
		It->m_TargetSlotIndex = -1;
		SaveJournal();
		return false;
	}
	m_MountedRewards.erase(Mounted);
	return true;
}

void CStealTeeRoulette::OnPlayerLoggedIn(int ClientId)
{
	if(ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS)
		m_aSelectionUntilTick[ClientId] = 0;
}

void CStealTeeRoulette::OnPlayerDisconnect(int ClientId)
{
	StashMountedReward(ClientId);
	ClearRuntimeClient(ClientId);
}

void CStealTeeRoulette::ShowCasinoState()
{
	const int CurrentTick = m_pManager->GameServer()->Server()->Tick();
	const int TickSpeed = std::max(1, m_pManager->GameServer()->Server()->TickSpeed());
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		CCharacter *pPlayer = m_pManager->GameServer()->GetPlayerChar(ClientId);
		const int Tile = pPlayer ? m_pManager->MapTileAt((int)std::floor(pPlayer->m_Pos.x / 32.0f), (int)std::floor(pPlayer->m_Pos.y / 32.0f)) : 0;
		const bool Inside = pPlayer && StealTeeTiles::IsRouletteTile(Tile);
		if(m_aInsideCasino[ClientId] && !Inside)
		{
			m_aSelectionUntilTick[ClientId] = 0;
			const SStealTeeAccount *pAcc = m_pManager->m_Accounts.GetByClient(ClientId);
			SWager *pWager = pAcc ? FindWager(pAcc->m_aLogin, m_RoundId) : nullptr;
			if(pWager && pWager->m_State == EWagerState::ESCROW)
			{
				m_pManager->GameServer()->SendChatTarget(ClientId, "Ставка уже принята и останется в текущем раунде");
			}
		}
		if(Inside && !m_aInsideCasino[ClientId])
		{
			CNetMsg_Sv_Motd Msg;
			Msg.m_pMessage =
				"КАЗИНО StealTee\n\n"
				"1. Возьмите своего купленного StealTee на голову.\n"
				"2. Напишите /bet.\n"
				"3. Наведите прицел на нужную ячейку и ударьте молотком.\n\n"
				"RED / BLACK / ODD / EVEN: x2\n"
				"1-12 / 13-24 / 25-36: x3\n"
				"ZERO: x36\n\n"
				"При проигрыше StealTee уничтожается.\n"
				"При победе вы получите StealTee стоимостью до x2,\n"
				"x3 или x36 от стоимости поставленного.\n\n"
				"Выигрыш можно сразу поставить ещё раз.";
			m_pManager->GameServer()->Server()->SendPackMsg(&Msg, MSGFLAG_VITAL, ClientId);
		}
		m_aInsideCasino[ClientId] = Inside;

		if(m_aSelectionUntilTick[ClientId] > 0)
		{
			if(CurrentTick > m_aSelectionUntilTick[ClientId])
			{
				m_aSelectionUntilTick[ClientId] = 0;
				m_pManager->GameServer()->SendChatTarget(ClientId, "Время вышло. Напишите /bet ещё раз");
			}
			else if(CurrentTick % TickSpeed == 0)
			{
				const int Left = (m_aSelectionUntilTick[ClientId] - CurrentTick + TickSpeed - 1) / TickSpeed;
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), "Ударьте молотком по нужной ставке: %d сек.", Left);
				m_pManager->GameServer()->SendBroadcast(aBuf, ClientId, true);
			}
		}
		else if(Inside && m_Phase == EPhase::BETTING && CurrentTick % TickSpeed == 0)
		{
			const int Left = std::max<int64_t>(0, m_BettingDeadline - time_timestamp());
			char aBuf[96];
			str_format(aBuf, sizeof(aBuf), "До запуска колеса: %d сек.", Left);
			m_pManager->GameServer()->SendBroadcast(aBuf, ClientId, true);
		}
	}
}

void CStealTeeRoulette::Tick()
{
	if(!Enabled())
		return;
	ShowCasinoState();
	if(m_Phase == EPhase::BETTING && time_timestamp() >= m_BettingDeadline)
		StartSpin();
	if(m_Phase == EPhase::SPINNING && time_timestamp() >= m_SpinDeadline)
		SettleRound();
	DeliverPendingRewards();
}

void CStealTeeRoulette::Snap(int SnappingClient)
{
	if(!Enabled() || m_vCenters.empty() || SnappingClient < 0)
		return;
	if(!m_aArrowSnapIds[0].has_value())
		return;

	const int ClientVersion = m_pManager->GameServer()->GetClientVersion(SnappingClient);
	int WheelIndex = 0;
	for(int i = 0; i < (int)std::size(s_aEuropeanWheel); i++)
		if(s_aEuropeanWheel[i] == m_Result)
			WheelIndex = i;
	const float TargetAngle = (float)(2.0 * pi * WheelIndex / std::size(s_aEuropeanWheel) - pi / 2.0);
	float Angle = m_IdleAngle;
	if(m_Phase == EPhase::SPINNING)
	{
		const int TickSpeed = std::max(1, m_pManager->GameServer()->Server()->TickSpeed());
		const int ElapsedTicks = std::max(0, m_pManager->GameServer()->Server()->Tick() - m_SpinStartTick);
		const float Progress = std::clamp((float)ElapsedTicks / (SPIN_SECONDS * TickSpeed), 0.0f, 1.0f);
		const float SmoothProgress = Progress * Progress * Progress * (Progress * (Progress * 6.0f - 15.0f) + 10.0f);
		float ResultDelta = std::fmod(TargetAngle - m_SpinStartAngle, 2.0f * pi);
		if(ResultDelta < 0.0f)
			ResultDelta += 2.0f * pi;
		const float TotalAngle = 7.0f * 2.0f * pi + ResultDelta;
		Angle = m_SpinStartAngle + TotalAngle * SmoothProgress;
	}
	vec2 ViewPos = m_vCenters.front();
	if(m_pManager->GameServer()->m_apPlayers[SnappingClient])
		ViewPos = m_pManager->GameServer()->m_apPlayers[SnappingClient]->m_ViewPos;
	vec2 Center = m_vCenters.front();
	for(const vec2 Pos : m_vCenters)
	{
		if(distance(Pos, ViewPos) < distance(Center, ViewPos))
			Center = Pos;
	}
	const vec2 Direction(std::cos(Angle), std::sin(Angle));
	const vec2 Tip = Center + Direction * 112.0f;
	const int Tick = m_pManager->GameServer()->Server()->Tick();
	if(ClientVersion >= VERSION_DDNET_MULTI_LASER)
	{
		CNetObj_DDNetLaser Laser = {};
		Laser.m_ToX = (int)Tip.x;
		Laser.m_ToY = (int)Tip.y;
		Laser.m_FromX = (int)Center.x;
		Laser.m_FromY = (int)Center.y;
		Laser.m_StartTick = Tick;
		Laser.m_Owner = -1;
		Laser.m_Type = LASERTYPE_DRAGGER;
		Laser.m_Subtype = 0;
		Laser.m_SwitchNumber = -1;
		Laser.m_Flags = LASERFLAG_NO_PREDICT;
		m_pManager->GameServer()->Server()->SnapNewItem(m_aArrowSnapIds[0].value(), Laser);
	}
	else
	{
		CNetObj_Laser Laser = {};
		Laser.m_X = (int)Tip.x;
		Laser.m_Y = (int)Tip.y;
		Laser.m_FromX = (int)Center.x;
		Laser.m_FromY = (int)Center.y;
		Laser.m_StartTick = Tick;
		m_pManager->GameServer()->Server()->SnapNewItem(m_aArrowSnapIds[0].value(), Laser);
	}
}

void CStealTeeRoulette::RefundRound()
{
	for(SWager &Wager : m_vWagers)
	{
		if(Wager.m_RoundId == m_RoundId && Wager.m_State == EWagerState::ESCROW)
			Wager.m_State = EWagerState::REWARD;
	}
	m_Phase = EPhase::IDLE;
	m_BettingDeadline = 0;
	m_SpinDeadline = 0;
	m_Result = -1;
	m_ForcedResult = -1;
	m_RoundId++;
	SaveJournal();
}

std::string CStealTeeRoulette::Status() const
{
	if(!Enabled())
		return "roulette disabled";
	int Escrow = 0;
	int Rewards = 0;
	for(const SWager &Wager : m_vWagers)
	{
		if(Wager.m_State == EWagerState::ESCROW)
			Escrow++;
		else
			Rewards++;
	}
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "round=%d phase=%d escrow=%d pending_rewards=%d result=%d betting_deadline=%lld spin_deadline=%lld",
		m_RoundId, (int)m_Phase, Escrow, Rewards, m_Result, (long long)m_BettingDeadline, (long long)m_SpinDeadline);
	return aBuf;
}

bool CStealTeeRoulette::Cancel(std::string &MessageOut)
{
	if(!Enabled())
	{
		MessageOut = "roulette disabled";
		return false;
	}
	if(m_Phase == EPhase::IDLE)
	{
		MessageOut = "no active roulette round";
		return false;
	}
	RefundRound();
	MessageOut = "roulette round cancelled; all escrow wagers queued for return";
	return true;
}

bool CStealTeeRoulette::ForceNextResult(int Result, std::string &MessageOut)
{
	if(!Enabled())
	{
		MessageOut = "roulette disabled";
		return false;
	}
	if(Result < 0 || Result > 36)
	{
		MessageOut = "number must be between 0 and 36";
		return false;
	}
	if(m_Phase == EPhase::SPINNING)
	{
		MessageOut = "the wheel is already spinning";
		return false;
	}
	m_ForcedResult = Result;
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "next roulette round will land on %d", Result);
	MessageOut = aBuf;
	return true;
}
