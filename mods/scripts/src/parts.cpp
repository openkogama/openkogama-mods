#include "parts.h"
#include "game.h"
#include "okmod.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

namespace parts {
    namespace {
        constexpr int CheckEvery = 12;
        constexpr int KeepEvery = 6;
        constexpr float FarRadius = 1000.0f;
        constexpr size_t PartLimit = 32;
        constexpr float Slack = 0.02f;
        constexpr float Tucked = 0.001f;
        constexpr float Behind = 0.05f;
        const char* const Filter = "UnityEngine.MeshFilter";
        const char* const FilterType = "UnityEngine.MeshFilter, UnityEngine.CoreModule";
        const char* const RendererType = "UnityEngine.MeshRenderer, UnityEngine.CoreModule";
        const char* const ColliderType = "UnityEngine.BoxCollider, UnityEngine.PhysicsModule";

        struct Part {
            Cut cut;
            int pivot = 0;
            float rotation[4] = {0, 0, 0, 1};
            float offset[3] = {0, 0, 0};
        };

        struct Piece {
            int object;
            int mesh;
            int filter;
        };

        struct Chunk {
            int source = 0;
            int vertices = 0;
            int rest = 0;
        };

        struct Model {
            std::string script;
            std::map<std::string, Part> parts;
            std::map<int, Chunk> chunks;
            std::vector<Piece> pieces;
            float scale = 1;
            bool dirty = true;
        };

        const OkMod* api = nullptr;
        std::map<int, Model> models;
        std::map<std::pair<int, std::string>, std::string> limbs;
        std::map<int, std::string> ghosts;
        std::map<int, std::string> fars;
        int frames = 0;
        int kept = 0;

        ok_object Call(ok_object self, const char* type, const char* method) {
            return self ? (ok_object)api->invoke(self, type, method, 0, nullptr, "", 'o') : 0;
        }

        bool Flag(int64_t value) { return (value & 0xFF) != 0; }

        void Give(ok_object self, const char* type, const char* method, ok_object value) {
            int64_t argument = (int64_t)value;
            api->invoke(self, type, method, 1, &argument, "o", 'v');
        }

        void Place(ok_object transform, const char* method, const void* value) {
            int64_t argument = (int64_t)(uintptr_t)value;
            api->invoke(transform, "UnityEngine.Transform", method, 1, &argument, "p", 'v');
        }

        void Destroy(int id) {
            ok_object object = id ? game::ById(id) : 0;
            if (!game::Alive(object)) return;
            int64_t argument = (int64_t)object;
            api->invoke(0, "UnityEngine.Object", "Destroy", 1, &argument, "o", 'v');
        }

        ok_object Created(const std::string& name) {
            int64_t argument = (int64_t)(uintptr_t)name.c_str();
            return api->new_object("UnityEngine.GameObject", 1, &argument, "s");
        }

        ok_object Added(ok_object object, const char* type) {
            int64_t argument = (int64_t)game::TypeOf(type);
            return argument ? (ok_object)api->invoke(object, "UnityEngine.GameObject", "AddComponent", 1, &argument, "o", 'o') : 0;
        }

        ok_object Skin(ok_object filter) {
            int64_t argument = (int64_t)game::TypeOf(RendererType);
            return argument ? (ok_object)api->invoke(filter, "UnityEngine.Component", "GetComponent", 1, &argument, "o", 'o') : 0;
        }

        void Under(ok_object child, ok_object parent) {
            int64_t arguments[] = {(int64_t)parent, 0};
            api->invoke(child, "UnityEngine.Transform", "SetParent", 2, arguments, "oi", 'v');
        }

        template <class T>
        std::vector<T> List(ok_object mesh, const char* method) {
            ok_object array = Call(mesh, "UnityEngine.Mesh", method);
            const T* data = array ? static_cast<const T*>(api->array_data(array)) : nullptr;
            return data ? std::vector<T>(data, data + api->array_length(array)) : std::vector<T>{};
        }

        ok_object Copy(ok_object mesh, const std::vector<int>& triangles) {
            int64_t argument = (int64_t)mesh;
            ok_object copy = (ok_object)api->invoke(0, "UnityEngine.Object", "Instantiate", 1, &argument, "o", 'o');
            ok_object array = copy ? api->array_new("System.Int32", (int)triangles.size()) : 0;
            int* data = array ? static_cast<int*>(api->array_data(array)) : nullptr;
            if (!data) return 0;
            if (!triangles.empty()) std::memcpy(data, triangles.data(), triangles.size() * sizeof(int));
            Give(copy, "UnityEngine.Mesh", "set_triangles", array);
            return copy;
        }

