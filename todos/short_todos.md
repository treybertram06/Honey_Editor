Organized by impact (how much difference it makes) × effort (how much work it is). Within each
quadrant, roughly highest-value first.

## Not yet prioritized
- **Scenes don't save the editor camera's orbit distance**, so after opening one, Alt+drag orbits at whatever distance was used before. Needs a field in the scene's `Editor: Camera:` block. Found in console commands C3.1.
- **With no meshes in the scene the path tracer skips rendering**, so the viewport keeps showing the previous renderer's last image. Found in console commands C1.
- **Loading `bistro_both.hns` crashes the editor.** Happens in debug and release, also with nothing else loading. The backtraces look like memory corruption: one in the validation layer's sync checks (`vkQueuePresentKHR`), one in `VulkanDescriptorHeap::allocate_persistent_block` on the upload thread. Possibly the `run_async` bug below. Found in console commands C2.2.
- **Ctrl+O, File > Open and dropping a scene into the viewport discard unsaved changes without asking.** New Scene and closing the editor do ask. Found in console commands C2.2.
- **The path tracer doesn't restart accumulation when geometry or materials change**, only when the camera or a light does, so moved or newly loaded objects blend with the old image. Found in console commands C2.2.
- **A glTF dropped into the viewport spawns into the wrong scene** if another scene is opened while it loads: `m_pending_gltf_loads` is only cleared on project switches. Found in console commands C2.2.
- **The editor control socket only works on Linux.** On Windows it logs "not supported"; the macOS path has never been compiled or tested. Found in console commands C2.1.
- **`Platform::open_folder()` (View > Open Captures Folder) has never been compiled or tested on Windows or macOS.** Found in console commands C1.3.
- **`renderer.set` asserts on OpenGL for any renderer but `lite`**, same as the Renderer panel. Found in console commands C2.2.
- **Command errors show a `log_result(...)` prefix in the console when "Func" is on.** Cosmetic. Found in console commands C1.2.
- **glTFs with external images call `run_async` from the Vulkan upload thread.** `load_gltf_mesh_async` finalizes there, which calls `Texture2D::create_async` → `run_async`. enkiTS doesn't know that thread (index `NO_THREAD_NUM`), so `AddTaskSetToPipe` indexes out of bounds. Highest priority of the four task/shutdown bugs: it can corrupt memory during normal loading. Found by reading, not reproduced.
- **Sprite texture loading in `scene_serializer.cpp` (~623) sleep-polls until the texture is done**, tying up a worker. It also captures a raw `SpriteRendererComponent*`, which dangles if the component moves or the scene closes first, and on OpenGL quitting mid-load can hang shutdown. Should be a completion callback. Found by reading, not reproduced.
- **`VulkanBackend::shutdown()` clears `m_initialized` before `stop_upload_thread()` drains the remaining upload jobs**, so quitting mid-load runs them against a backend that says it's uninitialized (assert or leak). Found by reading, not reproduced.
- **`TaskSystem::parallel_for` is wrong for a batch size above 1 or a nonzero `begin`.** It calls `func` once per batch (with the batch index) instead of once per index, and ignores `begin`. Both current callers use `begin = 0` and a batch size of 1, so it's latent, but the default of 64 is wrong. Found by reading, not reproduced.
- **Scene/prefab saves aren't atomic.** `SceneSerializer` writes `.hns`/`.hnp` with a plain `ofstream` (`scene_serializer.cpp:506`, `:528`); a crash mid-save truncates the file. Use `Yaml::write_file_atomic` (temp + rename), as settings and `.meta` files do.
- **Consolidate duplicated helpers into `Honey/utils/`.** `frame_graph_loader.cpp` has its own `iequals`/`to_lower_copy` (→ `StringUtils`); four whole-file readers (`shader_cache.cpp`, `shader_compiler.h`, `slug_font.cpp`, `opengl_shader.h`) and `VulkanPipelineCacheBlob::write_file_atomic` (→ a new `FileUtils`); `game_manifest.cpp` loads YAML by hand (→ `Yaml::read_file`).
- **`EditorLayer::save_scene_as` doesn't update `m_scene_filepath`** (only `open_scene` does), so Ctrl+S after Save As writes to the *old* file again. Found in asset system A1.4.
- **`Honey_Runtime --project ~/Desktop/FirstGame` segfaulted once** (1 run in 8, 2026-12-03), ~1 s after the first frame, amid `VUID-vkCmdBindSamplerHeapEXT-pBindInfo-11228` / `vkCmdBindResourceHeapEXT-…-11236` reserved-range validation errors (those appear on every run). No core dump kept. Belongs with the descriptor-heap work.
- **Settle `.clang-format`.** `Honey/.clang-format` says `PointerAlignment: Right` (code and CLAUDE.md use Left); both configs re-indent `public:`/`case`, realign comments, add `// namespace` comments and sort includes (moves `hnpch.h` off the top). Pick one config (`SortIncludes: Never`, Left pointers, match the code), then decide whether to format the tree in one commit. Also fixes `editor_layer.cpp` including `hnpch.h` after nine other headers.
- **Content browser: right-clicking an item's name label opens the background menu** (New Folder) instead of the item menu. The label is `TextWrapped` with no ID, so `ImGuiPopupFlags_NoOpenOverItems` only sees the icon button. Harmless.
- **Content browser Delete should use the OS trash** instead of deleting permanently (asset system A1.4 ships permanent delete + confirm). Needs a per-platform helper: freedesktop Trash spec on Linux, `IFileOperation` / `SHFileOperation` with `FOF_ALLOWUNDO` on Windows, `NSFileManager trashItemAtURL` on macOS. Not urgent.
- **Have no-longer-used GPU profiler entries be removed from the editor panel.** When the path-tracer is active, its GPU profiling entries (TLAS build, WF: ..., etc.) populate the performance panel and are not removed when the path-tracer is shut down.
- **Make shader compilation errors not cause a crash** Kinda done? I'd like to extend this to using cached shaders/pipelines when shader compilation fails on startup
- **Update components to follow new pattern established by SkyboxComponent** No more plain structs with fully public data
- **Pipelines cached per render-pass handle, and are never invalidated and deleted** This caused an issue where the number of embedded samplers can exceed the maximum if the cached pipelines have embedded samplers

