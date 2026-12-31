
list(APPEND SOURCE
    adapter.cpp
    device.cpp
    wave.cpp
    ../hdaudio/topology.cpp)

add_library(usbaudio MODULE
    ${SOURCE}
    usbaudio.rc)

target_link_libraries(usbaudio stdunk libcntpr uuid)
set_module_type(usbaudio wdmdriver)
add_importlibs(usbaudio portcls usbd ntoskrnl hal)

add_cd_file(TARGET usbaudio DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(usbaudio usbaudio.inf)
