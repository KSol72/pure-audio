// Checks the MP3 decoder outside of the game, with the same version of FMOD that the game uses.
//
//     codec_test <song.mp3> [...]
//
// Decodes every song with FMOD's own decoder and with this mod's, and compares length, timing and
// treble. Also feeds it damaged files, which have to be left to FMOD instead of crashing.
//
// Build it with src/SongCodec.cpp, Geode's fmod.lib and ole32.lib mfuuid.lib, and put the game's
// fmod.dll next to it.

#include "../src/SongCodec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <process.h>

namespace {
    int s_decoded = 0;
    int s_rejected = 0;
    int s_problems = 0;

    struct Audio {
        std::vector<int16_t> pcm;
        int channels = 0;
        float rate = 0.f;
        size_t length() const { return channels ? pcm.size() / channels : 0; }
    };

    void problem(char const* text) {
        s_problems++;
        printf("    PROBLEM: %s\n", text);
    }

    Audio decode(FMOD::System* system, char const* path, bool ours) {
        FMOD_CREATESOUNDEXINFO info{};
        info.cbsize = sizeof(info);
        info.suggestedsoundtype = ours ? FMOD_SOUND_TYPE_UNKNOWN : FMOD_SOUND_TYPE_MPEG;
        if (ours) info.userdata = songcodec::marker();

        // All at once. The game opens songs as streams, but both ask the decoder the same way.
        FMOD::Sound* sound = nullptr;
        if (system->createSound(path, FMOD_CREATESAMPLE | FMOD_ACCURATETIME, &info, &sound) != FMOD_OK) return {};
        Audio audio;
        unsigned length = 0;
        sound->getFormat(nullptr, nullptr, &audio.channels, nullptr);
        sound->getDefaults(&audio.rate, nullptr);
        sound->getLength(&length, FMOD_TIMEUNIT_PCMBYTES);
        void* data = nullptr;
        void* unused = nullptr;
        unsigned size = 0, none = 0;
        if (sound->lock(0, length, &data, &unused, &size, &none) == FMOD_OK) {
            audio.pcm.resize(size / 2);
            std::memcpy(audio.pcm.data(), data, audio.pcm.size() * 2);
            sound->unlock(data, unused, size, none);
        }
        sound->release();
        return audio;
    }

    // The loudness above 16 kHz in dB, with a simple high-pass filter run several times.
    double treble(Audio const& audio) {
        double const w = 2.0 * 3.14159265358979 * 16000.0 / audio.rate;
        double const alpha = std::sin(w) / (2.0 * 0.7071), c = std::cos(w), a0 = 1.0 + alpha;
        double const b0 = (1.0 + c) / 2.0 / a0, b1 = -(1.0 + c) / a0, a1 = -2.0 * c / a0, a2 = (1.0 - alpha) / a0;
        double state[4][4] = {};
        double sum = 0.0;
        for (size_t i = 0; i < audio.length(); i++) {
            double x = audio.pcm[i * audio.channels] / 32768.0;
            for (auto& s : state) {
                double const y = b0 * x + b1 * s[0] + b0 * s[1] - a1 * s[2] - a2 * s[3];
                s[1] = s[0]; s[0] = x; s[3] = s[2]; s[2] = y;
                x = y;
            }
            sum += x * x;
        }
        return 10.0 * std::log10(sum / std::max<size_t>(1, audio.length()) + 1e-12);
    }

    // By how many samples `b` is late compared to `a`, looked for in the loudest second.
    int delay(Audio const& a, Audio const& b) {
        size_t const window = 8192, range = 2400;
        if (a.length() < window * 4 || b.length() < window * 4) return 0;
        size_t best = range;
        double loudest = -1.0;
        size_t const end = std::min(a.length(), b.length()) - window - range;
        for (size_t at = range; at < end; at += window) {
            double energy = 0.0;
            for (size_t i = 0; i < window; i += 8) energy += std::abs(double(a.pcm[(at + i) * a.channels]));
            if (energy > loudest) { loudest = energy; best = at; }
        }
        // Where they differ the least. The same bass note over and over can't fool this.
        int result = 0;
        double lowest = 1e300;
        for (int shift = -int(range); shift <= int(range); shift++) {
            double sum = 0.0;
            for (size_t i = 0; i < window && sum < lowest; i += 2) {
                double const difference = double(a.pcm[(best + i) * a.channels]) - b.pcm[(best + i + shift) * b.channels];
                sum += difference * difference;
            }
            if (sum < lowest) { lowest = sum; result = shift; }
        }
        return result;
    }

