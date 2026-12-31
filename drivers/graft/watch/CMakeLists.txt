# The restart timer for careful first starts: Linux's drivers for the countdown chip on AMD mainboards and for QEMU's.
# Not on the disc.
graft_kernel_object(lxwatch
    ${GRAFT_LINUX}/drivers/watchdog/sp5100_tco.c
    ${GRAFT_LINUX}/drivers/watchdog/i6300esb.c
    ${CMAKE_CURRENT_SOURCE_DIR}/watch.c)
add_grafted_driver(lxwatch plain/plain_glue.c ${lxwatch_OBJ} lxwatch.rc "Restart timer (Linux watchdog, grafted)")
set_target_properties(lxwatch lxwatch_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
