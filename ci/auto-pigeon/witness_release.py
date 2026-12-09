#!/usr/bin/env python3
"""Witness what a PUBLISHED release does: release -> compiler digest -> named refusal -> controls.

NEW_1055 (ERICW #5). The native test (`testmapsQ1.zeroThicknessBrushIsRefusedByName`) proves a source
commit. This script proves the other end: that the archive an adopter downloads carries it. It

  1. downloads a release's `SHA256SUMS`, `release-manifest.json` and linux-amd64 archive from `--base-url`,
     and checks the archive against `SHA256SUMS`, against the digest the caller already holds, and the
     manifest's commit, the archive's own MANIFEST.json and the qbsp banner against the expected commit;
  2. compiles generated maps with that release's `qbsp`: a brush with no volume (must be refused by name,
     once, with its line, on a release that carries the guard; never on one that does not), thin brushes
     (0.002 .. 0.15) and a normal one (1 unit) as controls that must stay solid in hulls 0, 1 and 2, and
     brush models (`func_wall`) of the same kind of thickness;
  3. optionally compares two releases' Quake II output BY VALUE for the maps whose bytes churn with the
     memory addresses behind ericw-tools#17 (planes, brushes, brushsides and leafbrushes lump order), and
     says so when the bytes differ and the value is the same.

A crash is a finding, not something to retry: it is recorded and the case fails. No input here is one
that is known to crash a release. Only the standard library, and `bspread.py` beside it.

    python3 ci/auto-pigeon/witness_release.py --base-url URL/download --work DIR \\
        --release 1.4582,<archive sha256>,<commit>,guarded --release 1.4578,<sha256>,,unguarded \\
        --q2-compare 1.4578,1.4582

Exit status 0 only when every enforced expectation held.
"""

import argparse
import hashlib
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path.insert(0, str(HERE))
from bspread import Bsp  # noqa: E402  (this repository's own reader)

REFUSAL = "brush refused: it has no volume"
WINDING_WARNINGS = ("invalid winding point", "brush bounds out of range")
EMPTY, SOLID = -1, -2
Q2_MAPS = ("q2_chop_order_1.map", "q2_phong_doesnt_cross_contents.map")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def download(url, dest):
    with urllib.request.urlopen(url, timeout=120) as response, open(dest, "wb") as out:
        while True:
            chunk = response.read(1 << 20)
            if not chunk:
                break
            out.write(chunk)


# ---------------------------------------------------------------------------------- the release itself

