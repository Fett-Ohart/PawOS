# Bluetooth adapters on USB, all brands that Linux knows. Many want a firmware file from their maker, see README.md
graft_kernel_object(lxbtusb FAMILY btusb bt usb SOURCES)
add_grafted_usb_driver(lxbtusb ${lxbtusb_OBJ} lxbtusb.rc "Bluetooth adapters on USB (Linux, grafted)")
target_sources(lxbtusb PRIVATE ../bt/btdoor_nt.c ../bt/rfcomm_nt.c)
target_compile_definitions(lxbtusb PRIVATE GRAFT_BLUETOOTH)
add_cd_file(TARGET lxbtusb DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(lxbtusb lxbtusb.inf)
