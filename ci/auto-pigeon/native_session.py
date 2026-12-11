#!/usr/bin/env python3
"""One native acceptance session of a PUBLISHED archive, on the host that will use it.

NEW_1137 (AUT #24, ERICW #12). `accept.py` accepts the candidate of a CI run: it is given the run's plan and package
records. This asks the same eleven questions of an archive somebody downloaded, on that person's own machine, and then
asks two more of every client map the operator brings:

  * the map, unchanged, seals (no leak pointfile, no `Reached occupant`, the BSP and portal file are written);
  * a copy of it with ONE point entity placed outside the map's bounding box leaks (exit status and pointfile say so),
    which proves the leak detector looked at this compiler's output and not at a quiet failure.

The records `accept.py` wants are rebuilt from the archive's own MANIFEST.json and build-info.json, and checked against
what the operator already holds: the archive's SHA-256 (`--expect-sha256`, required), and `SHA256SUMS` and
`release-manifest.json` when given. Nothing is downloaded and nothing is read from a build tree.

    python3 ci/auto-pigeon/native_session.py --archive auto-pigeon-ericw-tools-1.<N>-linux-arm64.zip \\
        --expect-sha256 <digest> [--sha256sums SHA256SUMS] [--release-manifest release-manifest.json] \\
        --out <empty private directory> [--client-map label=/path/to/map.map ...] [--client-path /dir/with/wads]

The host must be the archive's own operating system and CPU (the same refusal as `accept.py`: no emulation stands in).
Client maps are copied into `--out`; their contents are never written to the report, which holds a label, a SHA-256, a
size and a verdict per map. The compiler logs under `--out/work/logs` can name textures and entities of those maps: they
stay on the host unless the operator chooses to copy them. Exit status 0 only when every row passed.
"""

import argparse
import json
import pathlib
import re
import subprocess
import sys
import zipfile

import accept
from common import Failure, load_json, log, sha256_file, write_json

MARGIN = 64.0
LABEL = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,63}")


def map_bounds(text):
    """(min, max) over every plane point `( x y z )` of a map; the brushes cannot reach beyond them."""
    points = [tuple(float(v) for v in m.groups()) for m in
              re.finditer(r"\(\s*(-?[\d.]+)\s+(-?[\d.]+)\s+(-?[\d.]+)\s*\)", text)]
    if not points:
        raise Failure("the map has no brush plane points")
    return tuple(min(p[i] for p in points) for i in range(3)), tuple(max(p[i] for p in points) for i in range(3))


def with_entity_outside(text):
    """The same map plus one point entity 64 units beyond its bounding box on every axis: out in the void."""
    _, high = map_bounds(text)
    origin = " ".join(("%g" % (v + MARGIN)) for v in high)
    return text.rstrip("\n") + '\n// native_session.py: the deliberate-open control\n{\n"classname" "info_null"\n"origin" "%s"\n}\n' % origin


def records_from_archive(archive, expect_sha256, release_manifest, sha256sums):
    """The plan and package records accept.py wants, from the archive itself, after checking what the caller holds."""
    digest = sha256_file(archive)
    if digest != expect_sha256:
        raise Failure("the archive is %s, the operator holds %s" % (digest, expect_sha256))
    if sha256sums:
        listed = {line.split("  ", 1)[1].strip(): line.split("  ", 1)[0] for line in pathlib.Path(sha256sums).read_text().splitlines() if "  " in line}
        if listed.get(archive.name) != digest:
            raise Failure("%s does not list %s with this digest" % (sha256sums, archive.name))
    with zipfile.ZipFile(archive) as z:
        stem = archive.name[:-len(".zip")]
        manifest = json.loads(z.read(stem + "/MANIFEST.json"))
        info = json.loads(z.read(stem + "/build-info.json"))
    platform = info["target"]
    if release_manifest:
        release = load_json(release_manifest)
        asset = [a for a in release["assets"] if a["name"] == archive.name]
        if len(asset) != 1 or asset[0]["sha256"] != digest or release["commit"] != manifest["commit"]:
            raise Failure("release-manifest.json does not describe this archive and its commit")
        if release["targets"].get(platform, {}).get("status") != "published":
            raise Failure("release-manifest.json does not publish %s" % platform)
    plan = {"commit": manifest["commit"], "version": manifest["version"], "stamp": manifest["stamp"], "assets": {platform: archive.name}}
    package = {"sha256": digest, "commit": manifest["commit"], "version": manifest["version"], "stamp": manifest["stamp"],
               "platform": platform, "releasable": bool(info["releasable"])}
    return platform, plan, package


