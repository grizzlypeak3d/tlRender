#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright Contributors to the tlRender project.
"""clean.py [--ftk DIR] [--tl DIR] [--prefix DIR] [--dry-run] NAME...

Take dependencies out of the super build trees, with everything built on
them, so that the next super build builds them afresh: for after a
dependency's version changes. A tree built before keeps what the old
version left: a cached option the new one rejects, a generated header that
records another library's version, versioned files in the install prefix
that the packaging globs would take.

Each NAME is a project of feather-tk's or tlRender's super build, as its
Build<NAME>.cmake names it (case is ignored). For each, and for each project
that depends on it in the same super build (the DEPENDS of its
ExternalProject_Add), the files it installed are deleted from the prefix --
from CMake's install manifest, or FFmpeg's "make uninstall" -- and its
directory in the build tree is removed.

The trees default to the names the sbuild scripts use, in the current
directory: ftk-Release, tl-Release and install-Release. For an iOS build,
for example:

    clean.py --ftk ios-ftk-iphoneos-Release --tl ios-tl-iphoneos-Release \\
        --prefix ios-install-iphoneos-Release ZLIB

feather-tk's libraries reach tlRender's dependencies through the prefix,
not as DEPENDS, so naming one of feather-tk's does not take out tlRender's
projects; name those as well where they need it."""

import argparse
import os
import re
import shutil
import subprocess
import sys

TL_DIR = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MODULE_DIRS = {
    "ftk": os.path.join(TL_DIR, "deps", "ftk", "etc", "SuperBuild", "cmake", "Modules"),
    "tl": os.path.join(TL_DIR, "etc", "SuperBuild", "cmake", "Modules"),
}


def read_projects():
    """Each project's super build ("ftk" or "tl") and the projects it
    depends on: the names in its DEPENDS, or in the lists the Build file
    makes for them, that are projects themselves."""
    texts = {}
    projects = {}
    for build, path in MODULE_DIRS.items():
        for name in sorted(os.listdir(path)):
            if not (name.startswith("Build") and name.endswith(".cmake")):
                continue
            with open(os.path.join(path, name)) as f:
                text = f.read()
            # A file can add more than one project (LibRaw and
            # LibRaw-source).
            for match in re.finditer(r"ExternalProject_Add\(\s*([A-Za-z0-9_.+-]+)", text):
                projects[match.group(1)] = build
                texts[match.group(1)] = text
    depends = {}
    for project, text in texts.items():
        words = set()
        for match in re.finditer(r"^\s*DEPENDS\s+([^\n]*)", text, re.MULTILINE):
            words.update(match.group(1).split())
        for match in re.finditer(r"(?:list\(APPEND|set\()\s*[A-Za-z0-9_.+-]+_DEPS\b([^)]*)\)", text):
            words.update(match.group(1).split())
        depends[project] = sorted(
            w for w in words if w in projects and projects[w] == projects[project] and w != project)
    return projects, depends


def with_dependents(names, depends):
    out = set(names)
    changed = True
    while changed:
        changed = False
        for project, deps in depends.items():
            if project not in out and out.intersection(deps):
                out.add(project)
                changed = True
    return out


def inside(path, directory):
    path = os.path.realpath(path)
    directory = os.path.realpath(directory)
    return os.path.commonpath([path, directory]) == directory and path != directory


def uninstall(project, project_dir, prefix, dry_run):
    """Delete what the project installed, as far as it can be known."""
    src = os.path.join(project_dir, "src")
    manifests = [
        os.path.join(src, project + "-build", "install_manifest.txt"),
        os.path.join(src, project, "install_manifest.txt"),
    ]
    for manifest in manifests:
        if os.path.isfile(manifest):
            with open(manifest) as f:
                files = [line.strip() for line in f if line.strip()]
            removed = 0
            for path in files:
                if not inside(path, prefix):
                    continue
                if os.path.lexists(path):
                    removed += 1
                    if not dry_run:
                        os.remove(path)
                    # Directories left empty go too: a versioned package
                    # directory, say.
                    parent = os.path.dirname(path)
                    while inside(parent, prefix) and os.path.isdir(parent) and not dry_run:
                        if os.listdir(parent):
                            break
                        os.rmdir(parent)
                        parent = os.path.dirname(parent)
            print(f"  {removed} installed files")
            return
    makefile = os.path.join(src, project, "Makefile")
    if project == "FFmpeg" and os.path.isfile(makefile) and os.name != "nt":
        print("  make uninstall")
        if not dry_run:
            subprocess.run(
                ["make", "uninstall"],
                cwd=os.path.join(src, project),
                stdout=subprocess.DEVNULL,
                check=True)
        return
    print("  no record of its installed files; they stay in the prefix")


def main():
    parser = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[1],
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ftk", default="ftk-Release", help="feather-tk's super build tree")
    parser.add_argument("--tl", default="tl-Release", help="tlRender's super build tree")
    parser.add_argument("--prefix", default="install-Release", help="the install prefix")
    parser.add_argument("--dry-run", action="store_true", help="say what would go, and leave it")
    parser.add_argument("names", nargs="+", metavar="NAME")
    args = parser.parse_args()

    projects, depends = read_projects()
    by_lower = {p.lower(): p for p in projects}
    names = []
    for name in args.names:
        project = by_lower.get(name.lower())
        if not project:
            sys.stderr.write(f"Unknown project: {name}\nProjects: {', '.join(sorted(projects))}\n")
            return 1
        names.append(project)

    trees = {"ftk": args.ftk, "tl": args.tl}
    for build, tree in trees.items():
        if not os.path.isdir(tree):
            sys.stderr.write(f"No {build} super build tree: {tree}\n")
            return 1
    if not os.path.isdir(args.prefix):
        sys.stderr.write(f"No install prefix: {args.prefix}\n")
        return 1

    for project in sorted(with_dependents(names, depends), key=str.lower):
        project_dir = os.path.join(trees[projects[project]], project)
        if not os.path.isdir(project_dir):
            continue
        print(f"{project}: {project_dir}")
        uninstall(project, project_dir, args.prefix, args.dry_run)
        if not args.dry_run:
            shutil.rmtree(project_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
