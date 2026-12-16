# C2: Agent access

Parent: `console_commands.md` → C2. Status: 🔨. Workflow: `todos/WORKFLOW.md`.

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

## Chunks

### C2.1: Socket + `honeyctl` ✅ implemented, hand-tested
Implemented: `RemoteConsole` (`src/remote_console.*`), started at the end of `EditorLayer::on_attach` and stopped in `on_detach`
right after `ConsoleCommands::shutdown()`; `tools/honeyctl` (one command line per argument, `--pid`, `--timeout`; exit codes
0 = ok, 1 = a command failed, 2 = no usable reply).
Deviations: none.
Deferred: Windows (`start()` only logs "not supported"); the macOS path is uncompiled and untested.

### C2.2: Scene and wait commands ⬜
Driver: claude
**Goal:** a script can open a scene, wait until it's fully loaded, switch renderer and close the editor.
**Touches:** `src/editor_commands.*`, `editor_layer.*`, the engine's texture loading (pending counter).
**Shape:** `scene.open <asset path> [--discard]`, `wait.loaded [--timeout s]`, `renderer.set <forward|deferred|pathtracing>`,
`editor.quit [--discard]`.
**Edge cases / open questions:**
- A freshly opened scene must not count as changed (see Found along the way).
- `open_scene(path)` opens a report popup when the scene has issues; a command must return them as text instead.
- `Texture2D::create_async` returns no handle, so `wait.loaded` needs a pending-load counter.
- `renderer.set` changes a per-user setting that is saved on exit. Should a command's change persist?
- `scene.open` during a guarded job (script build) and in play mode.
- Starting an editor from a script: `honeyctl` may need a `--wait` option for the socket to appear.
**Done when:** `tools/honeyctl "scene.open <large scene>" wait.loaded capture` has no missing meshes or textures, and `scene.open`
refuses when there are unsaved changes.

## Found along the way
- Every non-empty scene counts as having unsaved changes as soon as it's opened: `Scene::create_entity()` calls `mark_dirty()` and
  `EditorLayer::open_scene()` never calls `clear_dirty()`. Existing bug; closing an untouched scene already asks to discard.
  → C2.2 must fix it, or `scene.open` and `editor.quit` would always refuse. Check `clear_dirty()` against
  `m_transform_order_version` (`scene.cpp`), which uses the same counter: resetting it to 0 could make a stale order look current.