class Session(accept.Acceptance):
    def __init__(self, args, clients, client_path):
        super().__init__(args)
        self.clients, self.client_path = clients, client_path

    def client_compile(self, label, directory, name):
        extra = ["-path", str(self.client_path)] if self.client_path else []
        return self.tool("qbsp", ["-leaktest", "-forcegoodtree", *extra, directory / name], directory, expect=None,
                         label="client-%s-%s" % (label, directory.name))

    def client_unchanged(self, label, path):
        d = self.case_dir("client-%s-unchanged" % label, [(path, "client.map")])
        code, out = self.client_compile(label, d, "client.map")
        ok, reasons = self.judge_sealed(d, "client")
        if "Reached occupant" in out:
            ok, reasons = False, reasons + ["qbsp reported a leak"]
        if code != 0 or not ok:
            raise Failure("client map %s does not seal unchanged (exit %d): %s" % (label, code, "; ".join(reasons)))
        return {"exit": code, "sealed": True}

    def client_open(self, label, path):
        d = self.case_dir("client-%s-open" % label, [])
        (d / "client.map").write_text(with_entity_outside(path.read_text(errors="replace")), encoding="utf-8", newline="\n")
        code, out = self.client_compile(label, d, "client.map")
        pts = d / "client.pts"
        if code == 0 or "Reached occupant" not in out or not pts.is_file() or pts.stat().st_size == 0:
            raise Failure("the deliberately opened copy of client map %s did not leak (exit %d, pointfile %s): the control saw nothing" % (
                label, code, pts.is_file()))
        return {"exit": code, "leak_reported": True, "pointfile_bytes": pts.stat().st_size}

    def run_all(self):
        super().run_all()  # the archive rows; leaves the verdict at pass
        self.report["verdict"] = "fail"
        self.report["client_maps"] = []
        for label, path in self.clients:
            record = {"label": label, "sha256": sha256_file(path), "bytes": path.stat().st_size}
            self.report["client_maps"].append(record)
            self.step("client map %s: unchanged, it seals" % label, lambda: record.update(unchanged=self.client_unchanged(label, path)))
            self.step("client map %s: one point entity outside, it leaks" % label, lambda: record.update(deliberate_open=self.client_open(label, path)))
        self.report["verdict"] = "pass"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--archive", required=True)
    ap.add_argument("--expect-sha256", required=True)
    ap.add_argument("--sha256sums")
    ap.add_argument("--release-manifest")
    ap.add_argument("--out", required=True, help="an empty directory: the work area, the logs and the report")
    ap.add_argument("--client-map", action="append", default=[], metavar="LABEL=PATH")
    ap.add_argument("--client-path", help="a directory qbsp searches for the client maps' texture files (qbsp -path)")
    ap.add_argument("--smoke", action="store_true", help="the seven bounded rows instead of the eleven (a dry run of the kit)")
    args = ap.parse_args()
    clients = []
    for item in args.client_map:
        label, _, path = item.partition("=")
        if not LABEL.fullmatch(label) or not path or not pathlib.Path(path).is_file():
            ap.error("--client-map wants LABEL=PATH with a file that exists and a plain label, got %r" % item)
        clients.append((label, pathlib.Path(path).resolve()))
    if len({label for label, _ in clients}) != len(clients):
        ap.error("two client maps share a label")
    out = pathlib.Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    if any(out.iterdir()):
        ap.error("--out must be empty")
    archive = pathlib.Path(args.archive).resolve()
    platform, plan, package = records_from_archive(archive, args.expect_sha256, args.release_manifest, args.sha256sums)
    write_json(out / "plan.json", plan)
    write_json(out / "package.json", package)
    ns = argparse.Namespace(platform=platform, archive=str(archive), package_json=str(out / "package.json"), plan=str(out / "plan.json"),
                            work=str(out / "work"), report=str(out / "report.json"), smoke=args.smoke)
    session = Session(ns, clients, pathlib.Path(args.client_path).resolve() if args.client_path else None)
    try:
        session.run_all()
    except (Failure, ValueError, OSError, KeyError, subprocess.TimeoutExpired) as e:
        session.report["failure"] = "%s: %s" % (type(e).__name__, e)
        log("\nSESSION FAILED: %s" % e)
    finally:
        session.report["archive_sha256"] = package["sha256"]
        session.report["session"] = {"kind": "native_session", "platform": platform, "client_maps": len(clients)}
        write_json(out / "report.json", session.report)
    log("\nverdict: %s; report %s" % (session.report["verdict"], out / "report.json"))
    sys.exit(0 if session.report["verdict"] == "pass" else 1)


if __name__ == "__main__":
    main()
