#include "scene_hierarchy_panel.h"
#include "Honey/core/asset_paths.h"
#include "Honey/asset/asset_registry.h"
#include "Honey/asset/builtin_assets.h"

#include <type_traits>
#include <filesystem>
#include <algorithm>
#include <imgui.h>

#include "imgui_internal.h"
#include "glm/gtc/type_ptr.inl"
#include "Honey/loaders/gltf_loader.h"
#include "../gltf_entity_builder.h"
#include "Honey/renderer/primitive_meshes.h"
#include "Honey/renderer/texture.h"
#include "Honey/scene/scene_serializer.h"
#include "Honey/scene/script_registry.h"
#include "Honey/ui/ui_metrics.h"
//#include "Honey/scripting/mono_script_engine.h"


namespace Honey {

    SceneHierarchyPanel::SceneHierarchyPanel(const Ref<Scene>& context) {
        set_context(context);
    }

    void SceneHierarchyPanel::set_context(const Ref<Scene>& context) {
        m_selected_entity = {};
        m_context = context;
    }

    void SceneHierarchyPanel::on_imgui_render(EditorLayer&) {
        if (!ImGui::Begin(name(), &m_open)) {
            ImGui::End();
            return;
        }

        m_selection_parent_set.clear();
        populate_selection_parent_set(m_selected_entity); // Must run first so the set is populated when nodes are drawn

        if (m_context) {
            auto view = m_context->get_registry().view<TagComponent>();

            for (auto entity : view) {
                Entity current_entity = { entity, m_context.get() };

                // Only draw entities that are not children (i.e., have no parent)
                if (!current_entity.has_component<RelationshipComponent>() ||
                    current_entity.get_component<RelationshipComponent>().parent == entt::null) {
                    draw_entity_node(current_entity);
                }
            }
        }

        ImVec2 pos  = ImGui::GetWindowPos();
        ImVec2 size = ImGui::GetWindowSize();

        ImRect window_rect(
            pos,
            ImVec2(pos.x + size.x, pos.y + size.y)
        );

        if (ImGui::BeginDragDropTargetCustom(
                window_rect,
                ImGui::GetID("SceneHierarchyRoot"))) {

            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SCENE_ENTITY")) {
                if (payload->Data && payload->DataSize == sizeof(entt::entity)) {
                    entt::entity dropped_handle = *(entt::entity*)payload->Data;
                    Entity dropped_entity{ dropped_handle, m_context.get() };

                    if (dropped_entity.is_valid()) {
                        dropped_entity.set_parent(Entity{});
                        if (m_context) m_context->mark_dirty();
                    }
                }
            }

            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                    std::filesystem::path rel = (const char*)payload->Data;
                    std::filesystem::path full = AssetPaths::asset_root() / rel;
                    const auto& ext = full.extension();
                    if ((ext == ".glb" || ext == ".gltf") && m_context) {
                        GltfSceneTree tree = load_gltf_scene_tree(full);
                        Entity spawned = spawn_gltf_scene_tree(*m_context, tree, full);
                        m_selected_entity = spawned;
                        m_context->mark_dirty();
                    }
                }
            }

            ImGui::EndDragDropTarget();
                }

        if (ImGui::IsMouseDown(0) && ImGui::IsWindowHovered()) {
            m_selected_entity = {};
        }

        // Right click on blank space
        if (ImGui::BeginPopupContextWindow(0, ImGuiPopupFlags_NoOpenOverItems | ImGuiPopupFlags_MouseButtonRight)) {
            if (ImGui::MenuItem("Create Empty Entity")) {
                m_context->create_entity("Empty Entity");
            }
            draw_create_3d_object_menu({});
            ImGui::EndPopup();
        }

        ImGui::End();
    }

    void SceneHierarchyPanel::draw_properties() {
        if (m_selected_entity) {
            draw_components(m_selected_entity);
        }
    }

    void PropertiesPanel::on_imgui_render(EditorLayer&) {
        if (!ImGui::Begin(name(), &m_open)) {
            ImGui::End();
            return;
        }
        m_hierarchy.draw_properties();
        ImGui::End();
    }

    void SceneHierarchyPanel::delete_entity(Entity entity) {
        if (m_notification_center) {
            m_notification_center->open_confirm("delete_entity_" + std::to_string((uint32_t)entity.get_handle()),
                "Delete Entity?",
                "Are you sure you want to delete '" + entity.get_component<TagComponent>().tag + "'?",
                true,
                [this, entity]() {
                    if (m_selected_entity == entity)
                        m_selected_entity = {};
                    auto tag = entity.get_component<TagComponent>().tag; // Copy tag BEFORE destroying (duh)
                    m_context->destroy_entity(entity);
                    m_notification_center->push_toast(UI::ToastType::Info, "Entity Deleted", "Deleted " + tag);
                }
            );
        } else {
            if (m_selected_entity == entity)
                m_selected_entity = {};
            m_context->destroy_entity(entity);
        }
    }

    bool SceneHierarchyPanel::is_descendant(Entity entity, Entity ancestor) const {
        if (!entity.is_valid() || !ancestor.is_valid())
            return false;

        Entity current = ancestor;
        while (current.has_parent()) {
            current = current.get_parent();
            if (current == entity)
                return true;
        }
        return false;
    }

    void SceneHierarchyPanel::populate_selection_parent_set(const Entity child) {
        if (!child.is_valid())
            return;

        Entity parent = child.get_parent();
        if (parent.is_valid()) {
            m_selection_parent_set.emplace_back(parent);
            populate_selection_parent_set(parent);
        }
    }

    void SceneHierarchyPanel::draw_create_3d_object_menu(Entity parent) {
        if (!ImGui::BeginMenu("3D Object"))
            return;

        static constexpr std::pair<const char*, AssetHandle> primitives[] = {
            { "Cube",     BuiltinAssets::cube },
            { "Plane",    BuiltinAssets::plane },
            { "Sphere",   BuiltinAssets::sphere },
            { "Cylinder", BuiltinAssets::cylinder },
        };

        for (const auto& [label, handle] : primitives) {
            if (!ImGui::MenuItem(label))
                continue;

            Entity entity = parent.is_valid() ? m_context->create_child_for(parent, label)
                                              : m_context->create_entity(label);
            auto& mesh_renderer = entity.add_component<MeshRendererComponent>();
            mesh_renderer.mesh_handle = handle;
            mesh_renderer.mesh = PrimitiveMeshes::get(handle);
            m_selected_entity = entity;
        }
        ImGui::EndMenu();
    }

    void SceneHierarchyPanel::draw_entity_node(Entity entity) {
        auto& tag = entity.get_component<TagComponent>();
        bool has_children = entity.has_component<RelationshipComponent>() &&
                            !entity.get_component<RelationshipComponent>().children.empty();
        bool is_selected = m_selected_entity == entity;
        // m_selection_parent_set is repopulated every frame in on_imgui_render
        bool is_selection_ancestor = std::ranges::find(m_selection_parent_set, entity) != m_selection_parent_set.end();

        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                                   ((is_selected || is_selection_ancestor) ? ImGuiTreeNodeFlags_Selected : 0);
        if (!has_children)
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;

        // Ancestors of the selection get a dimmed version of the Selected header color, so a
        // collapsed parent hints "the selection is in here" without reading as the selection itself.
        int pushed_header_colors = 0;
        if (is_selection_ancestor && !is_selected) {
            for (ImGuiCol col : { ImGuiCol_Header, ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive }) {
                ImVec4 color = ImGui::GetStyleColorVec4(col);
                color.w *= 0.5f;
                ImGui::PushStyleColor(col, color);
                ++pushed_header_colors;
            }
        }

        bool opened = ImGui::TreeNodeEx((void*)(uint64_t)(uint32_t)entity.get_handle(), flags, "%s", tag.tag.c_str());

        if (pushed_header_colors > 0)
            ImGui::PopStyleColor(pushed_header_colors);

        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            m_selected_entity = entity;

        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            entt::entity handle = entity.get_handle();
            ImGui::SetDragDropPayload(
                "SCENE_ENTITY",
                &handle,
                sizeof(entt::entity)
            );
            ImGui::TextUnformatted(tag.tag.c_str());
            ImGui::EndDragDropSource();
        }

        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SCENE_ENTITY")) {
                if (payload->Data && payload->DataSize == sizeof(entt::entity)) {
                    entt::entity dropped_handle = *(entt::entity*)payload->Data;
                    Entity dropped_entity{ dropped_handle, m_context.get() };

                    // Safety checks
                    if (dropped_entity.is_valid() &&
                        dropped_entity != entity &&
                        !is_descendant(dropped_entity, entity)) {

                        dropped_entity.set_parent(entity);
                        if (m_context) m_context->mark_dirty();
                        }
                }
            }
            ImGui::EndDragDropTarget();
        }

        // Right-click context menu
        if (ImGui::BeginPopupContextItem()) {

            if (ImGui::MenuItem("Delete Entity")) {
                delete_entity(entity);
                ImGui::EndPopup();
                if (opened && has_children)
                    ImGui::TreePop();
                return;
            }

            if (ImGui::MenuItem("Create Child")) {
                Entity child = m_context->create_child_for(entity, "Child Entity");
                m_selected_entity = child;
            }
            draw_create_3d_object_menu(entity);

            if (ImGui::MenuItem("Create Prefab", nullptr, false, AssetPaths::has_project())) {
                std::string default_path =
                    (AssetPaths::asset_root() / "prefabs" / (tag.tag + ".hnp")).string();
                std::error_code prefab_ec;
                std::filesystem::create_directories(AssetPaths::asset_root() / "prefabs", prefab_ec);
                if (!default_path.empty()) {
                    SceneSerializer serializer(m_context);
                    serializer.serialize_entity_prefab(entity, default_path);
                    std::string register_error;
                    if (!AssetRegistry::register_file(default_path, register_error))
                        HN_WARN("Prefab isn't registered as an asset: {}", register_error);
                } else {
                    ImGui::OpenPopup("Save Prefab As...");
                    HN_CORE_WARN("No default path for prefab found and no custom path implementation yet");
                    if (m_notification_center)
                        m_notification_center->push_toast(UI::ToastType::Error, "Prefab Failed", "Could not create prefab.");
                }
            }

            if (ImGui::MenuItem("Duplicate Entity")) {
                m_context->duplicate_entity(entity);
            }

            ImGui::EndPopup();
        }

        // Recursively draw children
        if (opened && has_children) {
            auto& rel = entity.get_component<RelationshipComponent>();
            for (auto child_handle : rel.children) {
                Entity child_entity = { child_handle, m_context.get() };
                if (child_entity.is_valid())
                    draw_entity_node(child_entity);
            }
            ImGui::TreePop();
        }
    }

    static bool draw_vec3_control(const std::string& label, glm::vec3& values, float reset_value = 0.0f, float column_width = 0.0f) {
        ImGuiIO& io = ImGui::GetIO();
        auto extra_bold_font = io.Fonts->Fonts[1];

        bool changed = false;

        ImGui::PushID(label.c_str());

        ImGui::Columns(2);
        ImGui::SetColumnWidth(0, column_width > 0.0f ? column_width : UI::metric(UI::Metric::label_column));
        ImGui::Text("%s", label.c_str());
        ImGui::NextColumn();

        float line_height = ImGui::GetFontSize() + GImGui->Style.FramePadding.y * 2.0f;
        ImVec2 button_size = { line_height + UI::dp(3.0f), line_height };

        // The three drags share what's left of the column after the axis buttons, so the row never runs past
        // the panel edge. Spacing is zeroed first so PushMultiItemsWidths doesn't reserve gaps we don't draw.
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{ 0, 0 });
        ImGui::PushMultiItemsWidths(3, std::max(3.0f, ImGui::GetContentRegionAvail().x - button_size.x * 3.0f));

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{ 0.8f, 0.1f, 0.1f, 0.7f });
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{ 0.9f, 0.2f, 0.2f, 0.7f });
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{ 0.8f, 0.1f, 0.1f, 1.0f });
        ImGui::PushFont(extra_bold_font);
        if (ImGui::Button("X", button_size)) { values.x = reset_value; changed = true; } ImGui::SameLine();
        ImGui::PopFont();
        changed |= ImGui::DragFloat("##X", &values.x, 0.1f, 0.0f, 0.0f, "%.2f"); ImGui::SameLine();
        ImGui::PopItemWidth();
        ImGui::PopStyleColor(3);

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{ 0.1f, 0.8f, 0.1f, 0.7f });
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{ 0.2f, 0.9f, 0.2f, 0.7f });
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{ 0.1f, 0.8f, 0.1f, 1.0f });
        ImGui::PushFont(extra_bold_font);
        if (ImGui::Button("Y", button_size)) { values.y = reset_value; changed = true; } ImGui::SameLine();
        ImGui::PopFont();
        changed |= ImGui::DragFloat("##Y", &values.y, 0.1f, 0.0f, 0.0f, "%.2f"); ImGui::SameLine();
        ImGui::PopItemWidth();
        ImGui::PopStyleColor(3);

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{ 0.1f, 0.1f, 0.8f, 0.7f });
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{ 0.2f, 0.2f, 0.9f, 0.7f });
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{ 0.1f, 0.1f, 0.8f, 1.0f });
        ImGui::PushFont(extra_bold_font);
        if (ImGui::Button("Z", button_size)) { values.z = reset_value; changed = true; } ImGui::SameLine();
        ImGui::PopFont();
        changed |= ImGui::DragFloat("##Z", &values.z, 0.1f, 0.0f, 0.0f, "%.2f");
        ImGui::PopItemWidth();
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar();

        ImGui::Columns(1);
        ImGui::PopID();

        return changed;
    }

    template<typename T, typename UIFunction>
    static bool draw_component(const std::string& label, Entity entity, UIFunction ui_function) {
        static_assert(std::is_same_v<std::invoke_result_t<UIFunction, T&>, bool>, "UI function must return bool");
        const ImGuiTreeNodeFlags flags =
            ImGuiTreeNodeFlags_DefaultOpen |
            ImGuiTreeNodeFlags_SpanAvailWidth |
            ImGuiTreeNodeFlags_Framed |
            ImGuiTreeNodeFlags_FramePadding;

        if (!entity.has_component<T>())
            return false;

        bool changed = false;

        auto& component = entity.get_component<T>();
        // Right edge of the content area, so the settings button can sit flush against it (not half past it).
        const float content_right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, UI::dp(ImVec2{ 4, 4 }));
        float line_height = ImGui::GetFontSize() + GImGui->Style.FramePadding.y * 2.0f;
        ImGui::Separator();
        bool open = ImGui::TreeNodeEx((void*)typeid(T).hash_code(), flags, "%s", label.c_str());
        ImGui::PopStyleVar();

        ImGui::SameLine(content_right - line_height);
        if (ImGui::Button("+", ImVec2(line_height, line_height)))
            ImGui::OpenPopup("Component Settings");

        bool remove_component = false;
        if (ImGui::BeginPopup("Component Settings")) {
            if (ImGui::MenuItem("Remove Component"))
                remove_component = true;
            ImGui::EndPopup();
        }

        if (open) {
            changed |= ui_function(component);
            ImGui::TreePop();
        }

        if (remove_component) {
            entity.remove_component<T>();
            changed = true;
        }

        return changed;
    }

