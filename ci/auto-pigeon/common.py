"""Shared helpers of the Auto-Pigeon fork's release scripts. Standard library only."""

import hashlib
import json
import os
import pathlib
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent.parent
PLATFORMS = ("linux-amd64", "windows-amd64", "linux-arm64", "macos-amd64", "macos-arm64")
REQUIRED_PLATFORMS = ("linux-amd64", "windows-amd64")
PROGRAMS = ("qbsp", "vis", "light", "bspinfo", "bsputil", "maputil")
# How many steps accept.py runs (1a-1d, 2-8). publish.py refuses a report with any other number: a report that
# stopped early, or one written by an older acceptance that did not ask the newer questions, is not a pass.
ACCEPTANCE_STEPS = 11
SMOKE_ACCEPTANCE_STEPS = 7
FOCUSED_TEST = "testmapsQ1.cliphull2ThinFragmentSplit"


def validated_tests(report):
    """Keep a declared CI smoke distinct from an unqualified local iteration."""
    mode = report.get("test_mode", "full")
    if mode not in ("full", "smoke"):
        raise Failure("only full or explicit smoke qualification can be packaged")
    if bool(report["full_suite_skipped"]) != (mode == "smoke"):
        raise Failure("test mode and full-suite execution disagree")
    suites = report["tests"]
    focused = suites.get("focused", {})
    if (focused.get("tests_run") != 1 or focused.get("names_run") != [FOCUSED_TEST]
            or focused.get("exit") != 0 or focused.get("failures") != 0
            or focused.get("errors") != 0 or focused.get("skipped") != 0):
        raise Failure("the named smoke regression did not execute and pass exactly once")
    if mode == "smoke":
        if set(suites) != {"focused"}:
            raise Failure("a smoke report must contain only its declared focused run")
        return focused
    full = suites.get("full", {})
    if (full.get("tests_run", 0) <= 0 or full.get("exit") != 0
            or full.get("failures") != 0 or full.get("errors") != 0):
        raise Failure("the full suite did not execute successfully")
    return full
ASSET_PREFIX = "auto-pigeon-ericw-tools"
TAG_PREFIX = "auto-pigeon-ericw-v"


class Failure(Exception):
    """A gate that did not hold. Never caught to turn a failure into a pass."""


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def exe(platform, name):
    return name + ".exe" if platform.startswith("windows") else name


def load_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def write_json(path, data):
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(data, f, indent=2, sort_keys=True)
        f.write("\n")


def log(msg):
    print(msg, flush=True)


def run(argv, cwd=None, env=None, check=True, capture=False, timeout=None):
    """Run a native command, wait for it, and return (exit, output, seconds).

    Every caller either passes check=True (a non-zero exit raises) or reads the exit status
    itself; nothing here swallows one.
    """
    argv = [str(a) for a in argv]
    log("+ " + " ".join(('"%s"' % a) if " " in a else a for a in argv) + (("   (cwd %s)" % cwd) if cwd else ""))
    start = time.monotonic()
    proc = subprocess.run(
        argv,
        cwd=str(cwd) if cwd else None,
        env=env,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.STDOUT if capture else None,
        timeout=timeout,
    )
    seconds = round(time.monotonic() - start, 2)
    out = proc.stdout.decode("utf-8", "replace") if capture else ""
    if check and proc.returncode != 0:
        if capture:
            sys.stdout.write(out[-8000:])
        raise Failure("command failed with exit %d: %s" % (proc.returncode, " ".join(argv)))
    return proc.returncode, out, seconds


def host_platform():
    import platform as _p

    machine = _p.machine().lower()
    arch = {"x86_64": "amd64", "amd64": "amd64", "arm64": "arm64", "aarch64": "arm64"}.get(machine, machine)
    system = {"Linux": "linux", "Windows": "windows", "Darwin": "macos"}.get(_p.system(), _p.system().lower())
    return "%s-%s" % (system, arch)


def emulation_evidence(machine=None, system=None, read=None):
    """What says this process is run by an emulator. `platform.machine()` cannot: QEMU user mode reports the architecture
    it emulates, which is how an arm64 build under QEMU on an x86-64 host once passed `require_native` (NEW_1137).

    Linux only. An enabled binfmt_misc entry for this very architecture means the kernel runs these programs through an
    emulator (a native host registers one only for OTHER architectures); a /proc/cpuinfo that describes the other CPU family
    says the same. Unreadable cpuinfo is not proof of anything, so it refuses: native identity is established, not assumed.
    Emulation is forbidden unless Andrea (HITL) approves that operation live; a guard here has no allow switch.
    """
    import platform as _p
    import re as _re

    machine = (machine or _p.machine()).lower()
    system = system or _p.system()
    if system != "Linux":
        return []
    if read is None:
        def read(path):
            try:
                with open(path, encoding="utf-8", errors="replace") as handle:
                    return handle.read()
            except OSError:
                return None
    own = {"x86_64": "amd64", "amd64": "amd64", "aarch64": "arm64", "arm64": "arm64"}.get(machine, machine)
    cpu = read("/proc/cpuinfo")
    if cpu is None:
        return ["/proc/cpuinfo is unreadable, so the CPU family cannot be established"]
    evidence = []
    x86 = bool(_re.search(r"GenuineIntel|AuthenticAMD|HygonGenuine", cpu))
    arm = bool(_re.search(r"^CPU implementer", cpu, _re.M))
    if own == "arm64" and x86 and not arm:
        evidence.append("the process says aarch64 but /proc/cpuinfo describes an x86 CPU")
    if own == "amd64" and arm and not x86:
        evidence.append("the process says x86_64 but /proc/cpuinfo describes an Arm CPU")
    for name in {"arm64": ("qemu-aarch64", "qemu-arm64"), "amd64": ("qemu-x86_64", "qemu-amd64")}.get(own, ()):
        entry = read("/proc/sys/fs/binfmt_misc/" + name)
        if entry and _re.search(r"^enabled", entry, _re.M):
            evidence.append("binfmt_misc has an enabled %s entry for this very architecture" % name)
    return evidence


def require_native(platform):
    """A target is only ever built and accepted on its own operating system and CPU."""
    host = host_platform()
    if host != platform:
        raise Failure("this host is %s; refusing to stand in for %s" % (host, platform))
    emulated = emulation_evidence()
    if emulated:
        raise Failure("this %s process is run by an emulator, which is not native evidence and is forbidden unless Andrea "
                      "(HITL) approves that operation live: %s" % (platform, "; ".join(emulated)))
    if platform.startswith("macos"):
        # Rosetta reports the translated architecture to uname; ask the kernel.
        code, out, _ = run(["sysctl", "-n", "sysctl.proc_translated"], check=False, capture=True)
        if code == 0 and out.strip() == "1":
            raise Failure("this process is translated by Rosetta; that is not a native %s host" % platform)
    return host

