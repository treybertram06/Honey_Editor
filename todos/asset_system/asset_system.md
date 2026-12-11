# Asset System: identity, import, cooked assets and materials

Goal: replace "drag a source file into the viewport" with a real asset pipeline. Every asset has a stable identity. Foreign files (glTF, images) go through an explicit **Import** review that checks them and records every decision as a setting. The engine loads cooked data only. Materials are editable assets.

The design favors **speed and mastery over hand-holding**. A checklist shows at a glance whether an asset is correct, defaults give a good result without any interaction, and batch operations, presets and the keyboard let a competent user get through a lot of assets quickly. It doesn't explain things the user is expected to know.

This plan absorbs the sample game plan's former Phase 1.6 (built-in primitives + `.hnmat` material assets). Split out on 2026-12-02 (they only need handles from this plan):
- **Linked prefabs** → `todos/linked_prefabs/linked_prefabs.md` (was A6).
- **Cast Shadows flag** → `todos/cast_shadows/cast_shadows.md` (was A3).

Workflow: milestones are broken into chunks per `todos/WORKFLOW.md`; each milestone links its doc when started.

## Why (state of the engine, 2026-11-28)
- **Dropping a glTF** onto the viewport (`src/panels/viewport_panel.cpp:50`) runs `spawn_gltf_scene_tree` (`src/gltf_entity_builder.h`). That creates one entity per glTF node, and each mesh entity stores only `GltfSourcePath` + `GltfNodeName`. Every scene load parses the source file again (`scene_serializer.cpp:668–688`, path-keyed `m_gltf_tree_cache`).
- **Materials** exist only in memory, rebuilt from the glTF on every load. `material_overrides` is never serialized (placeholders at `scene_serializer.cpp:108` / `:692`). You can't make a lasting change to how a model looks.
- **Identity is the path.** Moving or renaming a file breaks every scene that references it.
- **There's no import step.** Textures are decoded from 4k JPGs into uncompressed RGBA8 every load. No BC encoder is vendored and `textureCompressionBC` isn't enabled. The Poly Haven lantern's three textures take roughly 250 MB of VRAM.
- **Problems in the source data are invisible.** The Poly Haven lantern's brass material has `KHR_materials_transmission: 1` on an opaque metal, and its glass is `alphaMode: BLEND`. Both affect rendering (glass blocking its own light's shadows), and the only way to find them was reading the JSON.

## Decisions (2026-12-02 review)
1. **Sidecar layout** (Unity/Godot model), not `Source/` + descriptors. Sources live in `Assets/`; one `.meta` beside each holds its identity *and* its import settings. Why: one committed file per asset instead of three, no copy step, no duplicated sources, drop-in-folder import, and A1's handles carry through migration unchanged.
2. **Generated materials are extracted once and user-owned.** Re-import never overwrites a `.hnmat` or texture settings the user edited; it only updates the model's mapping. A per-model **Re-extract Materials** action restores the importer's version on request.
3. **Sub-asset ids are assigned once and persisted** in the model's `.meta`; re-import matches by name, then glTF index, and keeps existing ids.
4. **Change detection is mtime + size first**, content hash only when those differ.
5. **Dedupe key = content hash + import settings.**
6. **Single-channel textures are never bound directly:** a material's separate roughness/metallic/AO inputs are packed into one ORM texture when the material is cooked.
7. **Normal maps: every shader reconstructs Z from XY** (works for legacy RGB and cooked BC5 alike, no format flag).
8. **Cooked mips are filtered in linear space**, then re-encoded to gamma for color roles.
9. **No `bcdec` / Lite BC fallback:** `textureCompressionBC` is confirmed supported on the user's Apple Silicon Mac via MoltenVK.
10. **`Honey_Runtime` never cooks.** Missing or stale cooked data → it refuses to start with "open the project in the editor to cook it". A CLI cook is a follow-up.
11. **Asset lifetime:** `AssetManager` owns every loaded asset for the engine's lifetime; components store handles and resolve them each frame; unused assets are released at scene change; GPU resources are destroyed only after frames in flight retire.
12. **Reference index** (who references what), in memory, rebuilt on project open and updated on save. Not persisted.
13. **Registry is readable from any thread** (shared lock); mutations are main-thread only.
14. **Script asset references the Unity way:** public asset-typed fields on an `EntityScript`, assigned in the inspector, stored as handles (A10). Path-based script APIs keep working through the registry / shipped manifest.
15. **No undo in this plan.** Destructive operations confirm first. (Undo is in `short_todos.md`.)
16. **Automated tests:** wanted; the method is decided in a separate discussion before A4. `asset/` code is written to be testable (pure functions, no editor dependencies).
17. Up-axis check dropped (glTF mandates Y-up).