        bool Cell(const ok_vec3* corners, float scale, float* cell) {
            const ok_vec3 &a = corners[0], &b = corners[1], &c = corners[2];
            const float u[3] = {b.x - a.x, b.y - a.y, b.z - a.z}, v[3] = {c.x - a.x, c.y - a.y, c.z - a.z};
            const float normal[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
            const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
            if (!(length > 0)) return false;
            const float middle[3] = {(a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3, (a.z + b.z + c.z) / 3};
            for (int i = 0; i < 3; i++) cell[i] = std::round(middle[i] - normal[i] / length * Behind) * scale;
            return true;
        }

        bool Inside(const Cut& cut, const ok_vec3* corners, float scale) {
            float middle[3] = {0, 0, 0};
            if (!Cell(corners, scale, middle)) return false;
            for (int i = 0; i < 3; i++)
                if (middle[i] <= cut.low[i] || middle[i] >= cut.high[i]) return false;
            for (int c = 0; c < 3; c++) {
                const float at[3] = {corners[c].x * scale, corners[c].y * scale, corners[c].z * scale};
                for (int i = 0; i < 3; i++) {
                    if (at[i] < cut.low[i] - Slack || at[i] > cut.high[i] + Slack) return false;
                }
            }
            if (cut.axis < 0 || cut.radius <= 0) return true;
            float away = 0;
            for (int i = 0; i < 3; i++) {
                if (i == cut.axis) continue;
                float apart = middle[i] - (cut.low[i] + cut.high[i]) / 2;
                away += apart * apart;
            }
            return away <= cut.radius * cut.radius;
        }

        std::vector<ok_object> Filters(int id) {
            std::vector<ok_object> filters;
            ok_object model = game::Object(id);
            if (!model || !api->is_a(model, "MVCubeModelBase")) return filters;
            ok_object array = Call(model, "MVCubeModelBase", "get_MeshFilters");
            const ok_object* data = array ? static_cast<const ok_object*>(api->array_data(array)) : nullptr;
            int count = data ? api->array_length(array) : 0;
            for (int i = 0; i < count; i++)
                if (game::Alive(data[i])) filters.push_back(data[i]);
            return filters;
        }

        int Colliders(int id, bool on) {
            std::vector<ok_object> filters = Filters(id);
            if (filters.empty()) return 0;
            int64_t type = (int64_t)game::TypeOf(ColliderType);
            if (!type) return -1;
            int64_t flag = on ? 1 : 0;
            int count = 0;
            for (ok_object filter : filters) {
                ok_object collider = (ok_object)api->invoke(filter, "UnityEngine.Component", "GetComponent", 1, &type, "o", 'o');
                if (!game::Alive(collider)) continue;
                api->invoke(collider, "UnityEngine.Collider", "set_enabled", 1, &flag, "i", 'v');
                count++;
            }
            return count;
        }

        void Reveal(ok_object model) {
            if (Flag(api->invoke(model, "MVCubeModelInstance", "get_IsVisibleSet", 0, nullptr, "", 'i'))) return;
            int64_t on = 1;
            api->invoke(model, "MVCubeModelInstance", "set_IsVisibleSet", 1, &on, "i", 'v');
            api->invoke(model, "MVCubeModelInstance", "ChangeLODVisible", 0, nullptr, "", 'v');
        }

        bool Reach(ok_object model) {
            ok_object sphere = api->field_obj(model, "MVCubeModelInstance", "cullingSubscriberBase");
            if (!sphere) return false;
            Reveal(model);
            int32_t bits = (int32_t)api->invoke(sphere, "CullingSubscriberBase", "get_Radius", 0, nullptr, "", 'i');
            float radius = 0;
            std::memcpy(&radius, &bits, sizeof(radius));
            if (radius >= FarRadius) return true;
            radius = FarRadius;
            int64_t arg = 0;
            std::memcpy(&arg, &radius, sizeof(radius));
            api->invoke(sphere, "CullingSubscriberBase", "set_Radius", 1, &arg, "f", 'v');
            return true;
        }

        void Keep() {
            if (++kept % KeepEvery) return;
            for (auto entry = ghosts.begin(); entry != ghosts.end();) {
                if (!game::Object(entry->first)) entry = ghosts.erase(entry);
                else {
                    Colliders(entry->first, false);
                    ++entry;
                }
            }
            for (auto entry = fars.begin(); entry != fars.end();) {
                ok_object model = game::Object(entry->first);
                if (!model) entry = fars.erase(entry);
                else {
                    Reach(model);
                    ++entry;
                }
            }
        }

        void Drop(Model& model) {
            for (const Piece& piece : model.pieces) {
                Destroy(piece.object);
                Destroy(piece.mesh);
            }
            model.pieces.clear();
            for (auto& [name, part] : model.parts) {
                Destroy(part.pivot);
                part.pivot = 0;
            }
            for (const auto& [filter, chunk] : model.chunks) Destroy(chunk.rest);
            model.chunks.clear();
        }

        ok_object Mesh(ok_object filter) { return Call(filter, Filter, "get_sharedMesh"); }

        void Whole(int id, Model& model) {
            for (ok_object filter : Filters(id)) {
                auto chunk = model.chunks.find(game::Id(filter));
                if (chunk == model.chunks.end() || !chunk->second.rest) continue;
                ok_object source = game::ById(chunk->second.source), now = Mesh(filter);
                if (game::Alive(source) && game::Alive(now) && game::Id(now) == chunk->second.rest) Give(filter, Filter, "set_sharedMesh", source);
            }
            Drop(model);
        }

        int Count(ok_object mesh) { return (int)api->invoke(mesh, "UnityEngine.Mesh", "get_vertexCount", 0, nullptr, "", 'i'); }

        float Middle(const Cut& cut, int axis) { return (cut.low[axis] + cut.high[axis]) / 2; }

        float Size(ok_object model) {
            ok_object boxed = Call(Call(model, "MVWorldObjectClient", "get_Transform"), "UnityEngine.Transform", "get_localScale");
            float size[3] = {0, 0, 0};
            return boxed && api->unbox(boxed, size, sizeof(size)) && std::isfinite(size[0]) && size[0] > 0 ? size[0] : 1;
        }

        void Pose(const Part& part, ok_object pivot, float scale) {
            ok_vec3 at{(Middle(part.cut, 0) + part.offset[0]) / scale, (Middle(part.cut, 1) + part.offset[1]) / scale, (Middle(part.cut, 2) + part.offset[2]) / scale};
            ok_quat turn{part.rotation[0], part.rotation[1], part.rotation[2], part.rotation[3]};
            Place(pivot, "set_localPosition", &at);
            Place(pivot, "set_localRotation", &turn);
        }

        ok_object Pivot(ok_object model, const std::string& name, Part& part, float scale) {
            ok_object known = part.pivot ? game::ById(part.pivot) : 0;
            if (game::Alive(known)) return Call(known, "UnityEngine.GameObject", "get_transform");
            ok_object parent = Call(model, "MVWorldObjectClient", "get_Transform");
            ok_object object = parent ? Created("part " + name) : 0;
            ok_object transform = Call(object, "UnityEngine.GameObject", "get_transform");
            if (!transform) return 0;
            Under(transform, parent);
            part.pivot = game::Id(object);
            Pose(part, transform, scale);
            return transform;
        }

        void Split(int id, Model& model) {
            Whole(id, model);
            model.dirty = false;
            ok_object owner = game::Object(id);
            model.scale = owner ? Size(owner) : 1;
            for (ok_object filter : Filters(id)) {
                ok_object source = Mesh(filter);
                if (!game::Alive(source)) continue;
                Chunk& chunk = model.chunks[game::Id(filter)];
                chunk.source = game::Id(source);
                chunk.vertices = Count(source);
                if (!chunk.vertices) continue;

                std::vector<ok_vec3> vertices = List<ok_vec3>(source, "get_vertices");
                std::vector<int> triangles = List<int>(source, "get_triangles"), rest;
                std::map<std::string, std::vector<int>> taken;
                for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
                    ok_vec3 corners[3];
                    bool good = true;
                    for (int c = 0; c < 3; c++) {
                        int at = triangles[t + c];
                        good = good && at >= 0 && (size_t)at < vertices.size();
                        if (good) corners[c] = vertices[at];
                    }
                    std::vector<int>* into = &rest;
                    for (const auto& [name, part] : model.parts) {
                        if (!good || !Inside(part.cut, corners, model.scale)) continue;
                        into = &taken[name];
                        break;
                    }
                    into->insert(into->end(), triangles.begin() + t, triangles.begin() + t + 3);
                }
                if (taken.empty()) continue;

                ok_object material = Call(Skin(filter), "UnityEngine.Renderer", "get_sharedMaterial");
                int64_t layer = api->invoke(Call(filter, "UnityEngine.Component", "get_gameObject"), "UnityEngine.GameObject", "get_layer", 0, nullptr, "", 'i');
                bool made = true;
                for (const auto& [name, corners] : taken) {
                    Part& part = model.parts[name];
                    ok_object pivot = Pivot(owner, name, part, model.scale);
                    ok_object mesh = pivot ? Copy(source, corners) : 0;
                    ok_object piece = mesh ? Created("piece") : 0;
                    ok_object transform = Call(piece, "UnityEngine.GameObject", "get_transform");
                    ok_object shape = transform ? Added(piece, FilterType) : 0;
                    ok_object skin = shape ? Added(piece, RendererType) : 0;
                    if (piece) model.pieces.push_back({game::Id(piece), game::Id(mesh), game::Id(filter)});
                    if (!skin) {
                        made = false;
                        break;
                    }
                    Under(transform, pivot);
                    ok_vec3 back{-Middle(part.cut, 0) / model.scale, -Middle(part.cut, 1) / model.scale, -Middle(part.cut, 2) / model.scale};
                    Place(transform, "set_localPosition", &back);
                    api->invoke(piece, "UnityEngine.GameObject", "set_layer", 1, &layer, "i", 'v');
                    Give(shape, Filter, "set_sharedMesh", mesh);
                    if (material) Give(skin, "UnityEngine.Renderer", "set_sharedMaterial", material);
                }
                ok_object body = made ? Copy(source, rest) : 0;
                if (!body) continue;
                Give(filter, Filter, "set_sharedMesh", body);
                chunk.rest = game::Id(body);
            }
        }

        bool Same(int id, const Model& model) {
            std::vector<ok_object> filters = Filters(id);
            if (filters.size() != model.chunks.size()) return false;
            for (ok_object filter : filters) {
                auto found = model.chunks.find(game::Id(filter));
                ok_object now = Mesh(filter);
                if (found == model.chunks.end() || !game::Alive(now)) return false;
                const Chunk& chunk = found->second;
                if (game::Id(now) != (chunk.rest ? chunk.rest : chunk.source)) return false;
                ok_object source = game::ById(chunk.source);
                if (!game::Alive(source) || Count(source) != chunk.vertices) return false;
            }
            return true;
        }

        void Follow(int id, const Model& model) {
            std::map<int, bool> seen;
            for (ok_object filter : Filters(id)) {
                ok_object skin = Skin(filter);
                seen[game::Id(filter)] = skin && Flag(api->invoke(skin, "UnityEngine.Renderer", "get_enabled", 0, nullptr, "", 'i'));
            }
            for (const Piece& piece : model.pieces) {
                ok_object object = game::ById(piece.object);
                int64_t shown = seen[piece.filter];
                if (!game::Alive(object) || Flag(api->invoke(object, "UnityEngine.GameObject", "get_activeSelf", 0, nullptr, "", 'i')) == (shown != 0)) continue;
                api->invoke(object, "UnityEngine.GameObject", "SetActive", 1, &shown, "i", 'v');
            }
        }

        bool Scale(int id, const std::string& bone, float size) {
            ok_object avatar = game::Object(id);
            if (!avatar || !api->is_a(avatar, "MVAvatar")) return false;
            ok_object data = Call(Call(avatar, "MVAvatar", "get_Body"), "MVBody", "get_BodyData");
            if (!game::Alive(data)) return false;
            int64_t name = (int64_t)(uintptr_t)bone.c_str();
            ok_object transform = (ok_object)api->invoke(data, "BodyData", "GetPartBone", 1, &name, "s", 'o');
            if (!game::Alive(transform)) return false;
            ok_vec3 scale{size, size, size};
            Place(transform, "set_localScale", &scale);
            return true;
        }
    }

