/*
evaluate.cpp - Source Code for Elefish

NNUE position evaluation using the Pikafish neural network.
The original ElephantEye handcrafted evaluation has been removed.
*/

#include <stdio.h>
#include "position.h"
#include "nnue.h"

int PositionStruct::Evaluate(int vlAlpha, int vlBeta) const {
  char szFen[256];
  char szFullFen[320];
  int nRule60;
  (void) vlAlpha;
  (void) vlBeta;
  ToFen(szFen);
  nRule60 = MIN(120, MAX(0, -LastMove().CptDrw));
  snprintf(szFullFen, sizeof(szFullFen), "%s - - %d 1", szFen, nRule60);
  return NNUEEvaluate(szFullFen);
}
