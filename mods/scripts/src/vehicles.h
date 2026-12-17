#pragma once
#include <string>

struct OkMod;

namespace vehicles {
    void Attach(const OkMod* host);
    bool Driven(int& id);
    bool Velocity(float* value);
    bool SetVelocity(const float* value);
    bool Heading(float& degrees);
    bool SetHeading(float degrees);
    bool Grounded(bool& on);
    bool View(float& degrees);
    bool SetView(float degrees);
    bool Pass(int id, bool through);
    void Hold(const std::string& script, bool on);
    void Look(const std::string& script, int id, bool hum, bool thrusters, bool fades);
    void Hull(int id, float height, float pitch, float roll);
    void Tick();
    void Late();
    void Forget(const std::string& script);
    void Clear();
}
