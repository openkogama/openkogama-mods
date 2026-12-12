#include "video.h"
#include "images.h"
#include "okmod.h"
#include "runtime.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <thread>

namespace fs = std::filesystem;

namespace video {
    namespace {
        using Clock = std::chrono::steady_clock;

        constexpr int64_t TextureWidth = 1280;
        constexpr int64_t TextureHeight = 720;
        constexpr int64_t ColorFormat = 0;
        constexpr float Unit = 0.01f;
        constexpr int WorldSpace = 2;
        constexpr int FromUrl = 1;
        constexpr int ToTexture = 2;
        constexpr int Stretch = 5;
        constexpr int DirectAudio = 2;
        constexpr double EndSlack = 1.0;
        constexpr std::chrono::seconds OpenTimeout(30);

        enum class Stage { Idle, Fetching, Joining, Opening, Playing, Ended, Failed };

        struct Span {
            const void* begin;
            int length;
        };

        struct Calls {
            void (*url)(void*, Span*) = nullptr;
            void (*source)(void*, int) = nullptr;
            void (*renderMode)(void*, int) = nullptr;
            void (*targetTexture)(void*, void*) = nullptr;
            void (*aspectRatio)(void*, int) = nullptr;
            void (*audioOutputMode)(void*, int) = nullptr;
            void (*playOnAwake)(void*, bool) = nullptr;
            void (*looping)(void*, bool) = nullptr;
            void (*skipOnDrop)(void*, bool) = nullptr;
            void (*play)(void*) = nullptr;
            void (*pause)(void*) = nullptr;
            void (*stop)(void*) = nullptr;
            bool (*prepared)(void*) = nullptr;
            bool (*playing)(void*) = nullptr;
            double (*time)(void*) = nullptr;
            void (*seek)(void*, double) = nullptr;
            double (*length)(void*) = nullptr;
            uint32_t (*width)(void*) = nullptr;
            uint32_t (*height)(void*) = nullptr;
            void (*volume)(void*, uint16_t, float) = nullptr;
            void (*canvasMode)(void*, int) = nullptr;
        };

        struct Kept {
            ok_object object = 0;
            uintptr_t handle = 0;
        };

        struct Screen {
            std::string owner;
            std::vector<std::string> files;
            float position[3] = {0, 0, 0};
            float yaw = 0;
            float width = 0;
            float height = 0;
            float volume = 1;
            bool loop = false;
            bool paused = false;
            bool revealed = false;
            double seek = -1;
            double reached = 0;
            Stage stage = Stage::Idle;
            fs::path path;
            std::wstring address;
            std::shared_ptr<std::atomic<int>> joined;
            Clock::time_point opened;
            Kept object;
            Kept image;
            Kept player;
            Kept texture;
        };

        const OkMod* api = nullptr;
        Locator locate = nullptr;
        Space space = nullptr;
        Calls calls;
        void* (*resolve)(const char*) = nullptr;
        uintptr_t (*hold)(void*, int) = nullptr;
        void (*release)(uintptr_t) = nullptr;
        int supported = -1;
        Screen screen;
        std::map<fs::path, std::shared_ptr<std::atomic<int>>> joins;

        int64_t Pointer(const void* value) { return (int64_t)(uintptr_t)value; }

        template <typename T>
        bool Bind(T& target, const char* name) {
            target = reinterpret_cast<T>(resolve(name));
            if (!target) runtime::Log(std::string("video: this game has no ") + name);
            return target != nullptr;
        }

        ok_object Type(const char* qualified) {
            int64_t name = Pointer(qualified);
            return (ok_object)api->invoke(0, "System.Type", "GetType", 1, &name, "s", 'o');
        }

