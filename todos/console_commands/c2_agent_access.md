# C2: Agent access

Parent: `console_commands.md` → C2. Status: ✅. Workflow: `todos/WORKFLOW.md`.

## Inherited invariants (do not violate)
- Remote input goes through `ConsoleCommands`, like the UI and the console. No command logic in the socket code.
- Commands run on the main thread. The socket thread only passes text.
- Commands never open a modal or a file dialog. If unsaved work would be lost, they fail unless `--discard` is given.
- Every command ends with success or an error (timeout, not a hang).
- Remote access is editor-only: `Honey_Runtime` never opens a socket. The socket code lives in `src/`.
- Everything works with no project open.

## Decisions
See the parent plan. Added here:
- 2026-12-15: One thread handles every connection with `poll()`. Results come back through a mutex-protected list plus a wake-up
  pipe, so the main thread never touches a client's socket and a slow client can't stall a frame.
- 2026-12-15: With no `XDG_RUNTIME_DIR` (macOS) the socket goes in `/tmp/honey-editor-<uid>/`, which must be a private folder of
  that user. `honeyctl` looks in both places.
- 2026-12-15: The socket opens at the end of `EditorLayer::on_attach`, so its existence means the editor is ready.
- 2026-12-15: `wait.loaded` asks whether `TaskSystem` and the Vulkan upload thread are idle for 10 frames in a row, instead of
  counting texture loads. Every async load goes through those two, so new loaders are covered without extra code.
- 2026-12-15: `wait.loaded` restarts path-tracing accumulation when it finishes; otherwise the image stays blended with the frames
  from before the scene was complete. Follow it with `wait.frames` when path tracing.
- 2026-12-15: `renderer.set` behaves like the Renderer panel, so the choice is saved on exit. It prints the previous renderer, so
  a script can put it back.
- 2026-12-15: `scene.open` takes asset-relative paths only, and returns load issues as text.
- 2026-12-15: `honeyctl --wait <seconds>` waits for an editor that is still starting.

## Chunks

### C2.1: Socket + `honeyctl` ✅ implemented, hand-tested
Implemented: `RemoteConsole` (`src/remote_console.*`), started at the end of `EditorLayer::on_attach` and stopped in `on_detach`
right after `ConsoleCommands::shutdown()`; `tools/honeyctl` (one command line per argument, `--pid`, `--timeout`; exit codes
0 = ok, 1 = a command failed, 2 = no usable reply).
Deviations: none.
Deferred: Windows (`start()` only logs "not supported"); the macOS path is uncompiled and untested.

### C2.2: Scene and wait commands ✅ implemented, hand-tested
Implemented: `scene.open <path> [--discard]`, `wait.loaded [--timeout <seconds>]`, `renderer.set <type>` and
`editor.quit [--discard]` in `src/editor_commands.*`; `honeyctl --wait`. `EditorLayer::load_scene()` is `open_scene()` without
toasts and popups. `Scene::is_dirty()` compares against the version it was saved at. `wait.loaded` uses `TaskSystem::is_idle()` and
`VulkanBackend::has_pending_uploads()`.
Deviations: no pending-load counter in the texture path (see Decisions). Unsaved-change tracking had to be fixed first: opened
scenes always counted as changed, while Script edits and interrupted gizmo drags didn't.
Deferred: `renderer.set` asserts on OpenGL for anything but `lite`, like the Renderer panel. `wait.loaded` is untested on Bistro.

## Found along the way
- Every non-empty scene counted as having unsaved changes as soon as it was opened → fixed in C2.2.
- Script component edits never marked the scene as changed, which the bug above was hiding → fixed in C2.2.
- A gizmo drag only marked the scene as changed on release, so hiding the gizmo mid-drag (Q) lost the mark → fixed in C2.2.
- Ctrl+O, File > Open and dropping a scene into the viewport discard unsaved changes without asking → `short_todos.md`.
- Loading `bistro_both.hns` crashes the editor (known before this work; not being chased now). It happened in all 4 of my runs
  that loaded it long enough, debug and release, also with nothing else loading. The backtraces look like memory corruption: one in
  the validation layer's sync checks, one in `VulkanDescriptorHeap::allocate_persistent_block` on the upload thread →
  `short_todos.md`. So `wait.loaded` is checked on Sponza, not on Bistro.
- The path tracer restarts accumulation when the camera or a light changes, but not when geometry or materials do, so meshes that
  appear (or objects that move) blend with the old image → `short_todos.md`.
- A glTF dropped into the viewport that is still loading when another scene is opened gets spawned into the new scene
  (`m_pending_gltf_loads` is only cleared on project switches) → `short_todos.md`.
