---
title: A set keyed by face pointer makes the marksurfaces order change on every run; keep tree order
author: Andrea-dintino
date: 2026-12-06
branch: main
cost: { minutes: 54, tokens: 198447 }
id: l-afaca423
scope: repo
status: active
src: agent
touches:
  - README.md
  - qbsp/faces.cc
  - tests/test_qbsp.cc
---

## Decided
The func_detail_fence fixup rebuilt a leaf's marksurfaces through `std::set<face_t *>`, which iterates by heap address, so six testmaps wrote their marksurfaces lump in a different order on every run (ERICW #15). It now keeps the leaf's own faces in their order and appends the fence faces in tree-walk order (`ordered_face_set_t`: vector plus an unordered_set for membership). Only the order inside a leaf changed, once, for those six maps: the corpus compare of 326 maps against the old compiler gave 320 byte-identical and 6 order-only, 0 real differences. A canonical sort by face number was not needed: nothing indexes into a leaf's marksurfaces except the leaf's own first/count, which the exporter computes in sequence.

## Tried and ruled out
Comparing two compiles inside one process shows nothing by itself: the second compile can reuse the first one's addresses and look stable. The native tests keep live allocations between the compiles to move the addresses; before the fix the three fence tests fail and the fence-free control passes. A byte compare of two independent processes is still the proof (six processes, six digests before; eight processes, one digest after).

## Watch out
`-objexport` (`ExportObj_Marksurfaces_r`) iterates an `unordered_set<const face_t *>` and `TJunc` a `unordered_set<face_t *>`; neither reaches the BSP's bytes (measured: only marksurfaces varied) but the .obj order is still address-ordered. Do not add a pointer-keyed ordered container anywhere a result is written out.

In the code: qbsp/faces.cc (ordered_face_set_t, FixupMarkFaces_AddFacesToLeaf), tests/test_qbsp.cc (marksurfacesOrderIsStable*).
