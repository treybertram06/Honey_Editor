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

## Chunks

### A1.1 — Identity types and `.meta` I/O ✅ implemented, hand-tested (Honey 1a18031 utils + 7d11e3e asset)
Implemented: `asset/asset_handle.h` (`AssetHandle`: 64-bit, null = 0, 16-hex-digit strings, `std::hash`), `asset/asset_type.{h,cpp}` (`AssetType` + `EnumNames` table, `AssetTypeUtils::from_extension`), `asset/asset_meta.{h,cpp}` (`AssetMeta::path_for/read/write`, `MetaReadResult` ok / missing / unreadable, unknown keys preserved, atomic write). Prerequisite commit moved `settings.cpp`'s helpers into `utils/` (`StringUtils`, `EnumUtils`, `Yaml`, incl. `Yaml::read_float`).
Deviations: the utils refactor wasn't in the original brief (decided mid-chunk, see Decisions); `uuid.h` needs `<functional>` included before it.
Deferred: nothing calls the new code until A1.2. Other duplicated helpers and atomic scene/prefab saves went to `short_todos.md` (see Found along the way). The round-trip test stayed in the scratchpad, pending the testing-method discussion.

### A1.2 — Registry scan and project lifecycle ✅ implemented, hand-tested (Honey 8ada046, outer e78e10d)
Implemented: `asset/asset_registry.{h,cpp}`: a static `AssetRegistry` with `rebuild(root, ScanMode)`, `clear`, `get_path/get_handle/get_type/contains/count`. It scans into local maps and swaps them in under a `shared_mutex`, lookups return copies, and it logs a single summary line. `AssetMeta::is_meta_path` was added. `EditorLayer::enter_project` rebuilds (`create_missing`) before scripts load, and `close_project` clears. `RuntimeLayer` rebuilds (`read_only`) on attach and clears on detach. The content browser hides `.meta` everywhere, including the folder-search match.
Deviations: a `ScanMode` (the runtime never writes metas); dot-files and dot-folders are skipped; stray metas (beside a non-addressable file) get their own warning; `load_project`'s failed-restore branch now goes through `close_project()`. All of these are listed in Decisions.
Deferred: duplicate handles use a first-in-sorted-order stopgap (`TODO(A1.3)` in `rebuild`) → A1.3. Case-sensitive path keys → A5/A7. Changes made outside the editor need a reopen → A8.

### A1.3 — Duplicate-handle repair ✅ implemented, hand-tested (commit pending)
Implemented: `AssetRegistry::rebuild` (`asset_registry.cpp`) now runs in two passes. Pass 1 reads every meta into a `ScanCandidate` list without writing anything. Pass 2 groups the candidates by handle, keeps the oldest `.meta` mtime (tie: earlier path), gives each copy a handle that isn't in use (`create_missing`) or leaves it unregistered (`read_only`), then writes each changed meta once and fills the maps. New `ScanResult::handles_reassigned` in the summary line. Handles for missing metas are also unique project-wide now. Hand-tested on FirstGame: a single copy, mtime beating path order, three copies, runtime read-only (no meta touched), and the created/repaired counters.
Deviations: `ScanCandidate` also carries `is_new` / `type_fixed` / `skip` so the final loop counts created vs repaired correctly. Every log prefix in the file changed from `AssetRegistry:` to `[AssetRegistry]`. The file was not clang-formatted (see Found along the way).
Deferred: nothing from the brief. The known git-mtime limitation stays until A3's reference index exists.

### A1.4 — Registry file operations + Rename / Delete in the content browser ⬜
Driver (suggested): you (registry) / pair (UI)
**Goal:** rename and delete in the editor keep metas paired and the registry correct.
**Touches:** `asset/asset_registry.{h,cpp}`; `src/panels/content_browser_panel.{h,cpp}`.
**Shape:**
- Registry: `rename(path, new_name)`, `move(from, to_dir)`, `remove(path)`, `register_file(path)` (for
  files the editor creates while open). All work on **files and folders**: a folder op updates every
  registered path underneath it. Moves the `.meta` with the file. Returns an error string on failure
  (target exists, outside `Assets/`, I/O error) instead of half-applying.
- Browser: context-menu Rename (inline text field) and Delete (confirmation popup that says references to it
  will break; the reference index arrives in A3). Permanent delete; OS trash is a `short_todos.md` item.
  Match existing popup patterns.
- Call `register_file` after the editor writes a new scene (Save As) or prefab.
Undo is out of scope (parent plan decision 15).
**Edge case from A1.3:** `register_file` generates a handle outside `rebuild`, so it must check that handle against
`by_handle` (under the lock) and regenerate on a clash. `rebuild`'s `used` set is local to the scan.
**Done when:** rename a model and a folder containing assets in the browser: metas follow, handles are
unchanged after reopen. Delete removes file + meta. Save As a new scene → meta exists immediately.

### A1.5 — Move by drag and drop, New Folder ⬜
Driver (suggested): pair
**Goal:** reorganising `Assets/` in the browser is possible and safe.
**Touches:** `src/panels/content_browser_panel.cpp`.
**Shape:** folders (and the breadcrumb/back entry for the parent) become drop targets for
`CONTENT_BROWSER_ITEM`; dropping calls `AssetRegistry::move`. Context menu on empty space: New Folder.
**Edge cases:** dropping a folder into itself or a descendant; name collision at the target.
**Done when:** drag a model into a subfolder and back up a level; reopen; handles unchanged, no orphan or
duplicate warnings. Milestone close-out: the parent plan's A1 done-when holds on Sandbox and FirstGame;
CLAUDE.md mentions `.meta` sidecars in the project layout line.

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
