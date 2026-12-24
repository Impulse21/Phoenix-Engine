# PHX Resources: Architecture and Data Layout

Dec 24, 2026 · @Chris

How cooked resources are organised, what is inside each file byte by byte, and how the engine reads them. How the files get made from Blender is covered in [asset-pipeline-kits-levels-components.md](asset-pipeline-kits-levels-components.md).

**Status.** PhxCook writes all four file types. The engine side is only partly built: see [Runtime](#runtime). Items marked OPEN are not decided.

## Overview

There are four types of cooked file. Each one names the files it needs, so loading a level finds everything else:

```
level (.phxlvl)
  └─ mesh (.phxmsh)            one per kit piece or level-owned mesh
       └─ material (.phxmtl)   one per draw
            └─ texture (.phxtex)
```

| Type | Magic | Version | Path | Header |
| --- | --- | --- | --- | --- |
| Mesh | `PXMS` | 1 | `resources://meshes/<source>_<name>.phxmsh` | [MeshFileFormat.h](../PhxEngine/Resources/MeshFileFormat.h) |
| Texture | `PXTX` | 1 | `resources://textures/<source>_<name>.phxtex` | [TextureFileFormat.h](../PhxEngine/Resources/TextureFileFormat.h) |
| Material | `PXMT` | 1 | `resources://materials/<source>_<name>.phxmtl` | [MaterialFileFormat.h](../PhxEngine/Resources/MaterialFileFormat.h) |
| Level | `PXLV` | 1 | `resources://levels/<name>.phxlvl` | [LevelFileFormat.h](../PhxEngine/Resources/LevelFileFormat.h) |

`<source>` is the kit or level the asset came from. [CookedPathBuilder](../PhxEngine/Resources/CookedPathBuilder.h) is the only place that builds these paths.

### Design rules

- **A file is a set of tagged chunks.** Code finds a chunk by its type, never by its position. Optional data, such as meshlets, can be added or dropped without touching anything else.
- **GPU data is stored the way the GPU reads it.** `GEOM`, `MLET` and a texture's `GPU` chunk are meant to be uploaded without being rearranged.
- **CPU and GPU data are in separate chunks,** so the GPU part can be freed from system memory after upload.
- **Each chunk holds what one user of it needs.** `DrawInfo` has only what a draw needs. BLAS inputs have their own chunk.
- **Files refer to each other by path.** A path follows from the asset's name, so no lookup table is needed. It stays the same when the files move into a pak.
- **One source, one prefix.** Two sources never write the same file. The cost is that an asset used by two kits is stored twice.

## The container

Every file has the same outer layout, defined in [ResourceFileFormat.h](../PhxEngine/Resources/ResourceFileFormat.h). All values are little-endian.

```
ResourceFileHeader            16 bytes
ChunkEntry[chunk_count]       20 bytes each
chunk data                    each chunk starts on a 16-byte boundary
```

**ResourceFileHeader**

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | u32 | `magic` | File type |
| 4 | u16 | `version` | Layout version of this file type |
| 6 | u16 | `chunk_count` | |
| 8 | u64 | `source_content_hash` | FNV-1a of the source file: the `.glb`, or `level.json` for a level |

**ChunkEntry**

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | u32 | `type` | Four-character tag |
| 4 | u32 | `compression` | Always `None` (0) today |
| 8 | u32 | `offset` | From the start of the file |
| 12 | u32 | `size` | Bytes in the file |
| 16 | u32 | `uncompressed_size` | Same as `size` while nothing is compressed |

### Chunks any file can have

| Tag | Contents |
| --- | --- |
| `STRS` | Null-terminated strings. Offset 0 is always the empty string. |
| `DEPS` | `DependencyEntry[]`: every file this one refers to directly. Each entry is `u32 file_magic`, `u32 path_offset` (into `STRS`). |

Both are left out when they would be empty. Read them with `GetString` and `GetDependencyPath`, which return `""` for anything out of range.

### Five ways to point at something

| Kind | Relative to | Used by |
| --- | --- | --- |
| File offset | Start of the file | `ChunkEntry::offset` only |
| Chunk offset | Start of a named chunk | Fields called `..._byte_offset` |
| `RelativePtr<T>` | The address of the pointer itself | Arrays inside CPU chunks. Works wherever the chunk is loaded, with no fix-up. |
| String offset | Start of `STRS` | Fields called `..._name_offset` or `path_offset` |
| Dependency index | An entry in `DEPS` | Fields called `..._dependency`. `kInvalidDependency` (`~0u`) means none. |

Do not copy a struct that holds a `RelativePtr` out of its chunk. The copy points at the wrong place.

### When to change a version

- **Bump it** when the layout or meaning of an existing chunk changes. This includes renumbering an enum that is stored in a file, such as `rhi::Format`.
- **Leave it** when adding or removing an optional chunk. Loaders ignore tags they do not know.

A loader rejects any version but its own. There is no upgrade path: re-cook instead. `phx_build.py` does that by itself, because its cache key includes the PhxCook executable.

All versions were reset to 1 on Dec 24, 2026, before the engine loaded any of these files. Anything cooked earlier must be cooked again. The files under `Samples/ModelViewer/Assets/.compiled` use an older layout with the same magic numbers, and cannot be read.

## Mesh

| Chunk | Required | Contents | Used by |
| --- | --- | --- | --- |
| `CPU` | Yes | Bounds and draws | CPU |
| `GEOM` | Yes | Vertex streams and indices | GPU |
| `MLET` | No | Meshlets | GPU |
| `BLAS` | No | Inputs for an acceleration structure build | CPU |

A mesh has one draw per material. Entry `i` in `MLET`'s draw ranges and in `BLAS` belongs to draw `i`.

### `CPU`: `MeshResource::CpuData`

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | float[4] | `bounding_sphere` | Centre and radius, in mesh space |
| 16 | float[3] | `bounds_min` | |
| 28 | float[3] | `bounds_max` | |
| 40 | RelativePtr | `draw_info` | `DrawInfo[]` |
| 44 | u32 | `draw_info_count` | |

`DrawInfo` is 16 bytes:

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | u32 | `index_count` | |
| 4 | u32 | `index_byte_offset` | Into `GEOM` |
| 8 | u32 | `stream_header_byte_offset` | The draw's `VertexStreamsHeader`, in `GEOM` |
| 12 | u32 | `material_dependency` | Index into `DEPS`, or `kInvalidDependency` |

### `GEOM`: vertices and indices

```
for each draw:   VertexStreamsHeader, then each vertex stream it has
for each draw:   u32 indices
```

Every part starts on a 16-byte boundary. Each stream is a separate, tightly packed array, so a depth-only pass reads positions and nothing else. Indices count from the first vertex of their own draw.

`VertexStreamsHeader` is 8 packed `u32` values, one per stream type. The top 5 bits are the stride, and the low 27 bits are the offset into `GEOM`. A value of 0 means the draw does not have that stream.

| Index | Stream | Format | Stride |
| --- | --- | --- | --- |
| 0 | Position | float3 | 12 |
| 1 | Tangent | float4 | 16 |
| 2 | Normal | float3 | 12 |
| 3 | Texcoord0 | float2 | 8 |
| 4 | Texcoord1 | float2 | 8 |
| 5 | Colour0 | float3 | 12 |
| 6 | Joints0 | uint4 | 16 |
| 7 | Weights0 | float4 | 16 |

Position and normal are always present. The Blender exporter does not write tangents yet.

### `MLET`: meshlets

The chunk starts with a `MeshletChunkHeader` (24 bytes). Its offsets are from the start of the chunk.

| Array | Element | Meaning |
| --- | --- | --- |
| `draw_ranges` | `MeshletDrawRange`, 8 bytes | First meshlet and meshlet count, per draw |
| `meshlets` | `MeshletData`, 48 bytes | Vertex and triangle ranges, bounding sphere, normal cone |
| `vertices` | u32 | A vertex index into the draw's streams |
| `triangles` | u8 | Three per triangle, each an index into the meshlet's own vertices |

The size limits come from the platform profile in [AssetCook.cpp](../Tools/PhxCook/AssetCook.cpp). `desktop` allows 64 vertices and 124 triangles.

A meshlet faces away from the camera, and can be skipped, when:

```
dot(center - camera, cone_axis) >= cone_cutoff * length(center - camera) + radius
```

Two-sided materials get a cone that never passes this test, because their back faces are visible.

### `BLAS`: acceleration structure inputs

`BlasGeometry[]`, 16 bytes per draw. The entry count is the chunk size divided by 16.

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | u32 | `position_byte_offset` | Tightly packed float3, in `GEOM` |
| 4 | u32 | `vertex_count` | |
| 8 | u32 | `index_byte_offset` | u32 indices, in `GEOM` |
| 12 | u32 | `index_count` | |

The chunk only describes the geometry in `GEOM`. The built BLAS cannot be cooked, because its layout depends on the GPU and driver. It is built on the player's machine.

PhxCook writes `BLAS` for every mesh. A platform without ray tracing could leave it out.

## Texture

| Chunk | Contents |
| --- | --- |
| `CPU` | `TextureResource::CpuData`: size, format, mip table |
| `GPU` | Every mip, largest first, each on a 16-byte boundary |

`CpuData` is 28 bytes: `RelativePtr<MipInfo> mips`, `mip_count`, `width`, `height`, `depth`, `array_layers`, `format` (an `rhi::Format` value). `MipInfo` is 16 bytes: `byte_offset` (into `GPU`), `byte_size`, `width`, `height`.

The mip chain always goes down to 1x1. Rows of blocks are tightly packed, so the upload has to add any row padding the graphics API wants.

What the texture is used for decides its format:

| Use | Format | Notes |
| --- | --- | --- |
| Base colour, emissive | `BC7_UNORM_SRGB` | Mips are filtered in linear space |
| Metallic-roughness | `BC7_UNORM` | |
| Normal | `BC5_UNORM` | X and Y only, the shader rebuilds Z |
| Occlusion | `BC4_UNORM` | Red channel only |

If materials use one image in several ways, one format is chosen, in this order: normal, metallic-roughness, occlusion, colour.

## Material

A material is the name of an archetype plus named values for it. It has one `CPU` chunk, `MaterialResource::CpuData`:

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | u32 | `archetype_name_offset` | Into `STRS`. Always `standard_pbr` today |
| 4 | u32 | `domain` | 0 opaque, 1 masked, 2 transparent |
| 8 | u32 | `double_sided` | 0 or 1 |
| 12 | u32 | `param_count` | |
| 16 | RelativePtr | `params` | `MaterialParam[]` |

`MaterialParam` is 24 bytes:

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | u32 | `name_offset` | Into `STRS` |
| 4 | u32 | `type` | 0 float, 1 float3, 2 float4, 3 texture |
| 8 | float[4] or u32 | `value` or `dependency` | The value, or the texture's index in `DEPS` |

**Parameters of `standard_pbr`.** The names match the fields of `renderer::MaterialData`.

| Type | Names |
| --- | --- |
| Float4 | `base_colour_factor` |
| Float3 | `emissive_factor` (already multiplied by emissive strength, so it can go above 1) |
| Float | `metallic_factor`, `roughness_factor`, `normal_scale`, `occlusion_strength`, `alpha_cutoff` |
| Texture | `base_colour_texture`, `normal_texture`, `metallic_roughness_texture`, `occlusion_texture`, `emissive_texture` |

A texture the material does not have is left out, and the field keeps its default.

**Why names, and not the finished GPU struct?** The shader struct is still changing. With names, a layout change does not make every material file out of date. The loader fills the struct, and it has to run anyway, because a texture's bindless index only exists once the texture is loaded. If this ever shows up in a profile, a ready-made GPU chunk can be added beside the names.

Domain and `double_sided` are fixed fields because they choose pipeline state and are not shader data.

## Level

The `MESH` chunk holds every placed mesh that is not an entity. It starts with `LevelMeshes` (16 bytes): `group_count`, `transform_count`, then a `RelativePtr` to each array.

`LevelMeshGroup`, 16 bytes, is every placement of one mesh:

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | u32 | `mesh_dependency` | Index into `DEPS` |
| 4 | u32 | `flags` | Bit 0, `LevelMesh_ShadowOnly`: casts shadows but is not drawn |
| 8 | u32 | `first_transform` | |
| 12 | u32 | `transform_count` | |

`LevelTransform`, 40 bytes, matches the fields of Horde's `TransformComponent`:

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | float[3] | `position` | Metres, Y up |
| 12 | float[4] | `rotation` | Quaternion: x, y, z, w |
| 28 | float[3] | `scale` | Applied first, then rotation, then position |

Kit pieces always have scale 1. Level-owned meshes can have any scale. A negative scale mirrors the mesh, which flips its triangle winding, so the renderer has to flip culling for it.

Entities (lights, spawn points, triggers) are not in the file yet. They will get their own chunk.

## A real file

`dungeon_architecture_MOD_Column_01_large.phxmsh`, 10,360 bytes, one draw:

| Chunk | Offset | Size | |
| --- | --- | --- | --- |
| Header and chunk table | 0 | 136 | 16 + 6 x 20 |
| `CPU` | 144 | 64 | 48 for `CpuData`, 16 for one `DrawInfo` |
| `GEOM` | 208 | 8,728 | |
| `MLET` | 8,944 | 1,302 | |
| `BLAS` | 10,256 | 16 | One entry |
| `DEPS` | 10,272 | 8 | One material |
| `STRS` | 10,288 | 72 | That material's path |

The two dungeon kits come to 695 meshes (9 MB), 35 materials and 37 textures (194 MB). `test_hall.phxlvl` is 18 KB for 343 placements of 45 meshes.

## Runtime

Each type has a class derived from [Resource](../PhxEngine/Resources/Resource.h), which provides reference counting and a load state. A loader takes ownership of the file's bytes and reads its CPU chunk in place, without parsing it into other structs.

| Piece | State |
| --- | --- |
| `MaterialResource` | Reads the file and fills `renderer::MaterialData`. Texture fields stay invalid until textures load. |
| `TextureResource` | Checks the file. GPU upload is not written, so loading always fails. |
| `MeshResource` | Checks the file, then stops at an assert. GPU upload is not written. |
| Level loader | Not written |
| `BLAS` and `MLET` | Cooked, but nothing in the engine reads them yet |
| `resources://` | No application mounts it yet. It should point at the cook's output folder. |
| Pak files | `VFS::MountPak` is not implemented |

The material loader matches names against a hand-written table in [MaterialResource.cpp](../PhxEngine/Resources/MaterialResource.cpp). Material archetypes and shader reflection are meant to replace it. Until then, any unknown archetype loads as `standard_pbr`, with a warning.

## Extending the format

[ResourceFileBuilder](../Tools/PhxCook/ResourceFileBuilder.h) writes the header, chunk table, `STRS` and `DEPS`. A cooker only builds its own chunks, using [BinaryBuilder](../PhxEngine/Core/BinaryBuilder.h): reserve the space, commit, then fill it in.

```cpp
ResourceFileBuilder file(resources::kMeshFileMagic, resources::kMeshFileVersion, source_hash);
const u32 material = file.AddDependency(resources::kMaterialFileMagic, material_path);
file.AddChunk(resources::kMeshChunkType_Cpu, BuildCpuChunk(mesh, draws));
Result<MemoryBuffer> bytes = file.Build();   // once, last
```

**To add an optional chunk:**

1. Add its tag and structs to the type's `...FileFormat.h`, with a `static_assert` on each struct's size.
2. Build it in the type's cooker and pass it to `AddChunk`.
3. In the loader, call `FindChunk` and handle null.
4. Describe it in this document. The version does not change.

**To add a file type,** also give it a unique magic number, a version of 1, and a path function in `CookedPathBuilder`.

## Limits

| Limit | Value | Because |
| --- | --- | --- |
| File size | 4 GB | 32-bit offsets |
| Start of any vertex stream in `GEOM` | 128 MB | 27-bit offset in `VertexStreamDesc` |
| Vertex stride | 31 bytes | 5-bit stride |
| Materials per source | 32,767 | 15-bit index while cooking |

The cook reports an error when a file, stream or material limit is passed.

## Open

- **Compression.** The chunk table has the field, but no format is chosen.
- **Sharing assets between kits.** The two dungeon kits have three identical textures. Removing duplicates by content fits best in the step that builds a pak.
- **Material archetypes.** Who defines them, and when the GPU struct is filled from reflection.
- **More than one platform.** Platforms would overwrite each other today: the platform has to become part of the output folder and of the `phx_build.py` cache key.
- **Large level meshes.** A mesh has one bounding sphere, so terrain may need splitting into tiles to be culled well.
