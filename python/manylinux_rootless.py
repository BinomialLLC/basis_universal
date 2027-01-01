#!/usr/bin/env python3
"""
manylinux_rootless.py
Run the manylinux build container without Docker, podman or root: fetch the image straight from its registry, unpack it into a
directory, and run a command in it inside an unprivileged user namespace + chroot. Python standard library only. See WHEELS.md
("Linux aarch64").

Usage:
    python3 manylinux_rootless.py fetch <image> <dest_dir>
    python3 manylinux_rootless.py run <dest_dir> <work_dir> [command ...]

fetch: <image> is registry/repository[:tag][@sha256:digest], e.g.
       quay.io/pypa/manylinux_2_28_aarch64@sha256:<digest>. Pin a digest: a tag moves. If the reference is a multi-platform index,
       the manifest for this machine's architecture is used. The layers are downloaded into <dest_dir>/blobs (sha256 checked; a
       blob already there and correct isn't downloaded again), unpacked in order into <dest_dir>/rootfs (OCI whiteouts .wh.* and
       .wh..wh..opq applied; device nodes are skipped, ownership is the current user's) and the image description (digests,
       creation date, the image config's Env) goes to <dest_dir>/image.json. <dest_dir>/rootfs must not exist yet.
run:   runs the command (default: bash /work/src/python/wheels_manylinux.sh) as "root" in the rootfs, with <work_dir> mounted at
       /work, the host's /dev and a new /proc, the host's network and DNS (resolv.conf is copied in), and the image's environment
       (Env from image.json, HOME=/root) plus any BASISU_PY_* variables of the caller. It uses
       "unshare --user --map-root-user --mount --pid --fork" and chroot: unprivileged user namespaces must be enabled (the default
       on Debian 12). Only uid 0 is mapped (to you), so files the command creates in <work_dir> belong to you.
"""

import hashlib
import json
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import urllib.parse
import urllib.request

ACCEPT = ", ".join([
    "application/vnd.oci.image.index.v1+json",
    "application/vnd.docker.distribution.manifest.list.v2+json",
    "application/vnd.oci.image.manifest.v1+json",
    "application/vnd.docker.distribution.manifest.v2+json",
])
INDEX_TYPES = ("application/vnd.oci.image.index.v1+json", "application/vnd.docker.distribution.manifest.list.v2+json")
GZIP_LAYERS = ("application/vnd.oci.image.layer.v1.tar+gzip", "application/vnd.docker.image.rootfs.diff.tar.gzip")
ARCH = {"aarch64": "arm64", "arm64": "arm64", "x86_64": "amd64", "amd64": "amd64"}


def parse_ref(ref):
    digest = None
    if "@" in ref:
        ref, digest = ref.split("@", 1)
    registry, repo = ref.split("/", 1)
    tag = "latest"
    if ":" in repo:
        repo, tag = repo.rsplit(":", 1)
    return registry, repo, (digest or tag)


class Registry:
    def __init__(self, registry, repo):
        self.base = f"https://{registry}/v2/{repo}"
        self.token = None

    def open(self, path, accept=None):
        for attempt in range(2):
            req = urllib.request.Request(self.base + path)
            if accept:
                req.add_header("Accept", accept)
            if self.token:
                # unredirected: blob downloads redirect to a CDN, which must not get the registry's token
                req.add_unredirected_header("Authorization", "Bearer " + self.token)
            try:
                return urllib.request.urlopen(req, timeout=120)
            except urllib.error.HTTPError as e:
                if e.code != 401 or attempt:
                    raise
                self.get_token(e.headers.get("WWW-Authenticate", ""))

    def get_token(self, challenge):
        # Bearer realm="https://quay.io/v2/auth",service="quay.io",scope="repository:pypa/...:pull" -> anonymous pull token
        params = dict(re.findall(r'(\w+)="([^"]*)"', challenge))
        realm = params.pop("realm")
        with urllib.request.urlopen(realm + "?" + urllib.parse.urlencode(params), timeout=60) as r:
            j = json.load(r)
        self.token = j.get("token") or j.get("access_token")

    def manifest(self, ref):
        with self.open(f"/manifests/{ref}", ACCEPT) as r:
            body = r.read()
            mtype = r.headers.get("Content-Type", "").split(";")[0]
        digest = "sha256:" + hashlib.sha256(body).hexdigest()
        if ref.startswith("sha256:") and ref != digest:
            sys.exit(f"FAILED: manifest {ref} has digest {digest}")
        j = json.loads(body)
        return j, j.get("mediaType", mtype), digest

    def blob(self, digest, dest):
        if os.path.exists(dest) and sha256_file(dest) == digest:
            return
        tmp = dest + ".part"
        h = hashlib.sha256()
        with self.open(f"/blobs/{digest}") as r, open(tmp, "wb") as f:
            while True:
                chunk = r.read(1 << 20)
                if not chunk:
                    break
                h.update(chunk)
                f.write(chunk)
        if "sha256:" + h.hexdigest() != digest:
            sys.exit(f"FAILED: blob {digest} downloaded with digest sha256:{h.hexdigest()}")
        os.replace(tmp, dest)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return "sha256:" + h.hexdigest()


