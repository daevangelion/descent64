#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Ported from MIT build64 plat/n64/build_sdk.py.
"""Build/install the pinned mips64-toolchain and daevangelion/libdragon tlbcode SDK."""
import argparse
import hashlib
import io
import json
import os
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import urllib.request

LIBDRAGON_URL = "https://github.com/daevangelion/libdragon"
LIBDRAGON_REV = "87ae4713d92227df32d9fee8fe2637786bd827c4"
TOOLCHAIN_URL = (
    "https://github.com/DragonMinded/libdragon/releases/download/"
    "toolchain-continuous-prerelease/gcc-toolchain-mips64-x86_64.deb"
)
TOOLCHAIN_SIZE = 105_106_762
TOOLCHAIN_SHA256 = "fac8e6572493a66468b7d45df41b042f90b1a630ec96aa218bd5fb1f320a0a4d"
TOOLCHAIN_ROOT = "opt/libdragon/"
COMPILER = "mips64-elf-gcc (GCC) 16.2.0"


def run(*args, **kw):
    print("+", " ".join(map(str, args)), flush=True)
    return subprocess.run([str(a) for a in args], check=True, **kw)


def new_dir(path, what):
    if path.exists() and (not path.is_dir() or any(path.iterdir())):
        raise SystemExit(f"build_sdk: {what} {path} exists and is not empty")
    path.mkdir(parents=True, exist_ok=True)


def compiler(toolchain):
    gcc = toolchain / "bin/mips64-elf-gcc"
    line = subprocess.run([gcc, "--version"], check=True, capture_output=True, text=True).stdout.splitlines()[0]
    if line != COMPILER:
        raise SystemExit(f"build_sdk: {gcc} reports {line!r}, expected {COMPILER!r}")
    return line


def deb_data(deb):
    if deb[:8] != b"!<arch>\n":
        raise SystemExit("build_sdk: toolchain package is not an ar archive")
    at = 8
    while at + 60 <= len(deb):
        name = deb[at:at + 16].decode("ascii").strip().rstrip("/")
        size = int(deb[at + 48:at + 58].decode("ascii").strip())
        if name.startswith("data.tar"):
            return deb[at + 60:at + 60 + size]
        at += 60 + size + (size & 1)
    raise SystemExit("build_sdk: toolchain package has no data.tar")


def step_toolchain(ns):
    if ns.deb:
        deb = ns.deb.read_bytes()
    else:
        with urllib.request.urlopen(TOOLCHAIN_URL, timeout=600) as resp:
            deb = resp.read(TOOLCHAIN_SIZE + 1)
    digest = hashlib.sha256(deb).hexdigest()
    if (len(deb), digest) != (TOOLCHAIN_SIZE, TOOLCHAIN_SHA256):
        raise SystemExit("build_sdk: toolchain checksum mismatch")
    new_dir(ns.prefix, "--prefix")
    with tarfile.open(fileobj=io.BytesIO(deb_data(deb))) as tar:
        members = []
        for m in tar.getmembers():
            name = m.name.removeprefix("./")
            if not name.startswith(TOOLCHAIN_ROOT) or name == TOOLCHAIN_ROOT:
                continue
            m.name = name[len(TOOLCHAIN_ROOT):]
            if m.islnk():
                m.linkname = m.linkname.removeprefix("./").removeprefix(TOOLCHAIN_ROOT)
            members.append(m)
        tar.extractall(ns.prefix, members, filter="tar")
    print(f"build_sdk: {compiler(ns.prefix)} in {ns.prefix}", flush=True)


def export_rev(repo, rev, dst):
    if pathlib.Path(repo).is_dir():
        git = ["git", "-C", repo]
    else:
        bare = dst.parent / "bare.git"
        run("git", "init", "--bare", bare)
        run("git", "-C", bare, "fetch", "--depth=1", repo, rev)
        git = ["git", "-C", bare]
    dst.mkdir(parents=True, exist_ok=True)
    archive = subprocess.Popen([*git, "archive", rev], stdout=subprocess.PIPE)
    with tarfile.open(fileobj=archive.stdout, mode="r|") as tar:
        tar.extractall(dst, filter="tar")
        while archive.stdout.read(65536):
            pass
    if archive.wait():
        raise SystemExit("build_sdk: git archive failed")


def step_sdk(ns):
    if ns.toolchain is None:
        raise SystemExit("build_sdk: give --toolchain or set N64_GCCPREFIX")
    line = compiler(ns.toolchain)
    new_dir(ns.prefix, "--prefix")
    with tempfile.TemporaryDirectory(prefix="d64-sdk-") as scratch:
        src = pathlib.Path(scratch) / "libdragon"
        export_rev(ns.libdragon, LIBDRAGON_REV, src)
        env = dict(os.environ, N64_INST=str(ns.prefix.resolve()), N64_GCCPREFIX=str(ns.toolchain.resolve()))
        env.pop("MAKEFLAGS", None)
        remap = " ".join(f"-ffile-prefix-map={p}=mips64-toolchain"
                         for p in sorted({str(ns.toolchain.absolute()), str(ns.toolchain.resolve())}))
        run("make", "-C", src, f"-j{ns.jobs}", "install-mk", "libdragon",
            env=dict(env, CFLAGS=remap, CXXFLAGS=remap))
        run("make", "-C", src, "-j1", "tools", env=env)
        run("make", "-C", src, "install", "tools-install", env=env)
    manifest = dict(package="n64-sdk-build64", libdragon_rev=LIBDRAGON_REV,
                    libdragon=LIBDRAGON_URL, compiler=line)
    (ns.prefix / "MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"build_sdk: installed {ns.prefix}", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="step", required=True)
    tc = sub.add_parser("toolchain")
    tc.add_argument("--prefix", type=pathlib.Path, required=True)
    tc.add_argument("--deb", type=pathlib.Path)
    tc.set_defaults(fn=step_toolchain)
    lib = sub.add_parser("sdk")
    lib.add_argument("--prefix", type=pathlib.Path, default=os.environ.get("N64_INST"),
                     required="N64_INST" not in os.environ)
    lib.add_argument("--toolchain", type=pathlib.Path, default=os.environ.get("N64_GCCPREFIX"))
    lib.add_argument("--libdragon", default=LIBDRAGON_URL)
    lib.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    lib.set_defaults(fn=step_sdk)
    ns = ap.parse_args()
    ns.fn(ns)


if __name__ == "__main__":
    main()
