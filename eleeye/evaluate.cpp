/*
evaluate.cpp - Source Code for Elefish

NNUE position evaluation using the Pikafish neural network.
The original ElephantEye handcrafted evaluation has been removed.
*/

#include <stdio.h>
#include "pregen.h"
#include "position.h"
#include "nnue.h"

void BuildNnueFen(void *ctx, char *buf, int bufSize) {
  const PositionStruct *pos = static_cast<const PositionStruct *>(ctx);
  char szFen[256];
  int nClock = MIN(DRAW_MOVES, MAX(0, -pos->LastMove().CptDrw));
  pos->ToFen(szFen);
  snprintf(buf, bufSize, "%s - - %d 1", szFen, nClock);
}

int PositionStruct::Evaluate(int vlAlpha, int vlBeta) const {
  uint16_t wmvMoves[MAX_MOVE_NUM];
  int8_t lcChk[MAX_MOVE_NUM];
  int i, nCount = nMoveNum - 1;
  (void) vlAlpha;
  (void) vlBeta;
  if (nCount > 0) {
    for (i = 0; i < nCount; i ++) {
      wmvMoves[i] = rbsList[i + 1].mvs.wmv;
      lcChk[i] = rbsList[i + 1].mvs.ChkChs;
    }
  }
  return NNUEEvaluateMoves(wmvMoves, lcChk, nCount, BuildNnueFen, const_cast<PositionStruct *>(this));
}
