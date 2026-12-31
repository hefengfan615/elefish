/*
nnue.cpp - Pikafish NNUE evaluation bridge for Elefish

Uses incremental accumulator stacks and position moves like Pikafish's
search/evaluate loop instead of rebuilding the network from FEN at every leaf.

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.
*/

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

#include "pikafish_nnue/position.h"
#include "pikafish_nnue/uci.h"
#include "pikafish_nnue/nnue/network.h"
#include "pikafish_nnue/nnue/nnue_accumulator.h"
#include "nnue.h"

using namespace Stockfish;

namespace {

struct AppliedMove {
  uint16_t wmv;
  Move move;
  bool pushedAcc;
};

std::unique_ptr<Eval::NNUE::Network> g_network;
std::unique_ptr<Eval::NNUE::AccumulatorCaches> g_caches;
std::unique_ptr<Eval::NNUE::AccumulatorStack> g_accumulators;
std::unique_ptr<Position> g_position;

bool g_rootValid = false;
int g_rootSkip = 0;  // number of pre-root game moves stored in rbsList[1..]
std::vector<AppliedMove> g_applied;

#ifdef NNUE_VERIFY_SYNC
std::unique_ptr<Eval::NNUE::AccumulatorCaches> g_verifyCaches;
std::unique_ptr<Eval::NNUE::AccumulatorStack> g_verifyStack;
std::unique_ptr<Position> g_verifyPosition;
#endif

// Apply the same material and rule60 scaling as Pikafish's Eval::evaluate().
Value ScaleEvaluation(Value nnue, const Position &pos) {
  int v = nnue;
  int material = PawnValue * pos.count<PAWN>() + AdvisorValue * pos.count<ADVISOR>() +
      BishopValue * pos.count<BISHOP>() + pos.major_material();
  v += i64(material) * v / 80030;
  v -= v * pos.rule60_count() / 244;
  v = std::clamp(v, VALUE_MATED_IN_MAX_PLY + 1, VALUE_MATE_IN_MAX_PLY - 1);
  return v;
}

// Convert a Pikafish internal value to centipawns (same model as UCIEngine::to_cp).
int ToCp(Value v, const Position &pos) {
  int material = 10 * pos.count<ROOK>() + 5 * pos.count<KNIGHT>() + 5 * pos.count<CANNON>() +
      3 * pos.count<BISHOP>() + 2 * pos.count<ADVISOR>() + pos.count<PAWN>();
  double m = std::clamp(material, 17, 110) / 65.0;
  constexpr double as[] = {220.59891365, -810.35730430, 928.68185198, 79.83955423};
  double a = ((as[0] * m + as[1]) * m + as[2]) * m + as[3];
  return int(std::round(100.0 * int(v) / a));
}

inline Square EleEyeToSquare(int sq) {
  int x = sq & 15;
  int y = sq >> 4;
  return make_square(File(x - 3), Rank(12 - y));
}

bool MakeEleEyeMove(Position &pos, Eval::NNUE::AccumulatorStack &stack, std::vector<AppliedMove> &applied,
                    uint16_t wmv, bool &ok) {
  int src = wmv & 0xff;
  int dst = (wmv >> 8) & 0xff;
  Square fromSq, toSq;
  Move m;
  Piece pc, cap;

  if (wmv == 0) {
    if (pos.checkers()) {
      ok = false;
      return false;
    }
    pos.do_null_move();
    applied.push_back({wmv, Move::none(), false});
    return true;
  }
  if (src == dst) {
    // Non-standard promotion option (off by default): fall back to FEN reload.
    ok = false;
    return false;
  }
  fromSq = EleEyeToSquare(src);
  toSq = EleEyeToSquare(dst);
  if (!is_ok(fromSq) || !is_ok(toSq)) {
    ok = false;
    return false;
  }
  pc = pos.piece_on(fromSq);
  cap = pos.piece_on(toSq);
  if (pc == NO_PIECE || color_of(pc) != pos.side_to_move()) {
    ok = false;
    return false;
  }
  if (cap != NO_PIECE && (color_of(cap) == pos.side_to_move() || type_of(cap) == KING)) {
    ok = false;
    return false;
  }
  m = Move::make(fromSq, toSq);
  pos.ensure_check_info();
  Dirties &dirties = stack.push(pos);
  pos.do_move(m, pos.gives_check(m), dirties);
  applied.push_back({wmv, m, true});
  ok = true;
  return true;
}

void UndoAppliedMove(Position &pos, Eval::NNUE::AccumulatorStack &stack, AppliedMove &am) {
  if (am.pushedAcc) {
    pos.undo_move(am.move);
    stack.pop();
  } else {
    pos.undo_null_move();
  }
}

int EvalFullFen(const char *szFullFen) {
  if (g_position->set(szFullFen)) {
    return 0;
  }
  g_accumulators->reset();
  g_applied.clear();
  Value v = g_network->evaluate(*g_position, *g_accumulators, *g_caches);
  return std::clamp(ToCp(ScaleEvaluation(v, *g_position), *g_position), -9799, 9799);
}

} // namespace

