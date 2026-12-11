## Auto-Pigeon fork of ericw-tools

This repository is the **Auto-Pigeon fork** of [ericwa/ericw-tools](https://github.com/ericwa/ericw-tools).
It follows upstream `main` and adds these compiler changes, which upstream has not reviewed or accepted:

- `qbsp`'s `SplitBrush` splits thin brush fragments with `PLANESIDE_EPSILON` instead of `0.1`, closing a
  clip-hull leak through valid thin geometry (`testmapsQ1.cliphull2ThinFragmentSplit`). The branch
  `fix/thin-brush-splits` holds exactly that change on top of upstream, for an upstream pull request.
- `AddBrushBevels` recognises a bevel that is one of the brush's own faces (`testmapsQ1.cliphullBevelDuplicatesFace`).
- `CheckSplitBrush` tests the node volume with `SplitBrush`'s tolerances. The first change alone (releases 1.4502 and
  1.4505) left a sliver's whole leaf SOLID: solid in the map's air beside non-planar geometry and the faces behind it not
  drawn, with no leak and exit 0 (`testmapsQ1.sliverFragmentPhantomSolid`).
- `LeafNode` gives a leaf a brush's contents only when the middle of the leaf is inside that brush, so a fragment that
  cannot be carved any further no longer makes a sheet of solid in open air (`testmapsQ1.fragmentLeafOutsideBrush`).
  Upstream 2.0.0-alpha11 has milder forms of the same defect, which this removes on the maps measured.
  `testmapsQ1.leafGuardKeepsMaterial` is the other side of that rule: thin material the map has must stay, and the room
  it seals must stay sealed.

- `SplitBrush` and `CheckSplitBrush` ask one shared question of the cap a plane cuts out of a brush, `SplitCapIsDegenerate`:
  does it have an interior (three points or more, finite, wider than `PLANESIDE_EPSILON`)? Both used to call
  `WindingIsTiny(w, 0.02)`, which wants three EDGES longer than 0.02 and so refused a strip 0.012 wide and as long as the
  room: the cap by which a side plane of a brush 0.012 thick cuts the slab that brush lies in. The slab stayed one leaf
  from wall to wall, and `LeafNode` then gave all of it the brush's contents or none of it. Releases up to 1.4513: a free
  fin 0.012 thick made half of its room solid with no leak and exit 0, and a plate 0.012 thick that alone closed a window
  was reported as a leak (`testmapsQ1.sub002FreeFin`, `sub002PlateSealsWindow`, and `sub002ThicknessLadder`,
  `sub002SplitTolerance`, `sub002MovedFin`, `sub002ObliqueSkin`, `sub002LiquidFilm`, `sub002CrossingFins`,
  `sub002OpenWindowStillLeaks`). `LeafNode`'s rule is unchanged. The same change draws the one face that
  was still partly missing on a 712-brush hollow pipe without `-forcegoodtree` (1,247 of 1,248 in release 1.4513, now
  1,248 in both tree modes, which write the same BSP for it); that map's clip nodes grew from 67,778 to 83,972, while
  three smaller hollow pipes got fewer.

- A tiny portal too narrow to draw (under `DEFAULT_ON_EPSILON`, 0.1 units) is kept as an opening for the fills only
  (`KeepTinyPortalForFill`, `portal_t::narrow`): never linked, never drawn, so the floods, the leak test and the faces
  read what they did. `KeepThinLeavesOpen` lets it keep one kind of leaf, a thin one with no linked portal at all. That
  is the column where two fins thinner than 0.2 cross: every portal of it is tiny, nothing could reach it, and the
  outside filling made it SOLID although no brush is in it (releases up to 1.4564: a 0.012 x 0.012 column read SOLID
  in hull 0 for every fin thickness from 0.002 to 0.1; `testmapsQ1.sub002CrossingFins`). It reads EMPTY now. The same
  leaf shape turns up in organic maps: 10 of the 238 committed testmaps change, each by a few more hull-0 nodes and
  leaves (0.3 to 2 percent; one map gains a face), the portal windings and the sealed/unsealed answer unchanged
  (`sub002HairlineVoid` keeps a gap closed on every side filled). `.prt` leaf counts follow the extra leaves.

