# PHX Asset Pipeline: Kits, Levels and Components

Dec 9, 2026, updated Dec 24, 2026 · @Chris

## Goals and decisions

The pipeline turns Blender work into files the engine loads without knowing Blender exists: cooked kit assets, a level file, and a little unique geometry. The layout of the cooked files, and how the engine reads them, is in [resource-architecture-and-data-layout.md](resource-architecture-and-data-layout.md).

**Status.** Export and cook work end to end for kits, for level placement and for level-owned geometry. Entities and components are exported but not cooked yet, and the engine does not load any of the cooked files yet. Parts that do not exist are marked "not built". Items marked OPEN are yours to decide.

**Decisions carried over from earlier design chats**

- A kit (a purchased pack) is exported from Blender once as glTF, then cooked into one engine asset per piece.
- A level is exported as a placement file: which piece, where, which way. Pieces are referenced by name and never copied into the level.
- Python orchestrates the build. A C++ cook executable that shares engine headers writes the final binary formats.
- glTF is an interchange format only. The engine never loads glTF at runtime.
- `level.json` stays in Blender space (Z up, 1 unit = 1 m), and the cook converts it once, in one place. The `.glb` files are already Y up, because the glTF exporter converts them.

**Goals**

- Repeated pieces stay static pieces: one mesh, one BLAS, many transforms.
- Gameplay markup (spawns, lights, grass regions, window openings, roof) travels in the level file as named entities with typed components.
- A bad export fails at export or cook time with the object name in the message, not at runtime.
- Re-cooking is incremental: unchanged inputs are skipped.

**Non-goals for now**

- Skinned meshes and animation. Characters will need their own path.
- Texture authoring.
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
- **Transforms:** kit pieces use position and rotation only. Any scale other than 1 on a piece is an error. Level-owned meshes can be scaled, but not sheared.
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

A mesh in `Level` or `Roof` that is not a kit piece (ground, terrain, a roof) is exported into the level’s glTF. This is also how a whole scene that is not a kit comes in, such as Intel Sponza: import it into a `.blend`, put its meshes in `Level`, and list it as a level. Linked duplicates (Alt+D) share one cooked mesh. Apply the scale (Ctrl+A) on any object the cook reports as sheared. For shadow-only geometry such as the roof, set `phx_shadow_only = true`, and turn off camera visibility so it still casts shadows.

### Workflow D: the hall generator

Install the PHX Level Tools add-on (`Tools/Blender/Plugins/phx_level_tools.zip`), set the pack folder once in its preferences, then use the PHX tab in the 3D View sidebar. It builds a hall that follows every rule above, so it is the best example to open and inspect. Save the result as a `.blend` and list it as a level in `pipeline.toml`.

### Workflow E: export and build

You do not run the exporter by hand. `phx_build.py level <name>` runs Blender headless, runs the exporter with the right kit prefixes from `pipeline.toml`, and passes the result to the cook. Errors stop the export and list every offending object by name. Run the exporter from the Text Editor only when you are debugging it.

### Workflow F: a new component

Follow the three-step recipe in the Components section. Blender needs nothing installed for it. The component exists as soon as the schema knows it and an object carries a `Component.field` property.

## Kit export

Each purchased pack is exported once with the exporter's kit mode, giving one glTF and one manifest. Run it again only when the pack changes. On the dungeon props pack it took about 5 seconds headless and produced 338 pieces in a 58 MB `.glb`.

```
blender -b Fantastic_Dungeon_Pack_Props_BLEND.blend --python phx_export_level.py -- --mode kit --name dungeon_props --out export
```

