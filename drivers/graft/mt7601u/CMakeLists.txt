add_grafted_wifi_driver(lxmt7601u
    DESCRIPTION "MediaTek MT7601U Wi-Fi sticks (Linux mt7601u), grafted"
    RC lxmt7601u.rc
    INF netlxmt7601u.inf
    FAMILY net wifi wifi-chips usb usb-net
    LINUX
    drivers/net/wireless/mediatek/mt7601u/core.c
    drivers/net/wireless/mediatek/mt7601u/debugfs.c
    drivers/net/wireless/mediatek/mt7601u/dma.c
    drivers/net/wireless/mediatek/mt7601u/eeprom.c
    drivers/net/wireless/mediatek/mt7601u/init.c
    drivers/net/wireless/mediatek/mt7601u/mac.c
    drivers/net/wireless/mediatek/mt7601u/main.c
    drivers/net/wireless/mediatek/mt7601u/mcu.c
    drivers/net/wireless/mediatek/mt7601u/phy.c
    drivers/net/wireless/mediatek/mt7601u/trace.c
    drivers/net/wireless/mediatek/mt7601u/tx.c
    drivers/net/wireless/mediatek/mt7601u/usb.c
    drivers/net/wireless/mediatek/mt7601u/util.c)
