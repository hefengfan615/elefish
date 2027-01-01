/*
search.cpp - Source Code for Elefish

Alpha-beta engine derived from ElephantEye, extended with principal variation
search, late move reductions, reverse futility pruning, generation-aged
transposition table reuse and one info line per completed depth.

Based on ElephantEye by Morning Yellow (LGPL-2.1+).
*/

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../base/base2.h"
#include "pregen.h"
#include "position.h"
#include "hash.h"
#include "ucci.h"
#include "movesort.h"
#include "search.h"
#include "nnue.h"

const int IID_DEPTH = 2;
const int UNCHANGED_DEPTH = 4;

const int RESIGN_VALUE = 300;
const int DRAW_OFFER_VALUE = 40;

SearchStruct Search;

static struct {
  int64_t llTime;
  bool bStop, bPonderStop;
  int nAllNodes, nMainNodes;
  int nSelDepth;
  uint16_t wmvPvLine[LIMIT_DEPTH + 2];
  uint16_t wmvKiller[LIMIT_DEPTH][2];
  MoveSortStruct MoveSort;
} Search2;

struct RootItem {
  int mv;
  int score;
  int curScore;
};

static RootItem s_rootItems[MAX_GEN_MOVES];
static RootItem s_rootPass[MAX_GEN_MOVES];
static int s_lmrTable[LIMIT_DEPTH][LIMIT_DEPTH];

// Late move reduction parameters, selected by fixed-time average depth and
// fixed-depth node-count benchmarks on balanced opening/middlegame positions.
const int LMR_MIN_DEPTH = 2;       // remaining child depth required for reduction
const int CENTIPAWN_PER_PAWN = 100; // score unit: one pawn is 100 centipawns
// Initial half-width of the root aspiration window (half a pawn).
const int ASP_INIT_DELTA = CENTIPAWN_PER_PAWN / 2;
// Reverse futility pruning up to 4 plies (validated by depth/time benchmarks).
const int RFP_MAX_DEPTH = UNCHANGED_DEPTH;
const int RFP_MARGIN_PER_PLY = CENTIPAWN_PER_PAWN;
// Delta pruning margin on top of the captured piece value in quiescence search.
const int Q_DELTA_MARGIN = CENTIPAWN_PER_PAWN;

// Logarithmic reduction table: reduction grows with ln(depth) * ln(move index),
// since the cost of verifying late quiet moves grows roughly exponentially.
static void InitLmrTable(void) {
  static bool bInit = false;
  int d, m;
  if (bInit) {
    return;
  }
  for (d = 0; d < LIMIT_DEPTH; d ++) {
    for (m = 0; m < LIMIT_DEPTH; m ++) {
      if (d < 2 || m < 2) {
        s_lmrTable[d][m] = 0;
      } else {
        s_lmrTable[d][m] = (int) ((3.0 / 4.0) * log((double) d) * log((double) m));
      }
    }
  }
  bInit = true;
}

// Compute reduced search depth for a late quiet move. A reduced move that
// beats the current bound is always re-searched at full depth by the caller.
static bool LmrDepth(int nNewDepth, int nMoveNum, int &nSearchDepth) {
  int r;
  nSearchDepth = nNewDepth;
  if (nNewDepth < LMR_MIN_DEPTH) {
    return false;
  }
  r = s_lmrTable[MIN(nNewDepth, LIMIT_DEPTH - 1)][MIN(nMoveNum, LIMIT_DEPTH - 1)];
  if (r <= 0 || nNewDepth - r < 1) {
    return false;
  }
  nSearchDepth = nNewDepth - r;
  return true;
}

void BuildPos(PositionStruct &pos, const UcciCommStruct &UcciComm) {
  int i, mv;
  pos.FromFen(UcciComm.szFenStr);
  for (i = 0; i < UcciComm.nMoveNum; i ++) {
    mv = COORD_MOVE(UcciComm.lpdwMovesCoord[i]);
    if (mv == 0) {
      break;
    }
    if (pos.LegalMove(mv) && pos.MakeMove(mv) && pos.LastMove().CptDrw > 0) {
      pos.SetIrrev();
    }
  }
}

