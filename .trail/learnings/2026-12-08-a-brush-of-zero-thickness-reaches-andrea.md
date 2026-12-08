---
title: "A brush of zero thickness reaches the compiler as an open brush, because the map parser drops its second face"
author: Andrea-dintino
date: 2026-12-08
branch: main
cost: { minutes: 38, tokens: 200880 }
id: l-ebeeb4db
scope: repo
status: active
src: agent
touches:
  - common/mapfile.cc
  - qbsp/tree.cc
---

## Decided
A brush with two opposite faces on one plane is warned about by name and left out of every hull, and the compile still exits 0. It is not an error because maps holding such a brush already build, and a fatal error would break builds that succeed.

In the code: `mapfile::brush_t::opposite_face` (common/mapfile.cc `parse_brush_face`), `mapbrush_t::no_volume` (qbsp ParseBrush, LoadBrush, BSPX brush list); test `testmapsQ1.zeroThicknessBrushIsRefusedByName`.
Before treating such a difference as a geometry change, compare the two BSPs by value, with plane and brush indices resolved. When a compiler change only adds fields to a brush type, maps with func_group or func_detail brushes can write their planes, brushes, brush sides and leaf brushes in another order, because a merged leaf sorts its brushes by pointer and those brushes live in separate allocations.

In the code: the sort in qbsp/tree.cc that compares `a->mapbrush < b->mapbrush`; tracked as ericw-tools issue 17. Seen on testmaps q2_chop_order_1 and q2_phong_doesnt_cross_contents.

## Tried and ruled out
Checking for the opposite pair in qbsp's `ParseBrush`: it has such a branch (with a FIXME), but it never runs, because the parser drops the second face as a duplicate first.
Repeating the compile to find the cause: each build gives the same bytes every run, so repetition alone does not show that the order depends on addresses.

## Watch out
`Brush with duplicate plane` followed by `invalid winding point` and `brush bounds out of range` on one brush means the brush lost a face at parse time, not that its coordinates are huge.
A byte-equivalence check across builds reports these maps as different although nothing in them differs by value.
