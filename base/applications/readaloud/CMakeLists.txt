
include_directories(${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/espeak-ng/include)

list(APPEND SOURCE
    readaloud.c
    speak.c
    watch.c)

add_rc_deps(readaloud.rc ${CMAKE_CURRENT_SOURCE_DIR}/res/readaloud.ico)
add_executable(readaloud ${SOURCE} readaloud.rc)
set_module_type(readaloud win32gui UNICODE)
target_link_libraries(readaloud espeak-ng)
add_importlibs(readaloud winmm shlwapi comctl32 advapi32 user32 msvcrt kernel32)
add_cd_file(TARGET readaloud DESTINATION reactos/system32 FOR all)

# The voices, made with the same version of eSpeak NG (see speech/README.md)
file(GLOB VOICES ${CMAKE_CURRENT_SOURCE_DIR}/speech/espeak-ng-data/*_dict
                 ${CMAKE_CURRENT_SOURCE_DIR}/speech/espeak-ng-data/phon*
                 ${CMAKE_CURRENT_SOURCE_DIR}/speech/espeak-ng-data/intonations)
file(GLOB LANGUAGES ${CMAKE_CURRENT_SOURCE_DIR}/speech/espeak-ng-data/lang/*)
add_cd_file(FILE ${VOICES} DESTINATION reactos/system32/speech/espeak-ng-data FOR all)
add_cd_file(FILE ${LANGUAGES} DESTINATION reactos/system32/speech/espeak-ng-data/lang FOR all)
