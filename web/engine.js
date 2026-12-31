"use strict";

var LIMIT_DEPTH = 64;

var WasmEngine = (function() {
  var worker = null;
  var ready = false;
  var initPromise = null;
  var pendingSearch = null;
  var progressHandler = null;

  function coordToMove(coord) {
    if (!coord || coord.length < 4) {
      return 0;
    }
    var x1 = coord.charCodeAt(0) - 97 + FILE_LEFT;
    var y1 = 57 - coord.charCodeAt(1) + RANK_TOP;
    var x2 = coord.charCodeAt(2) - 97 + FILE_LEFT;
    var y2 = 57 - coord.charCodeAt(3) + RANK_TOP;
    var sq1 = COORD_XY(x1, y1);
    var sq2 = COORD_XY(x2, y2);
    if (!IN_BOARD(sq1) || !IN_BOARD(sq2)) {
      return 0;
    }
    return MOVE(sq1, sq2);
  }

  function pvCoordsToMoves(fen, coords) {
    var tmp = new Position();
    tmp.fromFen(fen);
    var moves = [];
    for (var i = 0; i < coords.length; i ++) {
      var mv = coordToMove(coords[i]);
      if (!mv || !tmp.makeMove(mv)) {
        break;
      }
      moves.push(mv);
    }
    return moves;
  }

  function handleMessage(event) {
    var msg = event.data;
    if (!msg) {
      return;
    }
    if (msg.type === "progress") {
      if (progressHandler) {
        progressHandler(msg);
      }
    } else if (msg.type === "status") {
      if (progressHandler) {
        progressHandler(msg);
      }
    } else if (msg.type === "ready") {
      ready = true;
      if (initPromise) {
        initPromise.resolve(msg);
        initPromise = null;
      }
    } else if (msg.type === "info") {
      if (!pendingSearch) {
        return;
      }
      var raw = msg.info || {};
      var pv = pvCoordsToMoves(pendingSearch.fen, raw.pv || []);
      var info = {
        depth: raw.depth || 0,
        seldepth: raw.seldepth || raw.depth || 0,
        score: raw.score || 0,
        nodes: raw.nodes || 0,
        millis: raw.millis || 0,
        nps: raw.nps || (raw.millis > 0 ? Math.round(raw.nodes * 1000 / raw.millis) : 0),
        hashfull: raw.hashfull || 0,
        move: pv.length ? pv[0] : 0,
        pv: pv
      };
      if (pendingSearch.onInfo) {
        pendingSearch.onInfo(info);
      }
    } else if (msg.type === "bestmove") {
      if (!pendingSearch) {
        return;
      }
      var search = pendingSearch;
      pendingSearch = null;
      search.resolve({
        move: coordToMove(msg.move),
        score: msg.score || 0
      });
    } else if (msg.type === "error") {
      var err = new Error(msg.message || "engine error");
      if (initPromise) {
        initPromise.reject(err);
        initPromise = null;
      }
      if (pendingSearch) {
        var search2 = pendingSearch;
        pendingSearch = null;
        search2.reject(err);
      }
    }
  }

  function init(onProgress) {
    if (ready) {
      return Promise.resolve({ message: "ready" });
    }
    if (initPromise) {
      progressHandler = onProgress;
      return initPromise.promise;
    }
    progressHandler = onProgress;
    var resolve, reject;
    var promise = new Promise(function(res, rej) {
      resolve = res;
      reject = rej;
    });
    initPromise = { promise: promise, resolve: resolve, reject: reject };
    worker = new Worker("engine-worker.js");
    worker.onmessage = handleMessage;
    worker.onerror = function(event) {
      var err = new Error(event.message || "worker error");
      if (initPromise) {
        initPromise.reject(err);
        initPromise = null;
      }
      if (pendingSearch) {
        var search = pendingSearch;
        pendingSearch = null;
        search.reject(err);
      }
    };
    worker.postMessage({ type: "init" });
    return promise;
  }

  function search(fen, depth, millis, onInfo) {
    if (!ready) {
      return Promise.reject(new Error("engine not ready"));
    }
    if (pendingSearch) {
      return Promise.reject(new Error("engine busy"));
    }
    return new Promise(function(resolve, reject) {
      pendingSearch = { fen: fen, onInfo: onInfo, resolve: resolve, reject: reject };
      worker.postMessage({
        type: "search",
        fen: fen,
        depth: depth || 0,
        millis: millis || 0
      });
    });
  }

  return {
    init: init,
    search: search,
    isReady: function() { return ready; }
  };
})();

function Search(pos, hashLevel) {
  this.pos = pos;
  this.hashLevel = hashLevel;
}

Search.prototype.searchMainAsync = function(depth, millis, onInfo, onDone) {
  WasmEngine.search(this.pos.toFen(), depth, millis, onInfo).then(function(result) {
    if (onDone) {
      onDone(result.move);
    }
  }).catch(function(err) {
    console.error(err);
    if (onDone) {
      onDone(0);
    }
  });
};

Search.prototype.searchMain = function() {
  return 0;
};

Search.prototype.getPV = function() {
  return [];
};
