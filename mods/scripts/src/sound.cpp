#include "sound.h"
#include "game.h"
#include "okmod.h"
#include "runtime.h"
#include <windows.h>
#include <xaudio2.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>

namespace fs = std::filesystem;

namespace sound {
    namespace {
        constexpr uintmax_t FileLimit = 16u << 20;
        constexpr size_t SampleLimit = 8u << 20;
        constexpr size_t VoiceLimit = 32;
        constexpr float FastestPitch = 4;
        constexpr float SlowestPitch = 0.1f;

        using Create = HRESULT(WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);

        struct Voice {
            std::string script;
            IXAudio2SourceVoice* voice = nullptr;
            std::shared_ptr<const Clip> clip;
            std::string loop;
            std::string file;
        };

        const OkMod* api = nullptr;
        HMODULE library = nullptr;
        IXAudio2* engine = nullptr;
        IXAudio2MasteringVoice* master = nullptr;
        bool tried = false;
        float level = -1;
        std::map<std::string, std::map<std::string, std::shared_ptr<const Clip>>> clips;
        std::vector<Voice> voices;

        uint16_t U16(const std::string& bytes, size_t at) {
            return (uint16_t)((unsigned char)bytes[at] | (unsigned char)bytes[at + 1] << 8);
        }

        uint32_t U32(const std::string& bytes, size_t at) {
            return (uint32_t)U16(bytes, at) | (uint32_t)U16(bytes, at + 2) << 16;
        }

        bool Inside(const std::string& file) {
            if (file.empty() || file.size() > 200 || file.find(':') != std::string::npos) return false;
            if (file[0] == '/' || file[0] == '\\') return false;
            size_t start = 0;
            while (start <= file.size()) {
                size_t end = file.find_first_of("/\\", start);
                if (end == std::string::npos) end = file.size();
                std::string part = file.substr(start, end - start);
                if (part.empty() || part == "." || part == "..") return false;
                start = end + 1;
            }
            return true;
        }

        bool Open() {
            if (engine) return true;
            if (tried || !api) return false;
            tried = true;
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            for (const wchar_t* name : {L"xaudio2_9.dll", L"xaudio2_8.dll"})
                if ((library = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))) break;
            Create create = library ? reinterpret_cast<Create>(GetProcAddress(library, "XAudio2Create")) : nullptr;
            if (!create || FAILED(create(&engine, 0, Processor1)) || !engine) {
                engine = nullptr;
                runtime::Log("sound: this Windows has no XAudio2 2.8 or newer, so scripts play no sounds");
                return false;
            }
            if (FAILED(engine->CreateMasteringVoice(&master)) || !master) {
                engine->Release();
                engine = nullptr;
                master = nullptr;
                runtime::Log("sound: Windows has no sound device for scripts");
                return false;
            }
            return true;
        }

        float Listener() {
            ok_object boxed = api->call_static_obj("UnityEngine.AudioListener", "get_volume");
            float volume = 1;
            if (!boxed || !api->unbox(boxed, &volume, sizeof(volume)) || !std::isfinite(volume)) return 1;
            return std::clamp(volume, 0.0f, 1.0f);
        }

        void Level() {
            float wanted = game::Muted() ? 0 : Listener();
            if (wanted == level) return;
            master->SetVolume(wanted);
            level = wanted;
        }

        size_t Kept(const std::map<std::string, std::shared_ptr<const Clip>>& files) {
            size_t samples = 0;
            for (const auto& entry : files)
                if (entry.second) samples += entry.second->samples.size();
            return samples;
        }

        std::shared_ptr<const Clip> Load(const std::string& script, const fs::path& path, const std::string& file, size_t kept) {
            std::error_code error;
            uintmax_t size = fs::file_size(path, error);
            std::string bytes;
            if (!error && size <= FileLimit) {
                std::ifstream in(path, std::ios::binary);
                bytes.resize((size_t)size);
                if (!in.read(bytes.data(), (std::streamsize)bytes.size())) bytes.clear();
            }
            auto clip = std::make_shared<Clip>();
            if (bytes.empty() || !Decode(bytes, *clip)) {
                runtime::Log("[" + script + "] could not load the sound " + file + ", it has to be a WAV file of 8, 16, 24 or 32 bit samples, one or two channels");
                return nullptr;
            }
            if (kept + clip->samples.size() > SampleLimit) {
                runtime::Log("[" + script + "] has too much sound loaded to add " + file);
                return nullptr;
            }
            return clip;
        }