def fetch_release(base_url, version, archive_sha256, commit, work):
    """Download, verify and unpack one linux-amd64 release; return its record (failures listed, not raised)."""
    tag = "auto-pigeon-ericw-v" + version
    asset = "auto-pigeon-ericw-tools-%s-linux-amd64.zip" % version
    folder = work / ("release-" + version)
    folder.mkdir(parents=True, exist_ok=True)
    failures = []
    for name in ("SHA256SUMS", "release-manifest.json", asset):
        download("%s/%s/%s" % (base_url.rstrip("/"), tag, name), folder / name)
    sums = {}
    for line in (folder / "SHA256SUMS").read_text().splitlines():
        parts = line.split()
        if len(parts) == 2:
            sums[parts[1].lstrip("*")] = parts[0]
    actual = sha256_file(folder / asset)
    record = {"version": version, "tag": tag, "asset": asset, "archive_sha256": actual}
    if sums.get(asset) != actual:
        failures.append("archive digest %s is not the one in SHA256SUMS (%s)" % (actual, sums.get(asset)))
    if archive_sha256 and archive_sha256 != actual:
        failures.append("archive digest %s is not the expected %s" % (actual, archive_sha256))
    manifest_name = "release-manifest.json"
    if sums.get(manifest_name) != sha256_file(folder / manifest_name):
        failures.append("release-manifest.json does not match SHA256SUMS")
    manifest = json.loads((folder / manifest_name).read_text())
    record["manifest_commit"] = manifest.get("commit")
    record["manifest_version_banner"] = manifest.get("version_banner")
    record["manifest_target_status"] = manifest.get("targets", {}).get("linux-amd64", {}).get("status")
    if manifest.get("version") != version or manifest.get("tag") != tag:
        failures.append("the manifest names another release: %s %s" % (manifest.get("version"), manifest.get("tag")))
    if commit and manifest.get("commit") != commit:
        failures.append("manifest commit %s is not the expected %s" % (manifest.get("commit"), commit))

    root = folder / "unpacked"
    with zipfile.ZipFile(folder / asset) as z:
        for member in z.namelist():
            target = (root / member).resolve()
            if root.resolve() not in target.parents and target != root.resolve():
                failures.append("archive member escapes the destination: %s" % member)
                record["failures"] = failures
                return record
        z.extractall(root)
        for info in z.infolist():
            mode = (info.external_attr >> 16) & 0o777
            if mode:
                os.chmod(root / info.filename, mode)
    inner = root / asset[:-len(".zip")]
    own = json.loads((inner / "MANIFEST.json").read_text())
    record["archive_commit"] = own.get("commit")
    if commit and own.get("commit") != commit:
        failures.append("the archive's MANIFEST.json commit is %s, not %s" % (own.get("commit"), commit))
    listed = {f["path"]: f["sha256"] for f in own.get("files", [])}
    bad = [p for p, digest in listed.items() if sha256_file(inner / p) != digest]
    if bad:
        failures.append("files that differ from the archive's own MANIFEST.json: %s" % bad)
    qbsp = inner / "bin" / "qbsp"
    record["qbsp_sha256"] = sha256_file(qbsp)
    record["qbsp_matches_archive_manifest"] = listed.get("bin/qbsp") == record["qbsp_sha256"]
    record["tool_sha256"] = {n: sha256_file(inner / "bin" / n) for n in ("qbsp", "vis", "light")}
    banner = subprocess.run([str(qbsp), "-help"], capture_output=True, text=True, timeout=60)
    shown = (banner.stdout + banner.stderr).splitlines()
    first = shown[0] if shown else ""
    record["qbsp_banner"] = first
    if commit and commit[:8] not in first:
        failures.append("the qbsp banner does not name commit %s: %r" % (commit[:8], first))
    if version not in first:
        failures.append("the qbsp banner does not name version %s: %r" % (version, first))
    record["qbsp"] = str(qbsp)
    record["failures"] = failures
    return record


# --------------------------------------------------------------------------------------- map generation

def box(lo, hi, texture="bolt9"):
    return (texture, [((1, 0, 0), hi[0]), ((-1, 0, 0), -lo[0]), ((0, 1, 0), hi[1]), ((0, -1, 0), -lo[1]),
                      ((0, 0, 1), hi[2]), ((0, 0, -1), -lo[2])])


class Xform:
    def __init__(self, yaw=0.0, offset=(0.0, 0.0, 0.0)):
        self.yaw, self.offset = yaw, offset

    def turn(self, v):
        a = self.yaw * math.pi / 180.0
        return (v[0] * math.cos(a) - v[1] * math.sin(a), v[0] * math.sin(a) + v[1] * math.cos(a), v[2])

    def point(self, p):
        t = self.turn(p)
        return (t[0] + self.offset[0], t[1] + self.offset[1], t[2] + self.offset[2])


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def unit(v):
    n = math.sqrt(sum(c * c for c in v))
    return tuple(c / n for c in v)


def brush_text(b, xform):
    texture, planes = b
    text = "{\n"
    for normal, dist in planes:
        n = unit(normal)
        length = math.sqrt(sum(c * c for c in normal))
        o = xform.point(tuple(c * (dist / length) for c in n))
        a = (0, 0, 1) if abs(n[2]) < 0.9 else (1, 0, 0)
        u = unit(cross(n, a))
        v = cross(n, u)
        tu, tv = xform.turn(u), xform.turn(v)
        p0 = tuple(o[i] + tu[i] * 64.0 for i in range(3))
        p2 = tuple(o[i] + tv[i] * 64.0 for i in range(3))
        text += "( %.10f %.10f %.10f ) ( %.10f %.10f %.10f ) ( %.10f %.10f %.10f ) %s 0 0 0 1 1\n" % (
            p0 + o + p2 + (texture,))
    return text + "}\n"


