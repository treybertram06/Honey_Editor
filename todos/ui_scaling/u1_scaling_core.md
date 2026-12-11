# U1 — Scaling core + remove pixel literals

Parent: `ui_scaling.md` → U1. Status: 🔨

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

## Chunks

### U1.1 — `UI` units + scale owner ✅ implemented, hand-tested
Implemented: `Honey/ui/ui_metrics.h/.cpp` (`UI::scale/dp/em/metric`, em-based `Metric` table);
`ImGuiLayer::update_scale()` rebuilds sizes from an unscaled style snapshot whenever the window's content
scale or `Editor: UIScale` (per user, 0.5–3) changes, checked before every `NewFrame`; dock minimum width
is `UI::em(20.5f)`.
Deviations: the brief's `apply_scale(dpi, user)` became a private `update_scale()` that also does the change
detection. The snapshot is taken after the backend init, since the GLFW DPI helper needs the backend
registered for the window (calling it earlier asserted).
Deferred: icons and the remaining pixel literals, as planned (U1.2–U1.5).

### U1.2 — Toolbar as a fixed bar ⬜
Driver: claude
**Goal:** toolbar height and icons come from `Metric::toolbar_button`, not the saved dock height.
**Touches:** `src/editor_layer.cpp`.
**Shape:** draw with `ImGui::BeginViewportSideBar(..., ImGuiDir_Up, height, ...)` under the menu bar; remove
the `##toolbar` docked window.
**Edge cases:** existing `imgui.ini` still lists `##toolbar` in a dock node — the stale node must collapse
cleanly (or be handled by U1.3's reset).
**Done when:** toolbar icons are ~1.5 em at any DPI; resizing docks can't shrink them.

### U1.3 — `imgui.ini` in user data + Reset Layout ⬜
Driver: claude
**Goal:** layout saved per user in `config/`, and a menu action restores a default layout built in code.
**Touches:** `imgui/imgui_layer.cpp`, `src/editor_layer.cpp`.
**Shape:** `io.IniFilename` → stable string under `AssetPaths::user_data_dir()`; `DockBuilder` default
layout used when no ini exists and from *Window → Reset Layout*.
**Done when:** fresh `config/` gives a sensible layout at 2× scale; no `imgui.ini` appears in the build dir.

### U1.4 — Editor panel literals → units ⬜
Driver: claude
**Goal:** every pixel literal in `src/` UI code uses `em`/`dp`/`metric`.
**Touches:** `content_browser_panel.cpp` (thumbnail/padding/search/dialog buttons; zoom becomes a saved
multiplier), `editor_layer.cpp` (welcome + new-project dialogs, toolbar pushes),
`scene_hierarchy_panel.cpp` (`draw_vec3_control` column + button).
**Done when:** `grep` for `ImVec2(<number>` / `SetNextItemWidth(<number>` in `src/` finds only zero/ratio
values; panels look proportionate at 1× and 2×.

### U1.5 — Notifications + viewport gizmo icons ⬜
Driver: claude
**Goal:** toasts and the 3D gizmo icons scale.
**Touches:** `Honey/ui/notifications.cpp`, `src/editor_layer.cpp` (gizmo icon submit).
**Shape:** toast padding/widths/rounding via units; gizmo icon size = `GizmoIconSize × UI::scale()`
(setting documented as 96-DPI pixels).
**Done when:** toasts and light/camera icons are proportionate at 2×.

## Found along the way
- `Honey/ui/game_ui.cpp` has its own `s_scale` for runtime game UI — separate concern, not editor
  sizing; revisit if the runtime gets HiDPI complaints.