## Invariants (hold across every step)
- **The source is never modified.** Every fix the importer makes, automatic or user-chosen, is an import setting in the source's `.meta`. Re-importing the same source with the same settings gives the same result every time.
- **User-owned outputs are never overwritten.** Extracted `.hnmat` files and edited texture settings survive re-import; only the explicit Re-extract action replaces them.
- **Two locations, one role each:**
  - `Assets/`: everything the project owns, sources included (glTF, `.bin`, images, `.hnmat`, `.hnp`, `.hns`, HDR, audio, fonts). Every *addressable* file has a `.meta` beside it. Committed.
  - `Cache/`: cooked binaries. Can always be regenerated, never committed, never the authoritative copy of anything. Deleting `Cache/` costs a re-cook and nothing else.
- **New formats reference assets by `AssetHandle`, never by path.** Paths appear only for display and diagnostics. A rename or move must never break a reference.
- **Components hold handles, never cached asset pointers.** The renderer resolves handles through `AssetManager` each frame, so a re-cooked asset swaps in without touching components.
- **Projects are portable.** `.meta` files contain nothing absolute and nothing machine-specific. A project copied to another machine without `Cache/` opens in the editor, re-cooks, and renders the same.
- **Engine never references a project.** Engine built-ins (primitive meshes, the default material, the white texture) have fixed, well-known handles under the `engine:` namespace and need no project files. The registry and asset caches are cleared on project close, and **the editor still starts with no project open**.
- **Heap-only descriptors.** No new `VkDescriptorSetLayout` / pool / `vkCmdBindDescriptorSets` code. BC textures use the existing bindless path. The import preview uses another `SceneViewportRenderer` instance (already instanced separately by `EditorLayer` and `RuntimeLayer`), not a new pipeline.
- **Runtime loads cooked data only.** `Honey_Runtime` never imports or cooks, never runs the checks, and never links tinygltf into a load path. The importer/cooker lives in the engine (`Honey/asset/`) so a future CLI or export-time cook can use it. Its UI is editor-only (`src/panels/`).
- **Lite:** asset loading is an engine feature, so editor Play under Lite must load cooked assets (BC is supported on the target Mac). New rendering features don't need Lite support.
- **GPU lifetime:** `AssetManager` and the primitive mesh cache release GPU resources in renderer shutdown, before device teardown, never in static destructors. Replaced resources go through frame-in-flight deferred destruction.
- **Threading:** registry reads from any thread; registry mutations, project open/close and asset swaps on the main thread.
- **Color space stays as it is.** The renderer stores color textures as UNORM and decodes in the shader with `pow(2.2)` (`vk_texture.cpp:341`). Cooked color textures use `BC7_UNORM` (mips filtered in linear space, see decision 8). Moving to `_SRGB` formats is a separate, deliberate change.
- CLAUDE.md idioms: `Ref`/`CreateRef`, `HN_CORE_*` in the engine and `HN_*` in the editor, `HN_PROFILE_FUNCTION()`, `hnpch.h` first, snake_case, lowercase `enum class` values.

