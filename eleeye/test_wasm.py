#!/usr/bin/env python3
"""Interactive smoke test for the Elefish WASM engine (run from wasm/)."""
import subprocess
import sys

proc = subprocess.Popen(
    ["node", "./elefish.js"],
    stdin=subprocess.PIPE,
    stdout=subprocess.PIPE,
    stderr=subprocess.STDOUT,
    text=True,
    bufsize=1,
)

lines = []


def wait_for(token):
    while True:
        line = proc.stdout.readline()
        if not line:
            raise RuntimeError("engine exited before %r\n%s" % (token, "".join(lines)))
        lines.append(line)
        sys.stdout.write(line)
        sys.stdout.flush()
        if token in line:
            return line


def send(cmd):
    proc.stdin.write(cmd + "\n")
    proc.stdin.flush()


send("ucci")
wait_for("ucciok")
send("isready")
wait_for("readyok")
send("position startpos")
send("go depth 10")
wait_for("bestmove ")
send("quit")
proc.stdin.close()
try:
    proc.wait(timeout=30)
except subprocess.TimeoutExpired:
    proc.kill()

out = "".join(lines)
assert "info string NNUE evaluation using" in out, "NNUE handshake missing"
assert "info depth 10" in out, "did not complete depth 10"
assert "bestmove " in out, "bestmove missing"
print("WASM engine go depth 10 test passed")
