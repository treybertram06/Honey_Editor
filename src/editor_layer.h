#pragma once
#include <Honey.h>
#include "panels/scene_hierarchy_panel.h"
#include "panels/content_browser_panel.h"
#include "Honey/renderer/scene_viewport_renderer.h"
#include "Honey/loaders/gltf_loader.h"

#include <glm/glm/glm.hpp>
#include <imgui.h>
#include <ImGuizmo.h>

#include "Honey/ui/notifications.h"
#include "panels/physics_debug_panel.h"
#include "panels/renderer_debug_panel.h"
#include "panels/viewport_panel.h"
#include "panels/console_panel.h"
#include "remote_console.h"
#include <vector>
#include <functional>
#include "Honey/core/asset_paths.h"


namespace Honey {
    struct SceneLoadReport;

    class EditorLayer : public Layer {

    public:
        EditorLayer();
        virtual ~EditorLayer() = default;

        virtual void on_attach() override;
        virtual void on_detach() override;

        void on_update(Timestep ts) override;
        virtual void on_imgui_render() override;
        void on_event(Event &event) override;

    private:

        bool on_key_pressed(KeyPressedEvent& e);
        bool on_mouse_button_pressed(MouseButtonPressedEvent& e);

        void on_overlay_render();

        bool can_mousepick() { return (m_viewport_hovered && !ImGuizmo::IsOver() && !Input::is_key_pressed(KeyCode::LeftAlt)); }
        Entity pick_entity_at_mouse() const;

        // --- Projects (phase 1.5 step 3) ---
        // All of these run on the main thread between frames of work; each stops play mode first.
        void open_project(const std::filesystem::path& project);   // folder or .honeyproj
        void open_project_dialog();
        void close_project();
        void request_project_switch(std::function<void()> action);  // confirms if the scene has unsaved changes
        bool load_project(const std::filesystem::path& project);   // switch; false (state unchanged) on failure
        void enter_project();                                      // AssetPaths + manifest already point at the project
        void update_window_title();
        void draw_welcome_window();
        void draw_new_project_popup();
        bool has_project() const { return AssetPaths::has_project(); }

        // --- Guarded jobs ---
        // Background work that some editor features have to wait for (Play, project switches, another
        // script build). The editor keeps running: `work` runs on TaskSystem's background thread and
        // `on_done` on the main thread afterwards. A feature that must wait checks is_guarded_job_running();
        // give it a narrower check only once something actually needs one.
        void run_guarded_job(std::string label, std::function<void()> work, std::function<void()> on_done);
        bool is_guarded_job_running() const { return !m_guarded_jobs.empty(); }
        std::string guarded_job_label() const { return m_guarded_jobs.empty() ? std::string() : m_guarded_jobs.front(); }
        bool refuse_while_guarded(const std::string& action);   // true (and a toast) if a guarded job is running
        void build_scripts_async();                              // dotnet build as a guarded job, then reload

        // Where `capture` saves: the project's Cache/Captures, or the user data folder with no project open.
        static std::filesystem::path captures_dir();
        void capture_viewport();      // submits `capture` and shows the result as a toast
        void open_captures_folder();

        // Call before anything is rendered this frame: it replaces the framebuffers.
        void apply_viewport_size(const glm::vec2& size);
        void set_fixed_viewport_size(const glm::vec2& size);
        void clear_fixed_viewport_size();   // back to the panel's size

        static bool is_renderer_supported(RendererSettings::RendererType type);   // on this device
        void set_renderer_type(RendererSettings::RendererType type);

        void new_scene();
        void open_scene();
        void open_scene(const std::filesystem::path& path);   // load_scene() + toast and issue popup
        SceneLoadReport load_scene(const std::filesystem::path& path);   // replaces the scene; keeps it if the report is fatal
        void save_scene_as(std::filesystem::path path = "");
        void save_current_scene();
        bool has_scene_changed();

        // Content browser hooks (A1.4). The open scene follows a rename/move of itself or a folder above it.
        void on_asset_relocated(const std::filesystem::path& from, const std::filesystem::path& to);
        bool is_open_scene_within(const std::filesystem::path& path) const;

        void on_scene_play();
        void on_scene_simulate();
        void on_scene_stop();
        void on_duplicate_entity();
        bool update_scene_for_current_state(Timestep ts);
        SceneViewportRenderContext build_scene_viewport_render_context(Timestep ts);

