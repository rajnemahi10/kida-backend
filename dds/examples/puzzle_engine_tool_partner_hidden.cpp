#define PARTNER_TOTAL_WRAPPER 1

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <functional>
#include <vector>

#include <api/solve_board.hpp>
#include <solver_context/solver_context.hpp>
#include <utility/constants.h>

#include "game_engine.hpp"

namespace
{

struct Request
{
  int target = 0;
  int trump = 0;
  bool useOpening = false;
  Player leader = NORTH;
  Player openingPlayer = NORTH;
  EngineCard openingCard{};
  std::string north;
  std::string east;
  std::string south;
  std::string west;
  std::vector<std::string> moves;
};

struct HistoryTurnInfo
{
  std::string player;
  std::string card;
  bool optimal = false;
  std::vector<EngineCard> optimalCardsAtTurn;
  bool wrapperActive = false;
  bool wrapperLegal = false;
  std::vector<EngineCard> wrapperCardsAtTurn;
  std::string reason;
  int bestNsTotal = 0;
  int bestEwTotal = 0;
  int chosenNsTotal = 0;
  int chosenEwTotal = 0;
  int bestCurrentSideTotal = 0;
  int chosenCurrentSideTotal = 0;
  std::string side;
};

struct SolvedTotals
{
  int nsTotal = 0;
  int ewTotal = 0;
};

struct WrapperAnalysis
{
  bool active = false;
  int totalSplits = 0;
  int bestSplitWins = 0;
  std::vector<EngineCard> bestCards;
  std::map<std::string, int> splitWinsByCard;
  std::string reason;
};

struct PublicPlay
{
  Player player = NORTH;
  EngineCard card{};
};

struct VoidConstraints
{
  std::array<std::array<bool, DDS_SUITS>, DDS_HANDS> playerVoid{};
};

constexpr std::uint64_t kWrapperSolveBudget = 8000;
constexpr int kWrapperMonteCarloSamples = 400;
constexpr int kWrapperMonteCarloTargetSolveCalls = 960;
constexpr int kWrapperMonteCarloMaxAttemptsFactor = 16;
constexpr std::size_t kWrapperMonteCarloUnknownCardThreshold = 12;

auto trim(const std::string& input) -> std::string
{
  std::size_t start = 0;
  while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start])))
  {
    ++start;
  }

  std::size_t end = input.size();
  while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1])))
  {
    --end;
  }

  return input.substr(start, end - start);
}

auto split(const std::string& input, const char delim) -> std::vector<std::string>
{
  std::vector<std::string> parts;
  std::stringstream stream(input);
  std::string item;

  while (std::getline(stream, item, delim))
  {
    parts.push_back(trim(item));
  }

  return parts;
}

auto parsePlayer(const std::string& text, Player* player) -> bool
{
  if (text.empty())
    return false;

  switch (std::toupper(static_cast<unsigned char>(text[0])))
  {
    case 'N':
      *player = NORTH;
      return true;
    case 'E':
      *player = EAST;
      return true;
    case 'S':
      *player = SOUTH;
      return true;
    case 'W':
      *player = WEST;
      return true;
    default:
      return false;
  }
}

auto parseTrump(const std::string& text, int* trump) -> bool
{
  if (text.empty())
    return false;

  switch (std::toupper(static_cast<unsigned char>(text[0])))
  {
    case 'S':
      *trump = 0;
      return true;
    case 'H':
      *trump = 1;
      return true;
    case 'D':
      *trump = 2;
      return true;
    case 'C':
      *trump = 3;
      return true;
    case 'N':
      *trump = DDS_NOTRUMP;
      return true;
    default:
      return false;
  }
}

auto playerName(const Player player) -> const char*
{
  switch (player)
  {
    case NORTH:
      return "N";
    case EAST:
      return "E";
    case SOUTH:
      return "S";
    case WEST:
      return "W";
    default:
      return "?";
  }
}

auto sideName(const Partnership side) -> const char*
{
  return side == NS_SIDE ? "NS" : "EW";
}

auto suitChar(const int suit) -> char
{
  static constexpr char suits[] = {'S', 'H', 'D', 'C', 'N'};
  if (suit < 0 || suit >= DDS_STRAINS)
    return '?';
  return suits[suit];
}

auto rankString(const int rank) -> std::string
{
  if (rank >= 2 && rank <= 9)
    return std::string(1, static_cast<char>('0' + rank));
  switch (rank)
  {
    case 10:
      return "T";
    case 11:
      return "J";
    case 12:
      return "Q";
    case 13:
      return "K";
    case 14:
      return "A";
    default:
      return "?";
  }
}

auto cardString(const EngineCard& card) -> std::string
{
  return std::string(1, suitChar(card.suit)) + rankString(card.rank);
}

auto jsonEscape(const std::string& input) -> std::string
{
  std::string out;
  out.reserve(input.size() + 8);
  for (const char ch : input)
  {
    switch (ch)
    {
      case '\\':
        out += "\\\\";
        break;
      case '"':
        out += "\\\"";
        break;
      case '\n':
        out += "\\n";
        break;
      default:
        out.push_back(ch);
        break;
    }
  }
  return out;
}

auto sameCard(const EngineCard& lhs, const EngineCard& rhs) -> bool
{
  return lhs.suit == rhs.suit && lhs.rank == rhs.rank;
}

auto compareCards(const EngineCard& lhs, const EngineCard& rhs) -> bool
{
  if (lhs.suit != rhs.suit)
  {
    return lhs.suit < rhs.suit;
  }
  return lhs.rank > rhs.rank;
}

