/*
nnue.cpp - Pikafish NNUE evaluation bridge for Elefish

Incremental evaluation: keep one NNUE position and accumulator stack for the
current search, align it to the requested leaf path by popping the divergent
tail and pushing the new tail, so evaluation only updates the changed moves.

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.
*/

#include <algorithm>
#include <cstdint>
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
#include "position.h"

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

int g_winValue = 0;
int g_drawPlies = 0;
bool g_rootValid = false;
int g_rootSkip = 0;  // number of pre-root game moves stored in rbsList[1..]
AppliedMove g_applied[MAX_PLY];
int g_appliedNum = 0;

#ifdef NNUE_VERIFY_SYNC
std::unique_ptr<Eval::NNUE::AccumulatorCaches> g_verifyCaches;
std::unique_ptr<Eval::NNUE::AccumulatorStack> g_verifyStack;
std::unique_ptr<Position> g_verifyPosition;
#endif

// The network outputs side-to-move values in its own internal units. Calibrated
// on opening, middlegame and endgame positions against reference centipawn
// scores, 7 internal units correspond to 2 centipawns (deviation <= 3 cp).
const int NNUE_CP_NUM = 2;
const int NNUE_CP_DEN = 7;

// Convert to Elefish's scale: centipawns from the side-to-move perspective,
// linearly damped toward zero as the no-progress clock nears the draw limit,
// and bounded strictly inside the non-mate range (-WIN_VALUE, WIN_VALUE).
int EvalToCentipawn(Value nnue, const Position &pos) {
  int64_t v = static_cast<int64_t>(nnue) * NNUE_CP_NUM / NNUE_CP_DEN;
  if (g_drawPlies > 0) {
    int nClock = std::clamp(pos.rule60_count(), 0, g_drawPlies);
    v = v * (g_drawPlies - nClock) / g_drawPlies;
  }
  return static_cast<int>(std::clamp<int64_t>(v, 1 - g_winValue, g_winValue - 1));
}

inline Square EleEyeToSquare(int sq) {
  int x = sq & 15;
  int y = sq >> 4;
  return make_square(File(x - 3), Rank(12 - y));
}

bool MakeEleEyeMove(Position &pos, Eval::NNUE::AccumulatorStack &stack,
                    uint16_t wmv, bool givesCheck, bool &ok) {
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
    g_applied[g_appliedNum ++] = {wmv, Move::none(), false};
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
  // NNUE features depend only on piece placement, not check squares; EleEye's
  // move list already records whether this move gave check (ChkChs > 0), which
  // do_move only needs for rule60/check10 counters and checkersBB.
  Dirties &dirties = stack.push(pos);
  pos.do_move(m, givesCheck, dirties);
  g_applied[g_appliedNum ++] = {wmv, m, true};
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
  g_appliedNum = 0;
  Value v = g_network->evaluate(*g_position, *g_accumulators, *g_caches);
  return EvalToCentipawn(v, *g_position);
}

} // namespace

void NNUEInit(const char *szNetFile, int nWinValue, int nDrawPlies) {
  g_winValue = nWinValue;
  g_drawPlies = nDrawPlies;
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
  g_appliedNum = 0;
  g_rootSkip = std::max(0, nRootMoveNum - 1);
}

int NNUEEvaluateMoves(int nMoveCount, ElefishFenBuilder fnFen, void *ctx) {
  int nPath;
  if (!g_network) {
    return 0;
  }
  nPath = nMoveCount - g_rootSkip;
  if (!g_rootValid || nPath < 0 || nPath >= MAX_PLY) {
    char szFullFen[320];
    fnFen(ctx, szFullFen, sizeof(szFullFen));
    return EvalFullFen(szFullFen);
  }

  const PositionStruct *pPos = static_cast<const PositionStruct *>(ctx);
  const RollbackStruct *rbs = pPos->rbsList + g_rootSkip + 1;

  int common = 0;
  int maxCommon = std::min(g_appliedNum, nPath);
  while (common < maxCommon && g_applied[common].wmv == rbs[common].mvs.wmv) {
    common ++;
  }

  bool ok = true;
  while (g_appliedNum > common) {
    g_appliedNum --;
    UndoAppliedMove(*g_position, *g_accumulators, g_applied[g_appliedNum]);
  }
  for (int i = common; i < nPath && ok; i ++) {
    uint16_t wmv = rbs[i].mvs.wmv;
    if (!MakeEleEyeMove(*g_position, *g_accumulators, wmv, rbs[i].mvs.ChkChs > 0, ok)) {
      break;
    }
  }

  if (!ok) {
    // Rewind any partially applied moves and fall back for the rest of this search.
    while (g_appliedNum > 0) {
      g_appliedNum --;
      UndoAppliedMove(*g_position, *g_accumulators, g_applied[g_appliedNum]);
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

  return EvalToCentipawn(nnueInc, *g_position);
}

// Minimal symbols referenced by the vendored Pikafish sources but normally
// provided by uci.cpp (which is not part of this engine).
namespace Stockfish {

std::string UCIEngine::square(Square s) {
  return std::string{char('a' + file_of(s)), char('0' + rank_of(s))};
}

int UCIEngine::to_cp(Value v, const Position &pos) {
  return EvalToCentipawn(v, pos);
}

} // namespace Stockfish
