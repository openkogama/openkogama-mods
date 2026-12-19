#include "game.h"
#include "okmod.h"
#include "runtime.h"
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>

namespace game {
    namespace {
        const OkMod* api = nullptr;

        ok_object Call(ok_object self, const char* type, const char* method) {
            return self ? (ok_object)api->invoke(self, type, method, 0, nullptr, "", 'o') : 0;
        }
    }

    ok_object Controller(const char* method) {
        for (const char* type : {"MVGameControllerBase", "MVGameController"})
            if (ok_object result = api->call_static_obj(type, method)) return result;
        return 0;
    }

    namespace {
        bool Vector(ok_object boxed, float* value) {
            ok_vec3 vector{0, 0, 0};
            if (!boxed || !api->unbox(boxed, &vector, sizeof(vector))) return false;
            value[0] = vector.x;
            value[1] = vector.y;
            value[2] = vector.z;
            return true;
        }

        bool Position(ok_object object, float* value) {
            if (!object) return false;
            if (Vector(Call(object, nullptr, "get_Position"), value)) return true;
            return Vector(Call(Call(object, "UnityEngine.Component", "get_transform"), "UnityEngine.Transform", "get_position"), value);
        }

        struct Alias {
            const char* name;
            const char* type;
            const char* also;
        };

        const Alias Aliases[] = {
            {"hp", "GameMeterHealth", nullptr},
            {"xp", "GameMeterXP", nullptr},
            {"level", "LevelBadge", nullptr},
            {"coins", "GameMeterGameCoin", nullptr},
            {"points", "GameMeterGamePoints", nullptr},
            {"shield", "GameMeterShield", nullptr},
            {"time", "GameMeterRoundTime", nullptr},
            {"crosshair", "CrossHair", "ammoRoot"},
            {"chat", "ChatControllerUGUI", nullptr},
            {"hotbar", "InventoryController", nullptr},
            {"boosts", "BoostHUDControllerDesktop", nullptr},
            {"edit", "LeavePlayModeButton", nullptr},
            {"play", "EnterPlayModeButton", nullptr},
        };

        constexpr size_t ClassLimit = 128;

        int64_t Pointer(const void* value) { return (int64_t)(uintptr_t)value; }

        bool ClassName(const std::string& name) {
            if (name.empty() || name.size() > ClassLimit) return false;
            for (char c : name)
                if (!std::isalnum((unsigned char)c) && c != '_' && c != '.' && c != '+') return false;
            return true;
        }

        const Alias* AliasOf(const std::string& element) {
            for (const Alias& alias : Aliases)
                if (element == alias.name) return &alias;
            return nullptr;
        }

        std::string ComponentType(const std::string& element) {
            if (const Alias* alias = AliasOf(element)) return alias->type;
            if (element.size() > 1 && element[0] == '@') return element.substr(1);
            return {};
        }

        std::vector<ok_object> Roots() {
            std::vector<ok_object> roots;
            for (const char* getter : {"get_PlayModeUI", "get_EditModeUI"})
                if (ok_object transform = Call(Controller(getter), "UnityEngine.Component", "get_transform")) roots.push_back(transform);
            return roots;
        }

        constexpr int64_t IncludeInactive = 1;
        constexpr int64_t LockedCursor = 1;
        constexpr int64_t FreeLock = 0;

        void SetCursor(int64_t lockState, bool visible) {
            if (api->invoke(0, "UnityEngine.Cursor", "get_lockState", 0, nullptr, "", 'i') != lockState)
                api->invoke(0, "UnityEngine.Cursor", "set_lockState", 1, &lockState, "i", 'v');
            int64_t shown = visible;
            if (((api->invoke(0, "UnityEngine.Cursor", "get_visible", 0, nullptr, "", 'i') & 0xFF) != 0) != visible)
                api->invoke(0, "UnityEngine.Cursor", "set_visible", 1, &shown, "i", 'v');
        }

        bool Paused(ok_object ui) {
            return (api->invoke(ui, "ModeControllerBase", "get_IsInPauseMenu", 0, nullptr, "", 'i') & 0xFF) != 0;
        }

        bool InMenu(ok_object ui) {
            return ui && ((api->invoke(ui, "ModeControllerBase", "get_IsInLobby", 0, nullptr, "", 'i') & 0xFF) != 0
                || (api->invoke(ui, "ModeControllerBase", "get_IsInPauseMenu", 0, nullptr, "", 'i') & 0xFF) != 0);
        }
        constexpr int64_t ByInstance = 1;
        std::set<int> switchedOff;

        ok_object SystemType(const std::string& qualified) {
            static std::map<std::string, ok_object> known;
            auto found = known.find(qualified);
            if (found != known.end() && found->second) return found->second;
            int64_t name = Pointer(qualified.c_str());
            ok_object type = (ok_object)api->invoke(0, "System.Type", "GetType", 1, &name, "s", 'o');
            known[qualified] = type;
            return type;
        }

        ok_object CanvasType() { return SystemType("UnityEngine.Canvas, UnityEngine.UIModule"); }

        ok_object OverridingManager() {
            static int supported = -1;
            if (supported < 0) {
                ok_object type = SystemType("LockCursorManager3DMode, Assembly-CSharp");
                int64_t name = Pointer("UnLockCursorOverride");
                supported = type && api->invoke(type, "System.Type", "GetProperty", 1, &name, "s", 'o') ? 1 : 0;
            }
            if (!supported) return 0;
            ok_object manager = Call(Controller("get_PlayModeUI"), "DesktopPlayModeController", "get_LockCursorManager");
            return manager && api->is_a(manager, "LockCursorManager3DMode") ? manager : 0;
        }

        void Override(ok_object manager, bool on) {
            int64_t value = on;
            api->invoke(manager, "LockCursorManager3DMode", "set_UnLockCursorOverride", 1, &value, "i", 'v');
        }

