# A graphics driver without a card, from Linux. It only hands out picture memory and fences, so it is what we try
# the door for programs with (door/, tests/door.c). Not on the disc.
graft_kernel_object(lxvgem ${GRAFT_LINUX}/drivers/gpu/drm/vgem/vgem_drv.c ${GRAFT_LINUX}/drivers/gpu/drm/vgem/vgem_fence.c)
add_grafted_driver(lxvgem plain/plain_glue.c ${lxvgem_OBJ} lxvgem.rc "Graphics driver without a card (Linux vgem, test)")
set_target_properties(lxvgem lxvgem_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
