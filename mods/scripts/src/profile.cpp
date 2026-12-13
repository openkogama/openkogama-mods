#include "profile.h"
#include <cstdint>
#include <cstring>
#include <string>

namespace profile {
    namespace {
        const OkMod* api = nullptr;
        constexpr const char* Manager = "Assets.Scripts.ProfileSettings.ProfileSettingsManager";
        constexpr const char* Types[Count] = {
            nullptr,
            "MV.WorldObject.MetaData.TargetFrameRateValue, MVWorldObject",
            "MV.WorldObject.MetaData.TextureQualityLevel, MVWorldObject",
            "UnityEngine.FilterMode, UnityEngine.CoreModule",
            "MV.WorldObject.MetaData.AnistropicFilteringLevel, MVWorldObject",
            "MV.WorldObject.MetaData.AntiAliasingLevel, MVWorldObject",
            "MV.WorldObject.MetaData.LightingQualityLevel, MVWorldObject",
        };

        int64_t Pointer(const void* value) { return (int64_t)(uintptr_t)value; }

        ok_object Boxed(int key, double value) {
            if (key == 0) {
                float number = (float)value;
                int64_t bits = 0;
                std::memcpy(&bits, &number, sizeof(number));
                return (ok_object)api->invoke(0, "UnityEngine.Mathf", "Abs", 1, &bits, "f", 'o');
            }
            int64_t name = Pointer(Types[key]);
            ok_object type = (ok_object)api->invoke(0, "System.Type", "GetType", 1, &name, "s", 'o');
            if (!type) return 0;
            std::string number = std::to_string((int)value);
            int64_t args[] = {(int64_t)type, Pointer(number.c_str())};
            return (ok_object)api->invoke(0, "System.Enum", "Parse", 2, args, "os", 'o');
        }
    }

    void Attach(const OkMod* host) { api = host; }

    bool Get(int key, double& value) {
        if (!api || key < 0 || key >= Count) return false;
        int64_t argument = key;
        ok_object boxed = (ok_object)api->invoke(0, Manager, "GetSettingValue", 1, &argument, "i", 'o');
        if (!boxed) return false;
        if (key == 0) {
            float number = 0;
            if (!api->unbox(boxed, &number, sizeof(number))) return false;
            value = number;
            return true;
        }
        int32_t whole = 0;
        if (!api->unbox(boxed, &whole, sizeof(whole))) return false;
        value = whole;
        return true;
    }

    bool Set(int key, double value) {
        if (!api || key < 0 || key >= Count) return false;
        ok_object boxed = Boxed(key, value);
        if (!boxed) return false;
        int64_t args[] = {key, (int64_t)boxed};
        api->invoke(0, Manager, "SetSettingValue", 2, args, "io", 'v');
        return true;
    }

    bool Reset() {
        if (!api) return false;
        api->invoke(0, Manager, "ResetToDefaultValues", 0, nullptr, "", 'v');
        return true;
    }
}
