"""
PHX level / kit exporter for Blender 5.x
========================================

Two modes:

  MODE = "level"  Export the open level to
                    <out>/<name>.level.json   placement + entities + meta (the file the cook reads)
                    <out>/<name>.geo.glb      unique geometry only (ground, roof, anything not a kit piece)
                    <out>/components.schema.json
  MODE = "kit"    Export a purchased pack (open the pack's .blend) to
                    <out>/<name>.kit.glb            every piece, one node per piece
                    <out>/<name>.kit.manifest.json  piece name, bounds, triangles, materials

level.json layout (Blender space, Z up, metres):
  static_pieces  placed kit pieces with no identity: { piece name: [ {"t": [x,y,z], "q": [x,y,z,w]}, ... ] }
  entities       named things with components: [ {"name", "t", "q", "components": {...}}, ... ]
  Both use the same "t" (position) and "q" (rotation quaternion) fields.

HOW TO RUN
  In Blender: open the level .blend (or build it with the hall script), open this file
  in the Text Editor, set OUT_DIR below, press Alt+P.
  Headless:
    blender -b hall.blend --python phx_export_level.py -- --out export
    blender -b pack.blend --python phx_export_level.py -- --mode kit --name dungeon_arch --out export

The level file stays in Blender space (Z up, 1 unit = 1 m). The cook converts axes once.
Errors stop the export (nothing half-written is left behind); warnings are listed at the end.
"""

import contextlib
import hashlib
import json
import math
import os
import re
import sys

import bpy
from mathutils import Vector

# =============================================================================
# SETTINGS (command-line flags after "--" override these)
# =============================================================================
MODE = "level"                    # "level" or "kit"
OUT_DIR = "export"                # relative: next to the saved .blend, else next to this script
NAME = None                       # default: the .blend file name without extension, or "level"
EXPORT_GLB = True                 # write the unique-geometry glTF (level mode)
EXPORTER_VERSION = 1

EXPORT_COLLECTIONS = ("Level", "Lights", "Gameplay", "Roof")      # "Preview" is never exported
# piece name prefix -> kit id. These defaults are for running by hand from Blender. The build script
# overrides them from pipeline.toml with --kit <id>=<prefix> (one per kit), so the ids always match.
KIT_PREFIXES = {"MOD_": "dungeon_arch", "SM_PROP_": "dungeon_props"}
SKIP_PIECE = re.compile(r"^(UCX_|UBX_|UCP_)|_Collision$")          # collision meshes in packs

# =============================================================================
# COMPONENT SCHEMA: what a level entity may carry. Types: bool int float string vec3 color enum.
# The cook validates against the copy written to components.schema.json.
# The ONE rule: a custom property "Component.field" on an object adds that component to it.
# (Point lights also get PointLight automatically, filled from the Blender light.)
# =============================================================================
COMPONENTS = {
    "PointLight": {
        "color": {"type": "color", "default": [1.0, 1.0, 1.0]},
        "watts": {"type": "float", "default": 100.0, "min": 0.0},
        "radius": {"type": "float", "default": 0.1, "min": 0.0},
        "contributes_gi": {"type": "bool", "default": True},
        "flicker": {"type": "bool", "default": False},
    },
    "SpawnPoint": {
        "group": {"type": "enum", "values": ["player", "zombie", "loot", "generic"], "default": "generic"},
    },
    "GrassRegion": {
        "density": {"type": "float", "default": 1.0, "min": 0.0, "max": 1.0},
    },
    "GodRayWindow": {
        "width": {"type": "float", "default": 4.0, "min": 0.0},
        "height": {"type": "float", "default": 3.0, "min": 0.0},
    },
    "SkyOpening": {
        "size_x": {"type": "float", "default": 1.0, "min": 0.0},
        "size_y": {"type": "float", "default": 1.0, "min": 0.0},
    },
    "StaticMesh": {
        "piece": {"type": "string", "default": ""},
    },
    "Trigger": {
        "size": {"type": "vec3", "default": [1.0, 1.0, 1.0]},
        "once": {"type": "bool", "default": False},
    },
}

errors, warnings = [], []


def err(obj, msg):
    text = f"{getattr(obj, 'name', obj)}: {msg}"
    if text not in errors:
        errors.append(text)


def warn(obj, msg):
    warnings.append(f"{getattr(obj, 'name', obj)}: {msg}")


