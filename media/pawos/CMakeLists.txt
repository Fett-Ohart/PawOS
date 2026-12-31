
# The wallpapers of the PawOS themes. Always on the CD, since the first one is the default.
file(GLOB PAWOS_WALLPAPERS
    "${CMAKE_CURRENT_SOURCE_DIR}/wallpaper/*.bmp"
    "${CMAKE_CURRENT_SOURCE_DIR}/wallpaper/*.jpg")

foreach(_file ${PAWOS_WALLPAPERS})
    add_cd_file(FILE "${_file}" DESTINATION reactos/Web/Wallpaper FOR all)
endforeach()
