# TaskSystem task lifetimes (shutdown Vulkan leak)

Status: ⬜ diagnosed, not started. Found 2026-12-10 while fixing the ImGui `RemoveTexture` shutdown segfault.

## Invariants (hold across every step)

- **enkiTS tasks are deleted only after `GetIsComplete()`.** enkiTS still touches a task after `Execute()`/`ExecuteRange()`
  returns (already the rule for `BackgroundTask`, `task_system.h:66-67`). No self-`delete` inside the task body.
- **GPU-owning objects are released before `VulkanBackend::shutdown()`.** Anything a task captured (meshes, textures,
  async handles) must be dropped while the device is alive; after shutdown the destructors early-out and leak.
- **Captured references are released on the main thread**, not on a worker (mesh/texture destructors route through
  backend deferred-destroy; don't add new cross-thread teardown paths).
- **`run_async` is callable from worker threads** (glTF loader, serializer), so whatever owns fire-and-forget tasks is
  mutex-guarded.
- Project-wide invariants in `CLAUDE.md` still apply (heap-only descriptors, `VulkanContext` renderer-agnostic, etc.).

## Symptom

On editor exit with the Sandbox project open, the validation layer reports at `vkDestroyDevice`:

```
vkDestroyDevice(): VkDevice ... has 384 leaked objects that have not been destroyed.
VUID-vkDestroyDevice-device-05137
```

Breakdown (with `VK_LAYER_DUPLICATE_MESSAGE_LIMIT=100000`): 111 VkDeviceMemory, 79 VkImage / VkImageView / VkSampler,
32 VkBuffer, 3 VkShaderModule, 1 VkPipeline. The shader modules and pipeline were not traced yet (see Open questions).

## Diagnosis

Tracked construction/destruction under gdb (script below) and listed what was alive at `vkDestroyDevice`:

- **111 objects alive**, which covers all leaked images/buffers/memory: 79 `VulkanTexture2D` + 32 `VulkanStorageBuffer`.
- **All of them hang off 4 `Mesh` objects** created by `load_gltf_scene_tree_async` → `finalize_pending_scene_tree_payload`:
  glTF material textures (`gltf_loader.cpp:1405`), meshlet storage buffers (`gltf_loader.cpp:1513-1523`), and the per-mesh
  draw-data ring in `Mesh::meshlet_buffers` (`VulkanRendererAPI::update_mesh_draw_data_binding`, `vk_renderer_api.cpp:182`).
- **Every `Scene` was destroyed**, layers are deleted (`LayerStack::clear`), the texture cache is cleared, and
  `SceneSerializer` (holder of `m_gltf_tree_cache`) is only ever a short-lived local. So the scene is not what keeps them.
- Nothing is destroyed *after* `vkDestroyDevice` either: these objects are never destroyed at all.

### Root cause

`TaskSystem::run_async` (`Honey/engine/src/Honey/core/task_system.cpp:76-85`):

```cpp
auto* task = new FunctionTaskSet(std::move(fn));
s_scheduler.AddTaskSetToPipe(task);
return TaskHandle{ task };
```

The only `delete` is in `TaskSystem::wait(handle)`. Any caller that ignores the returned `TaskHandle` leaks the task **and
its `std::function`, including every capture, forever.** `load_gltf_scene_tree_async` (`gltf_loader.cpp:1888`) captures the
`GltfSceneTreeAsyncHandle`, which owns `tree` → meshes → materials/textures/buffers. The scene drops its refs at shutdown,
the leaked closure keeps the last one.

Confidence: high. Every other holder of the handle is accounted for (component of a destroyed scene, local serializer cache,
`EditorLayer::m_pending_gltf_loads` cleared); the last link (task closure → handle) was not watched directly.

### Every fire-and-forget caller (all leak)

| Caller | Leaks |
|---|---|
| `Honey/loaders/gltf_loader.cpp:1888` (`load_gltf_scene_tree_async`) | meshes above (the one seen in Sandbox) |
| `Honey/loaders/gltf_loader.cpp:1857` (`load_gltf_mesh` async) | meshes |
| `Honey/renderer/texture.cpp:186` | async-loaded textures |
| `platform/vulkan/vk_texture.cpp:195` | async-loaded textures |
| `platform/opengl/opengl_texture.cpp:173` | async-loaded textures (GL) |
| `Honey/scene/scene_serializer.cpp:623` | keeps `wait_task` but never waits; leaks too |
| `Honey/core/engine.cpp:37` | test task, harmless but same leak |

Callers that do `wait()` correctly: `gltf_loader.cpp:666`, `gltf_loader.cpp:1624`. `parallel_for` also returns a handle that
must be waited (check its callers).

### Secondary ordering issue

`Application::~Application` (`engine.cpp`) runs `TaskSystem::shutdown()` **after** `m_vulkan_backend->shutdown()`. Even once
tasks are owned, anything still held by a task at that point would be released after the device is gone. A final reap of
completed tasks must happen before `Renderer::shutdown()`.

## Proposed fix (not yet agreed)

1. **Split the API by ownership.**
   - `run_async(fn)` → `void`; `TaskSystem` owns the task.
   - New `[[nodiscard]] submit(fn) -> TaskHandle` for callers that will `wait()` (the two `gltf_loader` waiters).
     `[[nodiscard]]` makes the compiler catch a dropped handle so this can't silently regress.
2. **Reap owned tasks like `run_background` does.** Mutex-guarded `std::vector<Scope<FunctionTaskSet>>`; `pump_main()` deletes
   the ones reporting `GetIsComplete()`. Captures are then released on the main thread.
3. **Reap before backend shutdown** in `~Application` (before `Renderer::shutdown()`), and handle still-running tasks at
   shutdown the way `run_background` does (wait, then drop).

Alternatives considered:
- *Move-only RAII `TaskHandle`* (waits or detaches in its destructor): more general, but changes every call site's semantics.
  Open question for the user.
- *Clear `fn` at the end of `ExecuteRange`*: releases captures but still leaks the task object and destroys meshes on a
  worker thread. Band-aid only.
- *enkiTS completion action (`ICompletable` dependency) that deletes the task*: the library's own self-delete pattern, but
  releases captures on a worker thread; reaping on main fits the existing `run_background` design better.

Related cleanup, separate chunk: the `scene_serializer.cpp:623` task sleep-polls in a loop (1 ms sleeps) until the texture
handle is done, pinning a worker. Under the new API it'd be a plain `run_async`, but the poll itself should become a
completion callback / `enqueue_main` from the texture loader.

## Open questions

1. API shape: `run_async` → `void` + `[[nodiscard]] submit`, or move-only RAII `TaskHandle`?
2. The 3 `VkShaderModule` + 1 `VkPipeline` in the leak report weren't traced. Re-run the leak check after the task fix; if they
   remain, they're a separate leak (likely a one-shot pipeline or a cache never cleared on shutdown).
3. Do any `parallel_for` callers drop their handle?

## Repro / verification tooling

Run from the repo root (so it uses the repo-root `imgui.ini`; copy `cmake-build-debug/imgui.ini` there first or panels
scatter across displays). Quit via gdb instead of closing the window: closing the window opens the "Quit without saving"
dialog because the Sandbox scene reports changes. Clearing `Application::m_running` is exactly what that button does.

**Leak count by type** (no gdb): run with `VK_LAYER_DUPLICATE_MESSAGE_LIMIT=100000`, then

```bash
grep -o "Object Tracking - For VkDevice [0-9a-fx]*, Vk[A-Za-z]* " run.log | awk '{print $NF}' | sort | uniq -c | sort -rn
```

**Lifetime tracker** (`track.py`): records `this` + creation stack on each ctor, removes on dtor, prints survivors grouped
by stack when `vkDestroyDevice` is hit. Change the class list to track other types.

```python
import gdb, collections
live = {}
class Ctor(gdb.Breakpoint):
    def __init__(s, spec, kind): super().__init__(spec, internal=True); s.kind = kind
    def stop(s):
        try: this = int(gdb.parse_and_eval("this"))
        except Exception: return False
        frames = []; f = gdb.newest_frame().older(); n = 0
        while f and n < 14:
            sal = f.find_sal(); nm = f.name() or "?"
            if nm.startswith(("std::", "Honey::CreateRef", "__gnu")):
                f = f.older(); continue
            frames.append(f"{nm} {sal.symtab.filename.split('/')[-1] if sal.symtab else ''}:{sal.line}")
            f = f.older(); n += 1
        live[this] = (s.kind, tuple(frames)); return False
class Dtor(gdb.Breakpoint):
    def stop(s):
        try: live.pop(int(gdb.parse_and_eval("this")), None)
        except Exception: pass
        return False
class Report(gdb.Breakpoint):
    def stop(s):
        print(f"\n=== LIVE AT vkDestroyDevice: {len(live)} ===")
        for (kind, frames), c in collections.Counter(live.values()).most_common():
            print(f"\n--- {c}x {kind}"); [print("   ", x) for x in frames]
        return False
for cls in ["VulkanTexture2D", "VulkanStorageBuffer", "Mesh", "Scene"]:
    Ctor(f"Honey::{cls}::{cls}", cls); Dtor(f"Honey::{cls}::~{cls}")
Report("vk_backend.cpp:254")   # the vkDestroyDevice line in VulkanBackend::shutdown; re-check the line number
```

**gdb command file:**

```
set pagination off
set confirm off
set print thread-events off
set breakpoint pending on
start
source /path/to/track.py
continue
set var Honey::Application::m_running = false
continue
quit
```

**Driver:**

```bash
VK_LAYER_DUPLICATE_MESSAGE_LIMIT=100000 gdb -q -batch -x gdb_cmds ./cmake-build-debug/Honey_Editor > gdb.log 2>&1 &
# wait for "Opened project" in gdb.log plus a few seconds, then interrupt the inferior;
# gdb stops on SIGINT, the script clears m_running, and the app shuts down normally
kill -INT $(pgrep -n -x Honey_Editor)
```

(Don't use `handle SIGUSR1 stop noprint`: in gdb `noprint` implies `nostop`.)

**Done when:** exiting the editor with Sandbox open (scene with glTF models loaded) produces no `VUID-vkDestroyDevice-device-05137`,
and the tracker reports 0 live `Mesh` / `VulkanTexture2D` / `VulkanStorageBuffer` at `vkDestroyDevice`.
