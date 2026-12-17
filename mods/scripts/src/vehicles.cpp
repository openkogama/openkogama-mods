#include "vehicles.h"
#include "game.h"
#include "okmod.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>

namespace vehicles {
    namespace {
        constexpr float Degrees = 57.2957795f;
        constexpr int LookEvery = 15;
        constexpr double NeverLeft = 1e9;
        const char* const Motor = "HoverCraftMotor";
        const char* const Looks = "HoverCraftVisualization";

        const char* const Settings[] = {"thrustFactor", "dragCoefficientXZ", "dragCoefficentUp", "dragCoefficentDown", "angularSpeed", "jumpForce"};
        constexpr int SettingCount = sizeof(Settings) / sizeof(Settings[0]);

        struct Shape {
            std::string script;
            bool hum = true;
            bool thrusters = true;
            bool fades = true;
        };

        struct Pose {
            float height, pitch, roll;
        };

        const OkMod* api = nullptr;
        std::string holder;
        int held = 0;
        double before[SettingCount] = {};
        std::map<int, Shape> shapes;
        std::map<int, Pose> poses;
        int frames = 0;

        int64_t Pointer(const void* value) { return (int64_t)(uintptr_t)value; }

        ok_object Call(ok_object self, const char* type, const char* method) {
            return self ? (ok_object)api->invoke(self, type, method, 0, nullptr, "", 'o') : 0;
        }

        ok_object Body() {
            ok_object avatar = api ? game::Avatar() : 0;
            if (!avatar || (api->invoke(avatar, "MVAvatarLocal", "get_IsInVehicle", 0, nullptr, "", 'i') & 0xFF) == 0) return 0;
            ok_object body = api->field_obj(avatar, "MVAvatarLocal", "vehicleRigidBody");
            return game::Alive(body) && api->is_a(body, "SimpleVehicleMotorBase") ? body : 0;
        }

        ok_object Driving() {
            ok_object body = Body();
            return body && api->is_a(body, Motor) ? body : 0;
        }

        ok_object Controller(ok_object body) {
            ok_object smooth = body ? api->field_obj(body, "SimpleVehicleMotorBase", "smoothController") : 0;
            return Call(smooth, "SmoothCharacterController", "get_Controller");
        }

        ok_object Camera() {
            ok_object camera = Call(game::Controller("get_MainCameraManager"), "MainCameraManager", "get_CurrentCamera");
            return camera && api->is_a(camera, "VehicleCamera") ? camera : 0;
        }

        ok_object Shown(int id) {
            ok_object vehicle = game::Object(id);
            ok_object shown = vehicle && api->is_a(vehicle, "MVVehicleBase") ? api->field_obj(vehicle, "MVVehicleBase", "visualization") : 0;
            return game::Alive(shown) && api->is_a(shown, Looks) ? shown : 0;
        }

        void Return() {
            ok_object motor = held ? game::ById(held) : 0;
            held = 0;
            if (!game::Alive(motor) || !api->is_a(motor, Motor)) return;
            for (int i = 0; i < SettingCount; i++) api->set_field_num(motor, Motor, Settings[i], before[i]);
        }

        void Apply(int id, const Shape& shape) {
            ok_object shown = Shown(id);
            if (!shown) return;
            ok_object sound = api->field_obj(shown, Looks, "moving");
            if (game::Alive(sound)) {
                int64_t mute = !shape.hum;
                api->invoke(sound, "UnityEngine.AudioSource", "set_mute", 1, &mute, "i", 'v');
            }
            if (!shape.fades) api->set_field_num(shown, Looks, "unoccupiedTime", NeverLeft);
            ok_object list = api->field_obj(shown, Looks, "hoverCraftThrusters");
            int64_t count = list ? api->invoke(list, nullptr, "get_Count", 0, nullptr, "", 'i') : 0;
            int64_t on = shape.thrusters && api->field_num(shown, Looks, "useThrusters", 1) != 0;
            for (int64_t i = 0; i < count && i < 16; i++) {
                ok_object thruster = (ok_object)api->invoke(list, nullptr, "get_Item", 1, &i, "i", 'o');
                if (game::Alive(thruster)) api->invoke(thruster, "HoverCraftThruster", "ToggleOnOff", 1, &on, "i", 'v');
            }
        }
    }

    void Attach(const OkMod* host) { api = host; }

    bool Driven(int& id) {
        ok_object body = Body();
        ok_object smooth = body ? api->field_obj(body, "SimpleVehicleMotorBase", "smoothController") : 0;
        ok_object mover = smooth ? api->field_obj(smooth, "SmoothCharacterController", "smoothPhysicsMovement") : 0;
        ok_object owner = mover ? api->field_obj(mover, "SmoothPhysicsMovement", "worldObjectOwner") : 0;
        if (!owner) return false;
        id = (int)api->invoke(owner, nullptr, "get_Id", 0, nullptr, "", 'i');
        return id > 0;
    }

    bool Velocity(float* value) {
        ok_object motor = Driving();
        const float* speed = motor ? static_cast<const float*>(api->field_ptr(motor, Motor, "velocityPrevFrame")) : nullptr;
        if (!speed) return false;
        std::memcpy(value, speed, 3 * sizeof(float));
        return true;
    }