auto containsCard(const std::vector<EngineCard>& cards, const EngineCard& target) -> bool
{
  return std::any_of(cards.begin(), cards.end(), [&](const EngineCard& card) {
    return sameCard(card, target);
  });
}

auto cappedMultiply(
  const std::uint64_t lhs,
  const std::uint64_t rhs,
  const std::uint64_t cap) -> std::uint64_t
{
  if (lhs == 0 || rhs == 0)
  {
    return 0;
  }
  if (lhs > cap / rhs)
  {
    return cap;
  }
  return std::min(cap, lhs * rhs);
}

auto cappedCombination(
  int n,
  int k,
  const std::uint64_t cap) -> std::uint64_t
{
  if (k < 0 || k > n)
  {
    return 0;
  }
  k = std::min(k, n - k);
  std::uint64_t result = 1;
  for (int i = 1; i <= k; ++i)
  {
    result = cappedMultiply(result, static_cast<std::uint64_t>(n - k + i), cap);
    result /= static_cast<std::uint64_t>(i);
    if (result >= cap)
    {
      return cap;
    }
  }
  return result;
}

auto cappedAssignmentUpperBound(
  const std::vector<int>& hiddenTargets,
  const std::uint64_t cap) -> std::uint64_t
{
  int remaining = std::accumulate(hiddenTargets.begin(), hiddenTargets.end(), 0);
  std::uint64_t result = 1;
  for (std::size_t i = 0; i + 1 < hiddenTargets.size(); ++i)
  {
    result = cappedMultiply(result, cappedCombination(remaining, hiddenTargets[i], cap), cap);
    if (result >= cap)
    {
      return cap;
    }
    remaining -= hiddenTargets[i];
  }
  return result;
}

auto makeMask(const int rank) -> unsigned
{
  return static_cast<unsigned>(bit_map_rank[rank] << 2);
}

auto countCurrentTrickCards(const Deal& deal) -> int
{
  int count = 0;
  while (count < 3 && deal.currentTrickRank[count] != 0)
  {
    ++count;
  }
  return count;
}

auto countCardsInHands(const Deal& deal, const Player player) -> int
{
  int total = 0;
  for (int suit = 0; suit < DDS_SUITS; ++suit)
  {
    unsigned cards = deal.remainCards[player][suit] >> 2;
    while (cards != 0)
    {
      cards &= (cards - 1);
      ++total;
    }
  }
  return total;
}

auto countCardsInAllHands(const Deal& deal) -> int
{
  int total = 0;
  for (int player = 0; player < DDS_HANDS; ++player)
  {
    total += countCardsInHands(deal, static_cast<Player>(player));
  }
  return total;
}

auto cardsToPlayCount(const Deal& deal) -> int
{
  return countCardsInAllHands(deal) + countCurrentTrickCards(deal);
}

auto remainingTricks(const Deal& deal) -> int
{
  return cardsToPlayCount(deal) / 4;
}

auto sideForPlayer(const Player player) -> Partnership
{
  return (player == NORTH || player == SOUTH) ? NS_SIDE : EW_SIDE;
}

auto dealCurrentPlayer(const Deal& deal) -> Player
{
  const int offset = countCurrentTrickCards(deal);
  return static_cast<Player>((deal.first + offset) % DDS_HANDS);
}

auto determineTrickWinner(
  const int trump,
  const Player leader,
  const std::array<EngineCard, DDS_HANDS>& trick) -> Player
{
  int bestIndex = 0;
  int bestSuit = trick[0].suit;
  int bestRank = trick[0].rank;
  bool trumpPlayed = (bestSuit == trump);

  for (int i = 1; i < DDS_HANDS; ++i)
  {
    const EngineCard& card = trick[i];
    if (card.suit == trump)
    {
      if (!trumpPlayed || card.rank > bestRank)
      {
        bestIndex = i;
        bestSuit = card.suit;
        bestRank = card.rank;
        trumpPlayed = true;
      }
    }
    else if (!trumpPlayed && card.suit == bestSuit && card.rank > bestRank)
    {
      bestIndex = i;
      bestRank = card.rank;
    }
  }

  return static_cast<Player>((leader + bestIndex) % DDS_HANDS);
}

struct TrickResolution
{
  bool completed = false;
  Player winner = NORTH;
};

auto applyCardToDeal(Deal& deal, const Player player, const EngineCard& card) -> TrickResolution
{
  deal.remainCards[player][card.suit] &= ~makeMask(card.rank);

  TrickResolution resolution;
  const int trickCount = countCurrentTrickCards(deal);

  if (trickCount == 0)
  {
    deal.currentTrickSuit[0] = card.suit;
    deal.currentTrickRank[0] = card.rank;
    return resolution;
  }

  if (trickCount < 3)
  {
    deal.currentTrickSuit[trickCount] = card.suit;
    deal.currentTrickRank[trickCount] = card.rank;
    return resolution;
  }

  std::array<EngineCard, DDS_HANDS> trickCards{};
  for (int i = 0; i < 3; ++i)
  {
    trickCards[i] = {deal.currentTrickSuit[i], deal.currentTrickRank[i]};
  }
  trickCards[3] = card;

  resolution.completed = true;
  resolution.winner = determineTrickWinner(deal.trump, static_cast<Player>(deal.first), trickCards);
  deal.first = resolution.winner;
  std::fill(std::begin(deal.currentTrickSuit), std::end(deal.currentTrickSuit), 0);
  std::fill(std::begin(deal.currentTrickRank), std::end(deal.currentTrickRank), 0);
  return resolution;
}

