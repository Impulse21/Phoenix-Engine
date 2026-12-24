"""PHX asset pipeline build script.

Reads a pipeline.toml, runs Blender headless to export kits and levels, then runs the cook
executable on the exported files. Anything whose inputs have not changed is skipped.

Usage:
    python phx_build.py --project Samples/Horde/pipeline.toml kit dungeon_arch
    python phx_build.py --project Samples/Horde/pipeline.toml level dungeon_hall
    python phx_build.py --project Samples/Horde/pipeline.toml all
    add --force to rebuild everything it touches
    add --export-only to run Blender and the exporter and stop there (no cook, no cache stamps)

pipeline.toml (committed; paths are relative to the toml file, absolute paths also work):

    [tools]
    cook     = "../../build/Tools/PhxCook/Release/PhxCook.exe"
    # exporter = "..."     optional; defaults to ../Blender/phx_export_level.py next to this script

    [kit.dungeon_arch]
    blend  = "${packs}/Fantastic_Dungeon_Pack_Architecture_BLEND.blend"
    prefix = "MOD_"          # piece-name prefix; levels use it to recognise this kit's pieces

    [level.dungeon_hall]
    blend = "Content/levels/dungeon_hall.blend"
    kits  = ["dungeon_arch"]

pipeline.local.toml (next to pipeline.toml, NOT committed; one per machine):

    [tools]
    blender = "C:/Program Files/Blender Foundation/Blender 5.0/blender.exe"

    [paths]
    packs = "D:/Fab/DungeonPacks"

The local file is read after the main file and its [tools] and [paths] entries win. Any string
containing ${name} is filled in from [paths]. If [tools] blender is set nowhere, the PHX_BLENDER
environment variable is tried, then 'blender' on the PATH.

Status: the Blender command line matches the tested exporter. The cook command line matches
Tools/PhxCook: a positional mode (kit / level), then engine CVars in -name=value form
(-cook_in, -cook_manifest, -cook_out). A non-zero exit code means the cook failed.
"""

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tomllib
from pathlib import Path

DEFAULT_EXPORTER = Path(__file__).resolve().parent.parent / "Blender" / "phx_export_level.py"


# ---------------------------------------------------------------------------
# Project: everything read from pipeline.toml, with paths made absolute
# ---------------------------------------------------------------------------

def read_toml(path):
    with open(path, "rb") as f:
        return tomllib.load(f)


def local_toml_path(toml_path):
    return toml_path.with_name(toml_path.stem + ".local.toml")


def fill_variables(text, variables, where):
    """Replace every ${name} in text with variables[name]."""
    def lookup(match):
        name = match.group(1)
        if name not in variables:
            sys.exit(f"{where}: '${{{name}}}' is not defined. Set '{name}' under [paths] in "
                     f"pipeline.local.toml (or pipeline.toml).")
        return str(variables[name])
    return re.sub(r"\$\{([A-Za-z0-9_]+)\}", lookup, text)