## High impact, low/medium effort — do these first

- **Dynamic shadow map resolution based on camera position.** Fixes a concrete, currently-visible
  artifact (pixelated far shadows when the camera is close to where the shadow lands), not a
  speculative improvement. Scoped to the shadow module.

## High impact, high effort — big investments, worth scheduling deliberately

- **Robust undo/redo system.** No undo/redo infrastructure exists in the codebase today, so this
  is greenfield: a command-pattern layer needs to cover every editor mutation (entity edits,
  component changes, scene-graph moves, etc.), not just one panel. High payoff for editor
  usability, but touches a lot of surface area — plan it as its own multi-step effort rather than
  a quick add.

## Medium impact, medium effort

- **Pull `gpu_types.h` types out of the Vulkan backend.** This is an architecture-health fix, not
  a user-facing one — it's the same class of violation the `VulkanContext`-must-stay-renderer-agnostic
  invariant in `CLAUDE.md` already flags. Worth doing before it causes a real bug, but it's
  mechanical (touches many call sites) rather than risky.
- **Vendor mimalloc / look into arena allocators.** Real perf upside if allocation-heavy paths
  (scene load, ECS churn) are actually a bottleneck — but that hasn't been measured yet. Profile
  first so the effort is spent where it matters.

## Low impact, or high effort relative to payoff — reconsider before picking these up

- **Use `TiledLighting` in the Forward renderer.** Deferred is the primary, actively-developed
  path (`CLAUDE.md`); Forward's actual usage in this project should be checked before investing
  here — low priority unless something specifically needs the forward path.
- **2D renderer major refactor.** "It's currently a mess" is real technical debt, but it's a big,
  open-ended effort (`renderer_2d.cpp`) — worth doing only once it's clear the 2D path still
  matters to the project's direction (the engine's active work is overwhelmingly 3D/Vulkan).
- **C++20 coroutines as an enkiTS supplement.** Exploratory infra change with no concrete pain
  point driving it yet — interesting, but speculative until there's a specific task the current
  task system handles badly.
- **Debug overlays (EditorCamera WP, frame time).** Low effort — `renderer_debug_panel.cpp`
  already exists as a home for this — but also low impact (dev-only tooling, not a blocker on
  anything). Fine as a fill-in task, not worth prioritizing over the items above.

