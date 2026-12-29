#pragma once

#include <Geode/fmod/fmod.hpp>

// An FMOD codec that decodes MP3 songs with Windows' own decoder instead of FMOD's.
//
// FMOD 2.02's MP3 decoder gets everything above 16 kHz wrong: it comes out 5 to 16 dB too quiet
// and barely resembles the original. Below that it matches other decoders.
//
// Nothing in here uses Geode, so it can also be tested outside of the game.
namespace songcodec {
    // Only sounds created with this as their userdata are decoded by this codec, so that every
    // other sound (from the game or from other mods) is left alone.
    void* marker();

    // Registers the codec. Has to be done once for each FMOD system.
    FMOD_RESULT install(FMOD::System* system);

    // Called for each song, on one of FMOD's threads. The rate is 0 if it was handed back to FMOD.
    using Report = void(*)(int rate, int seconds);
    void setReport(Report report);

    // How many songs this codec has decoded, and how many it handed back to FMOD.
    int decodedCount();
    int rejectedCount();
}
