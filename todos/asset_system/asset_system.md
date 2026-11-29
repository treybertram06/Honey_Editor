# Asset System: import, identity, cooked assets, materials and linked prefabs

Goal: replace "drag a source file into the viewport" with a real asset pipeline. Foreign files (glTF, images) enter the project through an explicit **Import** step that checks them, records every decision as a setting, and produces engine-native assets with stable identities. The engine loads cooked data only. Materials are editable assets. Prefabs are linked, so an edit to a prefab reaches every instance.

The design favors **speed and mastery over hand-holding**. A checklist shows at a glance whether an asset is correct, defaults give a good result without any interaction, and batch operations, presets and the keyboard let a competent user get through a lot of assets quickly. It doesn't explain things the user is expected to know.

This plan absorbs the sample game plan's former Phase 1.6 (built-in primitives + `.hnmat` material assets). It is written as a standalone engine feature.

## Why (state of the engine, 2026-11-28)
- **Dropping a glTF** onto the viewport (`src/panels/viewport_panel.cpp:50`) runs `spawn_gltf_scene_tree` (`src/gltf_entity_builder.h`). That creates one entity per glTF node, and each mesh entity stores only `GltfSourcePath` + `GltfNodeName`. Every scene load parses the source file again (`scene_serializer.cpp:668–688`, path-keyed `m_gltf_tree_cache`).
- **Materials** exist only in memory, rebuilt from the glTF on every load. `material_overrides` is never serialized (placeholders at `scene_serializer.cpp:108` / `:692`). You can't make a lasting change to how a model looks.
- **Prefabs** are snapshots. `serialize_entity_prefab` / `deserialize_entity_prefab` copy a subtree, and an instance doesn't know which prefab it came from.
- **Identity is the path.** Moving or renaming a file breaks every scene that references it.
- **There's no import step.** Textures are decoded from 4k JPGs into uncompressed RGBA8 every load. No BC encoder is vendored and `textureCompressionBC` isn't enabled. The Poly Haven lantern's three textures take roughly 250 MB of VRAM.
- **Problems in the source data are invisible.** The Poly Haven lantern's brass material has `KHR_materials_transmission: 1` on an opaque metal, and its glass is `alphaMode: BLEND`. Both affect rendering (glass blocking its own light's shadows), and the only way to find them was reading the JSON.

## Invariants (hold across every step)
- **The source is never modified.** Every fix the importer makes, automatic or user-chosen, is an import setting recorded in the asset's descriptor. Re-importing the same source with the same settings gives the same result every time.
- **Three locations, one role each:**
  - `Source/`: foreign files (glTF, `.bin`, png/jpg), copied in on import. Committed. The runtime never reads it.
  - `Assets/`: engine-native files only (`.hnmodel`, `.hntex`, `.hnmat`, `.hnp`, `.hns`, plus raw types not yet converted: HDR, audio, fonts, icons, scripts), each with a `.meta` beside it.
  - `Cache/`: cooked binaries. Can always be regenerated, never committed, never the authoritative copy of anything. Deleting `Cache/` costs a re-cook and nothing else.
