add_grafted_wifi_driver(lxbrcmsmac
    DESCRIPTION "Broadcom Wi-Fi 4 (Linux brcmsmac), grafted"
    RC lxbrcmsmac.rc
    INF netlxbrcmsmac.inf
    FAMILY net wifi wifi-chips
    FOLDERS drivers/net/wireless/broadcom/brcm80211/brcmsmac drivers/net/wireless/broadcom/brcm80211/brcmsmac/phy drivers/net/wireless/broadcom/brcm80211/include
    LINUX
    drivers/bcma/core.c
    drivers/bcma/driver_chipcommon.c
    drivers/bcma/driver_chipcommon_b.c
    drivers/bcma/driver_chipcommon_pmu.c
    drivers/bcma/driver_pci.c
    drivers/bcma/driver_pcie2.c
    drivers/bcma/host_pci.c
    drivers/bcma/main.c
    drivers/bcma/scan.c
    drivers/bcma/sprom.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/aiutils.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/ampdu.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/antsel.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/brcms_trace_events.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/channel.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/debug.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/dma.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/mac80211_if.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/main.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/phy/phy_cmn.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/phy/phy_lcn.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/phy/phy_n.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/phy/phy_qmath.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/phy/phytbl_lcn.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/phy/phytbl_n.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/phy_shim.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/pmu.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/rate.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/stf.c
    drivers/net/wireless/broadcom/brcm80211/brcmsmac/ucode_loader.c
    drivers/net/wireless/broadcom/brcm80211/brcmutil/d11.c
    drivers/net/wireless/broadcom/brcm80211/brcmutil/utils.c
    lib/crc/crc8.c
    lib/math/cordic.c)
