#include "chat.h"
#include "game.h"
#include <algorithm>
#include <chrono>
#include <cstdint>

namespace chat {
    namespace {
        const OkMod* api = nullptr;
        ok_object controller = 0;
        double searched = -1;
        constexpr double SearchSeconds = 1.0;

        double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

        bool Alive(ok_object object) {
            void** field = object ? static_cast<void**>(api->field_ptr(object, "UnityEngine.Object", "m_CachedPtr")) : nullptr;
            return field && *field;
        }

        ok_object Get(ok_object self, const char* type, const char* method) {
            return self ? (ok_object)api->invoke(self, type, method, 0, nullptr, "", 'o') : 0;
        }

        bool Shown(ok_object component) {
            ok_object object = Get(component, "UnityEngine.Component", "get_gameObject");
            return object && (api->invoke(object, "UnityEngine.GameObject", "get_activeInHierarchy", 0, nullptr, "", 'i') & 0xFF) != 0;
        }

        ok_object Controller() {
            bool alive = Alive(controller);
            if (alive && Shown(controller)) return controller;
            double now = Now();
            if (searched >= 0 && now - searched < SearchSeconds) return alive ? controller : 0;
            searched = now;
            ok_object first = 0, shown = 0;
            for (ok_object found : game::FindAll("ChatControllerUGUI, Assembly-CSharp")) {
                if (!Alive(found)) continue;
                if (!first) first = found;
                if (!shown && Shown(found)) shown = found;
            }
            controller = shown ? shown : first;
            return controller;
        }

        std::string Utf8(ok_object text) {
            int needed = text ? api->string_utf8(text, nullptr, 0) : 0;
            if (needed <= 0) return {};
            std::string out((size_t)needed + 1, '\0');
            api->string_utf8(text, out.data(), needed + 1);
            out.resize((size_t)needed);
            return out;
        }

        size_t Offset(const std::string& text, int64_t units) {
            size_t at = 0;
            for (int64_t counted = 0; at < text.size() && counted < units;) {
                unsigned char lead = (unsigned char)text[at];
                size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
                counted += length == 4 ? 2 : 1;
                at = std::min(text.size(), at + length);
            }
            return at;
        }
    }

    void Attach(const OkMod* host) { api = host; }

    bool Lines(std::vector<Line>& lines) {
        ok_object self = api ? Controller() : 0;
        ok_object queue = self ? api->field_obj(self, "ChatControllerBase", "lines") : 0;
        if (!queue) return false;
        int size = (int)api->field_num(queue, nullptr, "_size", -1);
        if (size == 0) return true;
        ok_object items = api->field_obj(queue, nullptr, "_array");
        const ok_object* data = items ? (const ok_object*)api->array_data(items) : nullptr;
        int capacity = items ? api->array_length(items) : 0;
        int head = (int)api->field_num(queue, nullptr, "_head", -1);
        if (!data || size < 0 || size > capacity || head < 0 || head >= capacity) return false;
        for (int i = 0; i < size; i++) {
            ok_object line = data[(head + i) % capacity];
            if (!Alive(line)) continue;
            int id = (int)api->invoke(line, "UnityEngine.Object", "GetInstanceID", 0, nullptr, "", 'i');
            lines.push_back({id, Utf8(Get(line, "UnityEngine.UI.Text", "get_text"))});
        }
        return true;
    }

    bool Typing(Input& input) {
        ok_object self = api ? Controller() : 0;
        ok_object field = self ? api->field_obj(self, "ChatControllerUGUI", "inputField") : 0;
        if (!Alive(field)) return false;
        input.text = Utf8(Get(field, "UnityEngine.UI.InputField", "get_text"));
        input.typing = (api->invoke(field, "UnityEngine.UI.InputField", "get_isFocused", 0, nullptr, "", 'i') & 0xFF) != 0;
        input.caret = Offset(input.text, api->invoke(field, "UnityEngine.UI.InputField", "get_caretPosition", 0, nullptr, "", 'i'));
        input.anchor = Offset(input.text, api->invoke(field, "UnityEngine.UI.InputField", "get_selectionAnchorPosition", 0, nullptr, "", 'i'));
        ok_object sender = Get(self, "ChatControllerBase", "get_MessageController");
        ok_object label = sender ? api->field_obj(sender, "SendMessageControl", "currentChat") : 0;
        if (Alive(label)) input.channel = Utf8(Get(label, "UnityEngine.UI.Text", "get_text"));
        return true;
    }
}