        bool Find() {
            HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
            if (!api || !game) return false;
            resolve = reinterpret_cast<void* (*)(const char*)>(GetProcAddress(game, "il2cpp_resolve_icall"));
            hold = reinterpret_cast<uintptr_t (*)(void*, int)>(GetProcAddress(game, "il2cpp_gchandle_new"));
            release = reinterpret_cast<void (*)(uintptr_t)>(GetProcAddress(game, "il2cpp_gchandle_free"));
            if (!resolve || !hold || !release) return false;
            const char* player = "UnityEngine.Video.VideoPlayer, UnityEngine.VideoModule";
            if (!Type(player) || !Type("UnityEngine.UI.RawImage, UnityEngine.UI") || !Type("UnityEngine.Canvas, UnityEngine.UIModule")) return false;
            return Bind(calls.url, "UnityEngine.Video.VideoPlayer::set_url_Injected")
                && Bind(calls.source, "UnityEngine.Video.VideoPlayer::set_source_Injected")
                && Bind(calls.renderMode, "UnityEngine.Video.VideoPlayer::set_renderMode_Injected")
                && Bind(calls.targetTexture, "UnityEngine.Video.VideoPlayer::set_targetTexture_Injected")
                && Bind(calls.aspectRatio, "UnityEngine.Video.VideoPlayer::set_aspectRatio_Injected")
                && Bind(calls.audioOutputMode, "UnityEngine.Video.VideoPlayer::set_audioOutputMode_Injected")
                && Bind(calls.playOnAwake, "UnityEngine.Video.VideoPlayer::set_playOnAwake_Injected")
                && Bind(calls.looping, "UnityEngine.Video.VideoPlayer::set_isLooping_Injected")
                && Bind(calls.skipOnDrop, "UnityEngine.Video.VideoPlayer::set_skipOnDrop_Injected")
                && Bind(calls.play, "UnityEngine.Video.VideoPlayer::Play_Injected")
                && Bind(calls.pause, "UnityEngine.Video.VideoPlayer::Pause_Injected")
                && Bind(calls.stop, "UnityEngine.Video.VideoPlayer::Stop_Injected")
                && Bind(calls.prepared, "UnityEngine.Video.VideoPlayer::get_isPrepared_Injected")
                && Bind(calls.playing, "UnityEngine.Video.VideoPlayer::get_isPlaying_Injected")
                && Bind(calls.time, "UnityEngine.Video.VideoPlayer::get_time_Injected")
                && Bind(calls.seek, "UnityEngine.Video.VideoPlayer::set_time_Injected")
                && Bind(calls.length, "UnityEngine.Video.VideoPlayer::get_length_Injected")
                && Bind(calls.width, "UnityEngine.Video.VideoPlayer::get_width_Injected")
                && Bind(calls.height, "UnityEngine.Video.VideoPlayer::get_height_Injected")
                && Bind(calls.volume, "UnityEngine.Video.VideoPlayer::SetDirectAudioVolume_Injected")
                && Bind(calls.canvasMode, "UnityEngine.Canvas::set_renderMode_Injected");
        }

        Kept Keep(ok_object object) {
            Kept kept;
            if (!object) return kept;
            kept.object = object;
            kept.handle = hold(reinterpret_cast<void*>(object), 0);
            return kept;
        }

        void Drop(Kept& kept) {
            if (kept.handle) release(kept.handle);
            kept = {};
        }

        void* Native(const Kept& kept) {
            if (!kept.object) return nullptr;
            void** field = static_cast<void**>(api->field_ptr(kept.object, "UnityEngine.Object", "m_CachedPtr"));
            return field ? *field : nullptr;
        }

        void Destroy(Kept& kept) {
            if (Native(kept)) {
                int64_t target = (int64_t)kept.object;
                api->invoke(0, "UnityEngine.Object", "Destroy", 1, &target, "o", 'v');
            }
            Drop(kept);
        }

        void Close() {
            try {
                if (void* player = Native(screen.player)) calls.stop(player);
            }
            catch (...) {
            }
            Drop(screen.player);
            Drop(screen.image);
            Destroy(screen.object);
            Destroy(screen.texture);
            screen.revealed = false;
        }

