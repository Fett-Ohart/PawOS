add_grafted_wifi_driver(lxrtw88u
    DESCRIPTION "Realtek Wi-Fi 5 sticks (Linux rtw88), grafted"
    RC lxrtw88u.rc
    INF netlxrtw88u.inf
    OPTIONS "disable_lps_deep=1 switch_usb_mode=0"
    FAMILY net wifi wifi-chips usb usb-net
    LINUX
    drivers/net/wireless/realtek/rtw88/bf.c
    drivers/net/wireless/realtek/rtw88/coex.c
    drivers/net/wireless/realtek/rtw88/debug.c
    drivers/net/wireless/realtek/rtw88/efuse.c
    drivers/net/wireless/realtek/rtw88/fw.c
    drivers/net/wireless/realtek/rtw88/mac.c
    drivers/net/wireless/realtek/rtw88/mac80211.c
    drivers/net/wireless/realtek/rtw88/main.c
    drivers/net/wireless/realtek/rtw88/phy.c
    drivers/net/wireless/realtek/rtw88/ps.c
    drivers/net/wireless/realtek/rtw88/regd.c
    drivers/net/wireless/realtek/rtw88/rtw8723d.c
    drivers/net/wireless/realtek/rtw88/rtw8723d_table.c
    drivers/net/wireless/realtek/rtw88/rtw8723du.c
    drivers/net/wireless/realtek/rtw88/rtw8723x.c
    drivers/net/wireless/realtek/rtw88/rtw8812a.c
    drivers/net/wireless/realtek/rtw88/rtw8812a_table.c
    drivers/net/wireless/realtek/rtw88/rtw8812au.c
    drivers/net/wireless/realtek/rtw88/rtw8814a.c
    drivers/net/wireless/realtek/rtw88/rtw8814a_table.c
    drivers/net/wireless/realtek/rtw88/rtw8814au.c
    drivers/net/wireless/realtek/rtw88/rtw8821a.c
    drivers/net/wireless/realtek/rtw88/rtw8821a_table.c
    drivers/net/wireless/realtek/rtw88/rtw8821au.c
    drivers/net/wireless/realtek/rtw88/rtw8821c.c
    drivers/net/wireless/realtek/rtw88/rtw8821c_table.c
    drivers/net/wireless/realtek/rtw88/rtw8821cu.c
    drivers/net/wireless/realtek/rtw88/rtw8822b.c
    drivers/net/wireless/realtek/rtw88/rtw8822b_table.c
    drivers/net/wireless/realtek/rtw88/rtw8822bu.c
    drivers/net/wireless/realtek/rtw88/rtw8822c.c
    drivers/net/wireless/realtek/rtw88/rtw8822c_table.c
    drivers/net/wireless/realtek/rtw88/rtw8822cu.c
    drivers/net/wireless/realtek/rtw88/rtw88xxa.c
    drivers/net/wireless/realtek/rtw88/rx.c
    drivers/net/wireless/realtek/rtw88/sar.c
    drivers/net/wireless/realtek/rtw88/sec.c
    drivers/net/wireless/realtek/rtw88/tx.c
    drivers/net/wireless/realtek/rtw88/usb.c
    drivers/net/wireless/realtek/rtw88/util.c)