def digest_hex(digest):
    if not isinstance(digest, str) or not re.fullmatch(r"sha256:[0-9a-f]{64}", digest):
        sys.exit(f"FAILED: malformed digest {digest!r}")
    return digest.split(":", 1)[1]


def safe_path(root, name):
    # The target path of a layer member: inside root, and not through a symlink (an absolute symlink would lead to the host)
    parts = [p for p in name.split("/") if p not in ("", ".")]
    if not parts:
        return None
    if ".." in parts:
        sys.exit(f"FAILED: layer member {name} contains '..'")
    path = root
    for p in parts[:-1]:
        path = os.path.join(path, p)
        if os.path.islink(path):
            sys.exit(f"FAILED: layer member {name} goes through the symlink {path}")
    return os.path.join(path, parts[-1])


def remove(path):
    if os.path.islink(path) or not os.path.isdir(path):
        if os.path.lexists(path):
            os.unlink(path)
    else:
        for dirpath, dirnames, _ in os.walk(path):   # make it writable first (read-only directories)
            os.chmod(dirpath, 0o700)
        shutil.rmtree(path)


def unpack_layer(blob, root):
    skipped = 0
    with tarfile.open(blob, "r:gz") as tar:
        for m in tar:
            target = safe_path(root, m.name)
            if target is None:
                continue
            base = os.path.basename(target)
            parent = os.path.dirname(target)
            if base == ".wh..wh..opq":                  # opaque directory: drop what the lower layers put in it
                if os.path.isdir(parent) and not os.path.islink(parent):
                    for e in os.listdir(parent):
                        remove(os.path.join(parent, e))
                continue
            if base.startswith(".wh."):                 # whiteout: the lower layers' file is deleted
                wh_name = base[4:]
                if wh_name in ("", ".", "..") or "/" in wh_name or "\\" in wh_name or "\x00" in wh_name:
                    sys.exit(f"FAILED: bad whiteout member {m.name}")
                if not os.path.islink(parent):
                    remove(os.path.join(parent, wh_name))
                continue
            if m.ischr() or m.isblk() or m.isfifo():    # device nodes need root: /dev comes from the host anyway
                skipped += 1
                continue
            os.makedirs(parent, exist_ok=True)
            if m.isdir():
                if os.path.islink(target) or (os.path.lexists(target) and not os.path.isdir(target)):
                    remove(target)
                os.makedirs(target, exist_ok=True)
                os.chmod(target, (m.mode & 0o7777) | 0o700)
                continue
            if os.path.lexists(target):
                remove(target)
            if m.islnk():
                link = safe_path(root, m.linkname)
                if link is None:
                    sys.exit(f"FAILED: bad hard link {m.name} -> {m.linkname}")
                os.link(link, target, follow_symlinks=False)
            elif m.issym():
                os.symlink(m.linkname, target)
            else:
                with tar.extractfile(m) as src, open(target, "wb") as dst:
                    shutil.copyfileobj(src, dst, 1 << 20)
                os.chmod(target, (m.mode & 0o7777) | 0o600)
                os.utime(target, (m.mtime, m.mtime))
    return skipped


