# The voices of Read Aloud

`espeak-ng-data` comes from eSpeak NG 1.52.0 (https://github.com/espeak-ng/espeak-ng, GPL-3.0-or-later),
built from the sources in its `dictsource` and `phsource` folders:

    cmake -S espeak-ng -B build -DUSE_ASYNC=OFF -DUSE_MBROLA=OFF -DUSE_LIBSONIC=OFF -DUSE_LIBPCAUDIO=OFF
    cmake --build build

Then `build/espeak-ng-data` holds the files. Differences:

- The voice files (`lang/gmw/en-US` and so on) lie flat in `lang`.
- Only the languages that PawOS itself speaks are here. Russian, Chinese and Japanese are missing:
  their word lists are several megabytes. Read Aloud speaks English there.
- Files and program part (`sdk/lib/3rdparty/espeak-ng`) must have the same version.
