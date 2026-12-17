#include "hnpch.h"
#include "editor_commands.h"

#include "editor_layer.h"
#include "Honey/core/asset_paths.h"
#include "Honey/core/console_commands.h"
#include "Honey/core/settings.h"
#include "Honey/core/task_system.h"
#include "Honey/renderer/renderer_3d/renderer_3d_pathtracer.h"
#include "Honey/scene/scene_serializer.h"
#include "Honey/utils/image_writer.h"
#include "Honey/utils/string_utils.h"
#include "Honey/utils/time_utils.h"

#include <atomic>

namespace Honey {

    namespace {
        // Shared with the worker that encodes the PNG; `error` may be read once `done` is set.
        struct CaptureJob {
            std::atomic<bool> done{false};
            std::string error;
        };

        std::filesystem::path default_capture_path(const std::filesystem::path& folder, const std::filesystem::path& scene) {
            const std::string name = (scene.empty() ? std::string("untitled") : scene.stem().string()) + "_" +
                TimeUtils::format_local(std::chrono::system_clock::now(), "%Y-%m-%d_%H-%M-%S");
            std::filesystem::path path = folder / (name + ".png");
            std::error_code ec;
            for (int i = 2; std::filesystem::exists(path, ec); ++i)
                path = folder / (name + "_" + std::to_string(i) + ".png");
            return path;
        }

        std::string join_lines(const std::string& first, const std::vector<std::string>& rest) {
            std::string text = first;
            for (const std::string& line : rest)
                text += "\n    " + line;
            return text;
        }

        // Meshes, glTF files and textures load in TaskSystem tasks and finish on the main or the upload thread.
        bool is_loading() {
            return !TaskSystem::is_idle() || (RendererAPI::get_api() == RendererAPI::API::vulkan &&
                                              Application::get().get_vulkan_backend().has_pending_uploads());
        }
    }

    void EditorCommands::register_all(EditorLayer& editor) {
        register_capture(editor);
        register_scene(editor);
        register_renderer(editor);
        register_camera(editor);
        register_viewport(editor);
        register_quit(editor);
    }

    void EditorCommands::register_capture(EditorLayer& editor) {
        ConsoleCommands::register_command({
            .name = "capture",
            .usage = "[path] [--clean]",
            .help = "Save the viewport as a PNG and print its path. Relative paths go in the captures folder; "
                    "an existing file is replaced. --clean leaves out icons and debug shapes",
            .max_args = 1,
            .flags = {"clean"},
            .handler = [&editor](const ConsoleArgs& args) {
                std::filesystem::path path;
                if (args.positional.empty()) {
                    path = default_capture_path(EditorLayer::captures_dir(), editor.m_scene_filepath);
                } else {
                    path = args.positional.front();
                    if (!path.has_extension())
                        path += ".png";
                    if (!StringUtils::iequals(path.extension().string(), ".png"))
                        return ConsoleResult::error("capture: only .png is supported, got " + path.string());
                    path = (EditorLayer::captures_dir() / path).lexically_normal(); // an absolute path wins
                }

                // This runs before the frame is rendered; the first poll, at the top of the next frame, reads
                // it back before a resize or project switch can touch it.
                editor.m_skip_overlays_this_frame = args.has("clean");

                return ConsoleResult::pending([&editor, path, job = Ref<CaptureJob>()]() mutable {
                    if (!job) {
                        const Ref<Framebuffer> target = editor.m_scene_viewport_renderer.get_output_framebuffer();
                        std::vector<uint8_t> pixels;
                        if (!target || !target->read_color_rgba8(0, pixels))
                            return ConsoleResult::error("capture: couldn't read the viewport image back");
                        // The viewport is shown opaque; its alpha is leftover blending data.
                        for (size_t i = 3; i < pixels.size(); i += 4)
                            pixels[i] = 255;

                        job = CreateRef<CaptureJob>();
                        const uint32_t width  = target->get_specification().width;
                        const uint32_t height = target->get_specification().height;
                        TaskSystem::run_async([job, path, width, height, pixels = std::move(pixels)]() {
                            ImageWriter::write_png(path, width, height, pixels, job->error);
                            job->done.store(true, std::memory_order_release);
                        });
                    }
                    if (!job->done.load(std::memory_order_acquire))
                        return ConsoleResult{ .status = ConsoleResult::Status::pending };
                    if (!job->error.empty())
                        return ConsoleResult::error("capture: " + job->error);
                    return ConsoleResult::success(path.string());
                }, 30.0f);
            },
        });
    }

