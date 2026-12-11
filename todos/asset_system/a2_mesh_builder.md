# A2 — `MeshBuilder` and built-in primitives

Parent: `asset_system.md` → A2. Status: 🔨 (planned 2026-12-08). Workflow: `todos/WORKFLOW.md`.

Goal: mesh construction (vertex packing, tangents, meshopt + meshlets, concatenation into `GlobalMeshletBuffers`,
GPU upload) lives in one engine class, `MeshBuilder`, that the glTF loader and any code-generated mesh share. On top
of it, four built-in primitive meshes (cube, plane, sphere, cylinder) with fixed engine handles. Nothing here touches
project files or `AssetManager` (A3); A5 later makes `MeshRendererComponent` reference *any* mesh by handle.

## Inherited invariants (do not violate)
- **Engine never references a project.** Primitives and their default material are generated in code with fixed,
  well-known handles. They need no project and no `engine_content` files, and they work with no project open.
- **GPU lifetime.** The primitive cache releases its meshes in `Renderer::shutdown()`, before device teardown, never in
  a static destructor.
- **Heap-only descriptors.** `MeshBuilder` keeps using `VulkanRendererAPI::allocate_meshlet_heap_blocks`; no new
  descriptor-set code. Primitives go through the same meshlet buffers as glTF meshes, so every path (meshlet, classic
  g-buffer, Lite, path tracer) draws them with no per-path code.
