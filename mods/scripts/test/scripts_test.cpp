#include "api.h"
#include "build.h"
#include "frame.h"
#include "images.h"
#include "runtime.h"
#include "sound.h"
#include "textures.h"
#include "imgui.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace render {
    bool Release(const char*) { return false; }
}

namespace {
    const unsigned char Picture[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02,
        0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf4, 0x22, 0x7f, 0x8a, 0x00, 0x00, 0x00, 0x0e, 0x49, 0x44, 0x41,
        0x54, 0x78, 0x9c, 0x63, 0xd0, 0xef, 0x79, 0xf1, 0x1f, 0x04, 0x00, 0x19, 0xb6, 0x06, 0x9f, 0xf1, 0x5d, 0xe8, 0xb4, 0x00,
        0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
    };

    std::vector<std::string> lines;
    std::vector<std::string> sent;
    int failed = 0;
    fs::path served;

    images::State Serve(const std::string& id, fs::path& path) {
        path = served;
        if (id == std::string(64, 'a')) return images::State::Ready;
        return id == std::string(64, 'b') ? images::State::Loading : images::State::Failed;
    }

    bool Record(const std::string& name, const std::string& data) {
        sent.push_back(name + " " + data);
        return true;
    }

    void Collect(const std::string& line) {
        lines.push_back(line);
        std::printf("  %s\n", line.c_str());
    }

    bool Logged(const std::string& script, const std::string& part) {
        std::string prefix = "[" + script + "] ";
        for (const std::string& line : lines)
            if (line.compare(0, prefix.size(), prefix) == 0 && line.find(part) != std::string::npos) return true;
        return false;
    }

