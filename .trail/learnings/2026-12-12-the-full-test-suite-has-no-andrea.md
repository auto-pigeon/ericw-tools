---
title: "The full test suite has no native arm64 home except the Pi: CI only smokes linux-arm64, so the Pi row is the whole native witness"
author: Andrea-dintino
date: 2026-12-12
branch: main
cost: { minutes: 11, tokens: 262773 }
id: l-d688cfcf
scope: repo
status: active
src: agent
touches:
  - ci/auto-pigeon/build.py
  - ".github/workflows/auto-pigeon-release.yml"
---

## Decided
Native arm64 CI (`ubuntu-22.04-arm`) builds and smoke-checks linux-arm64 (one named test plus extracted-archive smoke), so a green release run proves the archive is a native build, never that the 455-test suite passes on arm64. The full suite, the `-ffp-contract=off` map sweep and `native_session.py` run on a real arm64 host; the only one is the Raspberry Pi (`raspi4-aue-extraction`, a live beta host reached by a password ControlMaster that only the operator opens).

## Tried and ruled out
- Adding a full-suite CI job: a non-main ref needs a pushed branch, and the runner's branch policy forbids both a feature branch and a push; a push to main publishes.
- Probing the Pi with BatchMode ssh to see whether it is reachable: each attempt is a failed password authentication and Debian 13 penalises the address. TCP 22 and `tailscale ping` answer without authenticating and are enough.
- Unzipping a release archive with Python's `zipfile` and running the program: it drops the executable bit; `chmod +x` first (it cost one Fleet attempt).

## Watch out
- The working tree holds ignored generated maps under `testmaps/`, so `ls testmaps/*.map` counts 328 but the commit and the source archive carry 242. A sweep must read a Fleet stage or the source archive, never the live checkout.

In the code: `ci/auto-pigeon/build.py` (`--test-mode smoke` in CI), `.github/workflows/auto-pigeon-release.yml`.
