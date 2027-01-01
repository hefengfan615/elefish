/*
nnue.h - Interface for the NNUE evaluation bridge in Elefish
*/

#ifndef ELEFISH_NNUE_H
#define ELEFISH_NNUE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ElefishFenBuilder)(void *ctx, char *buf, int bufSize);

void NNUEInit(const char *szNetFile, int nWinValue, int nDrawPlies);
void NNUEBeginSearch(int nRootMoveNum, ElefishFenBuilder fnFen, void *ctx);
int NNUEEvaluateMoves(const uint16_t *lpwMoves, const int8_t *lpcChk, int nMoveCount, ElefishFenBuilder fnFen, void *ctx);
void BuildNnueFen(void *ctx, char *buf, int bufSize);

#ifdef __cplusplus
}
#endif

#endif
