#pragma once

namespace Honey {

    class EditorLayer;

    // Console commands that act on the editor. They keep a pointer to `editor`, so ConsoleCommands::shutdown()
    // must run before it goes away (EditorLayer::on_detach does).
    class EditorCommands {
    public:
        static void register_all(EditorLayer& editor);

    private:
        static void register_capture(EditorLayer& editor);
        static void register_scene(EditorLayer& editor);
        static void register_renderer(EditorLayer& editor);
        static void register_camera(EditorLayer& editor);
        static void register_viewport(EditorLayer& editor);
        static void register_quit(EditorLayer& editor);
    };

}
