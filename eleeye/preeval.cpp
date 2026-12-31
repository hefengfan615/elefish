/*
preeval.cpp - Source Code for Elefish

Minimal pre-evaluation: plain material values only. All handcrafted
positional tables and threat knowledge from ElephantEye were removed;
positional scoring is now handled entirely by the Pikafish NNUE.
*/

#include "../base/base.h"
#include "pregen.h"
#include "position.h"

static const uint8_t cucvlPieceValues[7] = {
  0,   // KING
  20,  // ADVISOR
  20,  // BISHOP
  40,  // KNIGHT
  100, // ROOK
  45,  // CANNON
  10   // PAWN
};

void PositionStruct::PreEvaluate(void) {
  int i, pt, sq;
  for (pt = 0; pt < 7; pt ++) {
    for (sq = 0; sq < 256; sq ++) {
      PreEval.ucvlWhitePieces[pt][sq] = cucvlPieceValues[pt];
      PreEval.ucvlBlackPieces[pt][sq] = cucvlPieceValues[pt];
    }
  }
  this->vlWhite = this->vlBlack = 0;
  for (i = 16; i < 32; i ++) {
    sq = this->ucsqPieces[i];
    if (sq != 0) {
      this->vlWhite += PreEval.ucvlWhitePieces[PIECE_TYPE(i)][sq];
    }
  }
  for (i = 32; i < 48; i ++) {
    sq = this->ucsqPieces[i];
    if (sq != 0) {
      this->vlBlack += PreEval.ucvlBlackPieces[PIECE_TYPE(i)][sq];
    }
  }
}
