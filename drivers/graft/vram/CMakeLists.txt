# Our test driver for the card's own memory (vram.c). Not on the disc.
graft_kernel_object(lxvram ${GRAFT_DIR}/vram/vram.c)
add_grafted_driver(lxvram plain/plain_glue.c ${lxvram_OBJ} lxvram.rc "The card's own memory (test)")
set_target_properties(lxvram lxvram_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