    void EditorCommands::register_scene(EditorLayer& editor) {
        ConsoleCommands::register_command({
            .name = "scene.open",
            .usage = "<path> [--discard]",
            .help = "Open a scene from the project's Assets folder, e.g. scenes/main.hns. Refuses if the current scene "
                    "has unsaved changes, unless --discard is given. Meshes and textures keep loading: see wait.loaded",
            .min_args = 1,
            .max_args = 1,
            .flags = {"discard"},
            .handler = [&editor](const ConsoleArgs& args) {
                const std::string& asset_path = args.positional.front();
                if (!editor.has_project())
                    return ConsoleResult::error("scene.open: no project is open");
                const std::filesystem::path path = AssetPaths::resolve(asset_path);
                if (path.empty())
                    return ConsoleResult::error("scene.open: expected a path inside the Assets folder, got " + asset_path);
                if (path.extension() != ".hns")
                    return ConsoleResult::error("scene.open: not a scene file (.hns): " + asset_path);
                std::error_code ec;
                if (!std::filesystem::is_regular_file(path, ec))
                    return ConsoleResult::error("scene.open: file not found: " + asset_path);
                if (editor.has_scene_changed() && !args.has("discard"))
                    return ConsoleResult::error("scene.open: the current scene has unsaved changes. Save it, or pass "
                                                "--discard to lose them");

                const SceneLoadReport report = editor.load_scene(path);
                if (report.fatal)
                    return ConsoleResult::error(join_lines("scene.open: couldn't load " + asset_path, report.to_lines()));
                if (report.has_issues())
                    return ConsoleResult::success(join_lines(
                        fmt::format("Opened {} with {} issue(s):", asset_path, report.issues.size()), report.to_lines()));
                return ConsoleResult::success("Opened " + asset_path);
            },
        });

        ConsoleCommands::register_command({
            .name = "wait.loaded",
            .usage = "[--timeout <seconds>]",
            .help = "Wait until no mesh, glTF file or texture is loading (default timeout: 60 s). Also restarts path "
                    "tracing, so follow it with wait.frames to let that image build up",
            .options = {"timeout"},
            .handler = [](const ConsoleArgs& args) {
                int timeout = 60;
                if (const auto it = args.options.find("timeout"); it != args.options.end()) {
                    const std::optional<int> seconds = StringUtils::parse_int(it->second);
                    if (!seconds || *seconds < 1)
                        return ConsoleResult::error("wait.loaded: --timeout expects a whole number of seconds, got \"" +
                                                    it->second + "\"");
                    timeout = *seconds;
                }
                // Several quiet frames in a row: a load moves between threads and could slip past a single check, the
                // scene picks up a finished mesh a frame later, and the path tracer shows it a few frames after that.
                constexpr int quiet_frames = 10;
                return ConsoleResult::pending([quiet = 0]() mutable {
                    quiet = is_loading() ? 0 : quiet + 1;
                    if (quiet < quiet_frames)
                        return ConsoleResult{ .status = ConsoleResult::Status::pending };
                    // The path tracer starts over when the camera or a light changes, but not when a mesh appears, so
                    // its image would stay blended with the frames from before the scene was complete.
                    Renderer3DPathTracer::invalidate_accumulation();
                    return ConsoleResult::success("Everything is loaded");
                }, static_cast<float>(timeout));
            },
        });
    }

    void EditorCommands::register_renderer(EditorLayer& editor) {
        ConsoleCommands::register_command({
            .name = "renderer.set",
            .usage = "<forward|deferred|pathtracing|lite>",
            .help = "Switch the renderer, like the Renderer panel does: the choice is saved when the editor closes",
            .min_args = 1,
            .max_args = 1,
            .handler = [&editor](const ConsoleArgs& args) {
                const auto type = EnumUtils::from_string<RendererSettings::RendererType>(args.positional.front());
                if (!type)
                    return ConsoleResult::error("renderer.set: unknown renderer \"" + args.positional.front() +
                                                "\". Expected forward, deferred, pathtracing or lite");
                const std::string name = StringUtils::to_lower(EnumUtils::to_string(*type));
                if (!EditorLayer::is_renderer_supported(*type))
                    return ConsoleResult::error("renderer.set: this device doesn't support the " + name + " renderer");

                // The old value is part of the output, so a script can put it back.
                const std::string previous =
                    StringUtils::to_lower(EnumUtils::to_string(Settings::get().renderer.renderer_type));
                if (name != previous)
                    editor.set_renderer_type(*type);
                return ConsoleResult::success("Renderer: " + name + " (was " + previous + ")");
            },
        });
    }