        void Fail(const std::string& reason) {
            runtime::Log("video: " + reason);
            Close();
            screen.stage = Stage::Failed;
        }

        ok_object Add(ok_object object, const char* qualified) {
            int64_t type = (int64_t)Type(qualified);
            return type ? (ok_object)api->invoke(object, "UnityEngine.GameObject", "AddComponent", 1, &type, "o", 'o') : 0;
        }

        ok_object Transform() {
            return (ok_object)api->invoke(screen.object.object, "UnityEngine.GameObject", "get_transform", 0, nullptr, "", 'o');
        }

        void Size(float width, float height) {
            ok_object transform = Transform();
            if (!transform) return;
            float size[2] = {width / Unit, height / Unit};
            int64_t value = Pointer(size);
            api->invoke(transform, "UnityEngine.RectTransform", "set_sizeDelta", 1, &value, "p", 'v');
        }

        void Place() {
            ok_object transform = Transform();
            if (!transform) return;
            ok_vec3 position{screen.position[0], screen.position[1], screen.position[2]};
            float half = (screen.yaw + 180) * 3.14159265f / 360;
            ok_quat turn{0, std::sin(half), 0, std::cos(half)};
            ok_vec3 scale{Unit, Unit, Unit};
            int64_t value = Pointer(&position);
            api->invoke(transform, "UnityEngine.Transform", "set_position", 1, &value, "p", 'v');
            value = Pointer(&turn);
            api->invoke(transform, "UnityEngine.Transform", "set_rotation", 1, &value, "p", 'v');
            value = Pointer(&scale);
            api->invoke(transform, "UnityEngine.Transform", "set_localScale", 1, &value, "p", 'v');
        }

        void Tint(float shade) {
            if (!Native(screen.image)) return;
            float color[4] = {shade, shade, shade, 1};
            int64_t value = Pointer(color);
            api->invoke(screen.image.object, "UnityEngine.UI.Graphic", "set_color", 1, &value, "p", 'v');
        }

        void Open() {
            int64_t name = Pointer("openkogama video");
            screen.object = Keep(api->new_object("UnityEngine.GameObject", 1, &name, "s"));
            if (!Native(screen.object)) return Fail("the game made no object for the screen");
            int64_t target = (int64_t)screen.object.object;
            api->invoke(0, "UnityEngine.Object", "DontDestroyOnLoad", 1, &target, "o", 'v');
            Kept canvas = Keep(Add(screen.object.object, "UnityEngine.Canvas, UnityEngine.UIModule"));
            screen.image = Keep(Add(screen.object.object, "UnityEngine.UI.RawImage, UnityEngine.UI"));
            screen.player = Keep(Add(screen.object.object, "UnityEngine.Video.VideoPlayer, UnityEngine.VideoModule"));
            int64_t size[] = {TextureWidth, TextureHeight, 0, ColorFormat};
            screen.texture = Keep(api->new_object("UnityEngine.RenderTexture", 4, size, "iiii"));
            void* surface = Native(canvas);
            void* player = Native(screen.player);
            void* texture = Native(screen.texture);
            if (surface) calls.canvasMode(surface, WorldSpace);
            Drop(canvas);
            if (!surface || !player || !texture || !Native(screen.image)) return Fail("the game made no player for the screen");

            int64_t picture = (int64_t)screen.texture.object;
            api->invoke(screen.image.object, "UnityEngine.UI.RawImage", "set_texture", 1, &picture, "o", 'v');
            int64_t off = 0;
            api->invoke(screen.image.object, "UnityEngine.UI.Graphic", "set_raycastTarget", 1, &off, "i", 'v');
            Tint(0);
            Size(screen.width, screen.height);
            Place();

            calls.playOnAwake(player, false);
            calls.source(player, FromUrl);
            calls.renderMode(player, ToTexture);
            calls.targetTexture(player, texture);
            calls.aspectRatio(player, Stretch);
            calls.audioOutputMode(player, DirectAudio);
            calls.looping(player, screen.loop);
            calls.skipOnDrop(player, true);
            std::wstring file = screen.address.empty() ? screen.path.wstring() : screen.address;
            Span url{file.data(), (int)file.size()};
            calls.url(player, &url);
            calls.play(player);
            screen.opened = Clock::now();
            screen.reached = 0;
            screen.stage = Stage::Opening;
        }

