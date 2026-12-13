#pragma once
#include <string>
#include <vector>
#include "okmod.h"

namespace chat {
    struct Line {
        int id;
        std::string text;
    };

    struct Input {
        std::string text;
        size_t caret = 0;
        size_t anchor = 0;
        bool typing = false;
        std::string channel;
    };

    void Attach(const OkMod* host);
    bool Lines(std::vector<Line>& lines);
    bool Typing(Input& input);
}