        std::vector<ok_object> Interface(const std::string& type, const char* also) {
            std::vector<ok_object> objects;
            ok_object system = SystemType(type + ", Assembly-CSharp");
            ok_object canvas = CanvasType();
            if (!system || !canvas) return objects;
            int64_t search[] = {(int64_t)canvas, IncludeInactive, ByInstance};
            ok_object canvases = (ok_object)api->invoke(0, "UnityEngine.Object", "FindObjectsByType", 3, search, "oii", 'o');
            const ok_object* roots = (const ok_object*)api->array_data(canvases);
            int count = api->array_length(canvases);
            int64_t children[] = {(int64_t)system, 1, 1, IncludeInactive, 0, 0};
            std::set<ok_object> seen;
            for (int c = 0; roots && c < count; c++) {
                ok_object root = Call(roots[c], "UnityEngine.Component", "get_gameObject");
                ok_object found = root ? (ok_object)api->invoke(root, "UnityEngine.GameObject", "GetComponentsInternal", 6, children, "oiiiio", 'o') : 0;
                const ok_object* components = (const ok_object*)api->array_data(found);
                int total = api->array_length(found);
                for (int i = 0; components && i < total; i++) {
                    if (!seen.insert(components[i]).second) continue;
                    if (ok_object object = Call(components[i], "UnityEngine.Component", "get_gameObject")) objects.push_back(object);
                    ok_object extra = also ? api->field_obj(components[i], type.c_str(), also) : 0;
                    if (extra && api->is_a(extra, "UnityEngine.GameObject")) objects.push_back(extra);
                }
            }
            return objects;
        }

        std::vector<ok_object> Below(const std::vector<ok_object>& objects, const std::string& path) {
            std::vector<ok_object> found;
            int64_t name = Pointer(path.c_str());
            for (ok_object object : objects) {
                ok_object transform = Call(object, "UnityEngine.GameObject", "get_transform");
                ok_object child = transform ? (ok_object)api->invoke(transform, "UnityEngine.Transform", "Find", 1, &name, "s", 'o') : 0;
                if (ok_object owner = Call(child, "UnityEngine.Component", "get_gameObject")) found.push_back(owner);
            }
            return found;
        }

        std::vector<ok_object> Elements(const std::string& element) {
            size_t slash = element.find('/');
            std::string head = slash == std::string::npos ? std::string() : element.substr(0, slash);
            if (!head.empty() && slash + 1 < element.size() && (AliasOf(head) || head[0] == '@')) {
                std::string type = ComponentType(head);
                return ClassName(type) ? Below(Interface(type, nullptr), element.substr(slash + 1)) : std::vector<ok_object>{};
            }
            std::string type = ComponentType(element);
            const Alias* alias = AliasOf(element);
            if (!type.empty()) return ClassName(type) ? Interface(type, alias ? alias->also : nullptr) : std::vector<ok_object>{};
            if (element.empty()) {
                std::vector<ok_object> objects;
                for (ok_object root : Roots())
                    if (ok_object object = Call(root, "UnityEngine.Component", "get_gameObject")) objects.push_back(object);
                return objects;
            }
            for (ok_object root : Roots()) {
                ok_object found = root;
                if (!element.empty()) {
                    int64_t path = Pointer(element.c_str());
                    found = (ok_object)api->invoke(root, "UnityEngine.Transform", "Find", 1, &path, "s", 'o');
                }
                if (ok_object object = Call(found, "UnityEngine.Component", "get_gameObject")) return {object};
            }
            return {};
        }

    }

    int Id(ok_object object) { return (int)api->invoke(object, "UnityEngine.Object", "GetInstanceID", 0, nullptr, "", 'i'); }

    namespace {
        bool Active(ok_object object) { return (api->invoke(object, "UnityEngine.GameObject", "get_activeSelf", 0, nullptr, "", 'i') & 0xFF) != 0; }

        void SetActive(ok_object object, bool active) {
            int64_t value = active;
            api->invoke(object, "UnityEngine.GameObject", "SetActive", 1, &value, "i", 'v');
        }

        ok_object TransformOf(ok_object object) { return Call(object, "UnityEngine.GameObject", "get_transform"); }

        bool Scale(ok_object object, float* value) {
            return Vector(Call(TransformOf(object), "UnityEngine.Transform", "get_localScale"), value);
        }

        void SetScale(ok_object object, const float* value) {
            ok_vec3 scale{value[0], value[1], value[2]};
            int64_t arg = Pointer(&scale);
            if (ok_object transform = TransformOf(object)) api->invoke(transform, "UnityEngine.Transform", "set_localScale", 1, &arg, "p", 'v');
        }

        bool Flat(const float* scale) { return scale[0] == 0 && scale[1] == 0 && scale[2] == 0; }

        bool RootCanvas(ok_object object) {
            ok_object canvas = CanvasType();
            ok_object transform = TransformOf(object);
            if (!canvas || !transform) return false;
            int64_t args[] = {(int64_t)canvas, IncludeInactive};
            ok_object nearest = (ok_object)api->invoke(transform, "UnityEngine.Component", "GetComponentInParent", 2, args, "oi", 'o');
            if (!nearest || Id(Call(nearest, "UnityEngine.Component", "get_gameObject")) != Id(object)) return false;
            ok_object parent = Call(transform, "UnityEngine.Transform", "get_parent");
            return !parent || !api->invoke(parent, "UnityEngine.Component", "GetComponentInParent", 2, args, "oi", 'o');
        }

        ok_object LocalPlayer() {
            if (ok_object player = Controller("get_LocalPlayer")) return player;
            return Call(Controller("get_Game"), "MVNetworkGame", "get_LocalPlayer");
        }

        ok_object LocalAvatar() {
            static int way = 0;
            for (int tries = 0; tries < 4; tries++) {
                ok_object avatar = 0;
                if (way == 0) avatar = Call(LocalPlayer(), "MVLocalPlayer", "get_AvatarLocal");
                else if (way == 1) avatar = Call(Controller("get_WOCM"), "MVWorldObjectClientManager", "get_AvatarLocal");
                else if (way == 2) avatar = api->call_static_obj("GameDB", "get_LocalAvatar");
                else {
                    ok_object manager = Controller("get_WOCM");
                    ok_object player = LocalPlayer();
                    int64_t id = player ? api->invoke(player, "MVPlayer", "get_WoId", 0, nullptr, "", 'i') : 0;
                    ok_object body = manager && id > 0 ? (ok_object)api->invoke(manager, "MVWorldObjectClientManager", "GetWorldObjectClient", 1, &id, "i", 'o') : 0;
                    if (body && api->is_a(body, "MVAvatarLocal")) avatar = body;
                }
                if (avatar) return avatar;
                way = (way + 1) % 4;
            }
            return 0;
        }
    }

    void Attach(const OkMod* host) { api = host; }