static bool Interrupt(void) {
  if (Search.bIdle) {
    Idle();
  }
  if (Search.nGoMode == GO_MODE_NODES) {
    if (!Search.bPonder && Search2.nAllNodes > Search.nNodes * 4) {
      Search2.bStop = true;
      return true;
    }
  } else if (Search.nGoMode == GO_MODE_TIMER || Search.nGoMode == GO_MODE_MOVETIME) {
    if (!Search.bPonder && (int) (GetTime() - Search2.llTime) > Search.nMaxTimer) {
      Search2.bStop = true;
      return true;
    }
  }
  if (Search.bBatch) {
    return false;
  }

  UcciCommStruct UcciComm;
  switch (BusyLine(UcciComm, Search.bDebug)) {
  case UCCI_COMM_ISREADY:
    printf("readyok\n");
    fflush(stdout);
    return false;
  case UCCI_COMM_PONDERHIT:
    if (Search2.bPonderStop) {
      Search2.bStop = true;
      return true;
    } else {
      Search.bPonder = false;
      return false;
    }
  case UCCI_COMM_PONDERHIT_DRAW:
    Search.bDraw = true;
    if (Search2.bPonderStop) {
      Search2.bStop = true;
      return true;
    } else {
      Search.bPonder = false;
      return false;
    }
  case UCCI_COMM_STOP:
    Search2.bStop = true;
    return true;
  case UCCI_COMM_QUIT:
    Search.bQuit = Search2.bStop = true;
    return true;
  default:
    return false;
  }
}

// Reconstruct a long, legal, non-repeating PV from the best root move and
// transposition table best moves, bounded by the engine's ply limit.
static int BuildHashPvLine(int mvFirst, uint16_t *outPv, int nMaxLen) {
  PositionStruct posPv;
  char szFen[256];
  int n = 0, mv;

  if (mvFirst == 0) {
    outPv[0] = 0;
    return 0;
  }
  Search.pos.ToFen(szFen);
  posPv.FromFen(szFen);
  posPv.PreEvaluate();
  posPv.nDistance = 0;
  while (n < nMaxLen) {
    mv = (n == 0 ? mvFirst : ProbeHashMove(posPv));
    if (mv == 0 || !posPv.LegalMove(mv)) {
      break;
    }
    if (!posPv.MakeMove(mv)) {
      break;
    }
    if (posPv.RepStatus() != 0) {
      posPv.UndoMakeMove();
      break;
    }
    outPv[n ++] = (uint16_t) mv;
  }
  outPv[n] = 0;
  return n;
}

// One info line per completed iterative-deepening depth.
static void PrintDepthInfo(int nDepth, int vl) {
  uint16_t wmvPv[LIMIT_DEPTH + 1];
  uint32_t dwMoveStr;
  int i, nTimeMs, nNps;

  BuildHashPvLine(Search2.wmvPvLine[0], wmvPv, LIMIT_DEPTH);
  if (wmvPv[0] != 0) {
    memcpy(Search2.wmvPvLine, wmvPv, sizeof(wmvPv));
  }
  nTimeMs = (int) (GetTime() - Search2.llTime);
  nNps = nTimeMs > 0 ? (int) (Search2.nAllNodes * 1000LL / nTimeMs) : Search2.nAllNodes * 1000;

  printf("info depth %d seldepth %d multipv 1 ", nDepth, MAX(nDepth, Search2.nSelDepth));
  if (Search.bUci) {
    printf("score cp %d", vl);
  } else {
    printf("score %d", vl);
  }
  printf(" nodes %d nps %d hashfull %d time %d pv", Search2.nAllNodes, nNps, HashFull(), nTimeMs);
  for (i = 0; wmvPv[i] != 0; i ++) {
    dwMoveStr = MOVE_COORD(wmvPv[i]);
    printf(" %.4s", (const char *) &dwMoveStr);
  }
  printf("\n");
  fflush(stdout);
}

static int HarmlessPruning(const PositionStruct &pos, int vlBeta) {
  int vl, vlRep;

  vl = pos.nDistance - MATE_VALUE;
  if (vl >= vlBeta) {
    return vl;
  }

  if (pos.IsDraw()) {
    return 0;
  }

  vlRep = pos.RepStatus();
  if (vlRep > 0) {
    return pos.RepValue(vlRep);
  }

  return -MATE_VALUE;
}

inline int Evaluate(const PositionStruct &pos, int vlAlpha, int vlBeta) {
  int vl = pos.Evaluate(vlAlpha, vlBeta);
  return vl == pos.DrawValue() ? vl - 1 : vl;
}

