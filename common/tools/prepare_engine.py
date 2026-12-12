#!/usr/bin/env python3
"""Prepares the engine sources for the multiplayer builds.

Copies the files named in common/engine_patches.json from src/ into <out>/, applies the text patches and
writes <out>/include/mp_fingerprint.h with a hash over everything that influences the simulation
(src/, the patches and common/src). Server and client compare this fingerprint on login: lockstep needs
both sides to run exactly the same simulation code.

Usage: prepare_engine.py <repo root> <engine root> <out dir>

<engine root> is the HazardRevenge checkout (the HazardRevenge/ submodule by default); the "file" paths in
engine_patches.json are relative to it.
Prints one line per patched file: "<repo-relative path>;<patched path>".
"""
import hashlib
import json
import os
import sys


def main():
    root, engine, out = sys.argv[1], sys.argv[2], sys.argv[3]
    with open(os.path.join(root, "common", "engine_patches.json"), encoding="utf-8") as f:
        spec = json.load(f)

    patched = {}
    for p in spec["patches"]:
        rel = p["file"]
        if rel not in patched:
            with open(os.path.join(engine, rel), encoding="latin-1", newline="") as f:
                patched[rel] = f.read()
        text = patched[rel]
        find, repl = p["find"], p["replace"]
        expected = p.get("count", 1)
        # src/ uses LF; tolerate CRLF checkouts.
        if text.count(find) == 0 and "\r\n" in text:
            find = find.replace("\n", "\r\n")
            repl = repl.replace("\n", "\r\n")
        found = text.count(find)
        if found != expected:
            sys.stderr.write("engine patch failed: %r found %d times in %s (expected %d)\n" % (p["find"][:80], found, rel, expected))
            sys.exit(1)
        patched[rel] = text.replace(find, repl)

    for rel, text in patched.items():
        if rel.startswith("src/hpp/"):
            dst = os.path.join(out, "include", rel[len("src/hpp/"):])
        else:
            dst = os.path.join(out, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        old = None
        if os.path.exists(dst):
            with open(dst, encoding="latin-1", newline="") as f:
                old = f.read()
        if old != text:
            with open(dst, "w", encoding="latin-1", newline="") as f:
                f.write(text)
        print("%s;%s" % (rel, dst))

    h = hashlib.sha256()
    for base_root, sub in ((engine, "src"), (root, os.path.join("common", "src")), (root, os.path.join("common", "include"))):
        base = os.path.join(base_root, sub)
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames.sort()
            for name in sorted(filenames):
                if not name.endswith((".cpp", ".hpp", ".h")):
                    continue
                path = os.path.join(dirpath, name)
                h.update(os.path.relpath(path, base_root).replace(os.sep, "/").encode())
                with open(path, "rb") as f:
                    h.update(f.read())
    with open(os.path.join(root, "common", "engine_patches.json"), "rb") as f:
        h.update(f.read())
    fingerprint = h.hexdigest()[:16]
    header = os.path.join(out, "include", "mp_fingerprint.h")
    os.makedirs(os.path.dirname(header), exist_ok=True)
    content = "#pragma once\n#define HZ_ENGINE_FINGERPRINT 0x%sULL\n" % fingerprint
    old = None
    if os.path.exists(header):
        with open(header) as f:
            old = f.read()
    if old != content:
        with open(header, "w") as f:
            f.write(content)


if __name__ == "__main__":
    main()
