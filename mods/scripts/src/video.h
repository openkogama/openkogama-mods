#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct OkMod;

namespace video {
    using Locator = bool (*)(const std::string& id, std::string& url);
    using Space = bool (*)(std::uintmax_t bytes);

    void Attach(const OkMod* host);
    void SetStream(Locator locator);
    void SetSpace(Space check);
    bool Supported();
    bool Show(const std::string& owner, const std::vector<std::string>& files, bool stream, const float* position, float yaw, float width, float height, bool loop, float volume);
    void Hide();
    void Forget(const std::string& owner);
    void Tick();
    const std::string& Owner();
    const char* State();
    double Time();
    double Length();
    void Seek(double seconds);
    void Volume(float volume);
    void Pause(bool on);
}
