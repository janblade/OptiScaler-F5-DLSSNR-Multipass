#!/usr/bin/env python3
"""Follows wilsjo2's OptiScaler NR releases: checks and writes the set.txt lists of the engine sets (NVFP4, INT8, FP8).

Our release does not carry his "nvfp4" folder: a player puts it into the OptiScaler folder, and each list says which of its
files the set needs (name, size, CRC32 and, for weights files, the weights number that needs it).

    python tools/make_engine_lists.py                     what changed in his latest release (nothing is written)
    python tools/make_engine_lists.py --write             write the new lists and the version in INSTALL-DLSSNR.md
    python tools/make_engine_lists.py --write --take-host also copy his changed host source (read the git diff after)
    python tools/make_engine_lists.py --pack lists.zip    the lists as a small zip for players of a published release

--release <tag> picks a release other than the latest. Only the zip's file table is read over the network (it holds every
size and CRC32), not the 1.1 GB. --zip <file> or --folder <nvfp4 folder>, with --release <tag>, reads a local copy instead.

Two versions are in a list. host_version is the host source the plugin (nr_engine.dll) is built from; files_version is his
release the files come from. When only kernels or weights changed, host_version stays, so the new lists also run with the
plugin of a release that is already out. When the host source changed, --write refuses without --take-host.

Exit code: 0 = the lists are up to date (or were written), 1 = they are not, 2 = an error. After --write: run the host
tests and the GPU bench (speed, repeatable, picture against Base) before a release; a set that fails goes into HOLD. The kernels and weights are never copied or checked in.
"""
import argparse
import hashlib
import io
import json
import os
import re
import sys
import urllib.request
import zipfile
import zlib

REPO = "wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass"
ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
LISTS = os.path.join(ROOT, "OptiScaler", "dlssnr", "engine_sets")
ENGINE = os.path.join(ROOT, "OptiScaler", "dlssnr", "engine_nvfp4")
SOURCE = os.path.join(ENGINE, "wilsjo", "SOURCE.txt")
SHIM = os.path.join(ENGINE, "shim.cpp")
INSTALL = os.path.join(ROOT, "INSTALL-DLSSNR.md")
TAG = re.compile(r"v\d+(\.\d+)+\Z")
PACK_PREFIX = "OptiScaler/nvfp4/"

SETS = [
    # (set folder name, engine, weights the combo lists, prefix of the set's own pack folder inside the nvfp4 folder,
    #  gpu text, what the set is for)
    ("NVFP4 (RTX 50)", "nvfp4", [("Original", 0), ("2xPass", 10), ("3xPass", 11)], "", "sm120",
     "the 4-bit host runs Model A for Preset A passes (RTX 50 only)"),
    ("INT8 (RTX 30+)", "int8", [("Original", 1), ("2xPass", 2)], "int8/",
     "RTX 30 sm86, RTX 40 sm89 (the shared helper file falls back to sm86), RTX 50 sm120",
     "the INT8 host runs Model A for Preset A passes (RTX 30 or newer; not tested on RTX 30 or RTX 40)"),
    ("FP8 (RTX 30+)", "fp8", [("2xPass", 5), ("3xPass", 6)], "fp8/",
     "RTX 30 sm86, RTX 40 sm89 (per file fallback to sm86), RTX 50 sm120",
     "the FP8 host runs Model A for Preset A passes (RTX 30 or newer; not tested on RTX 30 or RTX 40)"),
]
OTHER_PACKS = ("int8/", "fp8/")
# Releases whose files for a set failed the bench: that set keeps its list, so it stays grey with them
HOLD = {
    ("int8", "v0.10.3.3"): "i8_fused_256_ds_wait lost its max step (sm86, sm89 and sm120): hazy picture, 40 -> 30 dB to Base",
}


class Stop(Exception):
    pass


def read_text(path):
    with open(path, "rb") as f:
        return f.read().decode("utf-8")


def write_text(path, text):
    with open(path, "wb") as f:
        f.write(text.encode("utf-8"))


def get(url, headers=None):
    with urllib.request.urlopen(urllib.request.Request(url, headers=headers or {}), timeout=60) as r:
        return r.read(), r.headers


def api(path):
    headers = {"Accept": "application/vnd.github+json"}
    if os.environ.get("GITHUB_TOKEN"):
        headers["Authorization"] = "Bearer " + os.environ["GITHUB_TOKEN"]
    return json.loads(get("https://api.github.com/repos/%s/%s" % (REPO, path), headers)[0])


class RemoteFile(io.RawIOBase):
    """A file on a web server, read by ranges (zipfile needs only the end of a zip for its file table)."""

    def __init__(self, url):
        self.url, self.pos = url, 0
        self.size = int(get(url, {"Range": "bytes=0-0"})[1]["Content-Range"].split("/")[1])

    def readable(self):
        return True

    def seekable(self):
        return True

    def tell(self):
        return self.pos

    def seek(self, offset, whence=0):
        self.pos = offset + (0, self.pos, self.size)[whence]
        return self.pos

    def read(self, count=-1):
        end = self.size if count < 0 else min(self.size, self.pos + count)
        if end <= self.pos:
            return b""
        data = get(self.url, {"Range": "bytes=%d-%d" % (self.pos, end - 1)})[0]
        if len(data) != end - self.pos:
            raise Stop("the server did not answer the asked range")
        self.pos = end
        return data