auto solveFutureTotals(
  SolverContext& ctx,
  const Deal& deal,
  const int nsTricks,
  const int ewTricks,
  SolvedTotals* totals) -> int
{
  if (cardsToPlayCount(deal) == 0)
  {
    totals->nsTotal = nsTricks;
    totals->ewTotal = ewTricks;
    return RETURN_NO_FAULT;
  }

  FutureTricks future{};
  const int rc = SolveBoard(ctx, deal, -1, 1, 1, &future);
  if (rc != RETURN_NO_FAULT)
  {
    return rc;
  }

  const Partnership sideToPlay = sideForPlayer(dealCurrentPlayer(deal));
  const int tricksLeft = remainingTricks(deal);
  const int nsFuture = (sideToPlay == NS_SIDE) ? future.score[0] : tricksLeft - future.score[0];
  totals->nsTotal = nsTricks + nsFuture;
  totals->ewTotal = ewTricks + (tricksLeft - nsFuture);
  return RETURN_NO_FAULT;
}

auto evaluateCardOnDeal(
  SolverContext& ctx,
  const Deal& deal,
  const EngineCard& card,
  const int nsTricks,
  const int ewTricks,
  SolvedTotals* totals) -> int
{
  Deal nextDeal = deal;
  int ns = nsTricks;
  int ew = ewTricks;
  const Player player = dealCurrentPlayer(deal);
  const TrickResolution trick = applyCardToDeal(nextDeal, player, card);
  if (trick.completed)
  {
    if (sideForPlayer(trick.winner) == NS_SIDE)
    {
      ++ns;
    }
    else
    {
      ++ew;
    }
  }

  return solveFutureTotals(ctx, nextDeal, ns, ew, totals);
}

auto remainingCardsForPlayer(const Deal& deal, const Player player) -> std::vector<EngineCard>
{
  std::vector<EngineCard> cards;
  for (int suit = 0; suit < DDS_SUITS; ++suit)
  {
    unsigned holding = deal.remainCards[player][suit] >> 2;
    for (int rank = 14; rank >= 2; --rank)
    {
      if ((holding & bit_map_rank[rank]) != 0)
      {
        cards.push_back({suit, rank});
      }
    }
  }
  std::sort(cards.begin(), cards.end(), compareCards);
  return cards;
}

auto buildPublicPlays(const Request& request, const std::vector<PlayedMove>& history) -> std::vector<PublicPlay>
{
  std::vector<PublicPlay> plays;
  if (request.useOpening)
  {
    plays.push_back({request.openingPlayer, request.openingCard});
  }
  for (const PlayedMove& move : history)
  {
    plays.push_back({move.player, move.card});
  }
  return plays;
}

auto inferVoidConstraints(const std::vector<PublicPlay>& plays) -> VoidConstraints
{
  VoidConstraints constraints;
  std::vector<PublicPlay> trick;
  trick.reserve(DDS_HANDS);

  for (const PublicPlay& play : plays)
  {
    if (!trick.empty())
    {
      const int leadSuit = trick.front().card.suit;
      if (play.card.suit != leadSuit)
      {
        constraints.playerVoid[play.player][leadSuit] = true;
      }
    }

    trick.push_back(play);
    if (trick.size() == DDS_HANDS)
    {
      trick.clear();
    }
  }

  return constraints;
}

auto partnerForPlayer(const Player player) -> Player
{
  switch (player)
  {
    case NORTH:
      return SOUTH;
    case SOUTH:
      return NORTH;
    case EAST:
      return WEST;
    case WEST:
      return EAST;
    default:
      return NORTH;
  }
}

auto opponentPlayersForSide(const Partnership side) -> std::array<Player, 2>
{
  if (side == NS_SIDE)
  {
    return {EAST, WEST};
  }
  return {NORTH, SOUTH};
}

auto buildRemainingCardsForPlayers(
  const Deal& deal,
  const std::vector<Player>& players) -> std::vector<EngineCard>
{
  std::vector<EngineCard> cards;
  for (const Player player : players)
  {
    std::vector<EngineCard> playerCards = remainingCardsForPlayer(deal, player);
    cards.insert(cards.end(), playerCards.begin(), playerCards.end());
  }
  std::sort(cards.begin(), cards.end(), compareCards);
  return cards;
}