void NNUEInit(const char *szNetFile) {
  if (g_network) {
    return;
  }
  std::filesystem::path netPath(szNetFile);
  auto network = std::make_unique<Eval::NNUE::Network>();
  Eval::NNUE::EvalFile evalFile;
  network->load(std::filesystem::path{}, netPath, evalFile);
  network->verify([](std::string_view s) {
    printf("info string %.*s\n", (int) s.size(), s.data());
    fflush(stdout);
  }, evalFile, netPath);
  g_caches = std::make_unique<Eval::NNUE::AccumulatorCaches>(*network);
  g_accumulators = std::make_unique<Eval::NNUE::AccumulatorStack>();
  g_position = std::make_unique<Position>();
  g_applied.reserve(512);
  g_network = std::move(network);
#ifdef NNUE_VERIFY_SYNC
  g_verifyCaches = std::make_unique<Eval::NNUE::AccumulatorCaches>(*g_network);
  g_verifyStack = std::make_unique<Eval::NNUE::AccumulatorStack>();
  g_verifyPosition = std::make_unique<Position>();
#endif
}

void NNUEBeginSearch(int nRootMoveNum, ElefishFenBuilder fnFen, void *ctx) {
  char szFullFen[320];
  fnFen(ctx, szFullFen, sizeof(szFullFen));
  g_rootValid = (g_position->set(szFullFen) == std::nullopt);
  g_accumulators->reset();
  g_applied.clear();
  g_rootSkip = std::max(0, nRootMoveNum - 1);
}

int NNUEEvaluateMoves(const uint16_t *lpwMoves, int nMoveCount, ElefishFenBuilder fnFen, void *ctx) {
  int nPath;
  if (!g_network) {
    return 0;
  }
  nPath = nMoveCount - g_rootSkip;
  if (!g_rootValid || nPath < 0 || nPath > 240) {
    char szFullFen[320];
    fnFen(ctx, szFullFen, sizeof(szFullFen));
    return EvalFullFen(szFullFen);
  }

  size_t common = 0;
  size_t maxCommon = std::min(g_applied.size(), static_cast<size_t>(nPath));
  while (common < maxCommon && g_applied[common].wmv == lpwMoves[g_rootSkip + common]) {
    common ++;
  }

  bool ok = true;
  while (g_applied.size() > common) {
    UndoAppliedMove(*g_position, *g_accumulators, g_applied.back());
    g_applied.pop_back();
  }
  for (int i = static_cast<int>(common); i < nPath && ok; i ++) {
    if (!MakeEleEyeMove(*g_position, *g_accumulators, g_applied, lpwMoves[g_rootSkip + i], ok)) {
      break;
    }
  }

  if (!ok) {
    // Rewind any partially applied moves and fall back for the rest of this search.
    while (!g_applied.empty()) {
      UndoAppliedMove(*g_position, *g_accumulators, g_applied.back());
      g_applied.pop_back();
    }
    char szFullFen[320];
    fnFen(ctx, szFullFen, sizeof(szFullFen));
    g_rootValid = false;
    return EvalFullFen(szFullFen);
  }

  Value nnueInc = g_network->evaluate(*g_position, *g_accumulators, *g_caches);

#ifdef NNUE_VERIFY_SYNC
  {
    char szFullFen[320];
    fnFen(ctx, szFullFen, sizeof(szFullFen));
    g_verifyPosition->set(szFullFen);
    g_verifyStack->reset();
    Value nnueFull = g_network->evaluate(*g_verifyPosition, *g_verifyStack, *g_verifyCaches);
    if (nnueInc != nnueFull) {
      fprintf(stderr, "NNUE SYNC MISMATCH path=%d inc=%d full=%d fen=%s\n",
              nPath, int(nnueInc), int(nnueFull), szFullFen);
      abort();
    }
  }
#endif

  Value v = ScaleEvaluation(nnueInc, *g_position);
  return std::clamp(ToCp(v, *g_position), -9799, 9799);
}

// Minimal symbols referenced by the vendored Pikafish sources but normally
// provided by uci.cpp (which is not part of this engine).
namespace Stockfish {

std::string UCIEngine::square(Square s) {
  return std::string{char('a' + file_of(s)), char('0' + rank_of(s))};
}

int UCIEngine::to_cp(Value v, const Position &pos) {
  return ToCp(v, pos);
}

} // namespace Stockfish
