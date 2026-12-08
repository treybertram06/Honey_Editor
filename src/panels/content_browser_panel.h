#pragma once
#include "editor_panel.h"
#include "Honey/renderer/texture.h"
#include <filesystem>

struct ImGuiInputTextCallbackData;

namespace Honey {
    class ContentBrowserPanel : public EditorPanel {
    public:
        ContentBrowserPanel();
        ~ContentBrowserPanel() = default;

        const char* name() const override { return "Content Browser"; }
        void on_imgui_render(EditorLayer& editor) override;

        // Last frame: the browser (or a child of it) had keyboard focus. EditorLayer skips its own Delete
        // (delete entity) shortcut while this is true.
        bool is_focused() const { return m_focused; }

    private:
        Ref<Texture2D> get_icon_for_extension(const std::string& path);

        // Disk changes go through AssetRegistry and are applied after the directory loop, never while iterating.
        std::string why_cant_modify(EditorLayer& editor, const std::filesystem::path& path, bool deleting) const;   // empty = allowed
        void draw_item_context_menu(EditorLayer& editor, const std::filesystem::path& path, bool is_directory);
        void draw_item_label(const std::filesystem::path& path, const std::string& label);   // name or rename field
        static int rename_input_callback(ImGuiInputTextCallbackData* data);
        void begin_rename(const std::filesystem::path& path);
        void commit_rename(EditorLayer& editor);
        void draw_delete_popup(EditorLayer& editor);
        // Makes the last item (a folder or breadcrumb) accept a dragged CONTENT_BROWSER_ITEM; the move itself
        // waits for commit_move after the loop. While the item is held over it, a right-click, a trackpad deep
        // click or holding still for k_drag_hold_to_open opens target_dir (m_pending_navigation, applied after the
        // loop), unless `navigable` is false (the empty-space target: it overlaps every item and must not steal
        // their timer).
        void move_drop_target(const std::filesystem::path& target_dir, bool navigable = true);
        void commit_move(EditorLayer& editor);
        static bool is_dragging_item();   // a CONTENT_BROWSER_ITEM payload is being held
        void draw_drag_tooltip();         // the panel's own: the source item disappears when its folder is left
        void draw_background_context_menu(EditorLayer& editor);   // right-click on empty space
        void create_folder(EditorLayer& editor);                  // "New Folder" (unique) + inline rename

        enum class ViewMode {
            Grid = 0,
            List = 1
        };

        std::filesystem::path m_root;               // asset root this view was last synced to
        std::filesystem::path m_current_directory;
        std::filesystem::path m_selected_path;   // currently selected item (for highlight / context menu)

        Ref<Texture2D> m_directory_icon;
        Ref<Texture2D> m_file_icon;

        std::filesystem::path m_renaming_path;   // item showing the inline rename field (empty = none)
        char m_rename_buffer[256] = "";
        int m_rename_select_end = 0;             // initial selection [0, end): the name without its extension
        bool m_rename_select_pending = false;    // apply that selection once the field is active
        bool m_rename_focus_pending = false;     // focus the field on its first frame
        bool m_rename_commit_pending = false;    // Enter / click-away: apply after the loop
        std::filesystem::path m_delete_path;     // waiting for confirmation in the popup
        bool m_delete_popup_pending = false;     // OpenPopup at window level (not inside the item's context menu)
        std::filesystem::path m_move_from;       // item dropped on a folder/breadcrumb, moved after the loop (empty = none)
        std::filesystem::path m_move_to_dir;     // ...into this folder
        std::filesystem::path m_pending_navigation;   // folder opened while dragging, applied after the loop
        std::filesystem::path m_drag_hover_target;    // drop target under the held item (hold-to-open)...
        float m_drag_hover_time = 0.0f;               // ...and for how long, reset when the target changes
        bool m_drag_hover_seen = false;               // a drop target was under the held item this frame
        static constexpr float k_drag_hold_to_open = 1.50f;   // ImGui's DRAGDROP_HOLD_TO_OPEN_TIMER
        bool m_focused = false;

        char m_search_filter[128] = "";
        bool m_show_hidden = true;
        bool m_recurse_search = false;

        ViewMode m_view_mode = ViewMode::Grid;   // default to grid view
    };
}