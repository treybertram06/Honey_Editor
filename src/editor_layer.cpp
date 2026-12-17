#include "editor_layer.h"
#include "editor_commands.h"
#include "editor_paths.h"
#include "editor_prefs.h"
#include "Honey/core/game_manifest.h"
#include "Honey/core/project_template.h"
#include "Honey/core/asset_paths.h"
#include "Honey/core/console_commands.h"
#include "Honey/asset/asset_registry.h"
#include "Honey/core/task_system.h"
#include "Honey/utils/path_utils.h"

#include <glm/glm/gtc/type_ptr.hpp>
#include "hnpch.h"
//#include "../assets/scripts/script_registrar.h"
#include "../Honey/vendor/imguizmo/ImGuizmo.h"
#include "imgui_internal.h"   // DockBuilder
#include "Honey/core/settings.h"
#include "../Honey/engine/src/Honey/ui/imgui_utils.h"

#include "Honey/scene/scene_serializer.h"
#include "gltf_entity_builder.h"
#include "Honey/scene/cloth_system.h"
#include "Honey/utils/platform_utils.h"

#include "Honey/math/math.h"
#include "Honey/renderer/texture_cache.h"
#include "scripting/script_loader.h"
#include "../Honey/engine/src/Honey/scripting/csharp_script_engine.h"
#include "Honey/physics/physics_engine_3d.h"

#include <cmath>
#include <glm/gtc/constants.hpp>

#include "Honey/scene/scene_manager.h"
#include "Honey/ui/game_ui.h"
#include "Honey/ui/ui_metrics.h"
#include "Honey/scripting/csharp_script_glue.h"


namespace Honey {

    EditorLayer::EditorLayer()
        : Layer("EditorLayer") {
        m_panels = {&m_scene_hierarchy_panel, &m_properties_panel, &m_content_browser_panel,
                    &m_renderer_debug_panel, &m_physics_debug_panel, &m_console_panel};
    }

    void EditorLayer::on_attach() {
        ConsoleCommands::init();
        EditorCommands::register_all(*this);

        // No saved layout yet (first launch, or config/ was wiped): build the default one.
        const char* ini = ImGui::GetIO().IniFilename;
        m_reset_layout_requested = !ini || !std::filesystem::exists(ini);

        m_icon_play         = Texture2D::create_async(EditorPaths::resource("icons/toolbar/play_button.png").string());
        m_icon_stop         = Texture2D::create_async(EditorPaths::resource("icons/toolbar/stop_button.png").string());
        m_icon_pause        = Texture2D::create_async(EditorPaths::resource("icons/toolbar/pause_button.png").string());
        m_icon_simulate     = Texture2D::create_async(EditorPaths::resource("icons/toolbar/simulate_button.png").string());

        m_icon_point_light  = VectorIcon::create(EditorPaths::resource("icons/scene/lights/lightbulb-regular-full.svg").string());
        m_icon_dir_light    = VectorIcon::create(EditorPaths::resource("icons/scene/lights/sun-regular-full.svg").string());
        m_icon_camera       = VectorIcon::create(EditorPaths::resource("icons/scene/camera/camera-regular-full.svg").string());

        m_scene_hierarchy_panel.set_notification_center(&m_notification_center);

        new_scene();
        m_editor_camera = EditorCamera(16.0f/9.0f, 45.0f, 0.1f, 1000.0f);
        m_editor_camera.set_exposure(Settings::get().renderer.editor_camera_exposure);
        m_scene_viewport_renderer.initialize();
        apply_viewport_size(m_viewport_size);

        // Startup project: --project (already applied by AssetPaths::init) -> last-opened project -> welcome.
        EditorPrefs::load();
        if (AssetPaths::has_project()) {
            if (GameManifest::load(AssetPaths::manifest_path())) {
                enter_project();
            } else {
                m_notification_center.push_toast(UI::ToastType::Error, "Couldn't open project",
                                                 "Invalid project file. See console for details.", 8.0f);
                GameManifest::unload();
                AssetPaths::close_project();
            }
        } else if (!EditorPrefs::last_project().empty()) {
            const std::filesystem::path last = EditorPrefs::last_project();
            std::error_code ec;
            if (std::filesystem::exists(last, ec))
                load_project(last);
            else
                EditorPrefs::set_last_project("");
        }
        update_window_title();

        // Last: once the socket exists, the editor is ready for commands.
        m_remote_console.start();
    }

    void EditorLayer::update_window_title() {
        std::string title = "Honey Editor";
        if (!m_project_name.empty())
            title += " - " + m_project_name;
        Application::get().get_window().set_title(title);
    }

    bool EditorLayer::load_project(const std::filesystem::path& project) {
        const std::filesystem::path previous = AssetPaths::has_project() ? AssetPaths::manifest_path() : std::filesystem::path();
        std::string error;
        if (!AssetPaths::open_project(project, error)) {
            HN_ERROR("Couldn't open project '{}': {}", project.string(), error);
            m_notification_center.push_toast(UI::ToastType::Error, "Couldn't open project", error, 8.0f);
            return false;
        }
        if (!GameManifest::load(AssetPaths::manifest_path())) {
            // Valid folder, bad manifest (parse error, missing start scene...). Put the old project back.
            HN_ERROR("Project file for '{}' is invalid; staying on the previous project", project.string());
            m_notification_center.push_toast(UI::ToastType::Error, "Couldn't open project",
                                             "Invalid project file. See console for details.", 8.0f);
            std::string ignored;
            if (!previous.empty() && AssetPaths::open_project(previous, ignored) &&
                GameManifest::load(AssetPaths::manifest_path())) {
                // Previous project (and its settings) restored. enter_project isn't re-run, so the asset
                // registry still holds the previous project's scan, which is what we want.
            } else {
                close_project();
            }
            return false;
        }
        enter_project();
        return true;
    }

    // The editor-side half of opening a project; assumes AssetPaths and GameManifest already point at it.
    void EditorLayer::enter_project() {
        if (m_scene_state != SceneState::edit)
            on_scene_stop();
        m_pending_gltf_loads.clear();
        m_scene_hierarchy_panel.set_selected_entity({});

        const GameManifest* manifest = GameManifest::get();
        m_project_name = manifest ? manifest->name : std::string();
        if (m_project_name.empty())
            m_project_name = AssetPaths::project_root().filename().string();

        // Before scripts and the start scene, so anything they load can already be looked up by handle.
        AssetRegistry::rebuild(AssetPaths::asset_root(), AssetRegistry::ScanMode::create_missing);

        // Scripts: point the script engine at this project and rebuild if its dll is missing/stale
        // (older than its sources or than HoneyEngine.dll, which is what causes MissingMethodException).
        // The build runs in the background: the start scene below opens against the old dll (or none) and
        // the scripts are reloaded when it finishes.
        CSharpScriptEngine::on_project_changed();
        if (CSharpScriptEngine::scripts_are_stale())
            build_scripts_async();

        new_scene();
        if (manifest && !manifest->start_scene.empty()) {
            const std::filesystem::path start = AssetPaths::resolve(manifest->start_scene);
            if (!start.empty())
                open_scene(start);
        }

        const std::string manifest_path = AssetPaths::manifest_path().string();
        EditorPrefs::add_recent(manifest_path);
        EditorPrefs::set_last_project(manifest_path);
        update_window_title();
        HN_INFO("Opened project '{}'", m_project_name);
    }

