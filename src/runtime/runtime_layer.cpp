#include "hnpch.h"
#include "runtime_layer.h"

#include "Honey/core/asset_paths.h"
#include "Honey/asset/asset_registry.h"
#include "Honey/core/game_manifest.h"
#include "Honey/scene/cloth_system.h"
#include "Honey/scene/scene_manager.h"
#include "Honey/scene/scene_serializer.h"
#include "Honey/scripting/csharp_script_engine.h"
#include "Honey/ui/game_ui.h"
#include <imgui.h>

namespace Honey {
    RuntimeLayer::RuntimeLayer()
        : Layer("RuntimeLayer") {}

    void RuntimeLayer::on_attach() {
        HN_PROFILE_FUNCTION();

        if (!Application::get().get_vulkan_backend().supports_full_renderer()) {
            HN_ERROR("Honey_Runtime requires full renderer support."); // TODO(4.2)
            Application::quit(10);
            return;
        }

        m_scene_viewport_renderer.initialize();
        const auto& rs = Settings::get().renderer;
        m_scene_viewport_renderer.set_settings(SceneViewportRenderSettings{
            .renderer_type = rs.renderer_type == RendererSettings::RendererType::lite
            ? RendererSettings::RendererType::deferred : rs.renderer_type,
            .geometry_path = rs.geometry_path,
            .collect_frame_graph_timings = false,
            .log_frame_graph_pass_timings = false,
            .debug_pick_enabled = false,
        });

        // Actual framebuffer size, not the saved settings (which can be stale when maximized/fullscreen).
        const auto [fb_width, fb_height] = Application::get().get_window().get_framebuffer_size();
        m_viewport_size = { (float)fb_width, (float)fb_height };
        m_scene_viewport_renderer.resize((std::uint32_t)m_viewport_size.x, (std::uint32_t)m_viewport_size.y);

        const GameManifest* manifest = GameManifest::get();
        if (!manifest) {
            HN_ERROR("RuntimeLayer: no game manifest loaded");
            Application::quit(11);
            return;
        }
        // Read-only: the player never writes project data (a shipped game folder may not be writable).
        AssetRegistry::rebuild(AssetPaths::asset_root(), AssetRegistry::ScanMode::read_only);

        const auto entry_path = AssetPaths::resolve(manifest->start_scene);
        m_active_scene = open_scene(entry_path);
        if (!m_active_scene) {
            Application::quit(11);
            return;
        }
        m_active_scene->on_viewport_resize((std::uint32_t)m_viewport_size.x, (std::uint32_t)m_viewport_size.y);
        CSharpScriptEngine::s_quit_requested = false; // drop any stale request
        SceneManager::clear_pending(); // clear stale loads
        m_active_scene->on_runtime_start();
    }

    void RuntimeLayer::on_detach() {
        HN_PROFILE_FUNCTION();

        // Stop first so scripts' OnDestroy runs while the CLR and renderer are still alive.
        if (m_active_scene)
            m_active_scene->on_runtime_stop();

        if (auto* ctx = Application::get().get_window().get_context())
            ctx->wait_idle();

        m_scene_viewport_renderer.shutdown();
        m_active_scene = nullptr;
        AssetRegistry::clear();
        HN_INFO("RuntimeLayer detached");
    }

    void RuntimeLayer::on_update(Timestep ts) {
        HN_PROFILE_FUNCTION();

        m_scene_rendered_this_frame = false;
        if (!m_active_scene)
            return;

        if (m_pending_size.x > 0 && m_pending_size.y > 0 &&
            ((float)m_pending_size.x != m_viewport_size.x || (float)m_pending_size.y != m_viewport_size.y)) {
            m_viewport_size = { (float)m_pending_size.x, (float)m_pending_size.y };
            m_scene_viewport_renderer.resize(m_pending_size.x, m_pending_size.y);
            m_active_scene->on_viewport_resize(m_pending_size.x, m_pending_size.y);
        }

        // Same as editor Play, so cloth behaves identically in both.
        if (m_active_scene->get_cloth_system())
            m_active_scene->get_cloth_system()->set_frame_dt(ts.get_seconds());

        bool paused = false; // Make useful later
        m_active_scene->on_update_runtime(ts, paused);

        // Application.Quit() from a script only sets a flag; act on it here, between frames,
        // not inside the script callback. on_detach runs on_runtime_stop during shutdown.
        if (CSharpScriptEngine::s_quit_requested) {
            CSharpScriptEngine::s_quit_requested = false;
            Application::quit();
            return;
        }

        if (SceneManager::has_pending()) {
            m_active_scene = SceneManager::perform_pending_load(m_active_scene,
                m_viewport_size.x, m_viewport_size.y);
            Application::get().get_window().set_cursor_captured(false);
            return; // Skip render for this frame, as nothing will have happened in the new scene yet.
            // ^^^ This _probably_ causes a single-frame hitch, but whatever. // TODO: Verify this.
        }

        SceneViewportRenderContext render_context{};
        if (fill_runtime_camera(render_context, *m_active_scene, ts)) {
            m_scene_viewport_renderer.render(render_context);
            m_scene_rendered_this_frame = true;
        }
    }

    void RuntimeLayer::on_imgui_render() {
        HN_PROFILE_FUNCTION();
        if (!m_active_scene) return;

        // Scene swaps happen in on_update, so the scene is stable here. UI covers the full window,
        // independent of the letterboxed scene rect.
        // With ImGui viewports enabled, window positions are in OS screen space, so the rect must start at
        // the main viewport's position (not 0,0) or panels land outside the game window when windowed.
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        GameUI::begin_frame({viewport->Pos.x, viewport->Pos.y}, {viewport->Size.x, viewport->Size.y});
        m_active_scene->on_gui();
        GameUI::end_frame();
    }

    void RuntimeLayer::on_window_render() {
        HN_PROFILE_FUNCTION();

        if (m_scene_rendered_this_frame)
            Renderer::present(m_scene_viewport_renderer.get_output_framebuffer(), PresentFit::letterbox);
    }

    Ref<Scene> RuntimeLayer::open_scene(const std::filesystem::path& path) {
        return SceneManager::load_scene(path);
    }

    void RuntimeLayer::on_event(Event &event) {
        EventDispatcher dispatcher(event);
        dispatcher.dispatch<FramebufferResizeEvent>([this](FramebufferResizeEvent& e) {
            m_pending_size = { e.get_width(), e.get_height() };
            return false;
        });
    }
}
