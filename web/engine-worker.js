"use strict";

var CACHE_NAME = "elefish-v1";
var engine = null;
var engineReady = false;
var outBuf = "";
var initLines = [];
var searchState = null;
var createElefish = null;

function post(msg) {
  self.postMessage(msg);
}

function handleLine(line) {
  line = line.replace(/\r$/, "");
  if (!line) {
    return;
  }
  if (!engineReady) {
    initLines.push(line);
    return;
  }
  if (!searchState) {
    return;
  }
  var m = /^info time (\d+) nodes (\d+)$/.exec(line);
  if (m) {
    searchState.time = parseInt(m[1], 10);
    searchState.nodes = parseInt(m[2], 10);
    return;
  }
  if (line.indexOf("info depth ") === 0) {
    var tokens = line.split(/\s+/);
    var parsed = {};
    var pv = [];
    for (var i = 1; i < tokens.length; i ++) {
      var key = tokens[i];
      if (key === "pv") {
        pv = tokens.slice(i + 1);
        break;
      }
      if (key === "score") {
        if (tokens[i + 1] === "cp") {
          parsed.score = parseInt(tokens[i + 2], 10);
          i += 2;
        } else {
          parsed.score = parseInt(tokens[i + 1], 10);
          i += 1;
        }
        continue;
      }
      if (key === "depth" || key === "seldepth" || key === "nodes" ||
          key === "nps" || key === "hashfull" || key === "time") {
        parsed[key] = parseInt(tokens[i + 1], 10) || 0;
        i ++;
      }
    }
    if (parsed.depth !== undefined && parsed.score !== undefined) {
      var timeMs = parsed.time || searchState.time || 0;
      var nodes = parsed.nodes || searchState.nodes || 0;
      searchState.lastScore = parsed.score;
      post({
        type: "info",
        info: {
          depth: parsed.depth,
          seldepth: parsed.seldepth || parsed.depth,
          score: parsed.score,
          pv: pv,
          millis: timeMs,
          nodes: nodes,
          nps: parsed.nps || (timeMs > 0 ? Math.round(nodes * 1000 / timeMs) : 0),
          hashfull: parsed.hashfull || 0
        }
      });
    }
    return;
  }
  m = /^bestmove (\S+)/.exec(line);
  if (m) {
    searchState.bestmove = m[1];
    return;
  }
  if (/^nobestmove/.test(line)) {
    searchState.bestmove = "";
  }
}

// Emscripten's Module.print is invoked once per line (without the trailing
// newline), so process each callback directly as a complete line. If a chunk
// contains embedded newlines, split it first.
function onPrint(text) {
  var s = String(text);
  if (s.indexOf("\n") >= 0) {
    var parts = s.split("\n");
    for (var i = 0; i < parts.length; i ++) {
      if (parts[i].length > 0) {
        handleLine(parts[i]);
      }
    }
  } else if (s.length > 0) {
    handleLine(s);
  }
}

function flushOutBuf() {
  if (outBuf.length > 0) {
    var line = outBuf;
    outBuf = "";
    handleLine(line);
  }
}

async function openCache() {
  try {
    if (typeof caches !== "undefined") {
      return await caches.open(CACHE_NAME);
    }
  } catch (err) {
    // Cache Storage unavailable (private mode / quota): fall back to network.
  }
  return null;
}

async function loadNNUE() {
  var url = new URL("pikafish.nnue", self.location.href).href;
  var cache = await openCache();
  if (cache) {
    var hit = await cache.match(url);
    if (hit) {
      var cachedBuf = await hit.arrayBuffer();
      post({ type: "progress", loaded: cachedBuf.byteLength, total: cachedBuf.byteLength, cached: true });
      return cachedBuf;
    }
  }
  var resp = await fetch(url);
  if (!resp.ok) {
    throw new Error("failed to download NNUE: HTTP " + resp.status);
  }
  var total = parseInt(resp.headers.get("Content-Length") || "0", 10);
  var chunks = [];
  var loaded = 0;
  var lastPost = 0;
  if (resp.body && resp.body.getReader) {
    var reader = resp.body.getReader();
    while (true) {
      var part = await reader.read();
      if (part.done) {
        break;
      }
      chunks.push(part.value);
      loaded += part.value.byteLength;
      if (loaded - lastPost >= 262144 || (total > 0 && loaded >= total)) {
        lastPost = loaded;
        post({ type: "progress", loaded: loaded, total: total });
      }
    }
  } else {
    var whole = await resp.arrayBuffer();
    chunks.push(new Uint8Array(whole));
    loaded = whole.byteLength;
  }
  var blob = new Blob(chunks, { type: "application/octet-stream" });
  if (cache) {
    try {
      await cache.put(url, new Response(blob, {
        headers: { "Content-Type": "application/octet-stream" }
      }));
    } catch (err) {
      // Ignore cache write failures; engine can still use the in-memory bytes.
    }
  }
  post({ type: "progress", loaded: loaded, total: total || loaded });
  return await blob.arrayBuffer();
}

async function initEngine() {
  post({ type: "status", message: "正在下载神经网络…" });
  var nnueBuf = await loadNNUE();
  post({ type: "status", message: "正在初始化引擎…" });
  if (!createElefish) {
    importScripts("elefish.js");
    createElefish = self.createElefish;
  }
  engine = await createElefish({
    locateFile: function(path) {
      return new URL(path, self.location.href).href;
    },
    print: onPrint,
    printErr: onPrint
  });
  engine.FS.writeFile("/pikafish.nnue", new Uint8Array(nnueBuf));
  nnueBuf = null;
  engine.ccall("elefish_init", null, [], []);
  flushOutBuf();
  engineReady = true;
  var handshake = "";
  for (var i = 0; i < initLines.length; i ++) {
    if (initLines[i].indexOf("NNUE evaluation using") >= 0) {
      handshake = initLines[i];
      break;
    }
  }
  post({ type: "ready", message: handshake });
}

self.onmessage = function(event) {
  var msg = event.data;
  if (!msg) {
    return;
  }
  if (msg.type === "init") {
    if (engineReady) {
      post({ type: "ready", message: "" });
      return;
    }
    initEngine().catch(function(err) {
      post({ type: "error", message: "" + (err && err.message ? err.message : err) });
    });
  } else if (msg.type === "search") {
    if (!engineReady || !engine) {
      post({ type: "error", message: "engine not ready" });
      return;
    }
    searchState = { time: 0, nodes: 0, bestmove: "", lastScore: 0 };
    try {
      engine.ccall("elefish_set_position", null, ["string"], [msg.fen]);
      engine.ccall("elefish_go", null, ["number", "number"], [msg.depth || 0, msg.millis || 0]);
      flushOutBuf();
      var best = searchState.bestmove;
      var bestScore = searchState.lastScore;
      searchState = null;
      post({ type: "bestmove", move: best, score: bestScore });
    } catch (err) {
      searchState = null;
      post({ type: "error", message: "" + (err && err.message ? err.message : err) });
    }
  }
};