static int SearchQuiesc(PositionStruct &pos, int vlAlpha, int vlBeta) {
  int vlBest = -MATE_VALUE, vl, mv;
  bool bInCheck;
  MoveSortStruct MoveSort;

  Search2.nAllNodes ++;
  if (pos.nDistance > Search2.nSelDepth) {
    Search2.nSelDepth = pos.nDistance;
  }
  if ((Search2.nAllNodes & Search.nCountMask) == 0 && Interrupt()) {
    return vlBest;
  }

  vl = HarmlessPruning(pos, vlBeta);
  if (vl > -MATE_VALUE) {
    return vl;
  }

#ifdef HASH_QUIESC
  if (Search.bUseHash) {
    vl = ProbeHashQ(pos, vlAlpha, vlBeta);
    if (vl > -MATE_VALUE) {
      return vl;
    }
  }
#endif

  if (pos.nDistance == LIMIT_DEPTH) {
    return Evaluate(pos, vlAlpha, vlBeta);
  }

  bInCheck = (pos.LastMove().ChkChs > 0);

  if (bInCheck) {
    MoveSort.InitAll(pos);
  } else {
    vl = Evaluate(pos, vlAlpha, vlBeta);
    if (vl >= vlBeta) {
#ifdef HASH_QUIESC
      if (vl > -WIN_VALUE && vl < WIN_VALUE) {
        RecordHashQ(pos, vl, MATE_VALUE);
      }
#endif
      return vl;
    }
    vlBest = vl;
    vlAlpha = MAX(vl, vlAlpha);
    MoveSort.InitQuiesc(pos);
  }

  while ((mv = MoveSort.NextQuiesc(bInCheck)) != 0) {
    if (pos.MakeMove(mv)) {
      // Delta pruning: skip non-checking captures that cannot reach alpha even
      // after adding the victim's material value plus a one-pawn margin.
      if (!bInCheck && pos.LastMove().ChkChs <= 0 && pos.LastMove().CptDrw > 0) {
        int pt = PIECE_TYPE(pos.LastMove().CptDrw);
        // PreEval material values are in decipawns (pawn = 10), convert to cp.
        int vlVictimCp = CENTIPAWN_PER_PAWN * PreEval.ucvlWhitePieces[pt][DST(mv)] /
            PreEval.ucvlWhitePieces[PAWN_TYPE][0];
        if (vlBest + vlVictimCp + Q_DELTA_MARGIN < vlAlpha) {
          pos.UndoMakeMove();
          if (Search2.bStop) {
            return vlBest;
          }
          continue;
        }
      }
      vl = -SearchQuiesc(pos, -vlBeta, -vlAlpha);
      pos.UndoMakeMove();
      if (Search2.bStop) {
        return vlBest;
      }
      if (vl > vlBest) {
        if (vl >= vlBeta) {
#ifdef HASH_QUIESC
          if (vl > -WIN_VALUE && vl < WIN_VALUE) {
            RecordHashQ(pos, vl, MATE_VALUE);
          }
#endif
          return vl;
        }
        vlBest = vl;
        vlAlpha = MAX(vl, vlAlpha);
      }
    }
  }

  if (vlBest == -MATE_VALUE) {
    return pos.nDistance - MATE_VALUE;
  } else {
#ifdef HASH_QUIESC
    if (vlBest > -WIN_VALUE && vlBest < WIN_VALUE) {
      RecordHashQ(pos, vlBest > vlAlpha ? vlBest : -MATE_VALUE, vlBest);
    }
#endif
    return vlBest;
  }
}

const bool NO_NULL = true;

