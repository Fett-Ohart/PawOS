# QEMU's pretend 3D card (-device virtio-gpu-gl-pci), with Linux's own driver for it: it passes the 3D work on to the
# real computer. Our rehearsal for a real card (tests/draw.c). Not on the disc.
graft_kernel_object(lxvirtio
    ${GRAFT_LINUX}/drivers/virtio/virtio.c
    ${GRAFT_LINUX}/drivers/virtio/virtio_ring.c
    ${GRAFT_LINUX}/drivers/virtio/virtio_anchor.c
    ${GRAFT_LINUX}/drivers/virtio/virtio_dma_buf.c
    ${GRAFT_LINUX}/drivers/virtio/virtio_pci_common.c
    ${GRAFT_LINUX}/drivers/virtio/virtio_pci_modern.c
    ${GRAFT_LINUX}/drivers/virtio/virtio_pci_modern_dev.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_drv.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_kms.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_gem.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_vram.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_display.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_vq.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_fence.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_object.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_debugfs.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_plane.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_ioctl.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_prime.c
    ${GRAFT_LINUX}/drivers/gpu/drm/virtio/virtgpu_submit.c)
add_grafted_driver(lxvirtio plain/plain_glue.c ${lxvirtio_OBJ} lxvirtio.rc "QEMU's pretend 3D card (Linux virtio-gpu, grafted)")
set_target_properties(lxvirtio lxvirtio_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