    void Attach(const OkMod* host) { api = host; }

    bool Take(const std::string& script, int id, const std::string& name, const Cut& cut) {
        ok_object object = api ? game::Object(id) : 0;
        if (!object || !api->is_a(object, "MVCubeModelBase")) return false;
        Model& model = models[id];
        auto known = model.parts.find(name);
        if (known == model.parts.end() && model.parts.size() >= PartLimit) return false;
        model.script = script;
        if (known != model.parts.end() && known->second.cut == cut) return true;
        model.parts[name].cut = cut;
        model.dirty = true;
        return true;
    }

    bool Turn(int id, const std::string& name, const float* rotation, const float* offset) {
        auto model = models.find(id);
        if (!api || model == models.end()) return false;
        auto found = model->second.parts.find(name);
        if (found == model->second.parts.end()) return false;
        Part& part = found->second;
        std::memcpy(part.rotation, rotation, sizeof(part.rotation));
        std::memcpy(part.offset, offset, sizeof(part.offset));
        ok_object pivot = part.pivot ? game::ById(part.pivot) : 0;
        if (!game::Alive(pivot)) return false;
        Pose(part, Call(pivot, "UnityEngine.GameObject", "get_transform"), model->second.scale);
        return true;
    }

    const char* Far(const std::string& script, int id) {
        if (!api) return "game";
        ok_object model = game::Object(id);
        if (!model) return "object";
        if (!api->is_a(model, "MVCubeModelInstance")) return "model";
        if (!Reach(model)) return "culling";
        fars[id] = script;
        return nullptr;
    }