static int SearchCut(int vlBeta, int nDepth, bool bNoNull = false) {
  int nNewDepth, nSearchDepth, vlBest, vl;
  int mvHash, mvBest, mv, mvEvade, nSearched;
  bool bInCheck, bCap, bCheck;
  MoveSortStruct MoveSort;

  if (nDepth <= 0) {
    return SearchQuiesc(Search.pos, vlBeta - 1, vlBeta);
  }
  Search2.nAllNodes ++;
  if (Search.pos.nDistance > Search2.nSelDepth) {
    Search2.nSelDepth = Search.pos.nDistance;
  }

  vl = HarmlessPruning(Search.pos, vlBeta);
  if (vl > -MATE_VALUE) {
    return vl;
  }

  vl = ProbeHash(Search.pos, vlBeta - 1, vlBeta, nDepth, bNoNull, mvHash);
  if (Search.bUseHash && vl > -MATE_VALUE) {
    return vl;
  }

  if (Search.pos.nDistance == LIMIT_DEPTH) {
    return Evaluate(Search.pos, vlBeta - 1, vlBeta);
  }

  Search2.nMainNodes ++;
  vlBest = -MATE_VALUE;
  if ((Search2.nAllNodes & Search.nCountMask) == 0 && Interrupt()) {
    return vlBest;
  }

  bInCheck = (Search.pos.LastMove().ChkChs > 0);

  int vlStatic = 0;
  bool bHasStatic = false;
  // Reverse futility pruning: at shallow non-PV nodes where static evaluation
  // already exceeds beta by the margin per remaining ply (in centipawns), the
  // position is strong enough that the quiet search is unlikely to refute it.
  if (!bInCheck && !bNoNull && nDepth <= RFP_MAX_DEPTH &&
      vlBeta > -WIN_VALUE && vlBeta < WIN_VALUE && Search.pos.NullOkay()) {
    vlStatic = Evaluate(Search.pos, vlBeta - 1, vlBeta);
    bHasStatic = true;
    if (vlStatic < WIN_VALUE && vlStatic - nDepth * RFP_MARGIN_PER_PLY >= vlBeta) {
      return vlStatic;
    }
  }

  // Null move pruning using the engine's NULL_DEPTH reduction. Only try a null
  // move when the static evaluation supports beta, and do not return unverified
  // mate scores from the null search (re-search them at the real depth instead).
  bool bNullCond = Search.bNullMove && !bNoNull && !bInCheck && Search.pos.NullOkay();
  if (bNullCond) {
    if (!bHasStatic) {
      vlStatic = Evaluate(Search.pos, vlBeta - 1, vlBeta);
      bHasStatic = true;
    }
    if (vlStatic < vlBeta) {
      bNullCond = false;
    }
  }
  if (bNullCond) {
    Search.pos.NullMove();
    vl = -SearchCut(1 - vlBeta, nDepth - NULL_DEPTH - 1, NO_NULL);
    Search.pos.UndoNullMove();
    if (Search2.bStop) {
      return vlBest;
    }
    if (vl > WIN_VALUE) {
      vl = vlBeta;
    }
    if (vl >= vlBeta) {
      if (Search.pos.NullSafe()) {
        RecordHash(Search.pos, HASH_BETA, vl, MAX(nDepth, NULL_DEPTH + 1), 0);
        return vl;
      } else if (SearchCut(vlBeta, nDepth - NULL_DEPTH, NO_NULL) >= vlBeta) {
        if (!Search2.bStop) {
          RecordHash(Search.pos, HASH_BETA, vl, MAX(nDepth, NULL_DEPTH), 0);
        }
        return vl;
      }
      if (Search2.bStop) {
        return vlBest;
      }
    }
  }

  // Shallow futility pruning reuses the static evaluation already computed
  // above (costing no extra NNUE calls) and only skips quiet non-check moves
  // in the final move-sorting phase whose static score is well below alpha.
  bool bFut = (!bInCheck && !bNoNull && nDepth <= NULL_DEPTH && bHasStatic);
  if (bInCheck) {
    mvEvade = MoveSort.InitEvade(Search.pos, mvHash, Search2.wmvKiller[Search.pos.nDistance]);
  } else {
    MoveSort.InitFull(Search.pos, mvHash, Search2.wmvKiller[Search.pos.nDistance]);
    mvEvade = 0;
  }

  mvBest = 0;
  nSearched = 0;
  while ((mv = MoveSort.NextFull(Search.pos)) != 0) {
    bCap = (Search.pos.ucpcSquares[DST(mv)] != 0);
    if (Search.pos.MakeMove(mv)) {
      nSearched ++;
      bCheck = (Search.pos.LastMove().ChkChs > 0);
      if (bFut && !bCap && !bCheck && MoveSort.nPhase == PHASE_REST &&
          vlBest > -WIN_VALUE && vlBest < WIN_VALUE &&
          vlStatic + 2 * CENTIPAWN_PER_PAWN < vlBest) {
        Search.pos.UndoMakeMove();
        if (Search2.bStop) {
          return vlBest;
        }
        continue;
      }
      nNewDepth = (mvEvade != 0 ? nDepth : nDepth - 1);

      // Late move reductions only in MoveSort's final quiet phase (after hash
      // move, good captures and both killers), skipping captures and checks.
      nSearchDepth = nNewDepth;
      if (!bCap && !bCheck && mvEvade == 0 && MoveSort.nPhase == PHASE_REST) {
        LmrDepth(nNewDepth, nSearched, nSearchDepth);
      }

      if (nSearchDepth < nNewDepth) {
        vl = -SearchCut(1 - vlBeta, nSearchDepth);
        if (!Search2.bStop && vl >= vlBeta) {
          vl = -SearchCut(1 - vlBeta, nNewDepth);
        }
      } else {
        vl = -SearchCut(1 - vlBeta, nNewDepth);
      }
      Search.pos.UndoMakeMove();
      if (Search2.bStop) {
        return vlBest;
      }

      if (vl > vlBest) {
        vlBest = vl;
        mvBest = mv;
        if (vl >= vlBeta) {
          RecordHash(Search.pos, HASH_BETA, vlBest, nDepth, mv);
          if (!MoveSort.GoodCap(Search.pos, mv)) {
            SetBestMove(mv, nDepth, Search2.wmvKiller[Search.pos.nDistance]);
          }
          return vlBest;
        }
      }
    }
  }

  if (vlBest == -MATE_VALUE) {
    return Search.pos.nDistance - MATE_VALUE;
  } else {
    RecordHash(Search.pos, HASH_ALPHA, vlBest, nDepth, mvBest);
    return vlBest;
  }
}