- **Lite.** Primitives must render in the editor under Lite (Lite pulls vertices from `GlobalMeshletBuffers`, so this
  holds as long as they're ordinary `Mesh`es).
- **New formats reference assets by `AssetHandle`, never by path.** If a primitive is written into a scene, it is
  written as a handle.
- **Async glTF threading stays as it is.** The extraction doesn't move work between threads (worker vs main), even where
  today's split looks wrong (see Found along the way).
- **The extraction is behaviour-neutral.** Same vertex layout (24-byte `VertexPBR`, `VERTEX_STRIDE=6`), same meshopt
  parameters (64 vertices / 124 triangles, cone weight 0), same buffer usage flags. The glTF corpus must render the
  same before and after.
- **Engine/editor split.** `MeshBuilder` and primitives are engine (`renderer/`); any menu or inspector UI is editor
  (`src/panels/`).
- CLAUDE.md idioms: `Ref`/`CreateRef`, `HN_CORE_*` in the engine, `HN_PROFILE_FUNCTION()`, `hnpch.h` first, snake_case,
  no free-floating helpers (functions belong to `MeshBuilder` or `PrimitiveMeshes`).

## Facts from the code (2026-12-08) that the parent plan didn't state
- The plan's line numbers for `gltf_loader.cpp` (2221 lines) are still right: `VertexBuild` L43, `VertexPBR` + packing
  L55–118, `generate_tangents` L653, `build_meshlet_geometry` L1251, `PrimResult` L1390, `finalize_meshlet_buffers`
  L1475. Everything is in an anonymous namespace.
- **Mesh concatenation exists twice.** The sync / legacy path (`collect_prims_for_gltf_mesh` → `finalize_meshlet_buffers`,
  L1396–1572) concatenates, builds the flat index buffer and creates the GPU buffers in one function. The async
  scene-tree path splits it: `build_pending_mesh_payload_for_gltf_mesh` (L1574) concatenates on the worker into
  `PendingMeshletBuffersPayload`, and `finalize_pending_mesh_payload` (L1757) rebuilds the flat indices from a triangle
  prefix sum and creates the GPU buffers on the main thread. Same result, two implementations. "Move the helpers" alone
  leaves this duplication; the natural `MeshBuilder` seam is **CPU build** (thread-safe) + **upload** (main thread).
- **Upload threads** (corrected 2026-12-10): both async loaders parse on a TaskSystem worker, then hand a finalize job to
  `VulkanBackend::enqueue_upload_job`, so GPU buffers and heap blocks are created on the **upload thread** (`enqueue_main`
  is only the non-Vulkan fallback). The flat loader does its whole CPU build in that job too; the tree loader builds on
  workers first. The sync tree loader (glTF dropped on the hierarchy panel) does everything on the main thread.
- Packing happens during glTF extraction (`extract_primitive_data`/`_payload` produce `VertexPBR` directly), with
  `generate_tangents` on `VertexBuild` first.
- **No material = rough white metal.** Raster `build_gpu_material(nullptr)` uses `GPUMaterial` defaults
  (`gpu_types.h:66`: metallic 1, roughness 1) with the white texture, and the path tracer's null `MaterialInfo` is the
  same; Lite only uses the base colour (1). `Material`'s own defaults are glTF's (`metallic_factor = 1.0`,
  `roughness_factor = 1.0`), so a plain `Material::create()` is a rough metal too. Primitives therefore need their own
  explicit default material (dielectric).
  `Renderer3D` already owns a `default_material` (`renderer_3d.cpp:26`), but it's renderer-internal state.
- `renderer_3d_pathtracer.cpp:840` hardcodes `vertexStride = 24` with a comment pointing at `gltf_loader.cpp`.
- `MeshRendererComponent` (`components.h:110`) holds `Ref<Mesh>` plus `mesh_path` / `gltf_source_path` +
  `gltf_node_name`. The serializer writes only those paths (`scene_serializer.cpp:97–111`), so an entity whose mesh came
  from code is saved with no mesh and loads empty.
- The hierarchy has no create-object menu beyond "Create Empty Entity" (`scene_hierarchy_panel.cpp:101`) and
  "Create Child" (`:244`). The plan puts the `3D Object` submenu in A7.
- `Honey/engine/CMakeLists.txt` lists sources explicitly (`mesh.cpp` at L219, `gltf_loader.cpp` at L221).

## Before A2.1: baseline screenshots
The done-when compares renders before and after the extraction, so the "before" has to exist first. In Sandbox, for
each glTF corpus test scene: one screenshot under Full (meshlet), one with `GeometryPath: Classic`, one under Lite
(renderer debug panel), and one path-traced, from a saved camera. Keep them outside the repo
(e.g. `~/Desktop/a2_baseline/`).

## Decisions
- 2026-12-08: Milestone planned. Four chunks: pure move, unify the two concatenation paths, primitives + built-in
  handles, then a way to create and save primitives (pending the open questions below).
- 2026-12-08: A2.1 driver is `claude`.
- 2026-12-08: The hierarchy `3D Object` submenu moves from A7 into A2.4 (the only honest way to hand-test primitives).
- 2026-12-08: A2.4 writes `Mesh: <handle>` for built-in meshes now (the A5 format; A5 widens resolution to project meshes).
- 2026-12-10: A2.2 driver is `claude`.
- 2026-12-10: A2.2 also merges the two copies of the glTF attribute-reading code (both had to change to `SubmeshGeometry` anyway).
- 2026-12-10: Classic geometry has been disabled for a while, so it's dropped from the remaining hand tests.
- 2026-12-10: A glTF with no usable primitives loads as null (= failed) on the flat path, instead of an empty `Mesh`.
- 2026-12-10: A2.3 driver is `claude`.
- 2026-12-10: Built-in handles use the reserved range `1…0xFFFF`; `AssetHandle::generate()` never returns anything below `0x10000`.
- 2026-12-10: Primitives' default material is white, metallic 0, roughness 0.5. Sphere 32×16, cylinder 32 segments.
- 2026-12-10: A2.3 is hand-tested with a temporary call in `EditorLayer::on_attach` (marked `TEMP A2.3`), removed before its commit.
  Visual checks happen in A2.4.

## Chunks

### A2.1 — Extract the mesh-building helpers into `MeshBuilder` (pure move) ✅ implemented, hand-tested (Honey 255beb0)
Implemented: new `renderer/mesh_builder.{h,cpp}` holding `VertexBuild`, `VertexPBR` (+ size `static_assert`), the
`packed_vec*` aliases and `class MeshBuilder` (public statics `pack_vertex`, `generate_tangents`, `build_meshlet_geometry`;
nested `MeshletBuildResult`; private oct/half packing helpers; constants `k_vertex_floats`, `k_max_meshlet_vertices` 64,
`k_max_meshlet_triangles` 124, `k_meshlet_cone_weight` 0). Bodies moved verbatim; `gltf_loader.cpp` calls `MeshBuilder::…`.
Path tracer uses `sizeof(VertexPBR)` for the BLAS stride. glTF corpus matched the baseline under Full, Classic, Lite and PT.
Deviations: the path tracer had two stride literals (lines 841 and 958), not one; both changed. The header includes
meshoptimizer (needed by `MeshletBuildResult`).
Deferred: whether `MeshletBuildResult` stays public is an A2.2 call (it is what `build_cpu` will produce per submesh).

### A2.2 — One CPU build + upload path ✅ implemented, hand-tested (Honey 48ee27b)
Implemented: `MeshBuilder::build_cpu` (pure CPU, any thread), `upload` (buffers + heap blocks, null when there are no
submeshes) and `build` (both), with `SubmeshGeometry` in and `MeshBuildData` between. All three glTF paths (async tree,
sync tree, flat) go through them; `gltf_loader.cpp` has no concatenation code left. One `extract_primitive_geometry`
replaces the two copies of the attribute reading. `MeshletBuildResult`, `build_meshlet_geometry` and `pack_vertex` are
private. Old and new CPU output compared byte-identical on Buggy, Sponza, FlightHelmet, Box and Bistro Exterior.
Deviations: `upload` takes `const MeshBuildData&`, not `&&` (the arrays are only read). The flat index buffer is built on
the worker instead of the upload thread on the async tree path.
Deferred: none. The hand test also turned up a device loss on scene switch, see Found along the way.

### A2.3 — Built-in handles and primitive meshes ✅ implemented, hand-tested (Honey b5517db)
Implemented: `asset/builtin_assets.h` (fixed handles for `cube`, `plane`, `sphere`, `cylinder`, `default_material`, plus
`is_builtin` and `name`); `AssetHandle` is `constexpr` and `generate()` stays out of the reserved range below `0x10000`.
`renderer/primitive_meshes.{h,cpp}`: `PrimitiveMeshes::get` builds each mesh through `MeshBuilder` on first use and caches
it, `default_material()` is shared by all four, and `Renderer::shutdown()` releases both. Winding, UV direction, seams and
tangents were checked numerically with a throwaway program; the editor starts and quits cleanly after building all four.
Deviations: `primitive_meshes.h` forward-declares `SubmeshGeometry` instead of including `mesh_builder.h`, because
meshoptimizer isn't on the editor target's include path.
Deferred: how the primitives look on screen → A2.4's hand test.

### A2.4 — Create and save primitives ⬜
Driver: you (suggested)
**Goal:** a user can add a cube/plane/sphere/cylinder to a scene, save, reopen, and get the same primitive back.
**Touches:** `scene/components.h` (`MeshRendererComponent`); `scene/scene_serializer.cpp`; `src/panels/scene_hierarchy_panel.cpp`
(create menu + Mesh Renderer inspector).
**Shape (depends on the open questions):**
- `MeshRendererComponent` gains `AssetHandle mesh_handle`. Serializer writes `Mesh: <hex>` when it's valid, and on load
  resolves it through `PrimitiveMeshes::get`. A non-built-in handle logs "mesh assets arrive in A5" and leaves the mesh
  empty. The path keys stay as they are.
- Hierarchy: a `3D Object` submenu (Cube / Plane / Sphere / Cylinder) on the window's create menu and the entity context
  menu. It creates an entity named after the primitive with a `MeshRendererComponent` (mesh + handle), placed at the
  origin (or under the right-clicked entity as a child).
- Mesh Renderer inspector shows `engine:primitives/cube` (read-only) for a built-in mesh.
**Edge cases / open questions (ask at chunk start):**
1. **Pull the `3D Object` menu forward from A7?** Recommended: it's ~30 lines and the only honest way to hand-test
   primitives. Without it A2's done-when needs a throwaway debug path. A7 then only adds the inspector mesh picker.
2. **Write `Mesh: <handle>` now?** Recommended: it is the A5 format anyway (components reference meshes by handle), and
   without it a saved primitive silently vanishes on reload. A5 widens the resolve step to project meshes; the key doesn't change.
3. Duplicate entity / prefab: both copy the component, so the handle comes along; prefab save goes through the same serializer.
   Check both in the hand test.
4. Runtime: `Honey_Runtime` loads the same scene format, so a primitive must render there too (Full only).
5. One `Ref<Mesh>` is shared by every entity using a primitive. That's safe (`flush_meshlet_draws` groups draws per mesh), as
   long as per-entity changes go through `material_overrides` and never touch the submesh's material.
6. Wrong winding only shows in shadows: the meshlet g-buffer, Lite and the path tracer don't cull, the shadow pipelines do
   (`renderer_3d_shadow.cpp`). So the hand test should include each primitive casting a shadow.
**Done when:** in Sandbox, create one of each primitive, give them different transforms, and check them under Full
(meshlet), Lite and the path tracer: correct shading, no seams on the sphere, UVs visible with a textured
override (or the normal-debug view), sharp cube and cylinder edges. Save, reopen the scene, and they're all there.
Duplicate one and turn one into a prefab; both work. `Honey_Runtime --project ~/Desktop/Sandbox` on a scene with a
cube renders it. The editor still starts with no project and quits with no validation errors.

## Found along the way
- `load_gltf_mesh_async` runs its whole CPU build inside the upload job, so a big flat mesh blocks other uploads (see
  Facts; an earlier note wrongly said it uploads on a TaskSystem worker). A2 keeps that (no threading changes). → A3, where `AssetManager`'s async load puts every upload on the main thread / upload-job path.
- A mesh with no material renders as a rough white metal (raster and path tracer) and as plain white in Lite. A2
  sidesteps it with an explicit primitive material. → `short_todos.md` if it matters: make the null-material fallback
  the built-in default material everywhere.
- `VulkanRendererAPI::free_meshlet_heap_blocks` has no callers, so every mesh leaks its two persistent heap blocks.
  Confirmed 2026-12-10: opening Bistro Exterior twice plus a few smaller scenes in one session asserts with "Resource
  persistent region overflow". → fixed in Honey 1430336: `Mesh`'s destructor frees them.
- 2026-12-10: device lost (Xid 109) when switching scenes, found by the A2.2 hand test but not caused by it: the old loader
  hangs the same way. `flush_meshlet_draws` returned early on a frame with no meshes without clearing `shadow_draw_list`,
  so while the new scene loaded, the shadow passes redrew the old scene's meshes from freed memory. Latent until meshes
  were really freed (probably Honey `e119d0b`, not bisected). → fixed in Honey 9586e68: clear the list first
  (`renderer_3d_meshlet.cpp`). Buffers also now retire through `defer_destroy` (`vk_buffer.cpp`): correct for frames in
  flight, but not what fixed the hang.
- The path tracer's `blas_cache` is keyed by raw `const Submesh*` and was only cleared when the path tracer was
  invalidated, so a new submesh at a reused address got the old mesh's BLAS, and BLASes of closed scenes piled up (3,282
  entries for a 1,591-instance scene in a captured session). → fixed in Honey 0b8d693 (`evict_dead_blas`).