void SceneHierarchyPanel::draw_components(Entity entity) {
        bool scene_changed = false;

        if (entity.has_component<TagComponent>()) {
            auto& tag = entity.get_component<TagComponent>().tag;

            char buffer[256];
            memset(buffer, 0, sizeof(buffer));
            strcpy(buffer, tag.c_str());
            // Name field takes whatever the Add Component button leaves, so the row fits at any panel width.
            const ImGuiStyle& style = ImGui::GetStyle();
            const float add_button_w = ImGui::CalcTextSize("Add Component").x + style.FramePadding.x * 2.0f;
            ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - add_button_w - style.ItemSpacing.x));
            if (ImGui::InputText("##Tag", buffer, sizeof(buffer))) {
                tag = std::string(buffer);
                scene_changed = true;
            }
        }

        ImGui::SameLine();
        ImGui::PushItemWidth(-1);
        if (ImGui::Button("Add Component"))
            ImGui::OpenPopup("Add Component");

        if (ImGui::BeginPopup("Add Component")) {

            if (!m_selected_entity.has_component<TransformComponent>()) {
                if (ImGui::MenuItem("Transform Component")) {
                    entity.add_component<TransformComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<SpriteRendererComponent>()) {
                if (ImGui::MenuItem("Sprite Renderer")) {
                    entity.add_component<SpriteRendererComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<MeshRendererComponent>()) {
                if (ImGui::MenuItem("Mesh Renderer")) {
                    entity.add_component<MeshRendererComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<CircleRendererComponent>()) {
                if (ImGui::MenuItem("Circle Renderer")) {
                    entity.add_component<CircleRendererComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<LineRendererComponent>()) {
                if (ImGui::MenuItem("Line Renderer")) {
                    entity.add_component<LineRendererComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<TextRendererComponent>()) {
                if (ImGui::MenuItem("Text Renderer")) {
                    entity.add_component<TextRendererComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<IconRendererComponent>()) {
                if (ImGui::MenuItem("Icon Renderer")) {
                    entity.add_component<IconRendererComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<CameraComponent>()) {
                if (ImGui::MenuItem("Camera Component")) {
                    entity.add_component<CameraComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<NativeScriptComponent>()) {
                if (ImGui::MenuItem("Native Script Component")) {
                    entity.add_component<NativeScriptComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<ScriptComponent>()) {
                if (ImGui::MenuItem("Script Component")) {
                    entity.add_component<ScriptComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<BoxCollider2DComponent>()) {
                if (ImGui::MenuItem("Box Collider 2D")) {
                    entity.add_component<BoxCollider2DComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<CircleCollider2DComponent>()) {
                if (ImGui::MenuItem("Circle Collider 2D")) {
                    entity.add_component<CircleCollider2DComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<RigidbodyComponent>()) {
                if (ImGui::MenuItem("Rigidbody 3D")) {
                    entity.add_component<RigidbodyComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<BoxCollider3DComponent>()) {
                if (ImGui::MenuItem("Box Collider 3D")) {
                    entity.add_component<BoxCollider3DComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<SphereCollider3DComponent>()) {
                if (ImGui::MenuItem("Sphere Collider 3D")) {
                    entity.add_component<SphereCollider3DComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<CapsuleCollider3DComponent>()) {
                if (ImGui::MenuItem("Capsule Collider 3D")) {
                    entity.add_component<CapsuleCollider3DComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<AudioSourceComponent>()) {
                if (ImGui::MenuItem("Audio Source Component")) {
                    entity.add_component<AudioSourceComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<ClothComponent>()) {
                if (ImGui::MenuItem("Cloth")) {
                    entity.add_component<ClothComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<SkyboxComponent>()) {
                if (ImGui::MenuItem("Skybox Component")) {
                    entity.add_component<SkyboxComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<PointLightComponent>()) {
                if (ImGui::MenuItem("Point Light Component")) {
                    entity.add_component<PointLightComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<DirectionalLightComponent>()) {
                if (ImGui::MenuItem("Directional Light Component")) {
                    entity.add_component<DirectionalLightComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!m_selected_entity.has_component<SpotLightComponent>()) {
                if (ImGui::MenuItem("Spot Light Component")) {
                    entity.add_component<SpotLightComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }

            const bool has_parent = entity.has_parent();

            if (has_parent) {
                ImGui::BeginDisabled();
            }

            if (!m_selected_entity.has_component<Rigidbody2DComponent>()) {
                if (ImGui::MenuItem("Rigidbody 2D")) {
                    entity.add_component<Rigidbody2DComponent>();
                    scene_changed = true;
                    ImGui::CloseCurrentPopup();
                }
            }

            if (has_parent) {
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip(
                        "Rigidbody2D entities must be world-space roots.\n"
                        "Remove the parent before adding Rigidbody2D."
                    );
                }
            }

            ImGui::EndPopup();
        }

        ImGui::PopItemWidth();

        scene_changed |= draw_component<TransformComponent>("Transform", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= draw_vec3_control("Translation", component.translation);

            glm::vec3 rotation = glm::degrees(component.rotation);
            changed |= draw_vec3_control("Rotation", rotation);
            if (changed) {
                component.rotation = glm::radians(rotation);
            }

            glm::vec3 old_scale = component.scale;
            changed |= draw_vec3_control("Scale", component.scale, 1.0f);
            if (component.scale != old_scale) {
                component.collider_dirty = true;
            }

            if (changed)
                component.dirty = true;

            return changed;
        });

        scene_changed |= draw_component<CameraComponent>("Camera", entity, [](auto& component) -> bool {
            bool changed = false;
            auto& camera = component.camera;

            int curr_projection_index = (int)component.projection_type;
            const char* projection_type[] = { "Orthographic", "Perspective" };
            if (ImGui::BeginCombo("Projection", projection_type[curr_projection_index])) {
                for (int i = 0; i < 2; i++) {
                    bool is_selected = (curr_projection_index == i);
                    if (ImGui::Selectable(projection_type[i], is_selected)) {
                        if (component.projection_type != (CameraComponent::ProjectionType)i) {
                            component.projection_type = (CameraComponent::ProjectionType)i;

                            float current_aspect_ratio = component.camera->get_aspect_ratio();
                            component.update_projection(current_aspect_ratio);
                            changed = true;
                        }
                    }
                    if (is_selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            if (component.projection_type == CameraComponent::ProjectionType::Orthographic) {
                bool proj_changed = false;
                proj_changed |= ImGui::DragFloat("Orthographic Size", &component.orthographic_size, 0.1f, 0.0f, 100.0f);
                proj_changed |= ImGui::DragFloat("Near Clip", &component.orthographic_near, 0.01f, 0.0f, 100.0f);
                proj_changed |= ImGui::DragFloat("Far Clip", &component.orthographic_far, 0.01f, 0.0f, 100.0f);

                if (proj_changed && camera) {
                    if (auto ortho_cam = dynamic_cast<OrthographicCamera*>(camera.get())) {
                        ortho_cam->set_size(component.orthographic_size);
                        ortho_cam->set_near_clip(component.orthographic_near);
                        ortho_cam->set_far_clip(component.orthographic_far);
                    }
                    changed = true;
                }
            }

            if (component.projection_type == CameraComponent::ProjectionType::Perspective) {
                bool proj_changed = false;
                proj_changed |= ImGui::DragFloat("FOV", &component.perspective_fov, 1.0f, 1.0f, 179.0f);
                proj_changed |= ImGui::DragFloat("Near Clip", &component.perspective_near, 0.01f, 0.01f, 100.0f);
                proj_changed |= ImGui::DragFloat("Far Clip", &component.perspective_far, 1.0f, 1.0f, 10000.0f);

                if (proj_changed && camera) {
                    if (auto persp_cam = dynamic_cast<PerspectiveCamera*>(camera.get())) {
                        persp_cam->set_fov(component.perspective_fov);
                        persp_cam->set_near_clip(component.perspective_near);
                        persp_cam->set_far_clip(component.perspective_far);
                    }
                    changed = true;
                }
            }

            changed |= ImGui::Checkbox("Primary", &component.primary);
            if (ImGui::DragFloat("Exposure", &component.exposure, 0.01f, 0.0f, 10.0f)) {
                if (camera) {
                    if (auto persp_cam = dynamic_cast<PerspectiveCamera*>(camera.get())) {
                        persp_cam->set_exposure(component.exposure);
                    } else if (auto ortho_cam = dynamic_cast<OrthographicCamera*>(camera.get())) {
                        ortho_cam->set_exposure(component.exposure);
                    }
                }
                changed = true;
            }
            return changed;
        });

        scene_changed |= draw_component<SpriteRendererComponent>("Sprite Renderer", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::ColorEdit4("Color", glm::value_ptr(component.color));

            ImGui::Button("Texture", ImVec2(UI::em(5.5f), 0.0f));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                        const char* path_str = (const char*)payload->Data;
                        std::filesystem::path path = path_str;

                        std::filesystem::path texture_path = AssetPaths::asset_root() / path;
                        Ref<Texture2D> texture = Texture2D::create(texture_path.string());

                        component.sprite = Sprite::create_from_texture(texture, 8.0f);
                        component.sprite_path = texture_path;
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (component.sprite) {
                Sprite& sprite = *component.sprite;

                float ppu = sprite.get_pixels_per_unit();
                if (ImGui::DragFloat("Pixels Per Unit", &ppu, 0.1f, 0.01f, 1000.0f)) {
                    sprite.set_pixels_per_unit(ppu);
                    changed = true;
                }

                glm::vec2 pivot = sprite.get_pivot();
                if (ImGui::DragFloat2("Pivot", glm::value_ptr(pivot), 0.01f, 0.0f, 1.0f)) {
                    pivot.x = glm::clamp(pivot.x, 0.0f, 1.0f);
                    pivot.y = glm::clamp(pivot.y, 0.0f, 1.0f);
                    sprite.set_pivot(pivot);
                    changed = true;
                }

                if (ImGui::TreeNodeEx("Sprite Info", ImGuiTreeNodeFlags_DefaultOpen)) {
                    // info only, not dirty
                    glm::ivec2 px_min  = sprite.get_pixel_min();
                    glm::ivec2 px_size = sprite.get_pixel_size();
                    glm::vec2  world_size = sprite.get_world_size();

                    ImGui::Text("Pixel Rect: min=(%d, %d), size=(%d, %d)",
                                px_min.x, px_min.y, px_size.x, px_size.y);
                    ImGui::Text("World Size: (%.3f, %.3f)",
                                world_size.x, world_size.y);
                    ImGui::TreePop();
                }
            } else {
                ImGui::TextDisabled("No sprite assigned");
            }

            return changed;
        });

        scene_changed |= draw_component<MeshRendererComponent>("Mesh Renderer", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::ColorEdit4("Color", glm::value_ptr(component.color));

            ImGui::Button("Mesh", ImVec2(UI::em(5.5f), 0.0f));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                        const char* path_str = (const char*)payload->Data;
                        std::filesystem::path path = path_str;
                        std::filesystem::path mesh_path = AssetPaths::asset_root() / path;

                        component.async_load_handle = load_gltf_mesh_async(mesh_path.string(), {});
                        component.mesh_path = mesh_path;
                        component.mesh_handle = {};   // the handle would win over the path on load
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (component.mesh) {
                Mesh& mesh = *component.mesh;

                if (ImGui::TreeNodeEx("Mesh Info", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::Text("Name: %s", mesh.get_name().c_str());
                    ImGui::Text("# of Submeshes: %d", mesh.get_submeshes().size());
                    ImGui::TreePop();
                }
            }

            return changed;
        });

        scene_changed |= draw_component<CircleRendererComponent>("Circle Renderer", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::ColorEdit4("Color", glm::value_ptr(component.color));

            ImGui::Button("Texture", ImVec2(UI::em(5.5f), 0.0f));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                        const char* path_str = (const char*)payload->Data;
                        std::filesystem::path path = path_str;
                        std::filesystem::path texture_path = AssetPaths::asset_root() / path;
                        component.texture_path = texture_path;
                        component.texture = Texture2D::create(texture_path.string());
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            changed |= ImGui::DragFloat("Thickness", &component.thickness, 0.025f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Fade", &component.fade, 0.001f, 0.0f, 1.0f);

            return changed;
        });

        scene_changed |= draw_component<LineRendererComponent>("Line Renderer", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::ColorEdit4("Color", glm::value_ptr(component.color));

            ImGui::Button("Texture", ImVec2(UI::em(5.5f), 0.0f));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                        const char* path_str = (const char*)payload->Data;
                        std::filesystem::path path = path_str;
                        std::filesystem::path texture_path = AssetPaths::asset_root() / path;
                        component.texture_path = texture_path;
                        component.texture = Texture2D::create(texture_path.string());
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            changed |= ImGui::DragFloat("Fade", &component.fade, 0.001f, 0.0f, 1.0f);
            return changed;
        });

        scene_changed |= draw_component<TextRendererComponent>("Text Renderer", entity, [](auto& component) -> bool {
            bool changed = false;

            static char text_buf[1024];
            strncpy(text_buf, component.text.c_str(), sizeof(text_buf) - 1);
            text_buf[sizeof(text_buf) - 1] = '\0';
            if (ImGui::InputTextMultiline("Text", text_buf, sizeof(text_buf))) {
                component.text = text_buf;
                changed = true;
            }

            changed |= ImGui::ColorEdit4("Color", glm::value_ptr(component.color));
            changed |= ImGui::DragFloat("Font Size", &component.font_size, 1.0f, 1.0f, 512.0f);
            changed |= ImGui::DragFloat("Line Spacing", &component.line_spacing, 0.01f, 0.1f, 10.0f);

            std::string font_label = component.font_path.empty() ? "None" : component.font_path.filename().string();
            ImGui::Button(font_label.c_str(), ImVec2(UI::em(11.0f), 0.0f));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                        const char* path_str = (const char*)payload->Data;
                        component.font_path = AssetPaths::asset_root() / path_str;
                        component.font_data.reset(); // force reload on next draw
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            return changed;
        });

        scene_changed |= draw_component<IconRendererComponent>("Icon Renderer", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::ColorEdit4("Tint", glm::value_ptr(component.color));

            std::string icon_label = component.icon_path.empty() ? "None" : component.icon_path.filename().string();
            ImGui::Button(icon_label.c_str(), ImVec2(UI::em(11.0f), 0.0f));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                        const char* path_str = (const char*)payload->Data;
                        component.icon_path = AssetPaths::asset_root() / path_str;
                        component.icon_data.reset(); // force reload on next draw
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            return changed;
        });

        scene_changed |= draw_component<NativeScriptComponent>("Native Script", entity, [](auto& component) -> bool {
            bool changed = false;

            std::string display_name = component.script_name.empty() ? "None" : component.script_name;
            ImGui::Text("Script: %s", display_name.c_str());

            ImGui::Button("Drop Script Here", ImVec2(UI::em(11.0f), 0.0f));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                        const char* path_str = (const char*)payload->Data;
                        std::filesystem::path path = path_str;

                        std::string script_name = path.stem().string();

                        if (ScriptRegistry::get().has_script(script_name)) {
                            component.bind_by_name(script_name);
                            changed = true;
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (ImGui::BeginCombo("Available Scripts", display_name.c_str())) {
                auto script_names = ScriptRegistry::get().get_all_script_names();
                for (const auto& name : script_names) {
                    bool is_selected = (component.script_name == name);
                    if (ImGui::Selectable(name.c_str(), is_selected)) {
                        component.bind_by_name(name);
                        changed = true;
                    }
                    if (is_selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            return changed;
        });

        scene_changed |= draw_component<ScriptComponent>("Script", entity, [&](auto& component) -> bool {
            bool changed = false;

            std::string display_name = component.script_name.empty() ? "None" : component.script_name;
            ImGui::Text("Script: %s", display_name.c_str());

            ImGui::Button("Drop Script Here", ImVec2(UI::em(11.0f), 0.0f));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    const char* path_str = (const char*)payload->Data;
                    std::filesystem::path path = path_str;
                    const auto& ext = path.extension();

                    if (ext == ".cs") {
                        const std::string new_name = path.stem().string();
                        if (component.script_name != new_name) {
                            component.script_name = new_name;
                            changed = true;
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (ImGui::BeginCombo("Available Scripts", display_name.c_str())) {
                const std::filesystem::path cs_dir = AssetPaths::scripts_dir();
                if (std::filesystem::exists(cs_dir)) {
                    for (auto& entry : std::filesystem::directory_iterator(cs_dir)) {
                        if (entry.path().extension() == ".cs") {
                            std::string name = entry.path().stem().string();
                            bool is_selected = (component.script_name == name);
                            if (ImGui::Selectable(name.c_str(), is_selected)) {
                                if (component.script_name != name) {
                                    component.script_name = name;
                                    changed = true;
                                }
                            }
                            if (is_selected) ImGui::SetItemDefaultFocus();
                        }
                    }
                }
                ImGui::EndCombo();
            }

            /*
            if (entity.get_scene()) {
                auto defaults = ScriptPropertiesLoader::load_from_file(component.script_name);

                if (!defaults.empty()) {
                    ImGui::Separator();
                    ImGui::Text("Script Properties");

                    for (auto& [name, default_value] : defaults) {
                        ImGui::PushID(name.c_str());

                        auto it = component.property_overrides.find(name);
                        bool has_override = it != component.property_overrides.end();

                        if (std::holds_alternative<float>(default_value)) {
                            float value = has_override
                                ? std::get<float>(it->second)
                                : std::get<float>(default_value);

                            if (ImGui::DragFloat(name.c_str(), &value, 0.1f)) {
                                component.property_overrides[name] = value;
                                changed = true;
                            }

                        } else if (std::holds_alternative<bool>(default_value)) {
                            bool value = has_override
                                ? std::get<bool>(it->second)
                                : std::get<bool>(default_value);

                            if (ImGui::Checkbox(name.c_str(), &value)) {
                                component.property_overrides[name] = value;
                                changed = true;
                            }

                        } else if (std::holds_alternative<std::string>(default_value)) {
                            std::string value = has_override
                                ? std::get<std::string>(it->second)
                                : std::get<std::string>(default_value);

                            char buffer[256];
                            memset(buffer, 0, sizeof(buffer));
                            strncpy(buffer, value.c_str(), sizeof(buffer) - 1);

                            if (ImGui::InputText(name.c_str(), buffer, sizeof(buffer))) {
                                component.property_overrides[name] = std::string(buffer);
                                changed = true;
                            }
                        }

                        if (has_override) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Reset")) {
                                component.property_overrides.erase(name);
                                changed = true;
                            }
                        }

                        ImGui::PopID();
                    }
                }
            }

            if (!component.property_overrides.empty()) {
                ImGui::Separator();

                if (ImGui::Button("Apply as Defaults")) {
                    std::string error;
                    if (ScriptPropertiesWriter::write_defaults(
                            component.script_name,
                            component.property_overrides,
                            &error)) {

                        component.property_overrides.clear();
                        ScriptPropertiesLoader::invalidate_cache(component.script_name);
                        changed = true;
                    }
                }
            }
            */

            return changed;
        });

        scene_changed |= draw_component<Rigidbody2DComponent>("Rigidbody2D", entity, [](auto& component) -> bool {
            bool changed = false;

            const char* body_type[] = { "Static", "Dynamic", "Kinematic" };
            const char* curr_body_type = body_type[(int)component.body_type];
            if (ImGui::BeginCombo("Body Type", curr_body_type)) {
                for (int i = 0; i < 3; i++) {
                    bool is_selected = (curr_body_type == body_type[i]);
                    if (ImGui::Selectable(body_type[i], is_selected)) {
                        if (component.body_type != (Rigidbody2DComponent::BodyType)i) {
                            component.body_type = (Rigidbody2DComponent::BodyType)i;
                            changed = true;
                        }
                    }
                    if (is_selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            changed |= ImGui::Checkbox("Fixed Rotation", &component.fixed_rotation);
            return changed;
        });

        scene_changed |= draw_component<BoxCollider2DComponent>("Box Collider 2D", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::DragFloat2("Offset", glm::value_ptr(component.offset), 0.1f, 0.0f, 100.0f);
            changed |= ImGui::DragFloat2("Size", glm::value_ptr(component.size), 0.1f, 0.0f, 100.0f);

            changed |= ImGui::DragFloat("Density", &component.density, 0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Friction", &component.friction, 0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Restitution", &component.restitution, 0.01f, 0.0f, 1.0f);

            return changed;
        });

        scene_changed |= draw_component<CircleCollider2DComponent>("Circle Collider 2D", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::DragFloat2("Offset", glm::value_ptr(component.offset), 0.1f, 0.0f, 100.0f);
            changed |= ImGui::DragFloat("Radius", &component.radius, 0.1f, 0.0f, 100.0f);

            changed |= ImGui::DragFloat("Density", &component.density, 0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Friction", &component.friction, 0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Restitution", &component.restitution, 0.01f, 0.0f, 1.0f);

            return changed;
        });

        scene_changed |= draw_component<RigidbodyComponent>("Rigidbody 3D", entity, [](auto& component) -> bool {
            bool changed = false;

            const char* type_strings[] = { "Static", "Dynamic", "Kinematic" };
            int type_index = (int)component.body_type;
            if (ImGui::Combo("Body Type", &type_index, type_strings, 3)) {
                component.body_type = (RigidbodyComponent::BodyType)type_index;
                changed = true;
            }

            changed |= ImGui::DragFloat("Mass",             &component.mass,             0.1f, 0.001f, 10000.0f);
            changed |= ImGui::DragFloat("Friction",         &component.friction,         0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Restitution",      &component.restitution,      0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Linear Damping",   &component.linear_damping,   0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Angular Damping",  &component.angular_damping,  0.01f, 0.0f, 1.0f);
            changed |= ImGui::Checkbox("Gravity",           &component.gravity_factor);
            changed |= ImGui::Checkbox("Is Sensor",         &component.is_sensor);

            return changed;
        });

        scene_changed |= draw_component<BoxCollider3DComponent>("Box Collider 3D", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::DragFloat3("Offset",    glm::value_ptr(component.offset),    0.01f);
            changed |= ImGui::DragFloat3("Half Size", glm::value_ptr(component.half_size), 0.01f, 0.001f);
            changed |= ImGui::DragFloat("Friction",   &component.friction,    0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Restitution",&component.restitution, 0.01f, 0.0f, 1.0f);

            return changed;
        });

        scene_changed |= draw_component<SphereCollider3DComponent>("Sphere Collider 3D", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::DragFloat3("Offset", glm::value_ptr(component.offset), 0.01f);
            changed |= ImGui::DragFloat("Radius",        &component.radius,      0.01f, 0.001f);
            changed |= ImGui::DragFloat("Friction",      &component.friction,    0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Restitution",   &component.restitution, 0.01f, 0.0f, 1.0f);

            return changed;
        });

        scene_changed |= draw_component<CapsuleCollider3DComponent>("Capsule Collider 3D", entity, [](auto& component) -> bool {
            bool changed = false;

            changed |= ImGui::DragFloat3("Offset",       glm::value_ptr(component.offset), 0.01f);
            changed |= ImGui::DragFloat("Radius",        &component.radius,      0.01f, 0.001f);
            changed |= ImGui::DragFloat("Half Height",   &component.half_height, 0.01f, 0.001f);
            changed |= ImGui::DragFloat("Friction",      &component.friction,    0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Restitution",   &component.restitution, 0.01f, 0.0f, 1.0f);

            return changed;
        });

        scene_changed |= draw_component<AudioSourceComponent>("Audio Source Component", entity, [](auto& component) -> bool {
            bool changed = false;

            std::string label = component.file_path.empty()
                    ? std::string("Drop Audio Here")
                    : component.file_path.filename().string();

            ImGui::Text("Clip:");
            ImGui::SameLine();
            ImGui::Button(label.c_str(), ImVec2(UI::em(11.0f), 0.0f));

            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                        const char* path_str = (const char*)payload->Data;
                        std::filesystem::path path = path_str;

                        if (path.extension() == ".wav") {
                            auto new_path = AssetPaths::asset_root() / path;
                            if (component.file_path != new_path) {
                                component.file_path = new_path;
                                changed = true;
                            }
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }

            changed |= ImGui::DragFloat("Volume", &component.volume, 0.01f, 0.0f, 1.0f);
            changed |= ImGui::DragFloat("Pitch",  &component.pitch,  0.01f, 0.1f, 3.0f);
            changed |= ImGui::Checkbox("Loop", &component.loop);
            changed |= ImGui::Checkbox("Play On Scene Start", &component.play_on_scene_start);

            return changed;
        });

        scene_changed |= draw_component<ClothComponent>("Cloth", entity, [](auto& component) -> bool {
            bool changed = false;

            int w = (int)component.grid_width;
            int h = (int)component.grid_height;
            int s = (int)component.substeps;

            if (ImGui::DragInt("Grid Width",  &w, 1, 8, 512)) { component.grid_width  = (uint32_t)w; changed = true; }
            if (ImGui::DragInt("Grid Height", &h, 1, 8, 512)) { component.grid_height = (uint32_t)h; changed = true; }
            if (ImGui::DragInt("Substeps",    &s, 1, 1,  32)) { component.substeps    = (uint32_t)s; changed = true; }

            return changed;
        });

        scene_changed |= draw_component<DirectionalLightComponent>("Directional Light", entity, [](auto& component) -> bool {
            bool changed = false;
            changed |= ImGui::ColorEdit3("Color", glm::value_ptr(component.color));
            changed |= ImGui::DragFloat("Intensity", &component.intensity, 0.01f, 0.0f, 100.0f);
            changed |= ImGui::Checkbox("Enabled", &component.enabled);
            changed |= ImGui::Checkbox("Shadows", &component.shadows);
            return changed;
        });

        scene_changed |= draw_component<SkyboxComponent>("Skybox", entity, [](auto& component) -> bool {
            bool changed = false;
            ImGui::Button("HDRI Texture", ImVec2(UI::em(5.5f), 0.0f));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                    if (payload->IsDelivery() && payload->Data && payload->DataSize > 0) {
                        const char* path_str = (const char*)payload->Data;
                        std::filesystem::path path = path_str;
                        std::filesystem::path texture_path = AssetPaths::asset_root() / path;
                        component.update_file_synchronous(texture_path);
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (component.is_loaded()) {
                auto& path = component.get_file_path();

                if (ImGui::TreeNodeEx("Texture Info", ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::Text("Name: %s", path.stem().string().c_str());
                    ImGui::TreePop();
                }
            }
            changed |= ImGui::DragFloat("Intensity", &component.intensity, 0.01f, 0.0f, 3.0f);
            changed |= ImGui::Checkbox("Enabled", &component.active);
            return changed;
        });

        scene_changed |= draw_component<PointLightComponent>("Point Light", entity, [](auto& component) -> bool {
            bool changed = false;
            changed |= ImGui::ColorEdit3("Color", glm::value_ptr(component.color));
            changed |= ImGui::DragFloat("Intensity", &component.intensity, 0.01f, 0.0f, 100.0f);
            changed |= ImGui::DragFloat("Range", &component.range, 0.1f, 0.0f, 1000.0f);
            changed |= ImGui::Checkbox("Enabled", &component.enabled);
            changed |= ImGui::Checkbox("Shadows", &component.shadows);
            return changed;
        });

        scene_changed |= draw_component<SpotLightComponent>("Spot Light", entity, [](auto& component) -> bool {
            bool changed = false;
            changed |= ImGui::ColorEdit3("Color", glm::value_ptr(component.color));
            changed |= ImGui::DragFloat("Intensity", &component.intensity, 0.01f, 0.0f, 100.0f);
            changed |= ImGui::DragFloat("Range", &component.range, 0.1f, 0.0f, 1000.0f);
            changed |= ImGui::DragFloat("Inner Angle", &component.inner_angle, 0.1f, 0.0f, 90.0f);
            changed |= ImGui::DragFloat("Outer Angle", &component.outer_angle, 0.1f, 0.0f, 90.0f);
            changed |= ImGui::Checkbox("Enabled", &component.enabled);
            changed |= ImGui::Checkbox("Shadows", &component.shadows);
            return changed;
        });

        if (scene_changed && m_context) {
            m_context->mark_dirty();
        }
    }
}
