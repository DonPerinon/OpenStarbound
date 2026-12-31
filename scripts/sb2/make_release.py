#!/usr/bin/env python3
"""Package an sb2 engine release zip from the assembled CI build output.

Input is what scripts/ci/<platform>/assemble.* produces: client_distribution/ and
server_distribution/. The zip holds them as client/ and server/, plus sb2-version.txt.
Game assets are never distributed: any packed.pak in the input stops the script with an error.

Usage:
  python scripts/sb2/make_release.py --platform windows \
      --client client_distribution --server server_distribution --out .
Writes sb2-engine-<platform>-<sha>.zip (sha: --sha, else GITHUB_SHA, else git rev-parse).
"""
import argparse
import os
import subprocess
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
PLATFORMS = {"windows": "win", "linux": "linux"}
FORBIDDEN = {"packed.pak"}


def read_version(path=os.path.join(HERE, "version.txt")):
    with open(path, encoding="utf-8") as f:
        version = f.read().strip()
    if not version:
        raise SystemExit("error: %s is empty" % path)
    return version


def resolve_sha(explicit):
    if explicit:
        return explicit[:12]
    if os.environ.get("GITHUB_SHA"):
        return os.environ["GITHUB_SHA"][:12]
    out = subprocess.run(["git", "-C", REPO, "rev-parse", "--short=12", "HEAD"],
                         capture_output=True, text=True)
    if out.returncode != 0:
        raise SystemExit("error: no --sha given and git rev-parse failed: " + out.stderr.strip())
    return out.stdout.strip()


def collect(root, prefix):
    """(absolute path, path in zip) for every file under root; errors on game assets."""
    if not os.path.isdir(root):
        raise SystemExit("error: %s is not a directory (run scripts/ci/<platform>/assemble first)" % root)
    files = []
    for base, dirs, names in os.walk(root):
        dirs.sort()
        for name in sorted(names):
            if name.lower() in FORBIDDEN:
                raise SystemExit("error: %s found in %s; game assets must never be packaged"
                                 % (name, base))
            full = os.path.join(base, name)
            rel = os.path.relpath(full, root).replace(os.sep, "/")
            files.append((full, prefix + "/" + rel))
    return files


def ensure_sbinit(files, platform, prefix):
    """The game needs sbinit.config next to the executable; add the CI one if missing."""
    subdir = PLATFORMS[platform]
    target = "%s/%s/sbinit.config" % (prefix, subdir)
    if any(arc == target for _, arc in files):
        return files
    src = os.path.join(REPO, "scripts", "ci", platform, "sbinit.config")
    if not os.path.isfile(src):
        raise SystemExit("error: %s is missing and %s does not exist" % (target, src))
    return files + [(src, target)]


def build(platform, client, server, out_dir, sha, version):
    files = ensure_sbinit(collect(client, "client"), platform, "client")
    if server:
        files += ensure_sbinit(collect(server, "server"), platform, "server")
    os.makedirs(out_dir, exist_ok=True)
    name = "sb2-engine-%s-%s.zip" % (platform, sha)
    path = os.path.join(out_dir, name)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        z.writestr("sb2-version.txt", "%s\n%s\n" % (version, sha))
        for full, arc in files:
            z.write(full, arc)
    return path, len(files)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--platform", required=True, choices=sorted(PLATFORMS))
    p.add_argument("--client", required=True, help="assembled client directory")
    p.add_argument("--server", help="assembled server directory (optional)")
    p.add_argument("--out", default=".", help="output directory")
    p.add_argument("--sha", help="commit id for the file name")
    a = p.parse_args(argv)
    path, count = build(a.platform, a.client, a.server, a.out, resolve_sha(a.sha), read_version())
    print("wrote %s (%d files)" % (path, count))
    return 0


if __name__ == "__main__":
    sys.exit(main())
