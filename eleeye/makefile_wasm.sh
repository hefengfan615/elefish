#!/bin/sh
# Build Elefish as WebAssembly (Node.js target) with the Pikafish NNUE
# network loaded separately from wasm/pikafish.nnue.
set -e
cd "$(dirname "$0")"

OUT_DIR="${1:-../wasm}"
mkdir -p "$OUT_DIR"

CXXFLAGS="-O2 -std=c++17 -DNDEBUG -fno-exceptions -pthread -msimd128 \
-msse -msse2 -mssse3 -msse4.1 \
-DUSE_POPCNT -DUSE_SLOPPY_ATOMICS -DUSE_SSE41 -DUSE_SSSE3 -DUSE_SSE2 \
-DIS_64BIT -DARCH=wasm32"

LDFLAGS="-pthread \
-sENVIRONMENT=node \
-sNODERAWFS=1 \
-sFORCE_FILESYSTEM=1 \
-sALLOW_MEMORY_GROWTH=1 \
-sINITIAL_MEMORY=256MB \
-sMAXIMUM_MEMORY=2147483648 \
-sSTACK_SIZE=5MB \
-sEXIT_RUNTIME=1"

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
pikafish_nnue/external/decompress/zstd_decompress.cpp"

em++ $CXXFLAGS -o "$OUT_DIR/elefish.js" \
  ../base/pipe.cpp ucci.cpp pregen.cpp position.cpp genmoves.cpp hash.cpp \
  movesort.cpp preeval.cpp evaluate.cpp search.cpp eleeye.cpp nnue.cpp \
  $PIKAFISH_SRC $LDFLAGS
