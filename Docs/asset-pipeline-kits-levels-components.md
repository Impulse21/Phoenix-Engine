# PHX Asset Pipeline: Kits, Levels and Components

Dec 9, 2026 · @Chris

## Goals and decisions

The pipeline turns Blender work into files the engine loads without knowing Blender exists: cooked kit assets, a level file, and a little unique geometry. This is a proposal. Items marked OPEN are yours to decide.

**Decisions carried over from earlier design chats**

- A kit (a purchased pack) is exported from Blender once as glTF, then cooked into one engine asset per piece.
- A level is exported as a placement file: which piece, where, which way. Pieces are referenced by name and never copied into the level.
- Python orchestrates the build. A C++ cook executable that shares engine headers writes the final binary formats.
- glTF is an interchange format only. The engine never loads glTF at runtime.
- Source files stay in Blender space (Z up, 1 unit = 1 m). The cook converts axes once, in one place.

**Goals**

- Repeated pieces stay static pieces: one mesh, one BLAS, many transforms.
- Gameplay markup (spawns, lights, grass regions, window openings, roof) travels in the level file as named entities with typed components.
- A bad export fails at export or cook time with the object name in the message, not at runtime.
- Re-cooking is incremental: unchanged inputs are skipped.

**Non-goals for now**

- Skinned meshes and animation. Characters will need their own path.
- Texture authoring or re-compression beyond what the cook already does for kit materials.
- Streaming or multi-chunk levels. One level file loads whole.

## Pipeline overview

*Diagram: Kits and levels take the same two steps before the engine loads them (pipeline · 2 source types, 3 steps, 1 build script)*

Every kit and every level goes export, cook, load. A level refers to its pieces by cooked mesh path, and the cook checks that each file exists, so kits cook first. The Python build script drives each step and skips whatever has not changed.

## Blender conventions the exporter relies on

The exporter reads only what the scripts and artists put in the file: object names, a few custom properties and the collection an object lives in. Everything else is ignored.

- **Units and axes:** 1 unit = 1 m, Z up, ground top at z = 0. The level is centred on the origin.
- **Collections:** `Level` (placed pieces and unique geometry), `Lights`, `Gameplay` (markers), `Roof` (shadow-only mesh) and `Preview` (cameras, preview sun and world; never exported).
- **Piece identity:** every placed kit piece carries a custom property `phx_piece` holding the pack's object name, for example `MOD_Floor_01_O_straight_med`. Object names such as `Floor_014` are for humans only. The level scripts set this property when they place a piece.
- **Instancing:** copies of one piece share one mesh datablock. A piece with its own unique mesh is treated as unique geometry and goes into the level glTF.
- **Transforms:** kit pieces use position and rotation only. Negative or non-uniform scale on a piece is an error, because it flips winding and breaks BLAS builds.
- **Markers:** empties and flat meshes with all ray visibilities off. They never appear in a render and never become geometry.

**Properties that become entities**

| Property | On | Becomes |
| --- | --- | --- |
| `phx_piece` | a mesh in `Level` | A placement of a kit piece, which is a static piece |
| `phx_shadow_only` | a unique mesh in `Level` or `Roof` | Geometry flag: kept in the BVH, skipped by the raster pass |
| `Component.field` | any object | Adds that component and makes the object an entity. Object names are only labels |
| none | a point light in `Lights` | A `PointLight` entity, filled from the Blender light |

## Setting up a Blender level: rules and workflows

The exporter looks at three things on each object: which collection it is in, its custom properties, and sometimes its name. This section is the short version of the rules, then the steps for the jobs you will actually do.

### The rules in one place

1. **Only four collections are exported:** `Level`, `Lights`, `Gameplay` and `Roof`. Anything else, including `Preview`, is ignored.
2. **A kit piece** is a mesh in `Level` that carries the custom property `phx_piece`, set to the pack’s object name (for example `MOD_Floor_01_O_straight_med`). It becomes a static piece. Scale must be 1, with no flips and no stretch.
3. **A light** is a point light. Its colour, power and radius are exported. Other light types are skipped with a warning.
4. **Anything else becomes an entity only if something says so.** The only way to say so is a Component.field custom property.
5. **Everything unrecognised is skipped with a warning,** so a stray object never breaks an export.

### One way to make an entity

An object becomes an entity only through `Component.field` custom properties, for example `SpawnPoint.group = zombie`. Object names are labels and mean nothing to the exporter. The older routes are gone from the exporter and the hall generator: name patterns such as `ZombieSpawn_03`, the `phx_marker` property, flat properties such as `density`, and `phx_entity`. An object that uses only those is skipped with a warning.

