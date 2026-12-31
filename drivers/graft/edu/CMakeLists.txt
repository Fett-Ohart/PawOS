# A practice driver for QEMU's practice card, to test interrupts, DMA and PCI settings. Not on the disc.
graft_kernel_object(lxedu ${CMAKE_CURRENT_SOURCE_DIR}/edu.c)
add_grafted_driver(lxedu plain/plain_glue.c ${lxedu_OBJ} lxedu.rc "QEMU's practice card (test)")
set_target_properties(lxedu lxedu_host PROPERTIES EXCLUDE_FROM_ALL TRUE)

# Freezes the machine on purpose, to try the log and the restart timer (tests/careful.c). Not on the disc.
graft_kernel_object(lxfreeze ${CMAKE_CURRENT_SOURCE_DIR}/freeze.c)
add_grafted_driver(lxfreeze plain/plain_glue.c ${lxfreeze_OBJ} lxfreeze.rc "Freezes this PC on purpose (test)")
set_target_properties(lxfreeze lxfreeze_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
