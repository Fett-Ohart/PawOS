
# The wallpapers of the PawOS themes. Always on the CD, since the first one is the default.
file(GLOB PAWOS_WALLPAPERS
    "${CMAKE_CURRENT_SOURCE_DIR}/wallpaper/*.bmp"
    "${CMAKE_CURRENT_SOURCE_DIR}/wallpaper/*.jpg")

foreach(_file ${PAWOS_WALLPAPERS})
    add_cd_file(FILE "${_file}" DESTINATION reactos/Web/Wallpaper FOR all)
endforeach()

# The letters of the PawOS themes
foreach(_file nunito.ttf nunitobd.ttf)
    add_cd_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/fonts/${_file}" DESTINATION reactos/Fonts FOR all)
endforeach()

# The letters of the rest of the world, and emoji
foreach(_file notocjk.ttc pawworld.ttf pawemoji.ttf)
    add_cd_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/fonts/world/${_file}" DESTINATION reactos/Fonts FOR all)
endforeach()