- **One node per piece**, named exactly as the pack names its object. That name is the piece's permanent ID and what `phx_piece` and the level file refer to.
- **Mesh data is piece-local.** The node transform is the pack's showcase layout and the cook ignores it. Pivots stay as the pack authored them (floor tile corner, wall end, prop base centre).
- **Collision meshes are left out** (`UCX_*`, `*_Collision`, and the pack's Unity and Unreal collections).
- **Materials export by name.** Pieces in one kit share them. Kits do not share with each other yet, so a material used by two kits is cooked twice.

The manifest lists the pieces the cook takes from the `.glb`. A piece entry looks like this:

```json
{ "piece": "MOD_Wall_01_E_straight_large",
  "bbox_min": [0.0, -0.5, 0.0], "bbox_max": [4.0, 0.0, 5.7],
  "tris": 12, "materials": ["M_ENV_MOD_Wall"] }
```

**Material fixes.** Purchased packs use node setups that glTF cannot express. The exporter rewrites them for the export only and restores them afterwards. The `.blend` is never saved.

| In Blender | Exported as | Why |
| --- | --- | --- |
| A transparent shader mixed with a Principled one by alpha (chains, vegetation) | Alpha mask, or blend for materials set to blended | glTF would lose the cut-out and export a solid card |
| Specular 0, with Metallic 0 | Roughness 1 | The engine has no specular value, and these often have roughness 0, which would look like a mirror |
| Anything else that is not a plain Principled material | Unchanged, with a warning | For example the additive glow on the dungeon lamps, which exports as solid emissive |

**What the cook makes from a kit**

- One mesh file per piece, one material file per material and one texture file per image.
- No table from piece name to mesh is needed. A piece always cooks to `resources://meshes/<kit>_<piece>.phxmsh`, so its path follows from its name, and still does once the files are packed into a pak.

**Licence note.** Pack source files, exported glTF and thumbnails belong in `.gitignore`. Cooked output is derived from licensed content, so keep it out of public repositories too.

OPEN: multi-part props (chest and lid, cart and wheels) arrive as separate nodes. Either the manifest gains a small `compound` table that names the parts and their offsets, or the level scripts place the parts individually as they do now.

## Level files

A level exports as one or two files plus a shared schema. `test_hall` produces a 52 KB `test_hall.level.json` with 343 static pieces of 45 kinds and 30 entities. It has no geometry of its own, so there is no `test_hall.geo.glb`.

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
| `kits` | Kit IDs the level uses. The cook looks for each piece in these kits. |
| `geometry` | Name of the level-owned geometry glb, or null. |
| `origin_bounds` | Min and max of piece origins and unique meshes. Not piece extents. |
| `static_pieces` | Piece name to a list of `{"t": [x, y, z], "q": [x, y, z, w]}`, the same transform shape as entities. |
| `entities` | Named things with components (below). |
| `unique_meshes` | Name, triangle count and `shadow_only` flag for each mesh in the glb. |
| `content_hash` | SHA-1 of the content, for comparing exports. It covers this file only, not the glb, and the build does not use it. |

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

**Axes.** `level.json` is in Blender space, and the cook converts it: (x, y, z) becomes (x, z, -y), and a quaternion (x, y, z, w) becomes (x, z, -y, w). The glTF exporter uses the same mapping, so the `.glb` files are already Y up and the cook leaves them alone.

**The level geometry glb** holds only meshes with no kit piece behind them, such as ground, terrain and a shadow-only roof. Their placement is on the glTF nodes and not in `level.json`. The cook turns each mesh into a normal mesh file, takes `shadow_only` from `unique_meshes`, and stops if a mesh listed there is missing from the glb.

**Gameplay rules do not live here.** Win conditions, weapons and wave logic belong to the Luau scripts, which refer to entities by name. The level file only says what exists and where.

## Level-specific assets and terrain

Anything that belongs to one level and has no kit piece behind it is level-owned: terrain, ground, the roof, one-off set pieces, level-only materials. It exports in the level's own files and cooks through the same code as a kit, to files that start with the level's name, such as `resources://meshes/<level>_<mesh>.phxmsh`.

| Asset kind | Lives in | Owned by | Status |
| --- | --- | --- | --- |
| Kit piece | Kit glb, then its own mesh file | The kit, shared by every level | Built |
| Unique mesh (ground, roof, set piece) | `<name>.geo.glb` | The level | Built |
| Level-only material and textures | Inside the geo glb | The level | Built |
| Terrain heightfield | `<name>.terrain.r16` plus a `Terrain` entity | The level | Proposed, not built |
| Markers (grass, spawns, windows) | Entities in `level.json` | The level | Exported, not cooked |

**Terrain has three options**

| Option | How it works | Good for | Cost |
| --- | --- | --- | --- |
| Mesh terrain | Sculpted in Blender, exported as a unique mesh in the geo glb, one BLAS in the static BVH | Small levels, cliffs, caves, overhangs. Export and cook already work | Grass has no height source except a BVH ray cast at load. No LOD or tiling. Blend weights must ride on vertex data |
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

- Each unique mesh costs one BLAS, where each kit piece costs one for all its copies. Merge small one-off meshes in Blender, and let the exporter's stats line show the count.
- Textures used by only one level stay in that level's glb. A texture two levels need belongs in a kit.
- Terrain and unique meshes go into the static BVH like any other geometry. Only shadow-only meshes, such as the roof, are kept out of the raster pass.
- Terrain counts toward `origin_bounds`, so the level's extent stays correct.

## Components

A component is a name plus a flat list of typed fields. Blender only ever supplies the values. The exporter checks them against the schema. The cook will turn each one into the engine's plain struct, which is not built. Each entity in the level file is a transform plus a map of components.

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

Transform is implicit on every entity. The roof is not a component: it is a mesh flagged `phx_shadow_only`.

**Field types:** `bool`, `int`, `float` (optional min and max), `string`, `vec3`, `color`, `enum`. A wrong type, a value out of range, an unknown field or an unknown component stops the export and names the object.

**Adding a component to an object** needs no script change. Add a custom property named `Component.field` in Blender's Object properties panel, for example `Trigger.size` as a float array of length 3, `6, 6, 3`. Omitted fields take the schema default.

**Defining a new component** takes three steps. Only the first is possible today:

1. Add its entry (fields, types, defaults) to `COMPONENTS` in the exporter. The exporter writes the schema file next to the level.
2. Add its ID to `WorldComponentId` and its struct in C++, with the usual `static constexpr u32 ID`.
3. Write one plain function in the cook that converts the JSON fields to that struct, and one in the engine that attaches it when a level loads. A table of name, ID and the two functions replaces any base class.

A sketch of steps 2 and 3. The type names (`JsonValue`, `ByteWriter`, `World`) are placeholders for whatever the engine and cook already have:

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
blender -b pack.blend --python phx_export_level.py -- --mode kit --name dungeon_architecture --out export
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
| Material is not a Principled one or a cut-out of one | Warning, exported as glTF sees it |

**What was tested** (Blender 5.3, headless):

- A generated hall with a courtyard exported 402 static pieces of 62 piece kinds, 56 entities and 2 unique meshes. Light, spawn, grass-region, window and sky-opening entities came out with the expected components and defaults.
- A deliberately broken copy (scale -1 on a floor tile, density 5, a misspelt field, an unknown component) reported all four errors, exited 1 and wrote nothing.
- Giving a piece a `StaticMesh.piece` property and a `Trigger.once` property produced a StaticMesh entity with a Trigger component, and a separate empty with `Trigger.size` produced a Trigger entity. Old-style objects (`phx_marker` only) were skipped with a warning.
- Kit mode on the props pack wrote 338 pieces in about 5 seconds.

**Not covered yet**

- Tangents are not exported, so tangent-space normal maps will not work yet.
- Parent hierarchies are flattened, and animation is ignored.
- Only point lights are exported.
- The exporter does not look at object visibility. Anything in `Level`, `Lights`, `Gameplay` or `Roof` is exported.

## Invoking the pipeline: kits versus levels

A `.blend` file does not say what it is. The same exporter handles both, so the build has to be told. The command names the type, and a small `pipeline.toml` lists the inputs so nobody types paths. The exporter and the build script (`phx_build.py`) are both written. Together with PhxCook they have been run for real on both dungeon kits, on `test_hall` and on a small test level with its own geometry.

|  | Kit (a pack) | Level |
| --- | --- | --- |
| Source | Purchased pack `.blend`, read only | Your own level `.blend` |
| Exporter mode | `--mode kit` | `--mode level` (default) |
| Exporter output | `<name>.kit.glb` and `<name>.kit.manifest.json` | `<name>.level.json`, `<name>.geo.glb`, `components.schema.json` |
| Cook output | Mesh, material and texture files | The same for the level's own geometry, plus `<name>.phxlvl` |
| Cache key | Hash of the `.blend`, the exporter and PhxCook | The same, plus the key of each kit it lists and their prefixes |
| Depends on | Nothing | The cooked meshes of every kit it uses |
| Changes | Rarely, when a pack updates | Every editing session |

**Commands**

- `phx_build.py --project Samples/Horde/Assets/pipeline.toml kit dungeon_architecture` exports and cooks one kit.
- `phx_build.py --project Samples/Horde/Assets/pipeline.toml level test_hall` exports and cooks one level. It builds the kits the level lists first, so a level never runs against a missing or stale kit.
- `phx_build.py --project Samples/Horde/Assets/pipeline.toml all` cooks every kit first, then every level. Anything whose hash is unchanged is skipped.
- Add `--export-only` to run Blender and stop before the cook.
- Add `--force` to rebuild what the command touches even if nothing changed. Without `--project`, the script looks for `pipeline.toml` in the current folder.

Under the hood each command runs Blender headless with the matching mode: `blender -b <file.blend> --python phx_export_level.py -- --mode kit --out <dir> --name <name>`. Swap `kit` for `level` for a level. For a level, the script also adds `--kit <id>=<prefix>` for each listed kit that has a `prefix`, so the kit ids in `level.json` always match the names in `pipeline.toml`.

**Build files: pipeline.toml and pipeline.local.toml**

Each game has its own `pipeline.toml`, next to its content (for example `Samples/Horde/Assets/pipeline.toml`). It is committed and lists each input once with its type. Paths in it are relative to the file, and `${packs}` stands for the folder that holds the purchased packs on the current machine.

```toml
# Samples/Horde/Assets/pipeline.toml (committed)
[tools]
cook = "../../build/Tools/PhxCook/Release/PhxCook.exe"

[kit.dungeon_architecture]
blend  = "${packs}/source/Fantastic_Dungeon_Pack_Architecture_BLEND.blend"
prefix = "MOD_"

[kit.dungeon_props]
blend  = "${packs}/source/Fantastic_Dungeon_Pack_Props_BLEND.blend"
prefix = "SM_PROP_"

[level.test_hall]
blend = "${packs}/generated_levels/test_hall.blend"
kits  = ["dungeon_architecture", "dungeon_props"]
```

The second file holds what differs per machine. It is read after the first and its `[tools]` and `[paths]` entries win. It is not committed.

```toml
# Samples/Horde/Assets/pipeline.local.toml (not committed)
[tools]
blender = "C:/Program Files/Blender Foundation/Blender 5.0/blender.exe"

[paths]
packs = "D:/Fab/DungeonPacks"
```

The `kits` list is what lets the build order the work and know which kits a level depends on. A change to a kit rebuilds every level that lists it. A kit and a level cannot share a name, because their cooked files would overwrite each other. The `prefix` is the start of that kit’s piece names, such as `MOD_`. The exporter uses it to recognise a piece and to report which kits a level uses. A kit with no prefix is left out, and its pieces then need the `phx_piece` property.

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

One guard is built: the exported JSON records its own type (`phx.kit` or `phx.level`), so the cook rejects a kit manifest passed as a level.

**The hall generator add-on.** The PHX Level Tools add-on only builds test scenes inside Blender. It is not part of this pipeline. You save the generated scene as a `.blend`, list it as a level in the manifest, and the build treats it like any other level.

## Cook step, runtime formats and caching

The cook is a C++ executable, PhxCook, that reads the exporter's files and writes the engine's binary formats. A Python build script decides what is stale and calls it. The file layouts are in [resource-architecture-and-data-layout.md](resource-architecture-and-data-layout.md).

```
PhxCook kit   -cook_in=<kit.glb> -cook_manifest=<kit.manifest.json> -cook_out=<dir> [-cook_platform=desktop]
PhxCook level -cook_in=<level.json> -cook_out=<dir> [-cook_platform=desktop]
```

Kits and levels must cook to the same folder, because the engine mounts one folder at `resources://`.

| Part | Exporter | Python build script | PhxCook |
| --- | --- | --- | --- |
| Run Blender headless for each source `.blend` | | Yes | |
| Hash inputs, decide what is stale, order the work | | Yes | |
| Check component values against the schema | Yes | | Not built |
| Fix materials that glTF cannot express | Yes | | |
| glTF to mesh, material and texture files | | | Yes |
| Convert axes of level placements | | | Yes |
| Write level files | | | Yes, without entities |

**Cooking a kit**

1. Read the manifest, then import those pieces from the `.glb`. A missing piece is an error.
2. Optimise each mesh for the vertex cache and fetch order, and build meshlets with the platform's limits.
3. Compress each texture, with all its mips, in the format its use needs.
4. Write every mesh, material and texture.

**Cooking a level**

1. Read `level.json` and check its type and version.
2. Find the cooked mesh of every piece in the kits the level lists. All pieces with no cooked mesh are listed at once. A piece found in two kits is also an error.
3. Convert each placement from Blender space to engine space.
4. If there is a geometry `.glb`, cook it like a kit and place its meshes. A sheared mesh is an error.
5. Write `resources://levels/<name>.phxlvl`. Entities are left out, with a warning that gives the number.

Not built: checking component values, and writing entities, components and grass polygons.

**At load time (not built)**

- Static pieces load as entities with a transform, a `StaticMesh` component and a `Static` flag, and no name. The static TLAS is built once from them. Each mesh has one BLAS shared by all its copies, so the 343 pieces in `test_hall` need 45 BLAS builds.
- Shadow-only meshes go into the BVH and not into the raster pass.
- Entities become engine entities. Each component blob goes through its `Attach_` function. Scripts reach entities by name hash.
- `GrassRegion` polygons and density feed the mesh-shader grass. `SkyOpening` and `GodRayWindow` feed the lighting and shaft passes.

**Caching.** `phx_build.py` stores one key per kit and per level in a `.stamp` file, and skips anything whose key has not changed. The key is a hash of the source `.blend`, the exporter script and the PhxCook executable, so rebuilding PhxCook re-cooks everything. A level's key also includes the keys of its kits. The stamp is only written when the cook succeeds.

Two things the cache does not handle:

- **Removed pieces.** Their old files stay in `Cooked/resources`, so a level that still uses one keeps cooking. Clear the folder and use `--force` to be sure.
- **Deleted output.** The script does not notice missing cooked files. Use `--force`.

Exporter output and cooked output both go in `.gitignore`.

```
phoenix-engine/
  PhxEngine/              engine library (runtime only)
  Tools/
    PhxCook/              the cook executable (CMake target)
    Pipeline/             phx_build.py
    Blender/              phx_export_level.py, Plugins/ (the add-on)
  Samples/Horde/Assets/
    pipeline.toml         committed
    pipeline.local.toml   per machine, not committed
    Cooked/               not committed
      exported/kits/      exporter output: kit glb + manifest
      exported/levels/    exporter output: level json + geo glb
      resources/          cooked files of every kit and level, mounted at resources://
      kits/, levels/      one .stamp file per kit and level

Purchased packs: anywhere on the machine, named by ${packs}
```

### Entities in the cooked level (not built)

**Component blobs.** Write fields one by one through a per-component field table (name, type, offset, optional range), not a raw struct copy. Then a change to a component struct is handled by the table instead of silently breaking old files, and the same table can serve the JSON loader, the binary loader and script bindings. For a few dozen entities, speed does not matter.

**OPEN:** whether the C++ field tables are the source of truth, with the exporter's schema file dumped from them, or the other way around.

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
- [ ] Cooking straight from a glTF file, without Blender. It would be convenient for scenes such as Intel Sponza, but needs somewhere else to get lights and entities from.

**Build order**

Done:

- [x] The exporter, in kit mode on both packs and level mode on `test_hall`.
- [x] The Python build script with hashing and incremental cooks.
- [x] Cooking kits: meshes with meshlets, textures and materials.
- [x] Cooking levels: placed kit pieces and level-owned geometry.

Next:

1. Upload one cooked mesh and draw it in the engine with a flat colour.
2. A level loader for placed meshes, to draw the floor and walls of `test_hall`.
3. Upload textures, then use the cooked materials.
4. Static BVH from the placed meshes: one BLAS per mesh, one TLAS.
5. Entities in the level file: a name, `PointLight` and `SpawnPoint` first, then attach and read them back in a test.
6. `GrassRegion` polygons feeding the grass pass.
7. The shadow-only roof in the BVH, checked against the courtyard and window light.
