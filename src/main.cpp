#include <Geode/Geode.hpp>
#include <Geode/modify/FMODAudioEngine.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>

#include "SongCodec.hpp"

using namespace geode::prelude;

// What GD 2.2091 does to a song before you hear it (read from FMODAudioEngine):
//
//     MP3 decoder -> resampler -> limiter -> music volume -> output
//
// - The decoder (FMOD 2.02) ruins everything above 16 kHz. Fixed by SongCodec.
// - The mixer runs at 44.1 kHz with linear resampling, which takes up to 3 dB of treble away from
//   48 kHz songs. Fixed by switching to FMOD's best resampler.
// - The limiter only does something above 0 dB, which a single song never reaches. Songs that play
//   on top of each other do, and since it comes before the music volume, it then turns them down
//   even when they are played quietly. Fixed by moving it behind the music volume.
//
// The first two need hooks on FMOD itself, because the game's functions leave no room for them:
//
// - The resampler can only be changed after FMOD::System was created and before it is initialized.
//   The game does both in the middle of setupAudioEngine.
// - Every song goes through createStream with a hint that it is an MP3, and then FMOD uses its own
//   decoder without asking any other. The game calls it from several places.
//
// Both only change the arguments, only for the game's own FMOD system, and always call the original.

namespace {
    std::atomic<bool> s_fixMp3 = true;

    // Not FMODAudioEngine::get(), because that creates the engine and is not safe to use while it is
    // still being set up, which is when FMOD is initialized.
    FMODAudioEngine* s_engine = nullptr;

    // Another mod's FMOD system is none of our business.
    bool isGameSystem(FMOD::System* system) {
        return system && s_engine && system == s_engine->m_system;
    }

    FMOD_RESULT initHook(FMOD::System* system, int maxChannels, FMOD_INITFLAGS flags, void* driverData) {
        // This can only be changed before the system is initialized.
        if (isGameSystem(system) && Mod::get()->getSettingValue<bool>("better-resampling")) {
            FMOD_ADVANCEDSETTINGS settings{};
            settings.cbSize = sizeof(settings);
            auto result = system->getAdvancedSettings(&settings);
            if (result == FMOD_OK) {
                settings.resamplerMethod = FMOD_DSP_RESAMPLER_SPLINE;
                result = system->setAdvancedSettings(&settings);
            }
            if (result == FMOD_OK) log::info("Using the spline resampler");
            else log::warn("Unable to change the resampler (FMOD error {})", int(result));
        }
        return system->init(maxChannels, flags, driverData);
    }

    FMOD_RESULT createStreamHook(
        FMOD::System* system, char const* name, FMOD_MODE mode, FMOD_CREATESOUNDEXINFO* info, FMOD::Sound** sound
    ) {
        constexpr FMOD_MODE NOT_A_FILE = FMOD_OPENMEMORY | FMOD_OPENMEMORY_POINT | FMOD_OPENUSER | FMOD_OPENRAW;

        // The game says "MPEG" for every song that isn't an .ogg file.
        if (!s_fixMp3 || !info || info->suggestedsoundtype != FMOD_SOUND_TYPE_MPEG || info->userdata
            || (mode & NOT_A_FILE) || !isGameSystem(system)) {
            return system->createStream(name, mode, info, sound);
        }

        FMOD_CREATESOUNDEXINFO copy{};
        std::memcpy(&copy, info, std::min<size_t>(info->cbsize, sizeof(copy)));
        copy.cbsize = sizeof(copy);
        copy.userdata = songcodec::marker();
        // Otherwise FMOD tries its own MP3 decoder first. If ours refuses the file, FMOD's is next.
        copy.suggestedsoundtype = FMOD_SOUND_TYPE_UNKNOWN;

        log::info("Loading {}", name);
        return system->createStream(name, mode, &copy, sound);
    }

    void placeLimiter(bool afterVolume) {
        auto group = s_engine ? s_engine->m_backgroundMusicChannel : nullptr;
        if (!group) return;

        int count = 0;
        group->getNumDSPs(&count);
        for (int i = 0; i < count; i++) {
            FMOD::DSP* dsp = nullptr;
            FMOD_DSP_TYPE type = FMOD_DSP_TYPE_UNKNOWN;
            if (group->getDSP(i, &dsp) != FMOD_OK || dsp->getType(&type) != FMOD_OK || type != FMOD_DSP_TYPE_LIMITER) continue;

            // Audio goes from the last index to the first. The music volume is at 0 in vanilla, and
            // the limiter at 1.
            if ((i == 0) != afterVolume) {
                group->removeDSP(dsp);
                group->addDSP(afterVolume ? 0 : 1, dsp);
            }
            return;
        }
    }

    // Geode's $modify only works for the game and cocos2d, not for FMOD.
    template <class Function, class Detour>
    void hookFmod(Function function, Detour detour, char const* name) {
        auto address = reinterpret_cast<void*>(addresser::getNonVirtual(function));
        if (!address) return log::error("{} not found", name);
        if (auto result = Mod::get()->hook(address, detour, name); !result) {
            log::error("Unable to hook {}: {}", name, result.unwrapErr());
        }
    }
}

class $modify(FMODAudioEngine) {
    void setupAudioEngine() {
        s_engine = this;
        FMODAudioEngine::setupAudioEngine();
        if (!m_system) return;

        auto result = songcodec::install(m_system);
        if (result == FMOD_OK) log::info("MP3 decoder installed");
        else log::error("Unable to install the MP3 decoder (FMOD error {})", int(result));

        placeLimiter(Mod::get()->getSettingValue<bool>("move-limiter"));
    }
};

$execute {
    songcodec::setReport([](int rate, int seconds) {
        if (rate) log::info("Song fixed ({} Hz, {}:{:02})", rate, seconds / 60, seconds % 60);
        else log::info("Song left to the game's own decoder");
    });

    s_fixMp3 = Mod::get()->getSettingValue<bool>("fix-mp3");
    listenForSettingChanges<bool>("fix-mp3", [](bool value) { s_fixMp3 = value; });
    listenForSettingChanges<bool>("move-limiter", [](bool value) { placeLimiter(value); });

    hookFmod(&FMOD::System::init, &initHook, "FMOD::System::init");
    hookFmod(&FMOD::System::createStream, &createStreamHook, "FMOD::System::createStream");
}