static void AppendPvLine(uint16_t *lpwmvDst, uint16_t mv, const uint16_t *lpwmvSrc) {
  *lpwmvDst = mv;
  lpwmvDst ++;
  while (*lpwmvSrc != 0) {
    *lpwmvDst = *lpwmvSrc;
    lpwmvSrc ++;
    lpwmvDst ++;
  }
  *lpwmvDst = 0;
}

static int SearchPV(int vlAlpha, int vlBeta, int nDepth, uint16_t *lpwmvPvLine) {
  int nNewDepth, nSearchDepth, nHashFlag, vlBest, vl;
  int mvBest, mvHash, mv, mvEvade, nSearched;
  bool bCap, bCheck;
  MoveSortStruct MoveSort;
  uint16_t wmvPvLine[LIMIT_DEPTH + 2];

  *lpwmvPvLine = 0;
  if (nDepth <= 0) {
    return SearchQuiesc(Search.pos, vlAlpha, vlBeta);
  }
  Search2.nAllNodes ++;
  if (Search.pos.nDistance > Search2.nSelDepth) {
    Search2.nSelDepth = Search.pos.nDistance;
  }

  vl = HarmlessPruning(Search.pos, vlBeta);
  if (vl > -MATE_VALUE) {
    return vl;
  }

  vl = ProbeHash(Search.pos, vlAlpha, vlBeta, nDepth, NO_NULL, mvHash);
  if (Search.bUseHash && vl > -MATE_VALUE) {
    return vl;
  }

  if (Search.pos.nDistance == LIMIT_DEPTH) {
    return Evaluate(Search.pos, vlAlpha, vlBeta);
  }

  Search2.nMainNodes ++;
  vlBest = -MATE_VALUE;
  if ((Search2.nAllNodes & Search.nCountMask) == 0 && Interrupt()) {
    return vlBest;
  }

  if (nDepth > IID_DEPTH && mvHash == 0) {
    vl = SearchPV(vlAlpha, vlBeta, nDepth / 2, wmvPvLine);
    if (!Search2.bStop && vl <= vlAlpha) {
      vl = SearchPV(-MATE_VALUE, vlBeta, nDepth / 2, wmvPvLine);
    }
    if (Search2.bStop) {
      return vlBest;
    }
    mvHash = wmvPvLine[0];
  }

  mvBest = 0;
  nHashFlag = HASH_ALPHA;
  if (Search.pos.LastMove().ChkChs > 0) {
    mvEvade = MoveSort.InitEvade(Search.pos, mvHash, Search2.wmvKiller[Search.pos.nDistance]);
  } else {
    MoveSort.InitFull(Search.pos, mvHash, Search2.wmvKiller[Search.pos.nDistance]);
    mvEvade = 0;
  }

  nSearched = 0;
  while ((mv = MoveSort.NextFull(Search.pos)) != 0) {
    bCap = (Search.pos.ucpcSquares[DST(mv)] != 0);
    if (Search.pos.MakeMove(mv)) {
      nSearched ++;
      bCheck = (Search.pos.LastMove().ChkChs > 0);
      nNewDepth = (mvEvade != 0 ? nDepth : nDepth - 1);

      if (nSearched == 1) {
        vl = -SearchPV(-vlBeta, -vlAlpha, nNewDepth, wmvPvLine);
      } else {
        nSearchDepth = nNewDepth;
        if (!bCap && !bCheck && mvEvade == 0 && MoveSort.nPhase == PHASE_REST) {
          LmrDepth(nNewDepth, nSearched, nSearchDepth);
        }
        vl = -SearchCut(-vlAlpha, nSearchDepth);
        if (!Search2.bStop && vl > vlAlpha && nSearchDepth < nNewDepth) {
          vl = -SearchCut(-vlAlpha, nNewDepth);
        }
        if (!Search2.bStop && vl > vlAlpha && vl < vlBeta) {
          vl = -SearchPV(-vlBeta, -vlAlpha, nNewDepth, wmvPvLine);
        }
      }
      Search.pos.UndoMakeMove();
      if (Search2.bStop) {
        return vlBest;
      }

      if (vl > vlBest) {
        vlBest = vl;
        if (vl >= vlBeta) {
          mvBest = mv;
          nHashFlag = HASH_BETA;
          break;
        }
        if (vl > vlAlpha) {
          vlAlpha = vl;
          mvBest = mv;
          nHashFlag = HASH_PV;
          AppendPvLine(lpwmvPvLine, mv, wmvPvLine);
        }
      }
    }
  }

  if (vlBest == -MATE_VALUE) {
    return Search.pos.nDistance - MATE_VALUE;
  } else {
    RecordHash(Search.pos, nHashFlag, vlBest, nDepth, mvBest != 0 ? mvBest : mvEvade);
    if (mvBest != 0 && !MoveSort.GoodCap(Search.pos, mvBest)) {
      SetBestMove(mvBest, nDepth, Search2.wmvKiller[Search.pos.nDistance]);
    }
    return vlBest;
  }
}