    void Expect(bool ok, const char* what) {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok) failed++;
    }

    std::string Wave(int format, int channels, int rate, int bits, const std::string& samples, bool extensible = false) {
        auto put = [](std::string& out, uint32_t value, int bytes) {
            for (int i = 0; i < bytes; i++) out += (char)(value >> (8 * i) & 0xFF);
        };
        std::string fmt;
        put(fmt, extensible ? 0xFFFE : format, 2);
        put(fmt, channels, 2);
        put(fmt, rate, 4);
        put(fmt, rate * channels * bits / 8, 4);
        put(fmt, channels * bits / 8, 2);
        put(fmt, bits, 2);
        if (extensible) {
            put(fmt, 22, 2);
            put(fmt, bits, 2);
            put(fmt, 0, 4);
            put(fmt, format, 2);
            fmt += std::string(14, '\0');
        }
        std::string body = "WAVE";
        body += "LIST";
        put(body, 3, 4);
        body += "abc";
        body += '\0';
        body += "fmt ";
        put(body, (uint32_t)fmt.size(), 4);
        body += fmt;
        body += "data";
        put(body, (uint32_t)samples.size(), 4);
        body += samples;
        std::string out = "RIFF";
        put(out, (uint32_t)body.size(), 4);
        return out + body;
    }

    void Write(const fs::path& path, const std::string& text) {
        std::ofstream file(path, std::ios::binary);
        file << text;
    }

    struct Result {
        size_t vertices = 0;
        size_t pictures = 0;
        size_t nearest = 0;
        size_t atlases = 0;
        double slowest = 0;
    };

    void Run(int frames, Result& result) {
        ImGuiIO& io = ImGui::GetIO();
        for (int i = 0; i < frames; i++) {
            auto start = std::chrono::steady_clock::now();
            io.DeltaTime = 1.0f / 60.0f;
            runtime::Tick(1.0 / 60.0);
            double scripts = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            api::LoadFonts();
            ImGui::NewFrame();
            auto drawing = std::chrono::steady_clock::now();
            images::Sweep();
            runtime::Draw();
            scripts += std::chrono::duration<double>(std::chrono::steady_clock::now() - drawing).count();
            ImGui::Render();
            auto frame = frame::Build(ImGui::GetDrawData());
            result.vertices = std::max(result.vertices, frame->vertices.size());
            for (const frame::Command& command : frame->commands)
                if (command.nearest) result.nearest++;
            for (const textures::Op& op : textures::Take()) {
                if (op.kind != textures::Op::Create) continue;
                if (op.width == 2 && op.height == 1) result.pictures++;
                else result.atlases++;
            }
            result.slowest = std::max(result.slowest, scripts);
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: scripts_test <folder>\n");
        return 2;
    }
    fs::path folder = fs::temp_directory_path() / "openkogama-scripts-test";
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder);
    fs::copy(fs::u8path(argv[1]) / "scripts", folder, fs::copy_options::recursive);
    std::ofstream(folder / "hud" / "dot.png", std::ios::binary).write(reinterpret_cast<const char*>(Picture), sizeof(Picture));
    served = folder / "hud" / "served.png";
    std::ofstream(served, std::ios::binary).write(reinterpret_cast<const char*>(Picture), sizeof(Picture));

    runtime::SetLogger(Collect);
    api::SetSender(Record);
    images::SetSource(Serve);
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280, 720);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    io.ConfigErrorRecoveryEnableAssert = false;
    api::Style();

    runtime::Open({{folder, ""}});
    Result result;
    Run(5, result);
    api::Key("F7", true);
    api::Key("F7", false);
    api::Wheel(1);
    api::Wheel(1);
    runtime::Emit("world");
    runtime::Emit("message", {runtime::Arg::Of(std::string("test:reply")), runtime::Arg::Of(std::string("42"))});
    Run(40, result);

    Expect(Logged("sandbox", "sandbox ok"), "the sandbox keeps files, processes, bytecode and finalizers away");
    Expect(Logged("hud", "isolated"), "scripts do not share globals");
    Expect(Logged("hud", "outside ok"), "drawing outside on(\"draw\") is refused");
    Expect(Logged("hud", "screen 1280x720"), "screen.size reports the window");
    Expect(Logged("hud", "key F7 true") && Logged("hud", "key F7 false"), "keys reach scripts");
    Expect(Logged("hud", "world"), "game events reach scripts");
    Expect(sent.size() == 1 && sent[0] == "test:hello from lua", "server.send hands messages to the game's connection");
    Expect(Logged("hud", "message test:reply 42"), "messages from the server reach scripts");
    Expect(Logged("timers", "timers ok"), "after and every fire on time");
    Expect(Logged("loop", "took too long") && Logged("loop", "stopped after"), "an endless loop is cut off and the script stops");
    Expect(Logged("trap", "took too long"), "an endless loop behind pcall is cut off");
    Expect(Logged("pattern", "took too long"), "a slow string pattern is cut off");
    Expect(Logged("memory", "not enough memory"), "the memory limit holds");
    Expect(Logged("failing", "stopped after 10 errors"), "a script that keeps failing stops");
    Expect(Logged("broken", "unexpected symbol"), "a syntax error is reported");
    Expect(result.vertices > 0, "the hud produces geometry");
    Expect(Logged("hud", "styles ok"), "styles take imgui's names and refuse the rest");
    Expect(Logged("hud", "hud without a game"), "hud answers nothing without a game and refuses bad names");
    Expect(Logged("hud", "sound without a game"), "sound.play answers false without a game and refuses files outside the script folder");
    {
        sound::Clip mono, stereo, floats, wide;
        std::string half = std::string("\x00\x40\x00\xC0", 4);
        float one = 1, minus = -0.25f;
        std::string pair(8, '\0');
        std::memcpy(pair.data(), &one, 4);
        std::memcpy(pair.data() + 4, &minus, 4);
        bool decoded = sound::Decode(Wave(1, 1, 22050, 16, half), mono) && mono.channels == 1 && mono.rate == 22050
            && mono.samples.size() == 2 && mono.samples[0] == 0.5f && mono.samples[1] == -0.5f
            && sound::Decode(Wave(1, 2, 48000, 24, std::string("\x00\x00\x40\x00\x00\xC0", 6)), stereo) && stereo.channels == 2
            && stereo.samples.size() == 2 && stereo.samples[0] == 0.5f && stereo.samples[1] == -0.5f
            && sound::Decode(Wave(3, 2, 44100, 32, pair), floats) && floats.samples.size() == 2 && floats.samples[0] == 1 && floats.samples[1] == -0.25f
            && sound::Decode(Wave(1, 1, 8000, 8, std::string("\x80\xC0", 2), true), wide) && wide.samples.size() == 2 && wide.samples[0] == 0 && wide.samples[1] == 0.5f;
        sound::Clip refused;
        bool rejected = !sound::Decode("RIFF", refused) && !sound::Decode(Wave(2, 1, 22050, 16, half), refused)
            && !sound::Decode(Wave(1, 3, 22050, 16, std::string(6, '\0')), refused) && !sound::Decode(Wave(1, 1, 4000, 16, half), refused)
            && !sound::Decode(Wave(1, 1, 22050, 16, ""), refused) && !sound::Decode(Wave(1, 1, 22050, 16, half).substr(0, 40), refused);
        Expect(decoded && rejected, "WAV files decode to float samples of 8, 16, 24 and 32 bits and anything else is refused");
    }
    Expect(api::Blocking(), "a script can keep the game's input to itself");
    Expect(Logged("hud", "wheel 2.0 2.0"), "the mouse wheel reaches scripts as one delta a frame");
    Expect(api::Consumed("F9") && !api::Consumed("F4"), "scripts take keys from the game and give them back");
    Expect(ImGui::GetIO().Fonts->Fonts.Size >= 3, "scripts pick fonts of the Windows Fonts folder");
    Expect(result.atlases > 0, "the font atlas is uploaded");
    Expect(result.pictures == 2, "an image is decoded once, a file from the server too");
    Expect(Logged("hud", "server files ok"), "files from the server draw by id once they are there and tell how they are coming");
    Expect(result.nearest > 0, "images can be drawn with nearest filtering");
    Expect(Logged("hud", "shapes ok"), "polygons draw one at a time and in bulk and refuse bad shapes");
    Expect(Logged("limits", "limits ok"), "build settings and god mode answer without a game");
    Expect(Logged("tools", "tools ok") && Logged("tools", "tools ui ok"), "editor, camera, graphics and game tools answer without a game and the new widgets draw");
    Expect(Logged("kogamatools", "kogamatools ok") && Logged("kogamatools", "kogamatools ui ok"), "the KogamaTools functions answer without a game, refuse bad files and draw their tables");
    Expect(runtime::Ask("command", {runtime::Arg::Of(std::string("/kt"))}) && Logged("kogamatools", "command /kt"), "a script can take a chat command");
    Expect(!runtime::Ask("command", {runtime::Arg::Of(std::string("/other"))}), "a chat command no script takes goes on to the game");
    Expect(build::Limit() && !build::Blue() && api::God(), "build settings and god mode hold while their script runs");
    Expect(result.slowest < 1.0, "no frame takes longer than a second");

    fs::create_directories(folder / "reload");
    Write(folder / "reload" / "main.lua", "print(\"version 1\")\n");
    runtime::Watch();
    Write(folder / "reload" / "main.lua", "print(\"version 2\")\n");
    fs::last_write_time(folder / "reload" / "main.lua", fs::last_write_time(folder / "reload" / "main.lua") + std::chrono::seconds(2));
    runtime::Watch();
    fs::remove_all(folder / "reload");
    runtime::Watch();
    Expect(Logged("reload", "version 1") && Logged("reload", "version 2") && Logged("reload", "removed"), "scripts reload when their files change");

    runtime::Close();
    Expect(!api::Blocking() && !api::Consumed("F9"), "the input goes back to the game when its script stops");
    Expect(!build::Limit() && build::Blue() && !api::God(), "build settings and god mode end with their script");
    ImGui::DestroyContext();
    fs::remove_all(folder, error);
    std::printf("%d failed\n", failed);
    return failed ? 1 : 0;
}