auto evaluateWrapperForCurrentSide(
  const PuzzleEngine& engine,
  const Request& request,
  const PositionAnalysis& analysis,
  const int nsTricks,
  const int ewTricks) -> WrapperAnalysis
{
  WrapperAnalysis wrapper;
  if (analysis.optimalCards.empty())
  {
    return wrapper;
  }

  wrapper.active = true;
  if (analysis.optimalCards.size() == 1)
  {
    wrapper.totalSplits = 1;
    wrapper.bestSplitWins = 1;
    wrapper.bestCards = analysis.optimalCards;
    wrapper.splitWinsByCard[cardString(analysis.optimalCards.front())] = 1;
    wrapper.reason =
      "Wrapper skipped split search because DDS already has a single optimal card.";
    return wrapper;
  }

  const Deal& actualDeal = engine.deal();
  const Player currentPlayer = analysis.player;
  const Player partner = partnerForPlayer(currentPlayer);
  const std::array<Player, 2> opponents = opponentPlayersForSide(analysis.side);
  const std::vector<PublicPlay> publicPlays = buildPublicPlays(request, engine.history());
  const VoidConstraints constraints = inferVoidConstraints(publicPlays);

  std::vector<Player> hiddenPlayers;
#if defined(PARTNER_TOTAL_WRAPPER)
  hiddenPlayers = {partner, opponents[0], opponents[1]};
#else
  hiddenPlayers = {opponents[0], opponents[1]};
#endif

  std::vector<EngineCard> unknownCards = buildRemainingCardsForPlayers(actualDeal, hiddenPlayers);
  std::vector<int> hiddenTargets;
  hiddenTargets.reserve(hiddenPlayers.size());
  for (const Player player : hiddenPlayers)
  {
    hiddenTargets.push_back(countCardsInHands(actualDeal, player));
  }

  const std::uint64_t splitUpperBound =
    cappedAssignmentUpperBound(hiddenTargets, kWrapperSolveBudget);
  const std::uint64_t estimatedSolveUpperBound =
    cappedMultiply(
      splitUpperBound,
      static_cast<std::uint64_t>(analysis.optimalCards.size()),
      kWrapperSolveBudget + 1);
  const bool useMonteCarlo =
    (estimatedSolveUpperBound > kWrapperSolveBudget) ||
    (unknownCards.size() >= kWrapperMonteCarloUnknownCardThreshold);

  std::vector<std::string> candidateKeys;
  candidateKeys.reserve(analysis.optimalCards.size());
  for (const EngineCard& card : analysis.optimalCards)
  {
    candidateKeys.push_back(cardString(card));
  }
  std::vector<int> candidateSplitWins(analysis.optimalCards.size(), 0);

  std::sort(
    unknownCards.begin(),
    unknownCards.end(),
    [&](const EngineCard& lhs, const EngineCard& rhs)
    {
      int lhsRecipients = 0;
      int rhsRecipients = 0;
      for (const Player player : hiddenPlayers)
      {
        if (!constraints.playerVoid[player][lhs.suit])
        {
          ++lhsRecipients;
        }
        if (!constraints.playerVoid[player][rhs.suit])
        {
          ++rhsRecipients;
        }
      }

      if (lhsRecipients != rhsRecipients)
      {
        return lhsRecipients < rhsRecipients;
      }
      return compareCards(lhs, rhs);
    });

  std::vector<std::array<int, DDS_SUITS>> suffixSuitCounts(unknownCards.size() + 1);
  for (int index = static_cast<int>(unknownCards.size()) - 1; index >= 0; --index)
  {
    suffixSuitCounts[index] = suffixSuitCounts[index + 1];
    ++suffixSuitCounts[index][unknownCards[index].suit];
  }

  Deal baseDeal = actualDeal;
  for (const Player player : hiddenPlayers)
  {
    for (int suit = 0; suit < DDS_SUITS; ++suit)
    {
      baseDeal.remainCards[player][suit] = 0;
    }
  }

  std::array<std::vector<EngineCard>, DDS_HANDS> assignedCards;
  assignedCards[currentPlayer] = remainingCardsForPlayer(actualDeal, currentPlayer);
#if !defined(PARTNER_TOTAL_WRAPPER)
  assignedCards[partner] = remainingCardsForPlayer(actualDeal, partner);
#endif
  for (std::size_t i = 0; i < hiddenPlayers.size(); ++i)
  {
    assignedCards[hiddenPlayers[i]].reserve(hiddenTargets[i]);
  }

  std::vector<int> hiddenCounts(hiddenPlayers.size(), 0);
  SolverContext solverCtx;
  bool usedSampling = false;
  auto assignmentStillFeasible = [&](const std::vector<int>& counts, const std::size_t nextIndex) -> bool
  {
    for (std::size_t i = 0; i < hiddenTargets.size(); ++i)
    {
      if (counts[i] > hiddenTargets[i])
      {
        return false;
      }
    }

    const int remaining = static_cast<int>(unknownCards.size() - nextIndex);
    for (std::size_t i = 0; i < hiddenTargets.size(); ++i)
    {
      if (counts[i] + remaining < hiddenTargets[i])
      {
        return false;
      }
    }

    for (std::size_t i = 0; i < hiddenTargets.size(); ++i)
    {
      int legalAvailable = 0;
      for (int suit = 0; suit < DDS_SUITS; ++suit)
      {
        if (!constraints.playerVoid[hiddenPlayers[i]][suit])
        {
          legalAvailable += suffixSuitCounts[nextIndex][suit];
        }
      }
      if (counts[i] + legalAvailable < hiddenTargets[i])
      {
        return false;
      }
    }
    return true;
  };
  auto scoreSplitAssignments = [&](const std::array<std::vector<EngineCard>, DDS_HANDS>& splitAssignments) -> void
  {
    Deal splitDeal = baseDeal;
    for (const Player player : hiddenPlayers)
    {
      for (const EngineCard& card : splitAssignments[player])
      {
        splitDeal.remainCards[player][card.suit] |= makeMask(card.rank);
      }
    }

    int bestSideTotalForSplit = -1;
    std::vector<std::size_t> bestCandidateIndices;

    for (std::size_t candidateIndex = 0; candidateIndex < analysis.optimalCards.size(); ++candidateIndex)
    {
      SolvedTotals totals{};
      const EngineCard& candidate = analysis.optimalCards[candidateIndex];
      const int rc =
        evaluateCardOnDeal(solverCtx, splitDeal, candidate, nsTricks, ewTricks, &totals);
      if (rc != RETURN_NO_FAULT)
      {
        continue;
      }

      const int currentSideTotal = (analysis.side == NS_SIDE) ? totals.nsTotal : totals.ewTotal;
      if (currentSideTotal > bestSideTotalForSplit)
      {
        bestSideTotalForSplit = currentSideTotal;
        bestCandidateIndices = {candidateIndex};
      }
      else if (currentSideTotal == bestSideTotalForSplit)
      {
        bestCandidateIndices.push_back(candidateIndex);
      }
    }

    if (bestSideTotalForSplit >= 0)
    {
      ++wrapper.totalSplits;
      for (const std::size_t candidateIndex : bestCandidateIndices)
      {
        ++candidateSplitWins[candidateIndex];
      }
    }
  };

  if (useMonteCarlo)
  {
    usedSampling = true;
    std::uint32_t seed = 2166136261u;
    auto mixSeed = [&](const std::uint32_t value) {
      seed ^= value + 0x9e3779b9u + (seed << 6) + (seed >> 2);
    };
    mixSeed(static_cast<std::uint32_t>(analysis.player));
    mixSeed(static_cast<std::uint32_t>(nsTricks));
    mixSeed(static_cast<std::uint32_t>(ewTricks));
    mixSeed(static_cast<std::uint32_t>(analysis.optimalCards.size()));
    for (const EngineCard& card : unknownCards)
    {
      mixSeed(static_cast<std::uint32_t>((card.suit << 8) | card.rank));
    }

    std::mt19937 rng(seed);
    const int sampleBudgetFromCandidates = std::max(
      24,
      kWrapperMonteCarloTargetSolveCalls /
        std::max(1, static_cast<int>(analysis.optimalCards.size())));
    const int targetSamples = std::min<int>(
      std::min(kWrapperMonteCarloSamples, sampleBudgetFromCandidates),
      static_cast<int>(std::max<std::uint64_t>(1, splitUpperBound)));
    const int maxAttempts = targetSamples * kWrapperMonteCarloMaxAttemptsFactor;

    for (int attempt = 0; attempt < maxAttempts && wrapper.totalSplits < targetSamples; ++attempt)
    {
      std::array<std::vector<EngineCard>, DDS_HANDS> sampleAssignments;
      for (std::size_t i = 0; i < hiddenPlayers.size(); ++i)
      {
        sampleAssignments[hiddenPlayers[i]].reserve(hiddenTargets[i]);
      }
      std::vector<int> sampleCounts(hiddenPlayers.size(), 0);
      bool success = true;

      for (std::size_t index = 0; index < unknownCards.size(); ++index)
      {
        const EngineCard card = unknownCards[index];
        std::vector<std::size_t> eligible;
        std::vector<int> weights;
        int totalWeight = 0;

        for (std::size_t i = 0; i < hiddenPlayers.size(); ++i)
        {
          const Player hiddenPlayer = hiddenPlayers[i];
          if (constraints.playerVoid[hiddenPlayer][card.suit] ||
              sampleCounts[i] >= hiddenTargets[i])
          {
            continue;
          }

          ++sampleCounts[i];
          const bool feasible = assignmentStillFeasible(sampleCounts, index + 1);
          --sampleCounts[i];
          if (!feasible)
          {
            continue;
          }

          const int weight = std::max(1, hiddenTargets[i] - sampleCounts[i]);
          eligible.push_back(i);
          weights.push_back(weight);
          totalWeight += weight;
        }

        if (eligible.empty())
        {
          success = false;
          break;
        }

        std::uniform_int_distribution<int> pick(1, totalWeight);
        int choice = pick(rng);
        std::size_t chosen = eligible.back();
        for (std::size_t i = 0; i < eligible.size(); ++i)
        {
          choice -= weights[i];
          if (choice <= 0)
          {
            chosen = eligible[i];
            break;
          }
        }

        sampleAssignments[hiddenPlayers[chosen]].push_back(card);
        ++sampleCounts[chosen];
      }

      if (!success || !assignmentStillFeasible(sampleCounts, unknownCards.size()))
      {
        continue;
      }

      scoreSplitAssignments(sampleAssignments);
    }
  }
  else
  {
  std::function<void(std::size_t)> backtrack = [&](std::size_t index)
  {
    if (!assignmentStillFeasible(hiddenCounts, index))
    {
      return;
    }

    if (index == unknownCards.size())
    {
      scoreSplitAssignments(assignedCards);
      return;
    }

    const EngineCard card = unknownCards[index];
    for (std::size_t i = 0; i < hiddenPlayers.size(); ++i)
    {
      const Player hiddenPlayer = hiddenPlayers[i];
      if (constraints.playerVoid[hiddenPlayer][card.suit] ||
          hiddenCounts[i] >= hiddenTargets[i])
      {
        continue;
      }

      assignedCards[hiddenPlayer].push_back(card);
      ++hiddenCounts[i];
      backtrack(index + 1);
      --hiddenCounts[i];
      assignedCards[hiddenPlayer].pop_back();
    }
  };

  backtrack(0);
  }

  for (std::size_t i = 0; i < candidateKeys.size(); ++i)
  {
    wrapper.splitWinsByCard[candidateKeys[i]] = candidateSplitWins[i];
    wrapper.bestSplitWins = std::max(wrapper.bestSplitWins, candidateSplitWins[i]);
  }

  for (std::size_t i = 0; i < analysis.optimalCards.size(); ++i)
  {
    if (candidateSplitWins[i] == wrapper.bestSplitWins)
    {
      wrapper.bestCards.push_back(analysis.optimalCards[i]);
    }
  }

  if (wrapper.totalSplits == 0)
  {
    if (usedSampling)
    {
      wrapper.bestCards = analysis.optimalCards;
      for (const EngineCard& card : analysis.optimalCards)
      {
        wrapper.splitWinsByCard[cardString(card)] = 0;
      }
      std::ostringstream out;
      out << "Wrapper sampled no legal hidden splits after "
          << (kWrapperMonteCarloSamples * kWrapperMonteCarloMaxAttemptsFactor)
          << " attempts, so it falls back to the DDS-optimal set.";
      wrapper.reason = out.str();
      return wrapper;
    }
#if defined(PARTNER_TOTAL_WRAPPER)
    wrapper.reason =
      "Wrapper found no legal hidden-hand splits consistent with play history, so it falls back to the DDS-optimal cards.";
#else
    const std::string unknownSide = sideName(analysis.side == NS_SIDE ? EW_SIDE : NS_SIDE);
    wrapper.reason =
      "Wrapper found no legal " + unknownSide +
      " splits consistent with play history, so it falls back to the DDS-optimal cards.";
#endif
  }
  else if (wrapper.bestCards.size() == 1)
  {
    std::ostringstream out;
    out << "Wrapper active for " << sideName(analysis.side)
        << ": among the current DDS-optimal cards, "
        << cardString(wrapper.bestCards.front()) << " is best on "
        << wrapper.bestSplitWins << " of " << wrapper.totalSplits;
#if defined(PARTNER_TOTAL_WRAPPER)
    out << (usedSampling ? " sampled legal hidden-hand splits consistent with play history."
                         : " legal hidden-hand splits consistent with play history.");
#else
    const std::string unknownSide = sideName(analysis.side == NS_SIDE ? EW_SIDE : NS_SIDE);
    if (usedSampling)
    {
      out << " sampled legal " << unknownSide << " splits consistent with play history.";
    }
    else
    {
      out << " legal " << unknownSide << " splits consistent with play history.";
    }
#endif
    wrapper.reason = out.str();
  }
  else
  {
    std::ostringstream out;
    out << "Wrapper active for " << sideName(analysis.side) << ": ";
    for (std::size_t i = 0; i < wrapper.bestCards.size(); ++i)
    {
      if (i != 0)
      {
        out << (i + 1 == wrapper.bestCards.size() ? " and " : ", ");
      }
      out << cardString(wrapper.bestCards[i]);
    }
    out << " tie as wrapper-legal cards, each being best on "
        << wrapper.bestSplitWins << " of " << wrapper.totalSplits;
#if defined(PARTNER_TOTAL_WRAPPER)
    out << (usedSampling ? " sampled legal hidden-hand splits."
                         : " legal hidden-hand splits.");
#else
    const std::string unknownSide = sideName(analysis.side == NS_SIDE ? EW_SIDE : NS_SIDE);
    if (usedSampling)
    {
      out << " sampled legal " << unknownSide << " splits.";
    }
    else
    {
      out << " legal " << unknownSide << " splits.";
    }
#endif
    wrapper.reason = out.str();
  }

  return wrapper;
}

