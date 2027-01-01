
# drivers/directx - WDDM DirectX kernel subsystem
#
# PawOS: Windows splits this over dxgkrnl.sys and dxgmms1.sys, with private calls
# between the two. Makers' drivers never see those, so we have neither the second
# file nor the private calls. Write what is missing from public documentation only.
#
#   dxgkrnl  WDDM display port driver and D3DKMT kernel side
#   softgpu  Basic-Display fallback WDDM miniport (built, not registered)

add_subdirectory(dxgkrnl)
add_subdirectory(softgpu)
