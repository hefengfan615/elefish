/*
nnue.h - Pikafish NNUE evaluation bridge for Elefish
*/

#ifndef ELEFISH_NNUE_H
#define ELEFISH_NNUE_H

#include <stdint.h>

typedef void (*ElefishFenBuilder)(void *ctx, char *buf, int bufSize);

void NNUEInit(const char *szNetFile);

// Bind the NNUE incremental position to the root position of a new search.
void NNUEBeginSearch(int nRootMoveNum, ElefishFenBuilder fnFen, void *ctx);

// Incremental NNUE evaluation. lpwMoves contains the ElephantEye wmv history
// starting at rbsList[1] (index 0 is the sentinel entry) up to the current ply.
int NNUEEvaluateMoves(const uint16_t *lpwMoves, int nMoveCount, ElefishFenBuilder fnFen, void *ctx);

#endif
