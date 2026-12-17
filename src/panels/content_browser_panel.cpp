#include "hnpch.h"
#include "content_browser_panel.h"
#include "../editor_paths.h"
#include "Honey/core/asset_paths.h"
#include "Honey/asset/asset_meta.h"
#include "Honey/asset/asset_registry.h"
#include "Honey/utils/path_utils.h"
#include "../editor_layer.h"

#include <imgui.h>
#include <filesystem>

#include "../../Honey/engine/src/Honey/ui/imgui_utils.h"
#include "Honey/ui/ui_metrics.h"

namespace Honey {

    static std::vector<std::string> split(const std::string& s, const std::string& delim) {
        std::vector<std::string> parts;
        size_t start = 0, pos;
        while ((pos = s.find(delim, start)) != std::string::npos) {
            parts.push_back(s.substr(start, pos - start));
            start = pos + delim.size();
        }
        parts.push_back(s.substr(start));
        return parts;
    }

    // Supports && (AND) and || (OR); || has lower precedence.
    // e.g. "foo && bar || baz" → (foo AND bar) OR baz
    static bool matches_filter(const std::string& haystack, const std::string& raw_filter) {
        std::string filter = raw_filter;
        std::transform(filter.begin(), filter.end(), filter.begin(), ::tolower);

        for (const auto& or_group : split(filter, "||")) {
            bool all_match = true;
            for (auto term : split(or_group, "&&")) {
                // trim whitespace
                auto l = term.find_first_not_of(' ');
                auto r = term.find_last_not_of(' ');
                term = (l == std::string::npos) ? "" : term.substr(l, r - l + 1);
                if (!term.empty() && haystack.find(term) == std::string::npos) {
                    all_match = false;
                    break;
                }
            }
            if (all_match) return true;
        }
        return false;
    }

    static bool directory_contains(const std::filesystem::path& dir, const std::string& raw_filter) {
        for (auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
            if (AssetMeta::is_meta_path(entry.path()))
                continue;
            std::string name = entry.path().filename().string();
            std::transform(name.begin(), name.end(), name.begin(), ::tolower);
            if (matches_filter(name, raw_filter))
                return true;
        }
        return false;
    }


    ContentBrowserPanel::ContentBrowserPanel() {
        m_directory_icon = Texture2D::create_async(EditorPaths::resource("icons/content_browser/folder.png").string());
        m_file_icon = Texture2D::create_async(EditorPaths::resource("icons/content_browser/document.png").string());
    }

