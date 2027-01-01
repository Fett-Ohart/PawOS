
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
set_source_files_properties(cassettesunset.rc PROPERTIES OBJECT_DEPENDS "${_converted_files};${ART}")
add_library(cassettesunset.msstyles MODULE cassettesunset.rc)
set_module_type(cassettesunset.msstyles module)
add_dependencies(cassettesunset.msstyles xdk)
set_target_properties(cassettesunset.msstyles PROPERTIES SUFFIX "")
add_cd_file(TARGET cassettesunset.msstyles DESTINATION reactos/Resources/Themes/CassetteSunset FOR all)