    bool PlayerPosition(float* value) {
        if (!api) return false;
        ok_object manager = Controller("get_WOCM");
        ok_object player = LocalPlayer();
        int64_t id = player ? api->invoke(player, "MVPlayer", "get_WoId", 0, nullptr, "", 'i') : 0;
        if (manager && id > 0) {
            ok_object client = (ok_object)api->invoke(manager, "MVWorldObjectClientManager", "GetWorldObjectClient", 1, &id, "i", 'o');
            if (Vector(Call(client, "MVWorldObjectClient", "get_Position"), value)) return true;
        }
        ok_object avatar = Call(manager, "MVWorldObjectClientManager", "get_AvatarLocal");
        if (!avatar) avatar = api->call_static_obj("GameDB", "get_LocalAvatar");
        return Position(avatar, value);
    }

    bool PlayerVehicle(float* value) {
        if (!api) return false;
        ok_object avatar = LocalAvatar();
        if (!avatar || (api->invoke(avatar, "MVAvatarLocal", "get_IsInVehicle", 0, nullptr, "", 'i') & 0xFF) == 0) return false;
        void** field = static_cast<void**>(api->field_ptr(avatar, "MVAvatarLocal", "vehicleRigidBody"));
        ok_object body = field ? (ok_object)*field : 0;
        if (!body) return false;
        return Vector(Call(Call(body, "UnityEngine.Component", "get_transform"), "UnityEngine.Transform", "get_position"), value);
    }

    bool PlayerAmmo(int& count, int& item) {
        if (!api) return false;
        ok_object owner = Call(LocalAvatar(), "MVAvatarLocal", "get_PickupOwner");
        ok_object held = Call(owner, "MVPickupOwner", "get_CurrentItem");
        if (!held) return false;
        count = (int)api->invoke(held, "PickupItem", "get_Quantity", 0, nullptr, "", 'i');
        item = Id(held);
        return true;
    }

    bool PlayerHealth(float& health, float& most) {
        if (!api) return false;
        ok_object mediator = api->call_static_obj("MVGameControllerBase", "get_SpawnRoleDataMediatorLocal");
        auto variable = [&](const char* name) {
            ok_object field = mediator ? api->field_obj(mediator, nullptr, name) : 0;
            return field ? api->field_obj(field, nullptr, "subscribableVariable") : 0;
        };
        ok_object current = variable("health"), limit = variable("maxHealth");
        if (!current || !limit) return false;
        health = (float)api->field_num(current, nullptr, "value", 0);
        most = (float)api->field_num(limit, nullptr, "value", 0);
        return most > 0;
    }

    std::string PlayerName() {
        if (!api) return {};
        ok_object player = LocalPlayer();
        ok_object name = Call(player, "MVPlayer", "get_Username");
        if (!name) {
            ok_object profile = Call(player, "MVPlayer", "get_UserProfileData");
            name = profile ? api->field_obj(profile, nullptr, "UserName") : 0;
            if (!name) name = Call(profile, nullptr, "get_UserName");
        }
        char text[256] = "";
        if (name) api->string_utf8(name, text, sizeof(text));
        return text;
    }

    bool CameraPosition(float* value) {
        if (!api) return false;
        ok_object transform = Call(Controller("get_MainCameraManager"), "MainCameraManager", "get_ProtectedTransform");
        if (Vector(Call(transform, "ProtectedTransform", "get_position"), value)) return true;
        return Position(api->call_static_obj("UnityEngine.Camera", "get_main"), value);
    }

    bool CameraForward(float* value) {
        if (!api) return false;
        ok_object transform = Call(Controller("get_MainCameraManager"), "MainCameraManager", "get_ProtectedTransform");
        ok_object rotation = Call(transform, "ProtectedTransform", "get_rotation");
        float q[4] = {0, 0, 0, 0};
        if (rotation && api->unbox(rotation, q, sizeof(q))) {
            value[0] = 2 * (q[0] * q[2] + q[3] * q[1]);
            value[1] = 2 * (q[1] * q[2] - q[3] * q[0]);
            value[2] = 1 - 2 * (q[0] * q[0] + q[1] * q[1]);
            return true;
        }
        ok_object camera = api->call_static_obj("UnityEngine.Camera", "get_main");
        return Vector(Call(Call(camera, "UnityEngine.Component", "get_transform"), "UnityEngine.Transform", "get_forward"), value);
    }

    std::string GraphicsVersion() {
        if (!api) return {};
        ok_object version = api->call_static_obj("UnityEngine.SystemInfo", "get_graphicsDeviceVersion");
        char text[256] = "";
        if (version) api->string_utf8(version, text, sizeof(text));
        return text;
    }

    std::vector<Part> Parts(const std::string& element) {
        std::vector<Part> parts;
        if (!api) return parts;
        for (ok_object object : Elements(element)) {
            float scale[3] = {1, 1, 1};
            Scale(object, scale);
            bool active = (api->invoke(object, "UnityEngine.GameObject", "get_activeInHierarchy", 0, nullptr, "", 'i') & 0xFF) != 0;
            parts.push_back({Id(object), Active(object) && !Flat(scale), active});
        }
        return parts;
    }

    bool ActiveUnlessSwitchedOff(ok_object object) {
        for (ok_object transform = TransformOf(object); transform; transform = Call(transform, "UnityEngine.Transform", "get_parent")) {
            ok_object owner = Call(transform, "UnityEngine.Component", "get_gameObject");
            if (owner && !Active(owner) && !switchedOff.count(Id(owner))) return false;
        }
        return true;
    }

    void Hide(const std::string& element, std::map<int, Saved>& saved) {
        if (!api) return;
        static const float Zero[3] = {0, 0, 0};
        for (ok_object object : Elements(element)) {
            int id = Id(object);
            auto known = saved.find(id);
            if (known == saved.end()) {
                Saved state;
                state.canvas = element.empty() || RootCanvas(object);
                state.active = Active(object);
                Scale(object, state.scale);
                known = saved.emplace(id, state).first;
            }
            if (known->second.canvas) {
                if (Active(object)) SetActive(object, false);
                switchedOff.insert(id);
                continue;
            }
            float scale[3] = {0, 0, 0};
            if (Scale(object, scale) && !Flat(scale)) SetScale(object, Zero);
        }
    }

    void Restore(const std::string& element, const std::map<int, Saved>& saved) {
        if (!api) return;
        for (ok_object object : Elements(element)) {
            auto known = saved.find(Id(object));
            if (known == saved.end()) continue;
            if (!known->second.canvas) SetScale(object, known->second.scale);
            else {
                switchedOff.erase(known->first);
                if (known->second.active) SetActive(object, true);
            }
        }
    }