The only exceptions are not about entities. `phx_piece` says which kit piece a mesh is, `phx_shadow_only` flags geometry, and a point light needs no property because its colour, power and radius come from the light itself.

### Workflow A: build a level from kit pieces

1. Open the level `.blend` and make sure the four collections exist.
2. Bring pieces in with File > Append, choosing the objects from the pack’s `.blend` files.
3. Duplicate with Alt+D (linked duplicate), so copies share one mesh. That is what keeps the static piece count high and the draw cost low.
4. Set `phx_piece` on each placed piece. If it is missing, the exporter falls back to the mesh name when it starts with a prefix from `pipeline.toml`, and warns that it guessed.
5. Keep scale at 1 and use only position and rotation.

The level scripts do steps 2 to 5 for you. I have tested the exporter on scenes the scripts built. I have not tested a level placed entirely by hand in Blender.

### Workflow B: add lights, spawns and other gameplay objects

- **Light:** add a point light in `Lights`. Optional extra properties such as `PointLight.flicker = true`.
- **Spawn point:** add an empty in `Gameplay` and set `SpawnPoint.group` to `player`, `zombie`, `loot` or `generic`.
- **Grass region:** add a flat mesh in `Gameplay`, set `GrassRegion.density` (0 to 1), and turn all its ray visibilities off so it never renders.
- **God ray window, sky opening:** empties in `Gameplay` with `GodRayWindow.width` and `GodRayWindow.height`, or `SkyOpening.size_x` and `SkyOpening.size_y`.
- **Trigger volume:** an empty with `Trigger.size` and, optionally, `Trigger.once`.
- **A placed piece that needs a name for scripts** (a door, a lever): give it any `Component.field` property. If it has no other component, add `StaticMesh.piece` set to the same name as its `phx_piece`. A mismatch is an error.

### Workflow C: unique level geometry

A mesh in `Level` or `Roof` that is not a kit piece (the courtyard ground, the roof) is exported once into the level’s glTF. For shadow-only geometry such as the roof, set `phx_shadow_only = true`, and turn off camera visibility so it still casts shadows.

### Workflow D: the hall generator

Install the PHX Level Tools add-on, set the pack folder once in its preferences, then use the PHX tab in the 3D View sidebar. It builds a hall that follows every rule above, so it is the best example to open and inspect. Save the result as a `.blend` and list it as a level in `pipeline.toml`.

### Workflow E: export and build

You do not run the exporter by hand. `phx_build.py level <name>` runs Blender headless, runs the exporter with the right kit prefixes from `pipeline.toml`, and passes the result to the cook. Errors stop the export and list every offending object by name. Run the exporter from the Text Editor only when you are debugging it.

### Workflow F: a new component

Follow the four-step recipe in the Components section. Blender needs nothing installed for it. The component exists as soon as the schema knows it and an object carries a `Component.field` property.

## Kit export

Each purchased pack is exported once with the exporter's kit mode, giving one glTF and one manifest. Run it again only when the pack changes. On the dungeon props pack it took about 5 seconds headless and produced 338 pieces in a 58 MB `.glb`.

```
blender -b Fantastic_Dungeon_Pack_Props_BLEND.blend --python phx_export_level.py -- --mode kit --name dungeon_props --out export
```

