# U1 — Scaling core + remove pixel literals

Parent: `ui_scaling.md` → U1. Status: ✅

## Inherited invariants (do not violate)
- No raw pixel sizes in editor UI code: `UI::em()` by default, `UI::dp()` for hairlines.
- Only `ImGuiLayer` applies scale; scale = platform DPI × per-user `Editor: UIScale`.
- Re-applying scale never touches colors; themes never touch sizes.
- Nothing persisted stores a scaled pixel value.
- Per-user files live in `AssetPaths::user_data_dir()`.
- Editor starts with no project; engine code never references editor resources.
- macOS stays at scale 1.0 (framebuffer scale covers Retina).

## Decisions
- 2026-12-11: Icons and text-adjacent sizes are font-relative (`em`), hairlines use `dp` — icons then
  follow both DPI and the user's UI scale.
- 2026-12-11: `ImGuiLayer` owns the scale and re-applies it whenever the window's content scale or the
  UIScale setting changes (checked each frame in `begin()`), rebuilding sizes from an unscaled copy of the
  style. ImGui's own `ConfigDpiScaleFonts` is off, since it would fight that owner.
- 2026-12-17: Old `imgui.ini` files in working folders aren't migrated; the first launch builds the new
  default layout at the current scale.
- 2026-12-17: Content browser zoom (Ctrl+wheel, saved multiplier) is deferred; U1.4 only converts sizes.
- 2026-12-17: Properties drop-target buttons keep their widths (in em) and use the normal frame height.
- 2026-12-17: `Editor: GizmoIconSize` is in 96-DPI pixels (multiplied by `UI::scale()`); the user's local 48
  (raised to make up for the missing scaling) is reset to the default 32.
- 2026-12-17: Toasts stack by their real heights instead of a fixed estimate (wrapped messages overlapped).
- 2026-12-17: The default layout matches the user's current arrangement (hierarchy/properties left, toolbar
  above the viewport, content browser + console below, renderer/physics debug right).

## Chunks

### U1.1 — `UI` units + scale owner ✅ implemented, hand-tested (commits a500772, 1589fad)
Implemented: `Honey/ui/ui_metrics.h/.cpp` (`UI::scale/dp/em/metric`, em-based `Metric` table);
`ImGuiLayer::update_scale()` rebuilds sizes from an unscaled style snapshot whenever the window's content
scale or `Editor: UIScale` (per user, 0.5–3) changes, checked before every `NewFrame`; dock minimum width
is `UI::em(20.5f)`.
Deviations: the brief's `apply_scale(dpi, user)` became a private `update_scale()` that also does the change
detection. The snapshot is taken after the backend init, since the GLFW DPI helper needs the backend
registered for the window (calling it earlier asserted).
Deferred: icons and the remaining pixel literals, as planned (U1.2–U1.5).

### U1.2 — Toolbar icon size from the UI scale ✅ implemented, hand-tested
Implemented: `draw_ui_toolbar()` sizes its buttons from `UI::metric(Metric::toolbar_button)` (shrunk to the
toolbar's content height so they never clip) with `dp(3)` vertical padding, instead of the dock node's height.
The menu bar is drawn once, before the dockspace and the dock min-width override.
Deviations: the brief planned a fixed full-width bar (`BeginViewportSideBar`), then a strip inside the Viewport
panel; the user prefers the toolbar as a docked window above the viewport, so it stays docked. Its dock node
keeps a pixel height, but ImGui clamps it to the now-scaled `WindowMinSize`, which fits the icons.
Deferred: a code-built default layout, to U1.3.

### U1.3 — `imgui.ini` in user data + Reset Layout ✅ implemented, hand-tested (commits 2912613, 9c92db1)
Implemented: `ImGuiLayer` points `io.IniFilename` at `AssetPaths::user_data_dir()/imgui.ini` (kept in
`m_ini_path`). `EditorLayer::build_default_layout()` rebuilds the dockspace (`EditorDockSpace`) with
DockBuilder on first launch (no ini) and from *View → Reset Layout*, which also reopens panels and
un-maximizes the viewport. Side columns are 20% of the width but at least the dock minimum
(`k_dock_min_width_em`, now shared with the min-width override), capped at 35%.
Deviations: side-column sizing added after the hand test (20% was below the dock minimum at 2×, so the first
drag snapped them).
Deferred: none.

### U1.4 — Editor panel literals → units ✅ implemented, hand-tested
Implemented: pixel sizes in `editor_layer.cpp` (welcome window, New Project), `content_browser_panel.cpp`
(thumbnails `metric(icon_large)`, padding, search box, delete dialog), `scene_hierarchy_panel.cpp` (vec3 label
column, axis buttons, drop-target buttons at the normal frame height, component header padding) and
`renderer_debug_panel.cpp` (heap table) now use `em`/`dp`/`metric`, equal to the old values at 1×. Properties
no longer scrolls sideways at its minimum width: vec3 drags share the column left after the X/Y/Z buttons,
the header "+" sits flush with the right edge, and the name field leaves room for Add Component.
Deviations: the confirm dialog in `Honey/ui/notifications.cpp` (button widths `em(5)`–`em(16)`, message wrap
`em(29)`) was pulled forward from U1.5, since "Quit without saving" was truncated; the three Properties overflow
fixes were found in the hand test (they overflowed at 1× too).
Deferred: content browser zoom (Found along the way).

### U1.5 — Notifications + viewport gizmo icons ✅ implemented, hand-tested
Implemented: toast margin, width (`em(12)`–`em(23.5)`), padding, rounding, accent bar, indent, wrap allowance
and stack gap use `dp`/`em`; toasts stack by their real window height (`Toast::height`, estimate only on the
first hidden frame); the problem-report window opens at `em(35.5, 20)`. Viewport light/camera icons are drawn at
`GizmoIconSize × UI::scale()`, with the setting documented as 96-DPI pixels.
Deviations: the confirm dialog was already converted in U1.4.
Deferred: none.

## Found along the way
- Properties fields with long labels ("Line Spacing", …) can still run past a narrow panel: ImGui gives the
  field 65% of the width and puts the label after it. Also "HDRI Texture" is wider than its `em(5.5)` drop
  button (same as at 1×). → `short_todos.md` or a Properties layout pass.
- Content browser thumbnail zoom (Ctrl+wheel, saved as a multiplier in `editor_prefs`) → later chunk or
  `short_todos.md`.
- `config/imgui.ini`, `config/editor_prefs.txt` and `config/cache/` show as untracked while
  `config/settings.yaml` is tracked → decide whether per-user `config/` files belong in `.gitignore`
  (`short_todos.md`).
- `ViewportPanel::on_imgui_render` returns early when the image rect is ≤1 px with a gizmo active, skipping
  `ImGui::End()`/`PopStyleVar()` → `short_todos.md`.
- `Honey/ui/game_ui.cpp` has its own `s_scale` for runtime game UI — separate concern, not editor
  sizing; revisit if the runtime gets HiDPI complaints.
