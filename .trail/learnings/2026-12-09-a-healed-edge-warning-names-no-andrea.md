---
title: A healed-edge warning names no source line and prints y and z to three digits; find the cells by deleting brushes
author: Andrea-dintino
date: 2026-12-09
branch: main
cost: { minutes: 272, tokens: 427191 }
id: l-d15699af
scope: repo
status: active
src: agent
touches:
  - qbsp/brush.cc
---

## Decided
The `Healing degenerate edge (L) at (x y z)` line of qbsp cannot say which brush it healed: its source location reads
"unknown/unset location" on a map read the normal way, and y and z are printed with `{:.3}` (three significant digits, x with
`{:.3f}`), so a site at z=465 is good to about 0.5. To attribute a warning, compile subsets of the map with the real qbsp and
keep the smallest set of brushes that still prints the very same line (same length text, same site text): windows of 64
consecutive generated brushes find where it lives, delta debugging inside the window finds the set. The healed cell is the
highest index of the set, the donors are the others. A reader that probes around a site (AUT `healed_collision.py`, radius 6)
is not hurt by the truncation.

## Tried and ruled out
Delta debugging over every brush of a 1,100 to 1,450 brush map: about 125 compiles of 700 brushes per warning, an hour for one
arc and no result (the first run of NEW_1073 timed out). Reading the line number out of the warning: there is none. A pool of
the 60 nearest brushes by centre: the donors of a spiral are often a whole turn away (plane coincidence repeats along the helix),
so the nearest-60 test fails and the search falls back to every brush.

## Watch out
The Fleet child's stdout reaches the run folder only when the job ends; a job that hits its `--timeout` still returns what it
printed, so print one line per finished unit of work, never one JSON at the end. On a loaded `ubuntu24` the same compile took
10 times as long as on `ubuntu26-64gb`; a long search belongs on the preferred host.

In the code: `qbsp/brush.cc` (`CheckFace`, the two `logging::print` calls with `{:.3}`); AUT `scripts/aup/transform_diagnostic/healed_collision.py`.
