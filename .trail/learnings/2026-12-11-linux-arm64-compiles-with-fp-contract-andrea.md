---
title: "Linux arm64 compiles with fp-contract off, a source-built oneTBB needs its versioned library copied under its SONAME, and a release can never gain a target aft…"
author: Andrea-dintino
date: 2026-12-11
branch: main
cost: { minutes: 1, tokens: 2260 }
id: l-1fffc06f
scope: repo
status: active
src: agent
touches:
  - ci/auto-pigeon/build.py
---

## Decided
The linux-arm64 target builds with -ffp-contract=off. Sweeping 245 testmaps with the arm64 programs under QEMU: 190 byte-identical to amd64 by default, 244 with the flag, and no exit/leak/BSP-presence difference either way except one map that only timed out under emulation. publish.py never changes an existing release, so a target left out for want of a hosted runner cannot be added later: fix it in the next release, never by rerunning old jobs (ERICW #19).

## Tried and ruled out
Rerunning the failed macOS jobs of 1.4598/1.4599 to add the missing archives: publish.py refuses a changed release-manifest.json/SHA256SUMS. A full 455-test arm64 run under QEMU: more than 5 hours and unfinished, so the emulated rehearsal runs a named focused subset and the full suite waits for a native arm64 runner.

## Watch out
A source-installed oneTBB names its target libtbb.so.12.11, so CMake copies only that name beside the tests and they fail with "libtbb.so.12 not found"; build.py add_soname_copies copies it under the SONAME. QEMU's `ld.so --list` prints the loader as "/lib/ld-linux-aarch64.so.1 => ..." which a real arm64 ldd does not; closure.py would flag it, so a rehearsal harness normalises that line rather than the check being loosened.
In the code: ci/auto-pigeon/build.py, closure.py, publish.py, deps.lock.json.