- **New formats reference assets by `AssetHandle` (GUID), never by path.** Paths appear only for display and diagnostics. A rename or move must never break a reference.
- **Projects are portable.** Descriptors store source paths relative to `Source/`. A project copied to another machine without `Cache/` opens, re-cooks, and renders the same.
- **Engine never references a project.** Engine built-ins (primitive meshes, the default material, the white texture) have fixed, well-known handles under the `engine:` namespace and need no project files. The registry and asset caches are cleared on project close, and **the editor still starts with no project open**.
- **Heap-only descriptors.** No new `VkDescriptorSetLayout` / pool / `vkCmdBindDescriptorSets` code. BC textures use the existing bindless path. The import preview uses another `SceneViewportRenderer` instance (already instanced separately by `EditorLayer` and `RuntimeLayer`), not a new pipeline.
- **Runtime loads cooked data only.** `Honey_Runtime` never imports anything, never runs the checks, and never links tinygltf into a load path. The importer/cooker lives in the engine (`Honey/asset/`) so a future CLI or export-time cook can use it. Its UI is editor-only (`src/panels/`).
- **Lite:** asset loading is an engine feature, so editor Play under Lite must load cooked assets. If the device lacks `textureCompressionBC` (check MoltenVK on Apple Silicon), Lite decodes BC to RGBA8 at load (`bcdec`). Full-tier behavior doesn't depend on that path. New rendering features here (cast-shadow flag, path tracer UVs) don't need Lite support.
- **GPU lifetime:** `AssetManager` and the primitive mesh cache release GPU resources in renderer shutdown, before device teardown, never in static destructors.
- **Color space stays as it is.** The renderer currently stores color textures as UNORM and decodes in the shader with `pow(2.2)` (existing TODO at `vk_texture.cpp:343`). Cooked color textures use `BC7_UNORM` so the shader decode stays correct. Moving to `_SRGB` formats is a separate, deliberate change, not a side effect of this plan.
- CLAUDE.md idioms: `Ref`/`CreateRef`, `HN_CORE_*` in the engine and `HN_*` in the editor, `HN_PROFILE_FUNCTION()`, `hnpch.h` first, snake_case, lowercase `enum class` values.

## UX principles (these decide every UI step)
- **The checklist is the main view.** Each row has a status (✔ ok, ⚠ fixed or suspicious, ✖ blocking, ℹ info), a one-line finding, and the setting that controls it. Clicking a row jumps to that setting. A correct asset can be confirmed in one glance, and a problem is never more than one click from its fix.
- **Good defaults, no wizard, nothing modal.** An import you accept without touching anything should already produce a good asset. Everything is editable inline. The panel is docked, so you can keep working while imports wait in the queue.
- **Batch is the normal case.** The queue, the content browser and Asset Health all support multi-select. Settings edits apply to the whole selection, with mixed values shown as `—`. There's **Import All**, and **presets** (named settings bundles stored in the project, e.g. "Poly Haven prop") are applied at import or later.
- **Keyboard-driven:** navigate the queue, toggle a checklist fix, import, reimport, apply a preset, plus search and type filters in the content browser. Shortcuts are listed in tooltips, so they're discoverable without a tutorial.
- **Re-import is silent unless something changed.** If a source file changed but the checklist results are the same, the asset is cooked in the background. If the results changed, the asset reappears in the Import panel showing what differs.
- **No guidance for unsupported formats.** glTF (`.gltf`/`.glb`) is the only model format. Other files are rejected with a one-line error.

## Layout on disk
```
<Project>/
  <Name>.honeyproj
  Source/props/Lantern_01/Lantern_01_4k.gltf, Lantern_01.bin, textures/*.jpg   ← copied on import, committed
  Assets/props/Lantern_01.hnmodel                    (+ .meta)
  Assets/props/Lantern_01/materials/brass.hnmat      (+ .meta)
  Assets/props/Lantern_01/materials/glass.hnmat      (+ .meta)
  Assets/props/Lantern_01/textures/brass_diff.hntex  (+ .meta)   brass_nor.hntex, brass_arm.hntex …
  Assets/prefabs/Lantern.hnp                         (+ .meta)   ← variant of the model prefab: + light, flicker, …
  Cache/cooked/<guid>.hntexc, <guid>_<subid>.hnmesh                ← gitignored (project template already ignores Cache/)
```
- **`.meta`** (YAML) sits beside every file in `Assets/`: `{Guid, Type, FormatVersion}`. For raw types (HDR, audio, fonts) it's identity only.
- **Descriptors** (`.hnmodel`, `.hntex`) hold the source path (relative to `Source/`), the import settings, and the list of sub-assets they produce.
- **Sub-assets** (each mesh in a model, the model prefab) are addressed as `(model handle, local id)`. Local ids are derived from the glTF mesh/node index plus name, so they survive re-import as long as the source keeps that structure. A re-import that drops a sub-asset flags every reference to it.
- `ProjectTemplate` (`core/project_template.cpp`) creates `Source/`. The content browser never shows `Source/` or `.meta` files.

