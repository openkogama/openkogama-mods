#include "overhead.h"
#include "okmod.h"
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string>

namespace overhead {
    namespace {
        enum Part { Name = 1, Health = 2, Marker = 4, Badge = 8 };

        struct Piece {
            int part;
            const char* field;
            bool renderer;
        };

        const Piece Pieces[] = {
            {Name, "avatarName", false},
            {Health, "healthBar", false},
            {Health, "shieldBar", false},
            {Marker, "teamIconRenderer", true},
            {Badge, "avatarBadge", false},
            {Badge, "memberFrame", false},
            {Badge, "mobileIcon", true},
        };

        const OkMod* api = nullptr;
        std::map<int, int> wanted;
        std::map<int, std::set<const char*>> switched;

        ok_object Call(ok_object self, const char* type, const char* method) {
            return self ? (ok_object)api->invoke(self, type, method, 0, nullptr, "", 'o') : 0;
        }

        ok_object Manager() {
            for (const char* type : {"MVGameControllerBase", "MVGameController"})
                if (ok_object manager = api->call_static_obj(type, "get_WOCM")) return manager;
            return 0;
        }

        ok_object Handler(ok_object manager, int id) {
            int64_t arg = id;
            ok_object client = (ok_object)api->invoke(manager, "MVWorldObjectClientManager", "GetWorldObjectClient", 1, &arg, "i", 'o');
            if (!client) return 0;
            ok_object handler = 0;
            if (api->is_a(client, "MVAvatarRemote")) {
                ok_object avatar = api->field_obj(client, "MVAvatar", "avatar");
                handler = avatar ? api->field_obj(avatar, "Avatar", "avatarUIHandler") : 0;
            } else if (api->is_a(client, "MVBuildModeAvatarRemote")) {
                ok_object remote = api->field_obj(client, "MVBuildModeAvatarRemote", "avatarRemoteBuildMode");
                handler = remote ? api->field_obj(remote, "AvatarRemoteBuildMode", "avatarUIHandlerRemote") : 0;
            }
            return handler && api->is_a(handler, "AvatarUIHandlerRemote") ? handler : 0;
        }

        bool Flag(int64_t value) { return (value & 0xFF) != 0; }

        bool Turn(ok_object handler, const Piece& piece, bool on) {
            ok_object target = api->field_obj(handler, "AvatarUIHandlerRemote", piece.field);
            if (!target) return false;
            int64_t value = on;
            if (piece.renderer) {
                if (Flag(api->invoke(target, "UnityEngine.Renderer", "get_enabled", 0, nullptr, "", 'i')) == on) return false;
                api->invoke(target, "UnityEngine.Renderer", "set_enabled", 1, &value, "i", 'v');
                return true;
            }
            ok_object object = api->is_a(target, "UnityEngine.GameObject") ? target : Call(target, "UnityEngine.Component", "get_gameObject");
            if (!object || Flag(api->invoke(object, "UnityEngine.GameObject", "get_activeSelf", 0, nullptr, "", 'i')) == on) return false;
            api->invoke(object, "UnityEngine.GameObject", "SetActive", 1, &value, "i", 'v');
            return true;
        }
    }

    void Attach(const OkMod* host) { api = host; }

    void Set(const std::string& state) {
        std::map<int, int> next;
        std::istringstream entries(state);
        std::string entry;
        while (entries >> entry) {
            size_t colon = entry.find(':');
            if (colon == std::string::npos) continue;
            try {
                int id = std::stoi(entry.substr(0, colon));
                int mask = std::stoi(entry.substr(colon + 1)) & (Name | Health | Marker | Badge);
                if (mask) next[id] = mask;
            }
            catch (...) {
            }
        }
        wanted.swap(next);
    }

    void Clear() {
        wanted.clear();
        switched.clear();
    }

    void Apply() {
        if (!api || (wanted.empty() && switched.empty())) return;
        ok_object manager = Manager();
        if (!manager) return;
        std::set<int> ids;
        for (const auto& [id, mask] : wanted) ids.insert(id);
        for (const auto& [id, fields] : switched) ids.insert(id);
        for (int id : ids) {
            ok_object handler = Handler(manager, id);
            auto known = wanted.find(id);
            int mask = known == wanted.end() ? 0 : known->second;
            if (!handler) {
                if (!mask) switched.erase(id);
                continue;
            }
            std::set<const char*>& off = switched[id];
            for (const Piece& piece : Pieces) {
                if (mask & piece.part) {
                    if (Turn(handler, piece, false)) off.insert(piece.field);
                }
                else if (off.erase(piece.field)) Turn(handler, piece, true);
            }
            if (off.empty() && !mask) switched.erase(id);
        }
    }
}
