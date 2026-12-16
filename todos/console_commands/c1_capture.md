# C1: Capture from the UI and console

Parent: `console_commands.md` → C1. Status: 🔨 (started 2026-12-15). Workflow: `todos/WORKFLOW.md`.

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

## Chunks

### C1.1: Command registry ✅ implemented, hand-tested (engine commit 706c256)
Implemented: `ConsoleCommands` registry, queue and `pump()` (`console_commands.*`), `help`, `wait.frames`, `StringUtils::parse_int`;
the console panel submits to it and `EditorLayer` pumps it first thing in `on_update`.
Deviations: none.
Deferred: none.

### C1.2: Framebuffer readback + PNG ⬜
Driver: claude. Brief in the parent plan; refined when the chunk starts.

### C1.3: UI ⬜
Driver: claude. Brief in the parent plan; refined when the chunk starts.

## Found along the way
- `EditorLayer::open_scene()` doesn't restore the saved camera position, and the orbit distance isn't saved → worked around by
  `camera.set` (C3.1); the real fix belongs in `short_todos.md`.