    void EditorLayer::close_project() {
        if (m_scene_state != SceneState::edit)
            on_scene_stop();
        m_pending_gltf_loads.clear();
        m_scene_hierarchy_panel.set_selected_entity({});
        AssetRegistry::clear();
        GameManifest::unload();
        AssetPaths::close_project();
        CSharpScriptEngine::on_project_changed();
        m_project_name.clear();
        new_scene();
        EditorPrefs::set_last_project("");
        update_window_title();
    }

    void EditorLayer::open_project(const std::filesystem::path& project) {
        request_project_switch([this, project]() { load_project(project); });
    }

    void EditorLayer::open_project_dialog() {
        const std::string path = FileDialogs::open_file("Honey Project (*.honeyproj)\0*.honeyproj\0");
        if (!path.empty())
            open_project(path);
    }

    // Project switches replace the scene, so unsaved edits get a confirmation. The action itself runs at
    // the top of the next on_update (not mid-ImGui-frame) so no panel sees half-switched state.
    void EditorLayer::request_project_switch(std::function<void()> action) {
        // A guarded job (a script build) belongs to the current project; it must finish first.
        if (refuse_while_guarded("Switching projects"))
            return;
        // The confirm dialog below can stay open while a job starts, so check again when the switch runs.
        action = [this, action = std::move(action)]() {
            if (!refuse_while_guarded("Switching projects"))
                action();
        };

        const bool scene_dirty    = has_scene_changed();
        const bool settings_dirty = AssetPaths::has_project() && Settings::project_dirty();
        if (scene_dirty || settings_dirty) {
            const std::string what = scene_dirty && settings_dirty ? "the current scene and project settings"
                                   : scene_dirty                   ? "the current scene"
                                                                   : "project settings";
            m_notification_center.open_confirm("switch_project",
                "Switch project?",
                "You have unsaved changes in " + what + ". Switching projects will discard them.",
                true,
                [this, action]() { m_deferred_action = action; },
                nullptr,
                "Discard and Continue",
                "Cancel");
        } else {
            m_deferred_action = std::move(action);
        }
    }

    void EditorLayer::run_guarded_job(std::string label, std::function<void()> work, std::function<void()> on_done) {
        m_guarded_jobs.push_back(label);
        TaskSystem::run_background(std::move(work), [this, label = std::move(label), on_done = std::move(on_done)]() {
            // Lift the guard first, so on_done may start another guarded job.
            if (auto it = std::ranges::find(m_guarded_jobs, label); it != m_guarded_jobs.end())
                m_guarded_jobs.erase(it);
            if (on_done)
                on_done();
        });
    }

    bool EditorLayer::refuse_while_guarded(const std::string& action) {
        if (!is_guarded_job_running())
            return false;
        m_notification_center.push_toast(UI::ToastType::Warning, action + " is unavailable",
                                         "Wait for: " + guarded_job_label());
        return true;
    }

    void EditorLayer::build_scripts_async() {
        if (refuse_while_guarded("Building scripts"))
            return;

        // Read on the main thread; the job gets copies.
        const std::filesystem::path scripts_dir = AssetPaths::scripts_dir();
        const std::filesystem::path engine_dll  = AssetPaths::engine_assembly_path();
        // Written by the job, read by on_done; on_done runs only after the job has finished.
        Ref<bool> ok = CreateRef<bool>(false);

        m_notification_center.push_toast(UI::ToastType::Info, "Building scripts", "Compiling " + m_project_name + " scripts...");
        run_guarded_job("Building scripts",
            [scripts_dir, engine_dll, ok]() { *ok = CSharpScriptEngine::build_scripts(scripts_dir, engine_dll); },
            [this, ok]() {
                if (!*ok) {
                    m_notification_center.push_toast(UI::ToastType::Error, "C# Build Failed",
                                                     "dotnet build failed. See console for details.", 8.0f);
                    return;
                }
                CSharpScriptEngine::reload_scripts();
                m_notification_center.push_toast(UI::ToastType::Success, "C# Scripts Built", "Scripts compiled and reloaded.");
            });
    }

    void EditorLayer::draw_welcome_window() {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(UI::em(23.5f), 0.0f), UI::em(35.5f, 29.0f));
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse |
                                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoSavedSettings;
        if (!ImGui::Begin("Welcome to Honey", nullptr, flags)) {
            ImGui::End();
            return;
        }

        ImGui::TextUnformatted("Open a project to start editing.");
        ImGui::Spacing();
        if (ImGui::Button("Open Project...", ImVec2(UI::metric(UI::Metric::button_width_wide), 0.0f)))
            open_project_dialog();
        ImGui::SameLine();
        if (ImGui::Button("New Project...", ImVec2(UI::metric(UI::Metric::button_width_wide), 0.0f)))
            m_new_project_open = true;

