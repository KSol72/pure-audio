# Pure Audio

Makes songs sound like the file they come from.

Geometry Dash doesn't normalize or compress a song. But it does lose some of its **treble**:

- <cy>MP3 songs</c>: the game's decoder gets everything above 16 kHz wrong. In my tests it was between 0 and 17 dB too quiet, depending on the song.
- <cy>48 kHz songs</c>: the game converts them to 44.1 kHz in a cheap way, which makes the treble up to 3 dB quieter.

This mod fixes both. Songs keep their exact timing, so levels stay in sync.

# Will I hear it?

It depends on the song, your headphones and your ears. Bright, noisy songs change the most. Many adults can't hear much above 16 kHz, and songs with a low bitrate often have nothing up there to begin with.

You can turn <cy>Fix MP3 Treble</c> off and on in the settings to compare. It applies the next time a song is loaded.

# Notes

- Your music volume works like before, and quiet songs stay quiet.
- .ogg songs, sound effects and menu sounds were already fine, so they are not changed.
- Songs longer than 20 minutes, files over 64 MB and most damaged files are played by the game like before.
- A song takes about 10 MB of memory per minute while it is loaded.

# AI Disclaimer

The code and icon of this mod were made with AI (Claude by Anthropic), based on the idea of KSol72.
