/*
nnue.h/nnue.cpp - Pikafish NNUE evaluation bridge for Elefish

Uses the Pikafish NNUE architecture and official network to replace the
handcrafted ElephantEye evaluation.

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.
*/

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string_view>

#include "pikafish_nnue/position.h"
#include "pikafish_nnue/uci.h"
#include "pikafish_nnue/nnue/network.h"
#include "pikafish_nnue/nnue/nnue_accumulator.h"
#include "nnue.h"

using namespace Stockfish;

namespace {

std::unique_ptr<Eval::NNUE::Network> g_network;
std::unique_ptr<Eval::NNUE::AccumulatorCaches> g_caches;
std::unique_ptr<Eval::NNUE::AccumulatorStack> g_accumulators;
std::unique_ptr<Position> g_position;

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
  g_network = std::move(network);
}

int NNUEEvaluate(const char *szFullFen) {
  if (!g_network) {
    return 0;
  }
  auto err = g_position->set(szFullFen);
  if (err) {
    return 0;
  }
  g_accumulators->reset();
  Value v = g_network->evaluate(*g_position, *g_accumulators, *g_caches);
  v = ScaleEvaluation(v, *g_position);
  int cp = ToCp(v, *g_position);
  return std::clamp(cp, -9799, 9799);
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
