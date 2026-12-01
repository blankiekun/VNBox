#!/usr/bin/env python3
"""Checks that tools/buildWine/wine_builds.json's Wine 11.0 patches are the ones the pinned root fs was built from.
jp.zip's rebuilt binaries (vn/build-wine-*.sh) apply that list on top of the root fs, so a patch added, edited or
reordered there without a root fs rebuilt from it breaks jp.zip. build-jp-overlay.sh runs this before it builds, and
vn-checks.yml on every pull request, so such a change fails CI instead of the next release (#177 broke v0.2.14).
Usage: vn/check-rootfs-patches.py"""
import hashlib, json, os, sys

# Change only together with root_fs_sha in build-jp-overlay.sh and a root fs rebuilt from these patches.
root_fs_patches_sha = "0c38425e39f1b20522787759400e2ca6d9e8b86f8b9ce84e8e296687b72720be"

src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "buildWine")
ver = lambda s: tuple(int(x) for x in s.split("."))
h = hashlib.sha256()
for op in json.load(open(f"{src}/wine_builds.json"))["operations"]:
    w = op.get("when", {})
    if ver(w.get("min", "0")) <= (11, 0) <= ver(w.get("max", "999")):
        h.update(op["apply_patch"].encode() + b"\0" + open(f"{src}/patches/{op['apply_patch']}", "rb").read())
if h.hexdigest() != root_fs_patches_sha:
    sys.exit("wine_builds.json's 11.0 patches are not the root fs's (sha256 %s, pinned %s): revert the change, or "
             "rebuild the root fs from them and re-pin" % (h.hexdigest(), root_fs_patches_sha))
