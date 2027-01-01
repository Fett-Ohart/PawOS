
# This theme only has .bmp pictures, so USE_PNG_IMAGES stays off

list(APPEND TEXTFILES
    textfiles/ExtraLargeNormal.INI
    textfiles/LargeFontsNormal.INI
    textfiles/NormalNormal.INI)

file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/textfiles)
foreach(_file ${TEXTFILES})
    get_filename_component(_file_name ${_file} NAME_WE)
    get_filename_component(_subdir ${_file} DIRECTORY)
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${_subdir})
    set(_converted_file ${CMAKE_CURRENT_BINARY_DIR}/${_subdir}/${_file_name}_utf16.INI)
    utf16le_convert(${CMAKE_CURRENT_SOURCE_DIR}/${_file} ${_converted_file})
    list(APPEND _converted_files ${_converted_file})
endforeach()

# the pictures for 125 % and more, see dll/win32/uxtheme/art.c
file(GLOB ART ${CMAKE_CURRENT_SOURCE_DIR}/art/*.bin)
set_source_files_properties(seaglass.rc PROPERTIES OBJECT_DEPENDS "${_converted_files};${ART}")
add_library(seaglass.msstyles MODULE seaglass.rc)
set_module_type(seaglass.msstyles module)
add_dependencies(seaglass.msstyles xdk)
set_target_properties(seaglass.msstyles PROPERTIES SUFFIX "")
add_cd_file(TARGET seaglass.msstyles DESTINATION reactos/Resources/Themes/SeaGlass FOR all)