        std::string Name(const std::vector<std::string>& files) {
            uint64_t hash = 14695981039346656037ull;
            for (const std::string& file : files)
                for (char c : file) hash = (hash ^ (unsigned char)c) * 1099511628211ull;
            char text[40];
            std::snprintf(text, sizeof(text), "%016llx-%u", (unsigned long long)hash, (unsigned)files.size());
            return files.front().substr(0, 16) + "-" + text + ".mp4";
        }

        bool Mp4(const fs::path& file) {
            char head[8] = {};
            std::ifstream in(file, std::ios::binary);
            return in.read(head, sizeof(head)) && std::equal(head + 4, head + 8, "ftyp");
        }

        void Join(std::vector<fs::path> parts, fs::path target, std::shared_ptr<std::atomic<int>> done) {
            fs::path partial = target;
            partial += ".part";
            bool ok = true;
            {
                std::ofstream out(partial, std::ios::binary | std::ios::trunc);
                std::vector<char> buffer(1 << 16);
                for (const fs::path& part : parts) {
                    std::ifstream in(part, std::ios::binary);
                    if (!in || !out) {
                        ok = false;
                        break;
                    }
                    while (in.read(buffer.data(), (std::streamsize)buffer.size()) || in.gcount() > 0) out.write(buffer.data(), in.gcount());
                }
                out.flush();
                ok = ok && out.good();
            }
            std::error_code error;
            if (ok) fs::rename(partial, target, error);
            ok = ok && !error;
            if (!ok) fs::remove(partial, error);
            done->store(ok ? 1 : 2);
        }

        void Fetch() {
            if (!screen.address.empty()) return Open();
            std::vector<fs::path> parts;
            bool waiting = false;
            std::error_code error;
            for (const std::string& file : screen.files) {
                fs::path path;
                images::State state = images::Locate(file, path);
                if (parts.empty()) {
                    screen.path = path.parent_path() / Name(screen.files);
                    if (!path.empty() && fs::exists(screen.path, error)) return Open();
                }
                if (state == images::State::Failed) return Fail("the server did not give the file");
                if (state == images::State::Loading) waiting = true;
                parts.push_back(path);
            }
            if (waiting) return;
            if (!Mp4(parts.front())) return Fail("the file is not an mp4");
            for (const auto& [joining, state] : joins)
                if (joining != screen.path && state->load() == 0) return;
            std::uintmax_t needed = 0;
            for (const fs::path& part : parts) needed += fs::file_size(part, error);
            if (error || !space || !space(needed)) return Fail("there is no room left for videos");
            screen.stage = Stage::Joining;
            std::shared_ptr<std::atomic<int>>& running = joins[screen.path];
            if (running && running->load() == 0) {
                screen.joined = running;
                return;
            }
            running = screen.joined = std::make_shared<std::atomic<int>>(0);
            std::thread(Join, parts, screen.path, screen.joined).detach();
        }

        void Fit(void* player) {
            float wide = (float)calls.width(player), tall = (float)calls.height(player);
            if (wide < 1 || tall < 1) return;
            float scale = std::min(screen.width / wide, screen.height / tall);
            Size(wide * scale, tall * scale);
        }

