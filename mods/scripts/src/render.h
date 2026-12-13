#pragma once

namespace render {
    bool Start();
    void Frame();
    void Stop();
    bool Release(const char* name);
}