    void ContentBrowserPanel::on_imgui_render(EditorLayer& editor) {
        if (!ImGui::Begin(name(), &m_open)) {
            m_focused = false;
            ImGui::End();
            return;
        }
        m_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

        // Follow the open project: a different asset root (or none) resets the view.
        if (m_root != AssetPaths::asset_root()) {
            m_root = AssetPaths::asset_root();
            m_current_directory = m_root;
            memset(m_search_filter, 0, sizeof(m_search_filter));
            m_selected_path.clear();
            m_renaming_path.clear();
            m_rename_commit_pending = false;
            m_delete_path.clear();
            m_delete_popup_pending = false;
            m_move_from.clear();
            m_move_to_dir.clear();
            m_pending_navigation.clear();
            m_drag_hover_target.clear();
            m_drag_hover_time = 0.0f;
        }
        if (m_root.empty()) {
            ImGui::TextDisabled("No project open.");
            ImGui::End();
            return;
        }
        // The folder can disappear under us (deleted externally, project moved): fall back to the root.
        std::error_code dir_ec;
        if (!std::filesystem::is_directory(m_current_directory, dir_ec))
            m_current_directory = m_root;

        // While an item is held, right-click navigates (move_drop_target), so no context menu may open from it.
        const bool dragging_item = is_dragging_item();

        // --- Top bar: breadcrumbs + view mode toggle ---
        {
            // Breadcrumbs: assets / foo / bar
            std::filesystem::path relative = std::filesystem::relative(m_current_directory, AssetPaths::asset_root());

            ImGui::TextUnformatted("Path: ");
            ImGui::SameLine();

            // Root "assets" segment. Every segment is also a drop target: it's how a dragged item goes up.
            if (ImGui::SmallButton("Assets")) {
                m_current_directory = AssetPaths::asset_root();
                memset(m_search_filter, 0, sizeof(m_search_filter));
            }
            move_drop_target(AssetPaths::asset_root());

            std::filesystem::path temp_path = AssetPaths::asset_root();
            int segment_index = 0;
            for (const auto& part : relative) {
                ImGui::SameLine();
                ImGui::TextUnformatted("/");
                ImGui::SameLine();

                temp_path /= part;
                const std::string label = part.string();
                ImGui::PushID(segment_index++);   // Assets/a/b/a: two "a" segments must be distinct buttons/targets
                if (ImGui::SmallButton(label.c_str())) {
                    m_current_directory = temp_path;
                    memset(m_search_filter, 0, sizeof(m_search_filter));
                }
                move_drop_target(temp_path);
                ImGui::PopID();
            }

            ImGui::SameLine();
            ImGui::Dummy(ImVec2(UI::dp(8.0f), 0.0f));

            // View mode toggle
            ImGui::SameLine();
            ImGui::TextUnformatted("View:");
            ImGui::SameLine();

            bool grid_selected = (m_view_mode == ViewMode::Grid);
            bool list_selected = (m_view_mode == ViewMode::List);

            if (ImGui::RadioButton("Grid", grid_selected)) {
                m_view_mode = ViewMode::Grid;
            }
            ImGui::SameLine();
            if (ImGui::RadioButton("List", list_selected)) {
                m_view_mode = ViewMode::List;
            }
        }

        ImGui::Separator();

        // --- Search / options row ---
        ImGui::TextUnformatted("Search:");
        ImGui::SameLine();

        ImGui::SetNextItemWidth(UI::em(11.0f));
        if (ImGui::InputText("##ContentSearch", m_search_filter, sizeof(m_search_filter),
                             ImGuiInputTextFlags_EnterReturnsTrue)) {
            // filtering happens in the loop
                             }
        ImGui::SameLine();
        ImGui::Checkbox("Show Hidden", &m_show_hidden);
        ImGui::SameLine();
        ImGui::Checkbox("Recurse Search", &m_recurse_search);

        ImGui::Separator();

        const float padding = UI::em(0.9f);
        const float thumbnail_size = UI::metric(UI::Metric::icon_large);
        float cell_size = thumbnail_size + padding;

        ImGui::BeginChild("##content_browser_results", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);

        float panel_width = ImGui::GetContentRegionAvail().x;
        int column_count = (int)(panel_width / cell_size);
        if (column_count < 1) column_count = 1;

        // --- List vs Grid layout setup ---
        if (m_view_mode == ViewMode::Grid) {
            ImGui::Columns(column_count, "content_browser_columns", false);
        } else {
            ImGui::Columns(1, "content_browser_columns", false);
        }

        for (auto& it : std::filesystem::directory_iterator(m_current_directory)) {
            const auto& path = it.path();
            auto relative_path = std::filesystem::relative(path, AssetPaths::asset_root());
            std::string filename_string = relative_path.filename().string();

            // Skip hidden files if option is off
            if (!m_show_hidden && !filename_string.empty() && filename_string[0] == '.')
                continue;
            // .meta sidecars are never shown: they travel with their asset (AssetRegistry)
            if (AssetMeta::is_meta_path(path))
                continue;

            // --- Filter by search query ---
            if (m_search_filter[0] != '\0') {
                std::string haystack = filename_string;
                std::transform(haystack.begin(), haystack.end(), haystack.begin(), ::tolower);

                bool name_matches = matches_filter(haystack, m_search_filter);
                bool dir_matches  = false;
                if (m_recurse_search)
                    dir_matches = !name_matches && it.is_directory() && directory_contains(path, m_search_filter);

                if (!name_matches && !dir_matches)
                    continue; // Skip this entry if it doesn't match
            }

            Ref<Texture2D> icon = get_icon_for_extension(path.string());
            const bool is_directory = it.is_directory();

            // IDs by path, not name: after navigating with a held item, a same-named folder elsewhere would
            // otherwise share the dragged item's ID and ImGui would refuse it as a drop target.
            ImGui::PushID(relative_path.generic_string().c_str());

            // Selection highlight
            bool is_selected = (m_selected_path == path);
            ImVec4 button_color = is_selected ? ImVec4(0.2f, 0.4f, 0.9f, 0.4f) : ImVec4(0, 0, 0, 0);
            ImGui::PushStyleColor(ImGuiCol_Button, button_color);

            // Grid: big square icon, label underneath. List: smaller icon with the label on the same row.
            const float icon_size = (m_view_mode == ViewMode::Grid) ? thumbnail_size : thumbnail_size * 0.5f;
            if (UI::ImageButton(filename_string.c_str(), icon->get_imgui_texture_id(), { icon_size, icon_size }))
                m_selected_path = path;

            if (!dragging_item)
                draw_item_context_menu(editor, path, is_directory);

            // Drag-drop source (attached to the icon item). No preview tooltip here: draw_drag_tooltip draws it,
            // since this item stops being submitted once a drag navigates away from its folder.
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID |
                                           ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                std::string path_str = relative_path.string();
                ImGui::SetDragDropPayload("CONTENT_BROWSER_ITEM",
                    path_str.c_str(), path_str.size() + 1, ImGuiCond_Once);
                ImGui::EndDragDropSource();
            }
            if (is_directory)
                move_drop_target(path);

            ImGui::PopStyleColor();

            // Double-click to enter directory (works for both grid and list)
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                if (is_directory) {
                    m_current_directory /= path.filename();
                    memset(m_search_filter, 0, sizeof(m_search_filter));
                    m_selected_path.clear();
                }
            }

