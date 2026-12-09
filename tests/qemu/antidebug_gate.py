#!/usr/bin/env python3
"""Programs that look for a debugger, and packed ones.

1. user/linux/antidebug.c measures RDTSC and CPUID, compares the counter with
   the clock, calls ptrace on itself, reads /proc, and unpacks code through a
   shared mapping of a memfd. It sees what it sees on Linux with no debugger
   attached, and its recording replays byte-exact. Under TCG, and under KVM
   where /dev/kvm is usable.
2. user/linux/wiped.c packed with UPX (skipped without upx; UPX_REQUIRED=1
   makes that a failure) unpacks itself, runs, and replays byte-exact, and MCP's
   watch_last_write goes from its zeroed config to the store that decrypted it.

Short runs of code are timed a thousand times each: the first reading, the median,
and all but a few of the rest must look as they do on a CPU. A handful may not:
the machine's host can take the CPU away, as Linux can.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

import targets_gate as tg
from targets_gate import ROOT, check, field


def boot(append, accel, initrd=None):
    args = tg.qemu_args(initrd, append + " selftest exit", "512M") + accel
    args += ["-device", "isa-debug-exit,iobase=0xf4,iosize=0x04", "-serial", "stdio", "-serial", "null", "-serial", "null"]
    try:
        text = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                              timeout=900).stdout
    except subprocess.TimeoutExpired as e:
        text = e.stdout or b""
        print("  timed out; its last lines:", flush=True)
        for line in text.decode(errors="replace").splitlines()[-12:]:
            print("    " + line, flush=True)
    return text.decode(errors="replace").replace("\r", "")


def tcg_cpu():
    """The CPU the tools give a TCG guest."""
    found = {re.search(r'(?m)^cpu="(.*)"$', open(os.path.join(ROOT, "tools", t)).read()).group(1)
             for t in ("qemu-tcg-max", "laplace-run")}
    check(len(found) == 1, "tools/qemu-tcg-max and tools/laplace-run name the same CPU")
    return found.pop()


def gate_probe(name, accel):
    out = boot("run=musl_antidebug interval=20 keyframes=64", accel)
    tg.show(name, out, r"^(rdtsc|cpuid|called|loop|getppid|late|work|identity|clock|wait|ptrace|proc|memfd):|selftest: (verify rc|first divergence)")
    for what, most in (("rdtsc", 200), ("cpuid", 400), ("called", 200), ("loop", 200), ("getppid", 2000), ("late", 200)):
        m = re.search(what + r": first (\d+), min (\d+), median (\d+), p99 (\d+), .*; (\d+) of 1000 over 1000", out)
        v = [int(x) for x in m.groups()] if m else [0] * 5
        first = v[0] < most or what == "getppid"      # the first call of a function is slow on Linux too
        check(m is not None and v[1] > 0 and first and v[2] < most and v[3] < 2 * most and (v[4] < 10 or what == "getppid"),
              f"{name}: timing {what} shows no recorder (first {v[0]}, median {v[2]}, p99 {v[3]}; {v[4]} slow)")
    for what, n in (("identity", 2), ("work", 1), ("clock", 1), ("wait", 1), ("ptrace", 6), ("proc", 4), ("memfd", 4)):
        lines = "\n".join(re.findall(rf"(?m)^{what}: .*$", out))
        check(len(re.findall(r"\byes\b", lines)) == n and "NO" not in lines, f"{name}: {what} as on Linux")
    check(re.search(r"selftest: verify rc=0: [0-9]+ epochs replayed, 0 diverged", out) is not None,
          f"{name}: every retained epoch replays byte-exact")


def gate_upx():
    upx = shutil.which("upx") or shutil.which("upx-ucl")
    if not upx:
        if os.environ.get("UPX_REQUIRED"):
            check(False, "upx: not installed")
        else:
            print("[skip] upx is not installed", flush=True)
        return
    elf = os.path.join(ROOT, "build", "user", "musl_wiped.elf")
    syms = tg.symbols(elf)
    with tempfile.TemporaryDirectory() as d:
        packed = os.path.join(d, "wiped")
        subprocess.run([upx, "-q", "--best", "-o", packed, elf], check=True, stdout=subprocess.DEVNULL)
        seed = tg.seed_image([(packed, "/bin/wiped")])
    run = "run=/bin/wiped interval=20 keyframes=64"
    try:
        out = boot(run, [], seed)
        tg.show("upx", out, r"^wiped:|not implemented|selftest: (verify rc|first divergence)")
        check("wiped: beacon answered with 3 bytes, server 0, config zeroed" in out, "upx: the packed program runs")
        check(re.search(r"selftest: verify rc=0: [0-9]+ epochs replayed, 0 diverged", out) is not None,
              "upx: every retained epoch replays byte-exact")
        m = tg.Machine(seed, run)
        try:
            mcp = tg.Mcp(m.mcp_port)
            cfg = field(mcp.tool("read_memory", pid=1, addr=syms["g_config"][0], len=8), "u64")
            mcp.tool("watch_last_write", pid=1, addr=cfg, len=1)
            mcp.tool("reverse_stepi")
            text = mcp.tool("read_memory", pid=1, addr=cfg, len=32)
            check(b"/gate?campaign=mock-0001&t=s3cr3".hex() in text, "upx: the config is back before the wipe")
            hit = mcp.tool("watch_last_write", pid=1, addr=cfg, len=1)
            lo, sz = syms["decrypt"]
            check(lo <= (field(hit, "rip") or 0) < lo + sz, "upx: ... and traced to the unpacked code that decrypted it")
            mcp.close()
        finally:
            m.close()
    finally:
        os.unlink(seed)


def main():
    gate_probe("tcg", ["-cpu", tcg_cpu()])
    if os.access("/dev/kvm", os.R_OK | os.W_OK):
        gate_probe("kvm", ["-enable-kvm", "-cpu", "host"])
    else:
        print("[skip] /dev/kvm is not usable", flush=True)
    gate_upx()
    if tg.FAILS:
        print(f"FAILED: {tg.FAILS} check(s)")
        return 1
    print("PASSED: programs that look for a debugger find none, and packed programs unpack, replay, and debug backward")
    return 0


if __name__ == "__main__":
    sys.exit(main())