def files_in_zip(source):
    out = {}
    with zipfile.ZipFile(source) as z:
        for i in z.infolist():
            name = i.filename.replace(chr(92), "/")  # his zips have backslashes; Python turns them only on Windows
            if name.startswith(PACK_PREFIX) and not name.endswith("/"):
                out[name[len(PACK_PREFIX):]] = (i.file_size, i.CRC)
    return out


def files_in_folder(folder):
    out = {}
    for dirpath, _, names in os.walk(folder):
        for n in names:
            path, crc = os.path.join(dirpath, n), 0
            with open(path, "rb") as f:
                for block in iter(lambda: f.read(1 << 22), b""):
                    crc = zlib.crc32(block, crc)
            out[os.path.relpath(path, folder).replace("\\", "/")] = (os.path.getsize(path), crc)
    return out


def weights_tag(name):
    """The weights number a file belongs to by its name (None = every weights name needs it)."""
    m = re.search(r"_set(\d+)", os.path.basename(name))
    return int(m.group(1)) if m else None  # the "_trained" files have none: the host reads them with 10 and 11 too


def kept_model_b(text):
    """The Model B lines of a list (model_b= and fileb.N=): they are ours, not in his folder, so a rewrite keeps them."""
    return [l for l in text.replace("\r\n", "\n").split("\n") if re.match(r"(model_b=|fileb\.\d+=)", l)]


def build(files, host_version, files_version, entry, have=""):
    set_name, kind, weights, prefix, gpu, what = entry
    wanted = {number for _, number in weights}
    lines = [
        "# Engine set: %s." % what,
        "# The files are not in this folder: they are in the \"nvfp4\" folder of wilsjo2's OptiScaler NR %s, which goes into the"
        % files_version,
        "# OptiScaler folder. Only the files the chosen weights need are checked (size and CRC32) once per session",
        "# before the plugin is loaded.",
        "format=2",
        "name=%s" % set_name,
        "engine=%s" % kind,
        "engine_dll=nr_engine.dll",
        "files_from=nvfp4",
        "host_version=%s" % host_version,
        "files_version=%s" % files_version,
        "gpu=%s" % gpu,
        "source=files of wilsjo2's OptiScaler NR %s release" % files_version,
    ]
    lines += ["weights.%s=%d" % w for w in weights]
    n = 0
    for rel in sorted(files):
        if rel.startswith(OTHER_PACKS) if kind == "nvfp4" else not rel.startswith(prefix):
            continue
        tag = weights_tag(rel)
        if tag is not None and tag not in wanted:
            continue  # a weights file of a name this set does not offer
        n += 1
        line = "file.%d=%s|%d|%08X" % (n, rel, files[rel][0], files[rel][1])
        # NVFP4 loads every weights set it finds at its first create: all of them are checked
        if tag is not None and kind != "nvfp4":
            line += "|w=%d" % tag
        lines.append(line)
    if n == 0:
        raise Stop("no files for %s: his folder layout changed" % set_name)
    lines += kept_model_b(have)
    return "\r\n".join(lines) + "\r\n"


def listed(text):
    """path -> size|CRC32 (and weights tag) of a list"""
    return dict(m.groups() for m in re.finditer(r"^file\.\d+=([^|\r\n]+)\|([^\r\n]+)", text, re.M))


def host_files():
    """(blob id, name in our folder, path in his repository) of every copied host file, from SOURCE.txt"""
    out = []
    for blob, name in re.findall(r"^  ([0-9a-f]{40})  (\S+)", read_text(SOURCE), re.M):
        path = name if name == "LICENSE" else "OptiScaler/" + name if "/" in name else "standalone/NrCapture/nvfp4/" + name
        out.append((blob, name, path))
    if not out:
        raise Stop("no blob ids in SOURCE.txt")
    return out


# The host files our own edits touch (wilsjo/SOURCE.txt lists the edits)
OUR_EDITS = {"NrHost.cpp", "NrHost.h", "NrHostPlan.h"}


def take_host(tag, commit, changed):
    """Copies his changed host files (checked against their blob ids) and names the new release in SOURCE.txt and shim.cpp."""
    fetched = []
    for old, new, name, path in changed:
        data = get("https://raw.githubusercontent.com/%s/%s/%s" % (REPO, commit, path))[0]
        if hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest() != new:
            raise Stop("%s is not the file his tag names" % name)
        fetched.append((old, new, name, data))
    text = read_text(SOURCE)
    for old, new, name, data in fetched:
        with open(os.path.join(ENGINE, "wilsjo", *name.split("/")), "wb") as f:
            f.write(data)
        text = text.replace("%s  %s" % (old, name), "%s  %s" % (new, name))
    text = re.sub(r"(?m)^(Version    : )\S+", r"\g<1>" + tag, text)
    text = re.sub(r"(?m)^(Commit     : ).*?(\r?)$", r"\g<1>%s  (what the public tag %s points to)\g<2>" % (commit, tag), text)
    write_text(SOURCE, text)
    write_text(SHIM, re.sub(r'(kHostVersion = ")[^"]+', r"\g<1>" + tag, read_text(SHIM)))


