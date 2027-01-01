# PROVEN: RTL8822CE joined a real network in an HP laptop on December 31, 2026
add_grafted_wifi_driver(lxrtw88
    DESCRIPTION "Realtek Wi-Fi (Linux rtw88), grafted"
    RC lxrtw88.rc
    INF netlxrtw88.inf
    PROVEN
    OPTIONS "disable_aspm=1 disable_lps_deep=1"
    FAMILY net wifi
    LINUX
    drivers/net/wireless/realtek/rtw88/main.c
    drivers/net/wireless/realtek/rtw88/mac80211.c
    drivers/net/wireless/realtek/rtw88/util.c
    drivers/net/wireless/realtek/rtw88/debug.c
    drivers/net/wireless/realtek/rtw88/tx.c
    drivers/net/wireless/realtek/rtw88/rx.c
    drivers/net/wireless/realtek/rtw88/mac.c
    drivers/net/wireless/realtek/rtw88/phy.c
    drivers/net/wireless/realtek/rtw88/coex.c
    drivers/net/wireless/realtek/rtw88/efuse.c
    drivers/net/wireless/realtek/rtw88/fw.c
    drivers/net/wireless/realtek/rtw88/ps.c
    drivers/net/wireless/realtek/rtw88/sec.c
    drivers/net/wireless/realtek/rtw88/bf.c
    drivers/net/wireless/realtek/rtw88/sar.c
    drivers/net/wireless/realtek/rtw88/regd.c
    drivers/net/wireless/realtek/rtw88/pci.c
    drivers/net/wireless/realtek/rtw88/rtw8821c.c
    drivers/net/wireless/realtek/rtw88/rtw8821c_table.c
    drivers/net/wireless/realtek/rtw88/rtw8821ce.c
    drivers/net/wireless/realtek/rtw88/rtw8822b.c
    drivers/net/wireless/realtek/rtw88/rtw8822b_table.c
    drivers/net/wireless/realtek/rtw88/rtw8822be.c
    drivers/net/wireless/realtek/rtw88/rtw8822c.c
    drivers/net/wireless/realtek/rtw88/rtw8822c_table.c
    drivers/net/wireless/realtek/rtw88/rtw8822ce.c)
