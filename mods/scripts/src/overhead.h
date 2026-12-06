#pragma once
#include <string>

struct OkMod;

namespace overhead {
    constexpr const char* Channel = "openkogama:overhead";

    void Attach(const OkMod* host);
    void Set(const std::string& state);
    void Clear();
    void Apply();
}