def run(args):
    if args.pack:
        with zipfile.ZipFile(args.pack, "w", zipfile.ZIP_DEFLATED) as z:
            for entry in SETS:
                z.write(os.path.join(LISTS, entry[0], "set.txt"), "OptiScaler/nr_kernels/%s/set.txt" % entry[0])
        print("wrote " + args.pack)
        return 0

    if (args.zip or args.folder) and args.release == "latest":
        raise Stop("--zip and --folder need --release <tag>")
    tag = api("releases/latest")["tag_name"] if args.release == "latest" else args.release
    if not TAG.match(tag):
        raise Stop("not a release tag: %r" % tag)
    if args.folder:
        files = files_in_folder(args.folder)
    else:
        files = files_in_zip(args.zip or RemoteFile(
            "https://github.com/%s/releases/download/%s/OptiScaler-NR-%s.zip" % (REPO, tag, tag)))

    # His host source at that tag against our copy
    commit = api("commits/" + tag)["sha"]
    tree = api("git/trees/%s?recursive=1" % commit)
    if tree.get("truncated"):
        raise Stop("GitHub did not list all files of the tag")
    blobs = {t["path"]: t["sha"] for t in tree["tree"]}
    changed = []
    for blob, name, path in host_files():
        if path not in blobs:
            raise Stop("his repository no longer has %s: update the host by hand" % path)
        if blobs[path] != blob:
            changed.append((blob, blobs[path], name, path))
    host = re.search(r'kHostVersion = "([^"]+)"', read_text(SHIM)).group(1)
    print("wilsjo2's OptiScaler NR %s, host source: %s" % (
        tag, "CHANGED: " + ", ".join(c[2] for c in changed) if changed else "same as our copy (%s)" % host))

    new_host = tag if changed else host
    differ, texts, before = bool(changed), [], None
    for entry in SETS:
        target = os.path.join(LISTS, entry[0], "set.txt")
        have = read_text(target)
        if (entry[1], tag) in HOLD and not changed:
            print("%-15s kept as it is: %s" % (entry[0], HOLD[entry[1], tag]))
            continue
        text = build(files, new_host, tag, entry, have)
        old, new = listed(have), listed(text)
        print("%-15s %d files: %d changed, %d new, %d gone" % (
            entry[0], len(new), sum(old[k] != new[k] for k in old.keys() & new.keys()), len(new.keys() - old.keys()),
            len(old.keys() - new.keys())))
        for word, names in (("new", new.keys() - old.keys()), ("gone", old.keys() - new.keys())):
            for name in sorted(names):
                print("    %s: %s" % (word, name))
        before = before or (re.search(r"^files_version=(\S+)", have, re.M) or re.search(r"^host_version=(\S+)", have, re.M)).group(1)
        differ = differ or have.replace("\r\n", "\n") != text.replace("\r\n", "\n")  # a checkout may change line endings
        texts.append((target, text))
    if not differ:
        print("Up to date.")
        return 0
    if not args.write:
        print("The lists are for %s. Update: python tools/make_engine_lists.py --release %s --write%s" % (
            before, tag, " --take-host" if changed else ""))
        return 1
    if changed:
        if not args.take_host:
            raise Stop("his host source changed: use --take-host, then read the diff and rebuild the plugin")
        edited = [c[2] for c in changed if c[2] in OUR_EDITS]
        if edited and not args.drop_our_edits:
            raise Stop("his changed files %s carry our edits (RTX 20 kernels, the fixes folder, the Model B blendweight "
                       "line): copying them would drop those. Merge his change by hand, or add --drop-our-edits and put "
                       "the edits back from SOURCE.txt afterwards" % ", ".join(edited))
        take_host(tag, commit, changed)
    for target, text in texts:
        write_text(target, text)
    write_text(INSTALL, read_text(INSTALL).replace(before, tag))
    print("Written. Next: read the git diff, run tools/run_host_tests.ps1, run the GPU bench.")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--release", default="latest", help="his release tag (default: the latest)")
    ap.add_argument("--zip", help="a local copy of that release's zip")
    ap.add_argument("--folder", help="a local copy of that release's nvfp4 folder")
    ap.add_argument("--write", action="store_true", help="write the lists")
    ap.add_argument("--take-host", action="store_true", help="with --write: also copy his changed host source")
    ap.add_argument("--drop-our-edits", action="store_true",
                    help="with --take-host: copy over the files that carry our edits too (RTX 20, fixes folder, blendweight)")
    ap.add_argument("--pack", metavar="ZIP", help="only zip the lists that are there, for players")
    try:
        return run(ap.parse_args())
    except (Stop, OSError, KeyError, zipfile.BadZipFile) as e:
        print("error: %s" % (e or type(e).__name__))
        return 2


if __name__ == "__main__":
    sys.exit(main())
