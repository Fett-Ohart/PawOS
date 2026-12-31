
# PawOS: made by media/pawos/sounds/make_sounds.py
file(GLOB PAWOS_SOUNDS ${CMAKE_CURRENT_SOURCE_DIR}/PawOS_*.wav)
foreach(sound ${PAWOS_SOUNDS})
    add_cd_file(FILE ${sound} DESTINATION reactos/media FOR all)
endforeach()
