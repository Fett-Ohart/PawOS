add_grafted_wifi_driver(lxrt2800u
    DESCRIPTION "Ralink Wi-Fi sticks (Linux rt2800usb), grafted"
    RC lxrt2800u.rc
    INF netlxrt2800u.inf
    FAMILY net wifi wifi-chips usb usb-net
    LINUX
    drivers/net/wireless/ralink/rt2x00/rt2800lib.c
    drivers/net/wireless/ralink/rt2x00/rt2800usb.c
    drivers/net/wireless/ralink/rt2x00/rt2x00config.c
    drivers/net/wireless/ralink/rt2x00/rt2x00crypto.c
    drivers/net/wireless/ralink/rt2x00/rt2x00dev.c
    drivers/net/wireless/ralink/rt2x00/rt2x00firmware.c
    drivers/net/wireless/ralink/rt2x00/rt2x00link.c
    drivers/net/wireless/ralink/rt2x00/rt2x00mac.c
    drivers/net/wireless/ralink/rt2x00/rt2x00queue.c
    drivers/net/wireless/ralink/rt2x00/rt2x00usb.c
    lib/crc/crc-ccitt.c)