    bool CursorLocked() {
        return api && api->invoke(0, "UnityEngine.Cursor", "get_lockState", 0, nullptr, "", 'i') == LockedCursor;
    }

    bool LockCursor(bool on) {
        if (!api) return false;
        ok_object manager = api->call_static_obj("MVGameControllerDesktop", "get_LockCursorManager");
        if (!manager) manager = Call(Controller("get_PlayModeUI"), "DesktopPlayModeController", "get_LockCursorManager");
        if (!manager) return false;
        int64_t value = on;
        api->invoke(manager, nullptr, "set_CursorLock", 1, &value, "i", 'v');
        ok_object ui = Controller("get_PlayModeUI");
        if (on && ui && api->is_a(ui, "ModeControllerBase") && Paused(ui)) {
            int64_t paused = 0;
            api->invoke(ui, "ModeControllerBase", "set_IsInPauseMenu", 1, &paused, "i", 'v');
        }
        return true;
    }

    std::vector<ok_object> PlayButtons() {
        std::vector<ok_object> buttons;
        ok_object type = api ? SystemType("LobbyStateButton, Assembly-CSharp") : 0;
        if (!type) return buttons;
        int64_t search[] = {(int64_t)type, 0, ByInstance};
        ok_object found = (ok_object)api->invoke(0, "UnityEngine.Object", "FindObjectsByType", 3, search, "oii", 'o');
        const ok_object* components = (const ok_object*)api->array_data(found);
        int count = api->array_length(found);
        for (int i = 0; components && i < count; i++) buttons.push_back(components[i]);
        return buttons;
    }

    bool MenuOpen() {
        if (!api) return false;
        if (!PlayButtons().empty()) return true;
        ok_object ui = Controller("get_PlayModeUI");
        return ui && api->is_a(ui, "ModeControllerBase") && Paused(ui);
    }

    bool CloseMenu() {
        if (!api) return false;
        std::vector<ok_object> buttons = PlayButtons();
        for (ok_object button : buttons) api->invoke(button, "LobbyStateButton", "OnPressPlay", 0, nullptr, "", 'v');
        if (!buttons.empty()) return true;
        return LockCursor(true);
    }

    void FreeCursor() {
        if (!api) return;
        if (ok_object manager = OverridingManager()) Override(manager, true);
        else SetCursor(FreeLock, true);
    }

    void ReturnCursor(bool wasLocked) {
        if (!api) return;
        if (ok_object manager = OverridingManager()) {
            Override(manager, false);
            return;
        }
        if (!wasLocked) return;
        ok_object ui = Controller("get_PlayModeUI");
        ok_object state = api->field_obj(ui, "DesktopPlayModeController", "playModeState");
        bool playing = state && ActiveUnlessSwitchedOff(state);
        if (playing && !InMenu(ui)) SetCursor(LockedCursor, false);
    }

    void SuppressInput() {
        if (!api) return;
        api->invoke(0, "MVInputWrapper", "SuppressAllInput", 0, nullptr, "", 'v');
        api->invoke(0, "MVInputWrapper", "SuppressInGameInput", 0, nullptr, "", 'v');
    }

    bool Click(const std::string& element) {
        if (!api) return false;
        ok_object type = SystemType("UnityEngine.UI.Button, UnityEngine.UI");
        if (!type) return false;
        int64_t search[] = {(int64_t)type, 1, 1, 0, 0, 0};
        bool clicked = false;
        for (ok_object object : Elements(element)) {
            ok_object found = (ok_object)api->invoke(object, "UnityEngine.GameObject", "GetComponentsInternal", 6, search, "oiiiio", 'o');
            const ok_object* buttons = (const ok_object*)api->array_data(found);
            if (!buttons || api->array_length(found) == 0) continue;
            ok_object click = Call(buttons[0], "UnityEngine.UI.Button", "get_onClick");
            if (!click) continue;
            api->invoke(click, "UnityEngine.Events.UnityEvent", "Invoke", 0, nullptr, "", 'v');
            clicked = true;
        }
        return clicked;
    }

    bool Fullscreen() { return api && (api->call_static_i("UnityEngine.Screen", "get_fullScreen") & 0xFF) != 0; }

    void SetFullscreen(bool on) {
        static int64_t windowed[2] = {0, 0};
        if (!api || on == Fullscreen()) return;
        int64_t size[3] = {0, 0, on};
        if (on) {
            windowed[0] = api->call_static_i("UnityEngine.Screen", "get_width");
            windowed[1] = api->call_static_i("UnityEngine.Screen", "get_height");
            int32_t monitor[8] = {};
            api->unbox((ok_object)api->invoke(0, "UnityEngine.Screen", "get_currentResolution", 0, nullptr, "", 'o'), monitor, sizeof(monitor));
            size[0] = monitor[0];
            size[1] = monitor[1];
        } else {
            size[0] = windowed[0];
            size[1] = windowed[1];
        }
        if (size[0] > 0 && size[1] > 0) api->invoke(0, "UnityEngine.Screen", "SetResolution", 3, size, "iii", 'v');
        else api->invoke(0, "UnityEngine.Screen", "set_fullScreen", 1, &size[2], "i", 'v');
    }

    bool Muted() { return api && (api->call_static_i("MainCameraManager", "get_Mute") & 0xFF) != 0; }

    void SetMuted(bool on) {
        int64_t value = on;
        if (api) api->invoke(0, "MainCameraManager", "set_Mute", 1, &value, "i", 'v');
    }

    bool Texts(const std::string& element, std::vector<std::string>& texts) {
        if (!api) return false;
        std::vector<ok_object> objects = Elements(element);
        ok_object type = SystemType("UnityEngine.UI.Text, UnityEngine.UI");
        if (objects.empty() || !type) return false;
        int64_t search[] = {(int64_t)type, 1, 1, 0, 0, 0};
        std::set<ok_object> seen;
        for (ok_object object : objects) {
            ok_object found = (ok_object)api->invoke(object, "UnityEngine.GameObject", "GetComponentsInternal", 6, search, "oiiiio", 'o');
            const ok_object* components = (const ok_object*)api->array_data(found);
            int count = api->array_length(found);
            for (int i = 0; components && i < count; i++) {
                if (!seen.insert(components[i]).second) continue;
                ok_object value = Call(components[i], "UnityEngine.UI.Text", "get_text");
                int needed = value ? api->string_utf8(value, nullptr, 0) : 0;
                std::string text(needed > 0 ? (size_t)needed + 1 : 1, '\0');
                if (needed > 0) api->string_utf8(value, text.data(), needed + 1);
                text.resize(needed > 0 ? (size_t)needed : 0);
                texts.push_back(text);
            }
        }
        return true;
    }