        void Destroy(Voice& voice) {
            voice.voice->DestroyVoice();
            voice.voice = nullptr;
        }
    }

    bool Decode(const std::string& bytes, Clip& clip) {
        if (bytes.size() < 12 || bytes.compare(0, 4, "RIFF") != 0 || bytes.compare(8, 4, "WAVE") != 0) return false;
        int format = 0, channels = 0, rate = 0, bits = 0;
        size_t data = 0, length = 0;
        bool found = false;
        for (size_t at = 12; at + 8 <= bytes.size();) {
            size_t size = U32(bytes, at + 4);
            size_t body = at + 8;
            size_t have = std::min(size, bytes.size() - body);
            if (bytes.compare(at, 4, "fmt ") == 0 && have >= 16) {
                format = U16(bytes, body);
                channels = U16(bytes, body + 2);
                rate = (int)U32(bytes, body + 4);
                bits = U16(bytes, body + 14);
                if (format == 0xFFFE && have >= 26) format = U16(bytes, body + 24);
            }
            else if (bytes.compare(at, 4, "data") == 0) {
                data = body;
                length = have;
                found = true;
            }
            at = body + size + (size & 1);
        }
        bool whole = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
        bool floats = format == 3 && bits == 32;
        if (!found || !(whole || floats) || channels < 1 || channels > 2 || rate < 8000 || rate > 192000) return false;
        size_t width = (size_t)bits / 8;
        size_t frames = length / (width * channels);
        if (frames == 0) return false;
        clip.samples.resize(frames * channels);
        const unsigned char* p = reinterpret_cast<const unsigned char*>(bytes.data() + data);
        for (float& sample : clip.samples) {
            float value;
            if (floats) std::memcpy(&value, p, 4);
            else if (bits == 8) value = (p[0] - 128) / 128.0f;
            else if (bits == 16) value = (int16_t)(p[0] | p[1] << 8) / 32768.0f;
            else if (bits == 24) value = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) / 2147483648.0f;
            else value = (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24) / 2147483648.0f;
            sample = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
            p += width;
        }
        clip.channels = channels;
        clip.rate = rate;
        return true;
    }

    void Attach(const OkMod* host) { api = host; }

    bool Valid(const std::string& file) { return Inside(file); }

    namespace {
        std::vector<Voice>::iterator Looping(const std::string& script, const std::string& name) {
            return std::find_if(voices.begin(), voices.end(), [&](const Voice& voice) { return voice.script == script && voice.loop == name; });
        }

        bool Start(const std::string& script, const fs::path& root, const std::string& file, float volume, float pitch, const std::string& loop) {
            if (!Inside(file) || !Open() || voices.size() >= VoiceLimit) return false;
            auto& files = clips[script];
            auto known = files.find(file);
            if (known == files.end()) known = files.emplace(file, Load(script, root / fs::u8path(file), file, Kept(files))).first;
            std::shared_ptr<const Clip> clip = known->second;
            if (!clip) return false;

            WAVEFORMATEX format{};
            format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
            format.nChannels = (WORD)clip->channels;
            format.nSamplesPerSec = (DWORD)clip->rate;
            format.wBitsPerSample = 32;
            format.nBlockAlign = (WORD)(4 * clip->channels);
            format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
            IXAudio2SourceVoice* source = nullptr;
            if (FAILED(engine->CreateSourceVoice(&source, &format, 0, FastestPitch)) || !source) return false;

            XAUDIO2_BUFFER buffer{};
            buffer.Flags = XAUDIO2_END_OF_STREAM;
            buffer.AudioBytes = (UINT32)(clip->samples.size() * sizeof(float));
            buffer.pAudioData = reinterpret_cast<const BYTE*>(clip->samples.data());
            buffer.LoopCount = loop.empty() ? 0 : XAUDIO2_LOOP_INFINITE;
            Level();
            if (FAILED(source->SubmitSourceBuffer(&buffer)) || FAILED(source->SetVolume(std::clamp(volume, 0.0f, 1.0f)))
                || FAILED(source->SetFrequencyRatio(std::clamp(pitch, SlowestPitch, FastestPitch))) || FAILED(source->Start())) {
                source->DestroyVoice();
                return false;
            }
            voices.push_back({script, source, clip, loop, file});
            return true;
        }
    }

    bool Play(const std::string& script, const fs::path& root, const std::string& file, float volume) {
        return Start(script, root, file, volume, 1, {});
    }

    bool Loop(const std::string& script, const fs::path& root, const std::string& name, const std::string& file, float volume, float pitch) {
        auto known = Looping(script, name);
        if (known == voices.end() || known->file != file) {
            EndLoop(script, name);
            return Start(script, root, file, volume, pitch, name);
        }
        known->voice->SetVolume(std::clamp(volume, 0.0f, 1.0f));
        known->voice->SetFrequencyRatio(std::clamp(pitch, SlowestPitch, FastestPitch));
        return true;
    }

    void EndLoop(const std::string& script, const std::string& name) {
        auto known = Looping(script, name);
        if (known == voices.end()) return;
        Destroy(*known);
        voices.erase(known);
    }

    void Stop(const std::string& script) {
        for (auto voice = voices.begin(); voice != voices.end();) {
            if (voice->script != script) {
                ++voice;
                continue;
            }
            Destroy(*voice);
            voice = voices.erase(voice);
        }
    }

    void Tick() {
        if (!engine || voices.empty()) return;
        for (auto voice = voices.begin(); voice != voices.end();) {
            XAUDIO2_VOICE_STATE state{};
            voice->voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (state.BuffersQueued > 0) {
                ++voice;
                continue;
            }
            Destroy(*voice);
            voice = voices.erase(voice);
        }
        Level();
    }

    void Forget(const std::string& script) {
        Stop(script);
        clips.erase(script);
    }

    void Close() {
        for (Voice& voice : voices) Destroy(voice);
        voices.clear();
        clips.clear();
        if (master) master->DestroyVoice();
        master = nullptr;
        if (engine) engine->Release();
        engine = nullptr;
        level = -1;
    }
}