def map_text(world_extra, model_brushes, xform, wad):
    """The room of tests/test_qbsp.cc's Sub002MapText: six brushes, `world_extra`, a start, a light, one model."""
    room = [box((-272, -272, -16), (272, 272, 0)), box((-272, -272, 256), (272, 272, 272)),
            box((-272, -272, -16), (-256, 272, 272)), box((-272, -272, -16), (272, -256, 272)),
            box((-272, 256, -16), (272, 272, 272)), box((256, -272, -16), (272, 272, 272))]
    text = "// Game: Quake\n// Format: Standard\n{\n\"classname\" \"worldspawn\"\n\"wad\" \"%s\"\n" % wad
    for b in room + world_extra:
        text += brush_text(b, xform)
    start, light = xform.point((-200, -200, 40)), xform.point((-200, -200, 200))
    text += "}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"%s %s %s\"\n}\n" % start
    text += "{\n\"classname\" \"light\"\n\"origin\" \"%s %s %s\"\n\"light\" \"300\"\n}\n" % light
    if model_brushes:
        text += "{\n\"classname\" \"func_wall\"\n"
        for b in model_brushes:
            text += brush_text(b, xform)
        text += "}\n"
    return text


# ----------------------------------------------------------------------------------------------- compiling

def run_qbsp(qbsp, args, map_path, bsp_path):
    command = [qbsp, *args, str(map_path), str(bsp_path)]
    try:
        done = subprocess.run(command, capture_output=True, text=True, timeout=300, cwd=str(map_path.parent))
        status, out = done.returncode, done.stdout + done.stderr
    except subprocess.TimeoutExpired:
        status, out = "timeout", ""
    log = map_path.with_suffix(".log")
    # qbsp writes the same lines to stdout and to the log beside the map: read one, as the native tests do
    return status, (log.read_text(errors="replace") if log.exists() else out)


def refusal_cases(record, guarded, work):
    """Compile the refusal case and the controls; return (rows, failures)."""
    qbsp = record["qbsp"]
    wad = (REPO / "testmaps" / "deprecated" / "free_wad.wad").as_posix()
    rows, failures = [], []
    frames = (("axial", Xform()), ("turned", Xform(30.0, (40.5, -17.25, 8.0))))
    modes = (("ordinary", ["-leaktest"]), ("forcegoodtree", ["-leaktest", "-forcegoodtree"]))
    kinds = (("world", 0.0), ("world", 0.002), ("world", 0.012), ("world", 0.15), ("world", 1.0),
             ("model", 0.012), ("model", 0.15), ("model", 1.0), ("model", 16.0))
    case_dir = work / ("cases-" + record["version"])
    n = 0
    for frame, xform in frames:
        for mode, args in modes:
            for kind, thickness in kinds:
                n += 1
                d = case_dir / ("%02d-%s-%s-%s-%g" % (n, frame, mode, kind, thickness))
                d.mkdir(parents=True, exist_ok=True)
                piece = box((0, -64, 64), (thickness, 64, 160))
                mp, bp = d / "case.map", d / "case.bsp"
                mp.write_text(map_text([piece] if kind == "world" else [], [piece] if kind == "model" else [], xform, wad))
                status, log = run_qbsp(qbsp, args + ["-wrbrushes"], mp, bp)
                zero = kind == "world" and thickness == 0.0
                row = {"frame": frame, "tree": mode, "kind": kind, "thickness": thickness, "exit": status,
                       "refusals": log.count(REFUSAL),
                       "winding_warnings": sum(log.count(w) for w in WINDING_WARNINGS),
                       "duplicate_plane_warnings": log.count("Brush with duplicate plane"),
                       "line_named": ("[line 55]: " + REFUSAL) in log,
                       "bsp_sha256": sha256_file(bp) if bp.exists() else None}
                label = "%s %s %s %g" % (frame, mode, kind, thickness)
                if status != 0:
                    failures.append("%s: qbsp exit %s" % (label, status))
                    rows.append(row)
                    continue
                if not bp.with_suffix(".prt").exists():
                    failures.append("%s: no portal file (the room leaked)" % label)
                want = 1 if (zero and guarded) else 0
                if row["refusals"] != want:
                    failures.append("%s: %d refusal line(s), expected %d" % (label, row["refusals"], want))
                if zero and guarded and not row["line_named"]:
                    failures.append("%s: the refusal does not name line 55" % label)
                if (guarded or not zero) and row["winding_warnings"]:
                    failures.append("%s: %d winding warning(s)" % (label, row["winding_warnings"]))
                bsp = Bsp(bp)
                middle = xform.point((thickness / 2, 0, 112))
                probes = []
                for hull in (0, 1, 2):
                    if kind == "model":
                        expect, got = SOLID, bsp.contents(hull, middle, model=1)
                    else:
                        expect, got = (EMPTY if zero else SOLID), bsp.contents(hull, middle)
                    probes.append(got)
                    if got != expect:
                        failures.append("%s: hull %d contents %s, expected %s" % (label, hull, got, expect))
                row["middle_contents"] = probes
                rows.append(row)
    return rows, failures


