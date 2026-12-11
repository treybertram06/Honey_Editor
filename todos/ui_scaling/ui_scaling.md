# Plan: DPI-aware editor UI sizing

## Invariants (hold across every step)

- **No raw pixel sizes in editor UI code.** Sizes are expressed through `Honey::UI` units: `UI::em()`
  (multiples of the current font size, the default for anything that sits next to text: icons, buttons,
  fields, columns) or `UI::dp()` (96-DPI pixels × scale, for hairlines: borders, rounding, small gaps).
  A bare `ImVec2(120.0f, 0.0f)` in a panel is the smell.
- **One owner for scale.** Only `ImGuiLayer` writes `style.FontScaleDpi`, `style.FontScaleMain` and the
  scaled style sizes. Panels read scale, they never apply it.
- **Scale = DPI × user preference.** DPI comes from the platform (`ImGui_ImplGlfw_GetContentScaleForWindow`,
  1.0 on macOS where the framebuffer scale already covers it). The user factor is the per-user
  `Editor: UIScale` setting (`settings.yaml`), never a project setting.
- **Theme and scale are independent.** Re-applying scale never touches colors; changing theme never
  touches sizes.
- **Persisted sizes are scale-free.** Nothing saved to disk (editor prefs, settings) stores a scaled pixel
  value: zoom levels are multipliers, icon sizes are 96-DPI units.
- **Per-user files stay in `AssetPaths::user_data_dir()`.** Includes `imgui.ini`.
- **The editor still starts with no project open**, and nothing here references editor resources from
  engine code (the `UI` units live in the engine, editor-only sizes live in `src/`).
- **macOS/Retina is not double-scaled.** Any change must keep scale at 1.0 where the backend already
  provides a framebuffer scale.

## Context

On Asahi/KDE Wayland the editor runs through XWayland with "legacy apps scale themselves", so it renders
at native resolution and learns the scale only from `Xft.dpi` (201 → ~2.09×). Nothing in the UI used it.
A first fix (scaling style and fonts once in `ImGuiLayer::on_attach`) made text the right size, but
icons stayed small because:

1. The toolbar's icon size is the docked window's height, which is a pixel value in `imgui.ini`.
2. Panels hard-code pixel sizes (thumbnails, dialog buttons, field widths, toasts…).
3. Viewport gizmo icons use `Editor: GizmoIconSize` as raw framebuffer pixels.
4. UI icons are 512–640 px PNGs downsampled with no vector path.

## Milestones

- 🔨 **U1 — Scaling core + remove pixel literals** → [`u1_scaling_core.md`](u1_scaling_core.md)
- ⬜ **U2 — Crisp UI icons**: mipmapped editor icon textures and/or a `UI::icon(name, size)` call drawing
  the existing vector icons, with one icon registry instead of per-panel PNG loads. Planned once U1 lands.
