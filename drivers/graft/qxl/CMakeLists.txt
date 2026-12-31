# QEMU's qxl card, with Linux's own driver. It has memory of its own and uses Linux's memory manager (TTM) for it, like AMD's
# and NVIDIA's drivers. So it is what we try the card's own memory with (tests/door.c, tests/share.c). Not on the disc.
graft_kernel_object(lxqxl
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_drv.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_kms.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_display.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_ttm.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_object.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_gem.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_cmd.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_image.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_draw.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_debugfs.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_irq.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_dumb.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_ioctl.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_release.c
    ${GRAFT_LINUX}/drivers/gpu/drm/qxl/qxl_prime.c)
add_grafted_driver(lxqxl plain/plain_glue.c ${lxqxl_OBJ} lxqxl.rc "QEMU's qxl card (Linux qxl, grafted)")
set_target_properties(lxqxl lxqxl_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
