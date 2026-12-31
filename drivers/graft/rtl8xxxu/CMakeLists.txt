add_grafted_wifi_driver(lxrtl8xxxu
    DESCRIPTION "Realtek Wi-Fi 4 sticks (Linux rtl8xxxu), grafted"
    RC lxrtl8xxxu.rc
    INF netlxrtl8xxxu.inf
    FAMILY net wifi wifi-chips usb usb-net
    LINUX
    drivers/net/wireless/realtek/rtl8xxxu/8188e.c
    drivers/net/wireless/realtek/rtl8xxxu/8188f.c
    drivers/net/wireless/realtek/rtl8xxxu/8192c.c
    drivers/net/wireless/realtek/rtl8xxxu/8192e.c
    drivers/net/wireless/realtek/rtl8xxxu/8192f.c
    drivers/net/wireless/realtek/rtl8xxxu/8710b.c
    drivers/net/wireless/realtek/rtl8xxxu/8723a.c
    drivers/net/wireless/realtek/rtl8xxxu/8723b.c
    drivers/net/wireless/realtek/rtl8xxxu/core.c)