- **One node per piece**, named exactly as the pack names its object. That name is the piece's permanent ID and what `phx_piece` and the level file refer to.
- **Mesh data is piece-local.** The node transform is the pack's showcase layout and the cook ignores it. Pivots stay as the pack authored them (floor tile corner, wall end, prop base centre).
- **Collision meshes are left out** (`UCX_*`, `*_Collision`, and the pack's Unity and Unreal collections).
- **Materials export by name.** The cook deduplicates them across pieces and across kits.

The manifest is what the cook and the level validator read. A piece entry looks like this:

```json
{ "piece": "MOD_Wall_01_E_straight_large",
  "bbox_min": [0.0, -0.5, 0.0], "bbox_max": [4.0, 0.0, 5.7],
  "tris": 12, "materials": ["M_ENV_MOD_Wall"] }
```

**What the cook makes from a kit**

- One mesh asset per piece with a BLAS-ready vertex and index layout.
- One material asset per distinct material, referenced by index from each piece.
- No table from piece name to mesh is needed. A piece always cooks to `resources://meshes/<kit>_<piece>.phxmsh`, so its path follows from its name, and still does once the files are packed into a pak.

**Licence note.** Pack source files, exported glTF and thumbnails belong in `.gitignore`. Cooked output is derived from licensed content, so keep it out of public repositories too.

OPEN: multi-part props (chest and lid, cart and wheels) arrive as separate nodes. Either the manifest gains a small `compound` table that names the parts and their offsets, or the level scripts place the parts individually as they do now.

## Level files

A level exports as two files plus a shared schema. The test hall produced a 48 KB `dungeon_hall.level.json` (402 static pieces of 62 piece kinds, 56 entities) and an 18 KB `dungeon_hall.geo.glb` holding two unique meshes.

| File | Holds | Written by |
| --- | --- | --- |
| `<name>.level.json` | Meta, piece placements, entities with components | Exporter, level mode |
| `<name>.geo.glb` | Meshes that are not kit pieces: ground, roof, terrain | Exporter, level mode |
| `components.schema.json` | Component names, field types, defaults, ranges | Exporter (copy of its schema) |

**Top-level keys of `level.json`**

| Key | Meaning |
| --- | --- |
| `format`, `version` | `phx.level`, 1. The cook refuses versions it does not know. |
| `name` | Level name; also the output file stem. |
| `space`, `units` | `blender_z_up`, `m`. Positions and rotations are exactly as in Blender. |
| `source` | Blend file name and exporter version, for debugging only. |
| `kits` | Kit IDs the level uses, so the cook can check each kit manifest is present. |
| `geometry` | Name of the unique-geometry glb, or null. |
| `origin_bounds` | Min and max of piece origins and unique meshes. Not piece extents. |
| `static_pieces` | Piece name to a list of `{"t": [x, y, z], "q": [x, y, z, w]}`, the same transform shape as entities. |
| `entities` | Named things with components (below). |
| `unique_meshes` | Triangle count and `shadow_only` flag for each mesh in the glb. |
| `content_hash` | SHA-1 of the content; the cook skips unchanged levels. |

**Static pieces are grouped by piece.** The cook can fill one buffer and one BLAS reference per piece without sorting. Static pieces have no names here; they are positions only. A piece that a script must find (a door, a lever) is not a plain static piece: it becomes an entity with a `StaticMesh` component and a name. The same piece can therefore appear in either list, depending on whether it was given an identity. At runtime both become entities. Static pieces get no name and a `Static` flag, so the renderer builds the static acceleration structure from them once.

A static piece and an entity share the `t` and `q` fields:

```json
"static_pieces": {
  "MOD_Column_01_large": [
    {"t": [-6.0, -14.0, 0.0], "q": [0, 0, 0, 1]},
    {"t": [ 6.0, -14.0, 0.0], "q": [0, 0, 0, 1]}
  ]
}
```

`t` is the position in metres. `q` is the rotation as a quaternion in x, y, z, w order. `[0, 0, 0, 1]` means no rotation. A quarter turn around the vertical axis is `[0, 0, 0.70711, 0.70711]`.

**Entities** carry a name, a transform and a map of components:

```json
{ "name": "Light_01", "t": [-3.0, 18.4, 4.2], "q": [0, 0, 0, 1],
  "components": { "PointLight": { "color": [1.0, 0.45, 0.14], "watts": 260.0,
                                  "radius": 0.2, "contributes_gi": true, "flicker": true } } }

{ "name": "GrassRegion_01", "t": [0, 0, 0], "q": [0, 0, 0, 1], "z": 0.01,
  "polygons": [[[9.5, -11.0], [22.5, -11.0], [22.5, -4.0], [9.5, -4.0]]],
  "components": { "GrassRegion": { "density": 1.0 } } }
```

**Axis conversion happens once, in the cook.** Blender (x, y, z) becomes (x, z, -y), the same mapping as the glTF exporter. A quaternion (x, y, z, w) becomes (x, z, -y, w). Both files stay in Blender space so the two cannot disagree.

**The unique-geometry glb** holds only meshes with no kit piece behind them: the courtyard ground and the shadow-only roof in the test hall. Custom properties travel as glTF extras; the roof carries `phx_shadow_only = true`. The cook turns each mesh into a normal mesh asset and tags the roof so the raster pass skips it and the BVH keeps it.

**Gameplay rules do not live here.** Win conditions, weapons and wave logic belong to the Luau scripts, which refer to entities by name. The level file only says what exists and where.

## Level-specific assets and terrain

Anything that belongs to one level and has no kit piece behind it is level-owned: terrain, ground, the roof, one-off set pieces, level-only materials. It exports in the level's own files, cooks into the level's bundle and unloads with the level. The test hall already works this way for its courtyard ground and roof.

| Asset kind | Lives in | Owned by | Status |
| --- | --- | --- | --- |
| Kit piece | Kit glb, then its own mesh file | The kit, shared by every level | Exporter built |
| Unique mesh (ground, roof, set piece) | `<name>.geo.glb` | The level | Exporter built |
| Level-only material and textures | Inside the geo glb | The level | Exported with the glb; sharing by name is a cook decision |
| Terrain heightfield | `<name>.terrain.r16` plus a `Terrain` entity | The level | Proposed, not built |
| Markers (grass, spawns, windows) | Entities in `level.json` | The level | Exporter built |

**Terrain has three options**

| Option | How it works | Good for | Cost |
| --- | --- | --- | --- |
| Mesh terrain | Sculpted in Blender, exported as a unique mesh in the geo glb, one BLAS in the static BVH | Small levels, cliffs, caves, overhangs. Nothing new to build | Grass has no height source except a BVH ray cast at load. No LOD or tiling. Blend weights must ride on vertex data |
| Heightfield | A 16-bit height grid exported from Blender, plus a `Terrain` entity. The engine builds the mesh and BLAS from the grid at load | Outdoor ground. Grass and gameplay sample height directly. Small file. Tiling and LOD are possible later | No overhangs or caves. Needs new exporter code and one new cook function |
| Hybrid | Heightfield for the ground, ordinary unique meshes for cliffs and ruins that sit on it | A village with ruins and rock faces | Both paths to maintain, and seams where they meet |

The first dungeon levels have flat ground, so none of this blocks them. A reasonable order is mesh terrain for the first outdoor test level, because it needs nothing new, and a heightfield when grass over uneven ground starts to matter. That choice is yours.

**Heightfield export (proposed, not built).** An object named `Terrain`, or one with a `Terrain.field` property, is sampled by ray casts straight down on a regular grid across its bounds. The exporter writes the 16-bit grid to `<name>.terrain.r16` and a Terrain entity with these fields:

| Field | Meaning |
| --- | --- |
| `origin` | World position of the grid's first corner, in Blender space |
| `size_x`, `size_y` | Extent in metres |
| `cells_x`, `cells_y` | Grid resolution |
| `z_min`, `z_max` | Height range that the 16-bit values map onto |
| `file` | Name of the raw height file |

With a heightfield, the grass samples it under every blade. A `GrassRegion` then needs only its polygon, and its `z` field becomes a fallback.

**Rules that apply to all level-owned geometry**

- Each unique mesh costs one BLAS, where each kit piece costs one for all its copies. The hall has 2 unique meshes against 62 piece kinds. Merge small one-off meshes in Blender, and let the exporter's stats line show the count.
- Textures used by only one level stay in that level's glb. A texture two levels need belongs in a kit.
- Terrain and unique meshes go into the static BVH like any other geometry. Only shadow-only meshes, such as the roof, are kept out of the raster pass.
- Terrain counts toward `origin_bounds`, so the level's extent stays correct.

## Components

A component is a name plus a flat list of typed fields. Blender only ever supplies the values. The exporter checks them against the schema, and the cook turns each one into the engine's plain struct. Each entity in the level file is a transform plus a map of components.

| Component | Fields | Used for | Authored in Blender as |
| --- | --- | --- | --- |
| Tag (implicit) | name hash from the entity name | Script events and `find(tag)` by name | The object's name |
| StaticMesh | `piece` | A kit piece a script or system must find | A kit piece with `StaticMesh.piece` set to its `phx_piece` name |
| PointLight | `color`, `watts`, `radius`, `contributes_gi`, `flicker` | Lights, GI contribution, flicker | A point light object, no property needed |
| SpawnPoint | `group`: player, zombie, loot, generic | Spawning and loot placement | An empty with `SpawnPoint.group` |
| GrassRegion | `density` 0 to 1, plus polygons | Mesh-shader grass | A flat mesh with `GrassRegion.density` |
| GodRayWindow | `width`, `height` | Light-shaft effects at windows | An empty with `GodRayWindow.width` and `.height` |
| SkyOpening | `size_x`, `size_y` | Sky ambient, probes, rain | An empty with `SkyOpening.size_x` and `.size_y` |
| Trigger | `size` (vec3), `once` | Script events on enter | Any empty with `Trigger.size` set |

Transform is implicit on every entity. The roof is not a component: it is a mesh flagged shadow-only in the glb.

**Field types:** `bool`, `int`, `float` (optional min and max), `string`, `vec3`, `color`, `enum`. A wrong type, a value out of range, an unknown field or an unknown component stops the export and names the object.

**Adding a component to an object** needs no script change. Add a custom property named `Component.field` in Blender's Object properties panel, for example `Trigger.size` as a float array of length 3, `6, 6, 3`. Omitted fields take the schema default.

**Defining a new component** takes four steps:

1. Add its entry (fields, types, defaults) to `COMPONENTS` in the exporter. The exporter writes the schema file next to the level.
2. Add its ID to `WorldComponentId` and its struct in C++, with the usual `static constexpr u32 ID`.
3. Write one plain function in the cook that converts the JSON fields to that struct, and one in the engine that attaches it when a level loads. A table of name, ID and the two functions replaces any base class.
4. If artists need a name prefix for it, add one line to `KINDS` in the exporter.

A sketch of steps 2 and 3. The type names (\`JsonValue\`, \`ByteWriter\`, \`World\`) are placeholders for whatever the engine and cook already have:

```cpp
struct PointLightComponent {
    static constexpr u32 ID = WorldComponentId::PointLight;
    float color[3];
    float watts;
    float radius;
    u8 contributes_gi;
    u8 flicker;
};

void Cook_PointLight(const JsonValue& fields, ByteWriter& out);       // cook: JSON fields to bytes
void Attach_PointLight(World& world, EntityId e, ByteReader& in);     // engine: bytes to component
```

## Blender export script

`phx_export_level.py` is one file with two modes, kit and level. It runs from Blender's Text Editor (Alt+P) or headless. The hall script `phx_dungeon_hall.py` now tags every placed piece with `phx_piece`, so the hall exports without edits.

```
# level (the open .blend, or a level built by script)
blender -b hall.blend --python phx_export_level.py -- --out export

# kit (open the pack's own .blend)
blender -b pack.blend --python phx_export_level.py -- --mode kit --name dungeon_arch --out export
```

A relative `--out` resolves next to the saved `.blend`, or next to the script when the file is unsaved. The script calls a view-layer update first, because objects created by a script have identity world matrices until one runs. Without it every position came out as zero.

**What it checks.** Errors stop the export before any file is written, with the object name in the message. In the headless run the exit code is 1.

| Check | Result |
| --- | --- |
| Piece scale is not 1, or is negative | Error |
| Component field has the wrong type or is out of range | Error |
| Unknown component or unknown field in a `Component.field` property | Error |
| Duplicate entity name, or a name over 64 characters | Error |
| `GrassRegion` is not a mesh | Error |
| Nothing found in the export collections | Error |
| No `phx_piece`, but the mesh name looks like a kit piece | Warning, mesh name used |
| Spot, area or sun light | Warning, not exported |
| Object has a parent | Warning, world transform used |
| Object is none of piece, light, marker or component carrier | Warning, skipped |

**What was tested** (Blender 5.3, headless):

- The hall exported 402 static pieces of 62 piece kinds, 56 entities and 2 unique meshes. Light, spawn, grass-region, window and sky-opening entities came out with the expected components and defaults.
- A deliberately broken copy (scale -1 on a floor tile, density 5, a misspelt field, an unknown component) reported all four errors, exited 1 and wrote nothing.
- Giving a piece a `StaticMesh.piece` property and a `Trigger.once` property produced a StaticMesh entity with a Trigger component, and a separate empty with `Trigger.size` produced a Trigger entity. Old-style objects (`phx_marker` only) were skipped with a warning.
- Kit mode on the props pack wrote 338 pieces in about 5 seconds.

**Not covered yet**

- The glTF files were written but not read back or loaded by a cook, because the cook does not exist yet.
- Parent hierarchies are flattened, and animation is ignored.
- Only point lights are exported.
- The exporter does not look at object visibility. Anything in `Level`, `Lights`, `Gameplay` or `Roof` is exported.

## Invoking the pipeline: kits versus levels

A `.blend` file does not say what it is. The same exporter handles both, so the build has to be told. The command names the type, and a small `pipeline.toml` lists the inputs so nobody types paths. The exporter and the build script (`phx_build.py`) are both written. I tested the build script with stand-in programs for Blender and the cook, not the real ones. The cook’s own command line is still a proposal, because the cook does not exist yet.

|  | Kit (a pack) | Level |
| --- | --- | --- |
| Source | Purchased pack `.blend`, read only | Your own level `.blend` |
| Exporter mode | `--mode kit` | `--mode level` (default) |
| Exporter output | `<name>.kit.glb` and `<name>.kit.manifest.json` | `<name>.level.json`, `<name>.geo.glb`, `components.schema.json` |
| Cook output | Mesh, material and texture files | The same for the level's own geometry, plus the binary level file |
| Cache key | Hash of the kit `.glb` | Hash of `level.json` and `geo.glb`, plus the kits it names |
| Depends on | Nothing | The cooked meshes of every kit it uses |
| Changes | Rarely, when a pack updates | Every editing session |

**Commands**

- `phx_build.py --project Samples/Horde/pipeline.toml kit dungeon_arch` exports and cooks one kit.
- `phx_build.py --project Samples/Horde/pipeline.toml level dungeon_hall` exports and cooks one level. It builds the kits the level lists first, so a level never runs against a missing or stale kit.
- `phx_build.py --project Samples/Horde/pipeline.toml all` cooks every kit first, then every level. Anything whose hash is unchanged is skipped.
- Add `--force` to rebuild what the command touches even if nothing changed. Without `--project`, the script looks for `pipeline.toml` in the current folder.

Under the hood each command runs Blender headless with the matching mode: `blender -b <file.blend> --python phx_export_level.py -- --mode kit --out <dir> --name <name>`. Swap `kit` for `level` for a level. For a level, the script also adds `--kit <id>=<prefix>` for each listed kit that has a `prefix`, so the kit ids in `level.json` always match the names in `pipeline.toml`.

**Build files: pipeline.toml and pipeline.local.toml**

Each game has its own `pipeline.toml`, next to its content (for example `Samples/Horde/pipeline.toml`). It is committed and lists each input once with its type. Paths in it are relative to the file, and `${packs}` stands for the folder that holds the purchased packs on the current machine.

```toml
# Samples/Horde/pipeline.toml (committed)
[tools]
cook = "../../build/Tools/PhxCook/Release/PhxCook.exe"

[kit.dungeon_arch]
blend  = "${packs}/Fantastic_Dungeon_Pack_Architecture_BLEND.blend"
prefix = "MOD_"

[kit.dungeon_props]
blend  = "${packs}/Fantastic_Dungeon_Pack_Props_BLEND.blend"
prefix = "SM_PROP_"

[level.dungeon_hall]
blend = "Content/levels/dungeon_hall.blend"
kits  = ["dungeon_arch", "dungeon_props"]
```

The second file holds what differs per machine. It is read after the first and its `[tools]` and `[paths]` entries win. It is not committed.

```toml
# Samples/Horde/pipeline.local.toml (not committed)
[tools]
blender = "C:/Program Files/Blender Foundation/Blender 5.0/blender.exe"

[paths]
packs = "D:/Fab/DungeonPacks"
```

The `kits` list is what lets the build order the work and know which kits a level depends on. A change to a kit rebuilds every level that lists it. The `prefix` is the start of that kit’s piece names, such as `MOD_`. The exporter uses it to recognise a piece and to report which kits a level uses. A kit with no prefix is left out, and its pieces then need the `phx_piece` property.

**Decided: the manifest declares the type.** Whether an input is a kit or a level comes from its section in `pipeline.toml`, not from a folder name or a property inside the `.blend`. A purchased pack never needs editing.

**Machine-specific settings.** The script finds Blender in this order: `[tools] blender` in either file, then the `PHX_BLENDER` environment variable, then `blender` on the PATH. It does not search install folders, because the folder name changes with each Blender version. At start-up it checks that Blender, the cook and the exporter exist, and names the setting to change if one is missing. An undefined `${name}` also stops the build and names the entry that used it.

**What to ignore in git:**

```
# PHX pipeline
**/pipeline.local.toml
**/Cooked/

# Blender backup files
*.blend1
*.blend2

# Purchased packs, if you keep them inside the repo (Fab licence)
**/Content/source/
```

The level `.blend` files are binary. If they change a lot, consider Git LFS for `Content/levels/*.blend`.

**Guards (proposed, not built)**

- Level mode refuses a file with no entities and no `phx_piece` static pieces, and kit mode refuses a file that has them. Either mix-up then fails with a plain message instead of exporting something wrong.
- The exported files record their own type, so the cook can reject a kit file passed as a level.

**The hall generator add-on.** The PHX Level Tools add-on only builds test scenes inside Blender. It is not part of this pipeline. You save the generated scene as a `.blend`, list it as a level in the manifest, and the build treats it like any other level.

## Cook step, runtime formats and caching

The cook is a C++ executable that reads the exporter's files and writes the engine's binary formats. A Python build script decides what is stale and calls it. File extensions and layouts below are provisional.

| Part | Python build script | C++ cook executable |
| --- | --- | --- |
| Run Blender headless for each source `.blend` | Yes | No |
| Hash inputs, decide what is stale, order the work | Yes | No |
| Check JSON against `components.schema.json` | Yes, fast fail with object names | Yes, again on load |
| glTF to mesh and material assets | No | Yes |
| Write binary level files | No | Yes |
| Axis conversion | No | Yes, once |

**Cooking a kit** gives one mesh asset per piece, one asset per distinct material, and one per texture. It is keyed by the hash of the kit `.glb`.

**Cooking a level**

1. Validate `level.json` against the schema and the format version.
2. Resolve every piece name to its cooked mesh path. A piece with no cooked file is an error, and all of them are listed at once.
3. Convert axes: positions and rotations from Blender space to engine space, once.
4. Cook the meshes in the geo `.glb`. A mesh flagged `shadow_only` is tagged so the raster pass skips it and the BVH keeps it.
5. Write the level file: a header with version and hash, then static piece groups (mesh path, count, transforms), then the entity table (name hash, transform, component blobs keyed by component ID), then grass polygons.
6. Write a dependency list of the kits and glbs used, so a changed kit re-cooks every level that uses it.

**At load time**

- Static pieces load as entities with a transform, a `StaticMesh` component and a `Static` flag, and no name. The static TLAS is built once from them. Each piece has one BLAS shared by all its copies, so 402 hall static pieces need 62 BLAS builds.
- The shadow-only roof goes into the BVH and not into the raster pass. Sun rays under the roof are blocked and only windows and the courtyard let light in.
- Entities become engine entities. Each component blob goes through its `Attach_` function. Scripts reach entities by name hash.
- `GrassRegion` polygons and density feed the mesh-shader grass. `SkyOpening` and `GodRayWindow` feed the lighting and shaft passes.

**Caching.** A level is re-cooked when its `content_hash`, any kit it depends on, or the cook's own version changes. A kit is re-cooked when the hash of its `.glb` changes. Exporter output and cooked output both go in `.gitignore`.

```
phoenix-engine/
  PhxEngine/            engine library (runtime only)
  Tools/
    PhxCook/            the cook executable (CMake target)
    Pipeline/           phx_build.py
    Blender/            phx_export_level.py, phx_level_tools/ (the add-on)
  Samples/Horde/
    pipeline.toml       committed
    pipeline.local.toml per machine, not committed
    Content/levels/     level .blend files
    Cooked/             not committed
      exported/kits/    exporter output: kit glb + manifest
      exported/levels/  exporter output: level json + geo glb
      resources/        cooked files of every kit and level, mounted at resources://
      kits/             one .stamp file per kit
      levels/           one .stamp file per level

Purchased packs: anywhere on the machine, named by ${packs}
```

### Cooked level: JSON first, binary later

The cook does not have to write binary for a level. A level is mostly metadata, so the first runtime format can be a resolved JSON file, with binary added later behind the same cook command once a profile or a very large level asks for it. Meshes and textures stay binary. Where earlier text in this section says the cook writes binary level files, read it as the later step. This is a proposal, and the IDs and hashes below are illustrative.

What the cook has already done by the time the file is written:

- Piece names are resolved to cooked mesh paths. An optional `debug_name` is kept for reading.
- Axes are converted once, from Blender Z up to engine Y up. Positions go `(x, y, z)` to `(x, z, -y)` and quaternions `(x, y, z, w)` to `(x, z, -y, w)`. Grass points follow the same mapping.
- A `counts` block comes first, so the allocator can size itself after parsing.
- The kit hashes it was cooked against are stored, so a re-cooked kit is caught on load.
- Each entity carries a `name_hash`. The cook fails if two names in one level collide.
- Component fields are copied as the exporter wrote them. `watts` is still Blender watts until the light-unit question below is decided.

64-bit IDs are written as hex strings, because JSON numbers are doubles and would lose precision.

```json
{
 "format": "phx.level.cooked", "version": 1, "cook_version": 1,
 "name": "dungeon_hall",
 "content_hash": "5fa7e656a3f4...",
 "kit_deps": [
  {"kit": "dungeon_arch",  "hash": "9c1e04..."},
  {"kit": "dungeon_props", "hash": "b27d51..."}
 ],
 "counts": {
  "static_piece_groups": 62, "static_pieces": 402,
  "entities": 56, "components": 61,
  "grass_polygons": 2, "unique_meshes": 2
 },
 "static_piece_groups": [
  {"piece": "0x3fa91c07d2e45b10",
   "debug_name": "MOD_Column_01_large",
   "transforms": [
    {"t": [-6.0, 0.0, 14.0], "q": [0, 0, 0, 1]},
    {"t": [ 6.0, 0.0, 14.0], "q": [0, 0, 0, 1]}
   ]}
 ],
 "entities": [
  {"name": "Light_01", "name_hash": "0x7c21e9a4",
   "t": [-3.0, 4.2, -18.4], "q": [0, 0, 0, 1],
   "components": {
    "PointLight": {"color": [1.0, 0.45, 0.14], "watts": 260.0,
                   "radius": 0.2, "contributes_gi": true, "flicker": true}
   }}
 ],
 "grass": [
  {"height": 0.01, "density": 1.0,
   "points": [[9.5, 11.0], [22.5, 11.0], [22.5, 4.0], [9.5, 4.0]]}
 ],
 "unique_meshes": ["0x51d3a8e0b9c47f21", "0x0be6c2f4a1d83950"]
}
```

**Binary later.** The binary file would hold the same content in the same order: a fixed header with the counts, section offsets and kit hashes, then flat arrays of static piece groups, static pieces (position and quaternion), entities, component references and blobs, grass polygons and an optional string table. Names are dropped from component fields and read by position through the component field tables. A loader written for the JSON can keep the same structs and counts, which is why swapping later is cheap.

```cpp
struct LevelHeader {
    u32 magic;              // 'PHXL'
    u32 format_version;     // refuse to load on mismatch, re-cook instead
    u32 cook_version;
    u8  content_hash[20];
    u32 static_piece_group_count, static_piece_count;
    u32 entity_count, component_count, component_blob_bytes;
    u32 grass_polygon_count, grass_point_count;
    u32 unique_mesh_count, string_bytes;
    u32 off_groups, off_static_pieces, off_entities, off_components,
        off_blobs, off_grass, off_unique_meshes, off_strings;
    u32 kit_dep_count;      // then kit_dep_count x { u32 kit_id; u8 hash[20]; }
};
```

**Component blobs.** Write fields one by one through a per-component field table (name, type, offset, optional range), not a raw struct copy. Then a change to a component struct is handled by the table instead of silently breaking old files, and the same table can serve the JSON loader, the binary loader and script bindings. For 56 entities, speed does not matter.

**OPEN: how the type of file is chosen.** Cooked JSON now and binary later, or binary from the start. Where the C++ field tables are the source of truth, and the exporter's schema file is dumped from them instead of the other way around.

## Open questions and build order

**Open questions**

- [ ] Where does the component schema live? Today it is a dictionary in the exporter, copied out as `components.schema.json`. Alternatives: a shared JSON file the exporter and cook both read, or the C++ side owning it and generating the JSON.
- [ ] Light units. `level.json` carries Blender watts. The glTF exporter converts watts to candela with its own factor. Decide which unit the engine's `PointLight` uses and where the conversion happens, once.
- [ ] Multi-part props (chest and lid, cart and wheels): a `compound` table in the kit manifest, or place the parts individually.
- [ ] Which kit pieces need an identity, such as doors and levers? Today the artist adds a `Component.field` property to the object. A list in the kit manifest could do it instead.
- [ ] Should the exporter read the kit manifests and check piece names itself, or leave that to the cook? Doing it in the exporter fails faster, inside Blender.
- [ ] Grass height. A `GrassRegion` stores one z for the whole polygon. With a heightfield terrain the grass samples it; with mesh terrain it must ray-cast the BVH at load (see Level-specific assets and terrain).
- [ ] Baked data per level, such as light-probe caches. Where it is stored and what invalidates it.
- [ ] Levels larger than one load: whether the format leaves room for chunks later.
- [ ] Terrain for the first outdoor level: mesh, heightfield or hybrid.
- [ ] Terrain material blending (dirt, grass, stone): vertex colours on a mesh, or a weight map beside a heightfield.
- [ ] A limit on unique meshes per level, above which the exporter warns.

**Suggested build order**

1. Exporter on the test hall, kit mode on both packs. Done for the hall and the props pack; run kit mode on the architecture pack.
2. Cook one kit piece (a floor tile) from the glb and draw it in the engine.
3. Level loader for static pieces only: read level.json, resolve names, draw the floor and walls.
4. Static BVH from the static pieces: one BLAS per piece, one TLAS.
5. Entities: `Tag`, `PointLight`, `SpawnPoint`, then attach and read them back in a test.
6. `GrassRegion` polygons feeding the grass pass.
7. The shadow-only roof in the BVH, checked against the courtyard and window light.
8. The Python build script with hashing and incremental cooks.
