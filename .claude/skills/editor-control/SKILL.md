---
name: editor-control
description: Drive a running Honey Editor from the shell with tools/honeyctl - open scenes, set the camera, viewport size and renderer, capture the viewport to a PNG, and compare images. Use whenever you need to see what the editor renders, check a rendering change visually, take a screenshot, do an A/B comparison, or run any editor console command.
---

# Controlling the editor

`tools/honeyctl` runs console commands in a running editor: one quoted command per argument, in order, stopping at the first failure (exit code 0 = ok, 1 = a command failed, 2 = no usable reply from an editor). `tools/honeyctl help` lists the commands. Linux only for now.

## Which editor
If the user has one open (`tools/honeyctl help` answers), ask before using it, and never pass `--discard` to it: that loses their unsaved work. Otherwise start your own, and always address it by `--pid`. It saves its settings and layout on exit, so back those files up first (from the repo root; `$OUT` is an absolute path to a folder for temporary files; note the process id, since shell variables don't survive between tool calls):
```bash
cp config/settings.yaml config/editor_prefs.txt imgui.ini "$OUT"
./cmake-build-debug/Honey_Editor --project ~/Desktop/Sandbox > "$OUT/editor.log" 2>&1 & PID=$!; echo $PID
```

## Capture
Use the same script for A and B, changing only what you're testing:
```bash
tools/honeyctl --pid $PID --wait 60 "renderer.set deferred" "scene.open scenes/sponza.hns" wait.loaded \
    "viewport.size 1280 720" "camera.set --position 1,2,-0.5 --yaw 80 --pitch 5 --fov 60" \
    "wait.frames 60" "capture $OUT/a.png --clean"
```
- Scene paths are relative to the project's `Assets/`. Capture paths should be absolute. `--clean` leaves out icons and debug shapes.
- Always set the size and camera. `camera.get` prints the current view as a `camera.set` command.
- `wait.loaded` comes after `scene.open`, and `wait.frames` after the last change. Path tracing needs about 300 frames to clear up, and doesn't start over when geometry or materials change: run `wait.loaded` again after such a change.
- For a code change: capture A, quit, build, start the editor again, capture B.

## Compare
Look at both images yourself; a number alone doesn't show what changed. Also capture A twice, because two identical runs can differ slightly: only a difference clearly above that counts.
```bash
magick compare -metric RMSE "$OUT/a.png" "$OUT/b.png" "$OUT/diff.png"   # exit code 1 just means they differ
```

## Clean up
In your own editor, quit and then restore the files. In the user's, run `viewport.size auto`, then put back the renderer (`renderer.set` prints the previous one) and the camera.
```bash
tools/honeyctl --pid $PID "editor.quit --discard"; tail --pid=$PID -f /dev/null   # wait until it has exited
cp "$OUT/settings.yaml" "$OUT/editor_prefs.txt" config/; cp "$OUT/imgui.ini" .
```