- 2026-12-10: pressing play under the path tracer swapped textures around. The texture descriptors were only rewritten when
  the TLAS was recreated, but play copies the scene, which reorders the texture indices without changing the instance
  count. → fixed in Honey 4bb244c (`renderer_3d_pathtracer.cpp`).
- 2026-12-10: switching between Bistro and Sponza 2-3 times with the path tracer running loses the device. Likely the
  stale `blas_cache` hits above: the closest-hit shader indexes the new mesh's buffers with the old BLAS's primitive ID,
  which can read out of bounds through a raw buffer address. → gone with the `blas_cache` fix (Honey 0b8d693).
- 2026-12-10: `generate_tangents` gives the wrong bitangent sign. It takes `w` from dP/dV, which points *down* the image
  because glTF's V does, while glTF normal maps need the bitangent pointing up. So normal maps have their green channel
  inverted on any mesh without authored tangents. Checked against authored `TANGENT.w`: opposite on ~100% of triangles in
  WaterBottle, Corset and BarramundiFish. Older than A2 (moved verbatim in A2.1), and invisible on primitives until they can
  have a normal map (A5). Likely fix: flip the sign of `w`. → its own bug fix commit, before A5; it changes how glTFs without tangents look.
- 2026-12-10: quitting after the path tracer has run leaks a `VkCommandPool` (`ContextAsyncGraphicsCommandPool`) and a `VkFence`
  (validation error at `vkDestroyDevice`). Found by the A2.3 hand test, not caused by it: `submit_one_time_on_queue` creates them
  on first use, and `VulkanContext::destroy()` never destroys them. Only the path tracer's BLAS builds use the graphics pair; the
  compute pair (frame graph one-time submits) has the same gap. → its own bug fix commit (`vk_context.cpp`).
