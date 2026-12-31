# Linux's own webcam driver, for cameras that drivers/usb/pawcam can't handle
graft_kernel_object(lxuvc FAMILY camera usb SOURCES
    ${GRAFT_LINUX}/drivers/media/usb/uvc/uvc_driver.c
    ${GRAFT_LINUX}/drivers/media/usb/uvc/uvc_queue.c
    ${GRAFT_LINUX}/drivers/media/usb/uvc/uvc_v4l2.c
    ${GRAFT_LINUX}/drivers/media/usb/uvc/uvc_video.c
    ${GRAFT_LINUX}/drivers/media/usb/uvc/uvc_ctrl.c
    ${GRAFT_LINUX}/drivers/media/usb/uvc/uvc_status.c
    ${GRAFT_LINUX}/drivers/media/usb/uvc/uvc_isight.c
    ${GRAFT_LINUX}/drivers/media/usb/uvc/uvc_metadata.c)
add_grafted_usb_driver(lxuvc ${lxuvc_OBJ} lxuvc.rc "USB cameras (Linux uvcvideo)")
# The question card, the camera sign and the hand-out of pictures are the same as for our own driver
set(_pawcam ${REACTOS_SOURCE_DIR}/drivers/usb/pawcam)
target_sources(lxuvc PRIVATE camera_nt.c ${_pawcam}/door.c ${_pawcam}/stream.c ${_pawcam}/guid.c)
target_include_directories(lxuvc PRIVATE ${_pawcam})
target_compile_definitions(lxuvc PRIVATE GRAFT_USB_DOOR)
add_cd_file(TARGET lxuvc DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(lxuvc lxuvc.inf)
