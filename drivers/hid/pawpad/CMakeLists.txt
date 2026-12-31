
list(APPEND SOURCE
    pawpad.c
    pawpad.rc)

add_library(pawpad MODULE ${SOURCE})
set_module_type(pawpad kernelmodedriver)
add_importlibs(pawpad hidclass ntoskrnl usbd hal)
add_cd_file(TARGET pawpad DESTINATION reactos/system32/drivers NO_CAB FOR all)