    const char* Solid(const std::string& script, int id, bool on) {
        if (!api) return "game";
        ok_object model = game::Object(id);
        if (!model) return "object";
        if (!api->is_a(model, "MVCubeModelBase")) return "model";
        int count = Colliders(id, on);
        if (count < 0) return "type";
        if (count == 0) return "chunks";
        if (on) ghosts.erase(id);
        else ghosts[id] = script;
        return nullptr;
    }

    bool Return(int id, const std::string& name) {
        auto model = models.find(id);
        if (!api || model == models.end()) return false;
        auto part = model->second.parts.find(name);
        if (part == model->second.parts.end()) return false;
        Destroy(part->second.pivot);
        model->second.parts.erase(part);
        model->second.dirty = true;
        return true;
    }

    bool Limb(const std::string& script, int id, const std::string& bone, bool shown) {
        if (!api || !Scale(id, bone, shown ? 1 : Tucked)) return false;
        if (shown) limbs.erase({id, bone});
        else limbs[{id, bone}] = script;
        return true;
    }

    void Tick() {
        if (!api) return;
        Keep();
        bool check = ++frames % CheckEvery == 0;
        for (auto entry = models.begin(); entry != models.end();) {
            auto& [id, model] = *entry;
            if (!model.dirty && !check) {
                ++entry;
                continue;
            }
            bool gone = !game::Object(id);
            if (gone) Drop(model);
            else if (model.parts.empty()) Whole(id, model);
            if (gone || model.parts.empty()) {
                entry = models.erase(entry);
                continue;
            }
            if (model.dirty || !Same(id, model)) Split(id, model);
            Follow(id, model);
            ++entry;
        }
    }

