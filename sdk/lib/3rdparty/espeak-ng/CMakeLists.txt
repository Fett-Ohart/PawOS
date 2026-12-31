
# eSpeak NG 1.52.0, https://github.com/espeak-ng/espeak-ng, GPL-3.0-or-later.
# Only what speaks: no compiler for voices, no sound output of its own, no MBROLA.

list(APPEND SOURCE
    common.c
    compiledict.c
    dictionary.c
    encoding.c
    error.c
    espeak_api.c
    ieee80.c
    intonation.c
    langopts.c
    mnemonics.c
    numbers.c
    phoneme.c
    phonemelist.c
    readclause.c
    setlengths.c
    soundicon.c
    spect.c
    speech.c
    ssml.c
    synthdata.c
    synthesize.c
    tr_languages.c
    translate.c
    translateword.c
    voices.c
    wavegen.c
    ucd-tools/case.c
    ucd-tools/categories.c
    ucd-tools/ctype.c
    ucd-tools/proplist.c
    ucd-tools/scripts.c
    ucd-tools/tostring.c)

add_library(espeak-ng STATIC ${SOURCE})
target_include_directories(espeak-ng BEFORE PRIVATE . compat include ucd-tools/include)
target_compile_definitions(espeak-ng PRIVATE LIBESPEAK_NG_EXPORT=1 PATH_ESPEAK_DATA="speech")
target_compile_definitions(espeak-ng INTERFACE LIBESPEAK_NG_EXPORT=1)
add_dependencies(espeak-ng psdk)

if(NOT MSVC)
    target_compile_options(espeak-ng PRIVATE -fwrapv -w)
endif()
