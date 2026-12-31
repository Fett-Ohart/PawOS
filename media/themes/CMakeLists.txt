
# Blackshade is just a placeholder for now.
# add_subdirectory(Blackshade)
add_subdirectory(CassetteSunset)
add_subdirectory(ClockworkCabin)
add_subdirectory(CopperCoat)
add_subdirectory(DeepBlue)
add_subdirectory(FreshTracks)
add_subdirectory(Lautus)
add_subdirectory(Lunar)
add_subdirectory(MidnightRune)
add_subdirectory(Mizu)
add_subdirectory(Modern)
add_subdirectory(MoonGlass)
add_subdirectory(RainyWindow)
add_subdirectory(SunnyHills)

# A look with an icons.pak beside its .msstyles brings its own icons (media/pawos/icons/make_icons.py --set)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/ClockworkCabin/icons.pak DESTINATION reactos/Resources/Themes/ClockworkCabin FOR all)
