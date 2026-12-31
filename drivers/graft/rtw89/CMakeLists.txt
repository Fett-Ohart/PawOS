add_grafted_wifi_driver(lxrtw89
    DESCRIPTION "Realtek Wi-Fi 6 and 7 (Linux rtw89), grafted"
    RC lxrtw89.rc
    INF netlxrtw89.inf
    OPTIONS "disable_ps_mode=1 disable_aspm_l1=1 disable_aspm_l1ss=1 disable_clkreq=1"
    FAMILY net wifi wifi-chips
    LINUX
    drivers/net/wireless/realtek/rtw89/acpi.c
    drivers/net/wireless/realtek/rtw89/cam.c
    drivers/net/wireless/realtek/rtw89/chan.c
    drivers/net/wireless/realtek/rtw89/coex.c
    drivers/net/wireless/realtek/rtw89/core.c
    drivers/net/wireless/realtek/rtw89/efuse.c
    drivers/net/wireless/realtek/rtw89/efuse_be.c
    drivers/net/wireless/realtek/rtw89/fw.c
    drivers/net/wireless/realtek/rtw89/mac.c
    drivers/net/wireless/realtek/rtw89/mac80211.c
    drivers/net/wireless/realtek/rtw89/mac_be.c
    drivers/net/wireless/realtek/rtw89/pci.c
    drivers/net/wireless/realtek/rtw89/pci_be.c
    drivers/net/wireless/realtek/rtw89/phy.c
    drivers/net/wireless/realtek/rtw89/phy_be.c
    drivers/net/wireless/realtek/rtw89/ps.c
    drivers/net/wireless/realtek/rtw89/regd.c
    drivers/net/wireless/realtek/rtw89/rtw8851b.c
    drivers/net/wireless/realtek/rtw89/rtw8851b_rfk.c
    drivers/net/wireless/realtek/rtw89/rtw8851b_rfk_table.c
    drivers/net/wireless/realtek/rtw89/rtw8851b_table.c
    drivers/net/wireless/realtek/rtw89/rtw8851be.c
    drivers/net/wireless/realtek/rtw89/rtw8852a.c
    drivers/net/wireless/realtek/rtw89/rtw8852a_rfk.c
    drivers/net/wireless/realtek/rtw89/rtw8852a_rfk_table.c
    drivers/net/wireless/realtek/rtw89/rtw8852a_table.c
    drivers/net/wireless/realtek/rtw89/rtw8852ae.c
    drivers/net/wireless/realtek/rtw89/rtw8852b.c
    drivers/net/wireless/realtek/rtw89/rtw8852b_common.c
    drivers/net/wireless/realtek/rtw89/rtw8852b_rfk.c
    drivers/net/wireless/realtek/rtw89/rtw8852b_rfk_table.c
    drivers/net/wireless/realtek/rtw89/rtw8852b_table.c
    drivers/net/wireless/realtek/rtw89/rtw8852be.c
    drivers/net/wireless/realtek/rtw89/rtw8852bt.c
    drivers/net/wireless/realtek/rtw89/rtw8852bt_rfk.c
    drivers/net/wireless/realtek/rtw89/rtw8852bt_rfk_table.c
    drivers/net/wireless/realtek/rtw89/rtw8852bte.c
    drivers/net/wireless/realtek/rtw89/rtw8852c.c
    drivers/net/wireless/realtek/rtw89/rtw8852c_rfk.c
    drivers/net/wireless/realtek/rtw89/rtw8852c_rfk_table.c
    drivers/net/wireless/realtek/rtw89/rtw8852c_table.c
    drivers/net/wireless/realtek/rtw89/rtw8852ce.c
    drivers/net/wireless/realtek/rtw89/rtw8922a.c
    drivers/net/wireless/realtek/rtw89/rtw8922a_rfk.c
    drivers/net/wireless/realtek/rtw89/rtw8922ae.c
    drivers/net/wireless/realtek/rtw89/rtw8922d.c
    drivers/net/wireless/realtek/rtw89/rtw8922d_rfk.c
    drivers/net/wireless/realtek/rtw89/rtw8922de.c
    drivers/net/wireless/realtek/rtw89/sar.c
    drivers/net/wireless/realtek/rtw89/ser.c
    drivers/net/wireless/realtek/rtw89/util.c)
