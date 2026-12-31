#!/bin/sh
# Build Elefish: minimal ElephantEye engine with Pikafish NNUE evaluation.
set -e
cd "$(dirname "$0")"

CXXFLAGS="-DNDEBUG -O2 -std=c++17 -Wall -DIS_64BIT -DUSE_POPCNT -DUSE_SSE41 -DUSE_SSSE3 -DUSE_SSE2 -msse -msse2 -mssse3 -msse4.1 -mpopcnt -m64 -DARCH=x86-64-sse41-popcnt"

PIKAFISH_SRC="pikafish_nnue/bitboard.cpp
pikafish_nnue/attacks.cpp
pikafish_nnue/position.cpp
pikafish_nnue/movegen.cpp
pikafish_nnue/misc.cpp
pikafish_nnue/nnue/network.cpp
pikafish_nnue/nnue/nnue_accumulator.cpp
pikafish_nnue/nnue/nnue_misc.cpp
pikafish_nnue/nnue/features/k6h4.cpp
pikafish_nnue/nnue/features/full_threats.cpp
pikafish_nnue/external/common/debug.cpp
pikafish_nnue/external/common/entropy_common.cpp
pikafish_nnue/external/common/error_private.cpp
pikafish_nnue/external/common/fse_decompress.cpp
pikafish_nnue/external/common/xxhash.cpp
pikafish_nnue/external/common/zstd_common.cpp
pikafish_nnue/external/common/pool.cpp
pikafish_nnue/external/common/threading.cpp
pikafish_nnue/external/decompress/zstd_decompress_block.cpp
pikafish_nnue/external/decompress/zstd_ddict.cpp
pikafish_nnue/external/decompress/huf_decompress.cpp
pikafish_nnue/external/decompress/zstd_decompress.cpp
pikafish_nnue/external/decompress/huf_decompress_amd64.S"

g++ $CXXFLAGS -o elefish \
  ../base/pipe.cpp ucci.cpp pregen.cpp position.cpp genmoves.cpp hash.cpp \
  movesort.cpp preeval.cpp evaluate.cpp search.cpp eleeye.cpp nnue.cpp \
  $PIKAFISH_SRC