    bool SetVelocity(const float* value) {
        ok_object motor = Driving();
        float* speed = motor ? static_cast<float*>(api->field_ptr(motor, Motor, "velocityPrevFrame")) : nullptr;
        if (!speed) return false;
        std::memcpy(speed, value, 3 * sizeof(float));
        return true;
    }

    bool Heading(float& degrees) {
        ok_object transform = Call(Controller(Body()), "UnityEngine.Component", "get_transform");
        ok_object turn = Call(transform, "UnityEngine.Transform", "get_rotation");
        float q[4];
        if (!turn || !api->unbox(turn, q, sizeof(q))) return false;
        degrees = std::atan2(2 * (q[0] * q[2] + q[3] * q[1]), 1 - 2 * (q[0] * q[0] + q[1] * q[1])) * Degrees;
        return true;
    }

    bool SetHeading(float degrees) {
        ok_object transform = Call(Controller(Body()), "UnityEngine.Component", "get_transform");
        if (!transform) return false;
        float half = degrees / Degrees / 2;
        ok_quat turn{0, std::sin(half), 0, std::cos(half)};
        int64_t argument = Pointer(&turn);
        api->invoke(transform, "UnityEngine.Transform", "set_rotation", 1, &argument, "p", 'v');
        return true;
    }

    bool Grounded(bool& on) {
        ok_object body = Body();
        if (!body) return false;
        on = (api->invoke(body, "SimpleVehicleMotorBase", "get_Grounded", 0, nullptr, "", 'i') & 0xFF) != 0;
        return true;
    }

    bool View(float& degrees) {
        ok_object camera = api ? Camera() : 0;
        if (!camera) return false;
        degrees = (float)api->field_num(camera, "VehicleCamera", "rotationAroundY", 0);
        return true;
    }

    bool SetView(float degrees) {
        ok_object camera = api ? Camera() : 0;
        return camera && api->set_field_num(camera, "VehicleCamera", "rotationAroundY", degrees);
    }

    bool Pass(int id, bool through) {
        ok_object controller = Controller(Body());
        ok_object ignored = controller ? api->field_obj(controller, "MvCharacterController", "IgnoreWoIds") : 0;
        if (!ignored) return false;
        int64_t argument = id;
        api->invoke(ignored, nullptr, through ? "Add" : "Remove", 1, &argument, "i", 'i');
        return true;
    }

    void Hold(const std::string& script, bool on) {
        if (on) holder = script;
        else if (holder == script) {
            holder.clear();
            Return();
        }
    }

    void Look(const std::string& script, int id, bool hum, bool thrusters, bool fades) {
        Shape& shape = shapes[id];
        bool changed = shape.script != script || shape.hum != hum || shape.thrusters != thrusters || shape.fades != fades;
        shape = {script, hum, thrusters, fades};
        if (changed && api) Apply(id, shape);
        if (hum && thrusters && fades) shapes.erase(id);
    }

    void Hull(int id, float height, float pitch, float roll) { poses[id] = {height, pitch, roll}; }

    void Tick() {
        if (!api) return;
        if (!holder.empty()) {
            ok_object motor = Driving();
            int id = motor ? game::Id(motor) : 0;
            if (id != held) {
                Return();
                for (int i = 0; motor && i < SettingCount; i++) before[i] = api->field_num(motor, Motor, Settings[i], 0);
                held = id;
            }
            for (int i = 0; motor && i < SettingCount; i++) api->set_field_num(motor, Motor, Settings[i], 0);
        }
        if (++frames % LookEvery) return;
        for (auto shape = shapes.begin(); shape != shapes.end();) {
            if (!game::Object(shape->first)) {
                shape = shapes.erase(shape);
                continue;
            }
            Apply(shape->first, shape->second);
            ++shape;
        }
    }

    void Late() {
        std::map<int, Pose> wanted;
        wanted.swap(poses);
        if (!api) return;
        for (const auto& [id, pose] : wanted) {
            ok_object shown = Shown(id);
            ok_object root = shown ? api->field_obj(shown, Looks, "hoverCraftHullRoot") : 0;
            const float* base = shown ? static_cast<const float*>(api->field_ptr(shown, Looks, "localHoverCraftHullRootBasePosition")) : nullptr;
            if (!game::Alive(root) || !base) continue;
            ok_vec3 position{base[0], base[1] + pose.height, base[2]};
            float p = pose.pitch / Degrees / 2, r = pose.roll / Degrees / 2;
            float sp = std::sin(p), cp = std::cos(p), sr = std::sin(r), cr = std::cos(r);
            ok_quat turn{sp * cr, sp * sr, cp * sr, cp * cr};
            int64_t moved = Pointer(&position), turned = Pointer(&turn);
            api->invoke(root, "UnityEngine.Transform", "set_localPosition", 1, &moved, "p", 'v');
            api->invoke(root, "UnityEngine.Transform", "set_localRotation", 1, &turned, "p", 'v');
        }
    }

    void Forget(const std::string& script) {
        Hold(script, false);
        for (auto shape = shapes.begin(); shape != shapes.end();) {
            if (shape->second.script != script) {
                ++shape;
                continue;
            }
            if (api) Apply(shape->first, {script, true, true, true});
            shape = shapes.erase(shape);
        }
    }

    void Clear() {
        held = 0;
        shapes.clear();
        poses.clear();
    }
}