# =============================================================================
# PATHS AND ARGUMENTS
# =============================================================================
def script_folder():
    name = None
    try:
        name = os.path.basename(__file__)
        real = os.path.abspath(__file__)
        if os.path.isfile(real):
            return os.path.dirname(real)
    except NameError:
        pass
    texts = []
    shown = getattr(bpy.context.space_data, "text", None)
    if shown:
        texts.append(shown)
    texts += [t for t in bpy.data.texts if name and t.name == name]
    for t in texts:
        if t.filepath:
            f = bpy.path.abspath(t.filepath)
            if os.path.isfile(f):
                return os.path.dirname(f)
    return None


def parse_args():
    global MODE, OUT_DIR, NAME, KIT_PREFIXES
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    kit_args = {}
    i = 0
    while i < len(argv):
        if argv[i] == "--mode" and i + 1 < len(argv):
            MODE = argv[i + 1]; i += 2
        elif argv[i] == "--out" and i + 1 < len(argv):
            OUT_DIR = argv[i + 1]; i += 2
        elif argv[i] == "--name" and i + 1 < len(argv):
            NAME = argv[i + 1]; i += 2
        elif argv[i] == "--kit" and i + 1 < len(argv):
            kit_id, _, prefix = argv[i + 1].partition("=")
            if not kit_id or not prefix:
                raise RuntimeError(f"--kit expects <id>=<prefix>, got {argv[i + 1]!r}")
            kit_args[prefix] = kit_id; i += 2
        else:
            i += 1
    if kit_args:                          # any --kit replaces the built-in defaults
        KIT_PREFIXES = kit_args


def out_folder():
    if os.path.isabs(OUT_DIR):
        base = OUT_DIR
    else:
        blend_dir = os.path.dirname(bpy.data.filepath) if bpy.data.filepath else None
        root = blend_dir or script_folder()
        if not root:
            raise RuntimeError("Cannot place a relative OUT_DIR: save the .blend, open the script from disk, "
                               "or set OUT_DIR to an absolute path.")
        base = os.path.join(root, OUT_DIR)
    os.makedirs(base, exist_ok=True)
    return os.path.normpath(base)


def asset_name():
    if NAME:
        return NAME
    if bpy.data.filepath:
        return os.path.splitext(os.path.basename(bpy.data.filepath))[0]
    return "level"


# =============================================================================
# SMALL HELPERS
# =============================================================================
def r5(v):
    return round(float(v), 5) + 0.0


def vec(v):
    return [r5(c) for c in v]


def quat_xyzw(obj):
    q = obj.matrix_world.to_quaternion()
    return [r5(q.x), r5(q.y), r5(q.z), r5(q.w)]


def check_type(obj, comp, field, spec, value):
    """Return the value coerced to the schema type, or None after recording an error."""
    t = spec["type"]
    try:
        if t == "bool":
            if isinstance(value, (bool, int)) and value in (0, 1, True, False):
                return bool(value)
        elif t == "int":
            if float(value) == int(value):
                v = int(value)
                return v
        elif t == "float":
            v = float(value)
            if "min" in spec and v < spec["min"] or "max" in spec and v > spec["max"]:
                err(obj, f"{comp}.{field} = {v} is outside [{spec.get('min', '-inf')}, {spec.get('max', 'inf')}]")
                return None
            return r5(v)
        elif t == "string":
            return str(value)
        elif t in ("vec3", "color"):
            seq = [float(c) for c in value]
            if len(seq) == 3 or t == "color" and len(seq) == 4:
                return [r5(c) for c in seq[:3]]
        elif t == "enum":
            if value in spec["values"]:
                return str(value)
    except (TypeError, ValueError):
        pass
    err(obj, f"{comp}.{field} = {value!r} is not a valid {t}"
        + (f" (one of {spec['values']})" if t == "enum" else ""))
    return None


def build_component(obj, comp, preset):
    """Fill a component's fields: schema default < preset (from the object) < 'Comp.field' property."""
    schema = COMPONENTS[comp]
    out = {k: spec["default"] for k, spec in schema.items() if "default" in spec}
    out.update(preset)
    for key in obj.keys():
        if key.startswith(comp + "."):
            field = key[len(comp) + 1:]
            if field not in schema:
                err(obj, f"unknown field {key!r} (known: {', '.join(schema)})")
                continue
            out[field] = obj[key]
    result = {}
    for field, value in out.items():
        spec = schema.get(field)
        if spec is None:
            err(obj, f"unknown field {comp}.{field}")
            continue
        v = check_type(obj, comp, field, spec, value)
        if v is not None:
            result[field] = v
    return result


