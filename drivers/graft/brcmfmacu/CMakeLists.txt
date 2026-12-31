add_grafted_wifi_driver(lxbrcmfmacu
    DESCRIPTION "Broadcom Wi-Fi sticks (Linux brcmfmac), grafted"
    RC lxbrcmfmacu.rc
    INF netlxbrcmfmacu.inf
    FAMILY net wifi wifi-chips usb usb-net
    FOLDERS drivers/net/wireless/broadcom/brcm80211/brcmfmac drivers/net/wireless/broadcom/brcm80211/include
    LINUX
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/bca/core.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/bcdc.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/btcoex.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/cfg80211.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/chip.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/common.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/commonring.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/core.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/cyw/core.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/feature.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/firmware.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/flowring.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/fweh.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/fwil.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/fwsignal.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/fwvid.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/msgbuf.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/p2p.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/pno.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/proto.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/usb.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/vendor.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/wcc/core.c
    drivers/net/wireless/broadcom/brcm80211/brcmfmac/xtlv.c
    drivers/net/wireless/broadcom/brcm80211/brcmutil/d11.c
    drivers/net/wireless/broadcom/brcm80211/brcmutil/utils.c
    SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/other.c)
