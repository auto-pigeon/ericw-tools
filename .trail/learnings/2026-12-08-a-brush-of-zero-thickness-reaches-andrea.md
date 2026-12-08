---
title: "A brush of zero thickness reaches the compiler as an open brush, because the map parser drops its second face"
author: Andrea-dintino
date: 2026-12-08
branch: main
cost: { minutes: 1, tokens: 1319 }
id: l-ebeeb4db
scope: repo
status: active
src: agent
touches:
  - common/mapfile.cc
---

## Decided
A brush with two opposite faces on one plane is warned about by name and left out of every hull, and the compile still exits 0. It is not an error because maps holding such a brush already build, and a fatal error would break builds that succeed.

In the code: `mapfile::brush_t::opposite_face` (common/mapfile.cc `parse_brush_face`), `mapbrush_t::no_volume` (qbsp ParseBrush, LoadBrush, BSPX brush list); test `testmapsQ1.zeroThicknessBrushIsRefusedByName`.

## Tried and ruled out
Checking for the opposite pair in qbsp's `ParseBrush`: it has such a branch (with a FIXME), but it never runs, because the parser drops the second face as a duplicate first.

## Watch out
`Brush with duplicate plane` followed by `invalid winding point` and `brush bounds out of range` on one brush means the brush lost a face at parse time, not that its coordinates are huge.