# ------------------------------------------------------------------ brushes only: no point entity (AUP #34)

def bare_map(brushes, wad):
    text = "// Game: Quake\n// Format: Standard\n{\n\"classname\" \"worldspawn\"\n\"wad\" \"%s\"\n" % wad
    for b in brushes:
        text += brush_text(b, Xform())
    return text + "}\n"


def no_point_cases(record, work):
    """Maps with worldspawn and brushes and NO point entity, as a BSP model or prefab core is authored.

    The Companion refuses these before it starts a compiler; `companion job run` still compiles them on purpose.
    This is what the compiler itself does with them: it must exit 0 and write a BSP, with the profile's
    -forcegoodtree and without. Every input is a shape the pinned releases already compile; none is one that
    is known to crash a release (the old crash was 0.18.1's)."""
    wad = (REPO / "testmaps" / "deprecated" / "free_wad.wad").as_posix()
    walls = [box((-272, -272, -16), (272, 272, 0)), box((-272, -272, 256), (272, 272, 272)),
             box((-272, -272, -16), (-256, 272, 272)), box((-272, -272, -16), (272, -256, 272)),
             box((-272, 256, -16), (272, 272, 272)), box((256, -272, -16), (272, 272, 272))]
    shapes = (("sealed-walls", walls),
              ("walls-with-a-gap", walls[:5] + [box((256, -272, -16), (272, 100, 272))]),
              ("four-floating-boxes", [box((-200 + 120 * i, -40, 40), (-160 + 120 * i, 0, 80)) for i in range(4)]))
    rows, failures = [], []
    for name, brushes in shapes:
        for mode, args in (("profile", ["-forcegoodtree"]), ("ordinary", [])):
            d = work / ("nopoint-%s" % record["version"]) / ("%s-%s" % (name, mode))
            d.mkdir(parents=True, exist_ok=True)
            mp, bp = d / "case.map", d / "case.bsp"
            mp.write_text(bare_map(brushes, wad))
            status, log = run_qbsp(record["qbsp"], args, mp, bp)
            row = {"shape": name, "tree": mode, "exit": status, "bsp_written": bp.exists(),
                   "says_no_entities": "No entities in empty space" in log,
                   "bsp_sha256": sha256_file(bp) if bp.exists() else None}
            if status != 0 or not bp.exists():
                failures.append("no point entity, %s %s: qbsp exit %s, bsp written %s" % (name, mode, status, bp.exists()))
            rows.append(row)
    return rows, failures


# ---------------------------------------------------------------------------------- Q2, compared by value

