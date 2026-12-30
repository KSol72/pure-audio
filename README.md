<img src="logo.png" width="120" alt="Pure Audio logo">

# Pure Audio

A [Geode](https://geode-sdk.org) mod for Geometry Dash.

Songs lose some of their **high sounds** (treble) in the game. This mod brings them back, so songs sound like the original file. They stay perfectly in sync with your levels.

## Will I hear it?

Maybe! The difference is small. It's easiest to hear in bright, noisy songs and with good headphones.

To compare, turn Fix MP3 Treble off and on in the settings. It changes the next time a song loads.

## Settings

All of them are on by default.

| Setting | What it does |
|---|---|
| Fix MP3 Treble | Brings back the high sounds that MP3 songs lose |
| Better Resampling | Does the same for songs saved at 48 kHz. Needs a restart |
| Limiter After Volume | Stops the game from turning the music down too early when several songs play at once |

## Good to know

- Sound effects and menu sounds were already fine, so they don't change.
- Songs over 20 minutes and files over 64 MB play like they do without the mod.
- Songs need a bit more memory: about 10 MB for each minute.
- It only works on Windows.

## Install

You need Windows, Geometry Dash 2.2091 and Geode 6.2.0 or newer.

1. Download the `.geode` file from [Releases](../../releases).
2. Put it in the `geode/mods` folder inside your Geometry Dash folder.
3. Restart the game.

## Code

[HOW_IT_WORKS.md](HOW_IT_WORKS.md) explains the technical side: what the game gets wrong, every file and every hook.

## Made with AI

The code and icon were made with AI (Claude by Anthropic), based on the idea of KSol72.

## Contact

Found a bug? Open an [issue](../../issues) or message **KSol** on Discord.