def load_project(toml_path, export_only=False):
    toml_path = Path(toml_path).resolve()
    if not toml_path.is_file():
        sys.exit(f"pipeline file not found: {toml_path}")
    raw = read_toml(toml_path)

    # Machine-specific settings: the local file overrides [tools] and [paths].
    local_path = local_toml_path(toml_path)
    local = read_toml(local_path) if local_path.is_file() else {}
    tools = {**raw.get("tools", {}), **local.get("tools", {})}
    variables = {**raw.get("paths", {}), **local.get("paths", {})}

    base = toml_path.parent

    def resolve(text, where):
        p = Path(fill_variables(text, variables, where))
        return p if p.is_absolute() else (base / p).resolve()

    if "blender" in tools:
        blender = resolve(tools["blender"], "[tools] blender")
    elif os.environ.get("PHX_BLENDER"):
        blender = Path(os.environ["PHX_BLENDER"])
    elif shutil.which("blender"):
        blender = Path(shutil.which("blender"))
    else:
        sys.exit(f"Blender not found. Set 'blender' under [tools] in {local_path.name}, "
                 f"or set the PHX_BLENDER environment variable.")

    if "cook" not in tools:
        sys.exit(f"[tools] cook is not set in {toml_path.name} or {local_path.name}")

    project = {
        "base": base,
        "blender": blender,
        "cook": resolve(tools["cook"], "[tools] cook"),
        "exporter": resolve(tools["exporter"], "[tools] exporter") if "exporter" in tools else DEFAULT_EXPORTER,
        "exported": base / "Cooked" / "exported",
        "cooked": base / "Cooked",
        "resources": base / "Cooked" / "resources",     # the engine mounts this at resources://
        "kits": {},
        "levels": {},
        "kits_done": set(),     # kits already handled in this run, so 'all' does not repeat them
        "export_only": export_only,
    }

    for name, entry in raw.get("kit", {}).items():
        if "blend" not in entry:
            sys.exit(f"{toml_path.name}: [kit.{name}] is missing 'blend'")
        project["kits"][name] = {"blend": resolve(entry["blend"], f"[kit.{name}] blend"),
                                 "prefix": entry.get("prefix")}

    for name, entry in raw.get("level", {}).items():
        if "blend" not in entry:
            sys.exit(f"{toml_path.name}: [level.{name}] is missing 'blend'")
        kits = entry.get("kits", [])
        for kit in kits:
            if kit not in project["kits"]:
                sys.exit(f"{toml_path.name}: level '{name}' uses unknown kit '{kit}'")
        if name in project["kits"]:         # cooked file names start with the kit or level name
            sys.exit(f"{toml_path.name}: '{name}' is both a kit and a level. Rename one of them.")
        project["levels"][name] = {"blend": resolve(entry["blend"], f"[level.{name}] blend"), "kits": kits}

    return project


def check_tools(project):
    """Fail early, with the setting to change, instead of deep inside a subprocess."""
    checks = [("blender", "[tools] blender / PHX_BLENDER"),
              ("exporter", "[tools] exporter")]
    if not project["export_only"]:                  # the cook is not needed just to export
        checks.append(("cook", "[tools] cook"))
    for key, setting in checks:
        if not project[key].is_file():
            sys.exit(f"{key} not found: {project[key]}\n  Check {setting}.")


# ---------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------

def require_file(path, what):
    if not path.is_file():
        sys.exit(f"{what} not found: {path}")


def hash_files(paths):
    h = hashlib.sha1()
    for path in paths:
        require_file(path, "input file")
        h.update(path.read_bytes())
    return h.hexdigest()


def is_up_to_date(stamp_path, key):
    return stamp_path.is_file() and stamp_path.read_text().strip() == key


def run(command):
    command = [str(c) for c in command]
    print("  >", " ".join(command))
    result = subprocess.run(command)
    if result.returncode != 0:
        sys.exit(f"command failed with exit code {result.returncode}: {command[0]}")


def run_blender_export(project, blend, mode, name, out_dir, kits=()):
    out_dir.mkdir(parents=True, exist_ok=True)
    command = [project["blender"], "-b", blend, "--python", project["exporter"], "--",
               "--mode", mode, "--out", out_dir, "--name", name]
    for kit in kits:                       # kit ids and prefixes come from pipeline.toml
        prefix = project["kits"][kit]["prefix"]
        if prefix:
            command += ["--kit", f"{kit}={prefix}"]
    run(command)


def list_files(folder, names):
    """Print each exporter output file with its size, so an export-only run shows what it made."""
    for name in names:
        path = folder / name
        if path.is_file():
            print(f"    wrote {path}  ({path.stat().st_size / 1024:.1f} KB)")


# ---------------------------------------------------------------------------
# Building one kit / one level
# ---------------------------------------------------------------------------

def kit_stamp_path(project, kit):
    return project["cooked"] / "kits" / f"{kit}.stamp"


