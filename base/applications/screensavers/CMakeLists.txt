
add_subdirectory(3dtext)
add_subdirectory(logon)

# The screen savers people know from older systems. Their code lives in
# modules/rosapps, which PawOS doesn't build as a whole.
if(NOT ENABLE_ROSAPPS)
    foreach(_saver blankscr circles mazescr starfield)
        add_subdirectory(${REACTOS_SOURCE_DIR}/modules/rosapps/applications/screensavers/${_saver}
                         ${CMAKE_CURRENT_BINARY_DIR}/${_saver})
    endforeach()
endif()
