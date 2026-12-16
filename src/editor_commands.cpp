#include "hnpch.h"
#include "editor_commands.h"

#include "editor_layer.h"
#include "Honey/core/asset_paths.h"
#include "Honey/core/console_commands.h"
#include "Honey/core/task_system.h"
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
    }

    void EditorCommands::register_all(EditorLayer& editor) {
        register_capture(editor);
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

}
