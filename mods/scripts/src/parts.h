#pragma once
#include <string>

struct OkMod;

namespace parts {
    struct Cut {
        float low[3] = {0, 0, 0};
        float high[3] = {0, 0, 0};
        int axis = -1;
        float radius = 0;

        bool operator==(const Cut& other) const {
            for (int i = 0; i < 3; i++)
                if (low[i] != other.low[i] || high[i] != other.high[i]) return false;
            return axis == other.axis && radius == other.radius;
        }
    };

    void Attach(const OkMod* host);
    bool Take(const std::string& script, int id, const std::string& name, const Cut& cut);
    bool Turn(int id, const std::string& name, const float* rotation, const float* offset);
    bool Return(int id, const std::string& name);
    const char* Solid(const std::string& script, int id, bool on);
    const char* Far(const std::string& script, int id);
    bool Limb(const std::string& script, int id, const std::string& bone, bool shown);
    void Tick();
    void Forget(const std::string& script);
    void Clear();
}