def fetch(image, dest):
    registry, repo, ref = parse_ref(image)
    rootfs = os.path.join(dest, "rootfs")
    if os.path.exists(rootfs):
        sys.exit(f"{rootfs} already exists")
    reg = Registry(registry, repo)
    m, mtype, top_digest = reg.manifest(ref)
    print(f"{image}: {mtype} {top_digest}", flush=True)
    manifest_digest = top_digest
    if mtype in INDEX_TYPES or "manifests" in m:
        arch = ARCH[platform.machine()]
        cands = [d for d in m["manifests"] if d.get("platform", {}).get("os") == "linux"
                 and d["platform"].get("architecture") == arch]
        if not cands:
            sys.exit(f"FAILED: no linux/{arch} manifest in {top_digest}")
        manifest_digest = cands[0]["digest"]
        m, mtype, _ = reg.manifest(manifest_digest)
        print(f"  linux/{arch}: {manifest_digest}", flush=True)
    blobs = os.path.join(dest, "blobs")
    os.makedirs(blobs, exist_ok=True)
    cfg_path = os.path.join(blobs, digest_hex(m["config"]["digest"]))
    reg.blob(m["config"]["digest"], cfg_path)
    with open(cfg_path) as f:
        config = json.load(f)
    if ARCH.get(config.get("architecture")) != ARCH[platform.machine()]:
        sys.exit(f"FAILED: the image is for {config.get('architecture')}, this machine is {platform.machine()}")
    os.makedirs(rootfs)
    for i, layer in enumerate(m["layers"]):
        if layer["mediaType"] not in GZIP_LAYERS:
            sys.exit(f"FAILED: layer {layer['digest']} is {layer['mediaType']} (only gzip layers are supported)")
        path = os.path.join(blobs, digest_hex(layer["digest"]))
        print(f"  layer {i + 1}/{len(m['layers'])}: {layer['digest']} ({layer['size'] / 1e6:.1f} MB)", flush=True)
        reg.blob(layer["digest"], path)
        skipped = unpack_layer(path, rootfs)
        if skipped:
            print(f"    skipped {skipped} device nodes", flush=True)
    info = {"image": image, "digest": top_digest, "manifest": manifest_digest, "created": config.get("created"),
            "architecture": config.get("architecture"), "env": config.get("config", {}).get("Env", [])}
    with open(os.path.join(dest, "image.json"), "w") as f:
        json.dump(info, f, indent=1)
    print(f"rootfs: {rootfs}\nimage created {info['created']}", flush=True)


# Runs in the new namespaces (as the namespace's root): mount /dev, /proc and the work dir into the rootfs, then chroot into it
INNER = 'set -e; R="$1"; W="$2"; C="$3"; shift 3; mount --rbind /dev "$R/dev"; mount -t proc proc "$R/proc"; ' \
        'mount --bind "$W" "$R/work"; exec "$C" "$R" "$@"'


def run(dest, work, cmd):
    with open(os.path.join(dest, "image.json")) as f:
        info = json.load(f)
    rootfs = os.path.abspath(os.path.join(dest, "rootfs"))
    work = os.path.abspath(work)
    for d in ("dev", "proc", "work", "tmp", "root", "etc"):
        dp = os.path.join(rootfs, d)
        if os.path.islink(dp):
            sys.exit(f"FAILED: rootfs/{d} is a symlink")
        os.makedirs(dp, exist_ok=True)
    resolv = os.path.join(rootfs, "etc", "resolv.conf")
    if os.path.islink(resolv):   # never write through a symlink of the image
        os.unlink(resolv)
    shutil.copyfile("/etc/resolv.conf", resolv)   # DNS for pip
    env = [e for e in info["env"] if not e.startswith("HOME=")] + ["HOME=/root"]
    env += [f"{k}={v}" for k, v in sorted(os.environ.items()) if k.startswith("BASISU_PY_") or k == "TERM"]
    chroot = shutil.which("chroot") or "/usr/sbin/chroot"
    args = ["unshare", "--user", "--map-root-user", "--mount", "--pid", "--fork", "--kill-child", "--",
            "/bin/sh", "-c", INNER, "sh", rootfs, work, chroot, "/usr/bin/env", "-i"] + env
    args += cmd or ["bash", "/work/src/python/wheels_manylinux.sh"]
    sys.exit(subprocess.call(args))


def main():
    if len(sys.argv) >= 4 and sys.argv[1] == "fetch":
        fetch(sys.argv[2], sys.argv[3])
    elif len(sys.argv) >= 4 and sys.argv[1] == "run":
        run(sys.argv[2], sys.argv[3], sys.argv[4:])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