## UX principles (these decide every UI step)
- **The checklist is the main view.** Each row has a status (✔ ok, ⚠ fixed or suspicious, ✖ blocking, ℹ info), a one-line finding, and the setting that controls it. Clicking a row jumps to that setting. A correct asset can be confirmed in one glance, and a problem is never more than one click from its fix.
- **Good defaults, no wizard, nothing modal.** An import you accept without touching anything should already produce a good asset. Everything is editable inline. The panel is docked, so you can keep working while imports wait in the queue.
- **Batch is the normal case.** The queue, the content browser and Asset Health all support multi-select. Settings edits apply to the whole selection, with mixed values shown as `—`. There's **Import All**, and **presets** (named settings bundles stored in the project, e.g. "Poly Haven prop") are applied at import or later.
- **Keyboard-driven:** navigate the queue, toggle a checklist fix, import, reimport, apply a preset, plus search and type filters in the content browser. Shortcuts are listed in tooltips.
- **Re-import is silent unless something changed.** If a source file changed but the checklist results are the same, the asset is cooked in the background. If the results changed, the asset reappears in the Import panel showing what differs.
- **No guidance for unsupported formats.** glTF (`.gltf`/`.glb`) is the only model format. Other files are rejected with a one-line error.

## Layout on disk
```
<Project>/
  <Name>.honeyproj
  Assets/props/Lantern_01/Lantern_01_4k.gltf          (+ .meta: guid, model import settings, mesh/material tables)
  Assets/props/Lantern_01/Lantern_01.bin              (no .meta: a glTF dependency, not addressable)
  Assets/props/Lantern_01/textures/brass_diff.jpg     (+ .meta: guid, texture import settings)   brass_nor_gl.jpg, brass_arm.jpg …
  Assets/props/Lantern_01/materials/brass.hnmat       (+ .meta)   ← extracted on first import, user-owned
  Assets/props/Lantern_01/materials/glass.hnmat       (+ .meta)
  Assets/prefabs/Lantern.hnp                          (+ .meta)
  Cache/cooked/<guid>.hntexc, <guid>_<localid>.hnmesh, <material guid>_orm.hntexc   ← gitignored (template already ignores Cache/)
```
- **`.meta`** (YAML) sits beside every addressable file: `{Guid, Type, FormatVersion}` plus, for importable types, an `Importer:` block. A source with a `.meta` but no `Importer:` block is **unimported** and shows up in the Import queue. Engine-native files (`.hns`, `.hnp`, `.hnmat`) and raw types without import pipelines (HDR, audio, fonts) carry identity only.
- Code that rewrites a `.meta` preserves keys it doesn't know about.
- **Sub-assets** (each mesh in a model, the model prefab) are addressed as `(model handle, local id)`. Local ids come from the persisted table in the model's `.meta` (decision 3). A re-import that drops a sub-asset flags every reference to it (via the reference index).
- The content browser never shows `.meta` files.

## Core types (engine: `Honey/engine/src/Honey/asset/`)
- **`AssetHandle`**: a distinct type wrapping the 64-bit `UUID` (`core/uuid.h`). `AssetType` enum: `model, mesh, texture, material, prefab, scene, hdri, audio, font, icon, script`. Built-in engine handles are constants in `asset/builtin_assets.h`.
- **`AssetRegistry`**:
  - Scans `Assets/` on project open and builds handle ↔ path maps plus type.
  - Writes a `.meta` for any addressable file missing one.
  - If two files claim the same GUID (a file copied outside the editor), one gets a new GUID and a warning names both.
  - `move`/`rename`/`remove` move the `.meta` along with the file. The content browser uses these for all file operations.
  - Readable from any thread (shared lock); mutated on the main thread.
  - Cleared on project close and at runtime shutdown.
- **`AssetManager`**:
  - Owns every loaded asset for the engine's lifetime: handle → asset, with load state (`unloaded / loading / ready / failed`) and async load reusing the existing upload job infrastructure (`enqueue_upload_job`, the `create_async` patterns).
  - Every user of a handle shares one instance. Editing a material updates every user on the next frame, because GPU materials are rebuilt every frame already (`build_gpu_material`).
  - Releases assets nothing references at scene change. Swapped-out GPU resources are destroyed after frames in flight retire.
  - Replaces the path-keyed `TextureCache` for asset textures. `TextureCache` stays for engine and editor textures that aren't assets.