static int SearchRoot(int nDepth, RootItem *items, int nCount, int vlAlpha, int vlBeta) {
  int nNewDepth, nSearchDepth, vlBest, vl, mv, rIdx;
  bool bCap, bCheck;
  uint16_t wmvPvLine[LIMIT_DEPTH + 2];

  vlBest = vlAlpha;
  for (rIdx = 0; rIdx < nCount; rIdx ++) {
    mv = items[rIdx].mv;
    bCap = (Search.pos.ucpcSquares[DST(mv)] != 0);
    if (!Search.pos.MakeMove(mv)) {
      items[rIdx].curScore = -MATE_VALUE + 1;
      continue;
    }
    bCheck = (Search.pos.LastMove().ChkChs > 0);
    nNewDepth = nDepth - 1;

    if (rIdx == 0) {
      vl = -SearchPV(-vlBeta, -vlAlpha, nNewDepth, wmvPvLine);
    } else {
      nSearchDepth = nNewDepth;
      if (!bCap && !bCheck) {
        LmrDepth(nNewDepth, rIdx + 1, nSearchDepth);
      }
      vl = -SearchCut(-vlAlpha, nSearchDepth);
      if (!Search2.bStop && vl > vlAlpha && nSearchDepth < nNewDepth) {
        vl = -SearchCut(-vlAlpha, nNewDepth);
      }
      if (!Search2.bStop && vl > vlAlpha && vl < vlBeta) {
        vl = -SearchPV(-vlBeta, -vlAlpha, nNewDepth, wmvPvLine);
      }
    }
    Search.pos.UndoMakeMove();
    if (Search2.bStop) {
      return vlBest;
    }

    items[rIdx].curScore = vl;
    if (vl > vlBest) {
      vlBest = vl;
      AppendPvLine(Search2.wmvPvLine, mv, wmvPvLine);
      if (Search.nRandomMask != 0 && vlBest > -WIN_VALUE && vlBest < WIN_VALUE) {
        vlBest += (Search.rc4Random.NextLong() & Search.nRandomMask) -
            (Search.rc4Random.NextLong() & Search.nRandomMask);
        vlBest = (vlBest == Search.pos.DrawValue() ? vlBest - 1 : vlBest);
      }
      if (vl > vlAlpha) {
        vlAlpha = vl;
      }
    }
  }
  return vlBest;
}

