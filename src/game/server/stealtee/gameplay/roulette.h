#ifndef GAME_SERVER_STEALTEE_GAMEPLAY_ROULETTE_H
#define GAME_SERVER_STEALTEE_GAMEPLAY_ROULETTE_H

#include <game/server/stealtee/core/definition.h>

#include <base/vmath.h>

#include <array>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class CStealTeeManager;
class CCharacter;

class CStealTeeRoulette
{
	enum class EPhase
	{
		IDLE = 0,
		BETTING,
		SPINNING,
	};

	enum class EWagerState
	{
		ESCROW = 0,
		REWARD,
		COMMITTING,
	};

	struct SWager
	{
		int m_RoundId = 0;
		int m_BetTile = 0;
		EWagerState m_State = EWagerState::ESCROW;
		int m_TargetBaseId = -1;
		int m_TargetSlotIndex = -1;
		int64_t m_StoredBalance = 0;
		bool m_Purchased = true;
		EStealTeeMutation m_Mutation = EStealTeeMutation::NONE;
		char m_aLogin[64] = "";
		char m_aDefinitionId[64] = "";
	};

	static constexpr int SELECTION_SECONDS = 15;
	static constexpr int BETTING_SECONDS = 10;
	static constexpr int SPIN_SECONDS = 6;
	static constexpr const char *JOURNAL_FILE = "braintee_roulette_rus3.txt";

	CStealTeeManager *m_pManager = nullptr;
	EPhase m_Phase = EPhase::IDLE;
	int m_RoundId = 1;
	int m_Result = -1;
	int64_t m_BettingDeadline = 0;
	int64_t m_SpinDeadline = 0;
	int m_SpinStartTick = 0;
	int m_ForcedResult = -1;
	float m_SpinStartAngle = -1.57079632679f;
	float m_IdleAngle = -1.57079632679f;
	std::vector<SWager> m_vWagers;
	std::vector<vec2> m_vCenters;
	std::array<std::optional<int>, 3> m_aArrowSnapIds{};
	int m_aSelectionUntilTick[SERVER_MAX_CLIENTS] = {};
	int m_aLastSelectionMessageTick[SERVER_MAX_CLIENTS] = {};
	bool m_aInsideCasino[SERVER_MAX_CLIENTS] = {};
	std::unordered_map<int, std::string> m_MountedRewards;

	bool Enabled() const;
	bool SaveJournal() const;
	void LoadJournal();
	void ReconcileCommittingWagers();
	void StartSpin();
	void SettleRound();
	void DeliverPendingRewards();
	void ShowCasinoState();
	void SendCasinoMessage(const char *pMessage, int Sound = -1) const;
	void ClearRuntimeClient(int ClientId);
	SWager *FindWager(const char *pLogin, int RoundId = -1);
	const SWager *FindWager(const char *pLogin, int RoundId = -1) const;
	bool SavedSlotMatches(const SWager &Wager) const;
	int WinningPayout(int BetTile, int Result) const;
	const SStealTeeDefinition *RewardDefinition(const SWager &Wager, int Payout) const;
	bool MountReward(int ClientId, SWager &Wager);
	void RefundRound();
	void FreeSnapIds();

public:
	void Init(CStealTeeManager *pManager);
	void ResetRuntime();
	void OnConfigLoaded();
	void OnMapScanBegin();
	void OnMapTile(int TileIndex, vec2 Pos);
	void Tick();
	void Snap(int SnappingClient);

	bool StartSelection(int ClientId, std::string &ErrorOut);
	bool OnHammerFire(CCharacter *pPlayer, vec2 TargetPos);
	bool StashMountedReward(int ClientId);
	bool IsRewardMounted(int ClientId) const;
	bool DiscardAccountWagers(const char *pLogin, int ClientId);
	bool PreparePlacement(int ClientId, int BaseId, int SlotIndex);
	void PlacementFailed(int ClientId);
	bool PlacementFinished(int ClientId);
	void OnPlayerLoggedIn(int ClientId);
	void OnPlayerDisconnect(int ClientId);

	std::string Status() const;
	bool Cancel(std::string &MessageOut);
	bool ForceNextResult(int Result, std::string &MessageOut);
};

#endif