def dotted_components(obj):
    """Component names introduced only by 'Comp.field' properties."""
    found = []
    for key in obj.keys():
        if "." in key and not key.startswith(("_", "cycles")):
            comp = key.split(".", 1)[0]
            if comp in COMPONENTS and comp not in found:
                found.append(comp)
            elif comp not in COMPONENTS and comp[:1].isupper():
                err(obj, f"unknown component {comp!r} in property {key!r} (known: {', '.join(COMPONENTS)})")
    return found


def in_export_collection(obj):
    names = {c.name for c in obj.users_collection}
    if "Preview" in names:
        return None
    for n in names:
        if n in EXPORT_COLLECTIONS:
            return n
    return None


# =============================================================================
# LEVEL MODE
# =============================================================================
def piece_name_of(obj):
    p = obj.get("phx_piece")
    if p:
        return str(p)
    base = re.sub(r"\.\d{3}$", "", obj.data.name) if obj.data else ""
    if base.startswith(tuple(KIT_PREFIXES)) and obj.data.users > 1:
        warn(obj, f"no phx_piece property; guessing {base!r} from the mesh name")
        return base
    return None


def export_level():
    name = asset_name()
    out = out_folder()
    static_pieces = {}      # piece -> list of {"t": [x,y,z], "q": [x,y,z,w]}, the same transform shape as entities
    entities = []
    unique_objs = []
    seen_names = set()
    kits_used = set()
    bounds_min, bounds_max = [1e9] * 3, [-1e9] * 3

    def grow(p):
        for i in range(3):
            bounds_min[i] = min(bounds_min[i], p[i])
            bounds_max[i] = max(bounds_max[i], p[i])

    for obj in sorted(bpy.data.objects, key=lambda o: o.name):
        coll = in_export_collection(obj)
        if coll is None:
            continue
        if obj.parent is not None:
            warn(obj, "has a parent; world transform is used")
        loc = obj.matrix_world.translation
        scale = obj.matrix_world.to_scale()

        # ---- kit piece placement ------------------------------------------------
        # A piece becomes a named entity (so scripts can find it) when it has any "Component.field"
        # property; otherwise it is a static piece. A piece with no other component can be named by
        # adding StaticMesh.piece (set to the same name as phx_piece).
        piece_entity = None
        if obj.type == "MESH" and coll == "Level":
            piece = piece_name_of(obj)
            if piece:
                if max(abs(abs(c) - 1.0) for c in scale) > 1e-3 or min(scale) < 0:
                    err(obj, f"scale {tuple(round(c, 3) for c in scale)}: kit pieces need scale 1 (no flips, no stretch)")
                for prefix, kit in KIT_PREFIXES.items():
                    if piece.startswith(prefix):
                        kits_used.add(kit)
                extra = dotted_components(obj)
                if extra:
                    piece_entity = (piece, extra)
                else:
                    static_pieces.setdefault(piece, []).append({"t": vec(loc), "q": quat_xyzw(obj)})
                    grow(loc)
                    continue

        # ---- unique geometry ----------------------------------------------------
        if obj.type == "MESH" and coll in ("Level", "Roof") and not piece_entity and not dotted_components(obj):
            unique_objs.append(obj)
            continue

        # ---- entities -----------------------------------------------------------
        comps = {}
        if piece_entity:
            piece, extra = piece_entity
            comps["StaticMesh"] = build_component(obj, "StaticMesh", {"piece": piece})
            if comps["StaticMesh"].get("piece") != piece:
                err(obj, f"StaticMesh.piece {comps['StaticMesh'].get('piece')!r} does not match phx_piece {piece!r}")
            for comp in extra:
                if comp != "StaticMesh":
                    comps[comp] = build_component(obj, comp, {})
        else:
            if obj.type == "LIGHT":
                if obj.data.type != "POINT":
                    warn(obj, f"{obj.data.type} lights are not exported (only POINT)")
                    continue
                preset = {"color": list(obj.data.color), "watts": obj.data.energy, "radius": obj.data.shadow_soft_size}
                comps["PointLight"] = build_component(obj, "PointLight", preset)
            for comp in dotted_components(obj):
                if comp not in comps:
                    comps[comp] = build_component(obj, comp, {})
        if not comps:
            warn(obj, "not a kit piece, light or component carrier (no Component.field property); skipped")
            continue
        if obj.name in seen_names:
            err(obj, "duplicate entity name")
        seen_names.add(obj.name)
        if len(obj.name) > 64:
            err(obj, "name longer than 64 characters")

        ent = {"name": obj.name, "t": vec(loc), "q": quat_xyzw(obj), "components": comps}
        if "GrassRegion" in comps:
            if obj.type != "MESH":
                err(obj, "GrassRegion must be a flat mesh")
            else:
                polys = []
                mw = obj.matrix_world
                for poly in obj.data.polygons:
                    pts = [mw @ obj.data.vertices[i].co for i in poly.vertices]
                    if max(p.z for p in pts) - min(p.z for p in pts) > 0.05:
                        warn(obj, "GrassRegion face is not flat; z is averaged")
                    polys.append([[r5(p.x), r5(p.y)] for p in pts])
                    ent.setdefault("z", r5(sum(p.z for p in pts) / len(pts)))
                ent["polygons"] = polys
        entities.append(ent)
        grow(loc)

    # ---- unique mesh bounds + glTF -------------------------------------------------
    geo_file = None
    unique_stats = []
    for obj in unique_objs:
        mw = obj.matrix_world
        for corner in obj.bound_box:
            grow(mw @ Vector(corner))
        unique_stats.append({"name": obj.name, "tris": sum(len(p.vertices) - 2 for p in obj.data.polygons),
                             "shadow_only": bool(obj.get("phx_shadow_only", False))})
    if unique_objs and EXPORT_GLB:
        geo_file = f"{name}.geo.glb"

    if not static_pieces and not entities and not unique_objs:
        err("scene", "nothing to export (no objects in Level / Lights / Gameplay / Roof)")

    if errors:
        return None

    entities.sort(key=lambda e: e["name"])
    doc = {
        "format": "phx.level",
        "version": 1,
        "name": name,
        "space": "blender_z_up",
        "units": "m",
        "source": {"blend": os.path.basename(bpy.data.filepath) or None, "exporter": f"phx_export_level.py v{EXPORTER_VERSION}"},
        "kits": sorted(kits_used),
        "geometry": geo_file,
        "origin_bounds": {"min": vec(bounds_min), "max": vec(bounds_max)},
        "static_pieces": {k: static_pieces[k] for k in sorted(static_pieces)},
        "entities": entities,
        "unique_meshes": unique_stats,
        "stats": {"static_piece_count": sum(len(v) for v in static_pieces.values()), "piece_kinds": len(static_pieces),
                  "entities": len(entities), "unique_meshes": len(unique_objs)},
    }
    blob = json.dumps(doc, sort_keys=True, separators=(",", ":")).encode()
    doc["content_hash"] = hashlib.sha1(blob).hexdigest()

    with open(os.path.join(out, f"{name}.level.json"), "w") as f:
        json.dump(doc, f, indent=1)
    with open(os.path.join(out, "components.schema.json"), "w") as f:
        json.dump({"version": 1, "components": COMPONENTS}, f, indent=1)
    if geo_file:
        export_glb(os.path.join(out, geo_file), unique_objs, apply_modifiers=True)
    return doc, out


