/*
nnue.h/nnue.cpp - Pikafish NNUE evaluation bridge for Elefish

This program integrates the Pikafish NNUE network into the minimal ElephantEye
engine. Pikafish is licensed under GPLv3 (see pikafish_nnue/Copying.txt).
*/

#ifndef ELEFISH_NNUE_H
#define ELEFISH_NNUE_H

// Load and verify the Pikafish neural network, printing the "info string"
// handshake line. Exits on failure.
void NNUEInit(const char *szNetFile);

// Evaluate a full FEN position and return a score in centipawns from the
// side-to-move point of view.
int NNUEEvaluate(const char *szFullFen);

#endif