def canonical_q2(path):
    """A digest of what a Quake II BSP says, with every lump index replaced by the value it points at."""
    sys.setrecursionlimit(100000)
    data = Path(path).read_bytes()
    ident, version = struct.unpack_from("<4si", data, 0)
    if ident != b"IBSP" or version != 38:
        raise ValueError("not a Quake II BSP")
    lumps = [struct.unpack_from("<ii", data, 8 + 8 * i) for i in range(19)]

    def lump(i, size):
        offset, length = lumps[i]
        return [data[offset + k * size: offset + (k + 1) * size] for k in range(length // size)]

    planes = [struct.unpack("<4f", r[:16]) for r in lump(1, 20)]
    verts = [struct.unpack("<3f", r) for r in lump(2, 12)]
    texinfo = [r[:72] for r in lump(5, 76)]  # the 4 bytes after are the animation chain's INDEX
    edges = [struct.unpack("<2H", r) for r in lump(11, 4)]
    surfedges = [struct.unpack("<i", r)[0] for r in lump(12, 4)]
    faces = []
    for r in lump(6, 20):
        planenum, side, firstedge, numedges, ti = struct.unpack("<HhiHh", r[:12])
        pts = []
        for k in range(numedges):
            e = surfedges[firstedge + k]
            pts.append(verts[edges[e][0]] if e >= 0 else verts[edges[-e][1]])
        faces.append((planes[planenum], side, texinfo[ti] if ti >= 0 else b"", tuple(pts)))
    leaffaces = [struct.unpack("<H", r)[0] for r in lump(9, 2)]
    leafbrushes = [struct.unpack("<H", r)[0] for r in lump(10, 2)]
    brushsides = [struct.unpack("<Hh", r) for r in lump(15, 4)]
    brushes = []
    for r in lump(14, 12):
        first, nsides, contents = struct.unpack("<iii", r)
        sides = sorted((planes[p], texinfo[t] if t >= 0 else b"") for p, t in brushsides[first:first + nsides])
        brushes.append((contents, tuple(sides)))
    leafs = []
    for r in lump(8, 28):
        contents, cluster, area = struct.unpack("<ihh", r[:8])
        box_ = struct.unpack("<6h", r[8:20])
        flf, nlf, flb, nlb = struct.unpack("<4H", r[20:28])
        leafs.append((contents, cluster, area, box_,
                      tuple(faces[leaffaces[k]] for k in range(flf, flf + nlf)),
                      tuple(sorted(brushes[leafbrushes[k]] for k in range(flb, flb + nlb)))))
    nodes = lump(4, 28)

    def digest(obj):
        return hashlib.sha256(repr(obj).encode()).hexdigest()

    memo = {}

    def node(i):
        if i < 0:
            return digest(("leaf", leafs[-1 - i]))
        if i not in memo:
            planenum, front, back = struct.unpack("<iii", nodes[i][:12])
            box_ = struct.unpack("<6h", nodes[i][12:24])
            firstface, numfaces = struct.unpack("<HH", nodes[i][24:28])
            memo[i] = digest(("node", planes[planenum], box_,
                              tuple(faces[k] for k in range(firstface, firstface + numfaces)),
                              node(front), node(back)))
        return memo[i]

    models = []
    for r in lump(13, 48):
        f = struct.unpack("<9f3i", r)
        models.append((f[:9], node(f[9]), tuple(faces[k] for k in range(f[10], f[10] + f[11]))))
    untouched = tuple(data[o:o + n] for o, n in (lumps[0], lumps[3], lumps[16], lumps[17], lumps[18]))
    return {"canonical_sha256": digest((models, untouched, tuple(sorted(brushes)))),
            "counts": {"planes": len(planes), "brushes": len(brushes), "leafs": len(leafs), "nodes": len(nodes),
                       "faces": len(faces)}}


def q2_compare(records, base, cand, runs, work):
    rows, failures = [], []
    for map_name in Q2_MAPS:
        entry = {"map": map_name, "releases": {}}
        for version in (base, cand):
            raw, canon, counts = [], [], None
            for k in range(runs):
                d = work / ("q2-%s-%s-%d" % (version, map_name[:-4], k))
                d.mkdir(parents=True, exist_ok=True)
                mp, bp = d / map_name, d / "out.bsp"
                mp.write_bytes((REPO / "testmaps" / map_name).read_bytes())
                status, _ = run_qbsp(records[version]["qbsp"], ["-q2bsp"], mp, bp)
                if status != 0:
                    failures.append("%s %s run %d: qbsp exit %s" % (version, map_name, k, status))
                    continue
                raw.append(sha256_file(bp))
                try:
                    result = canonical_q2(bp)
                except Exception as error:  # a reader fault is a finding, and must not lose the report
                    failures.append("%s %s run %d: cannot read the BSP: %r" % (version, map_name, k, error))
                    continue
                canon.append(result["canonical_sha256"])
                counts = result["counts"]
            entry["releases"][version] = {"runs": len(raw), "distinct_raw_bsp": len(set(raw)),
                                          "distinct_canonical": len(set(canon)), "raw_bsp_sha256": sorted(set(raw)),
                                          "canonical_sha256": sorted(set(canon)), "counts": counts}
        a, b = entry["releases"][base], entry["releases"][cand]
        entry["bytes_equal"] = a["raw_bsp_sha256"] == b["raw_bsp_sha256"] and len(a["raw_bsp_sha256"]) == 1
        entry["canonical_equal"] = a["canonical_sha256"] == b["canonical_sha256"] and len(a["canonical_sha256"]) == 1
        if not entry["canonical_equal"]:
            failures.append("%s: the two releases differ by value (or one is not stable across %d runs)" % (map_name, runs))
        rows.append(entry)
    return rows, failures


# ------------------------------------------------------------------------------------------------------ main

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--base-url", required=True, help="where releases/download lives; never compiled in")
    ap.add_argument("--work", type=Path, default=None, help="scratch directory outside the checkout")
    ap.add_argument("--release", action="append", required=True,
                    help="VERSION,ARCHIVE_SHA256,COMMIT,guarded|unguarded (digest and commit may be empty)")
    ap.add_argument("--no-point-entity", action="store_true",
                    help="also compile brushes-only maps (no point entity) and record what the compiler does")
    ap.add_argument("--q2-compare", help="BASE_VERSION,CANDIDATE_VERSION")
    ap.add_argument("--q2-runs", type=int, default=3)
    ap.add_argument("--report", type=Path)
    args = ap.parse_args()
    work = args.work or Path(tempfile.mkdtemp(prefix="witness-release-"))
    work.mkdir(parents=True, exist_ok=True)

    report = {"schema": "auto-pigeon-ericw-release-witness/1", "releases": {}, "failures": []}
    records = {}
    for spec in args.release:
        version, digest, commit, role = (spec.split(",") + ["", "", ""])[:4]
        record = fetch_release(args.base_url, version, digest, commit, work)
        records[version] = record
        failures = list(record["failures"])
        record["role"] = role
        if not failures:
            rows, case_failures = refusal_cases(record, role == "guarded", work)
            record["cases"] = rows
            record["zero_thickness_refused_by_name"] = any(
                r["refusals"] == 1 for r in rows if r["thickness"] == 0.0 and r["kind"] == "world")
            failures += case_failures
            if args.no_point_entity:
                record["no_point_entity"], extra = no_point_cases(record, work)
                failures += extra
        record["failures"] = failures
        report["failures"] += ["%s: %s" % (version, f) for f in failures]
        report["releases"][version] = {k: v for k, v in record.items() if k != "qbsp"}
    versions = [s.split(",")[0] for s in args.release]
    if len(versions) >= 2 and all("cases" in records[v] for v in versions):
        first = records[versions[0]]["cases"]
        for v in versions[1:]:
            moved = [[a["frame"], a["tree"], a["kind"], a["thickness"]] for a, b in zip(first, records[v]["cases"])
                     if a["thickness"] != 0.0 and a["bsp_sha256"] != b["bsp_sha256"]]
            report["releases"][v]["controls_byte_identical_to_" + versions[0]] = not moved
            report["releases"][v]["controls_that_differ_from_" + versions[0]] = moved
    if args.q2_compare:
        base, cand = args.q2_compare.split(",")
        rows, q2_failures = q2_compare(records, base, cand, args.q2_runs, work)
        report["q2_compare"] = {"base": base, "candidate": cand, "maps": rows}
        report["failures"] += q2_failures
    report["verdict"] = "pass" if not report["failures"] else "fail"
    text = json.dumps(report, indent=1, sort_keys=True)
    if args.report:
        args.report.write_text(text)
    print(text)
    return 0 if not report["failures"] else 1


if __name__ == "__main__":
    sys.exit(main())
