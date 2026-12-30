<img src="logo.png" width="120" alt="Pure Audio logo">

# Pure Audio

A [Geode](https://geode-sdk.org) mod for Geometry Dash. It makes songs sound like the file they come from.

The game loses some of a song's treble:

- **MP3 songs**: the game's decoder gets everything above 16 kHz wrong. In my tests it was between 0 and 17 dB too quiet, depending on the song.
- **48 kHz songs**: the game converts them to 44.1 kHz in a cheap way, which makes the treble up to 3 dB quieter.

This mod fixes both. Songs keep their exact timing, so levels stay in sync.

## Will I hear it?

It depends on the song, your headphones and your ears. Bright, noisy songs change the most. Many adults can't hear much above 16 kHz, and songs with a low bitrate often have nothing up there to begin with.

To compare, turn Fix MP3 Treble off and on in the settings. It applies the next time a song is loaded.

## Settings

| Setting | What it does |
|---|---|
| Fix MP3 Treble | Decodes MP3 songs with Windows instead of the game's decoder |
| Better Resampling | Uses a better conversion for 48 kHz songs. Needs a restart |
| Limiter After Volume | Only turns the music down when several songs at once would really distort |

## Good to know

- `.ogg` songs, sound effects and menu sounds were already fine, so they are not changed.
- Songs longer than 20 minutes, files over 64 MB and most damaged files are played by the game like before.
- It only works on Windows, because it uses the MP3 decoder of Windows.
- A song takes about 10 MB of memory per minute while it is loaded.

## Install

You need Windows, Geometry Dash 2.2091 and Geode 6.2.0 or newer.

1. Download the `.geode` file from [Releases](../../releases).
2. Put it in the `geode/mods` folder inside your Geometry Dash folder.
3. Restart the game.

## Code

[HOW_IT_WORKS.md](HOW_IT_WORKS.md) explains every file and every hook. `test/codec_test.cpp` compares the decoder with the game's own.

## Made with AI

The code and icon were made with AI (Claude by Anthropic), based on the idea of KSol72.

## Contact

Found a bug? Open an [issue](../../issues) or message **KSol** on Discord.