    uint64_t checksum(Audio const& audio) {
        uint64_t value = 14695981039346656037ull;
        for (auto sample : audio.pcm) value = (value ^ uint16_t(sample)) * 1099511628211ull;
        return value;
    }

    void compare(FMOD::System* system, char const* path) {
        int const decoded = s_decoded;
        auto const theirs = decode(system, path, false);
        auto const ours = decode(system, path, true);
        printf("%s\n", std::filesystem::path(path).filename().string().c_str());
        if (s_decoded == decoded) {
            printf("    left to FMOD\n");
            if (ours.pcm != theirs.pcm) problem("sounds different although it was left to FMOD");
            return;
        }
        int const late = delay(theirs, ours);
        printf("    %.0f Hz, %zu samples (FMOD %zu), delay %d, above 16 kHz %+.1f dB, checksum %016llx\n",
            ours.rate, ours.length(), theirs.length(), late, treble(ours) - treble(theirs), (unsigned long long) checksum(ours));
        if (ours.length() != theirs.length()) problem("another length");
        if (ours.rate != theirs.rate || ours.channels != theirs.channels) problem("another format");
        if (late != 0) problem("not in sync");
    }

    // Broken copies of a song. All that matters is that nothing crashes or hangs.
    void damaged(FMOD::System* system, char const* path) {
        std::ifstream in(path, std::ios::binary);
        std::vector<char> const song((std::istreambuf_iterator<char>(in)), {});
        unsigned random = 1;
        for (int kind = 0; kind < 8; kind++) {
            auto const file = std::filesystem::temp_directory_path() / ("pure-audio-damaged-" + std::to_string(_getpid()) + "-" + std::to_string(kind) + ".mp3");
            auto copy = song;
            switch (kind) {
                case 0: copy.resize(copy.size() / 2 + 13); break;
                case 1: copy.resize(200); break;
                case 2: copy.clear(); break;
                case 3: std::fill(copy.begin(), copy.end(), '\xff'); break;
                // Not much more than this: FMOD's own decoder hangs on some files with a bigger hole.
                case 4: for (size_t i = copy.size() / 3; i < copy.size() / 3 + 500 && i < copy.size(); i++) copy[i] = 0; break;
                case 5: copy.erase(copy.begin(), copy.begin() + std::min<size_t>(copy.size(), 5555)); break;
                default: for (int i = 0; i < 300; i++) { random = random * 1103515245 + 12345; copy[(random >> 4) % copy.size()] ^= char(random >> 20); }
            }
            { std::ofstream out(file, std::ios::binary); out.write(copy.data(), std::streamsize(copy.size())); }
            printf("    damaged %d: ", kind);
            auto const theirs = decode(system, file.string().c_str(), false);
            printf("FMOD %zu samples, ", theirs.length());
            auto const ours = decode(system, file.string().c_str(), true);
            printf("ours %zu\n", ours.length());
            // A file whose start is cut off can be one that FMOD doesn't play at all.
            if (ours.length() != theirs.length() && theirs.length()) problem("another length");
            std::error_code ignored;
            std::filesystem::remove(file, ignored);
        }
    }
}

int main(int argc, char** argv) {
    // So that the last line is there if something hangs or crashes.
    setvbuf(stdout, nullptr, _IONBF, 0);
    FMOD::System* system = nullptr;
    if (FMOD::System_Create(&system) != FMOD_OK) return printf("no FMOD\n"), 1;
    system->setOutput(FMOD_OUTPUTTYPE_NOSOUND);
    if (system->init(32, FMOD_INIT_NORMAL, nullptr) != FMOD_OK) return printf("FMOD didn't start\n"), 1;
    if (songcodec::install(system) != FMOD_OK) return printf("the codec wasn't accepted\n"), 1;
    songcodec::setReport([](int rate, int) { rate ? s_decoded++ : s_rejected++; });

    for (int i = 1; i < argc; i++) compare(system, argv[i]);
    if (argc > 1) damaged(system, argv[1]);

    system->release();
    printf("%d decoded, %d left to FMOD, %d problems\n", s_decoded, s_rejected, s_problems);
    return s_problems ? 1 : 0;
}
