cmake_minimum_required(VERSION 3.16)
project(Honey_Editor)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(Honey_Editor
        src/honey_editor_app.cpp
        src/editor_layer.cpp
        src/editor_layer.h
        src/editor_commands.h
        src/editor_commands.cpp
        src/editor_paths.h
        src/editor_paths.cpp
        src/editor_prefs.h
        src/editor_prefs.cpp
        src/remote_console.h
        src/remote_console.cpp
        src/panels/scene_hierarchy_panel.h
        src/panels/scene_hierarchy_panel.cpp
        src/panels/content_browser_panel.h
        src/panels/content_browser_panel.cpp
        src/scripting/script_loader.h
        src/scripting/script_loader.cpp
        src/panels/editor_panel.h
        src/panels/console_panel.h
        src/panels/console_panel.cpp
        src/panels/physics_debug_panel.h
        src/panels/physics_debug_panel.cpp
        src/panels/renderer_debug_panel.h
        src/panels/renderer_debug_panel.cpp
        src/panels/viewport_panel.h
        src/panels/viewport_panel.cpp
)

# Needed for script DLLs
set_target_properties(Honey_Editor PROPERTIES ENABLE_EXPORTS ON)

set_property(TARGET Honey_Editor PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)

# Linux dlopen
if(UNIX AND NOT APPLE)
    target_link_libraries(Honey_Editor PRIVATE dl)
endif()

target_include_directories(Honey_Editor PRIVATE
        ${CMAKE_SOURCE_DIR}/Honey/engine/src
        ${CMAKE_SOURCE_DIR}/Honey/engine/vendor
)

add_compile_definitions(
        GLM_FORCE_SILENT_WARNINGS
)

# ---- Engine ----
add_subdirectory(Honey)
target_link_libraries(Honey_Editor PRIVATE engine)

set(IMGUI_INI_SOURCE "${CMAKE_SOURCE_DIR}/resources/defaults/imgui.ini")
set(IMGUI_INI_DEST "$<TARGET_FILE_DIR:Honey_Editor>/imgui.ini")

add_custom_command(TARGET Honey_Editor POST_BUILD
        COMMAND ${CMAKE_COMMAND}
        -DSRC="${IMGUI_INI_SOURCE}"
        -DDEST="${IMGUI_INI_DEST}"
        -P "${CMAKE_SOURCE_DIR}/cmake/CopyIfMissing.cmake"
)


# Runtime application
add_executable(Honey_Runtime
        src/runtime/honey_runtime_app.cpp
        src/runtime/runtime_layer.cpp
)

set_property(TARGET Honey_Runtime PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)

# Linux dlopen
if(UNIX AND NOT APPLE)
    target_link_libraries(Honey_Runtime PRIVATE dl)
endif()

target_include_directories(Honey_Runtime PRIVATE
        ${CMAKE_SOURCE_DIR}/Honey/engine/src
        ${CMAKE_SOURCE_DIR}/Honey/engine/vendor
)

# ---- Engine ----
target_link_libraries(Honey_Runtime PRIVATE engine)

# Move shaderc dll next to executable
if (WIN32)
    add_custom_command(TARGET Honey_Runtime POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:Honey_Runtime>
            $<TARGET_FILE_DIR:Honey_Runtime>
            COMMAND_EXPAND_LISTS
    )
endif ()
# Move shaderc dll next to executable
if (WIN32)
    add_custom_command(TARGET Honey_Editor POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:Honey_Editor>
            $<TARGET_FILE_DIR:Honey_Editor>
            COMMAND_EXPAND_LISTS
    )
endif ()