static bool SearchUnique(int vlBeta, int nDepth, int mvBest) {
  int i, vl, mv;
  for (i = 0; i < Search2.MoveSort.nMoveNum; i ++) {
    mv = Search2.MoveSort.mvs[i].wmv;
    if (mv == 0 || mv == mvBest) {
      continue;
    }
    if (Search.pos.MakeMove(mv)) {
      vl = -SearchCut(1 - vlBeta, Search.pos.LastMove().ChkChs > 0 ? nDepth : nDepth - 1);
      Search.pos.UndoMakeMove();
      if (Search2.bStop || vl >= vlBeta) {
        return false;
      }
    }
  }
  return true;
}

static void SortRootItems(int nCount) {
  int i, j;
  RootItem tmp;
  for (i = 1; i < nCount; i ++) {
    tmp = s_rootItems[i];
    j = i - 1;
    while (j >= 0 && s_rootItems[j].score < tmp.score) {
      s_rootItems[j + 1] = s_rootItems[j];
      j --;
    }
    s_rootItems[j + 1] = tmp;
  }
}

void SearchMain(int nDepth) {
  int i, r, vl, vlLast, nDraw;
  int nCurrTimer, nLimitTimer, nLimitNodes, nCompletedDepth;
  int mvBest, nRootCount;
  bool bUnique;
  uint16_t wmvSavedPv[LIMIT_DEPTH + 2];
  uint32_t dwMoveStr;

  if (Search.pos.IsDraw() || Search.pos.RepStatus(3) > 0) {
    printf("nobestmove\n");
    fflush(stdout);
    return;
  }

  Search2.MoveSort.InitRoot(Search.pos, Search.nBanMoves, Search.wmvBanList);
  nRootCount = MIN(Search2.MoveSort.nMoveNum, MAX_GEN_MOVES);
  if (nRootCount <= 0) {
    printf("nobestmove\n");
    fflush(stdout);
    return;
  }
  for (r = 0; r < nRootCount; r ++) {
    s_rootItems[r].mv = Search2.MoveSort.mvs[r].wmv;
    s_rootItems[r].score = 0;
    s_rootItems[r].curScore = 0;
  }

  Search2.bStop = Search2.bPonderStop = false;
  Search2.nAllNodes = Search2.nMainNodes = Search2.nSelDepth = 0;
  Search2.wmvPvLine[0] = 0;
  Search2.llTime = GetTime();

  InitLmrTable();
  NNUEBeginSearch(Search.pos.nMoveNum, BuildNnueFen, &Search.pos);

  if (nDepth == 0) {
    printf("info depth 0 score %d\n", SearchQuiesc(Search.pos, -MATE_VALUE, MATE_VALUE));
    fflush(stdout);
    printf("nobestmove\n");
    fflush(stdout);
    return;
  }

  ClearKiller(Search2.wmvKiller);
  ClearHistory();
  AgeHash();

  Search2.llTime = GetTime();
  vlLast = 0;
  nCompletedDepth = 0;
  nDraw = -Search.pos.LastMove().CptDrw;
  if (nDraw > 5 && ((nDraw - 4) / 2) % 8 == 0) {
    Search.bDraw = true;
  }
  bUnique = false;
  nCurrTimer = 0;

  for (i = 1; i <= nDepth; i ++) {
    if (!Search.bPonder && Search.nGoMode == GO_MODE_MOVETIME &&
        (int) (GetTime() - Search2.llTime) >= Search.nMaxTimer) {
      break;
    }

    SortRootItems(nRootCount);
    memcpy(wmvSavedPv, Search2.wmvPvLine, sizeof(wmvSavedPv));

    // Aspiration window centered on the previous iteration's score. Each pass
    // searches a copy of the root list so an interrupted re-search never
    // overwrites the last fully completed depth's ordering or scores.
    int aspAlpha = -MATE_VALUE, aspBeta = MATE_VALUE, aspDelta = ASP_INIT_DELTA;
    if (i >= UNCHANGED_DEPTH && vlLast > -WIN_VALUE && vlLast < WIN_VALUE) {
      aspAlpha = MAX(-MATE_VALUE, vlLast - aspDelta);
      aspBeta = MIN(MATE_VALUE, vlLast + aspDelta);
    }

    bool bPassOk = false;
    for (;;) {
      if (!Search.bPonder && Search.nGoMode == GO_MODE_MOVETIME &&
          (int) (GetTime() - Search2.llTime) >= Search.nMaxTimer) {
        break;
      }
      memcpy(s_rootPass, s_rootItems, nRootCount * sizeof(RootItem));
      Search2.wmvPvLine[0] = 0;
      Search2.nSelDepth = 0;

      vl = SearchRoot(i, s_rootPass, nRootCount, aspAlpha, aspBeta);
      if (Search2.bStop) {
        break;
      }
      if (vl <= aspAlpha && aspAlpha > -MATE_VALUE) {
        aspAlpha = MAX(-MATE_VALUE, aspAlpha - aspDelta);
        aspDelta *= 2;
        continue;
      }
      if (vl >= aspBeta && aspBeta < MATE_VALUE) {
        aspBeta = MIN(MATE_VALUE, aspBeta + aspDelta);
        aspDelta *= 2;
        continue;
      }
      bPassOk = true;
      break;
    }

    if (!bPassOk || Search2.bStop) {
      if (nCompletedDepth > 0) {
        memcpy(Search2.wmvPvLine, wmvSavedPv, sizeof(wmvSavedPv));
      } else if (Search2.wmvPvLine[0] == 0) {
        Search2.wmvPvLine[0] = (uint16_t) s_rootItems[0].mv;
        Search2.wmvPvLine[1] = 0;
      }
      break;
    }

    memcpy(s_rootItems, s_rootPass, nRootCount * sizeof(RootItem));
    nCompletedDepth = i;
    vlLast = vl;
    for (r = 0; r < nRootCount; r ++) {
      s_rootItems[r].score = s_rootItems[r].curScore;
    }
    PrintDepthInfo(i, vl);

    nCurrTimer = (int) (GetTime() - Search2.llTime);
    if (Search.nGoMode == GO_MODE_TIMER) {
      nLimitTimer = (Search.bNullMove ? Search.nProperTimer : Search.nProperTimer / 2);
      if (nCurrTimer > nLimitTimer) {
        if (Search.bPonder) {
          Search2.bPonderStop = true;
        } else {
          break;
        }
      }
    } else if (Search.nGoMode == GO_MODE_NODES) {
      nLimitNodes = (Search.bNullMove ? Search.nNodes : Search.nNodes / 2);
      if (Search2.nAllNodes > nLimitNodes) {
        break;
      }
    }

    if (vlLast > WIN_VALUE || vlLast < -WIN_VALUE) {
      break;
    }

    if (vlLast < -WIN_VALUE && SearchUnique(1 - WIN_VALUE, i, Search2.wmvPvLine[0])) {
      bUnique = true;
      break;
    }
  }

  mvBest = Search2.wmvPvLine[0];
  if (mvBest == 0) {
    for (r = 0; r < nRootCount; r ++) {
      mvBest = s_rootItems[r].mv;
      if (Search.pos.LegalMove(mvBest)) {
        break;
      }
    }
  }

  {
    uint16_t wmvFinalPv[LIMIT_DEPTH + 2];
    BuildHashPvLine(mvBest, wmvFinalPv, LIMIT_DEPTH);
    if (wmvFinalPv[0] != 0) {
      memcpy(Search2.wmvPvLine, wmvFinalPv, sizeof(wmvFinalPv));
      mvBest = wmvFinalPv[0];
    }
  }

  if (mvBest != 0) {
    dwMoveStr = MOVE_COORD(mvBest);
    printf("bestmove %.4s", (const char *) &dwMoveStr);
    if (Search2.wmvPvLine[1] != 0) {
      dwMoveStr = MOVE_COORD(Search2.wmvPvLine[1]);
      printf(" ponder %.4s", (const char *) &dwMoveStr);
    }
    if (!Search.bUci && !bUnique && nCompletedDepth > 0) {
      if (vlLast > -WIN_VALUE && vlLast < -RESIGN_VALUE) {
        printf(" resign");
      } else if (Search.bDraw && !Search.pos.NullSafe() && vlLast < DRAW_OFFER_VALUE * 2) {
        printf(" draw");
      }
    }
  } else {
    printf("nobestmove");
  }
  printf("\n");
  fflush(stdout);
}