            if (m_view_mode == ViewMode::List)
                ImGui::SameLine();
            draw_item_label(path, filename_string);
            ImGui::PopID();

            ImGui::NextColumn();
        }

        ImGui::Columns(1);

        // Disk changes happen here, after the directory iterator is done.
        if (m_rename_commit_pending)
            commit_rename(editor);
        if (!dragging_item)
            draw_background_context_menu(editor);
        std::error_code rename_ec;
        if (!m_renaming_path.empty() && !std::filesystem::exists(m_renaming_path, rename_ec))
            m_renaming_path.clear();   // gone (deleted outside the editor)

        ImGui::EndChild();

        // Empty space in the results area drops into the folder on screen, like a file manager. The child window
        // is the last item; folder icons and breadcrumbs inside it still win, since ImGui gives a drop to the
        // smallest target under the cursor. Not navigable: it is the folder on screen, and as it lies under every
        // item it would reset their hold-to-open timer each frame.
        move_drop_target(m_current_directory, false);

        if (!m_move_from.empty())
            commit_move(editor);
        if (!m_pending_navigation.empty()) {
            m_current_directory = m_pending_navigation;
            m_pending_navigation.clear();
            memset(m_search_filter, 0, sizeof(m_search_filter));
            // Whatever lands under the cursor in the new folder starts its own hold timer from zero.
            m_drag_hover_target.clear();
            m_drag_hover_time = 0.0f;
        }
        if (!m_drag_hover_seen) {
            m_drag_hover_target.clear();
            m_drag_hover_time = 0.0f;
        }
        m_drag_hover_seen = false;

        // Shortcuts on the selected item. Only while the browser has focus, nothing is being typed and no popup
        // is open, and only for an item in the folder on screen (the rename field has to be visible).
        const bool selection_visible = !m_selected_path.empty() &&
                                       PathUtils::normalized(m_selected_path.parent_path()) ==
                                       PathUtils::normalized(m_current_directory);
        if (m_focused && selection_visible && m_renaming_path.empty() && !ImGui::GetIO().WantTextInput &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
            if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
                if (const std::string why = why_cant_modify(editor, m_selected_path, false); why.empty())
                    begin_rename(m_selected_path);
                else
                    editor.m_notification_center.push_toast(UI::ToastType::Warning, "Can't rename", why);
            } else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
                if (const std::string why = why_cant_modify(editor, m_selected_path, true); why.empty()) {
                    m_delete_path = m_selected_path;
                    m_delete_popup_pending = true;
                } else {
                    editor.m_notification_center.push_toast(UI::ToastType::Warning, "Can't delete", why);
                }
            }
        }

        draw_delete_popup(editor);
        draw_drag_tooltip();

        ImGui::End();
    }

    std::string ContentBrowserPanel::why_cant_modify(EditorLayer& editor, const std::filesystem::path& path,
                                                     bool deleting) const {
        if (editor.m_scene_state != EditorLayer::SceneState::edit)
            return "Stop play mode first: the running game loads assets by path.";
        if (deleting && editor.is_open_scene_within(path)) {
            std::error_code ec;
            return std::filesystem::is_directory(path, ec) ? "This folder contains the open scene."
                                                           : "This is the open scene.";
        }
        return {};
    }

    void ContentBrowserPanel::draw_item_context_menu(EditorLayer& editor, const std::filesystem::path& path,
                                                     bool is_directory) {
        if (!ImGui::BeginPopupContextItem())
            return;
        m_selected_path = path;

        if (ImGui::MenuItem("Open", nullptr, false, is_directory)) {
            m_current_directory /= path.filename();
            memset(m_search_filter, 0, sizeof(m_search_filter));
            m_selected_path.clear();
        }
        ImGui::Separator();

        const std::string why_not_rename = why_cant_modify(editor, path, false);
        if (ImGui::MenuItem("Rename", "F2", false, why_not_rename.empty()))
            begin_rename(path);
        if (!why_not_rename.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", why_not_rename.c_str());

        const std::string why_not_delete = why_cant_modify(editor, path, true);
        if (ImGui::MenuItem("Delete", "Del", false, why_not_delete.empty())) {
            m_delete_path = path;
            m_delete_popup_pending = true;
        }
        if (!why_not_delete.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", why_not_delete.c_str());

        ImGui::EndPopup();
    }

    void ContentBrowserPanel::draw_item_label(const std::filesystem::path& path, const std::string& label) {
        if (m_renaming_path != path) {
            ImGui::TextWrapped("%s", label.c_str());
            return;
        }

        // Like a file manager (Dolphin): the box is as wide as the label column and grows downwards so the
        // whole name stays readable, wrapping inside long words when it has to.
        const ImGuiStyle& style = ImGui::GetStyle();
        const float width = ImGui::GetContentRegionAvail().x;
        // InputTextMultiline wraps at its inner width minus room it keeps for a vertical scrollbar.
        const float wrap_width = std::max(1.0f, width - style.FramePadding.x * 2.0f - style.ScrollbarSize);
        const float text_height = ImGui::CalcTextSize(m_rename_buffer, nullptr, false, wrap_width).y;

        if (m_rename_focus_pending) {
            ImGui::SetKeyboardFocusHere();
            m_rename_focus_pending = false;
        }
        constexpr ImGuiInputTextFlags flags = ImGuiInputTextFlags_WordWrap |
                                              ImGuiInputTextFlags_EnterReturnsTrue |
                                              ImGuiInputTextFlags_CtrlEnterForNewLine |   // Enter commits
                                              ImGuiInputTextFlags_CallbackAlways |
                                              ImGuiInputTextFlags_CallbackCharFilter;
        const bool entered = ImGui::InputTextMultiline("##rename", m_rename_buffer, sizeof(m_rename_buffer),
                                                       ImVec2(width, text_height + style.FramePadding.y * 2.0f),
                                                       flags, &ContentBrowserPanel::rename_input_callback, this);
        if (entered) {
            m_rename_commit_pending = true;
        } else if (ImGui::IsItemDeactivated()) {
            // Escape cancels; clicking elsewhere commits, like a file manager.
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                m_renaming_path.clear();
            else
                m_rename_commit_pending = true;
        }
    }

    int ContentBrowserPanel::rename_input_callback(ImGuiInputTextCallbackData* data) {
        auto* panel = static_cast<ContentBrowserPanel*>(data->UserData);
        if (data->EventFlag == ImGuiInputTextFlags_CallbackCharFilter)
            return (data->EventChar == '\n' || data->EventChar == '\t') ? 1 : 0;   // 1 = discard: names are one line

        // First active frame: select the name without its extension, so typing keeps the extension.
        if (panel->m_rename_select_pending) {
            data->SelectionStart = 0;
            data->SelectionEnd = std::min(panel->m_rename_select_end, data->BufTextLen);
            data->CursorPos = data->SelectionEnd;
            panel->m_rename_select_pending = false;
        }
        return 0;
    }

    void ContentBrowserPanel::begin_rename(const std::filesystem::path& path) {
        m_renaming_path = path;
        m_selected_path = path;
        const std::string name = path.filename().string();
        std::snprintf(m_rename_buffer, sizeof(m_rename_buffer), "%s", name.c_str());

        // Files: select up to the extension (Box|.gltf). Folders and dot-less names: everything.
        std::error_code ec;
        const std::string stem = path.stem().string();
        const bool select_stem = !std::filesystem::is_directory(path, ec) && path.has_extension() && !stem.empty();
        m_rename_select_end = static_cast<int>(select_stem ? stem.size() : name.size());
        m_rename_select_pending = true;
        m_rename_focus_pending = true;
        m_rename_commit_pending = false;
    }

    void ContentBrowserPanel::commit_rename(EditorLayer& editor) {
        const std::filesystem::path from = m_renaming_path;
        const std::string new_name = m_rename_buffer;
        m_renaming_path.clear();
        m_rename_commit_pending = false;
        if (from.empty() || new_name == from.filename().string())
            return;

        // Re-checked: play mode may have started while the field was open.
        if (const std::string why = why_cant_modify(editor, from, false); !why.empty()) {
            editor.m_notification_center.push_toast(UI::ToastType::Warning, "Can't rename", why);
            return;
        }
        std::string error;
        if (!AssetRegistry::rename(from, new_name, error)) {
            editor.m_notification_center.push_toast(UI::ToastType::Error, "Couldn't rename", error, 6.0f);
            return;
        }
        const std::filesystem::path to = from.parent_path() / new_name;
        editor.on_asset_relocated(from, to);
        if (m_selected_path == from)
            m_selected_path = to;
    }

    void ContentBrowserPanel::draw_delete_popup(EditorLayer& editor) {
        if (m_delete_popup_pending) {
            ImGui::OpenPopup("Delete Asset?");
            m_delete_popup_pending = false;
        }

        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal("Delete Asset?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            return;

        const std::string rel = m_delete_path.lexically_relative(m_root).generic_string();
        std::error_code ec;
        const bool is_directory = std::filesystem::is_directory(m_delete_path, ec);
        ImGui::Text("Delete '%s'%s?", rel.c_str(), is_directory ? " and everything in it" : "");
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f),
                           "This can't be undone. Scenes and prefabs that reference it will break.");
        ImGui::Spacing();

        if (ImGui::Button("Delete", ImVec2(UI::metric(UI::Metric::button_width), 0.0f))) {
            std::string error;
            if (const std::string why = why_cant_modify(editor, m_delete_path, true); !why.empty())
                editor.m_notification_center.push_toast(UI::ToastType::Warning, "Can't delete", why);
            else if (!AssetRegistry::remove(m_delete_path, error))
                editor.m_notification_center.push_toast(UI::ToastType::Error, "Couldn't delete", error, 6.0f);

            if (!m_selected_path.empty() && PathUtils::is_within(m_selected_path, m_delete_path))
                m_selected_path.clear();
            if (!m_renaming_path.empty() && PathUtils::is_within(m_renaming_path, m_delete_path))
                m_renaming_path.clear();
            m_delete_path.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(UI::metric(UI::Metric::button_width), 0.0f))) {
            m_delete_path.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetItemDefaultFocus();   // Enter cancels; deleting takes a deliberate click
        ImGui::EndPopup();
    }

    void ContentBrowserPanel::move_drop_target(const std::filesystem::path& target_dir, bool navigable) {
        if (!ImGui::BeginDragDropTarget())
            return;

        // Navigation while holding an item: the held left button can't click, so right-click opens the target,
        // and holding still over it does too. Never into the held item itself (or below it), never on release.
        if (navigable && is_dragging_item() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            m_drag_hover_seen = true;
            if (m_drag_hover_target != target_dir) {
                m_drag_hover_target = target_dir;
                m_drag_hover_time = 0.0f;
            } else {
                m_drag_hover_time += ImGui::GetIO().DeltaTime;
            }

            const std::filesystem::path held =
                AssetPaths::resolve(static_cast<const char*>(ImGui::GetDragDropPayload()->Data));
            const bool can_open = !PathUtils::is_within(target_dir, held) &&
                                  PathUtils::normalized(target_dir) != PathUtils::normalized(m_current_directory);
            const bool deep_click = Input::is_mouse_deep_clicked();   // macOS trackpad push; false elsewhere
            if (can_open && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || deep_click ||
                             m_drag_hover_time >= k_drag_hold_to_open)) {
                m_pending_navigation = target_dir;
                if (deep_click)
                    Application::get().get_window().haptic_tick();
            }
        }

        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
            // The payload is asset-relative (see the drag source in on_imgui_render).
            m_move_from = AssetPaths::resolve(static_cast<const char*>(payload->Data));
            m_move_to_dir = target_dir;
        }
        ImGui::EndDragDropTarget();
    }

    void ContentBrowserPanel::commit_move(EditorLayer& editor) {
        const std::filesystem::path from = PathUtils::normalized(m_move_from);
        const std::filesystem::path to_dir = PathUtils::normalized(m_move_to_dir);
        m_move_from.clear();
        m_move_to_dir.clear();
        if (from.empty() || PathUtils::normalized(from.parent_path()) == to_dir)
            return;   // dropped on the folder it's already in

        if (!AssetRegistry::is_in_assets(from)) {
            editor.m_notification_center.push_toast(UI::ToastType::Warning, "Can't move",
                                                    "Only items inside Assets/ can be moved here.");
            return;
        }
        // Re-checked: play mode may have started while the item was being dragged.
        if (const std::string why = why_cant_modify(editor, from, false); !why.empty()) {
            editor.m_notification_center.push_toast(UI::ToastType::Warning, "Can't move", why);
            return;
        }
        std::string error;
        if (!AssetRegistry::move(from, to_dir, error)) {
            editor.m_notification_center.push_toast(UI::ToastType::Error, "Couldn't move", error, 6.0f);
            return;
        }
        const std::filesystem::path to = to_dir / from.filename();
        editor.on_asset_relocated(from, to);
        if (PathUtils::is_within(m_selected_path, from))
            m_selected_path = PathUtils::rebase(m_selected_path, from, to);
        if (PathUtils::is_within(m_renaming_path, from))
            m_renaming_path.clear();   // its field was in the folder we left
    }

    bool ContentBrowserPanel::is_dragging_item() {
        const ImGuiPayload* payload = ImGui::GetDragDropPayload();
        return payload && payload->IsDataType("CONTENT_BROWSER_ITEM");
    }

    void ContentBrowserPanel::draw_drag_tooltip() {
        if (!is_dragging_item())
            return;
        // Drawn from the payload (asset-relative path), like ImGui's own drag preview: translucent, by the cursor.
        ImGui::SetNextWindowBgAlpha(ImGui::GetStyle().Colors[ImGuiCol_PopupBg].w * 0.60f);
        if (ImGui::BeginTooltip()) {
            ImGui::TextUnformatted(static_cast<const char*>(ImGui::GetDragDropPayload()->Data));
            ImGui::EndTooltip();
        }
    }

    void ContentBrowserPanel::draw_background_context_menu(EditorLayer& editor) {
        if (!ImGui::BeginPopupContextWindow("##content_browser_background",
                                            ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
            return;

        const std::string why_not = why_cant_modify(editor, m_current_directory, false);
        if (ImGui::MenuItem("New Folder", nullptr, false, why_not.empty()))
            create_folder(editor);
        if (!why_not.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", why_not.c_str());

        ImGui::EndPopup();
    }

    void ContentBrowserPanel::create_folder(EditorLayer& editor) {
        // Folders have no .meta, so this needs no registry call; the name is checked by the rename that follows.
        std::error_code ec;
        std::filesystem::path folder = m_current_directory / "New Folder";
        for (int n = 2; std::filesystem::exists(folder, ec) || ec; ++n) {
            if (ec || n > 999) {
                editor.m_notification_center.push_toast(UI::ToastType::Error, "Couldn't create folder",
                                                        ec ? ec.message() : "Too many folders named 'New Folder'",
                                                        6.0f);
                return;
            }
            folder = m_current_directory / ("New Folder " + std::to_string(n));
        }
        if (!std::filesystem::create_directory(folder, ec)) {
            editor.m_notification_center.push_toast(UI::ToastType::Error, "Couldn't create folder",
                                                    ec ? ec.message() : "It already exists", 6.0f);
            return;
        }
        memset(m_search_filter, 0, sizeof(m_search_filter));   // the rename field has to be on screen
        begin_rename(folder);
    }

    Ref<Texture2D> ContentBrowserPanel::get_icon_for_extension(const std::string& path) {
        if (std::filesystem::is_directory(path)) {
            return m_directory_icon;
        }
        return m_file_icon;
    }
}