auto bestOtherSideTotal(
  const PositionAnalysis& analysis,
  const int chosenCurrentSideTotal) -> int
{
  int bestOther = -1;
  for (const MoveEvaluation& evaluation : analysis.evaluations)
  {
    if (evaluation.currentSideTotalTricksIfPlayed != chosenCurrentSideTotal)
    {
      bestOther = std::max(bestOther, evaluation.currentSideTotalTricksIfPlayed);
    }
  }
  return bestOther;
}

auto reasonForEvaluation(
  const PositionAnalysis& analysis,
  const MoveEvaluation& evaluation) -> std::string
{
  const bool nsSide = (analysis.side == NS_SIDE);
  const std::string side = sideName(analysis.side);
  const int chosen = evaluation.currentSideTotalTricksIfPlayed;
  const int best = analysis.bestCurrentSideTotal;
  const int otherBest = bestOtherSideTotal(analysis, chosen);
  const int targetTotal = nsSide ? analysis.bestNsTotal : analysis.bestEwTotal;
  const int chosenNs = evaluation.nsTotalTricksIfPlayed;
  const int chosenEw = evaluation.ewTotalTricksIfPlayed;

  std::ostringstream out;
  if (evaluation.optimal)
  {
    out << "Optimal because it keeps " << side << " at "
        << targetTotal << " total tricks, which is the best achievable result from this position";
    if (otherBest >= 0 && otherBest < best)
    {
      out << ". Other legal cards only keep " << side
          << " to " << otherBest;
    }
    out << ". Result after this card: NS " << chosenNs
        << " / EW " << chosenEw << ".";
  }
  else
  {
    out << "Not optimal because it leaves " << side
        << " with only " << chosen
        << " total tricks from here, while the best legal moves keep "
        << side << " to " << best
        << ". Result after this card: NS " << chosenNs
        << " / EW " << chosenEw << ".";
  }
  return out.str();
}