    bool Fills(const std::string& element, std::vector<double>& fills) {
        if (!api) return false;
        std::vector<ok_object> objects = Elements(element);
        ok_object type = SystemType("UnityEngine.UI.Image, UnityEngine.UI");
        if (objects.empty() || !type) return false;
        int64_t search[] = {(int64_t)type, 1, 1, 0, 0, 0};
        std::set<ok_object> seen;
        for (ok_object object : objects) {
            ok_object found = (ok_object)api->invoke(object, "UnityEngine.GameObject", "GetComponentsInternal", 6, search, "oiiiio", 'o');
            const ok_object* components = (const ok_object*)api->array_data(found);
            int count = api->array_length(found);
            for (int i = 0; components && i < count; i++)
                if (seen.insert(components[i]).second) fills.push_back(api->field_num(components[i], "UnityEngine.UI.Image", "m_FillAmount", 1));
        }
        return true;
    }

    bool Children(const std::string& element, std::vector<std::string>& names) {
        std::vector<ok_object> objects = api ? Elements(element) : std::vector<ok_object>{};
        ok_object transform = objects.empty() ? 0 : Call(objects.front(), "UnityEngine.GameObject", "get_transform");
        if (!transform) return false;
        int64_t count = api->invoke(transform, "UnityEngine.Transform", "get_childCount", 0, nullptr, "", 'i');
        for (int64_t i = 0; i < count; i++) {
            ok_object child = (ok_object)api->invoke(transform, "UnityEngine.Transform", "GetChild", 1, &i, "i", 'o');
            ok_object name = Call(child, "UnityEngine.Object", "get_name");
            char text[256] = "";
            if (name) api->string_utf8(name, text, sizeof(text));
            names.push_back(text);
        }
        return true;
    }

    bool NativeTexture(bool (*use)(void* native)) {
        if (!api) return false;
        int64_t sizes[2] = {2, 2};
        ok_object texture = api->new_object("UnityEngine.Texture2D", 2, sizes, "ii");
        if (!texture) {
            runtime::Log("unity made no texture to find the game's device");
            return false;
        }
        api->invoke(texture, "UnityEngine.Texture2D", "Apply", 0, nullptr, "", 'v');
        void* native = nullptr;
        ok_object boxed = (ok_object)api->invoke(texture, "UnityEngine.Texture", "GetNativeTexturePtr", 0, nullptr, "", 'o');
        if (boxed) api->unbox(boxed, &native, sizeof(native));
        if (!native) runtime::Log("unity gave no native texture");
        bool used = native && use(native);
        int64_t argument = (int64_t)texture;
        api->invoke(0, "UnityEngine.Object", "Destroy", 1, &argument, "o", 'v');
        return used;
    }

    bool RestoreHealth() {
        if (!api) return false;
        ok_object avatar = LocalAvatar();
        ok_object health = avatar ? api->field_obj(avatar, "MVAvatar", "Health") : 0;
        ok_object most = avatar ? api->field_obj(avatar, "MVAvatar", "MaxHealth") : 0;
        if (!health || !most) return false;
        int32_t limit = (int32_t)api->invoke(most, nullptr, "get_Value", 0, nullptr, "", 'i');
        int32_t raw = (int32_t)api->invoke(health, nullptr, "get_Value", 0, nullptr, "", 'i');
        float current;
        std::memcpy(&current, &raw, 4);
        if (limit <= 0 || current >= (float)limit) return true;
        float full = (float)limit;
        int64_t bits = 0;
        std::memcpy(&bits, &full, 4);
        api->invoke(health, nullptr, "set_Value", 1, &bits, "f", 'v');
        return true;
    }

    bool SetPlayerPosition(const float* value) {
        if (!api) return false;
        ok_object avatar = LocalAvatar();
        if (!avatar) return false;
        ok_vec3 position{value[0], value[1], value[2]};
        int64_t argument = (int64_t)(uintptr_t)&position;
        api->invoke(avatar, "MVWorldObjectClient", "set_Position", 1, &argument, "p", 'v');
        return true;
    }

    ok_object PlayerBody() {
        ok_object manager = Controller("get_WOCM");
        ok_object player = LocalPlayer();
        int64_t id = player ? api->invoke(player, "MVPlayer", "get_WoId", 0, nullptr, "", 'i') : 0;
        return manager && id > 0 ? (ok_object)api->invoke(manager, "MVWorldObjectClientManager", "GetWorldObjectClient", 1, &id, "i", 'o') : 0;
    }

    bool PlacePlayer(const float* value, float yaw) {
        if (!api) return false;
        ok_object body = PlayerBody();
        if (!body) return false;
        ok_vec3 position{value[0], value[1], value[2]};
        float half = yaw * 3.14159265f / 360;
        ok_quat turn{0, std::sin(half), 0, std::cos(half)};
        int64_t arguments[] = {Pointer(&position), Pointer(&turn)};
        if (api->is_a(body, "MVAvatarLocal")) {
            api->invoke(body, "MVAvatarLocal", "SetTransform", 2, arguments, "pp", 'v');
            ok_object camera = Call(Controller("get_MainCameraManager"), "MainCameraManager", "get_CurrentCamera");
            if (camera) api->invoke(camera, "MVCameraBase", "Reset", 0, nullptr, "", 'v');
            return true;
        }
        api->invoke(body, "MVWorldObjectClient", "set_WorldPosition", 1, &arguments[0], "p", 'v');
        api->invoke(body, "MVWorldObjectClient", "set_WorldRotation", 1, &arguments[1], "p", 'v');
        return true;
    }

    namespace {
        void* Native(ok_object object) {
            void** field = object ? static_cast<void**>(api->field_ptr(object, "UnityEngine.Object", "m_CachedPtr")) : nullptr;
            return field ? *field : nullptr;
        }

        void MovePackage(ok_object package, const float* offset) {
            float* at = package ? (float*)api->field_ptr(package, nullptr, "position") : nullptr;
            if (!at) return;
            for (int i = 0; i < 3; i++) at[i] += offset[i];
        }

        void MoveTransform(ok_object transform, const float* offset) {
            float value[3];
            if (!transform || !Vector(Call(transform, "UnityEngine.Transform", "get_position"), value)) return;
            ok_vec3 moved{value[0] + offset[0], value[1] + offset[1], value[2] + offset[2]};
            int64_t argument = Pointer(&moved);
            api->invoke(transform, "UnityEngine.Transform", "set_position", 1, &argument, "p", 'v');
        }