- **Reference index**: handle → referencing assets (scenes, prefabs, materials, models). Built on project open, updated on save, in memory only. Feeds delete warnings, dependent re-cooks (texture → material ORM pack), broken-handle reports and the export dependency walk.
- **Cooker**:
  - Cache key = hash(source bytes + import settings + cooker version), stored in the cooked file header. "Cooker version" covers the vertex layout, meshlet parameters and encoder settings, so changing any of those invalidates the cache.
  - Staleness check: mtime + size per source; hash only when they changed.
  - A missing or stale cooked file is queued on the enkiTS task system (`core/task_system`). The previous cooked version (or a placeholder) stays in use until the new one is ready. Re-cooking never blocks the frame. Progress is visible (a first open of a large project can cook for minutes).

## Cooked formats
Both are our own minimal containers: a versioned header, then data sections. They're an internal cache only this engine reads.
- **`.hnmesh`**: header (magic, version, cache key), vertex stream, index stream, meshlet data already built by `MeshBuilder` (meshoptimizer), bounds, and a submesh table `{index range, meshlet range, default material handle}`. Loading goes straight to `GlobalMeshletBuffers` allocation and upload, with no tinygltf, tangent generation or meshlet build at load time.
- **`.hntexc`**: header (format, dimensions, mip count, cache key) plus the full mip chain, generated at cook time in linear space.

| Role | Format | Notes |
|---|---|---|
| Color / base color / emissive | `BC7_UNORM` | gamma data, decoded in shader as today; mips filtered in linear space |
| Normal map | `BC5_UNORM` | XY only; every shader reconstructs Z. GL/DX convention normalized at cook time |
| ORM (glTF packing: R=AO, G=rough, B=metal) | `BC7_UNORM` | linear |
| Single channel (roughness, metallic, AO) | — | not cooked standalone; packed into the material's ORM (decision 6) |

- Full resolution by default. `MaxSize` is an optional per-texture setting.
- **Encoder:** vendor `bc7enc_rdo` (BC7, plus `rgbcx` for BC5) as a static library.
- **Device:** enable `textureCompressionBC` in `vk_backend.cpp` feature selection. `VulkanTexture2D` gains create-from-compressed-mips (upload each mip; no blit-based mip generation).

## Import settings and material format
**Texture `.meta`:**
```yaml
Guid: 7c1f…e2
Type: texture
FormatVersion: 1
Importer:
  Role: normal            # color | normal | orm | emissive | single
  NormalConvention: gl    # gl | dx (dx flips G at cook)
  MaxSize: 0              # 0 = source size
  Wrap: repeat
  Filter: trilinear
```

**Model `.meta`:**
```yaml
Guid: 2a90…c4
Type: model
FormatVersion: 1
Importer:
  Preset: Poly Haven prop
  Settings: { Scale: 1.0, CollapseEmptyNodes: true, GenerateTangents: auto }
  Materials:                  # one entry per glTF material: where it was extracted and which fixes applied
    - { Gltf: 0, Name: Lantern_01_brass, Material: 5d2c…91, Fixes: [disable_transmission] }
    - { Gltf: 1, Name: Lantern_01_glass, Material: e810…3a, Fixes: [] }
  Meshes:                     # sub-assets; LocalIds assigned once, matched by name then index on re-import
    - { LocalId: 1, Gltf: 0, Name: Lantern_01,       CastShadows: true }
    - { LocalId: 2, Gltf: 1, Name: Lantern_01_glass, CastShadows: false }
  Prefab: { LocalId: 100 }    # generated read-only model prefab (node tree → entities)
```
`CastShadows` is written now and takes effect once the Cast Shadows plan lands.