    void Forget(const std::string& script) {
        for (auto entry = models.begin(); entry != models.end();) {
            if (entry->second.script != script) {
                ++entry;
                continue;
            }
            if (api) Whole(entry->first, entry->second);
            entry = models.erase(entry);
        }
        for (auto limb = limbs.begin(); limb != limbs.end();) {
            if (limb->second != script) {
                ++limb;
                continue;
            }
            if (api) Scale(limb->first.first, limb->first.second, 1);
            limb = limbs.erase(limb);
        }
        std::vector<int> back;
        for (const auto& [id, owner] : ghosts)
            if (owner == script) back.push_back(id);
        for (int id : back) {
            Solid(script, id, true);
            ghosts.erase(id);
        }
        for (auto entry = fars.begin(); entry != fars.end();) {
            if (entry->second != script) {
                ++entry;
                continue;
            }
            ok_object model = api ? game::Object(entry->first) : 0;
            if (model) api->invoke(model, "MVCubeModelInstance", "SetCullSphereToMeshBounds", 0, nullptr, "", 'v');
            entry = fars.erase(entry);
        }
    }

    void Clear() {
        if (api)
            for (auto& [id, model] : models) Drop(model);
        models.clear();
        limbs.clear();
        ghosts.clear();
        fars.clear();
    }
}