def build_kit(project, name, force):
    if name in project["kits_done"]:
        return
    project["kits_done"].add(name)
    entry = project["kits"][name]
    out_dir = project["exported"] / "kits"
    glb = out_dir / f"{name}.kit.glb"
    manifest = out_dir / f"{name}.kit.manifest.json"

    if project["export_only"]:
        # Export only: always run the exporter, never touch the cook or the cache stamps.
        print(f"kit {name}: exporting")
        run_blender_export(project, entry["blend"], "kit", name, out_dir)
        require_file(glb, "exporter output")
        require_file(manifest, "exporter output")
        list_files(out_dir, [glb.name, manifest.name])
        return

    stamp = kit_stamp_path(project, name)
    key = hash_files([entry["blend"], project["exporter"], project["cook"]])

    if not force and is_up_to_date(stamp, key):
        print(f"kit {name}: up to date")
        return
    print(f"kit {name}: building")

    run_blender_export(project, entry["blend"], "kit", name, out_dir)
    require_file(glb, "exporter output")
    require_file(manifest, "exporter output")

    run([project["cook"], "kit", f"-cook_in={glb}", f"-cook_manifest={manifest}", f"-cook_out={project['resources']}"])

    stamp.parent.mkdir(parents=True, exist_ok=True)
    stamp.write_text(key)


def build_level(project, name, force):
    entry = project["levels"][name]
    out_dir = project["exported"] / "levels"

    if project["export_only"]:
        # Exporting a level needs no cooked kits: only the cook checks that its pieces exist.
        print(f"level {name}: exporting")
        run_blender_export(project, entry["blend"], "level", name, out_dir, entry["kits"])
        level_json = out_dir / f"{name}.level.json"
        require_file(level_json, "exporter output")
        list_files(out_dir, [level_json.name, f"{name}.geo.glb", "components.schema.json"])
        return

    # Kits first, so the level can check that its pieces exist.
    for kit in entry["kits"]:
        build_kit(project, kit, force)

    stamp = project["cooked"] / "levels" / f"{name}.stamp"
    kit_stamps = [kit_stamp_path(project, kit) for kit in entry["kits"]]
    key = hash_files([entry["blend"], project["exporter"], project["cook"]] + kit_stamps)
    prefixes = ",".join(f"{k}={project['kits'][k]['prefix']}" for k in entry["kits"])
    key = hashlib.sha1((key + prefixes).encode()).hexdigest()

    if not force and is_up_to_date(stamp, key):
        print(f"level {name}: up to date")
        return
    print(f"level {name}: building")

    run_blender_export(project, entry["blend"], "level", name, out_dir, entry["kits"])

    level_json = out_dir / f"{name}.level.json"
    require_file(level_json, "exporter output")

    run([project["cook"], "level", f"-cook_in={level_json}", f"-cook_out={project['resources']}"])

    stamp.parent.mkdir(parents=True, exist_ok=True)
    stamp.write_text(key)


# ---------------------------------------------------------------------------
# Command line
# ---------------------------------------------------------------------------

def parse_args(argv):
    parser = argparse.ArgumentParser(description="Build PHX kits and levels.")
    parser.add_argument("--project", default="pipeline.toml", help="path to pipeline.toml")
    parser.add_argument("--force", action="store_true", help="rebuild even if nothing changed")
    parser.add_argument("--export-only", action="store_true",
                        help="run Blender and the exporter only; skip the cook and the cache stamps")
    parser.add_argument("command", choices=["kit", "level", "all"])
    parser.add_argument("name", nargs="?", help="kit or level name (not used by 'all')")
    args = parser.parse_args(argv)

    if args.command == "all" and args.name:
        parser.error("'all' does not take a name")
    if args.command != "all" and not args.name:
        parser.error(f"'{args.command}' needs a name")
    return args


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    project = load_project(args.project, args.export_only)
    check_tools(project)

    if args.command == "kit":
        if args.name not in project["kits"]:
            sys.exit(f"unknown kit '{args.name}'. Known kits: {', '.join(project['kits']) or 'none'}")
        build_kit(project, args.name, args.force)

    elif args.command == "level":
        if args.name not in project["levels"]:
            sys.exit(f"unknown level '{args.name}'. Known levels: {', '.join(project['levels']) or 'none'}")
        build_level(project, args.name, args.force)

    else:
        for name in project["kits"]:
            build_kit(project, name, args.force)
        for name in project["levels"]:
            build_level(project, name, args.force)

    print("done")
    return 0


if __name__ == "__main__":
    sys.exit(main())