        void CarrySmoothing(ok_object smooth, const float* offset) {
            ok_object mover = smooth ? api->field_obj(smooth, "SmoothCharacterController", "smoothPhysicsMovement") : 0;
            if (!mover) return;
            MovePackage(api->field_obj(mover, "SmoothPhysicsMovement", "current"), offset);
            MovePackage(api->field_obj(mover, "SmoothPhysicsMovement", "next"), offset);
            ok_object queue = api->field_obj(mover, "SmoothPhysicsMovement", "packages");
            ok_object queued = queue ? (ok_object)api->invoke(queue, nullptr, "ToArray", 0, nullptr, "", 'o') : 0;
            const ok_object* data = queued ? (const ok_object*)api->array_data(queued) : nullptr;
            int count = data ? api->array_length(queued) : 0;
            for (int i = 0; i < count; i++) MovePackage(data[i], offset);
            ok_object shown = Call(mover, "UnityEngine.Component", "get_transform");
            MoveTransform(shown, offset);
            ok_object owner = api->field_obj(mover, "SmoothPhysicsMovement", "worldObjectOwner");
            ok_object root = owner ? Call(owner, "MVWorldObjectClient", "get_Transform") : 0;
            if (root && Native(root) && Native(root) != Native(shown)) MoveTransform(root, offset);
        }
    }

    bool ShiftPlayer(const float* offset) {
        if (!api) return false;
        ok_object body = PlayerBody();
        if (!body) return false;
        ok_object target = body;
        const char* type = "MVWorldObjectClient";
        const char* read = "get_WorldPosition";
        const char* write = "set_WorldPosition";
        ok_object smooth = 0;
        if (api->is_a(body, "MVAvatarLocal")) {
            ok_object motor = Call(body, "MVAvatarLocal", "get_AvatarMotor");
            smooth = motor ? api->field_obj(motor, "AvatarMotor", "smoothCharacterController") : 0;
            target = Call(Call(smooth, "SmoothCharacterController", "get_Controller"), "UnityEngine.Component", "get_transform");
            type = "UnityEngine.Transform";
            read = "get_position";
            write = "set_position";
        }
        float value[3];
        if (!target || !Vector(Call(target, type, read), value)) return false;
        ok_vec3 moved{value[0] + offset[0], value[1] + offset[1], value[2] + offset[2]};
        int64_t argument = Pointer(&moved);
        api->invoke(target, type, write, 1, &argument, "p", 'v');
        if (smooth) CarrySmoothing(smooth, offset);
        return true;
    }

    bool ObjectTransform(int id, float* position, float* rotation) {
        if (!api || id <= 0) return false;
        ok_object manager = Controller("get_WOCM");
        int64_t argument = id;
        ok_object wo = manager ? (ok_object)api->invoke(manager, "MVWorldObjectClientManager", "GetWorldObjectClient", 1, &argument, "i", 'o') : 0;
        if (!wo || !Vector(Call(wo, "MVWorldObjectClient", "get_WorldPosition"), position)) return false;
        ok_object turn = Call(wo, "MVWorldObjectClient", "get_WorldRotation");
        return turn && api->unbox(turn, rotation, 4 * sizeof(float));
    }

    bool Alive(ok_object object) { return Native(object) != nullptr; }

    ok_object Avatar() { return api ? LocalAvatar() : 0; }

    ok_object Object(int id) {
        ok_object manager = api && id > 0 ? Controller("get_WOCM") : 0;
        int64_t argument = id;
        return manager ? (ok_object)api->invoke(manager, "MVWorldObjectClientManager", "GetWorldObjectClient", 1, &argument, "i", 'o') : 0;
    }

    ok_object ById(int instance) {
        int64_t argument = instance;
        return api && instance ? (ok_object)api->invoke(0, "UnityEngine.Object", "FindObjectFromInstanceID", 1, &argument, "i", 'o') : 0;
    }

    ok_object TypeOf(const std::string& qualified) { return api ? SystemType(qualified) : 0; }

    namespace {
        ok_object Hands() {
            ok_object avatar = LocalAvatar();
            ok_object hands = avatar ? api->field_obj(avatar, "MVAvatarLocal", "avatarEquipable") : 0;
            return Alive(hands) ? hands : 0;
        }
    }

    bool HoldPickup(int id) {
        ok_object pickup = Object(id);
        ok_object hands = pickup && api->is_a(pickup, "MVPickupItemBase") ? Hands() : 0;
        ok_object data = hands ? Call(pickup, "MVPickupItemBase", "get_ItemData") : 0;
        if (!data) return false;
        int64_t arguments[] = {
            api->invoke(pickup, "MVPickupItemBase", "get_Type", 0, nullptr, "", 'i'), 0, (int64_t)data,
            api->invoke(pickup, "MVPickupItemBase", "get_VariantID", 0, nullptr, "", 'i'),
        };
        return (api->invoke(hands, "AvatarEquipable", "Equip", 4, arguments, "iioi", 'i') & 0xFF) != 0;
    }

    bool HoldNothing() {
        ok_object hands = api ? Hands() : 0;
        if (!hands) return false;
        api->invoke(hands, "AvatarEquipable", "Unequip", 0, nullptr, "", 'v');
        return true;
    }

    bool Holstered(bool& away) {
        ok_object owner = api && Hands() ? Call(LocalAvatar(), "MVAvatarLocal", "get_PickupOwner") : 0;
        ok_object item = Alive(owner) ? api->field_obj(owner, "MVPickupOwner", "currentItem") : 0;
        if (!Alive(item) || (api->invoke(item, "PickupItem", "get_CanHolster", 0, nullptr, "", 'i') & 0xFF) == 0) return false;
        away = (api->invoke(item, "PickupItem", "get_IsHolstered", 0, nullptr, "", 'i') & 0xFF) != 0;
        return true;
    }

    bool Holster(bool away) {
        bool now = false;
        if (!Holstered(now)) return false;
        if (now != away) api->invoke(Hands(), "AvatarEquipable", away ? "Holster" : "Unholster", 0, nullptr, "", 'v');
        return true;
    }

    namespace {
        bool hidingUse = false;
        float useScale[3] = {1, 1, 1};

