# Linux's own driver for Xbox controllers, to test the USB family with: what it hears goes to the log. Not on the disc,
# drivers/hid/pawpad is the one people use.
graft_kernel_object(lxxpad FAMILY usb SOURCES ${GRAFT_LINUX}/drivers/input/joystick/xpad.c ${CMAKE_CURRENT_SOURCE_DIR}/input_log.c)
add_grafted_usb_driver(lxxpad ${lxxpad_OBJ} lxxpad.rc "Xbox controllers (Linux xpad, test)")
set_target_properties(lxxpad lxxpad_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
