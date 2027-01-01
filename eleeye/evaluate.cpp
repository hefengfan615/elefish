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
  int nCount = nMoveNum - 1;
  (void) vlAlpha;
  (void) vlBeta;
  return NNUEEvaluateMoves(nCount, BuildNnueFen, const_cast<PositionStruct *>(this));
}