        ok_object UseIcon() {
            ok_object ui = Controller("get_PlayModeUI");
            ok_object inside = ui && api->is_a(ui, "DesktopPlayModeController") ? api->field_obj(ui, "DesktopPlayModeController", "inGameController") : 0;
            ok_object icon = Alive(inside) ? api->field_obj(inside, "DesktopInGameGUIController", "use") : 0;
            return Alive(icon) && api->is_a(icon, "ShowUse3D") ? icon : 0;
        }

        bool Lit(ok_object icon, const char* field) {
            ok_object object = api->field_obj(icon, "ShowUse3D", field);
            return Alive(object) && Active(object);
        }

        void TuckUse() {
            ok_object object = Call(UseIcon(), "UnityEngine.Component", "get_gameObject");
            float scale[3];
            if (!object || !Scale(object, scale)) return;
            static const float Zero[3] = {0, 0, 0};
            if (hidingUse && !Flat(scale)) {
                std::memcpy(useScale, scale, sizeof(scale));
                SetScale(object, Zero);
            }
            else if (!hidingUse && Flat(scale)) SetScale(object, useScale);
        }
    }

    bool Use(int& id, bool& affordable) {
        ok_object icon = api ? UseIcon() : 0;
        if (!icon) return false;
        affordable = Lit(icon, "canAfford");
        if (!affordable && !Lit(icon, "canNotAfford")) return false;
        ok_object avatar = LocalAvatar();
        ok_object handler = avatar ? api->field_obj(avatar, "MVAvatarLocal", "useInteractorHandler") : 0;
        ok_object list = Alive(handler) ? Call(handler, "UseInteractorHandler", "SortByDistance") : 0;
        if (!list || api->invoke(list, nullptr, "get_Count", 0, nullptr, "", 'i') < 1) return false;
        int64_t first = 0;
        ok_object nearest = (ok_object)api->invoke(list, nullptr, "get_Item", 1, &first, "i", 'o');
        if (!nearest) return false;
        id = (int)api->invoke(nearest, "UseInteractor", "get_WoOwnerID", 0, nullptr, "", 'i');
        return true;
    }

    void HideUse(bool on) {
        if (hidingUse == on) return;
        hidingUse = on;
        if (api) TuckUse();
    }

    namespace {
        int rideOn = 0;
        float ridePlace[3] = {0, 0, 0};
        float rideYaw = 0;

        ok_object Walker() {
            ok_object body = PlayerBody();
            ok_object motor = body && api->is_a(body, "MVAvatarLocal") ? Call(body, "MVAvatarLocal", "get_AvatarMotor") : 0;
            return Alive(motor) ? motor : 0;
        }

        void Turn(const float* q, const float* p, float* out) {
            float t[3] = {2 * (q[1] * p[2] - q[2] * p[1]), 2 * (q[2] * p[0] - q[0] * p[2]), 2 * (q[0] * p[1] - q[1] * p[0])};
            out[0] = p[0] + q[3] * t[0] + q[1] * t[2] - q[2] * t[1];
            out[1] = p[1] + q[3] * t[1] + q[2] * t[0] - q[0] * t[2];
            out[2] = p[2] + q[3] * t[2] + q[0] * t[1] - q[1] * t[0];
        }

        void MoveCamera(const float* offset) {
            ok_object camera = Call(Controller("get_MainCameraManager"), "MainCameraManager", "get_ProtectedTransform");
            float at[3];
            if (!camera || !Vector(Call(camera, "ProtectedTransform", "get_position"), at)) return;
            ok_vec3 moved{at[0] + offset[0], at[1] + offset[1], at[2] + offset[2]};
            int64_t argument = Pointer(&moved);
            api->invoke(camera, "ProtectedTransform", "set_position", 1, &argument, "p", 'v');
        }

        void LockWalk(bool on) {
            ok_object motor = Walker();
            if (!motor) return;
            int64_t value = !on;
            api->invoke(motor, "UnityEngine.Behaviour", "set_enabled", 1, &value, "i", 'v');
            value = on;
            api->invoke(motor, "AvatarMotor", "set_IsMovementLocked", 1, &value, "i", 'v');
            if (float* speed = static_cast<float*>(api->field_ptr(motor, "AvatarMotor", "velocityPrevFrame"))) speed[0] = speed[1] = speed[2] = 0;
        }

        void Face(ok_object body, float yaw) {
            ok_quat turn{0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
            int64_t argument = Pointer(&turn);
            ok_object smooth = api->field_obj(Walker(), "AvatarMotor", "smoothCharacterController");
            ok_object walker = Call(Call(smooth, "SmoothCharacterController", "get_Controller"), "UnityEngine.Component", "get_transform");
            if (walker) api->invoke(walker, "UnityEngine.Transform", "set_rotation", 1, &argument, "p", 'v');
            api->invoke(body, "MVWorldObjectClient", "set_WorldRotation", 1, &argument, "p", 'v');
        }
    }

    bool Ride(int id, const float* place, float yaw) {
        if (!Object(id) || !Walker()) return false;
        if (!rideOn) {
            LockWalk(true);
            int64_t idle = Pointer("Idle");
            api->invoke(PlayerBody(), "MVAvatarLocal", "SetAnimation", 1, &idle, "s", 'v');
        }
        rideOn = id;
        std::memcpy(ridePlace, place, sizeof(ridePlace));
        rideYaw = yaw;
        return true;
    }

    bool Riding(int& id) {
        id = rideOn;
        return rideOn != 0;
    }

    void LeaveRide() {
        if (!rideOn) return;
        rideOn = 0;
        if (api) LockWalk(false);
    }

    void Carry(bool late) {
        if (!api) return;
        if (hidingUse) TuckUse();
        if (!rideOn) return;
        ok_object body = PlayerBody();
        float at[3], q[4], now[3];
        if (!ObjectTransform(rideOn, at, q) || !body || !Walker()) {
            LeaveRide();
            return;
        }
        LockWalk(true);
        if (!Vector(Call(body, "MVWorldObjectClient", "get_WorldPosition"), now)) return;
        float place[3];
        Turn(q, ridePlace, place);
        float offset[3] = {at[0] + place[0] - now[0], at[1] + place[1] - now[1], at[2] + place[2] - now[2]};
        ShiftPlayer(offset);
        ok_object smooth = api->field_obj(Walker(), "AvatarMotor", "smoothCharacterController");
        if (Alive(smooth)) api->invoke(smooth, "SmoothCharacterController", "Reset", 0, nullptr, "", 'v');
        if (late) MoveCamera(offset);
        Face(body, std::atan2(2 * (q[0] * q[2] + q[3] * q[1]), 1 - 2 * (q[0] * q[0] + q[1] * q[1])) + rideYaw * 3.14159265f / 180);
    }

