
list(APPEND SOURCE
    door.c
    pawcam.c
    stream.c
    usbstream.c
    uvc.c
    pawcam.h)

add_library(pawcam MODULE
    ${SOURCE}
    guid.c
    pawcam.rc)

set_module_type(pawcam kernelmodedriver)
target_link_libraries(pawcam ${PSEH_LIB})
add_pch(pawcam pawcam.h SOURCE)
add_importlibs(pawcam usbd ntoskrnl hal)
add_cd_file(TARGET pawcam DESTINATION reactos/system32/drivers NO_CAB FOR all)