        // ui panels
        void draw_ui_toolbar();
        void draw_menu_bar();
        // Rebuilds the dock layout in code (first launch, View > Reset Layout). Call before the dockspace is
        // submitted that frame.
        void build_default_layout(ImGuiID dockspace_id);

        SceneViewportRenderer m_scene_viewport_renderer;
        bool m_collect_frame_graph_timings = true;
        bool m_log_frame_graph_pass_timings = false;
        glm::vec2 m_viewport_size = {1680.0f, 720.0f};
        bool m_viewport_focused = false, m_viewport_hovered = false;
        bool m_viewport_visible = false; // Viewport window is on screen this frame (not collapsed / hidden behind another dock tab)
        bool m_viewport_maximized = false;
        bool m_reset_layout_requested = false;
        static constexpr float k_dock_min_width_em = 20.5f;   // dock panels never narrower than ~20 characters
        bool m_skip_overlays_this_frame = false; // `capture --clean`: no icons or debug shapes in the next render

        // Viewport resizes are deferred until the user lets go: a resize rebuilds the whole frame
        // graph, so applying it every frame of a splitter/window drag makes the editor crawl.
        // Applied once the left mouse button is up and the size has been stable for
        // k_viewport_resize_settle_seconds (the timer covers OS window-edge drags, which ImGui
        // never sees as a mouse press).
        bool      m_viewport_resize_pending = false;
        glm::vec2 m_pending_viewport_size   = {0.0f, 0.0f};
        float     m_viewport_resize_settle  = 0.0f; // seconds since the pending size last changed
        static constexpr float k_viewport_resize_settle_seconds = 0.1f;

        glm::vec2 m_viewport_panel_size = {0.0f, 0.0f}; // space for the image in the Viewport window
        bool      m_viewport_size_fixed = false;        // `viewport.size`: ignore the panel's size and scale the image to fit

        std::filesystem::path m_scene_filepath;
        Ref<Scene> m_active_scene;
        Ref<Scene> m_editor_scene;

        ImVec2 m_viewport_img_min = { 0.0f, 0.0f };
        ImVec2 m_viewport_img_max = { 0.0f, 0.0f };

        //Editor resources
        EditorCamera m_editor_camera;
        Ref<Texture2D> m_icon_play, m_icon_stop, m_icon_pause, m_icon_simulate;
        Ref<VectorIcon> m_icon_point_light, m_icon_dir_light, m_icon_camera;

        UI::NotificationCenter m_notification_center;
        bool m_quit_requested = false;

        // New Project popup state
        bool m_new_project_open = false;
        char m_new_project_name[64] = "";
        char m_new_project_location[512] = "";
        std::string m_new_project_error;

        std::function<void()> m_deferred_action;   // run at the top of the next on_update, before any rendering
        std::vector<std::string> m_guarded_jobs;   // labels of guarded jobs in flight, oldest first; main thread only

        std::string m_project_name;   // from the .honeyproj; empty when no project is open

        FramerateCounter m_framerate_counter;
        int m_framerate = 0;
        float m_frame_time = 0.0f;

        int m_gizmo_type = -1;
        bool m_show_physics_colliders = false;
        bool m_show_notification_history = false;

        //Panels
        SceneHierarchyPanel m_scene_hierarchy_panel;
        PropertiesPanel     m_properties_panel{m_scene_hierarchy_panel};
        friend class EditorCommands;
        friend class ContentBrowserPanel;
        ContentBrowserPanel m_content_browser_panel;
        PhysicsDebugPanel   m_physics_debug_panel;
        ConsolePanel        m_console_panel;

        RemoteConsole m_remote_console;

        // Panels derived from EditorPanel: rendered while open, toggled from the View menu.
        std::vector<EditorPanel*> m_panels;
        friend class RendererDebugPanel;
        RendererDebugPanel  m_renderer_debug_panel;
        friend class ViewportPanel;
        ViewportPanel       m_viewport_panel;

        enum class SceneState {

            edit = 0,
            play = 1,
            pause = 2,
            stop = 3,
            simulate = 4
        };

        SceneState m_scene_state = SceneState::edit;
        bool paused = false;

        struct PendingGltfLoad {
            Ref<GltfSceneTreeAsyncHandle> handle;
            std::filesystem::path source_path;
        };
        std::vector<PendingGltfLoad> m_pending_gltf_loads;

    };
}