    namespace {
        struct Pose {
            float position[3];
            float rotation[4];
            int on = 0;
        };

        bool Settle(Pose& pose) {
            float at[3], q[4], place[3];
            if (!ObjectTransform(pose.on, at, q)) return false;
            Turn(q, pose.position, place);
            for (int i = 0; i < 3; i++) pose.position[i] = at[i] + place[i];
            const float* r = pose.rotation;
            float turned[4] = {
                q[3] * r[0] + q[0] * r[3] + q[1] * r[2] - q[2] * r[1],
                q[3] * r[1] - q[0] * r[2] + q[1] * r[3] + q[2] * r[0],
                q[3] * r[2] + q[0] * r[1] - q[1] * r[0] + q[2] * r[3],
                q[3] * r[3] - q[0] * r[0] - q[1] * r[1] - q[2] * r[2],
            };
            std::memcpy(pose.rotation, turned, sizeof(turned));
            return true;
        }

        std::map<int, Pose> placing;
        std::map<int, Pose> placedFrom;

        bool ReadPose(ok_object wo, Pose& pose) {
            ok_object turn = Call(wo, "MVWorldObjectClient", "get_Rotation");
            return Vector(Call(wo, "MVWorldObjectClient", "get_Position"), pose.position) && turn && api->unbox(turn, pose.rotation, sizeof(pose.rotation));
        }
    }

    void PlaceObject(int id, const float* position, const float* rotation, int on) {
        Pose& pose = placing[id];
        pose.on = on;
        std::memcpy(pose.position, position, sizeof(pose.position));
        std::memcpy(pose.rotation, rotation, sizeof(pose.rotation));
    }

    bool PlacedFrom(int id, float* position, float* rotation) {
        auto found = placedFrom.find(id);
        if (found == placedFrom.end()) return false;
        std::memcpy(position, found->second.position, sizeof(found->second.position));
        std::memcpy(rotation, found->second.rotation, sizeof(found->second.rotation));
        return true;
    }

    void ApplyPlaced() {
        std::map<int, Pose> wanted;
        wanted.swap(placing);
        placedFrom.clear();
        ok_object manager = api && !wanted.empty() ? Controller("get_WOCM") : 0;
        if (!manager) return;
        for (auto& [id, pose] : wanted) {
            int64_t argument = id;
            ok_object wo = (ok_object)api->invoke(manager, "MVWorldObjectClientManager", "GetWorldObjectClient", 1, &argument, "i", 'o');
            Pose before;
            if (!wo || !ReadPose(wo, before) || (pose.on && !Settle(pose))) continue;
            placedFrom[id] = before;
            ok_vec3 position{pose.position[0], pose.position[1], pose.position[2]};
            ok_quat rotation{pose.rotation[0], pose.rotation[1], pose.rotation[2], pose.rotation[3]};
            int64_t moved = Pointer(&position), turned = Pointer(&rotation);
            api->invoke(wo, "MVWorldObjectClient", pose.on ? "set_WorldPosition" : "set_Position", 1, &moved, "p", 'v');
            api->invoke(wo, "MVWorldObjectClient", pose.on ? "set_WorldRotation" : "set_Rotation", 1, &turned, "p", 'v');
        }
    }

    void ForgetPlaced() {
        placing.clear();
        placedFrom.clear();
    }

    namespace {
        std::vector<ok_object> countButtons;
        double countsFound = 0;
        constexpr double CountSearchSeconds = 1.0;

        std::vector<ok_object>& CountButtons() {
            double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (now - countsFound >= CountSearchSeconds) {
                countsFound = now;
                countButtons = FindAll("PlayerListButton, Assembly-CSharp");
            }
            return countButtons;
        }
    }

    void ShowPlayerCount(int count) {
        if (!api) return;
        std::string text = std::to_string(count);
        for (ok_object button : CountButtons()) {
            ok_object label = Alive(button) ? api->field_obj(button, "PlayerListButton", "playersCount") : 0;
            if (!Alive(label)) continue;
            char current[32] = {0};
            api->string_utf8(Call(label, "UnityEngine.UI.Text", "get_text"), current, sizeof(current));
            if (text == current) continue;
            int64_t argument = (int64_t)(uintptr_t)text.c_str();
            api->invoke(label, "UnityEngine.UI.Text", "set_text", 1, &argument, "s", 'v');
        }
    }

    void RecountPlayers() {
        if (!api) return;
        for (ok_object button : CountButtons())
            if (Alive(button)) api->invoke(button, "PlayerListButton", "UpdatePlayersCount", 0, nullptr, "", 'v');
    }

    ok_object CrosshairImage() {
        if (!api) return 0;
        ok_object type = SystemType("CrossHair, Assembly-CSharp");
        if (!type) return 0;
        int64_t search[] = {(int64_t)type, 1, 1, 0, 0, 0};
        for (ok_object object : Elements("crosshair")) {
            ok_object found = (ok_object)api->invoke(object, "UnityEngine.GameObject", "GetComponentsInternal", 6, search, "oiiiio", 'o');
            const ok_object* parts = (const ok_object*)api->array_data(found);
            if (!parts || api->array_length(found) == 0) continue;
            if (ok_object image = api->field_obj(parts[0], "CrossHair", "crossHair")) return image;
        }
        return 0;
    }

    bool TintCrosshair(const float* rgba) {
        ok_object image = CrosshairImage();
        if (!image) return false;
        float color[4] = {rgba[0], rgba[1], rgba[2], rgba[3]};
        int64_t argument = Pointer(&color);
        api->invoke(image, "UnityEngine.UI.Graphic", "set_color", 1, &argument, "p", 'v');
        return true;
    }

    std::vector<ok_object> FindAll(const std::string& qualifiedType) {
        std::vector<ok_object> objects;
        if (!api) return objects;
        ok_object type = SystemType(qualifiedType);
        if (!type) return objects;
        int64_t search[] = {(int64_t)type, IncludeInactive, ByInstance};
        ok_object found = (ok_object)api->invoke(0, "UnityEngine.Object", "FindObjectsByType", 3, search, "oii", 'o');
        const ok_object* data = (const ok_object*)api->array_data(found);
        int count = api->array_length(found);
        for (int i = 0; data && i < count; i++) objects.push_back(data[i]);
        return objects;
    }
}
