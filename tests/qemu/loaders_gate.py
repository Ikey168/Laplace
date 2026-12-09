#!/usr/bin/env python3
"""Loaders, droppers, and protectors: programs that make programs.

1. user/linux/loaders.c runs copies of itself from a file it wrote, deleted while
   it runs, and from a memfd; shares memory between processes; traces and is
   traced; sets traps for a debugger; and reads what /proc says of the machine;
   its addresses change from run to run unless it asks otherwise.
   Every check it makes also holds on Linux. Recorded under TCG, and under KVM
   where /dev/kvm is usable, at several keyframe intervals, it replays
   byte-exact.
2. Memory that two processes share, debugged over MCP: watch_last_write in the
   parent lands on the child's store.
"""

import os
import re
import subprocess
import sys
import tempfile

import antidebug_gate as ad
import targets_gate as tg
from targets_gate import ROOT, check, field

CHECKS = 38


def gate_run(name, accel, interval, run="musl_loaders", seed=None):
    out = ad.boot(f"run={run} interval={interval} keyframes=64", accel, seed)
    lines = re.findall(r"(?m)^(?:exec|memfd|shared|ptrace|traps|addresses|vdso|machine): .*: (?:yes|NO)$", out)
    bad = [l for l in lines if l.endswith("NO")]
    for l in bad:
        print(f"  [{name}] {l}")
    check(len(lines) == CHECKS and not bad and "loaders: done" in out,
          f"{name}: {len(lines) - len(bad)} of {CHECKS} checks hold, as on Linux")
    tg.show(name, out, r"selftest: (verify rc|first divergence)")
    check(re.search(r"selftest: verify rc=0: [0-9]+ epochs replayed, 0 diverged", out) is not None,
          f"{name}: every retained epoch replays byte-exact")


def gate_pie():
    """The same, position-independent: the program moves too."""
    with tempfile.TemporaryDirectory() as d:
        elf = os.path.join(d, "pie")
        subprocess.run([os.environ.get("MUSL_CC", "musl-gcc"), "-march=x86-64", "-static-pie", "-fPIE", "-O2", "-o", elf,
                        os.path.join(ROOT, "user", "linux", "loaders.c")], check=True)
        seed = tg.seed_image([(elf, "/bin/pie")])
    try:
        gate_run("pie", [], 20, "/bin/pie", seed)
    finally:
        os.unlink(seed)


def gate_shared():
    syms = tg.symbols(os.path.join(ROOT, "build", "user", "musl_loaders.elf"))
    m = tg.Machine(None, "run=musl_loaders interval=2000 keyframes=64")
    try:
        mcp = tg.Mcp(m.mcp_port)
        page = field(mcp.tool("read_memory", pid=1, addr=syms["g_talk"][0], len=8), "u64")
        check(field(mcp.tool("read_memory", pid=1, addr=page + 4, len=4), "u32") == 42 or
              "bytes=2a000000" in mcp.tool("read_memory", pid=1, addr=page + 4, len=4), "shared: the answer is there")
        hit = mcp.tool("watch_last_write", pid=1, addr=page + 4, len=4)
        lo, size = syms["answer"]
        check(lo <= (field(hit, "rip") or 0) < lo + size and field(hit, "pid") not in (None, 1),
              "shared: the parent's memory is traced to the child's store")
        mcp.close()
    finally:
        m.close()


def main():
    for interval in (5, 20):
        gate_run(f"tcg, {interval} ms", [], interval)
    if os.access("/dev/kvm", os.R_OK | os.W_OK):
        for interval in (3, 20):
            gate_run(f"kvm, {interval} ms", ["-enable-kvm", "-cpu", "host"], interval)
    else:
        print("[skip] /dev/kvm is not usable", flush=True)
    gate_pie()
    gate_shared()
    if tg.FAILS:
        print(f"FAILED: {tg.FAILS} check(s)")
        return 1
    print("PASSED: programs run programs they made, share memory, and trace each other, and it all replays")
    return 0


if __name__ == "__main__":
    sys.exit(main())
