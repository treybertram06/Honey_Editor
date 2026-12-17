# C3: Repeatable A/B

Parent: `console_commands.md` → C3. Status: 🔨. Workflow: `todos/WORKFLOW.md`.

## Inherited invariants (do not violate)
- UI, console and remote input all go through `ConsoleCommands`.
- Commands run on the main thread, never open a modal or a file dialog, and always end with success or an error.
- The engine owns the mechanism; editor commands live in `src/`.
- Everything works with no project open.

## Decisions
See the parent plan. Added here:
- 2026-12-16: `camera.set` takes the camera's position instead of focal point + distance. Position and angles define the image; the
  orbit distance only affects how the mouse controls feel afterwards, so it's optional.
- 2026-12-16: Yaw, pitch and fov are in degrees. `camera.get` prints a complete `camera.set` line that can be pasted back.
- 2026-12-16: The fixed viewport size lasts until `viewport.size auto` or the editor closes. It's never saved.
- 2026-12-16: Opening a scene also restores the saved camera position (user's choice). The orbit distance still isn't saved.

## Chunks

### C3.1: Camera and size ✅ implemented, hand-tested
Implemented: `camera.get`, `camera.set` and `viewport.size` in `src/editor_commands.*`; `EditorCamera::set_view()`;
`EditorLayer::apply_viewport_size()` and the fixed-size functions next to it; the viewport panel centres a fixed-size image. Sizes go
from 16 to 4096 per side. Opening a scene restores the saved camera position. Two runs with different window sizes gave identical
or nearly identical images (at most 0.15% RMS, deferred and path traced).
Deviations: none.
Deferred: the orbit distance isn't saved in scenes → `short_todos.md`.

### C3.2: Agent instructions ⬜
Driver: claude
**Goal:** a fresh Claude session can take and compare an A/B pair without help.
**Touches:** `CLAUDE.md`.
**Shape:** a short section: start or find the editor, the standard script (`scene.open`, `viewport.size`, `camera.set`, `wait.loaded`,
`wait.frames` for path tracing, `capture --clean`), how to compare, and putting settings back (`renderer.set`, `viewport.size auto`).
**Done when:** a fresh Claude session completes an A/B pair from those instructions alone.

## Found along the way
- `EditorCamera` only picked up a new aspect ratio while the viewport had focus → fixed in C3.1.
- The path tracer didn't restart when the fov or the image size changed → fixed in C3.1. Geometry and material changes are still open
  (`short_todos.md`).