**`.hnmat`** (YAML, handles):
```yaml
Material:
  BaseColor: [1,1,1,1]
  BaseColorMap: 7c1f…e2
  NormalMap: 91aa…04
  NormalScale: 1.0
  OrmMap: 3b0e…77             # glTF packing; or the separate maps below, packed at cook
  RoughnessMap: 0
  MetallicMap: 0
  OcclusionMap: 0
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
- `OrmMap` and the separate single-channel maps are mutually exclusive; the UI shows whichever is in use. Separate maps are packed into `<material guid>_orm.hntexc` when the material is cooked, keyed by the input handles and their settings.
- **One material-level UV transform** is written into every texture slot's `transform`. The Full-tier shaders already apply it (`apply_uv_transform`, `Renderer3D_MeshletDeferred.glsl:216`).
- `TextureSlot` gains `AssetHandle texture_handle`, and `Material` gains `AssetHandle m_handle` (null = in-memory).
- Unknown keys are ignored. A missing texture logs a warning and falls back to the white texture.

## Import pipeline
1. **Start:** an **Import…** button (File menu + content-browser toolbar, plus a shortcut) opens a multi-select file dialog and copies the files into the content browser's current folder. Files dropped into `Assets/` from outside also count: any importable source without an `Importer:` block joins the Import panel queue.
2. **Analyze** (worker thread, no GPU): tinygltf parse → `ImportReport` (node tree with transforms, meshes with vertex counts/attributes/bounds, materials with every factor and extension, textures with size/channels/content hash, the list of glTF extensions used). The checks run on the report.
3. **Review** in the Import panel (see Editor UI). The preview builds the model from the report with in-memory meshes and materials, so it's interactive before anything is written to disk.
4. **Commit:**
   - Write the `Importer:` block into the source's `.meta` (and each texture's).
   - For each texture: reuse an existing texture asset with the same content hash *and* settings, otherwise configure this one.
   - **First import only:** extract one `.hnmat` per glTF material with the fixes applied. On re-import, existing `.hnmat` files are left alone; only the `Materials:` mapping is updated (new glTF materials get extracted, removed ones are flagged).
   - Generate the model prefab.
   - Queue cooking. The asset is usable straight away (placeholders until cooked).

### Checks
Each check is a pure function `(ImportReport, Settings) → {status, finding, setting key, default fix}`, registered in one table so new checks are one function plus one row. Asset Health uses the same checks on assets that are already imported.

| Check | Finds | Default |
|---|---|---|
| Scale / units | Bounds outside plausible range (e.g. >50 m or <1 cm for a prop); preview shows a 1.8 m reference | Suggest ×0.01 / ×100, not applied |
| Texture role | Role from slot usage + name tokens (`diff`, `col`, `nor_gl`, `nor_dx`, `arm`, `orm`, `rough`, `ao`, `emiss`) | Assign role → BC format |
| Normal convention | `nor_dx` token, or ambiguous | DX → flip G at cook; ambiguous → ⚠ |
| ORM packing | Same texture in both the metallic-roughness and occlusion slots, or `arm` token | Role `orm` |
| Material: transmission | Transmission > 0 on an opaque, metallic material | Disable transmission (⚠ fixed) |
| Material: blend | `BLEND` material | Mesh `CastShadows: false` (⚠ fixed); ℹ suggest `MASK` if alpha is binary |
| Missing data | No normals (generate), no tangents (generate), no UV0 with textures assigned (✖), missing/unreadable texture file (✖) | As noted |
| Node cleanup | Empty pass-through nodes, single-child roots | Collapse |
| Mirrored nodes | Negative or strongly non-uniform scale | ⚠ only |
| Extensions | glTF extensions the engine ignores | ℹ list |
| Duplicates | Textures/materials identical (content + settings) to existing project assets | Reuse existing |

## Editor UI
- **Import panel** (`src/panels/import_panel.{h,cpp}`, dockable, owned by `EditorLayer`):
  - Left: the queue (multi-select, status badge per item).
  - Center: a preview with its own `Scene` and `SceneViewportRenderer`: ground grid, 1.8 m human silhouette, neutral HDRI, orbit camera, and toggles for wireframe / normals / UV checker / per-material isolate.
  - Right: the checklist, with the settings grouped under it (model, materials, textures). Preset dropdown.
  - Footer: Import, Import All, Remove.
  - Hidden while the queue is empty.
- **Content browser:**
  - Hides `.meta`. Type icons, type filter chips, search.
  - A model expands to show its meshes and model prefab, and each sub-asset can be dragged.
  - Context menu: Reimport, Re-extract Materials (confirm), Apply Preset, Create Material.
  - Delete confirms and lists referencing assets from the reference index.
  - Double-clicking `.hnmat` opens the material editor. All file operations go through `AssetRegistry`.
- **Viewport:** the raw glTF drop (`viewport_panel.cpp:50`) is removed. The viewport accepts drops of model (places its model prefab's entities; a linked instance once the linked prefabs plan lands), prefab and mesh assets. `.hns` drop stays.
- **Inspector (Mesh Renderer):** a mesh asset picker (handle) with a primitive shortcut and a **Materials** list with one row per submesh: override handle or "(mesh default)", drop target for `.hnmat`, New / Edit / Clear.
- **Hierarchy create menu:** a `3D Object` submenu (Cube / Plane / Sphere / Cylinder) on the create menu and on the entity context menu.
- **Material editor panel** (`src/panels/material_editor_panel.{h,cpp}`):
  - Edits the shared material from `AssetManager` live: color pickers, sliders, the material-level UV tiling/offset/rotation, alpha mode, double-sided.
  - Each texture slot is a drop target for texture assets, with Clear. ORM vs separate roughness/metallic/AO is a toggle.
  - Dirty marker plus Save (Ctrl+S while focused) and Revert.
  - Unsaved materials trigger a warning on project close.
  - Texture thumbnails only if an ImGui texture path already exists; no new descriptor code for this.
- **Asset Health panel** (`src/panels/asset_health_panel.{h,cpp}`):
  - Runs every check across the project's imported assets.
  - Shows a table (asset, check, status, finding) with filters by status/type/check.
  - Multi-select bulk fix writes the settings and re-cooks.
  - Lists broken handles (references to assets that no longer exist) and orphan `.meta` files, with cleanup.

## Milestones (in order)

### A1 — Asset identity ✅ (`a1_asset_identity.md`)
- `AssetHandle`, `AssetType`, `.meta` read/write (preserving unknown keys), `AssetRegistry` (scan, auto-meta, duplicate-GUID repair, move/rename/remove, shared-lock reads).
- Wire it into project open/close (`EditorLayer`) and the runtime start (`RuntimeLayer`).
- Content browser rename/move/delete go through the registry.
- Done when: opening Sandbox and FirstGame writes `.meta` for every addressable asset. Renaming/moving in the content browser keeps the `.meta` paired with its file. The editor still starts with no project. Closing a project empties the registry.

### A2 — `MeshBuilder` and built-in primitives ✅ (`a2_mesh_builder.md`)
- Move the file-static helpers in `loaders/gltf_loader.cpp` into `renderer/mesh_builder.{h,cpp}`: `VertexBuild` (L43), `VertexPBR` + pack helpers (L55–118), `generate_tangents` (L653), `build_meshlet_geometry` (L1251), `PrimResult`/`finalize_meshlet_buffers` (L1390, L1475–1572).
- API: `MeshBuilder::build(name, std::span<const SubmeshGeometry>) -> Ref<Mesh>`, where `SubmeshGeometry = { vertices, indices, Ref<Material> }`. Reuses meshopt + meshlet + `allocate_meshlet_heap_blocks` unchanged. The async glTF path keeps its threading.
- `renderer/primitive_meshes.{h,cpp}`: cube (24 vertices, hard normals), plane (1×1 on XZ, facing +Y), sphere and cylinder (r = 0.5). Unit size, correct UVs, built lazily and cached, released in renderer shutdown.
- Primitives are built-in mesh assets with fixed `engine:` handles. Generated in code; no `engine_content` files.
- Done when: the Sandbox glTF corpus renders identically before and after the extraction (screenshots, Full and Lite). Primitives render under Full, Lite and the path tracer.

### A3 — `AssetManager` and reference index
- `AssetManager` (load states, async load, shared instances, release at scene change, deferred GPU destruction, renderer-shutdown release). Handles resolved per frame by the renderer.
- Reference index (build on open, update on save).
- Content-browser delete lists referencing assets; rename/move warn about references too (A1 has no warning for them).
- Rename/move of a scene listed in the `.honeyproj` (`StartScene`, `Scenes:`) rewrites the manifest path (found in A1.4; until then the project loses its start scene).
- Done when: two entities sharing a mesh share one GPU allocation; switching scenes releases assets only the old scene used (renderer debug panel memory drops); deleting a referenced asset shows its users; project close leaves nothing loaded.

### A4 — Cooked formats and cooker
- Testing method decided before this milestone (decision 16); the cooker's determinism is the first thing it covers.
- Vendor `bc7enc_rdo` (+ `rgbcx`). Enable `textureCompressionBC`.
- `asset/cooked_mesh.{h,cpp}` (`.hnmesh` write/read) and `asset/cooked_texture.{h,cpp}` (`.hntexc` write/read, linear-space mip generation, BC encode per role table).
- Normal-map Z reconstruction in every shader that samples a normal map: `Renderer3D_Meshlet.glsl`, `Renderer3D_MeshletDeferred.glsl`, `Renderer3D_DeferredGeometry.glsl`, `Renderer3D_Forward.glsl`, the path tracer's material shader and `Renderer3D_Lite.glsl`.
- `VulkanTexture2D` create-from-compressed-mips. `Mesh` create-from-cooked (straight to `GlobalMeshletBuffers`).
- Cooker job queue on enkiTS with mtime/size + cache-key staleness, placeholder-until-ready and visible progress.
- `Honey_Runtime` refuses to start, with a clear message, when cooked data is missing or stale.
- Done when: a cooked mesh and texture load with no tinygltf or stb in the call stack. Cooked textures match the source visually (including mips at distance), and VRAM per 4k color texture drops about 4×. Deleting `Cache/` re-cooks everything on next editor open. The runtime on an uncooked project exits with the message.

### A5 — Texture and material assets (old 1.6 steps 3–4)
- Texture import settings in `.meta`; `.hnmat` serializer (`renderer/material_serializer.{h,cpp}`) with handles; ORM packing of separate single-channel maps at material cook.
- `MeshRendererComponent` references its mesh by handle. Material slots are serialized:
  ```yaml
  MaterialOverrides:
    - { Submesh: 0, Material: 5d2c…91 }
  ```
  Only overrides with a handle are written; in-memory overrides log one warning and are skipped. Primitives get overrides like any other mesh (submesh 0).
- Path tracer honors UV transforms (old 1.6 step 6): pack `uv_scale_offset`/`uv_rotation` into its material struct (`renderer_3d_pathtracer.cpp:1170–1206`) and apply `apply_uv_transform` in `PathTrace_Material.comp:300–335`.
- Optional (Lite, dev convenience): scale/offset in `LitePush` + `Renderer3D_Lite.glsl`.
- Done when: a handwritten `.hnmat` tiles correctly on a scaled cube. A shared material edited by two entities updates both. A material with separate roughness and AO maps renders the same as its pre-packed ORM equivalent. Overrides survive save/reload in the editor and in `Honey_Runtime`. Raster and path tracer match.

### A6 — Model import
- `asset/importer/`: analyzer (`ImportReport`), check registry + initial checks, commit (import settings into `.meta`, extract-once `.hnmat`, content+settings dedupe, persisted sub-asset ids, model prefab), re-import that keeps user-owned outputs, Re-extract Materials.
- Presets: `Assets/.honey/import_presets.yaml`, or a `Settings:`-adjacent block in `.honeyproj`; choose one when implementing.
- Done when: importing the Poly Haven lantern (by API, before the UI) produces the files above, flags brass transmission (fixed) and glass BLEND (`CastShadows: false`), and the model prefab drops into a scene correctly. Re-importing gives identical output. Editing `brass.hnmat`, then re-importing, keeps the edit. Renaming a mesh node in the glTF and re-importing keeps its LocalId.

### A7 — Editor UI
- Import panel (queue, preview, checklist, settings, presets, batch, keyboard), the Import… button, content browser changes, viewport drop changes, Mesh Renderer inspector (mesh picker), material editor panel. (The `3D Object` menu moved to A2.4.)
- Done when: importing five Poly Haven models in one batch with a preset takes a few clicks. Every checklist row links to its setting. Building a textured, tiled 5×3 m stone wall from a primitive and a `.hnmat` needs no file editing.

### A8 — Re-import and Asset Health
- Source change detection (mtime/size, then hash) on project open and on editor focus regain; also picks up files added outside the editor. If the checklist results are unchanged, cook silently; otherwise re-queue in the Import panel with a diff.
- Asset Health panel, including the broken-handle and orphan-meta reports.
- Done when: editing a source texture outside the editor shows up in the scene after the window regains focus, with no dialog. Changing the glTF so a check changes re-queues the model. Asset Health lists every flagged asset in Sandbox and bulk-fixes a selection.

### A9 — Migration and legacy removal
- **Migrate Project** command:
  - Imports every glTF and image in `Assets/` with default settings, in place. Their A1 handles are kept.
  - Rewrites scene and prefab references from paths to handles, covering `GltfSourcePath`/`MeshPath`, sprite/skybox/audio/font/icon/script file paths.
  - Reports anything it couldn't resolve.
- Then delete the legacy readers (`GltfSourcePath`/`MeshPath`), `spawn_gltf_scene_tree` / `src/gltf_entity_builder.h`, the path-keyed `m_gltf_tree_cache`, and load-time tinygltf use outside the importer.
- Update CLAUDE.md: assets are referenced by handle, the Assets/Cache roles and sidecar `.meta`, and that `AssetPaths::resolve`/`to_portable` are for raw paths only.
- Export (sample game §4.4): the dependency walk uses the reference index; exports ship cooked data plus a **cooked asset manifest** (handle → cooked file, path → handle) that the shipped runtime loads instead of scanning `Assets/`. Path-based script APIs (`Scene.Load`, `InstantiatePrefab`) resolve through it.
- Done when: Sandbox and FirstGame are migrated, the glTF corpus scenes render identically to before, and nothing in the engine reads a glTF outside `asset/importer/`.

### A10 — Asset references in scripts
- Depends on the C# plan's step 6 (inspector shows an `EntityScript`'s public fields), which isn't implemented yet.
- Asset-typed public fields (`public Prefab Lantern;`, `public Material Glow;`, scenes, textures, audio) shown in the inspector as asset pickers / drop targets, serialized per entity as handles, resolved through `AssetManager` when the script is created.
- Done when: a script with a `Prefab` field assigned in the inspector instantiates it at runtime, the assignment survives renaming/moving the prefab, and it works in an exported build.

## Out of scope / follow-ups
- Source formats other than glTF (FBX, OBJ, `.blend`).
- HDRI, audio and font import pipelines. They get handles and `.meta` in A1/A9 but no import settings or cooking yet.
- Material graphs, material thumbnails/preview spheres in the content browser, triplanar/world-space UVs, primitive parameters (subdivisions, size fields), automatic colliders on import or on primitives.
- Skinned meshes and animation import.
- LODs and mesh simplification at import.
- `_SRGB` texture formats (see the color-space invariant).
- Undo/redo (`short_todos.md`). Delete to the OS trash (`short_todos.md`).
- A CLI cooker / export-time cook (the cooker is engine-side, so this becomes possible).

## Verification (end-to-end)
1. **Lantern:** drop Poly Haven `Lantern_01` into `Assets/` (or use Import…). The checklist flags brass transmission (auto-fixed) and glass BLEND (cast shadows off). Import and place it; it renders correctly.
2. **User edits survive:** change `brass.hnmat`'s color, touch the source glTF, regain focus: re-import keeps the edit.
3. **Identity:** rename and move the model, its materials and textures in the content browser. Every scene still loads with nothing missing.
4. **Portability:** copy the project to another folder and delete `Cache/`. The editor re-cooks in the background and renders the same; `Honey_Runtime --project <copy>` refuses before the cook and renders the same after it.
5. **Memory:** the lantern's texture VRAM drops about 4× with no visible difference (renderer debug panel + screenshot comparison). Switching to a scene without the lantern releases it.
6. **Lite:** editor Play under Lite loads and renders cooked assets.
7. **Migration:** after Migrate Project on Sandbox, the glTF corpus scenes render identically to screenshots taken before migration.
8. **No project:** the editor starts with no project open, then opens and closes projects repeatedly with no leaked assets (GPU memory steady).
