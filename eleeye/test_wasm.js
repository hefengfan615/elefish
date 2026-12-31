"use strict";

// Node smoke test for the browser WASM engine build.
// Loads NNUE separately from wasm/pikafish.nnue, runs the NNUE handshake
// and then searches the start position to depth 10, checking that every
// depth reports its thinking details.

const fs = require("fs");
const path = require("path");

const wasmDir = path.join(__dirname, "..", "wasm");
const jsPath = path.join(wasmDir, "elefish.js");
const nnuePath = path.join(wasmDir, "pikafish.nnue");

let createElefish = require(jsPath);
if (typeof createElefish !== "function") {
  createElefish = globalThis.createElefish;
}
if (typeof createElefish !== "function") {
  throw new Error("failed to load createElefish from " + jsPath);
}

let output = "";

function onOutput(text) {
  const str = String(text);
  output += str.endsWith("\n") ? str : str + "\n";
}

async function main() {
  let printCount = 0;
  const mod = await createElefish({
    locateFile: function(file) {
      return path.join(wasmDir, file);
    },
    print: function(text) {
      onOutput(text);
      process.stdout.write(text + (String(text).endsWith("\n") ? "" : "\n"));
    },
    printErr: function(text) {
      onOutput(text);
    }
  });

  mod.FS.writeFile("/pikafish.nnue", new Uint8Array(fs.readFileSync(nnuePath)));
  mod.ccall("elefish_init", null, [], []);

  if (output.indexOf("info string NNUE evaluation using") < 0) {
    throw new Error("NNUE handshake line missing:\n" + output);
  }
  if (output.indexOf("uciok") < 0) {
    throw new Error("UCI handshake missing:\n" + output);
  }

  const startFen = "rnbakabnr/9/1c5c1/p1p1p1p1p/9/9/P1P1P1P1P/1C5C1/9/RNBAKABNR w";
  output = "";
  mod.ccall("elefish_set_position", null, ["string"], [startFen]);
  mod.ccall("elefish_go", null, ["number", "number"], [10, 0]);

  const lines = output.split(/\r?\n/);
  const depthsFound = new Set();
  for (const line of lines) {
    if (line.indexOf("info depth ") !== 0 || line.indexOf(" pv") < 0) {
      continue;
    }
    const m = /^info depth (\d+) seldepth (\d+).* score (?:cp )?(-?\d+).* nodes (\d+).* time (\d+).* pv\s+(.*)$/.exec(line);
    if (!m) {
      throw new Error("malformed depth info line: " + line);
    }
    const d = parseInt(m[1], 10);
    depthsFound.add(d);
    console.log(`[depth-summary] depth=${d} seldepth=${m[2]} score=${m[3]} nodes=${m[4]} time=${m[5]}ms pvMoves=${m[6].trim().split(/\s+/).length}`);
  }

  for (let d = 1; d <= 10; d ++) {
    if (!depthsFound.has(d)) {
      throw new Error("missing info line for depth " + d + ":\n" + output);
    }
  }

  if (!/bestmove\s+[a-i][0-9][a-i][0-9]/.test(output)) {
    throw new Error("bestmove missing:\n" + output.slice(-4000));
  }

  console.log("WASM engine go depth 10 test passed (all depths 1..10 reported)");
}

main().catch(function(err) {
  console.error(err && err.stack ? err.stack : err);
  process.exit(1);
});
