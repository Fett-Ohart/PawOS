
add_library(winusbsys MODULE winusb.c winusb.rc)
set_module_type(winusbsys kernelmodedriver)
# the program side in dll/win32/winusb already has the plain name
set_target_properties(winusbsys PROPERTIES OUTPUT_NAME winusb)
add_importlibs(winusbsys usbd ntoskrnl hal)
add_cd_file(TARGET winusbsys DESTINATION reactos/system32/drivers NO_CAB FOR all)
