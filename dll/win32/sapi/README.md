# SAPI, the Speech API

Programs that speak (readers, games, language courses) ask this DLL for a voice. It comes from Wine 12.0-rc3
(`dlls/sapi`), the voices themselves are in `../pawvoice`.

Differences from Wine, all marked with "PawOS" in the code:

- `tts.c`: a small converter of our own replaces Media Foundation's resampler. Pausing, the speed for scripts, waiting
  until the end and the messages "started" and "finished" work.
- `mmaudio.c`: pausing.
- `stream.c`, `automation.c`: speaking into a WAV file and reading one.
- `token.c`, `dispatch.c`: scripts can list the voices, read about them and pick one.
- `token.c`: limited accounts can use the voices, and everybody has their own favorite voice.
- `sapi.rgs`: our voice is the default one.

Missing: speech recognition, sound files in other formats from a script, choosing between sound cards, the "next word" and mouth shape messages, events for scripts.
