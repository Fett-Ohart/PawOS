# A practice driver for QEMU's practice card, to test interrupts, DMA and PCI settings. Not on the disc.
graft_kernel_object(lxedu ${CMAKE_CURRENT_SOURCE_DIR}/edu.c)
add_grafted_driver(lxedu plain/plain_glue.c ${lxedu_OBJ} lxedu.rc "QEMU's practice card (test)")
set_target_properties(lxedu lxedu_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