# =============================================================================
# MATERIALS
# Purchased packs use node setups glTF cannot express. Rewrite them, for the
# length of the export only, into ones that Blender's glTF exporter understands.
# =============================================================================
def active_surface(mat):
    """The material's output node and the node plugged into its Surface, either may be None."""
    out = next((n for n in mat.node_tree.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output), None)
    links = out.inputs["Surface"].links if out else ()
    return out, links[0].from_node if links else None


def input_node(socket):
    return socket.links[0].from_node if socket.is_linked else None


def rewrite_cutout(mat, out, mix, undo):
    """Mix(Transparent, Principled) by alpha -> Principled with its Alpha plugged in. Returns the Principled node, or None."""
    tree = mat.node_tree
    factor, first, second = mix.inputs[0], input_node(mix.inputs[1]), input_node(mix.inputs[2])
    if not (factor.is_linked and first and second and first.type == "BSDF_TRANSPARENT" and second.type == "BSDF_PRINCIPLED"):
        return None
    alpha = second.inputs["Alpha"]
    if alpha.is_linked:
        return None

    source = factor.links[0].from_socket
    added = None
    thresholded = source.node.type == "MATH" and source.node.operation == "GREATER_THAN"
    if mat.surface_render_method == "DITHERED" and not thresholded:
        # Dithered draws in the opaque pass, so export it as a cut-out (MASK), not as blended.
        added = tree.nodes.new("ShaderNodeMath")
        added.operation = "GREATER_THAN"
        added.inputs[1].default_value = 0.5
        tree.links.new(source, added.inputs[0])
        source = added.outputs[0]

    old_surface = out.inputs["Surface"].links[0].from_socket
    tree.links.new(source, alpha)
    tree.links.new(second.outputs[0], out.inputs["Surface"])

    def restore():
        tree.links.new(old_surface, out.inputs["Surface"])
        tree.links.remove(alpha.links[0])
        if added:
            tree.nodes.remove(added)
    undo.append(restore)
    return second