- Every key/value line of an entity reaches the BSP entity lump where the `.map` wrote it, repeated keys included
  (`entdict_t` keeps each line; a lookup answers with a key's LAST occurrence, which is what a game ends up with). Games
  apply an entity's lines in order and `angle`/`angles` set one field, so `"angle" "0"`, `"angles" "0 90 0"`,
  `"angle" "195"` must face 195; releases up to 1.4519 kept a repeated key at its FIRST position with its last value
  (`"angle" "195"`, `"angles" "0 90 0"`, which Yamagi Quake II 8.70 spawns facing 90) and dropped the earlier
  occurrences, so a `team` or `targetname` spelled twice lost one. LIGHT and `-onlyents` rewrite the lump the same way
  (`testmapsQ2.orderedRepeatedKeys`, `testmapsQ1.orderedRepeatedKeys`, `testmapsQ1.orderedRepeatedKeysAliasDef`,
  `entdict.*`).

- `light -lmextents float32` sizes every face's lightmap with float arithmetic in the engine's order (each product and
  sum rounded to float, no fused multiply-add), which is how Yamagi Quake II 8.70's soft, GL1 and GL3 renderers size it
  on x86-64. A Quake II BSP stores no lightmap size, so the engine recomputes it; at a vertex whose texture coordinate
  lies on a 16-unit texel boundary the default (`extended`: an extended-precision sum rounded once, as upstream and as
  x87 engines) can give one column or row more or fewer than the engine, which then reads the face's samples with the
  wrong row length and, when it reads more, into the next face's samples. Measured on a BEND corridor compiled by
  release 1.4518 (8 of 172 faces) and on `testmaps/q2_lightmap_texel_boundary.map` (`ltfaceQ2.lightmapTexelBoundary`).
  The default is unchanged: choose the arithmetic of the engine that will load the map.

- A portal split no longer moves a whole strip of a wall to the wrong side of a nearly coplanar plane. `SplitNodePortals`
  and `BaseWindingForNode` clip with a 0.001 "on" epsilon; where a neighbouring cell's wall plane meets a portal at a
  small dihedral angle theta, everything within 0.001 / theta of the line they share (a strip about 1 unit wide at
  0.001 rad) was put on the side the rest of the winding lies on, so that strip's portal bounded a solid leaf instead of
  the room's air and its face was never drawn (collision and leaf contents were right). `ClipPortalWinding` re-clips at
  `NORMAL_EPSILON` only when the coarse clip put the whole winding on one side, and takes that verdict only for pieces
  that are not tiny and at least `EDGE_LENGTH_EPSILON` wide, so it makes no sliver the callers would drop. Measured on a
  Quake II AXIAL DEFORM corridor (an 0.8-unit undrawn strip on 4 cells, every release and upstream 2.0.0-alpha7/11) and
  on a synthetic bent wall (`testmapsQ2.bentWallPortalSplit`: 54 points undrawn before, 0 after). The tiny-portal rule
  itself is unchanged (see the crossing-fins limit below).
  The same epsilon also moved a split LINE: when it split a portal but one vertex was "on" only by the epsilon while lying
  well away from the planes' intersection (`EpsilonMovesSplitLine`), the split ran through that vertex and the triangle
  between it and the true intersection (74 units long, 0.37 wide on the Quake II AXIAL DEFORM 'organic' shell) went to
  the air in front of the next wall and was never drawn; there too the finer clip decides when both of its pieces are
  substantial (`testmapsQ2.curvedWallPortalSplitLine`).

- A portal the tiny-portal rule drops still draws its face. In this compiler a drawn face is a portal's winding
  (`FaceFromPortal`), and `MakeNodePortal` dropped a node portal with fewer than three edges longer than 0.2
  (`WindingIsTiny`), so the strip of a solid's face under such a portal was never drawn: on a SCULPT patch at
  tessellation 16 turned 45 degrees, two cap strips about 7 units long and 0.135 wide (2 of AUT's 7,366 sample points,
  every release up to 1.4524, Quake 1 and `-q2bsp` alike; collision and leaf contents were right). Such a portal, and
  the pieces `SplitNodePortals` lost when both were tiny, are now kept as **draw-only** portals
  (`KeepTinyPortalForFaces`): pushed down to the leaves, never linked into a node's portal list, read only by
  `MarkVisibleSides` and `MakeFaces`. The outside and area floods, VIS, the portal file and leaf bounds see the portals
  they saw before, so a hairline gap seals and fills exactly as it did (measured on the sculpt map: the same `.prt`
  bytes, nodes, leafs, brush sides, Quake II brushes and Quake 1 clip hulls; only faces differ). A tiny portal is kept
  only when the output can carry its face: three or more vertices after the 0.05 weld, some area, and wider than the
  T-junction pass's on-edge distance (`DEFAULT_ON_EPSILON`, 0.1) -- narrower, that pass threads one long edge's
  vertices into the other or into the next face and twists it (the 0.06 sides of a thin skin and of a water film:
  `testmapsQ1.leafGuardKeepsMaterial`, `sub002ObliqueSkin`). `testmapsQ2.sculptTinyNodePortalDrawn`,
  `testmapsQ1.sculptTinyNodePortalDrawn`; `testmapsQ1.hairlineCrackOpenPocketFilled` holds a 0.15 crack into a closed
  pocket (its crack is now air: see the thin-leaf item below).

- A collision hull no longer splits a node that lies wholly inside one brush. In hulls 1 and 2 every brush is plain
  SOLID, so such a node can only ever hold SOLID leaves, and `PruneNodes` folded them back into one; but `BuildTree_r`
  went on splitting it on every plane of every other brush it overlapped. A hollow pipe's thin wall pieces, expanded by
  16 or 32 units, overlap one another by tens of units: on an 806-brush Auto-Pigeon PIPES map hull 1 grew 4,115,875
  leaves before pruning (14,309 after), and `qbsp -forcegoodtree` ran past 1,800 s and 11.3 GB where EricW 0.18.1 takes
  8 s. `NodeInsideOneSolidBrush` (`tree_t::clip_hull`, set only for hulls 1 and up) makes such a node a leaf: that map in
  99 s and 0.54 GB, a 248-brush one 70 s to 6.4 s. The exported clipnodes differ in layout (the flood that marks
  void-touching sides sees larger leaves), not in what they hold: hulls 0, 1 and 2 read the same contents as before at
  66 million jittered points over three such maps. `testmapsQ1.clipHullInsideOneBrushIsOneLeaf`
  (`testmaps/q1_clip_hull_hollow_tube.map`: past 300 s before, 12 s after; asserted from `-loghulls` statistics).

- A face under a sliver leaf is drawn by its own brush. A leaf thinner than `PLANESIDE_EPSILON` between two nearly
  coplanar split planes cannot be split again, so it can keep a fragment of a brush from the next cell of a heightfield
  of facets and be solid, and the portal on it has no side of that leaf's brushes on it. `FindPortalSide` then textured
  it with the nearest-normal side of the wrong brush, and the face was emitted on that brush's plane: an Auto-Pigeon
  SURFACE DEFORM rock (res 16) lost one point in Quake 1 and Quake II, a SCULPT Detail export one in Quake II, drawn 0.027
  and 0.054 off its facet and with another brush's texture, on every release up to 1.4530. When neither leaf has a side
  on the portal, `FindNearerSideOneLeafAway` also asks the brushes one portal away from the solid leaf (the facet's own,
  behind the sliver), under the same 0.1 bound and facing the open side, and takes a side only when it lies nearer the
  portal than the one chosen by more than `PLANESIDE_EPSILON` (0.001): two sides closer together than that are one surface
  to the BSP, and choosing between them let rounding decide. Release 1.4532 compared them with a bare `<`, and on macOS
  arm64 (fused multiply-add) that moved the strip of `testmapsQ2.curvedWallPortalSplitLine` off its face; its release run
  therefore published no macOS arm64 archive, and 1.4532 is not the one to adopt. `testmapsQ1.sliverOwnerDrawn`, `testmapsQ2.sliverOwnerDrawn` and
  `testmapsQ1.sliverOwnerPerturbed` (`testmaps/q1_sliver_owner_heightfield.map` and its Quake II adapter: an authored,
  seeded 16 x 16 heightfield; moved, turned 15 and 45 degrees, and one vertex raised and lowered by 1/1024).

- A dead-end leaf thinner than the tiny-portal bound is no longer filled. Air joined to the rest only by portals the
  tiny rule drops was filled with no brush in it: a pulled pipe's bore has 0.3-tall ring strips recessed up to 0.019
  behind their neighbours' tilted faces, and splitting those faces' portals by the strip's plane left the strip-side piece
  0.15 wide, so `SplitNodePortals` folded the whole portal onto the solid side -- the wedge of air in front of the strip
  had no portal to the bore, the fill took it, and the strip was not drawn (5 of 6 undrawn points of AUT's
  `pmx.q1.p04.pull.5d.ny`, release 1.4530). Such a folded piece is now kept as a **fill-only** opening (never drawn,
  never linked), and both fills (`FillOutside`, `FillDetail`) keep a leaf open when it is unreached, not solid, thinner
  than 0.2 (`EDGE_LENGTH_EPSILON`), every portal of its own leads to a solid leaf, and a draw-only or fill-only opening
  leads to reached air (`KeepThinLeavesOpen`). Nothing is reached through it, so the leak test, VIS and the portal file
  are what they were; its faces are listed in the leaves it opens to as well, or no PVS would show them.
  `testmapsQ1.pipeThinWedgeDrawn` (`testmaps/q1_pipe_thin_wedge.map`, the crop of that map's stage S1). The 0.15 crack
  of `q1_hairline_crack_pocket.map` is such a leaf: it is air now, its walls drawn; the closed pocket under it is still
  filled (`testmapsQ1.hairlineCrackOpenPocketFilled`).

- A split plane is no longer chosen when it would leave a film of material out of a sliver. Two neighbouring bricks
  whose faces should be one surface can lie a few ten-thousandths apart and a hundred-thousandth of a radian off one
  another (planes A and B). Once a node is split by A, every brush A cut ends on A, within `PLANESIDE_EPSILON` of B;
  `SplitBrush` keeps each of those whole on the far side of B, so the wedge between A and B got none of them and was one
  EMPTY leaf, too thin to carve again (a cut across it is narrower than `SplitCapIsDegenerate` allows), running through
  solid and air alike. The outside flood went through it: an Auto-Pigeon re-bent corridor (NEW_381 seed 1017, 1,185
  brushes) leaked through a brush 6 units thick, with and without `-forcegoodtree`, on every release up to 1.4549
  (`huge winding` and `3 bogus brushes` in the same log come from other brushes and are not the cause, see the next
  item). `SplitLeavesBrushFilm` refuses such a plane in that node (a brush would be kept whole by less than
  `PLANESIDE_EPSILON`, and that reach is its side on an ancestor plane within sine 0.005 of the split); the node is split
  by its other planes, and A stands for both faces, the same thousandth-of-a-unit judgment `SplitBrush` makes about a
  brush's own surface. The log counts `split planes refused for a brush film`. Where no plane is refused the tree is the
  one it was. `testmapsQ1.nearCoplanarSplitKeepsMaterial` (`testmaps/q1_near_coplanar_film.map`, generated by the test's
  own `FilmMapText`: 1.4549 leaks through its floor in both tree modes), `nearCoplanarSplitNearbyScenes` (angles, gaps,
  moved, mirrored, turned), `nearCoplanarSplitRealGapStillLeaks`, `nearCoplanarSplitInvalidBrushRefused`.
- A brush's own face plane is never refused for a brush film (releases 1.4552 to 1.4587 did: ericw-tools#18). A convex
  brush with a side on the split plane lies wholly on one side of it; the 1.3e-6 its vertices showed past the plane was the
  arithmetic of an edge shared with the next facet, above the 1e-6 `FILM_MIN_REACH`, so a generated 32-sided pipe elbow's
  facet plane was refused, the node had no plane left, and `LeafNode` dropped the brush's fragment: authored solid compiled
  as air (0.55 deep on the first point found), the facet 49 % undrawn, exit 0, one `sides not found` warning. Release 1.4549
  keeps it and so does this. `testmapsQ1.pipeElbowFilmKeepsItsFaces` (`testmaps/q1_pipe_elbow_film.map`, the 11-brush
  reduction: every sampled point of every drawn face, from the map's planes alone, has solid behind it and a face of the BSP on
  it), `pipeElbowFullFacetIsDrawn` (`testmaps/q1_pipe_elbow_full.map`, the 272-brush elbow it came from: the two points AUT's
  `drawn_faces.py` reports lost) and `pipeElbowFilmControlsStayDrawn` (each of the five standing brushes taken away). Both
  tree modes. Reading the full map with `scripts/acceptance/buildability/drawn_faces.py` in the auto-pigeon-tools repository:
  1.4549 1446 of 1446 faces drawn, 1.4556 one hole, this build 1446 of 1446 (on the 11-brush reduction 1.4552, 1.4556,
  1.4582 and 1.4587 all lose the probe point).
- Faces of one brush that are one face no longer all lose their windings. An editor welding surfaces can write a face as
  several planes a few millionths of a radian and a few hundred-thousandths of a unit apart: distinct planes to the map
  loader, yet within `-epsilon` (0.0001) of one another over the face. `CreateBrushWindings` clipped each by the others,
  each lay "on" the others, and all were dropped, so the brush had no side there; its fragments were unbounded on that
  side, splitting them gave world-sized caps (`huge winding`) and halves rejected as bogus, and brushes were removed from
  a split. On an Auto-Pigeon re-bent corridor (NEW_381 seed 1184: a brick with five such faces; 9 bogus brushes, 3
  removed) the outside flood leaked through a brick 9 units thick, on every release up to 1.4549. Same-facing planes
  within sine 0.001 are now clipped last, when the winding is the face itself, and if it lies wholly on one of them the
  earlier side keeps the face; a face with no such neighbour is clipped exactly as before. The four NEW_381 maps whose
  leak crossed declared solid (seeds 1017, 1025, 1143 need the item above, 1184 this one) compile sealed, with no huge
  winding and no bogus brush; seed 1044, a real hairline opening, still leaks. `testmapsQ1.coincidentFacesKeepTheirBrush`
  (a pillar whose top is written three times: on 1.4549 the whole pillar is EMPTY; copies, tilts, offsets, mirrored,
  moved and turned, and two controls that were already right).
- A brush that `SplitBrush` would split is never handed whole to one side. `BoxOnPlaneSide` decides which brushes of a
  node go to one child unsplit, while the node volume itself is always cut by `SplitBrush`. Its axial test compared a
  coordinate with `dist - PLANESIDE_EPSILON`, and that sum rounds. For a wall fragment ending at z = 16 and a split at
  z = 16.001, it said "front only" (16 < 16 is false), while `SplitBrush` measured 16 - 16.001 = -0.0010000000000012
  and cut the volume. The 0.001-thick child between the two planes got the volume but none of the walls crossing it: an
  EMPTY film through solid. Two slabs exactly 0.001 apart in a sealed room (NEW_381D's witness) leaked through the room's
  wall at the slit's height, with and without `-forcegoodtree`, on every release up to 1.4552; 0.0009 and 0.00101
  sealed. The axial test now measures the box's extremes with the same `distance_to` arithmetic and the same `>=`
  boundary as `SplitBrush`. The non-axial test already agreed with it. Away from that last-bit boundary every answer is
  the one it was. `testmapsQ1.exactEpsilonSlitSeals` (`testmaps/q1_exact_epsilon_slit.map`, the witness byte for byte,
  also written by the test's own `SlitMapText`), `exactEpsilonSlitLadder` (0.0009 / 0.001 / 0.00101; the slit's normal
  along each axis, moved, mirrored, swapped, turned; both tree modes), `exactEpsilonSlitRealOpeningStillLeaks`.
- `vis` reads and floods a portal of up to **326** points; upstream stops at 64. N cell boundaries through one axis (a
  bent corridor, a half-annulus written from trigonometry alone) cut one portal into N + 1 points, so a legal fan of 64
  planes was refused with `LoadPrtFile: portal N has too many points`. The loader (`PRT_MAX_WINDING`) and the clipper
  (`MAX_WINDING`) now share one constant. 326 is 1.5 times the 217-point portal of the 216-cell bend, and it keeps
  `ClipStackWinding`'s per-point arrays inside one 4 KiB stack page (928 bytes at 64, 4,064 at 326, no stack probe). The
  per-level separator cache keeps upstream's 64 entries, so the recursive stack frame does not grow; a source with more
  edges is not cached and its separators are found again for each target. Every portal file whose portals fit in 64
  points gets the same PVS as before. `testmapsQ1.visFanPortalOver64Points` (`testmaps/q1_vis_fan_97_point_portal.map`:
  two stacked 96-wedge half-annuli, four 97-point portals, checked against straight sight lines through the room's
  air), `vis.portalPointLimit` (326 read, 327 refused by name).
- **One input and one `qbsp` give one `.bsp`, `func_detail_fence` maps included** (ERICW #15). A fence's faces are copied
  into a neighbouring leaf that can be seen through it, so that a leaf with no faces of its own still draws them. That
  pass rebuilt the leaf's marksurfaces through a `std::set<face_t *>`, which lists faces by heap address; the address
  differs from one run to the next, so the marksurfaces lump of `q1_detail_fence`, `q1_detail_fence2`,
  `q1_detail_fence2_onlyents`, `q1_hull1_content_types`, `q1_tjunc_matrix` and `qbspfeatures` came out in a different
  order on every run (six processes, six digests; no other lump, the same face set in every leaf). The leaf now keeps
  the faces it already had, in their order, and the fence's faces follow in the order the tree walk finds them. The face
  set of every leaf is the one it was, so what is drawn, lit and seen is the same; only the order inside a leaf's
  marksurfaces changes, once, for those six maps. Measured on independent processes: the same six maps and three
  fence-free controls, eight runs each, one digest each; also with `-bsp2`, `-2psb` and `-forcegoodtree`.
  `testmapsQ1.marksurfacesOrderIsStableDetailFence`, `marksurfacesOrderIsStableManyFences`,
  `marksurfacesOrderIsStableOtherFormatsAndTrees` and `marksurfacesOrderIsStableControl` compile each map several times
  in one process, with live allocations between the compiles that move the faces' addresses, and compare leaves and
  marksurfaces. To see it from outside: `for i in 1 2 3 4; do qbsp -noverbose -nopercent testmaps/q1_detail_fence.map
  /tmp/f$i.bsp; done; sha256sum /tmp/f?.bsp` prints one digest (several, on release 1.4556 and on this tree before the change).
- **A brush with no volume is refused by name** (ERICW #5). Two faces on one plane facing opposite ways leave a brush no
  thickness. The map parser dropped the second face as a duplicate, so `qbsp` received a brush open on that side and
  reported its unbounded windings instead (`invalid winding point`, `brush bounds out of range`). It now prints one
  warning naming the brush's line and the face, and compiles the brush into no hull and not into the `-wrbrushes` list.
  The exit status and the BSP's drawn and collision geometry are as before; a `_super_detail` entity still draws what
  sides it has, as before. A brush thicker than the plane tolerance (0.0001) is not affected
  (`testmapsQ1.zeroThicknessBrushIsRefusedByName`, with 0.002 and 1 unit controls). To see it:
  `qbsp -leaktest testmaps/q1_brushbsp_sub002_zero_thickness.map out.bsp` prints
  `brush refused: it has no volume` once and exits 0.

#### Known limits

- **A node whose every candidate plane is refused for a brush film becomes a leaf.** `SplitLeavesBrushFilm` refuses a plane
  that would leave a film of material out of a sliver, and `SelectSplitPlane` then tries the other planes; when it has no
  plane left the node is a leaf, and `LeafNode` drops a brush fragment whose middle lies outside its brush, thick or not.
  No map is known to do this (the 272-brush elbow of `q1_pipe_elbow_full.map` logs two refusals and every face is drawn),
  so there is no test; the refusal count in the log (`split planes refused for a brush film`) is the place to look
  when authored solid compiles as air with exit 0.

- **A portal over 326 points is refused, and stock `vis` refuses one over 64.** A fan of more than 325 planes through one
  axis still stops `vis` (`portal N has too many points (327 > 326)`). A map compiled by upstream ericw-tools or any
  other stock `vis` stops at 64 points, so a fan of 64 planes or more works only with this fork.

- **Air between two slabs closer than 0.2 units (`EDGE_LENGTH_EPSILON`) can read SOLID in hull 0.** The room seals and
  the slabs and walls are right, but the slit between them is not kept as air. Measured on NEW_381D's witness: exactly
  0.001 (after the item above), 0.0009 and 0.00101 all read SOLID mid-slit in hulls 0-2. NEW_381D also read a
  horizontal 0.0025 or 0.05 slit SOLID in hull 0 and the same slit stacked along y EMPTY. The slit tests assert the
  slabs, the walls and the room's air, and do not assert the slit.

- **A whole brush thinner than 0.001 units (`PLANESIDE_EPSILON`) is dropped.** It does not reach past its own far plane,
  so it is never cut out of its node, and `LeafNode`'s leaf-in-brush rule leaves it out: no material, and no solid in the
  map's air either. A room that only such a brush seals is reported as the leak it then is (`-leaktest` exit 1, no portal
  file). Measured: 0.00101 and up is compiled exactly, ordinary tree and `-forcegoodtree`; 0.00099 and 0.0005 are
  dropped (`testmapsQ1.sub002SplitTolerance`). The header comments of `testmaps/q1_brushbsp_sub002_free_fin.map` and
  `q1_brushbsp_sub002_plate_seals_window.map` describe what release 1.4513 did with them; the files are kept byte for
  byte so the same input can be put to an old archive and a new one.
- **A slit of air between two surfaces, open to the room only through a portal under 0.1 wide, is filled.** The crossing
  column (two fins thinner than 0.2 units crossing) used to be filled too and is repaired: it has no portal of its own, so
  nothing of it is ever drawn. A slit has two big faces against its walls, a thin leaf with portals of its own, and
  opening it would draw them, as it would for every gap between near-coincident brushes (applied to those, `q2_missing_faces.map`
  went from 2,080 faces to 9,800). `testmapsQ1.sub002HairlineVoid` asserts a gap closed on every side stays filled
  and records the open slit's reading.
- `-lmextents float32` follows the engine's float arithmetic, not its range limits, which no lightmap layout can satisfy:
  Yamagi Quake II 8.70's GL renderers start a face's texture-coordinate bounds at 999999 / -99999 (soft: INT_MAX /
  INT_MIN), so a face whose texture coordinates all lie past them is sized differently by its own renderers, and every
  renderer keeps the lightmap origin (`texturemins`) in a 16-bit short, which wraps once a texture coordinate passes
  +/-32767 (measured: an offset of 65536 gives origin 0). Keep texture offsets small; AUT's Quake II oracle reports such
  faces by name.
- **A brush whose two opposite faces coincide (zero thickness) is left out, not an error**: `qbsp` warns
  `brush refused: it has no volume`, the room around it compiles and exits 0, the air on both sides of its plane reads
  EMPTY in hulls 0, 1 and 2, and `-leaktest` answers as without it (`testmapsQ1.zeroThicknessBrushIsCarved`, axial and
  turned, both tree modes). A map that relied on such a brush to seal therefore reports a leak, not the brush. Releases
  1.4513 to 1.4535 and upstream 2.0.0-alpha11 segfaulted instead, in hull 1's `ChopBrushes` (exit 139, no BSP, a stale
  portal file left behind); the NEW_377 winding repairs (release 1.4556, the pinned one) removed that crash. The editor
  does not write such a brush. Other invalid brushes keep their earlier warnings (`no visible sides on brush`), and an
  open-sided brush in a turned map is still ERICW #13.
- With the default T-junction mode a drawn face can get a 0.03-unit spike (a vertex visited twice); upstream writes
  the same. On a finely tessellated patch it writes such slivers with a reversed or flat winding: 44 on
  `testmaps/q2_sculpt_tiny_node_portal.map` with release 1.4524, 45 with draw-only portals (one kept triangle 0.115 wide
  at its widest is narrower than 0.1 near its apex), and `CheckBsp` fails that map with `-tjunc none` too (5 windings
  whose first three points are collinear to its epsilon). The sculpt tests count both readings and bound them instead
  of asserting `CheckBsp`.
  Measured on `testmaps/q2_curved_wall_portal_split_line.map` (Linux, 1,774 faces without the pass, 1,889 with it): CheckBsp's
  three-point reading rejects 9 faces with `-tjunc none` (3 wound the wrong way as a whole, needle triangles under 0.11
  in area from near-coincident walls) and 63 with the default (32 reversed, 109 faces that visit a vertex twice, against
  10), so the T-junction pass is the producer of nearly all of them (`testmapsQ2.curvedWallDegenerateWindings`).
- **A face strip narrower than 0.1 units under a tiny portal is not drawn.** `KeepTinyPortalForFaces` keeps such a
  portal for its face only when the face is wider than the T-junction pass's on-edge distance; a 0.03 or 0.07 chamfer
  and the 0.06 sides of a thin skin stay undrawn, as in every earlier release. So does the sixth point of
  `pmx.q1.p04.pull.5d.ny` (a piece 0.074 wide), and the authored heightfields of `testmapsQ1.sliverOwnerDrawn` show the
  same gaps elsewhere (a face on the point's own plane ending 0.02-0.09 short of it), before and after the sliver repair.
- **A closed space behind a crack thinner than 0.2 is filled.** Only the crack's own dead-end leaf is kept open
  (`KeepThinLeavesOpen`); a larger space reached only through it is not reached, and is filled as before.
- **A brush with an open side in a map turned off the axes can collapse hull 0.** A box missing its top, turned with the
  rest of `q1_near_coplanar_film.map`'s scene, is warned about (`brush bounds out of range`) but leaves hull 0 two
  leaves, all solid, with `-leaktest` exit 0, on release 1.4549 as on this one. In an axial room the same box is
  refused cleanly (`testmapsQ1.nearCoplanarSplitInvalidBrushRefused`).

Everything below the Auto-Pigeon sections is upstream's own README.

### Downloads

Builds are on the [Releases page](https://github.com/auto-pigeon/ericw-tools/releases). Every push to `main`
that passes its gates publishes an **unsigned development prerelease** named `auto-pigeon-ericw-v1.<N>`,
where `<N>` is the number of commits in `main`.

| Target | Asset | Status |
| --- | --- | --- |
| Linux x86-64 | `auto-pigeon-ericw-tools-1.<N>-linux-amd64.zip` | required: no release without it |
| Windows x86-64 | `auto-pigeon-ericw-tools-1.<N>-windows-amd64.zip` | required: no release without it |
| Linux arm64 (aarch64) | `auto-pigeon-ericw-tools-1.<N>-linux-arm64.zip` | published only when it passed on a native arm64 runner; none yet |
| macOS Intel | `auto-pigeon-ericw-tools-1.<N>-macos-amd64.zip` | published only when it passed on a native Intel runner |
| macOS Apple silicon | `auto-pigeon-ericw-tools-1.<N>-macos-arm64.zip` | published only when it passed on a native arm64 runner (since 1.4505) |
| Source | `auto-pigeon-ericw-tools-1.<N>-source.tar.gz` | the commit with all submodules and the pinned GoogleTest |

The Linux arm64 build passes `-ffp-contract=off` (`build.py`, `platform_compile_options`): GCC fuses `a*b+c` into one rounded
operation by default on aarch64 and never does on the x86-64 baseline (ERICW #10). Compiled that way, 244 of 245 testmaps
rebuilt byte-for-byte as on amd64 (190 without), and none changed exit status, leak or BSP presence; the exception is the Quake II
lump-order churn of ERICW #17. That measurement ran the arm64 programs under QEMU; the first native run decides whether it holds.

There is no Windows arm64 build. A target missing from a release was not built or did not pass;
the release notes and `release-manifest.json` say which and why. Each release also carries `SHA256SUMS`.

Each ZIP unpacks to one folder:

```text
auto-pigeon-ericw-tools-1.<N>-<target>/
  bin/            qbsp vis light bspinfo bsputil maputil, with the Embree, oneTBB and (Windows) Visual C++
                  runtime libraries they load
  licenses/       the GPL texts and every shipped library's notices
  README.md       requirements and usage for that target
  build-info.json commit, upstream base, compiler, options, dependency versions and digests
  MANIFEST.json   every file with its size, mode and SHA-256
```

Requirements, measured per build and written into that archive's `README.md` and `build-info.json`:
Linux (x86-64 and arm64) needs the glibc and libstdc++ of Ubuntu 22.04 or newer; Windows needs 64-bit Windows 10 or newer and
nothing installed; macOS states its minimum version from the shipped files. Nothing is installed system-wide
and nothing downloads or updates itself.

### Verify, unpack, run

Linux and macOS (`shasum -a 256 -c` on macOS):

```sh
cd "$HOME/Downloads"
sha256sum -c SHA256SUMS --ignore-missing
mkdir -p "$HOME/tools" && unzip auto-pigeon-ericw-tools-1.<N>-linux-amd64.zip -d "$HOME/tools"
T="$HOME/tools/auto-pigeon-ericw-tools-1.<N>-linux-amd64/bin"
"$T/qbsp" "$HOME/my maps/room.map"       # writes room.bsp and room.prt beside the map
"$T/vis" "$HOME/my maps/room.bsp"        # full VIS; -fast is the quick, lower-quality mode
"$T/light" "$HOME/my maps/room.bsp"
"$T/qbsp" -leaktest "$HOME/my maps/room.map"   # exit status 1 and a .pts file when the map leaks
```

Windows (PowerShell):

```powershell
cd "$env:USERPROFILE\Downloads"
(Get-FileHash .\auto-pigeon-ericw-tools-1.<N>-windows-amd64.zip -Algorithm SHA256).Hash.ToLower()   # compare with SHA256SUMS
Expand-Archive .\auto-pigeon-ericw-tools-1.<N>-windows-amd64.zip -DestinationPath "C:\Tools"
$T = "C:\Tools\auto-pigeon-ericw-tools-1.<N>-windows-amd64\bin"
& "$T\qbsp.exe" "C:\My Maps\room.map"
& "$T\vis.exe" "C:\My Maps\room.bsp"
& "$T\light.exe" "C:\My Maps\room.bsp"
```

Without `-leaktest`, `qbsp` exits 0 on a leaking map; the leak is the `.pts` file and the missing `.prt`.
Every program prints `ericw-tools <upstream version>+auto-pigeon.1.<N>` in its first lines. A SHA-256 shows
the download is intact; these builds are not signed.

- A tiny piece folded into the other child of a portal split no longer joins leaves that do not touch. `SplitNodePortals`
  folds a piece `WindingIsTiny` calls tiny: the whole portal, uncut, goes to the child with the substantial piece, which
  then covers the piece for the faces. `WindingIsTiny` counts edges, so a needle 271 units long and 0.12 wide at its base
  has two long edges and counts as tiny, and the child holds a portal reaching 271 units past its own volume. When the far
  end of that portal is split off on the other side, the piece joins two leaves with solid between them, and the outside
  fill walks across it: a sealed corridor of BEND pieces read as a hull 1 leak through walls no edit had touched
  (`beta1.coarse4` at 1.4535 and 1.4536, a route of 1,488 points; hull 0 was sealed, and an edit elsewhere had only changed the split
  tree). The fold stays exactly as it was, but `buildportal_t::folds` remembers the plane such a piece was folded across, and a
  piece later split off wholly past that plane is marked `past_fold`. It stays an ordinary portal in every other way and only
  the fills refuse it, so faces, VIS and the portal file are what they were. Keeping such a piece draw-only instead moved one
  sliver past the sculpt tests' bound on Windows and macOS arm64. `testmapsQ1.foldedNeedleDoesNotJoinLeaves` (`testmaps/q1_folded_needle_corridor.map`, 310 brushes
  reduced from that map; with its west plug removed the same map must still leak), and
  `testmapsQ1.foldedNeedleAuthoredCorridors`: two corridors made only by the kernel that 1.4536 read as leaks in hull 2 and
  hull 1, found by AUT's optional `run-bend-chain-sweep.sh`.

- A brush side reaching past the world extent no longer crashes `qbsp`. `CreateBrushWindings` dropped such a winding inside the
  loop walking it, then moved from the empty optional, so the side kept freed points and the crash came later, in
  `SplitBrush`'s allocator (upstream has the same code). The side is now dropped with its warning and nothing else changes.
  Windings use TBB's allocator, so AddressSanitizer does not see this. `testmapsQ1.brushPastWorldExtent`.

### Use in the Auto-Pigeon Companion

The Companion runs compilers you installed; it does not download or bundle these. Keep each release in
its own folder and give it its own profile; do not overwrite one toolchain with another.

1. Unpack the ZIP for your system to a folder of its own, as above.
2. In the Companion open **Profiles → New profile**, choose **A build tool**, and describe the tool with the
   programs `bin/qbsp`, `bin/vis`, `bin/light`, `bin/bspinfo` and `bin/bsputil` (*File inside its folder*). Starting
   from the built-in ericw-tools profile keeps its actions and options; give the capabilities names of their own
   so the new tool sits beside the built-in one. Install it and approve it.
3. On its Configure page, under *Where these programs are on this machine*, enter the unpacked
   `auto-pigeon-ericw-tools-1.<N>-<target>` folder and press **Use this folder**.
4. Add a build pipeline whose stages name that tool, approve it, and pick it in **Build**.

The programs find their libraries beside themselves, so the Companion needs no library path.

### How a release is made, and rebuilding one

`.github/workflows/auto-pigeon-release.yml` is the only build and release path. It freezes the commit and
version once, builds each target natively and runs one named regression with a 60-second deadline.
It packages each target, then smoke-checks the extracted archive on a fresh native runner: digests,
manifest, architecture, runtime libraries, entry points, a tiny sealed room through QBSP/VIS/LIGHT,
and a deliberately leaking room. Source is archived without a second CI rebuild.
Only archives that passed those smoke checks are published, by one job, once; a rerun never replaces a
published file. Linux, Windows and the source archive are required: if one of them failed, was cancelled
or did not run, nothing is published. Linux arm64 and the macOS targets are optional and run as their own chain: one that
fails or is cancelled, including a job GitHub could not give a runner, does not stop the other targets. It
is left out of the release and named in the release notes and in `release-manifest.json`. Cancelling the
workflow publishes nothing. Reports and release notes label smoke coverage explicitly. Full GoogleTest suites,
AddressSanitizer, broad geometry acceptance and source-archive rebuild qualification run locally by
the agent before wrap-up, under [the testing policy](ci/auto-pigeon/TESTING.md). CI does not repeat them;
a native smoke check does not replace native full-suite coverage when the change needs it.
Pull requests run the same validation with a read-only token and publish nothing.

The steps are plain Python (3.8+, standard library) and run the same way on a workstation:

```sh
git clone --recurse-submodules https://github.com/auto-pigeon/ericw-tools.git && cd ericw-tools
python3 ci/auto-pigeon/selftest.py
python3 ci/auto-pigeon/plan.py --sha HEAD --out ../plan.json
python3 ci/auto-pigeon/fetch_deps.py --platform linux-amd64 --dest ../deps
python3 ci/auto-pigeon/build.py --platform linux-amd64 --deps ../deps --build-dir ../build --plan ../plan.json --report ../build-report.json
python3 ci/auto-pigeon/package.py --platform linux-amd64 --deps ../deps --build-report ../build-report.json --plan ../plan.json --out ../dist
python3 ci/auto-pigeon/accept.py --platform linux-amd64 --archive ../dist/auto-pigeon-ericw-tools-1.<N>-linux-amd64.zip \
    --package-json ../dist/auto-pigeon-ericw-tools-1.<N>-linux-amd64.package.json --plan ../plan.json \
    --work "../acceptance work" --report ../acceptance.json
```

`ci/auto-pigeon/deps.lock.json` pins Embree 4.4.0 and oneTBB 2021.11.0 by URL and SHA-256. Where a library has no
binary package for a target (oneTBB on Apple silicon, both on Linux arm64), `fetch_deps.py` builds it from the pinned
source commit with the options in that file; on Linux arm64 that needs `git`, `cmake` and a C++ compiler and takes
several minutes. The same commands build that target on an aarch64 host with `--platform linux-arm64`. The source archive
of a release rebuilds without Git history; see `AUTO-PIGEON-SOURCE.md` inside it. The compiled program bytes
are not claimed to be reproducible.

### A native session of a published archive (Linux arm64, Windows, macOS)

`ci/auto-pigeon/native_session.py` asks `accept.py`'s eleven questions of an archive somebody downloaded, on the machine that
will use it, then compiles each client map the operator brings twice: unchanged, which must seal, and with one point
entity placed outside its bounding box, which must leak. The report keeps a label, a SHA-256 and a verdict per map and none of
the map; the compiler logs stay under `--out`, on that host. The archive must be this host's own operating system and CPU:
a QEMU or Rosetta run is refused as it is in `accept.py`.

```sh
sha256sum -c SHA256SUMS --ignore-missing     # the release's own checksums first
python3 ci/auto-pigeon/native_session.py --archive auto-pigeon-ericw-tools-1.<N>-linux-arm64.zip \
    --expect-sha256 <the digest you hold> --sha256sums SHA256SUMS --release-manifest release-manifest.json \
    --out /mnt/scratch/ericw-session --client-map mymap=/path/to/authorized.map --client-path /path/to/wads
```

Exit status 0 means every row passed; `--out/report.json` says which did not. `--smoke` runs the seven bounded rows only.

### Witnessing a published release

A native test proves a source commit; `ci/auto-pigeon/witness_release.py` proves what an adopter downloads. It
fetches a release's `SHA256SUMS`, `release-manifest.json` and Linux archive, checks the archive against both
`SHA256SUMS` and the digest you already hold, checks that the manifest, the archive's own `MANIFEST.json` and the
`qbsp` banner name the commit you expect, then compiles generated maps with that release's `qbsp`: a brush with no
volume (refused by name on a `guarded` release, never on an `unguarded` one), thin brushes (0.002 to 0.15 units)
and a 1-unit brush as controls that must stay solid in hulls 0, 1 and 2, and `func_wall` models of the same
thicknesses. With `--q2-compare` it compares two releases' Quake II output for the two maps whose bytes follow
memory addresses (#17) by value, and says whether the bytes or only their order differ. A crash is recorded as a
failed case and never retried. The base URL is an argument, not a default.

```sh
python3 ci/auto-pigeon/witness_release.py --work ../witness \
    --base-url https://github.com/auto-pigeon/ericw-tools/releases/download \
    --release 1.4578,<archive sha256>,<commit>,unguarded \
    --release 1.4582,<archive sha256>,<commit>,guarded \
    --q2-compare 1.4578,1.4582 --report ../witness.json    # exit 0 only when every enforced expectation held
```

---

## ericw-tools
 - Website:         http://ericwa.github.io/ericw-tools
 - Documentation:
   - 2.0.0-alpha: https://ericw-tools.readthedocs.io
   - 0.18: [qbsp](https://ericwa.github.io/ericw-tools/doc/qbsp.html), [vis](https://ericwa.github.io/ericw-tools/doc/vis.html), [light](https://ericwa.github.io/ericw-tools/doc/light.html), [bspinfo](https://ericwa.github.io/ericw-tools/doc/bspinfo.html), [bsputil](https://ericwa.github.io/ericw-tools/doc/bsputil.html)
 - Maintainer:      Eric Wasylishen (AKA ericw)
 - Email:           ewasylishen@gmail.com

### Original tyurtils:

 - Website: http://disenchant.net
 - Author:  Kevin Shanahan (AKA Tyrann)
 - Email:   tyrann@disenchant.net

## About

ericw-tools is a branch of Tyrann's quake 1 tools, focused on
adding lighting features, mostly borrowed from q3map2. There are a few
bugfixes for qbsp as well. Original readme follows:

A collection of command line utilities for building Quake levels and working
with various Quake file formats. I need to work on the documentation a bit
more, but below are some brief descriptions of the tools.

Included utilities:

 - qbsp    - Used for turning a .map file into a playable .bsp file.

 - light   - Used for lighting a level after the bsp stage. This util was previously known as TyrLite

 - vis     - Creates the potentially visible set (PVS) for a bsp.

 - bspinfo - Print stats about the data contained in a bsp file.

 - bsputil - Simple tool for manipulation of bsp file data

See the doc/ directory for more detailed descriptions of the various
tools capabilities.  See changelog.md for a brief overview of recent
changes or https://github.com/ericwa/ericw-tools for the full changelog and
source code.

## Compiling

Required dependencies:
- [Embree 4](https://github.com/RenderKit/embree)
- [oneTBB](https://github.com/uxlfoundation/oneTBB)

Optional dependencies:
- Python, Sphinx (for building manuals)
- Qt 6 (for `lightpreview` GUI)

Bundled dependencies:
- [fmt](https://github.com/fmtlib/fmt)
- [jsoncpp](https://github.com/open-source-parsers/jsoncpp)
- [nanobench](https://github.com/martinus/nanobench)
- [pareto](https://github.com/alandefreitas/pareto)
- [GoogleTest](https://github.com/google/googletest)
- [stb_image](https://github.com/nothings/stb/blob/master/stb_image.h)
- [stb_image_write](https://github.com/nothings/stb/blob/master/stb_image_write.h)

### Ubuntu 24.04

NOTE: Builds using Ubuntu's embree packages produce a significantly slower `light` (i.e. over twice as slow) than ones released on Embree's GitHub. See `build-linux-64.sh` for a better method. 

```bash
sudo apt update
sudo apt install libembree-dev libtbb-dev cmake build-essential g++ qt6-base-dev
git clone --recursive https://github.com/ericwa/ericw-tools
cd ericw-tools
mkdir build
cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j 8

# run tests
./tests/tests

# print qbsp help
./qbsp/qbsp --help

# launch lightpreview gui
./lightpreview/lightpreview
```

### Windows, obtaining required dependencies via vcpkg

Open a `cmd` window. First, obtain vcpkg and build the dependencies:

```bat
git clone https://github.com/microsoft/vcpkg
cd vcpkg
.\bootstrap-vcpkg.bat
.\vcpkg.exe install embree tbb
cd ..
```

Next, clone the ericw-tools git repository + submodules:

```bat
git clone --recursive https://github.com/ericwa/ericw-tools
```

Open the `ericw-tools` folder in VS2022 (or higher) as a CMake project.

Go to "Project -> CMake Settings". Under "CMake Toolchain File", press the "..." button and browse to `vcpkg\scripts\buildsystems\vcpkg.cmake`. Then press "Save" to save your CMakeSettings.json.

Once CMake finishes, you should be able to select e.g. `qbsp.exe (qbsp\qbsp.exe)` in the "Select Startup Item" dropdown in the toolbar. (I had to restart VS).

#### IDE Tips - CLion

- Modify the "Google Test" run/debug configuration template to have `--gtest_catch_exceptions=0`, otherwise the  
  debugger doesn't stop on exceptions (segfaults etc.)

  (see: https://youtrack.jetbrains.com/issue/CPP-29559/Clion-LLDB-does-not-break-on-SEH-exceptions-within-GTest)

### macOS 10.15+

```
brew install embree tbb qt@6 cmake
python3 -m pip install sphinx_rtd_theme
git clone --recursive https://github.com/ericwa/ericw-tools
cd ericw-tools
mkdir build
cd build
cmake .. -DCMAKE_PREFIX_PATH="$(brew --prefix embree);$(brew --prefix tbb)" -DCMAKE_BUILD_TYPE=Release
make
```

## Credits

- Kevin Shanahan (AKA Tyrann) for the original [tyrutils](http://disenchant.net/utils)
- id Software (original release of these tools is at https://github.com/id-Software/quake-tools) 
- rebb (ambient occlusion, qbsp improvements)
- q3map2 authors (AO, sunlight2, penumbra, deviance are from [q3map2](https://github.com/TTimo/GtkRadiant/tree/master/tools/quake3/q3map2))
- Spike (hexen 2 support, phong shading, various features)
- MH (surface lights based on MHColour)
- mfx, sock, Lunaran (testing)
- Thanks to users at [func_msgboard](http://www.celephais.net/board/forum.php) for feedback and testing

## License

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA

Builds using Embree are licensed under GPLv3+ for compatibility with the
Apache license.