    void EditorCommands::register_camera(EditorLayer& editor) {
        // Printed as a command, so it can be pasted back. {} prints as many digits as a float needs to survive that.
        const auto describe = [&editor]() {
            const EditorCamera& camera = editor.m_editor_camera;
            const glm::vec3 position = camera.get_position();
            return fmt::format("camera.set --position {},{},{} --yaw {} --pitch {} --fov {} --distance {}", position.x,
                               position.y, position.z, glm::degrees(camera.get_yaw()), glm::degrees(camera.get_pitch()),
                               camera.get_fov(), camera.get_distance());
        };

        ConsoleCommands::register_command({
            .name = "camera.get",
            .help = "Print the editor camera as a camera.set command",
            .handler = [describe](const ConsoleArgs&) { return ConsoleResult::success(describe()); },
        });

        ConsoleCommands::register_command({
            .name = "camera.set",
            .usage = "[--position <x,y,z>] [--yaw <degrees>] [--pitch <degrees>] [--fov <degrees>] [--distance <units>]",
            .help = "Move the editor camera; whatever isn't given stays as it is. --distance is how far ahead the point "
                    "lies that the mouse orbits around: it doesn't change the image",
            .options = {"position", "yaw", "pitch", "fov", "distance"},
            .handler = [&editor, describe](const ConsoleArgs& args) {
                if (editor.m_scene_state == EditorLayer::SceneState::play)
                    return ConsoleResult::error("camera.set: the viewport shows the scene's own camera while playing");
                if (args.options.empty())
                    return ConsoleResult::error("camera.set: nothing to set. See \"help camera.set\"");

                // Everything is checked before anything changes.
                EditorCamera& camera = editor.m_editor_camera;
                glm::vec3 position = camera.get_position();
                if (const auto it = args.options.find("position"); it != args.options.end()) {
                    const std::optional<std::vector<float>> values = StringUtils::parse_floats(it->second, ',');
                    if (!values || values->size() != 3)
                        return ConsoleResult::error("camera.set: --position expects x,y,z without spaces, got \"" +
                                                    it->second + "\"");
                    position = { (*values)[0], (*values)[1], (*values)[2] };
                }

                std::string problem;
                const auto number = [&](std::string_view name, float current, float min, float max) {
                    const auto it = args.options.find(name);
                    if (it == args.options.end())
                        return current;
                    const std::optional<float> value = StringUtils::parse_float(it->second);
                    if (!value || *value < min || *value > max) {
                        problem = fmt::format("camera.set: --{} expects a number from {} to {}, got \"{}\"", name, min, max,
                                              it->second);
                        return current;
                    }
                    return *value;
                };
                const float yaw = number("yaw", glm::degrees(camera.get_yaw()), -36000.0f, 36000.0f);
                const float pitch = number("pitch", glm::degrees(camera.get_pitch()), -36000.0f, 36000.0f);
                const float fov = number("fov", camera.get_fov(), 1.0f, 179.0f);
                const float distance = number("distance", camera.get_distance(), 0.1f, 100000.0f);
                if (!problem.empty())
                    return ConsoleResult::error(problem);

                // Angles that weren't given keep their exact value instead of going through degrees and back.
                camera.set_view(position, args.has("yaw") ? glm::radians(yaw) : camera.get_yaw(),
                                args.has("pitch") ? glm::radians(pitch) : camera.get_pitch(), distance);
                camera.set_fov(fov);
                return ConsoleResult::success(describe());
            },
        });
    }

    void EditorCommands::register_viewport(EditorLayer& editor) {
        ConsoleCommands::register_command({
            .name = "viewport.size",
            .usage = "[<width> <height> | auto]",
            .help = "Render at a fixed size, whatever the size of the panel, until \"viewport.size auto\" or the editor "
                    "closes. Without arguments, print the current size",
            .max_args = 2,
            .handler = [&editor](const ConsoleArgs& args) {
                constexpr int min_size = 16;
                constexpr int max_size = 4096;
                if (args.positional.size() == 1) {
                    if (!StringUtils::iequals(args.positional.front(), "auto"))
                        return ConsoleResult::error("viewport.size: expected a width and a height, or auto");
                    editor.clear_fixed_viewport_size();
                } else if (args.positional.size() == 2) {
                    const std::optional<int> width = StringUtils::parse_int(args.positional[0]);
                    const std::optional<int> height = StringUtils::parse_int(args.positional[1]);
                    if (!width || !height || std::min(*width, *height) < min_size || std::max(*width, *height) > max_size)
                        return ConsoleResult::error(fmt::format("viewport.size: width and height must be whole numbers "
                                                                "from {} to {}", min_size, max_size));
                    editor.set_fixed_viewport_size({ *width, *height });
                }
                return ConsoleResult::success(fmt::format("Viewport: {}x{} ({})", (int)editor.m_viewport_size.x,
                                                          (int)editor.m_viewport_size.y,
                                                          editor.m_viewport_size_fixed ? "fixed" : "auto"));
            },
        });
    }

    void EditorCommands::register_quit(EditorLayer& editor) {
        ConsoleCommands::register_command({
            .name = "editor.quit",
            .usage = "[--discard]",
            .help = "Close the editor. Refuses if there are unsaved changes, unless --discard is given",
            .flags = {"discard"},
            .handler = [&editor](const ConsoleArgs& args) {
                if (!args.has("discard")) {
                    if (editor.has_scene_changed())
                        return ConsoleResult::error("editor.quit: the current scene has unsaved changes. Save it, or pass "
                                                    "--discard to lose them");
                    if (editor.has_project() && Settings::project_dirty())
                        return ConsoleResult::error("editor.quit: the project settings have unsaved changes. Save them, or "
                                                    "pass --discard to lose them");
                }
                Application::quit();
                return ConsoleResult::success("Closing the editor");
            },
        });
    }

}