auto emitJsonString(const std::string& value) -> void
{
  std::cout << "\"" << jsonEscape(value) << "\"";
}

auto findEvaluation(
  const PositionAnalysis& analysis,
  const EngineCard& card) -> const MoveEvaluation*
{
  for (const MoveEvaluation& evaluation : analysis.evaluations)
  {
    if (sameCard(evaluation.card, card))
    {
      return &evaluation;
    }
  }
  return nullptr;
}

auto readRequest(Request* request, std::string* error) -> bool
{
  std::map<std::string, std::string> kv;
  std::string line;

  while (std::getline(std::cin, line))
  {
    line = trim(line);
    if (line.empty())
      continue;

    const std::size_t pos = line.find('=');
    if (pos == std::string::npos)
    {
      *error = "Malformed line: " + line;
      return false;
    }

    kv[trim(line.substr(0, pos))] = trim(line.substr(pos + 1));
  }

  if (kv.count("target") == 0 || kv.count("trump") == 0 || kv.count("start") == 0)
  {
    *error = "Missing target, trump, or start";
    return false;
  }

  request->target = std::atoi(kv["target"].c_str());
  if (!parseTrump(kv["trump"], &request->trump))
  {
    *error = "Invalid trump";
    return false;
  }

  request->north = kv["north"];
  request->east = kv["east"];
  request->south = kv["south"];
  request->west = kv["west"];

  if (kv["start"].rfind("leader:", 0) == 0)
  {
    if (!parsePlayer(kv["start"].substr(7), &request->leader))
    {
      *error = "Invalid leader";
      return false;
    }
  }
  else if (kv["start"].rfind("opening:", 0) == 0)
  {
    request->useOpening = true;
    const std::vector<std::string> parts = split(kv["start"], ':');
    if (parts.size() != 3 ||
        !parsePlayer(parts[1], &request->openingPlayer) ||
        PuzzleEngine::parseCard(parts[2], &request->openingCard) != RETURN_NO_FAULT)
    {
      *error = "Invalid opening specification";
      return false;
    }
  }
  else
  {
    *error = "Start must be leader:<player> or opening:<player>:<card>";
    return false;
  }

  if (kv.count("moves") != 0 && !kv["moves"].empty())
  {
    request->moves = split(kv["moves"], ',');
    request->moves.erase(
      std::remove_if(
        request->moves.begin(),
        request->moves.end(),
        [](const std::string& item) { return item.empty(); }),
      request->moves.end());
  }

  return true;
}

