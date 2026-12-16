# Console commands + viewport capture

Grew out of the "Console interface for automation / agentic interaction" entry in `todos/short_todos.md`.
Viewport capture is the first real command. The menu, the shortcut, the console panel and an agent all run
that same command.

Status: 🔨 C1 done (`c1_capture.md`), C2 in progress (`c2_agent_access.md`). Branch: `console-commands` in both repos.

## Goal
- Save the current viewport frame as a PNG with one key press, menu click or typed command.
- Let an agent drive a running editor: send a command, wait for it to finish, get the result back.
- Make captures repeatable enough for A/B comparison (same scene, camera, size and settings).

## Invariants (hold across every step)
- **One path.** UI, console and remote input all go through `ConsoleCommands`. No capture logic in a menu handler
  or in the socket code.
- **Commands run on the main thread**, at one fixed point in the frame. The socket thread only passes text.
- **Commands never open a modal or a file dialog.** If an action would lose unsaved work, the command fails
  with a message unless `--discard` is given. An agent can't click a popup.
- **Every command ends with success or an error**, including ones that span frames (timeout, not a hang).
- **Remote access is editor-only.** `Honey_Runtime` and exported games never open a socket.
- **The engine owns the mechanism, the editor owns the editor commands.** Engine code never references `EditorLayer`.
- **No readback state on `VulkanContext`.** The copy is a plain transfer; it needs no descriptors.
- Works with no project open (capture falls back to the user data folder).

## What exists today
- `src/panels/console_panel.*`: log view, input line and history. `submit_command()` calls
  `ConsoleCommands::execute()`.
- `Honey/engine/src/Honey/core/console_commands.*`: a placeholder with a single handler that returns `bool`.
  Nothing calls `set_handler()`, so every command is currently "Unknown command".
- `VulkanFramebuffer::read_pixel()` (`vk_framebuffer.cpp:722`): a one-pixel copy with the staging buffer and
  barriers that a full-image copy needs.
- The viewport output (`SceneViewportRenderer::get_output_framebuffer()`, attachment 0) is `R8G8B8A8_UNORM` and
  already has `TRANSFER_SRC` usage. Its bytes can go into a PNG with no tonemap or gamma step.
- `stb_image_write.h` is vendored under `vendor/tinygltf/`, with no implementation compiled in the engine.

## Design

### Command registry (engine)
`ConsoleCommands` becomes a registry: name, one-line help, usage, handler. The handler gets parsed arguments
(quotes supported, `--flag value`) and returns one of:
- **done**: success or error, plus output text;
- **pending**: a poll function called once per frame until it's done or times out.

Commands sit in a queue and run **in order**; the next one waits for a pending one. That makes
`scene.open X`, `wait.loaded`, `capture` a correct script without sleeps. `ConsoleCommands::pump()` runs at the
top of `EditorLayer::on_update`. The result goes to the console log and to whoever sent the command.

### Capture
1. `capture` runs in `pump()` and marks a request. That frame is rendered normally.
2. At the top of the **next** `on_update`, before the deferred action and any viewport resize, the finished frame is
   read back. Both of those can replace the framebuffer or its contents.
3. `device_wait_idle()` first, then copy. The scene may have rendered on a different queue than
   `immediate_submit` uses, so submitting the copy alone doesn't order it after the frame. This costs a
   short hitch per capture, which is fine for a manual or test action.
4. Force alpha to 255, then encode and write the PNG with `TaskSystem::run_async`. The command completes only
   once the file is fully written, so an agent can open it straight away.

The image contains the scene and whatever is drawn into that framebuffer: light/camera icons and collider debug
shapes. It does **not** contain ImGui content (the transform gizmo, script `OnGUI`). `--clean` skips
`on_overlay_render()` for that one frame.

Default location: `<project>/Cache/Captures/<scene>_<date>_<time>.png` (`Cache/` is in the project template's
`.gitignore`), or `AssetPaths::user_data_dir()/captures/` with no project. `capture <path>` overrides it.

### Remote access
A Unix domain socket at `$XDG_RUNTIME_DIR/honey-editor-<pid>.sock`, readable only by the user. One command per line in,
one JSON object per line out: `{"ok": true, "output": "/path/to/file.png"}`. A small Python client,
`tools/honeyctl`, finds the running editor, sends commands and returns a nonzero exit code on failure:

```bash
tools/honeyctl "scene.open scenes/lantern.hns" "wait.loaded" "capture /tmp/a.png --clean"
```

A socket instead of `--exec` startup arguments because it also reaches the editor you already have open.
`--exec` can be added later on top of the same queue.

### Commands for the first version

