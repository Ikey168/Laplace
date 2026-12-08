#!/usr/bin/env python3
"""A Go program (skipped without go; GO_REQUIRED=1 makes that a failure).

user/go/wiped.go decrypts a config, uses it for a request between goroutines over
loopback, zeroes it, starts itself again as a child, and deletes itself. Go's
runtime brings threads, its own preemption by signals, edge-triggered epoll, and
garbage collection. It records and replays byte-exact under TCG, and under KVM
where /dev/kvm is usable; so does the same program packed with UPX. Over MCP,
watch_last_write goes from the zeros back to the plaintext, and from there to the
store in crypto/rc4 that made it.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

import antidebug_gate as ad
import targets_gate as tg
from targets_gate import ROOT, check, field

SAID = re.compile(r'(?m)^go: reply "ok", server saw 31 bytes, sum 56021, executable <nil>, child "child of go" <nil>, '
                  r"removed <nil>$")
RUNS = 3


def gate_run(name, seed, accel):
    for i in range(RUNS):
        out = ad.boot(f"run=/bin/gowiped interval={7 * i + 5} keyframes=64", accel, seed)
        tg.show(name, out, r"^go:|^fatal error|^panic|selftest: (verify rc|first divergence)")
        check(SAID.search(out) is not None, f"{name}: the program runs to its end")
        check(re.search(r"selftest: verify rc=0: [0-9]+ epochs replayed, 0 diverged", out) is not None,
              f"{name}: every retained epoch replays byte-exact")


def gate_backward(elf, seed):
    syms = tg.symbols(elf)
    cfg = syms["main.Config"][0]
    m = tg.Machine(seed, "run=/bin/gowiped interval=50 keyframes=64")
    try:
        mcp = tg.Mcp(m.mcp_port)
        check("bytes=" + "00" * 31 in mcp.tool("read_memory", pid=1, addr=cfg, len=31), "go: the config is zeros at the end")
        hit = mcp.tool("watch_last_write", pid=1, addr=cfg, len=1)
        lo, size = syms["main.wipe"]
        check(lo <= (field(hit, "rip") or 0) < lo + size, "go: zeroed by main.wipe")
        mcp.tool("reverse_stepi")
        check(b"/gate?campaign=go-0001&t=s3cr3t".hex() in mcp.tool("read_memory", pid=1, addr=cfg, len=31),
              "go: one instruction earlier it is the plaintext")
        hit = mcp.tool("watch_last_write", pid=1, addr=cfg, len=1)
        lo, size = syms["crypto/rc4.(*Cipher).XORKeyStream"]
        check(lo <= (field(hit, "rip") or 0) < lo + size, "go: ... which RC4 wrote")
        mcp.close()
    finally:
        m.close()
    m = tg.Machine(seed, "run=/bin/gowiped interval=50 keyframes=64")
    try:
        out = m.gdb("info address main.wipe")
        check(re.search(r'Symbol "main.wipe" is .*%x' % syms["main.wipe"][0], out) is not None,
              "go: gdb reads the program from the target after it deleted itself")
    finally:
        m.close()


def main():
    go = shutil.which("go")
    if not go:
        if os.environ.get("GO_REQUIRED"):
            check(False, "go: not installed")
            return 1
        print("[skip] go is not installed")
        return 0
    kvm = os.access("/dev/kvm", os.R_OK | os.W_OK)
    with tempfile.TemporaryDirectory() as d:
        elf = os.path.join(d, "gowiped")
        env = dict(os.environ, CGO_ENABLED="0", GOAMD64="v1", GOFLAGS="-trimpath", GO111MODULE="off")
        env.setdefault("GOCACHE", os.path.join(d, "cache"))
        subprocess.run([go, "build", "-o", elf, os.path.join(ROOT, "user", "go", "wiped.go")], check=True, env=env)
        programs = [("go", elf)]
        upx = shutil.which("upx") or shutil.which("upx-ucl")
        if upx:
            packed = os.path.join(d, "packed")
            subprocess.run([upx, "-q", "-o", packed, elf], check=True, stdout=subprocess.DEVNULL)
            programs.append(("go, packed", packed))
        seeds = [(name, tg.seed_image([(path, "/bin/gowiped")])) for name, path in programs]
        try:
            for name, seed in seeds:
                gate_run(name + ", tcg", seed, [])
                if kvm:
                    gate_run(name + ", kvm", seed, ["-enable-kvm", "-cpu", "host"])
            gate_backward(elf, seeds[0][1])
        finally:
            for _, seed in seeds:
                os.unlink(seed)
    if tg.FAILS:
        print(f"FAILED: {tg.FAILS} check(s)")
        return 1
    print("PASSED: a Go program records, replays, and is debugged backward")
    return 0


if __name__ == "__main__":
    sys.exit(main())
