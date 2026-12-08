# A1 — Asset identity

Parent: `asset_system.md` → A1. Status: 🔨 (chunks below). Workflow: `todos/WORKFLOW.md`.

Goal: every asset in a project's `Assets/` has a stable `AssetHandle` stored in a `.meta` beside it, an
`AssetRegistry` maps handle ↔ path for the open project, and file operations in the editor keep the
`.meta` paired with its file. Nothing *consumes* handles yet (that's A5+); this milestone only makes
identity exist and survive renames.

## Inherited invariants (do not violate)
- **Engine never references a project; the editor starts with no project open.** The registry is empty
  with no project, is rebuilt on project open, and is cleared on project close. No registry access may
  assume a project is open.
- **Projects are portable.** `.meta` files contain nothing absolute and nothing machine-specific (no
  absolute paths, no timestamps that matter for identity). The registry stores paths in memory as
  absolute (as `AssetPaths` does), but nothing derived from them is written to disk.
- **Two locations, one role each (sidecar layout).** The registry scans `Assets/` only, where sources and
  engine-native files live side by side. `Cache/` is never registered and never shown.
- **`.meta` is shared with later milestones.** A1 writes identity only (`Guid, Type, FormatVersion`), but A5/A6
  add an `Importer:` block to the same file. Any code that rewrites a `.meta` must preserve keys it doesn't know.
- **Registry threading.** Reads are safe from any thread (shared lock); mutations happen on the main thread.
- **Identity is the handle, not the path.** Every file operation the editor performs on `Assets/` goes
  through `AssetRegistry`, so the `.meta` moves with the file. A rename must not change a handle.
- **Engine/editor split.** `AssetRegistry` lives in the engine (`Honey/engine/src/Honey/asset/`) because the
  runtime needs it; content-browser UI stays in `src/panels/`. `core/` must not depend on `asset/`
  (`AssetPaths` doesn't call the registry; the layers that open/close projects do).
- CLAUDE.md idioms: `HN_CORE_*` in the engine, `HN_*` in the editor, `hnpch.h` first, snake_case,
  lowercase `enum class` values, `HN_PROFILE_FUNCTION()` on the scan.

## Facts from the code (2026-12-02) that the parent plan didn't state
- `UUID` (`core/uuid.h`) is a **64-bit** random value (`mt19937_64`), not a 128-bit GUID.
- The content browser (`src/panels/content_browser_panel.cpp`, 287 lines) has **no** rename, move,
  delete or new-folder operations. Its only actions are Open (directories) and drag-out, whose payload
  `CONTENT_BROWSER_ITEM` is an asset-relative path consumed in ~10 places in
  `scene_hierarchy_panel.cpp`. So "route file ops through the registry" means *building* those ops.
- The browser already hides dot-files unless `m_show_hidden` is set (`content_browser_panel.cpp:177`);
  `.meta` files aren't dot-files, so they'd show up as soon as the registry writes them.
- Project open/close lives in `EditorLayer::enter_project` / `close_project` (`src/editor_layer.cpp:117`,
  `:153`). `load_project` can fail and **restore the previous project without calling `enter_project`**
  (`:97–110`, `load_project` at `:89`), so registry rebuild must be idempotent and keyed to `enter_project`.
- Runtime: `AssetPaths` is initialised before `create_application` (`src/runtime/honey_runtime_app.cpp`);
  `RuntimeLayer::on_attach` / `on_detach` are the natural init/clear points.
- `Honey/engine/CMakeLists.txt` lists sources explicitly (no glob): new files must be added there.
- Sandbox `Assets/` has ~1530 files including glTF `.bin` buffers, `.md`, `LICENSE`, `.sh`, `.dds`,
  `.ktx2`. Sandbox is **unversioned**: back it up before the first scan
  (`tar czf ~/sandbox_pre_meta.tgz -C ~/Desktop Sandbox --exclude='*/Cache'`). FirstGame is a git repo,
  so its metas are reviewable with `git status`.

## Decisions
- 2026-12-02: Plan reviewed; sidecar layout replaces `Source/` (see parent plan, Decisions). A1.6's `Source/`
  folder is dropped, and its close-out moves into A1.5.
- 2026-12-02: Handles stay 64-bit, wrapped in a distinct `AssetHandle` type.
- 2026-12-02: `.meta` only for addressable types (`.hns`, `.hnp`, `.gltf`/`.glb`, images incl. `.dds`/`.ktx2`,
  `.hdr`, audio, fonts). `.bin`, `.md`, `LICENSE`, `.sh` etc. get none. Folders get none.
- 2026-12-02: Corrupt `.meta` → warn, don't overwrite, asset unregistered until fixed. Orphan `.meta` → warn only.
- 2026-12-02: Duplicate handle → the copy is the one with the newer `.meta` mtime, tie → later sorted path; warning names both.
- 2026-12-02: Delete is permanent with a confirm popup that warns references may dangle (no reference index
  until A3). OS trash is a todo in `short_todos.md`.
- 2026-12-02: Registry uses a shared lock from the start (reads from any thread, mutations main-thread only).
- 2026-12-02: Testing method is a separate discussion; A1 code stays testable (no editor deps in `asset/`).
- 2026-12-02: A1.1 driver is `claude` (first trial of the workflow with Claude writing).
- 2026-12-02: `settings.cpp`'s enum-name table + YAML converter and its read/atomic-write helpers move into
  `Honey/utils/` utility namespaces (`StringUtils`, `EnumUtils`, `Yaml`; `Yaml::read_float` moves there from
  `yaml_glm.h`) so `.meta` I/O reuses them. No free-floating helpers: asset functions are members
  (`AssetMeta::read/write/path_for`) or in `AssetTypeUtils`. Namespaces are PascalCase. Rule added to CLAUDE.md.
  Committed separately, before A1.1.
- 2026-12-02: `.meta` YAML uses the plan's spelling: `Guid` as 16 hex digits, lowercase `Type` names.
- 2026-12-03: A1.2 driver is `claude`.
- 2026-12-03: `AssetRegistry` is a static class (matches `AssetPaths`). Lookups return **copies** taken under the
  shared lock (a `const path&` would dangle across a rebuild). Path keys are `lexically_normal().generic_string()`.
  `rebuild` scans into local maps without the lock and swaps them in under the exclusive lock, so readers never
  wait on disk I/O.
- 2026-12-03: The runtime scans **read-only** (`ScanMode::read_only`): a missing meta is a warning and the asset is
  unregistered. Only the editor authors project data, and a shipped game folder may be read-only.
- 2026-12-03: Until A1.3, a duplicate handle → first in sorted path order wins, warn naming both, the second stays
  unregistered. ~~A1.3 replaces this with the mtime rule.~~ Superseded by A1.3 (mtime rule, both modes).
- 2026-12-03: `load_project`'s failed-restore branch calls `EditorLayer::close_project()` instead of closing
  `AssetPaths`/`GameManifest` by hand, so every "no project" state goes through one path (and clears the registry).
- 2026-12-03: The scan skips dot-files and dot-folders (matches the browser's hidden rule; keeps `.git` etc. out).
- 2026-12-03: A1.3 splits `rebuild` into two passes (read every meta into candidates without writing anything, then
  resolve + write). A one-pass scan can't apply the mtime rule: the copy may come first in sorted order and already be
  registered, and new handles can't be checked against files not yet scanned. Missing-meta handles are also generated
  in pass 2, unique against every handle in the project.
- 2026-12-03: `read_only` uses the same keeper rule (one function, so editor and runtime agree); the loser is warned
  about and left unregistered (still a problem).
- 2026-12-03: New `ScanResult::handles_reassigned`, shown in the summary line. A reassigned duplicate isn't a problem.
- 2026-12-03: A1.3 driver is `you`.
- 2026-12-05: A1.4 driver is `claude`, including F2 (rename) / Delete (confirm popup) shortcuts while the browser is focused.
- 2026-12-05: Renaming the open scene (or a folder above it) updates `EditorLayer::m_scene_filepath`. Deleting the open
  scene, or a folder that contains it, is disabled with a tooltip.
- 2026-12-05: Rename/Delete are edit-mode only (disabled during play/simulate: running scripts load by path).
- 2026-12-05: `AssetRegistry::rename` refuses a new name whose extension changes the `AssetType`. Non-addressable files
  rename freely; renaming one *into* an addressable type registers it (meta created).
- 2026-12-05 (hand test): the rename field works like Dolphin's: a word-wrapped multiline box as wide as the label that
  grows downwards to show the whole name, with the name up to the extension pre-selected (folders: all). The extension
  stays in the box and editable; a type-changing edit is refused by `AssetRegistry::rename` with a toast. Enter commits,
  newlines/tabs are filtered out. (Replaces a single-line stem-only field that clipped long names.)
- 2026-12-05: Workflow order changed to implement → hand test → review. The review guide is given only once the test
  passes (`WORKFLOW.md`, `feature-workflow` skill).
- 2026-12-05: File-op signature follows `ProjectTemplate::create`: `bool op(..., std::string& error)`. `remove` can't be
  rolled back, so on a partial failure it returns false but the registry still matches the disk.
- 2026-12-05: New names are checked for portability (no separators, `<>:"|?*`, leading dot, trailing dot/space, `.meta`).
- 2026-12-05: "Equal to or inside a folder" is needed by the registry, the browser and `EditorLayer`, so it goes in a new
  `Honey/utils/path_utils.h` (`PathUtils::is_within`, `PathUtils::rebase`).
- 2026-12-07: A1.5 split into three chunks: drag-and-drop move + New Folder (A1.5), navigate while dragging (A1.6,
  required, its own commit), macOS Force Click navigation (A1.7, optional, spike first).
- 2026-12-07: While a browser item is held, right-click on a folder/breadcrumb navigates into it; hover-to-open
  (0.7 s) is the backup. Navigation targets are the drop targets.
- 2026-12-07: New Folder creates "New Folder" (then "New Folder 2", …) immediately and opens the existing inline rename
  box on it (reuses the portable-name check; Escape keeps the default name). A1.5 and A1.6 driver is `claude`.
- 2026-12-07: Empty space in the results area is a drop target for the folder on screen, like every file manager
  (user, during A1.6). Folder icons and breadcrumbs still win where they overlap it (ImGui gives the drop to the
  smallest target under the cursor), and so does a drop on a file icon.
- 2026-12-07: A1.7's haptic is the trackpad's strong click (actuation 6) through the private MultitouchSupport
  framework (`MTActuatorCreateFromDeviceID`/`Open`/`Actuate`, found via `dlopen`, device from IOKit's
  `AppleMultitouchDevice` "Multitouch ID"). All public patterns (Generic, LevelChange) felt too weak, and the system
  deep click can't be played on demand. Private API accepted as fragile (user: not make-or-break). Any failure falls
  back to `NSHapticFeedbackPatternLevelChange`. The engine now links IOKit on macOS.
- 2026-12-07: A1.7 detects a *rise* in pressure (Δp above the recent minimum within T ms, re-armed once pressure drops),
  not AppKit's stage 2 (user: an absolute threshold is hard to hold while dragging; a push is easy). Pressure mode is
  switched to `PrimaryGeneric` only for content-browser drags via `-[NSPressureConfiguration set]` (reset by AppKit on
  mouse up), so other drags are unaffected. The engine reports raw pressure samples; detection lives in the editor.
  Δp/T and the API shape came from a logging spike (A1.7).

## Chunks

### A1.1 — Identity types and `.meta` I/O ✅ implemented, hand-tested (Honey 1a18031 utils + 7d11e3e asset)
Implemented: `asset/asset_handle.h` (`AssetHandle`: 64-bit, null = 0, 16-hex-digit strings, `std::hash`), `asset/asset_type.{h,cpp}` (`AssetType` + `EnumNames` table, `AssetTypeUtils::from_extension`), `asset/asset_meta.{h,cpp}` (`AssetMeta::path_for/read/write`, `MetaReadResult` ok / missing / unreadable, unknown keys preserved, atomic write). Prerequisite commit moved `settings.cpp`'s helpers into `utils/` (`StringUtils`, `EnumUtils`, `Yaml`, incl. `Yaml::read_float`).
Deviations: the utils refactor wasn't in the original brief (decided mid-chunk, see Decisions); `uuid.h` needs `<functional>` included before it.
Deferred: nothing calls the new code until A1.2. Other duplicated helpers and atomic scene/prefab saves went to `short_todos.md` (see Found along the way). The round-trip test stayed in the scratchpad, pending the testing-method discussion.

### A1.2 — Registry scan and project lifecycle ✅ implemented, hand-tested (Honey 8ada046, outer e78e10d)
Implemented: `asset/asset_registry.{h,cpp}`: a static `AssetRegistry` with `rebuild(root, ScanMode)`, `clear`, `get_path/get_handle/get_type/contains/count`. It scans into local maps and swaps them in under a `shared_mutex`, lookups return copies, and it logs a single summary line. `AssetMeta::is_meta_path` was added. `EditorLayer::enter_project` rebuilds (`create_missing`) before scripts load, and `close_project` clears. `RuntimeLayer` rebuilds (`read_only`) on attach and clears on detach. The content browser hides `.meta` everywhere, including the folder-search match.
Deviations: a `ScanMode` (the runtime never writes metas); dot-files and dot-folders are skipped; stray metas (beside a non-addressable file) get their own warning; `load_project`'s failed-restore branch now goes through `close_project()`. All of these are listed in Decisions.
Deferred: duplicate handles use a first-in-sorted-order stopgap (`TODO(A1.3)` in `rebuild`) → A1.3. Case-sensitive path keys → A5/A7. Changes made outside the editor need a reopen → A8.

### A1.3 — Duplicate-handle repair ✅ implemented, hand-tested (Honey 0f47b88, outer 8197fc3)
Implemented: `AssetRegistry::rebuild` (`asset_registry.cpp`) now runs in two passes. Pass 1 reads every meta into a `ScanCandidate` list without writing anything. Pass 2 groups the candidates by handle, keeps the oldest `.meta` mtime (tie: earlier path), gives each copy a handle that isn't in use (`create_missing`) or leaves it unregistered (`read_only`), then writes each changed meta once and fills the maps. New `ScanResult::handles_reassigned` in the summary line. Handles for missing metas are also unique project-wide now. Hand-tested on FirstGame: a single copy, mtime beating path order, three copies, runtime read-only (no meta touched), and the created/repaired counters.
Deviations: `ScanCandidate` also carries `is_new` / `type_fixed` / `skip` so the final loop counts created vs repaired correctly. Every log prefix in the file changed from `AssetRegistry:` to `[AssetRegistry]`. The file was not clang-formatted (see Found along the way).
Deferred: nothing from the brief. The known git-mtime limitation stays until A3's reference index exists.

### A1.4 — Registry file operations + Rename / Delete in the content browser ✅ implemented, hand-tested (Honey 1926a82, outer 0f9993c)
Implemented: `AssetRegistry::rename/move/remove/register_file/is_in_assets` (`asset_registry.{h,cpp}`) on files and folders. They validate first, move the `.meta` with the file (rolled back if it can't follow), re-key every registered path under a folder, delete the file before its meta, and report failures through `std::string& error`. The registry now stores its `root`. New `utils/path_utils.h` (`PathUtils::normalized/is_within/rebase/is_portable_name`). Content browser: one shared context menu with Rename (F2) and Delete (Del); a Dolphin-style word-wrapped rename box with the name up to the extension pre-selected; a delete confirmation modal; ops disabled outside edit mode; the open scene can't be deleted. `EditorLayer::on_asset_relocated` keeps `m_scene_filepath` following a rename. Save As (inside `Assets/`) and Create Prefab call `register_file`. Editor Delete (delete entity) is skipped while the browser has focus.
Deviations: `PathUtils` (the helper was needed in three places); `is_in_assets` (so Save As outside `Assets/` stays silent); portable-name checks; renaming a plain file into an addressable type registers it; the Delete-key focus guard (or Delete in the browser would also delete the selected entity); the context-menu dedupe ("Open" now disabled for files). The rename field went through two hand-test rounds (see Decisions). About 600 lines, above the chunk guideline, because the registry ops have no caller without the UI.
Deferred: drag-and-drop move and New Folder → A1.5 (`move` exists; brief updated). Dangling-reference warning on rename → A3. Manifest scene paths not following a rename, and `save_scene_as` not updating `m_scene_filepath` → Found along the way.

### A1.5 — Move by drag and drop, New Folder ✅ implemented, hand-tested (commit b765c67)
Implemented: `src/panels/content_browser_panel.{h,cpp}`. Every folder item and every breadcrumb segment (including "Assets", which is how an item goes up) accepts `CONTENT_BROWSER_ITEM` through `move_drop_target`. The drop is only recorded (`m_move_from`/`m_move_to_dir`), and `commit_move` applies it after the directory loop: same folder → no-op; then `is_in_assets`, then `why_cant_modify` (checked again at drop time), then `AssetRegistry::move` (errors → toast), then `on_asset_relocated`, and the selection follows `PathUtils::rebase`. Right-clicking empty space opens a menu with New Folder (`draw_background_context_menu`, edit mode only). `create_folder` makes a unique "New Folder"/"New Folder N", clears the search box and opens the inline rename on it. Dropping onto the dragged item itself needs no code: vendored ImGui's `BeginDragDropTarget` refuses source == target.
Deviations: the helper is `move_drop_target` (the brief said `accept_move_drop`), and the pending move is two members instead of a struct. A pre-existing bug was fixed: breadcrumb segments with the same name (`Assets/a/b/a`) shared an ImGui ID. They're now `PushID(index)`'d, because they became drop targets in this chunk.
Deferred: navigating while dragging → A1.6. Right-clicking an item's name opens the background menu → Found along the way.

### A1.6 — Navigate while dragging ✅ implemented, hand-tested (commit 2d4c32d)
Implemented: `src/panels/content_browser_panel.{h,cpp}`. While a `CONTENT_BROWSER_ITEM` is held over a folder item or breadcrumb, `move_drop_target` opens it on a right-click or after holding still for `k_drag_hold_to_open` (0.7 s, ImGui's value). The timer is per target path and resets on every navigation. It never opens the held item or anything inside it, never opens the folder already on screen, and never fires on release. The folder change (`m_pending_navigation`) is applied after the loop and clears the search box. Item and background context menus are skipped while an item is held, so the right-click opens no menu. The source sets `SourceNoPreviewTooltip` and the panel draws the drag tooltip from the payload (`draw_drag_tooltip`), so it survives leaving the source folder; without that, ImGui's EndFrame fallback draws `...` over any tooltip of our own. Empty space in the results area (the child window, as the last item after `EndChild`) is a drop target for the folder on screen. It is `navigable = false`: it lies under every item and would otherwise reset their hold timer each frame.
Deviations: empty-space drop added at the user's request; the brief said release over empty space = no move (Decisions, 2026-12-07). Items now `PushID` by asset-relative path. Before, a same-named folder reached by navigating shared the dragged item's ID, and ImGui refused it as a target. `commit_move` moved from inside the results child to after it, so a drop on empty space is applied the same frame.
Deferred: macOS Force Click as the navigate press → A1.7. Right-clicking an item's name label still opens the background menu → `short_todos.md` (Found along the way).

### A1.7 — Pressure push navigates while dragging (macOS trackpad) ✅ (optional; hand-tested, engine commit 4101852)
Driver: claude
**Goal:** on a Force Touch trackpad, a quick push while holding a browser item over a folder/breadcrumb acts like A1.6's
right-click. Detected from a *rise* in pressure, not an absolute threshold (Decisions, 2026-12-07).
**Spike findings (2026-12-07, two logging runs, `macos_pressure_spike.mm`):**
- `-[NSPressureConfiguration set]` called on the first frame of the ImGui drag takes effect (`pressureBehavior` on the
  following `NSEventTypePressure` events changes from 5 to the requested mode, ~1 frame later). AppKit resets it on mouse up.
- `NSEventTypePressure` events arrive at ~125 Hz the whole time the finger is down, cursor still or moving. Drag events'
  `pressure` is always 1.0: only pressure events are useful.
- `PrimaryGeneric`: crisp signal. Natural resting pressure while dragging ~0.03–0.15; a natural push rises to 0.7–1.0 in
  0.2–0.3 s. Clipped at 1.0 (scale ceiling, not the sensor's: stage 2 shows more force exists). A deliberately heavy hold
  (~0.7) leaves only ~0.3 headroom.
- Default (`PrimaryDeepClick`, stage 2 disabled in drags): heavily smoothed, pushes blur. `PrimaryDeepDrag`: every natural
  push crosses into stage 2 with the system haptic (user felt it); that's an absolute threshold and its tick wouldn't
  line up with our detector, so not used. `PrimaryAccelerator`: same as Generic, no advantage.
- Picking the item up has its own spike (the click, 0.5–0.9 in the first ~0.4 s), and switching mode makes the value jump.
**Detector (simulated on the logs: exactly one fire per push, 60–80 ms after it starts, no false fires; 0.2/100 ms,
0.25/150 ms and 0.3/200 ms all work):** ignore samples until the event reports Generic (reset on any other behaviour).
Start **disarmed**; arm once pressure falls ≥ 0.1 below its peak so far (this skips the pick-up spike and the mode-switch
jump). Armed: fire when `p − min(p over the last 150 ms) ≥ 0.25`, then disarm with peak = p (re-arms after a 0.1 drop).
**Touches:** new `Honey/engine/src/platform/macos/macos_trackpad.mm` (replaces the spike; `SKIP_PRECOMPILE_HEADERS`, manual
retain/release like `macos_file_dialog_bridge.mm`), `macos_window.{h,cpp}`, `events/mouse_event.h` + `events/event.h`
(new `EventType`), `window.h` (virtuals, no-op default), engine `CMakeLists.txt`, `editor_layer.cpp` (forward to the panel),
`content_browser_panel.{h,cpp}`.
**Shape:**
- Engine: `MousePressureEvent(float pressure, bool tracking)` (`tracking` = the event's behaviour is the requested one).
  Category `event_category_input` only, **not** mouse: `ImGuiLayer::on_event` marks mouse events handled while
  `WantCaptureMouse`, which is always true during a browser drag. Emitted from a local `NSEventMaskPressure` monitor
  installed in `MacOSWindow::init` (removed in `shutdown`) through the window's event callback; it covers ImGui's
  extra viewport windows too, since the monitor is app-wide. `Window::begin_pressure_tracking()` (the `set`) and
  `Window::haptic_tick()` (`NSHapticFeedbackManager defaultPerformer`, plays the trackpad's strong click through private MultitouchSupport, falling back to `NSHapticFeedbackPatternLevelChange`; see Decisions 2026-12-07), no-op
  elsewhere. Linux/Windows never emit the event.
- Editor: `EditorLayer::on_event` dispatches `MousePressureEvent` to `ContentBrowserPanel::on_pressure(...)`. The
  panel calls `begin_pressure_tracking()` on the rising edge of `is_dragging_item()`, runs the detector on samples
  (reset when no item is held), and a fire sets a flag that `move_drop_target` treats like the right-click (same
  `can_open` rules), then plays `haptic_tick()`. The flag is cleared at the end of every `on_imgui_render` so a stale
  push never fires later. Detector constants as `static constexpr` beside `k_drag_hold_to_open`.
- Cleanup: delete `macos_pressure_spike.mm` and every `A1.7 SPIKE` line (CMake, `macos_window.cpp`,
  `content_browser_panel.cpp`); set `k_drag_hold_to_open` back to 0.70 (user raised it to 99.70 for the spike).
**Open:** none. Our own haptic tick on fire: yes (user, 2026-12-07).
**Implemented, hand-tested:** engine `platform/macos/macos_trackpad.{h,mm}` (`MacOSTrackpad::install/remove/
haptic_tick`; the spike file is deleted). The `.mm` owns everything pressure-related: an app-wide local monitor
(left down / left dragged / pressure) switches each press to `PrimaryGeneric` on its first drag event, feeds Generic
samples (NSEvent timestamps) to `DeepClickDetector`, and calls back on a fire. `MacOSWindow` turns the callback into
`MouseDeepClickEvent` (`EventType::mouse_deep_click`, input category only) and also records it for
`Input::is_mouse_deep_clicked()`, the polling form like `ImGui::IsMouseClicked` (`MacOSTrackpad::new_frame()` clears it
right before `glfwPollEvents`, so it holds for the whole next frame; Linux/Windows return false). `Window::haptic_tick()`
(no-op default) plays the private strong click, or `NSHapticFeedbackPatternLevelChange` if that fails (Decisions,
2026-12-07); the engine links IOKit on macOS. Editor: only `move_drop_target` changed: `Input::is_mouse_deep_clicked()`
sits beside the right-click check (same `can_open` rules), and plays `haptic_tick()` when it opens a folder. No panel
state, and `EditorLayer` doesn't handle the event (nothing listens to it yet).
All `A1.7 SPIKE` lines are removed and `k_drag_hold_to_open` is back to 0.70.
Deviations: the shape above changed after the first hand test (user: no macOS-specific state in the panel). The
detector lives in the platform `.mm`, not the panel; the panel polls `Input::is_mouse_deep_clicked()` (user: keep it
consistent with how the editor reads input) instead of handling raw `MousePressureEvent` samples; `Window::begin_pressure_tracking()` is gone because the platform switches *every* left
drag to Generic (the default behaviour has no deep click once a drag starts, so nothing is lost). So a deep click
event can fire during any left drag; only the content browser listens. The tick plays only when a deep click actually
opens a folder. The haptic is private API rather than `NSHapticFeedbackPatternGeneric` (too weak).
**Done when:** on a MacBook trackpad, drag an item, rest over a folder, push → it opens with a tick, once per push. A
heavy steady hold doesn't open anything. Hold-to-open and right-click still work. Pick-up never fires.

**Milestone close-out (after A1.5–A1.6, A1.7 optional):** the parent plan's A1 done-when holds on Sandbox and
FirstGame; CLAUDE.md mentions `.meta` sidecars in the project layout line.

## Found along the way
- Files added/moved/deleted **outside** the editor while a project is open aren't seen until reopen. → A8
  (source change detection on focus regain) can rescan; until then, reopen the project.
- `core/uuid.h` isn't self-contained (specializes `std::hash` without `<functional>`; only compiles after the PCH).
  → `short_todos.md` if it bites; `asset_handle.h` includes `<functional>` first.
- Duplicated helpers that should move into `Honey/utils/` (own chunk, outside A1): `frame_graph_loader.cpp:12,20`
  (`to_lower_copy`, `iequals` → `StringUtils`); whole-file reads in `shader_cache.cpp:19`, `shader_compiler.h:75`,
  `slug_font.cpp:9`, `opengl_shader.h:44` and the byte atomic write in `vk_pipeline_cache_blob.cpp:131` → a new
  `FileUtils`; `game_manifest.cpp:38` → `Yaml::read_file`.
- **Scene/prefab saves aren't atomic** (`scene_serializer.cpp:506`, `:528` use a plain `ofstream`): a crash
  mid-save can truncate a `.hns`/`.hnp`. → `short_todos.md`; fix with `Yaml::write_file_atomic` (or `FileUtils`).
- `CONTENT_BROWSER_ITEM` payload is a path; switching consumers to handles belongs to A5/A7, not A1.
- `AssetRegistry` path keys are case-sensitive (`generic_string()`). On Windows/macOS `Box.gltf` and `box.gltf` are
  the same file but different keys, so `get_handle` misses on a case-mismatched lookup. → A5/A7, when consumers
  start looking up by path (fold case on case-insensitive platforms or canonicalise through the filesystem).
- `Honey_Runtime --project ~/Desktop/FirstGame` segfaulted once (1 run in 8, 2026-12-03), about 1 s after the first frame,
  amid `VUID-vkCmdBindSamplerHeapEXT-pBindInfo-11228` / `vkCmdBindResourceHeapEXT-…-11236` reserved-range validation
  errors. Not related to A1.3: the scan had already finished, and 3 reruns with the same duplicate didn't crash. No core
  dump was kept. → `short_todos.md` / the descriptor-heap work; the reserved-range overlap errors show up on every run.
- `.clang-format` is inconsistent and the existing code doesn't conform to it: `Honey/.clang-format` says
  `PointerAlignment: Right` (CLAUDE.md and the code use Left), and even the outer config re-indents `public:`/`case`,
  realigns trailing comments, adds `// namespace` comments and **sorts includes** (moving `hnpch.h` off the top, which
  breaks the PCH-first rule; CLAUDE.md says "no include sorting"). Running clang-format on a touched file creates
  diffs on lines the chunk never changed. → own chore: settle one config (`SortIncludes: Never`, Left pointers, match
  the code), then decide whether to format the whole tree in one commit.
- `EditorLayer::save_scene_as` never updates `m_scene_filepath` (only `open_scene` does), so after Save As, Ctrl+S
  writes to the *old* file again. Pre-existing, not caused by A1.4. → `short_todos.md`.
- Renaming/moving a scene listed in the `.honeyproj` (`StartScene`, `Scenes:`) leaves the manifest pointing at the old
  path: the project then can't find its start scene. Same class as every other dangling reference until A3/A5, but the
  manifest is the most painful one. → A3 (reference index), or a small follow-up that rewrites manifest paths in
  `EditorLayer::on_asset_relocated`.
- `has_parent_segment` in `asset_paths.cpp:88` is a file-local path helper that belongs in the new `PathUtils`.
  → the helpers chore above.
- Before A1.4, the global Delete key deleted the selected entity even with the content browser focused; A1.4 adds a
  focus check for the browser only. Other panels with text-free focus still forward Delete. → leave unless it bites.
- Rename gives no "references will break" warning (Delete does). Hand-testing A1.4 confirmed it: renaming
  `Lantern_01_4k.gltf` left `main.hns` with a missing-asset report (the path is kept on the component, so saving
  doesn't lose it). → A3: the reference index should drive a warning for rename/move as well as delete.
- A right-click on an item's name label (`TextWrapped`, no ImGui ID) opens the content browser's background menu
  (New Folder), not the item menu: `ImGuiPopupFlags_NoOpenOverItems` only sees the icon button. Harmless. A1.6 only
  changed right-click during drags, so this stays. → `short_todos.md`.
- `editor_layer.cpp` includes `hnpch.h` after nine other headers (pre-existing; CLAUDE.md says PCH first). → the
  clang-format/includes chore above.
