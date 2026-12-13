#pragma once
#include "okmod.h"

namespace profile {
    constexpr int Count = 7;

    void Attach(const OkMod* host);
    bool Get(int key, double& value);
    bool Set(int key, double value);
    bool Reset();
}
