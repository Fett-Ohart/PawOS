add_grafted_wifi_driver(lxath9k
    DESCRIPTION "Atheros Wi-Fi 4 (Linux ath9k), grafted"
    RC lxath9k.rc
    INF netlxath9k.inf
    FAMILY net wifi wifi-chips
    LINUX
    drivers/net/wireless/ath/dfs_pattern_detector.c
    drivers/net/wireless/ath/dfs_pri_detector.c
    drivers/net/wireless/ath/hw.c
    drivers/net/wireless/ath/key.c
    drivers/net/wireless/ath/main.c
    drivers/net/wireless/ath/regd.c
    drivers/net/wireless/ath/ath9k/ani.c
    drivers/net/wireless/ath/ath9k/antenna.c
    drivers/net/wireless/ath/ath9k/ar5008_phy.c
    drivers/net/wireless/ath/ath9k/ar9002_calib.c
    drivers/net/wireless/ath/ath9k/ar9002_hw.c
    drivers/net/wireless/ath/ath9k/ar9002_mac.c
    drivers/net/wireless/ath/ath9k/ar9002_phy.c
    drivers/net/wireless/ath/ath9k/ar9003_calib.c
    drivers/net/wireless/ath/ath9k/ar9003_eeprom.c
    drivers/net/wireless/ath/ath9k/ar9003_hw.c
    drivers/net/wireless/ath/ath9k/ar9003_mac.c
    drivers/net/wireless/ath/ath9k/ar9003_paprd.c
    drivers/net/wireless/ath/ath9k/ar9003_phy.c
    drivers/net/wireless/ath/ath9k/beacon.c
    drivers/net/wireless/ath/ath9k/calib.c
    drivers/net/wireless/ath/ath9k/channel.c
    drivers/net/wireless/ath/ath9k/common-beacon.c
    drivers/net/wireless/ath/ath9k/common-init.c
    drivers/net/wireless/ath/ath9k/common.c
    drivers/net/wireless/ath/ath9k/eeprom.c
    drivers/net/wireless/ath/ath9k/eeprom_4k.c
    drivers/net/wireless/ath/ath9k/eeprom_9287.c
    drivers/net/wireless/ath/ath9k/eeprom_def.c
    drivers/net/wireless/ath/ath9k/gpio.c
    drivers/net/wireless/ath/ath9k/hw.c
    drivers/net/wireless/ath/ath9k/init.c
    drivers/net/wireless/ath/ath9k/link.c
    drivers/net/wireless/ath/ath9k/mac.c
    drivers/net/wireless/ath/ath9k/main.c
    drivers/net/wireless/ath/ath9k/recv.c
    drivers/net/wireless/ath/ath9k/pci.c
    drivers/net/wireless/ath/ath9k/mci.c
    drivers/net/wireless/ath/ath9k/btcoex.c
    drivers/net/wireless/ath/ath9k/ar9003_mci.c
    drivers/net/wireless/ath/ath9k/ar9003_aic.c
    drivers/net/wireless/ath/ath9k/ar9003_rtt.c
    drivers/net/wireless/ath/ath9k/xmit.c
    SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/messages.c)
