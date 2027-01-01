# Cameras in PawOS

`pawcam.sys` drives USB webcams that speak the standard language, the USB Video Class. That is nearly every webcam
sold since about 2007, also the ones in laptops. No maker's driver is needed.

## The parts

| Part | Where | What it does |
|---|---|---|
| driver | here | finds the camera, turns it on, puts the pictures together (`uvc.c`: what the camera can do; `usbstream.c`: the bytes from the cable; `pawcam.c`: the device). `door.c` and `stream.c`, programs' requests, the queue of pictures and who may use the camera, know nothing about USB |
| Linux's driver | `drivers/graft/lxuvc` | the 84 webcams that follow the standard badly, by name, with Linux's `uvcvideo`. It uses the same `door.c` and `stream.c`, so programs see no difference |
| the door | `sdk/include/reactos/drivers/pawcam.h` | how programs talk to the driver, the same for 32 and 64 bits |
| library | `sdk/lib/pawcam` | finding a camera, reading from it, turning YUY2, NV12 and JPEG pictures into RGB or NV12 |
| DirectShow | `dll/directx/wine/qcap` (`pawcam.c`), `devenum` | the older way programs open a camera |
| Media Foundation | `dll/win32/mf` (`video_capture.c`), `mfplat`, `mfreadwrite` | the newer way |
| decoder | `dll/win32/msyuv` | gives plain colors to every program that uses Video for Windows or DirectShow decoders |
| Video for Windows | `dll/win32/avicap32` | the oldest way: only the list of cameras so far |
| question and sign | `dll/shellext/stobject/camera.cpp` | asks once per program, shows by the clock that the camera is on |

## Asking first

While the desktop watches the camera (`IOCTL_PAWCAM_WATCH`), a program that starts it gets no pictures and the camera
stays off until the user says yes. The program isn't held up, so its window doesn't freeze. The answer is remembered per
program in `HKCU\Software\PawOS\Camera\Programs` (1 yes, 0 no) and can be changed with a click on the camera sign.

This keeps ordinary programs honest. It is no wall against malware that already runs with the user's rights: that could
write the answer itself. That is Paw Guard's work.

## Good to know

- One program at a time. A second one hears "somebody else is using it", as in Windows before 2016.
- The camera goes off when the program closes its handle, however it ends.
- Not there: H.264 from the camera, still picture buttons, cameras older than the standard. Linux's `gspca` on the
  graft could stand behind the same door for those: a driver there needs the `Source...` functions in `pawcam.h`.
- We have no `MFCaptureEngine.dll`. Chrome looks for it and uses DirectShow when it is missing.
