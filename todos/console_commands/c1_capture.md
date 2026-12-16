# C1: Capture from the UI and console

Parent: `console_commands.md` → C1. Status: ✅ (2026-12-15). Workflow: `todos/WORKFLOW.md`.

## Inherited invariants (do not violate)
- UI, console and (later) remote input all go through `ConsoleCommands`.
- Commands run on the main thread, in `ConsoleCommands::pump()`, and always end with success or an error.
- Commands never open a modal or a file dialog.
- The engine owns the mechanism; editor commands live in `src/`.
- No readback state on `VulkanContext`; no new descriptor code.
- Everything works with no project open.

## Decisions
See the parent plan. Added here:
- 2026-12-15: `execute()` is now `submit()`, because a command is queued and doesn't run inside the call.
- 2026-12-15: The "> command" echo moved from the console panel into `submit()`, so commands from any source show up.
- 2026-12-15: PNGs are encoded with `TaskSystem::run_async`, not `run_background`, which runs one job at a time and would leave
  a capture waiting behind a script build.

## Chunks

### C1.1: Command registry ✅ implemented, hand-tested (engine commit 706c256)
Implemented: `ConsoleCommands` registry, queue and `pump()` (`console_commands.*`), `help`, `wait.frames`, `StringUtils::parse_int`;
the console panel submits to it and `EditorLayer` pumps it first thing in `on_update`.
Deviations: none.
Deferred: none.

### C1.2: Framebuffer readback + PNG ✅ implemented, hand-tested (engine commit ac89039)
Implemented: `capture [path] [--clean]` (`src/editor_commands.*`), `Framebuffer::read_color_rgba8()` sharing `copy_color_region()`
with `read_pixel()`, `ImageWriter::write_png()`, `TimeUtils::format_local()`. Relative paths go in `EditorLayer::captures_dir()`;
default names never overwrite, explicit ones do.
Deviations: the PNG is encoded with `run_async` (see Decisions).
Deferred: command errors show a `log_result(...)` prefix in the console when "Func" is on (cosmetic).

### C1.3: UI ✅ implemented, hand-tested (engine commit a268db6)
Implemented: View > Capture Viewport, Ctrl+P and View > Open Captures Folder; `EditorLayer::capture_viewport()` submits `capture` and
shows the result as a toast; `Platform::open_folder()`.
Deviations: none.
Deferred: `Platform::open_folder()` is uncompiled and untested on Windows and macOS.

## Found along the way
- With no meshes in the scene the path tracer skips rendering, so the viewport (and a capture) keeps the last image from the
  previous renderer → `short_todos.md`.
- `EditorLayer::open_scene()` doesn't restore the saved camera position, and the orbit distance isn't saved → worked around by
  `camera.set` (C3.1); the real fix belongs in `short_todos.md`.