def rewrite_matte(principled, undo):
    """Specular 0 means no reflections, so roughness has no effect in Blender and is often left at 0.
    The engine has no specular value and would show that as a mirror. Roughness 1 is the closest match."""
    specular, roughness = principled.inputs["Specular IOR Level"], principled.inputs["Roughness"]
    metallic = principled.inputs["Metallic"]
    if any(i.is_linked for i in (specular, roughness, metallic)):
        return
    if specular.default_value > 0.0 or metallic.default_value > 0.0 or roughness.default_value == 1.0:
        return

    old = roughness.default_value
    roughness.default_value = 1.0

    def restore():
        roughness.default_value = old
    undo.append(restore)


@contextlib.contextmanager
def gltf_friendly_materials(objs):
    materials = {m for o in objs for m in o.data.materials if m and m.node_tree}
    undo = []
    try:
        for mat in sorted(materials, key=lambda m: m.name):
            out, surface = active_surface(mat)
            if surface and surface.type == "MIX_SHADER":
                surface = rewrite_cutout(mat, out, surface, undo) or surface
            if surface and surface.type == "BSDF_PRINCIPLED":
                rewrite_matte(surface, undo)
            else:
                warn(mat, "material is not a Principled BSDF or an alpha cut-out of one; check how it looks in the engine")
        yield
    finally:
        for restore in reversed(undo):
            restore()


def export_glb(path, objs, apply_modifiers):
    for o in bpy.context.view_layer.objects:
        o.select_set(False)
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    with gltf_friendly_materials(objs):
        bpy.ops.export_scene.gltf(
            filepath=path, export_format="GLB", use_selection=True, export_extras=True, export_yup=True,
            export_apply=apply_modifiers, export_cameras=False, export_lights=False, export_materials="EXPORT")


# =============================================================================
# KIT MODE
# =============================================================================
def export_kit():
    name = asset_name()
    out = out_folder()
    pieces = []
    objs = []
    for obj in sorted(bpy.data.objects, key=lambda o: o.name):
        if obj.type != "MESH" or SKIP_PIECE.search(obj.name):
            continue
        if any(c.name in ("Unity", "Unreal Engine") for c in obj.users_collection):
            continue
        objs.append(obj)
        mesh = obj.data
        local = [v.co for v in mesh.vertices]            # piece-local; the node's position in the pack is ignored
        if not local:
            warn(obj, "empty mesh")
            continue
        lo = [min(c[i] for c in local) for i in range(3)]
        hi = [max(c[i] for c in local) for i in range(3)]
        pieces.append({
            "piece": obj.name,
            "bbox_min": vec(lo), "bbox_max": vec(hi),
            "tris": sum(len(p.vertices) - 2 for p in mesh.polygons),
            "materials": [m.name for m in mesh.materials if m],
        })
    if not objs:
        err("scene", "no pieces found")
        return None
    manifest = {"format": "phx.kit", "version": 1, "name": name, "space": "blender_z_up", "units": "m",
                "glb": f"{name}.kit.glb", "pieces": pieces}
    with open(os.path.join(out, f"{name}.kit.manifest.json"), "w") as f:
        json.dump(manifest, f, indent=1)
    export_glb(os.path.join(out, f"{name}.kit.glb"), objs, apply_modifiers=False)
    return manifest, out


# =============================================================================
# MAIN
# =============================================================================
def main():
    parse_args()
    bpy.context.view_layer.update()       # objects made by a script have identity world matrices until this runs
    result = export_level() if MODE == "level" else export_kit()

    for w in warnings:
        print("  WARN:", w)
    if result is None:
        for e in errors:
            print("  ERROR:", e)
        msg = f"PHX export FAILED with {len(errors)} error(s); nothing was written."
        print(msg)
        if bpy.app.background:
            sys.exit(1)
        raise RuntimeError(msg)
    doc, out_path = result
    if MODE == "level":
        print(f"PHX level exported to {out_path}: {doc['stats']['static_piece_count']} static pieces of "
              f"{doc['stats']['piece_kinds']} pieces, {doc['stats']['entities']} entities, "
              f"{doc['stats']['unique_meshes']} unique meshes, hash {doc['content_hash'][:10]}")
    else:
        print(f"PHX kit exported to {out_path}: {len(doc['pieces'])} pieces")


if __name__ == "__main__":
    main()