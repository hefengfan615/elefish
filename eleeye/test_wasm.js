"use strict";

// Node smoke test for the browser WASM engine build.
// Loads NNUE separately from wasm/pikafish.nnue, runs the NNUE handshake
// and then searches the start position to depth 10.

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
      if (printCount ++ < 30) {
        process.stdout.write(text + (String(text).endsWith("\n") ? "" : "\n"));
      }
    },
    printErr: onOutput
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
  mod.ccall("elefish_set_position", null, ["string"], [startFen]);
  mod.ccall("elefish_go", null, ["number", "number"], [10, 0]);

  if (!/info depth 10\b/.test(output)) {
    throw new Error("depth 10 info line missing:\n" + output.slice(-4000));
  }
  if (!/bestmove\s+[a-i][0-9][a-i][0-9]/.test(output)) {
    throw new Error("bestmove missing:\n" + output.slice(-4000));
  }

  const tail = output.slice(-3000);
  process.stdout.write("\n--- go depth 10 output tail ---\n" + tail + "\n");
  console.log("WASM engine go depth 10 test passed");
}

main().catch(function(err) {
  console.error(err && err.stack ? err.stack : err);
  process.exit(1);
});