        const auto& recent = EditorPrefs::recent_projects();
        if (!recent.empty()) {
            ImGui::Spacing();
            ImGui::SeparatorText("Recent");
            std::string to_remove;
            for (const std::string& file : recent) {
                const std::filesystem::path p(file);
                std::error_code ec;
                const bool exists = std::filesystem::exists(p, ec);
                const std::string label = p.stem().string() + "##" + file;
                ImGui::BeginDisabled(!exists);
                if (ImGui::Selectable(label.c_str()))
                    open_project(p);
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s%s", file.c_str(), exists ? "" : "\n(missing - right-click to remove)");
                if (ImGui::BeginPopupContextItem()) {
                    if (ImGui::MenuItem("Remove from list"))
                        to_remove = file;
                    ImGui::EndPopup();
                }
            }
            if (!to_remove.empty())
                EditorPrefs::remove_recent(to_remove);
        }
        ImGui::End();
    }

    void EditorLayer::draw_new_project_popup() {
        if (m_new_project_open) {
            m_new_project_open = false;
            m_new_project_error.clear();
            m_new_project_name[0] = '\0';
            if (m_new_project_location[0] == '\0') {
                // Default location: beside the most recent project, else the home directory.
                std::filesystem::path location;
                if (!EditorPrefs::recent_projects().empty())
                    location = std::filesystem::path(EditorPrefs::recent_projects().front()).parent_path().parent_path();
                else if (const char* home = std::getenv("HOME"))
                    location = home;
                else if (const char* profile = std::getenv("USERPROFILE"))
                    location = profile;
                std::snprintf(m_new_project_location, sizeof(m_new_project_location), "%s", location.string().c_str());
            }
            ImGui::OpenPopup("New Project");
        }

        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal("New Project", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            return;

        ImGui::SetNextItemWidth(UI::metric(UI::Metric::field_width));
        ImGui::InputText("Name", m_new_project_name, sizeof(m_new_project_name));
        ImGui::SetNextItemWidth(UI::metric(UI::Metric::field_width) - ImGui::GetFrameHeight() * 2.0f);
        ImGui::InputText("##Location", m_new_project_location, sizeof(m_new_project_location), ImGuiInputTextFlags_ReadOnly);
        ImGui::SameLine();
        if (ImGui::Button("Browse...")) {
            const std::string folder = FileDialogs::open_folder();
            if (!folder.empty())
                std::snprintf(m_new_project_location, sizeof(m_new_project_location), "%s", folder.c_str());
        }
        ImGui::SameLine();
        ImGui::TextUnformatted("Location");
        ImGui::TextDisabled("A folder named after the project is created inside Location.");

        std::string name_problem;
        const bool name_ok = ProjectTemplate::is_valid_name(m_new_project_name, name_problem);
        if (m_new_project_name[0] != '\0' && !name_ok)
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", name_problem.c_str());
        if (!m_new_project_error.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", m_new_project_error.c_str());

        ImGui::Spacing();
        ImGui::BeginDisabled(!name_ok || m_new_project_location[0] == '\0');
        if (ImGui::Button("Create", ImVec2(UI::metric(UI::Metric::button_width), 0.0f))) {
            std::string error;
            auto file = ProjectTemplate::create(m_new_project_location, m_new_project_name, error);
            if (file) {
                ImGui::CloseCurrentPopup();
                open_project(*file);
            } else {
                m_new_project_error = error;
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(UI::metric(UI::Metric::button_width), 0.0f)))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    bool EditorLayer::update_scene_for_current_state(Timestep ts) {
        HN_PROFILE_FUNCTION();
        if (CSharpScriptEngine::s_quit_requested) {
            CSharpScriptEngine::s_quit_requested = false;
            if (m_scene_state == SceneState::play || m_scene_state == SceneState::simulate)
                on_scene_stop();
        }

        switch (m_scene_state) {
        case SceneState::edit:
            {
                if (m_viewport_focused)
                    m_editor_camera.on_update(ts);

                m_active_scene->on_update_editor(ts, m_editor_camera);
                return true;
            }
        case SceneState::play:
            {
                m_gizmo_type = -1;
                m_active_scene->on_update_runtime(ts, paused);

                if (SceneManager::has_pending()) {
                    m_active_scene = SceneManager::perform_pending_load(m_active_scene,
                        m_viewport_size.x, m_viewport_size.y);
                    m_scene_hierarchy_panel.set_context(m_active_scene);
                    m_scene_hierarchy_panel.set_selected_entity({});
                    Application::get().get_window().set_cursor_captured(false);
                }

                return m_active_scene->get_primary_camera().is_valid();
            }
        case SceneState::simulate:
            {
                m_gizmo_type = -1;

                if (m_viewport_focused)
                    m_editor_camera.on_update(ts);

                m_active_scene->on_update_simulation(ts, m_editor_camera, paused);
                return true;
            }
        default:
            return false;
        }
    }

    SceneViewportRenderContext EditorLayer::build_scene_viewport_render_context(Timestep ts) {
        SceneViewportRenderContext context{};
        context.scene = m_active_scene.get();
        context.timestep = ts;
        if (!m_skip_overlays_this_frame)
            context.post_scene_overlay_render = [this]() { on_overlay_render(); };

        if (m_scene_state == SceneState::play) {
            if (m_active_scene)
                fill_runtime_camera(context, *m_active_scene, ts);
            return context;
        }

        context.view = m_editor_camera.get_view_matrix();
        context.projection = m_editor_camera.get_projection_matrix();
        context.camera_position = m_editor_camera.get_position();
        context.camera_exposure = m_editor_camera.get_exposure();
        return context;
    }





    void EditorLayer::on_detach() {
        HN_CORE_INFO("EditorLayer Detached");

        ConsoleCommands::shutdown();
        m_remote_console.stop(); // after shutdown(), so its "Cancelled" replies still go out

        auto& app = Application::get();
        auto& window = app.get_window();
        auto* ctx = window.get_context();
        if (ctx)
            ctx->wait_idle();

        m_scene_viewport_renderer.shutdown();
        m_active_scene.reset();
        m_icon_play.reset();
        m_icon_stop.reset();
    }

    void EditorLayer::on_update(Timestep ts) {
        HN_PROFILE_FUNCTION();

        // First, while last frame's viewport image and editor state are still untouched.
        ConsoleCommands::pump();

        if (m_deferred_action) {
            auto action = std::move(m_deferred_action);
            m_deferred_action = nullptr;
            action();
        }

        // Poll pending async glTF loads and spawn entities when ready.
        {
            HN_PROFILE_SCOPE("PollPendingGltfLoads");
            for (auto it = m_pending_gltf_loads.begin(); it != m_pending_gltf_loads.end(); ) {
                if (it->handle->done.load(std::memory_order_acquire)) {
                    if (!it->handle->failed.load(std::memory_order_acquire)) {
                        Entity spawned = spawn_gltf_scene_tree(*m_active_scene, it->handle->tree, it->source_path);
                        m_scene_hierarchy_panel.set_selected_entity(spawned);
                    } else {
                        HN_WARN("Async glTF load failed: {}", it->source_path.string());
                    }
                    it = m_pending_gltf_loads.erase(it);
                } else {
                    ++it;
                }
            }
        }

        // Apply any viewport resize that was detected in a previous frame's on_imgui_render, but
        // only once the drag is released and the size has settled (see m_viewport_resize_pending).
        // Done here, before any frame graph recording, so that old framebuffer Vulkan objects
        // are retired before the CB records any render passes against them.
        if (m_viewport_resize_pending)
            m_viewport_resize_settle += ts.get_seconds();

        const bool resize_settled = m_viewport_resize_settle >= k_viewport_resize_settle_seconds &&
                                    !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (m_viewport_resize_pending && resize_settled &&
            m_pending_viewport_size.x >= 1.0f && m_pending_viewport_size.y >= 1.0f) {
            apply_viewport_size(m_pending_viewport_size);
        }

        m_frame_time = ts.get_millis();
        m_framerate_counter.update(ts);
        m_framerate = m_framerate_counter.get_smoothed_fps();

        if (m_active_scene && m_active_scene->get_cloth_system())
            m_active_scene->get_cloth_system()->set_frame_dt(ts.get_seconds());

        const bool should_render_scene = update_scene_for_current_state(ts);

        RenderCommand::clear();

        SceneViewportRenderSettings viewport_settings{};
        viewport_settings.renderer_type = Settings::get().renderer.renderer_type;
        viewport_settings.geometry_path = Settings::get().renderer.geometry_path;
        viewport_settings.collect_frame_graph_timings = m_collect_frame_graph_timings;
        viewport_settings.log_frame_graph_pass_timings = m_log_frame_graph_pass_timings;
        viewport_settings.debug_pick_enabled = false;
        m_scene_viewport_renderer.set_settings(viewport_settings);

        if (should_render_scene)
            m_scene_viewport_renderer.render(build_scene_viewport_render_context(ts));
        m_skip_overlays_this_frame = false;
    }

    void EditorLayer::on_imgui_render() {
        HN_PROFILE_FUNCTION();

        if (m_quit_requested) {
            if (has_scene_changed()) {
                m_notification_center.open_confirm("quit_editor",
                    "Quit Honey Editor?",
                    "You have unsaved changes. Are you sure you want to quit without saving?",
                    true,
                    []() { Application::quit(); },
                    [this]() { m_quit_requested = false; },
                    "Quit without saving",
                    "Cancel"
                );
            } else {
                Application::quit();
            }
            m_quit_requested = false;
        }

        // The menu bar takes a strip off the top of the window and the dockspace fills what's left, so it's
        // submitted first. Before the min-width override too, so its dropdowns don't inherit it.
        draw_menu_bar();

        ImGuiStyle& style = ImGui::GetStyle();
        float min_window_size = style.WindowMinSize.x;
        style.WindowMinSize.x = UI::em(k_dock_min_width_em);

        const ImGuiID dockspace_id = ImGui::GetID("EditorDockSpace");
        if (m_reset_layout_requested) {
            build_default_layout(dockspace_id);
            m_reset_layout_requested = false;
        }
        ImGui::DockSpaceOverViewport(dockspace_id, ImGui::GetMainViewport());

        style.WindowMinSize.x = min_window_size;

        if (m_viewport_maximized) {
            m_viewport_panel.on_imgui_render(*this);
            draw_ui_toolbar();
        } else {
            for (EditorPanel* panel : m_panels)
                if (panel->open())
                    panel->on_imgui_render(*this);
            m_viewport_panel.on_imgui_render(*this);
            draw_ui_toolbar();
        }

        // Game UI (script OnGUI) over the scene image, only while playing. After the panels so its
        // windows are submitted last. Windows not submitted (Stop, hidden viewport) simply disappear.
        if (m_scene_state == SceneState::play && m_active_scene && m_viewport_visible) {
            const glm::vec2 origin = { m_viewport_img_min.x, m_viewport_img_min.y };
            const glm::vec2 size   = { m_viewport_img_max.x - m_viewport_img_min.x,
                                       m_viewport_img_max.y - m_viewport_img_min.y };
            if (size.x > 1.0f && size.y > 1.0f) {
                GameUI::begin_frame(origin, size);
                m_active_scene->on_gui();
                GameUI::end_frame();
            }
        }

        if (!has_project())
            draw_welcome_window();
        draw_new_project_popup();

        m_notification_center.render(ImGui::GetIO().DeltaTime);
        if (m_show_notification_history)
            m_notification_center.show_history_window(&m_show_notification_history);
    }

    void EditorLayer::draw_ui_toolbar() {
        float size = UI::metric(UI::Metric::toolbar_button);
        const float pad_y = UI::dp(3.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, pad_y));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(0, 0));

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        auto& colors = ImGui::GetStyle().Colors;
        auto& button_hovered = colors[ImGuiCol_ButtonHovered];
        auto& button_active = colors[ImGuiCol_ButtonActive];
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(button_hovered.x, button_hovered.y, button_hovered.z, 0.5f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(button_active.x, button_active.y, button_active.z, 0.5f));

        // Docked window; the icon size comes from the UI scale, not from the dock node's height.
        ImGui::Begin("##toolbar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        size = std::max(1.0f, std::min(size, ImGui::GetContentRegionAvail().y));   // shrink to fit a short dock node, never clip

        const Ref<Texture2D> play_stop_icon = m_scene_state == SceneState::edit ? m_icon_play : m_icon_stop;
        const Ref<Texture2D> pause_icon = paused ? m_icon_play : m_icon_pause;
        bool in_play = (m_scene_state == SceneState::play || m_scene_state == SceneState::simulate);

        // Center all 3 buttons as a group
        ImGui::SetCursorPosX((ImGui::GetWindowContentRegionMax().x * 0.5f) - (size * 1.5f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));

        // Starting play/simulate waits for guarded jobs (a script build would reload under it); stopping never does.
        const bool start_blocked = m_scene_state == SceneState::edit && is_guarded_job_running();
        const std::string waiting = start_blocked ? " (waiting for: " + guarded_job_label() + ")" : std::string();

        // Play / Stop (needs a project: scripts, assets and the start scene all come from it)
        ImGui::BeginDisabled(!has_project());
        ImGui::BeginDisabled(start_blocked);
        if (UI::ImageButton("play_stop_button", play_stop_icon->get_imgui_texture_id(), ImVec2(size, size))) {
            if (m_scene_state == SceneState::edit)
                on_scene_play();
            else
                on_scene_stop();
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", m_scene_state == SceneState::edit ? ("Play" + waiting).c_str() : "Stop");

        // Pause / Resume
        ImGui::SameLine();
        ImGui::BeginDisabled(!in_play);
        if (UI::ImageButton("pause_button", pause_icon->get_imgui_texture_id(), ImVec2(size, size)))
            paused = !paused;
        ImGui::EndDisabled();
        ImGui::SetItemTooltip(paused ? "Resume" : "Pause");

        // Simulate
        ImGui::SameLine();
        ImGui::BeginDisabled(start_blocked);
        if (UI::ImageButton("simulate_button", m_icon_simulate->get_imgui_texture_id(), ImVec2(size, size))) {
            if (m_scene_state == SceneState::edit)
                on_scene_simulate();
            else if (m_scene_state == SceneState::simulate)
                on_scene_stop();
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", m_scene_state == SceneState::simulate ? "Stop Simulation" : ("Simulate" + waiting).c_str());
        ImGui::EndDisabled();

        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(3);
        ImGui::End();
    }

    void EditorLayer::build_default_layout(ImGuiID dockspace_id) {
        HN_PROFILE_FUNCTION();

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::DockBuilderRemoveNode(dockspace_id);
        ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockspace_id, viewport->WorkSize);

        // Columns first, then split each column. Ratios are of the node being split. Side columns get 20% of
        // the width but never less than the dock minimum width, or the first resize would snap them to it.
        const float total_width = std::max(1.0f, viewport->WorkSize.x);
        const float side_width = std::min(std::max(total_width * 0.20f, UI::em(k_dock_min_width_em)), total_width * 0.35f);
        ImGuiID left, centre, right, left_bottom, right_bottom, bottom, toolbar;
        ImGui::DockBuilderSplitNode(dockspace_id, ImGuiDir_Left, side_width / total_width, &left, &centre);
        ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, side_width / (total_width - side_width), &right, &centre);
        ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.50f, &left_bottom, &left);
        ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.50f, &right_bottom, &right);
        ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, 0.30f, &bottom, &centre);

        // Toolbar strip above the viewport, just tall enough for its buttons at the current scale.
        const float toolbar_height = UI::metric(UI::Metric::toolbar_button) + UI::dp(3.0f) * 2.0f;
        const float centre_height = std::max(1.0f, viewport->WorkSize.y * 0.70f);
        ImGui::DockBuilderSplitNode(centre, ImGuiDir_Up, std::min(0.5f, toolbar_height / centre_height), &toolbar, &centre);
        if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(toolbar))
            node->LocalFlags |= ImGuiDockNodeFlags_HiddenTabBar;

        ImGui::DockBuilderDockWindow(m_scene_hierarchy_panel.name(), left);
        ImGui::DockBuilderDockWindow(m_properties_panel.name(), left_bottom);
        ImGui::DockBuilderDockWindow(m_renderer_debug_panel.name(), right);
        ImGui::DockBuilderDockWindow(m_physics_debug_panel.name(), right_bottom);
        ImGui::DockBuilderDockWindow(m_content_browser_panel.name(), bottom);
        ImGui::DockBuilderDockWindow(m_console_panel.name(), bottom);
        ImGui::DockBuilderDockWindow("##toolbar", toolbar);
        ImGui::DockBuilderDockWindow("Viewport", centre);
        ImGui::DockBuilderFinish(dockspace_id);
    }

    void EditorLayer::draw_menu_bar() {
        if (ImGui::BeginMainMenuBar()) {
            if (ImGui::BeginMenu("File")) {
                if (ImGui::MenuItem("Open Project..."))
                    open_project_dialog();
                if (ImGui::MenuItem("New Project..."))
                    m_new_project_open = true;
                if (ImGui::BeginMenu("Recent Projects", !EditorPrefs::recent_projects().empty())) {
                    std::string to_open;
                    for (const std::string& file : EditorPrefs::recent_projects()) {
                        const std::filesystem::path p(file);
                        if (ImGui::MenuItem((p.stem().string() + "##" + file).c_str()))
                            to_open = file;
                    }
                    if (!to_open.empty())
                        open_project(to_open);
                    ImGui::EndMenu();
                }
                if (ImGui::MenuItem("Close Project", nullptr, false, has_project()))
                    request_project_switch([this]() { close_project(); });
                ImGui::Separator();

                ImGui::BeginDisabled(!has_project());
                if (ImGui::MenuItem("New", "Ctrl+N")) {
                    if (has_scene_changed()) {
                        m_notification_center.open_confirm("new_scene",
                            "Create new scene?",
                            "This will discard all changes to the current scene and create a new one.",
                            true,
                            [this]() {
                                new_scene();
                                m_notification_center.push_toast(UI::ToastType::Success, "New Scene", "Created new scene and saved previous.");
                            },
                            nullptr,
                            "Discard and Continue",
                            "Cancel"
                        );
                    } else {
                        new_scene();
                        m_notification_center.push_toast(UI::ToastType::Success, "New Scene", "Created new scene.");
                    }
                }
                if (ImGui::MenuItem("Open...", "Ctrl+O")) {
                    open_scene();
                }
                if (ImGui::MenuItem("Save", "Ctrl+S")) {
                    save_current_scene();
                }
                if (ImGui::MenuItem("Save As...", "Ctrl+Shift+S")) {
                    save_scene_as();
                }
                ImGui::EndDisabled();
                ImGui::Separator();
                if (ImGui::MenuItem("Exit")) {
                    m_quit_requested = true;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Edit")) {
                if (ImGui::MenuItem("Undo", "Ctrl+Z")) {
                    // Action for Undo
                }
                if (ImGui::MenuItem("Redo", "Ctrl+Y")) {
                    // Action for Redo
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Cut", "Ctrl+X")) {
                    // Action for Cut
                }
                if (ImGui::MenuItem("Copy", "Ctrl+C")) {
                    // Action for Copy
                }
                if (ImGui::MenuItem("Paste", "Ctrl+V")) {
                    // Action for Paste
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("View")) {
                const char* min_max_viewport_label = m_viewport_maximized ? "Restore Viewport" : "Maximize Viewport";
                if (ImGui::MenuItem(min_max_viewport_label, "Shift+Space")) {
                    m_viewport_maximized = !m_viewport_maximized;
                }
                if (ImGui::MenuItem("Capture Viewport", "Ctrl+P"))
                    capture_viewport();
                if (ImGui::MenuItem("Open Captures Folder"))
                    open_captures_folder();
                ImGui::Separator();
                for (EditorPanel* panel : m_panels)
                    ImGui::MenuItem(panel->name(), nullptr, &panel->open());
                ImGui::MenuItem("Notifications", nullptr, &m_show_notification_history);
                if (ImGui::MenuItem("Reset Layout")) {
                    for (EditorPanel* panel : m_panels)
                        panel->open() = true;
                    m_viewport_maximized = false;
                    m_reset_layout_requested = true;
                }
                if (ImGui::MenuItem("Reset View")) {
                    // Reset camera or scene view
                }
                if (ImGui::BeginMenu("Set Theme")) {
                    auto* imgui_layer = Application::get().get_imgui_layer();
                    UITheme current_theme = imgui_layer->get_current_theme();

                    for (int i = 0; i < 7; ++i) {
                        UITheme theme = static_cast<UITheme>(i);
                        bool is_selected = (current_theme == theme);

                        if (ImGui::MenuItem(imgui_layer->get_theme_name(theme), nullptr, is_selected)) {
                            imgui_layer->set_theme(theme);
                        }
                    }
                    ImGui::EndMenu();
                }


                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Preferences")) {
                if (ImGui::MenuItem("Save user settings")) {
                    Settings::save_user(AssetPaths::settings_path());
                }
                // Explicit only (never on exit): the .honeyproj lives in the game's repo.
                if (ImGui::MenuItem("Save project settings", nullptr, false, AssetPaths::has_project())) {
                    if (Settings::save_project(AssetPaths::manifest_path()))
                        m_notification_center.push_toast(UI::ToastType::Success, "Project settings saved", m_project_name);
                    else
                        m_notification_center.push_toast(UI::ToastType::Error, "Couldn't save project settings",
                                                         "See console for details.", 8.0f);
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Scripts")) {
                if (ImGui::MenuItem("Build Native Scripts")) {
                    ScriptLoader::get().unload_library();

                    int result = std::system("cmake --build . --target HoneyScripts");
                    if (result == 0) {
                        HN_CORE_INFO("Scripts built successfully, reloading...");
                        m_notification_center.push_toast(UI::ToastType::Success, "Scripts Built", "HoneyScripts built and reloaded successfully.");
                        //print current working directory
                        std::filesystem::path current_path = std::filesystem::current_path();
                        HN_CORE_INFO("Current working directory: {0}", current_path.string());
                        ScriptLoader::get().reload_library(AssetPaths::resolve("scripts/libHoneyScripts.so").string());
                    } else {
                        HN_CORE_ERROR("Script build failed with code: {0}", result);
                        m_notification_center.push_toast(UI::ToastType::Error, "Build Failed", "HoneyScripts build failed. See console for details.");
                    }
                }
                if (ImGui::MenuItem("Reload Native Scripts")) {
                    ScriptLoader::get().reload_library(AssetPaths::resolve("scripts/libHoneyScripts.so").string());
                    m_notification_center.push_toast(UI::ToastType::Info, "Scripts Reloaded", "HoneyScripts reloaded.");
                }

                ImGui::Separator();

                if (ImGui::MenuItem("Build & Reload C# Scripts", "Ctrl+Shift+B", false, !is_guarded_job_running()))
                    build_scripts_async();

                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Debug Shortcuts")) {
                if (ImGui::MenuItem("Dump Compiled Frame Graph")) {
                    if (m_scene_viewport_renderer.get_output_framebuffer()) {
                        m_scene_viewport_renderer.log_debug_dump("Editor Frame Graph");
                    } else {
                        HN_CORE_WARN("No compiled editor frame graph to dump.");
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndMainMenuBar();
        }
    }

    void EditorLayer::on_event(Event &event) {
        EventDispatcher dispatcher(event);

        dispatcher.dispatch<MouseScrolledEvent>([this](MouseScrolledEvent& e) {
                if (m_scene_state == SceneState::edit && m_viewport_hovered) {
                    m_editor_camera.on_event(e);
                    return true; // consume scroll so editor camera is the only receiver here
                }
                return false;
            });

        dispatcher.dispatch<KeyPressedEvent>(HN_BIND_EVENT_FN(EditorLayer::on_key_pressed));
        dispatcher.dispatch<MouseButtonPressedEvent>(HN_BIND_EVENT_FN(EditorLayer::on_mouse_button_pressed));
        dispatcher.dispatch<WindowCloseEvent>([this](WindowCloseEvent& e) {
            if (has_scene_changed()) {
                m_quit_requested = true;
                return true; // consume event
            }
            return false;
        });
    }

    bool EditorLayer::on_key_pressed(KeyPressedEvent& e) {
        if (e.get_repeat_count() > 0)
            return false;

        bool control = Input::is_key_pressed(KeyCode::LeftControl) || Input::is_key_pressed(KeyCode::RightControl);
        bool shift = Input::is_key_pressed(KeyCode::LeftShift) || Input::is_key_pressed(KeyCode::RightShift);
        bool alt = Input::is_key_pressed(KeyCode::LeftAlt) || Input::is_key_pressed(KeyCode::RightAlt);
        bool super = Input::is_key_pressed(KeyCode::LeftSuper) || Input::is_key_pressed(KeyCode::RightSuper);

        bool handled = false;

        switch (e.get_key_code()) {

        case KeyCode::Escape:
            if (m_scene_state == SceneState::play) {
                Application::get().get_window().set_cursor_captured(false);
                handled = true;
            }
            break;

        case KeyCode::Space:
            if (shift) {
                m_viewport_maximized = !m_viewport_maximized;
                handled = true;
            }
            break;

        case KeyCode::B:
            if (control && shift) {
                build_scripts_async();
                handled = true;
            }
            break;

        case KeyCode::P:
            if (control) { capture_viewport(); handled = true; }
            break;

            //scene file shortcuts
        case KeyCode::S:
            if (control && shift) { save_scene_as(); handled = true; }
            else if (control) { save_current_scene(); handled = true; }
            break;

        case KeyCode::O:
            if (control) { open_scene(); handled = true; }
            break;

        case KeyCode::N:
            if (control) {
                if (has_scene_changed()) {
                    m_notification_center.open_confirm("new_scene",
                            "Create new scene?",
                            "This will discard all changes to the current scene and create a new one.",
                            true,
                            [this]() {
                                new_scene();
                                m_notification_center.push_toast(UI::ToastType::Success, "New Scene", "Created new scene and saved previous.");
                            },
                            nullptr,
                            "Discard and Continue",
                            "Cancel"
                        );
                } else {
                    new_scene();
                    m_notification_center.push_toast(UI::ToastType::Success, "New Scene", "Created new scene.");
                }
                handled = true;
            }
            break;

        // gizmo selectors
        case KeyCode::Q:
            m_gizmo_type = -1;
            break;

        case KeyCode::W:
            m_gizmo_type = ImGuizmo::OPERATION::TRANSLATE;
            break;

        case KeyCode::E:
            m_gizmo_type = ImGuizmo::OPERATION::ROTATE;
            break;

        case KeyCode::R:
            m_gizmo_type = ImGuizmo::OPERATION::SCALE;
            break;


        //Scene commands
        case KeyCode::D:
            if (control) { on_duplicate_entity(); handled = true; }
            break;

        case KeyCode::Delete:
            {
                if (m_content_browser_panel.is_focused())
                    break;   // the browser's own Delete (asset) shortcut
                Entity selected = m_scene_hierarchy_panel.get_selected_entity();
                if (selected.is_valid()) {
                    m_scene_hierarchy_panel.delete_entity(selected);
                    handled = true;
                }
            }
             break;

        default:
            break;
        }

        return handled;
    }

    Entity EditorLayer::pick_entity_at_mouse() const {
        if (!m_active_scene)
            return Entity{};

        const float imgW = m_viewport_img_max.x - m_viewport_img_min.x;
        const float imgH = m_viewport_img_max.y - m_viewport_img_min.y;

        if (imgW <= 1.0f || imgH <= 1.0f)
            return Entity{};

        const ImVec2 mouse = ImGui::GetMousePos();
        const float localX = mouse.x - m_viewport_img_min.x;
        const float localY = mouse.y - m_viewport_img_min.y;

        if (localX < 0.0f || localY < 0.0f || localX >= imgW || localY >= imgH)
            return Entity{};

        const float sx = (imgW > 0.0f) ? (m_viewport_size.x / imgW) : 1.0f;
        const float sy = (imgH > 0.0f) ? (m_viewport_size.y / imgH) : 1.0f;

        const int mouse_x = (int)std::floor(localX * sx + 0.0001f);
        const int mouse_y = (int)std::floor((imgH - localY) * sy + 0.0001f);

        if (mouse_x < 0 || mouse_y < 0 ||
            mouse_x >= (int)m_viewport_size.x || mouse_y >= (int)m_viewport_size.y)
            return Entity{};

        return m_scene_viewport_renderer.pick_entity(
            static_cast<uint32_t>(mouse_x),
            static_cast<uint32_t>(mouse_y),
            m_active_scene.get());
    }

    bool EditorLayer::on_mouse_button_pressed(MouseButtonPressedEvent& e) {
        if (e.get_mouse_button() == MouseButton::Left) {

            // No mouse picking while playing; cursor locking is up to scripts (Cursor.Locked).
            if (m_scene_state == SceneState::play)
                return false;

            if (can_mousepick()) {
                // Click should be authoritative: pick right now.
                Entity clicked = pick_entity_at_mouse();
                m_scene_hierarchy_panel.set_selected_entity(clicked);
            }

        }
        return false;
    }

    void EditorLayer::on_overlay_render() {

#if HN_RENDERER_2D_ENABLED
        if (m_scene_state == SceneState::play) {
            Entity camera_entity = m_active_scene->get_primary_camera();
            if (!camera_entity.is_valid())
                return;
            Renderer2D::begin_scene(*camera_entity.get_component<CameraComponent>().camera, camera_entity.get_component<TransformComponent>().get_transform());
        } else {
            Renderer2D::begin_scene(m_editor_camera);
        }

        if (m_show_physics_colliders) {
            { // Box colliders
                auto view = m_active_scene->get_all_entities_with<TransformComponent, BoxCollider2DComponent>();
                for (auto entity : view) {
                    auto [tc, bc2d] = view.get<TransformComponent, BoxCollider2DComponent>(entity);

                    Entity e{ entity, m_active_scene.get() };

                    glm::mat4 transform =
                        e.get_world_transform() *
                        glm::translate(glm::mat4(1.0f), glm::vec3(bc2d.offset, 0.001f)) *
                        glm::scale(glm::mat4(1.0f),
                            glm::vec3(bc2d.size * 2.0f, 1.0f));

                    Renderer2D::draw_rect(transform, glm::vec4(0, 1, 0, 1));
                }
            }
            { // Circle colliders
                auto view = m_active_scene->get_all_entities_with<TransformComponent, CircleCollider2DComponent>();
                for (auto entity : view) {
                    auto [tc, cc2d] = view.get<TransformComponent, CircleCollider2DComponent>(entity);

                    Entity e{ entity, m_active_scene.get() };

                    glm::mat4 transform =
                        e.get_world_transform() *
                        glm::translate(glm::mat4(1.0f), glm::vec3(cc2d.offset, 0.001f)) *
                        glm::scale(glm::mat4(1.0f),
                            glm::vec3(cc2d.radius * 2.0f));

                    Renderer2D::draw_circle(transform, glm::vec4(0, 1, 0, 1), 0.05f);
                }
            }
        }

        Renderer2D::end_scene();
#endif

        // 3D physics debug shapes
        if (Settings::get().physics.show_jolt_debug_draw) {
            glm::mat4 view_proj = m_editor_camera.get_view_projection_matrix();
            if (m_scene_state == SceneState::play || m_scene_state == SceneState::pause) {
                Entity cam = m_active_scene->get_primary_camera();
                if (cam.is_valid()) {
                    auto& cc = cam.get_component<CameraComponent>();
                    auto& tc = cam.get_component<TransformComponent>();
                    view_proj = cc.camera->get_projection_matrix() * glm::inverse(tc.get_transform());
                }
            }
            DebugRenderer3D::begin_scene(view_proj);

            const bool physics_running = (m_scene_state == SceneState::play
                                       || m_scene_state == SceneState::pause
                                       || m_scene_state == SceneState::simulate);
            if (physics_running) {
                PhysicsEngine3D::get().draw_debug();
            } else {
                // Edit mode: draw collider shapes directly from component data
                static const glm::vec4 k_collider_color = { 0.0f, 1.0f, 0.0f, 1.0f };

                { // Box colliders
                    auto view = m_active_scene->get_all_entities_with<TransformComponent, BoxCollider3DComponent>();
                    for (auto e : view) {
                        auto [tc, bc] = view.get<TransformComponent, BoxCollider3DComponent>(e);
                        glm::quat rot = glm::quat(tc.rotation);
                        glm::vec3 half = bc.half_size * tc.scale;
                        DebugRenderer3D::draw_wire_box(tc.translation, half, rot, k_collider_color);
                    }
                }
                { // Sphere colliders
                    auto view = m_active_scene->get_all_entities_with<TransformComponent, SphereCollider3DComponent>();
                    for (auto e : view) {
                        auto [tc, sc] = view.get<TransformComponent, SphereCollider3DComponent>(e);
                        float r = sc.radius * glm::max(tc.scale.x, glm::max(tc.scale.y, tc.scale.z));
                        DebugRenderer3D::draw_wire_sphere(tc.translation, r, k_collider_color);
                    }
                }
                { // Capsule colliders
                    auto view = m_active_scene->get_all_entities_with<TransformComponent, CapsuleCollider3DComponent>();
                    for (auto e : view) {
                        auto [tc, cc] = view.get<TransformComponent, CapsuleCollider3DComponent>(e);
                        glm::vec3 up   = glm::quat(tc.rotation) * glm::vec3(0.f, 1.f, 0.f);
                        glm::vec3 base = tc.translation - up * cc.half_height;
                        glm::vec3 tip  = tc.translation + up * cc.half_height;
                        DebugRenderer3D::draw_wire_capsule(base, tip, cc.radius, k_collider_color);
                    }
                }
            }

            DebugRenderer3D::end_scene();
        }

        // Editor gizmo icons for entities that otherwise render nothing in the viewport
        // (lights, cameras). Selection is free once entity_id is wired through - clicking one
        // goes through the normal pick_entity_at_mouse() path, no separate click handling here.
        {
            // The setting is in 96-DPI pixels; the viewport is drawn in real pixels.
            const float k_gizmo_icon_px_size = Settings::get().editor.gizmo_icon_size * UI::scale();
            auto submit_gizmo_icon = [&](entt::entity entity, const Ref<VectorIcon>& icon) {
                if (!icon) return;
                Entity e{ entity, m_active_scene.get() };
                glm::vec3 world_pos = glm::vec3(e.get_world_transform()[3]);
                Renderer3D::submit_icon(icon, world_pos, k_gizmo_icon_px_size,
                    Renderer3D::SizeMode::ScreenSpace, glm::vec4(1.0f), (int)entity);
            };

            auto point_lights = m_active_scene->get_all_entities_with<TransformComponent, PointLightComponent>();
            for (auto entity : point_lights)
                submit_gizmo_icon(entity, m_icon_point_light);

            auto dir_lights = m_active_scene->get_all_entities_with<TransformComponent, DirectionalLightComponent>();
            for (auto entity : dir_lights)
                submit_gizmo_icon(entity, m_icon_dir_light);

            auto spot_lights = m_active_scene->get_all_entities_with<TransformComponent, SpotLightComponent>();
            for (auto entity : spot_lights)
                submit_gizmo_icon(entity, m_icon_point_light);

            auto cameras = m_active_scene->get_all_entities_with<TransformComponent, CameraComponent>();
            for (auto entity : cameras)
                submit_gizmo_icon(entity, m_icon_camera);
        }

    }


    std::filesystem::path EditorLayer::captures_dir() {
        return AssetPaths::has_project() ? AssetPaths::project_root() / "Cache" / "Captures"
                                         : AssetPaths::user_data_dir() / "captures";
    }

    void EditorLayer::capture_viewport() {
        ConsoleCommands::submit("capture", [this](const ConsoleResult& result) {
            if (result.status == ConsoleResult::Status::success)
                m_notification_center.push_toast(UI::ToastType::Success, "Viewport captured",
                                                 std::filesystem::path(result.text).filename().string());
            else
                m_notification_center.push_toast(UI::ToastType::Error, "Couldn't capture the viewport", result.text, 8.0f);
        });
    }

    void EditorLayer::open_captures_folder() {
        const std::filesystem::path folder = captures_dir();
        std::error_code ec;
        std::filesystem::create_directories(folder, ec); // nothing captured yet
        if (ec || !Platform::open_folder(folder))
            m_notification_center.push_toast(UI::ToastType::Error, "Couldn't open the captures folder", folder.string(), 8.0f);
    }

    void EditorLayer::new_scene() {
        m_scene_filepath.clear();
        m_editor_scene = CreateRef<Scene>();
        m_active_scene = m_editor_scene;
        m_active_scene->on_viewport_resize((std::uint32_t)m_viewport_size.x, (std::uint32_t)m_viewport_size.y);
        m_scene_hierarchy_panel.set_context(m_active_scene);
    }

    void EditorLayer::open_scene() {
        if (!has_project()) return;
        std::string path = FileDialogs::open_file("Honey Scene (*.hns)\0*.hns\0");
        if (!path.empty())
            open_scene(path);
    }

    void EditorLayer::open_scene(const std::filesystem::path& path) {
        if (path.extension() != ".hns") {
            HN_CORE_WARN("File {0} is not a Honey Scene file!", path.string());
            return;
        }

        const SceneLoadReport report = load_scene(path);
        const std::string file_name = path.filename().string();
        if (report.fatal) {
            m_notification_center.push_toast(UI::ToastType::Error, "Couldn't open scene", file_name, 6.0f);
            m_notification_center.open_report("scene_load_report", "Scene load failed: " + file_name, report.to_lines());
        } else if (report.has_issues()) {
            m_notification_center.push_toast(UI::ToastType::Warning, "Scene loaded with issues",
                                             file_name + ": " + std::to_string(report.issues.size()) + " issue(s)", 6.0f);
            m_notification_center.open_report("scene_load_report", "Scene loaded with issues: " + file_name, report.to_lines());
        } else {
            m_notification_center.push_toast(UI::ToastType::Success, "Scene Opened", "Loaded " + file_name);
        }
    }

    SceneLoadReport EditorLayer::load_scene(const std::filesystem::path& path) {
        if (m_scene_state != SceneState::edit)
            on_scene_stop();

        Ref<Scene> new_scene = CreateRef<Scene>();
        SceneSerializer serializer(new_scene);
        if (!serializer.deserialize(path))
            return serializer.get_load_report(); // the failed load never touches editor state

        m_scene_filepath = path;
        m_scene_hierarchy_panel.set_selected_entity({});
        m_editor_scene = new_scene;
        m_editor_scene->clear_dirty(); // creating its entities marked it
        m_editor_scene->on_viewport_resize((std::uint32_t)m_viewport_size.x, (std::uint32_t)m_viewport_size.y);

        m_active_scene = m_editor_scene;
        m_scene_hierarchy_panel.set_context(m_active_scene);

        // Restore editor camera if the scene had editor meta
        const EditorSceneMeta& meta = serializer.get_loaded_editor_meta();
        if (meta.has_camera) {
            // The orbit distance isn't saved, so it stays as it was.
            m_editor_camera.set_view(meta.camera_position, meta.camera_yaw, meta.camera_pitch, m_editor_camera.get_distance());
            m_editor_camera.set_fov(meta.camera_fov);
            m_editor_camera.set_near_clip(meta.camera_near);
            m_editor_camera.set_far_clip(meta.camera_far);
        }
        return serializer.get_load_report();
    }

    void EditorLayer::apply_viewport_size(const glm::vec2& size) {
        m_viewport_resize_pending = false;
        m_viewport_size = size;
        m_scene_viewport_renderer.resize((uint32_t)size.x, (uint32_t)size.y);
        m_editor_camera.set_viewport_size((uint32_t)size.x, (uint32_t)size.y);
        if (m_active_scene)
            m_active_scene->on_viewport_resize((uint32_t)size.x, (uint32_t)size.y);
    }

    void EditorLayer::set_fixed_viewport_size(const glm::vec2& size) {
        m_viewport_size_fixed = true;
        if (size != m_viewport_size)
            apply_viewport_size(size);
        m_viewport_resize_pending = false;
    }

    void EditorLayer::clear_fixed_viewport_size() {
        m_viewport_size_fixed = false;
        if (m_viewport_panel_size.x >= 1.0f && m_viewport_panel_size.y >= 1.0f && m_viewport_panel_size != m_viewport_size)
            apply_viewport_size(m_viewport_panel_size);
    }

    bool EditorLayer::is_renderer_supported(RendererSettings::RendererType type) {
        // Lite runs anywhere; everything else needs the full tier (and RT for the path tracer).
        if (type == RendererSettings::RendererType::lite)
            return true;
        const VulkanBackend& backend = Application::get().get_vulkan_backend();
        return backend.supports_full_renderer() &&
               (type != RendererSettings::RendererType::pathtracing || backend.is_rt_supported());
    }

    void EditorLayer::set_renderer_type(RendererSettings::RendererType type) {
        Settings::get().renderer.renderer_type = type;
        m_scene_viewport_renderer.mark_frame_graph_dirty();
    }

    void EditorLayer::save_scene_as(std::filesystem::path path) {
        if (!has_project()) return;
        if (path.empty())
            path = FileDialogs::save_file("Honey Scene (*.hns)\0");
        else
            HN_CORE_INFO("Saving scene as {0}", path.string());
        if (!path.empty()) {

            // Serialize editor camera state so user can pick up exactly where they left off
            EditorSceneMeta meta{};
            meta.has_camera     = true;
            meta.camera_position = m_editor_camera.get_position();
            meta.camera_yaw     = m_editor_camera.get_yaw();
            meta.camera_pitch   = m_editor_camera.get_pitch();
            meta.camera_fov     = m_editor_camera.get_fov();
            meta.camera_near    = m_editor_camera.get_near_clip();
            meta.camera_far     = m_editor_camera.get_far_clip();

            SceneSerializer serializer(m_active_scene, &meta);
            serializer.serialize(path);
            if (AssetRegistry::is_in_assets(path)) {
                std::string error;
                if (!AssetRegistry::register_file(path, error))
                    HN_WARN("Saved scene isn't registered as an asset: {}", error);
            }
            m_editor_scene->clear_dirty();
            m_notification_center.push_toast(UI::ToastType::Success, "Scene Saved", "Scene saved to " + path.filename().string());
        }
    }

    void EditorLayer::save_current_scene() {
        save_scene_as(m_scene_filepath);
    }

    void EditorLayer::on_asset_relocated(const std::filesystem::path& from, const std::filesystem::path& to) {
        if (is_open_scene_within(from))
            m_scene_filepath = PathUtils::rebase(m_scene_filepath, from, to);
    }

    bool EditorLayer::is_open_scene_within(const std::filesystem::path& path) const {
        return !m_scene_filepath.empty() && PathUtils::is_within(m_scene_filepath, path);
    }

    // Note to self, editor scene is null in some cases so the copy doesnt work, test from fresh scene on boot, ctrlN scene, and saved scene to confirm

    bool EditorLayer::has_scene_changed() {
       return m_editor_scene->is_dirty();
    }

    void EditorLayer::on_scene_play() {
        if (!has_project() || refuse_while_guarded("Play")) return;
        m_scene_state = SceneState::play;
        SceneManager::clear_pending();

        m_active_scene = Scene::copy(m_editor_scene);
        m_active_scene->on_viewport_resize((uint32_t)m_viewport_size.x, (uint32_t)m_viewport_size.y);
        m_active_scene->on_runtime_start();
        m_scene_hierarchy_panel.set_context(m_active_scene);
    }

    void EditorLayer::on_scene_simulate() {
        if (!has_project() || refuse_while_guarded("Simulate")) return;
        m_scene_state = SceneState::simulate;
        SceneManager::clear_pending();

        m_active_scene = Scene::copy(m_editor_scene);
        m_active_scene->on_viewport_resize((uint32_t)m_viewport_size.x, (uint32_t)m_viewport_size.y);
        m_active_scene->on_runtime_start();
        m_scene_hierarchy_panel.set_context(m_active_scene);
    }

    void EditorLayer::on_scene_stop() {
        m_scene_state = SceneState::edit;
        paused = false;

        Application::get().get_window().set_cursor_captured(false);
        m_active_scene->on_runtime_stop();
        m_active_scene = m_editor_scene;
        m_scene_hierarchy_panel.set_context(m_active_scene);
        SceneManager::clear_pending();
    }

    void EditorLayer::on_duplicate_entity() {
        if (m_scene_state != SceneState::edit) return;

        Entity entity = m_scene_hierarchy_panel.get_selected_entity();
        if (entity) {
            m_editor_scene->duplicate_entity(entity);
            m_notification_center.push_toast(UI::ToastType::Info, "Entity Duplicated", "Duplicated " + entity.get_component<TagComponent>().tag);
        }
    }
}
