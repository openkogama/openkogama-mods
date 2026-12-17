#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct OkMod;

namespace sound {
    struct Clip {
        std::vector<float> samples;
        int channels = 0;
        int rate = 0;
    };

    bool Decode(const std::string& bytes, Clip& clip);
    bool Valid(const std::string& file);
    void Attach(const OkMod* host);
    bool Play(const std::string& script, const std::filesystem::path& path, const std::string& file, float volume);
    bool Loop(const std::string& script, const std::filesystem::path& path, const std::string& name, const std::string& file, float volume, float pitch);
    void EndLoop(const std::string& script, const std::string& name);
    void Stop(const std::string& script);
    void Tick();
    void Forget(const std::string& script);
    void Close();
}