auto emitCards(const std::vector<EngineCard>& cards) -> void
{
  std::cout << "[";
  for (std::size_t i = 0; i < cards.size(); ++i)
  {
    if (i != 0)
      std::cout << ",";
    std::cout << "\"" << cardString(cards[i]) << "\"";
  }
  std::cout << "]";
}

auto emitError(const int code, const std::string& message) -> int
{
  char detail[80] = {};
  ErrorMessage(code, detail);
  std::string fullMessage = message;
  if (detail[0] != '\0')
  {
    fullMessage += " (";
    fullMessage += detail;
    fullMessage += ")";
  }

  std::cout << "{"
            << "\"status\":\"error\","
            << "\"code\":" << code << ","
            << "\"message\":\"" << jsonEscape(fullMessage) << "\""
            << "}\n";
  return 1;
}

}  // namespace

auto main() -> int
{
  Request request;
  std::string parseError;

  if (!readRequest(&request, &parseError))
  {
    return emitError(-1000, parseError);
  }

  PuzzleEngine engine;
  engine.setTarget(request.target);

  std::array<std::string, DDS_HANDS> hands = {
    request.north,
    request.east,
    request.south,
    request.west,
  };

  int rc = RETURN_NO_FAULT;
  if (request.useOpening)
  {
    rc = engine.loadPosition(
      hands,
      request.trump,
      OpeningLead{request.openingPlayer, request.openingCard});
  }
  else
  {
    rc = engine.loadPosition(hands, request.trump, request.leader);
  }

  if (rc != RETURN_NO_FAULT)
  {
    return emitError(rc, "Failed to load position");
  }

  std::vector<HistoryTurnInfo> historyInfo;
  for (const std::string& moveText : request.moves)
  {
    rc = engine.analyseCurrentPosition();
    if (rc != RETURN_NO_FAULT)
    {
      return emitError(rc, "Analysis failed before replay move: " + moveText);
    }

    EngineCard card;
    if (PuzzleEngine::parseCard(moveText, &card) != RETURN_NO_FAULT)
    {
      return emitError(RETURN_PBN_FAULT, "Invalid move card: " + moveText);
    }

    const PositionAnalysis& turnAnalysis = engine.analysis();
    const WrapperAnalysis turnWrapper =
      evaluateWrapperForCurrentSide(
        engine,
        request,
        turnAnalysis,
        engine.result().nsTricks,
        engine.result().ewTricks);
    const MoveEvaluation* chosenEvaluation = findEvaluation(turnAnalysis, card);
    if (chosenEvaluation == nullptr)
    {
      return emitError(RETURN_PLAY_FAULT, "Move not legal in position: " + moveText);
    }

    HistoryTurnInfo turnInfo;
    turnInfo.player = playerName(turnAnalysis.player);
    turnInfo.card = cardString(card);
    turnInfo.optimal = chosenEvaluation->optimal;
    turnInfo.optimalCardsAtTurn = turnAnalysis.optimalCards;
    turnInfo.wrapperActive = turnWrapper.active;
    turnInfo.wrapperLegal = turnWrapper.active && containsCard(turnWrapper.bestCards, card);
    turnInfo.wrapperCardsAtTurn = turnWrapper.bestCards;
    turnInfo.reason = reasonForEvaluation(turnAnalysis, *chosenEvaluation);
    turnInfo.bestNsTotal = turnAnalysis.bestNsTotal;
    turnInfo.bestEwTotal = turnAnalysis.bestEwTotal;
    turnInfo.chosenNsTotal = chosenEvaluation->nsTotalTricksIfPlayed;
    turnInfo.chosenEwTotal = chosenEvaluation->ewTotalTricksIfPlayed;
    turnInfo.bestCurrentSideTotal = turnAnalysis.bestCurrentSideTotal;
    turnInfo.chosenCurrentSideTotal = chosenEvaluation->currentSideTotalTricksIfPlayed;
    turnInfo.side = sideName(turnAnalysis.side);

    rc = engine.playMove(card);
    if (rc != RETURN_NO_FAULT)
    {
      return emitError(rc, "Failed to replay move: " + moveText);
    }

    historyInfo.push_back(turnInfo);
  }

  rc = engine.analyseCurrentPosition();
  if (rc != RETURN_NO_FAULT && !engine.finished())
  {
    return emitError(rc, "Analysis failed");
  }

  const PuzzleResult result = engine.result();
  const PositionAnalysis& analysis = engine.analysis();
  const std::vector<PlayedMove>& history = engine.history();
  const WrapperAnalysis wrapper =
    evaluateWrapperForCurrentSide(engine, request, analysis, result.nsTricks, result.ewTricks);

  std::cout << "{";
  std::cout << "\"status\":\"ok\",";
  std::cout << "\"result\":{"
            << "\"target\":" << result.target << ","
            << "\"nsTricks\":" << result.nsTricks << ","
            << "\"ewTricks\":" << result.ewTricks << ","
            << "\"smartPlay\":" << (result.smartPlay ? "true" : "false") << ","
            << "\"targetReached\":" << (result.targetReached ? "true" : "false") << ","
            << "\"finished\":" << (result.finished ? "true" : "false")
            << "},";

  std::cout << "\"analysis\":{"
            << "\"player\":\"" << playerName(analysis.player) << "\","
            << "\"side\":\"" << sideName(analysis.side) << "\","
            << "\"bestNsTotal\":" << analysis.bestNsTotal << ","
            << "\"bestEwTotal\":" << analysis.bestEwTotal << ","
            << "\"bestCurrentSideTotal\":" << analysis.bestCurrentSideTotal << ",";

  std::cout << "\"legalCards\":";
  emitCards(analysis.legalCards);
  std::cout << ",";

  std::cout << "\"optimalCards\":";
  emitCards(analysis.optimalCards);
  std::cout << ",";

  std::cout << "\"wrapperActive\":" << (wrapper.active ? "true" : "false") << ",";
  std::cout << "\"wrapperCards\":";
  emitCards(wrapper.bestCards);
  std::cout << ",";
  std::cout << "\"wrapperTotalSplits\":" << wrapper.totalSplits << ",";
  std::cout << "\"wrapperBestSplitWins\":" << wrapper.bestSplitWins << ",";
  std::cout << "\"wrapperReason\":";
  emitJsonString(wrapper.reason);
  std::cout << ",";

  std::cout << "\"evaluations\":[";
  for (std::size_t i = 0; i < analysis.evaluations.size(); ++i)
  {
    const MoveEvaluation& evaluation = analysis.evaluations[i];
    if (i != 0)
      std::cout << ",";
    std::cout << "{"
              << "\"card\":\"" << cardString(evaluation.card) << "\","
              << "\"legal\":" << (evaluation.legal ? "true" : "false") << ","
              << "\"optimal\":" << (evaluation.optimal ? "true" : "false") << ","
              << "\"wrapperLegal\":"
              << ((wrapper.active && containsCard(wrapper.bestCards, evaluation.card)) ? "true" : "false") << ","
              << "\"wrapperSplitWins\":"
              << (wrapper.splitWinsByCard.count(cardString(evaluation.card))
                    ? wrapper.splitWinsByCard.at(cardString(evaluation.card))
                    : 0)
              << ","
              << "\"nsTotal\":" << evaluation.nsTotalTricksIfPlayed << ","
              << "\"ewTotal\":" << evaluation.ewTotalTricksIfPlayed << ","
              << "\"currentSideTotal\":" << evaluation.currentSideTotalTricksIfPlayed << ","
              << "\"reason\":";
    emitJsonString(reasonForEvaluation(analysis, evaluation));
    std::cout
              << "}";
  }
  std::cout << "],\"summaryReason\":";
  {
    std::ostringstream summary;
    summary << "These green cards are optimal because they all preserve the best achievable "
            << sideName(analysis.side) << " total from this position: "
            << analysis.bestCurrentSideTotal << ".";
    emitJsonString(summary.str());
  }
  std::cout << "},";

  std::cout << "\"history\":[";
  for (std::size_t i = 0; i < historyInfo.size(); ++i)
  {
    const HistoryTurnInfo& move = historyInfo[i];
    if (i != 0)
      std::cout << ",";
    std::cout << "{"
              << "\"player\":\"" << move.player << "\","
              << "\"card\":\"" << move.card << "\","
              << "\"optimal\":" << (move.optimal ? "true" : "false") << ","
              << "\"wrapperActive\":" << (move.wrapperActive ? "true" : "false") << ","
              << "\"wrapperLegal\":" << (move.wrapperLegal ? "true" : "false") << ","
              << "\"optimalCardsAtTurn\":";
    emitCards(move.optimalCardsAtTurn);
    std::cout << ",\"wrapperCardsAtTurn\":";
    emitCards(move.wrapperCardsAtTurn);
    std::cout << ",\"reason\":";
    emitJsonString(move.reason);
    std::cout << ",\"side\":\"" << move.side << "\","
              << "\"bestNsTotal\":" << move.bestNsTotal << ","
              << "\"bestEwTotal\":" << move.bestEwTotal << ","
              << "\"chosenNsTotal\":" << move.chosenNsTotal << ","
              << "\"chosenEwTotal\":" << move.chosenEwTotal << ","
              << "\"bestCurrentSideTotal\":" << move.bestCurrentSideTotal << ","
              << "\"chosenCurrentSideTotal\":" << move.chosenCurrentSideTotal
              << "}";
  }
  std::cout << "]";
  std::cout << "}\n";

  return 0;
}