## Core types (engine: `Honey/engine/src/Honey/asset/`)
- **`AssetHandle`**: a typed wrapper over `UUID` (`core/uuid.h`). `AssetType` enum: `model, mesh, texture, material, prefab, scene, hdri, audio, font, icon, script`. Built-in engine handles are constants in `asset/builtin_assets.h`.
- **`AssetRegistry`**:
  - Scans `Assets/` on project open and builds handle ↔ path maps plus type.
  - Writes a `.meta` for any file missing one.
  - If two files claim the same GUID (a file copied outside the editor), the newer file gets a new GUID and a warning is logged.
  - `move`/`rename`/`remove` move the `.meta` along with the file. The content browser uses these for all file operations.
  - Cleared in `EditorLayer`'s deferred project close and at runtime shutdown.
  - API sketch: `get_path(handle)`, `get_handle(path)`, `get_type(handle)`, `create_asset(path, type)`, `move(from, to)`, `remove(handle)`.
- **`AssetManager`**:
  - handle → `Ref<Asset>` cache with async load. Reuses the existing async upload job infrastructure (`enqueue_upload_job`, the `create_async` patterns).
  - Owns loaded meshes, textures and materials, so every user of a handle shares one instance. Editing a material updates every user on the next frame, because GPU materials are rebuilt every frame already.
  - Replaces the path-keyed `TextureCache` for asset textures, and the `MaterialLibrary` the old 1.6 plan proposed. `TextureCache` stays for engine and editor textures that aren't assets.
- **Cooker**:
  - Cache key = hash(source bytes + import settings + cooker version), stored in the cooked file header.
  - A missing or stale cooked file is queued for cooking on the enkiTS task system (`core/task_system`). The previous cooked version (or a placeholder) stays in use until the new one is ready.
  - Re-cooking never blocks the frame.

