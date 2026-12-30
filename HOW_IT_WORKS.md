# How Pure Audio works

This explains the code for someone who is new to C++. The code itself was written by an AI (Claude).

## The idea in one paragraph

Geometry Dash plays sound with a library called FMOD. The MP3 decoder in the version of FMOD that the game uses gets the highest tones wrong. Windows has an MP3 decoder too, and it gets them right. This mod gives FMOD a new decoder that asks Windows, and makes the game's songs use it. It also changes two smaller things: how songs with another sample rate are converted, and when the volume limiter runs.

## What the game gets wrong

- **MP3 songs**: the game's decoder gets everything above 16 kHz wrong. In my tests it was between 0 and 17 dB too quiet, depending on the song.
- **48 kHz songs**: the game converts them to 44.1 kHz in a cheap way, which makes the treble up to 3 dB quieter.

Many adults can't hear much above 16 kHz, and songs with a low bitrate often have nothing up there to begin with. That's why not everyone hears a difference.

## Words you need

- **MP3**: a song stored in a compressed form, as thousands of small pieces called **frames**. A **decoder** turns them back into sound.
- **Sample**: one single value of the sound. A song usually has 44100 of them per second. That number is the **sample rate**.
- **Codec**: FMOD's word for a decoder that can be added from the outside.
- **Hook**: Geode lets a mod put its own function in front of another one. Ours changes the arguments and then calls the original.
- **Thread**: a part of a program that runs at the same time as the rest.
- **Mutex**: a lock, so that two threads don't use the same value at the same time.

## The files

| File | What it does |
|---|---|
| `src/main.cpp` | The hooks, the settings and the limiter |
| `src/SongCodec.cpp` | The decoder. Reads a song, asks Windows to decode it, and hands the result to FMOD |
| `src/SongCodec.hpp` | What `main.cpp` can use from it |
| `src/Mp3Frames.hpp` | Counts the frames of an MP3, so that the song is exactly as long as FMOD thinks |
| `test/codec_test.cpp` | Compares this decoder with FMOD's, outside of the game |
| `mod.json` | Name, version and settings |
| `.github/workflows/build.yml` | Builds the mod on GitHub |

## Every hook

| Hook | Why it is needed |
|---|---|
| `FMODAudioEngine::setupAudioEngine` | The game starts FMOD here. Afterwards the decoder can be added |
| `FMOD::System::init` | The better sample rate conversion can only be chosen before FMOD starts, and the game creates and starts FMOD in one function. So the hook has to be on FMOD itself |
| `FMOD::System::createStream` | The game opens every song with this and says "this is an MP3". FMOD then uses its own decoder without asking any other. The hook removes that hint and marks the song, so that ours is asked first |

The two FMOD hooks check that it is the game's own FMOD system. If another mod uses FMOD for something else, nothing changes there. All three always call the original.

`"early-load": true` in `mod.json` makes Geode load the mod before the game starts FMOD. Otherwise the hooks would be too late.

## What happens when a song is opened

1. FMOD asks every decoder "can you open this?", ours first. Ours says no to everything without the mark.
2. The file is read, and `mp3::scan` counts its frames.
3. A thread starts decoding the song with Windows' Media Foundation. That is much faster than playing it.
4. The decoder waits for the first quarter of a second. If Windows doesn't like the file, it says no, and FMOD uses its own decoder like without the mod.
5. While the song plays, FMOD asks for the next samples and gets a copy of what is ready.

The rule for every problem is the same: **say no and let FMOD do it.** That covers a Windows without Media Foundation, too little memory, no free thread, damaged files, songs over 20 minutes and files over 64 MB.

## Timing

Levels are built to the timing of FMOD's decoder, so the song must not move by a single sample. Windows leaves out the first 528 samples, which every MP3 decoder produces before the real sound. FMOD keeps them. The mod puts them back as silence. The test program checks that both decoders are exactly in sync and equally long.

## What could break it

- **A Geometry Dash update with another version of FMOD.** The decoder might be fixed there, and then the mod isn't needed anymore.
- **Another mod that replaces the MP3 decoder or how songs are opened.** Only one of them can decode a song.
- **Another platform.** Media Foundation only exists on Windows, so the mod is for Windows only.

## Questions a reviewer could ask

**Why not fix the sound after decoding, with an equalizer?**
The high tones aren't only too quiet, they barely resemble the original. Making them louder would make the damage louder.

**Is every sound decoded by this mod?**
No. Only what the game opens as an MP3 stream, which are songs. Sound effects, menu sounds and .ogg songs are left alone.

**Why is the whole song kept in memory?**
Restarting a level opens the song again. When it is still in memory, that takes no time. Only the last song is kept after it was closed.

**Why `_beginthreadex` and not `std::thread`?**
`std::thread` throws an exception when no thread can be started. Exceptions are a risk in mods, because the code around them (here FMOD) isn't made for them. `_beginthreadex` returns 0 instead, and then FMOD takes over.

**Why not Geode's own background tasks?**
FMOD waits for the first part of the song. In a shared group of threads, it could have to wait for something completely different first.

**What stops the thread?**
When the last user of a song is gone, its destructor sets `m_cancel`, waits until the thread has seen it, and only then frees the memory.

**Why is `Cache` never deleted?**
Waiting for a thread while the game is closing can hang. Windows frees everything anyway when the game is closed.

**What is `songcodec::marker()`?**
The address of a variable that only this mod knows. FMOD passes it along with the song, and the decoder recognizes its own songs by it.

**What does the limiter setting change?**
A limiter turns the music down when it gets too loud. The game applies it before your music volume, so with several songs at once it turns them down even if you play quietly. The mod puts it after the volume.

## Running the test

Compile `test/codec_test.cpp` together with `src/SongCodec.cpp`, link it with Geode's `fmod.lib`, `ole32.lib` and `mfuuid.lib`, and put the game's `fmod.dll` next to it. Then start it with the paths of some MP3 songs.