        void Watch() {
            void* player = Native(screen.player);
            if (!player) {
                Close();
                screen.stage = Stage::Failed;
                return;
            }
            if (screen.stage == Stage::Opening) {
                if (!calls.prepared(player)) {
                    if (Clock::now() - screen.opened > OpenTimeout) Fail("the game could not open the file");
                    return;
                }
                Fit(player);
                calls.volume(player, 0, screen.volume);
                if (screen.seek >= 0) calls.seek(player, screen.seek);
                screen.seek = -1;
                if (screen.paused) calls.pause(player);
                screen.stage = Stage::Playing;
                char line[96];
                std::snprintf(line, sizeof(line), "video: %ux%u, %.0f s", calls.width(player), calls.height(player), calls.length(player));
                runtime::Log(line);
            }
            double time = calls.time(player);
            screen.reached = std::max(screen.reached, time);
            if (!screen.revealed && time > 0) {
                screen.revealed = true;
                Tint(1);
            }
            double length = calls.length(player);
            if (!screen.loop && !screen.paused && length > 0 && screen.reached >= length - EndSlack && !calls.playing(player)) screen.stage = Stage::Ended;
        }
    }

    void Attach(const OkMod* host) { api = host; }

    void SetStream(Locator locator) { locate = locator; }

    void SetSpace(Space check) { space = check; }

    bool Supported() {
        if (supported < 0) {
            supported = Find() ? 1 : 0;
            if (!supported) runtime::Log("video: this game cannot play video");
        }
        return supported == 1;
    }

    bool Show(const std::string& owner, const std::vector<std::string>& files, bool stream, const float* position, float yaw, float width, float height, bool loop, float volume) {
        if (files.empty() || !Supported()) return false;
        std::string url;
        if (stream && !(locate && locate(files.front(), url))) return false;
        Hide();
        screen.address.assign(url.begin(), url.end());
        screen.owner = owner;
        screen.files = files;
        std::copy(position, position + 3, screen.position);
        screen.yaw = yaw;
        screen.width = width;
        screen.height = height;
        screen.loop = loop;
        screen.volume = volume;
        screen.stage = Stage::Fetching;
        return true;
    }

    void Hide() {
        if (supported == 1) Close();
        screen = Screen();
    }

    void Forget(const std::string& owner) {
        if (screen.stage != Stage::Idle && screen.owner == owner) Hide();
    }

    void Tick() {
        if (supported != 1) return;
        try {
            if (screen.stage == Stage::Fetching) Fetch();
            else if (screen.stage == Stage::Joining) {
                int joined = screen.joined ? screen.joined->load() : 2;
                if (joined == 1) Open();
                else if (joined == 2) Fail("the file could not be put together");
            }
            else if (screen.stage == Stage::Opening || screen.stage == Stage::Playing) Watch();
        }
        catch (...) {
            Fail("the game refused the player");
        }
    }

    const std::string& Owner() { return screen.owner; }

    const char* State() {
        switch (screen.stage) {
            case Stage::Idle: return "none";
            case Stage::Playing: return screen.paused ? "paused" : "playing";
            case Stage::Ended: return "ended";
            case Stage::Failed: return "failed";
            default: return "loading";
        }
    }

    double Time() {
        void* player = screen.stage == Stage::Playing || screen.stage == Stage::Ended ? Native(screen.player) : nullptr;
        return player ? calls.time(player) : -1;
    }

    double Length() {
        void* player = screen.stage == Stage::Playing || screen.stage == Stage::Ended ? Native(screen.player) : nullptr;
        return player ? calls.length(player) : -1;
    }

    void Seek(double seconds) {
        if (screen.stage == Stage::Fetching || screen.stage == Stage::Joining || screen.stage == Stage::Opening) screen.seek = seconds;
        else if (screen.stage == Stage::Playing)
            if (void* player = Native(screen.player)) calls.seek(player, seconds);
    }

    void Volume(float volume) {
        screen.volume = volume;
        if (screen.stage != Stage::Playing) return;
        if (void* player = Native(screen.player)) calls.volume(player, 0, volume);
    }

    void Pause(bool on) {
        if (screen.paused == on) return;
        screen.paused = on;
        if (screen.stage != Stage::Playing) return;
        void* player = Native(screen.player);
        if (!player) return;
        if (on) calls.pause(player);
        else calls.play(player);
    }
}
