---
title: "A leaf whose every portal is tiny is the crossing column: let the fills open it, and only it"
author: Andrea-dintino
date: 2026-12-06
branch: main
cost: { minutes: 124, tokens: 756631 }
id: l-cfeda788
scope: repo
status: active
src: agent
touches:
  - testmaps/q1_brushbsp_sub002_crossing_fins.map
  - testmaps/q1_brushbsp_sub002_zero_thickness.map
  - tests/test_qbsp.cc
  - README.md
  - tests/test_qbsp_q2.cc
  - include/qbsp/portals.hh
  - qbsp/outside.cc
  - qbsp/portals.cc
  - AGENTS.md
  - ci/auto-pigeon/TESTING.md
---

## Decided
Two fins thinner than 0.2 crossing leave a column of air whose every portal is tiny, so no flood reaches it and the outside filling made it SOLID. A tiny portal too narrow to draw is now kept as a fill-only opening (never linked, never drawn); `KeepThinLeavesOpen` lets it keep only a leaf that has no linked portal at all. The faces, the leak test, VIS and the portal file read what they did, except for the extra leaves.

## Tried and ruled out
Opening every thin leaf the room touches through any tiny portal (first form, commit 0e1a776f): 19 of 238 testmaps changed, q2_missing_faces.map went from 2,080 to 9,800 faces. A slit with big faces of its own, between near-coincident brushes, gets those faces drawn once it is EMPTY; it stays filled and is recorded in sub002HairlineVoid.

## Watch out
Six testmaps (detail fence, tjunc matrix, qbspfeatures, hull1 content types) compile to different bytes on every run of the same binary, in the marksurfaces order only: a byte compare of the corpus needs three runs of one binary first.

In the code: qbsp/portals.cc (KeepTinyPortalForFill, portal_t::narrow), qbsp/outside.cc (KeepThinLeavesOpen), tests/test_qbsp.cc (sub002CrossingFins, sub002HairlineVoid).