## Cooked formats
Both formats are our own minimal containers: a versioned header, then data sections. They're an internal cache that only this engine reads, so KTX2/glTF-binary tooling compatibility doesn't matter.
- **`.hnmesh`**: header (magic, version, cache key), vertex stream, index stream, meshlet data already built by `MeshBuilder` (meshoptimizer), bounds, and a submesh table `{index range, meshlet range, default material handle}`. Loading goes straight to `GlobalMeshletBuffers` allocation and upload, with no tinygltf, tangent generation or meshlet build at load time.
- **`.hntexc`**: header (format, dimensions, mip count, cache key) plus the full mip chain, generated at cook time with a proper filter (mips aren't generated at runtime for cooked textures).

| Role | Format | Notes |
|---|---|---|
| Color / base color / emissive | `BC7_UNORM` | sRGB data, decoded in shader as today (see invariant) |
| Normal map | `BC5_UNORM` | XY only; shader reconstructs Z. GL/DX convention normalized at cook time |
| ORM / packed masks | `BC7_UNORM` | linear |
| Single channel (roughness, AO, mask) | `BC4_UNORM` | linear |

- Full resolution by default. `MaxSize` is an optional per-texture setting.
- **Encoder:** vendor `bc7enc_rdo` (BC7, plus `rgbcx` for BC1–5; permissively licensed) as a static library, and `bcdec` (header-only) for the Lite fallback decode.
- **Device:** enable `textureCompressionBC` in `vk_backend.cpp` feature selection. `VulkanTexture2D` gains create-from-compressed-mips (upload each mip; no blit-based mip generation).

## Asset descriptors
**`.hntex`** (YAML):
```yaml
Texture:
  Source: props/Lantern_01/textures/Lantern_01_brass_nor_gl_4k.jpg
  Role: normal            # color | normal | orm | mask | single | emissive
  NormalConvention: gl    # gl | dx (dx flips G at cook)
  MaxSize: 0              # 0 = source size
  Wrap: repeat
  Filter: trilinear
```

**`.hnmat`** (YAML, from old 1.6 step 3, now using handles):
```yaml
Material:
  BaseColor: [1,1,1,1]
  BaseColorMap: 7c1f…e2      # texture handle
  NormalMap: 91aa…04
  NormalScale: 1.0
  MetallicRoughnessMap: 3b0e…77   # glTF packing: G=rough, B=metal
  OcclusionMap: 3b0e…77           # R=AO
  Metallic: 0.0
  Roughness: 1.0
  Emissive: [0,0,0]
  EmissiveStrength: 1.0
  EmissiveMap: 0
  UV: { Tiling: [2.5, 1.5], Offset: [0, 0], Rotation: 0 }
  AlphaMode: opaque
  AlphaCutoff: 0.5
  DoubleSided: false
  Transmission: 0.0
```
- **One material-level UV transform** is written into every texture slot's `transform`. The Full-tier shaders already apply it (`apply_uv_transform`, `Renderer3D_MeshletDeferred.glsl:216`). The data model allows a transform per slot, but the UI only exposes the material-level one.
- `TextureSlot` gains `AssetHandle texture_handle`, and `Material` gains `AssetHandle m_handle` (null = in-memory).
- Unknown keys are ignored. A missing texture logs a warning and falls back to the white texture.

**`.hnmodel`** (YAML):
```yaml
Model:
  Source: props/Lantern_01/Lantern_01_4k.gltf
  Preset: Poly Haven prop
  Settings: { Scale: 1.0, UpAxis: y, CollapseEmptyNodes: true, GenerateTangents: auto }
  Materials:                  # one entry per glTF material: where it went and which fixes apply
    - { Gltf: 0, Name: Lantern_01_brass, Material: 5d2c…91, Fixes: [disable_transmission] }
    - { Gltf: 1, Name: Lantern_01_glass, Material: e810…3a, Fixes: [] }
  Meshes:                     # sub-assets
    - { LocalId: 1, Gltf: 0, Name: Lantern_01,       CastShadows: true }
    - { LocalId: 2, Gltf: 1, Name: Lantern_01_glass, CastShadows: false }
  Prefab: { LocalId: 100 }    # generated read-only model prefab (node tree → entities)
```

## Import pipeline
1. **Start:** an **Import…** button (File menu + content-browser toolbar, plus a shortcut) opens a multi-select file dialog. `FileDialogs` gains multi-select if it doesn't have it. Selected files go into the Import panel queue, with the target `Assets/` folder defaulting to the content browser's current folder.
2. **Analyze** (worker thread, no GPU): tinygltf parse → `ImportReport` (node tree with transforms, meshes with vertex counts/attributes/bounds, materials with every factor and extension, textures with size/channels/content hash, the list of glTF extensions used). The checks run on the report.
3. **Review** in the Import panel (see Editor UI). The preview builds the model from the report with in-memory meshes and materials, so it's interactive before anything is written to disk.
4. **Commit:**
   - Copy the source files into `Source/<target folder>/<model name>/`, keeping their relative layout.
   - Write the `.hnmodel` + `.meta`.
   - For each texture: reuse an existing `.hntex` with the same content hash anywhere in the project, otherwise write a new one.
   - Write one `.hnmat` per glTF material with the fixes applied.
   - Generate the model prefab.
   - Queue cooking. The asset is usable straight away (placeholders until cooked).

### Checks
Each check is a pure function `(ImportReport, Settings) → {status, finding, setting key, default fix}`, registered in one table so new checks are one function plus one row. Asset Health uses the same checks on assets that are already imported.

| Check | Finds | Default |
|---|---|---|
| Scale / units | Bounds outside plausible range (e.g. >50 m or <1 cm for a prop); preview shows a 1.8 m reference | Suggest ×0.01 / ×100, not applied |
| Up axis | Bounds suggest Z-up | Suggest a rotation |
| Texture role | Role from slot usage + name tokens (`diff`, `col`, `nor_gl`, `nor_dx`, `arm`, `orm`, `rough`, `ao`, `emiss`) | Assign role → color space + BC format |
| Normal convention | `nor_dx` token, or ambiguous | DX → flip G at cook; ambiguous → ⚠ |
| ORM packing | Same texture in both the metallic-roughness and occlusion slots, or `arm` token | Role `orm` |
| Material: transmission | Transmission > 0 on an opaque, metallic material | Disable transmission (⚠ fixed) |
| Material: blend | `BLEND` material | Mesh `CastShadows: false` (⚠ fixed); ℹ suggest `MASK` if alpha is binary |
| Missing data | No normals (generate), no tangents (generate), no UV0 with textures assigned (✖), missing/unreadable texture file (✖) | As noted |
| Node cleanup | Empty pass-through nodes, single-child roots | Collapse |
| Mirrored nodes | Negative or strongly non-uniform scale | ⚠ only |
| Extensions | glTF extensions the engine ignores | ℹ list |
| Duplicates | Textures/materials identical to existing project assets | Reuse existing |

## Linked prefabs
- **Components:**
  - `PrefabInstanceComponent { AssetHandle prefab; std::vector<PrefabOverride> overrides; }` on an instance's root.
  - `PrefabLinkComponent { AssetHandle prefab; UUID source_entity; }` on every entity of the instance.
- **Instance entity UUIDs** are derived deterministically from (instance root UUID, source entity UUID). Re-instantiating after a prefab change keeps the same UUIDs, so script references and parent links keep working.
- **Overrides** are found by diffing each component's YAML against the prefab's. Reuse `SceneSerializer`'s per-component emit/read; don't write a reflection system. Stored as `{source_entity, component, property path, value}`, plus records for added/removed components and added/removed children.
- **Scene storage:** an instance is saved as root + `Prefab: <handle>` + overrides + added entities, not as a full copy of the subtree.
- **Propagation:** saving a prefab re-instantiates its instances in the open scene and re-applies their overrides. Scenes that aren't open pick up the change when loaded.
- **Nesting and variants:** a prefab can contain prefab instances. A **variant** is a prefab whose root is an instance of another prefab. The **model prefab** (generated from `.hnmodel`, read-only, rebuilt on re-import) is the base: `Lantern.hnp` is a variant that adds the light and flicker script and overrides nothing on the mesh.
- **Editor:**
  - Overridden properties drawn bold, each with Revert. Instance root actions: Apply All to Prefab, Revert All, Unpack (break the link).
  - Prefab badge in the hierarchy.
  - **Open Prefab** edits it in isolation, in its own scene, via the `m_deferred_action` pattern. Save writes the `.hnp` and propagates the change.
- **C#:** no new API in this plan. `Scene.Instantiate(prefab)` is a follow-up.

## Editor UI
- **Import panel** (`src/panels/import_panel.{h,cpp}`, dockable, owned by `EditorLayer`):
  - Left: the queue (multi-select, status badge per item).
  - Center: a preview with its own `Scene` and `SceneViewportRenderer`: ground grid, 1.8 m human silhouette, neutral HDRI, orbit camera, and toggles for wireframe / normals / UV checker / per-material isolate.
  - Right: the checklist, with the settings grouped under it (model, materials, textures). Preset dropdown.
  - Footer: Import, Import All, Remove.
  - Hidden while the queue is empty, so it doesn't clutter the layout.
- **Content browser:**
  - Hides `.meta` and `Source/`. Type icons, type filter chips, search.
  - A `.hnmodel` expands to show its meshes and model prefab, and each sub-asset can be dragged.
  - Context menu: Reimport, Show Source (opens the folder), Apply Preset, Create Material, Create Prefab Variant.
  - Double-clicking `.hnmat` opens the material editor. All file operations go through `AssetRegistry`.
- **Viewport:** the raw glTF drop (`viewport_panel.cpp:50`) is removed. The viewport accepts drops of model (places an instance of its model prefab), prefab and mesh assets. `.hns` drop stays.
- **Inspector (Mesh Renderer):** a mesh asset picker (handle) with a primitive shortcut, **Cast Shadows**, and a **Materials** list with one row per submesh: override handle or "(mesh default)", drop target for `.hnmat`, New / Edit / Clear.
- **Hierarchy create menu:** a `3D Object` submenu (Cube / Plane / Sphere / Cylinder) on the create menu and on the entity context menu, as in old 1.6 step 5.
- **Material editor panel** (`src/panels/material_editor_panel.{h,cpp}`):
  - Edits the shared material from `AssetManager` live: color pickers, sliders, the material-level UV tiling/offset/rotation, alpha mode, double-sided.
  - Each texture slot is a drop target for `.hntex`, with Clear.
  - Dirty marker plus Save (Ctrl+S while focused) and Revert.
  - Unsaved materials trigger a warning on project close.
  - Texture thumbnails only if an ImGui texture path already exists; no new descriptor code for this.
- **Asset Health panel** (`src/panels/asset_health_panel.{h,cpp}`):
  - Runs every check across the project's imported assets.
  - Shows a table (asset, check, status, finding) with filters by status/type/check.
  - Multi-select bulk fix writes the settings and re-cooks.
  - Also lists broken handles (references to assets that no longer exist) found in scenes and prefabs.

## Milestones (in order)

### A1 — Asset identity
- `AssetHandle`, `AssetType`, `.meta` read/write, `AssetRegistry` (scan, auto-meta, duplicate-GUID repair, move/rename/remove).
- Wire it into project open/close (`AssetPaths` project switch, `EditorLayer` deferred close) and the runtime start.
- Content browser rename/move/delete go through the registry. Add `Source/` to `ProjectTemplate`.
- Done when: opening Sandbox and FirstGame writes `.meta` for every asset. Renaming/moving in the content browser keeps the `.meta` paired with its file. The editor still starts with no project. Closing a project empties the registry.

### A2 — `MeshBuilder` and built-in primitives (old 1.6 steps 1–2)
- Move the file-static helpers in `loaders/gltf_loader.cpp` into `renderer/mesh_builder.{h,cpp}`: `VertexBuild` (L43), `VertexPBR` + pack helpers (L55–118), `generate_tangents` (L653), `build_meshlet_geometry` (L1251), `PrimResult`/`finalize_meshlet_buffers` (L1390, L1475–1572).
- API: `MeshBuilder::build(name, std::span<const SubmeshGeometry>) -> Ref<Mesh>`, where `SubmeshGeometry = { vertices, indices, Ref<Material> }`. Reuses meshopt + meshlet + `allocate_meshlet_heap_blocks` unchanged. The async glTF path keeps its threading.
- `renderer/primitive_meshes.{h,cpp}`: cube (24 vertices, hard normals), plane (1×1 on XZ, facing +Y), sphere and cylinder (r = 0.5). Unit size, correct UVs, built lazily and cached, released in renderer shutdown.
- Primitives are built-in mesh assets with fixed `engine:` handles. Generated in code; no `engine_content` files.
- Done when: the Sandbox glTF corpus renders identically before and after the extraction (screenshots, Full and Lite). Primitives render under Full, Lite and the path tracer.

### A3 — Cast Shadows flag
- `MeshRendererComponent::cast_shadows = true`. Serialized as `CastShadows`, defaulting to true when the key is missing, so old scenes load unchanged. Inspector checkbox.
- `Renderer3D::submit_submesh(..., bool cast_shadows = true)` → `MeshletDrawCommand::cast_shadows`. `scene.cpp` passes `mr.cast_shadows`.
- `flush_meshlet_draws` (`renderer_3d_meshlet.cpp`): add variant bit `4 = no shadows` alongside `blend | cull_none`, and skip the `shadow_draw_list.push_back` for those groups. Pipeline selection ignores the bit. This requires no shader or buffer changes, and covers both point-light cubemaps and directional CSM, since both replay `shadow_draw_list`.
- Path tracer: TLAS instance mask. Non-casters get a mask bit that the shadow ray's `traceRayEXT` cull mask excludes. Primary rays still hit them.
- Done when: a point light inside the lantern glass lights the room, the frame bars still cast shadows, and the path tracer agrees.

### A4 — Cooked formats and cooker
- Vendor `bc7enc_rdo` (+ `rgbcx`) and `bcdec`. Enable `textureCompressionBC`, and record its absence so Lite can fall back.
- `asset/cooked_mesh.{h,cpp}` (`.hnmesh` write/read) and `asset/cooked_texture.{h,cpp}` (`.hntexc` write/read, mip generation, BC encode per role table).
- `VulkanTexture2D` create-from-compressed-mips. `Mesh` create-from-cooked (straight to `GlobalMeshletBuffers`).
- Cooker job queue on enkiTS with cache-key staleness and placeholder-until-ready.
- Done when: a cooked mesh and texture load with no tinygltf or stb in the call stack. Cooked textures match the source visually, and VRAM per 4k color texture drops about 4×. Deleting `Cache/` re-cooks everything on next open.

### A5 — Texture and material assets (old 1.6 steps 3–4)
- `.hntex` descriptor + `.hnmat` serializer (`renderer/material_serializer.{h,cpp}`) with handles. `AssetManager` load/cache/reload/clear.
- `MeshRendererComponent` references its mesh by handle. Material slots are serialized:
  ```yaml
  MaterialOverrides:
    - { Submesh: 0, Material: 5d2c…91 }
  ```
  Only overrides with a handle are written; in-memory overrides log one warning and are skipped. Primitives get overrides like any other mesh (submesh 0).
- Path tracer honors UV transforms (old 1.6 step 6): pack `uv_scale_offset`/`uv_rotation` into its material struct (`renderer_3d_pathtracer.cpp:1170–1206`) and apply `apply_uv_transform` in `PathTrace_Material.comp:300–335`.
- Optional (Lite, dev convenience): scale/offset in `LitePush` + `Renderer3D_Lite.glsl`.
- Done when: a handwritten `.hnmat` tiles correctly on a scaled cube. A shared material edited by two entities updates both. Overrides survive save/reload in the editor and in `Honey_Runtime`. Raster and path tracer match.

### A6 — Linked prefabs
- `PrefabInstanceComponent`, `PrefabLinkComponent`, deterministic instance UUIDs, override diff and apply, instance serialization, propagation on prefab save.
- Nested prefabs and variants. Inspector override UI (bold, Revert, Apply All, Revert All, Unpack), hierarchy badge, Open Prefab edit mode.
- Done when: three instances of a prefab, one with an overridden light color. Editing the prefab updates all three, and the override survives save/reload. A variant of a variant works. Unpack produces plain entities.

### A7 — Model import
- `asset/importer/`: analyzer (`ImportReport`), check registry + initial checks, commit (copy to `Source/`, write descriptors, extract `.hntex`/`.hnmat` with content-hash dedupe, generate model prefab), re-import from an existing `.hnmodel`.
- Presets: `Assets/.honey/import_presets.yaml`, or a `Settings:`-adjacent block in `.honeyproj`; choose one when implementing.
- Done when: importing the Poly Haven lantern (by API, before the UI) produces the files above, flags brass transmission (fixed) and glass BLEND (`CastShadows: false`), and the model prefab drops into a scene correctly. Re-importing gives identical output.

### A8 — Editor UI
- Import panel (queue, preview, checklist, settings, presets, batch, keyboard), the Import… button, content browser changes, viewport drop changes, Mesh Renderer inspector, `3D Object` menu, material editor panel.
- Done when: importing five Poly Haven models in one batch with a preset takes a few clicks. Every checklist row links to its setting. Building a textured, tiled 5×3 m stone wall from a primitive and a `.hnmat` needs no file editing.

### A9 — Re-import and Asset Health
- Source change detection (hash on project open and on editor focus regain). If the checklist results are unchanged, cook silently; otherwise re-queue in the Import panel with a diff.
- Asset Health panel, including the broken-handle report.
- Done when: editing a source texture outside the editor shows up in the scene after the window regains focus, with no dialog. Changing the glTF so a check changes re-queues the model. Asset Health lists every flagged asset in Sandbox and bulk-fixes a selection.

### A10 — Migration and legacy removal
- **Migrate Project** command:
  - Imports every glTF and image in `Assets/` with default settings into `Source/`.
  - Rewrites scene and prefab references from paths to handles, covering `GltfSourcePath`/`MeshPath`, sprite/skybox/audio/font/icon/script file paths.
  - Reports anything it couldn't resolve.
- Then delete the legacy readers (`GltfSourcePath`/`MeshPath`), `spawn_gltf_scene_tree` / `src/gltf_entity_builder.h`, the path-keyed `m_gltf_tree_cache`, and load-time tinygltf use outside the importer.
- Update CLAUDE.md: assets are referenced by handle, the Source/Assets/Cache roles, and that `AssetPaths::resolve`/`to_portable` are for raw paths only.
- Note for export (sample game §4.4): the dependency walk follows handles, and exports ship cooked data instead of `Assets/` sources.
- Done when: Sandbox and FirstGame are migrated, the glTF corpus scenes render identically to before, and nothing in the engine reads a glTF outside `asset/importer/`.

## Out of scope / follow-ups
- Source formats other than glTF (FBX, OBJ, `.blend`).
- HDRI, audio and font import pipelines. They get handles and `.meta` in A1/A10 but no import settings or cooking yet.
- Material graphs, material thumbnails/preview spheres in the content browser, triplanar/world-space UVs, primitive parameters (subdivisions, size fields), automatic colliders on import or on primitives.
- Skinned meshes and animation import.
- LODs and mesh simplification at import (meshoptimizer can do it; add it as a setting later).
- `_SRGB` texture formats (see the color-space invariant).
- C# `Scene.Instantiate(prefab)`.
- A CLI cooker / export-time cook (the cooker is engine-side, so this becomes possible).

## Verification (end-to-end)
1. **Lantern:**
   1. Import Poly Haven `Lantern_01` with the Import button.
   2. The checklist flags brass transmission (auto-fixed) and glass BLEND (cast shadows off).
   3. Import, make a `Lantern.hnp` variant with a point light inside, and place it.
   4. The light isn't blocked by the glass, and the frame casts shadows on the table and walls.
2. **Linked prefabs:** place three lanterns and override one's light color. Edit the prefab: all three update and the override survives save/reload.
3. **Identity:** rename and move the model, its materials and textures in the content browser. Every scene still loads with nothing missing.
4. **Portability:** copy the project to another folder and delete `Cache/`. Opening it re-cooks in the background, and it renders the same in the editor and in `Honey_Runtime --project <copy>`.
5. **Memory:** the lantern's texture VRAM drops about 4× with no visible difference (renderer debug panel + screenshot comparison).
6. **Lite:** editor Play under Lite loads and renders cooked assets.
7. **Migration:** after Migrate Project on Sandbox, the glTF corpus scenes render identically to screenshots taken before migration.
8. **No project:** the editor starts with no project open, then opens and closes projects repeatedly with no leaked assets (GPU memory steady).