| Command | Purpose |
|---|---|
| `help [name]` | List commands or show usage |
| `capture [path] [--clean]` | Save the viewport; outputs the path |
| `wait.frames <n>` | Let n frames render |
| `wait.loaded [--timeout s]` | Wait for pending mesh, glTF and texture loads |
| `scene.open <asset path> [--discard]` | Open a scene |
| `camera.get` / `camera.set ...` | Read or set focal point, distance, yaw, pitch, fov |
| `viewport.size <w> <h>` / `viewport.size auto` | Fix the render size regardless of panel size |
| `renderer.set <forward\|deferred\|pathtracing>` | Switch renderer for comparison |
| `editor.quit [--discard]` | Close the editor |

## Milestones and chunks
Each chunk is one commit (engine + outer repo). Details get refined at chunk start.

### C1: Capture from the UI and console ✅ → `c1_capture.md`

**C1.1 Command registry.** Replace the placeholder with the registry, argument parsing, queue, pending results and
`pump()`; add `help` and `wait.frames`.
*Touches:* `console_commands.*`, `console_panel.cpp`, `editor_layer.cpp`.
*Done when:* `help` lists commands, `wait.frames 60` finishes about a second later at 60 fps, and an unknown command
or a bad argument prints a clear error.

**C1.2 Framebuffer readback + PNG.** Add a full-attachment read to `Framebuffer`, sharing the staging/barrier code with
`read_pixel`; OpenGL reports "not supported". Add an `ImageWriter` in `Honey/utils/` and the `capture` command.
*Touches:* `framebuffer.h`, `vk_framebuffer.*`, `opengl_framebuffer.*`, `Honey/utils/`, engine `CMakeLists.txt`,
new `src/editor_commands.*`.
*Done when:* a capture matches the viewport (right way up, same colours) in deferred, forward and path tracing; `--clean`
has no icons; picking still works; a capture during a panel resize is fine; no new validation errors.

**C1.3 UI.** View > Capture Viewport (Ctrl+P), View > Open Captures Folder, and a toast with the file name. The menu
and shortcut call `ConsoleCommands::submit("capture")`.
*Done when:* both work in edit and play mode, and with no project open.

### C2: Agent access 🔨 → `c2_agent_access.md`

**C2.1 Socket + `honeyctl`.** Listener thread that passes lines to the queue and sends results back; stale socket cleanup;
clean shutdown with a client connected. Linux and macOS first; Windows later.
*Done when:* `tools/honeyctl capture` prints the path of a finished PNG from the running editor, a failing command exits
nonzero, and quitting mid-command neither hangs nor crashes.

**C2.2 Scene and wait commands.** `scene.open`, `wait.loaded`, `renderer.set`, `editor.quit`.
*Done when:* the example script above works on a large Sandbox scene with no missing meshes or textures, and
`scene.open` refuses when there are unsaved changes.

### C3: Repeatable A/B ⬜

**C3.1 Camera and size.** `camera.get/set` and `viewport.size`. The panel scales the fixed-size image to fit; picking already
maps through the viewport size.
*Done when:* two fresh editor runs with different window sizes produce same-size images from the same viewpoint.

**C3.2 Agent instructions.** A short CLAUDE.md section: how to find the editor, take an A/B pair, and compare it.
*Done when:* a fresh Claude session completes an A/B pair from those instructions alone.

## Known risks
- **Opening a scene doesn't fully restore the camera.** `open_scene()` restores yaw, pitch, fov and clip planes, but not the
  saved position, and the orbit distance isn't saved. A/B runs must use `camera.set`.
- **`wait.loaded` has no single source of truth.** Mesh and glTF handles have `done` flags, but `Texture2D::create_async` returns
  no handle. C2.2 probably needs a pending-load counter in the texture path.
- **Path tracing is never identical between runs.** It accumulates over frames, so use `wait.frames` first and compare with a
  tolerance. Restarting accumulation on demand may be worth a flag.
- **A minimized editor may not run `on_update`.** The engine pauses on a 0x0 resize, which Windows sends on minimize; on the
  user's Linux desktop (X11) commands kept running (tested 2026-12-15). The client's timeout message mentions it.

## Later, not in this plan
- `--exec` startup scripts; capturing individual render targets (normals, AO, depth); HDR/EXR output.
- Copying the image to the clipboard (GLFW only supports text; needs per-platform code).
- Commands that edit entities, which overlap with undo/redo.

## Decisions
- 2026-12-15: The socket is always on in the editor. It's limited to the user's account and has no shell command.
- 2026-12-15: The shortcut is Ctrl+P ("print"). F12 may clash with Nsight Graphics' capture key.
- 2026-12-15: Plain `capture` includes icons and debug shapes. `--clean` stays: it only skips `on_overlay_render()`.
- 2026-12-15: Claude writes every chunk.
