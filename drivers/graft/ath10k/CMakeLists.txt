add_grafted_wifi_driver(lxath10k
    DESCRIPTION "Qualcomm Atheros Wi-Fi 5 (Linux ath10k), grafted"
    RC lxath10k.rc
    INF netlxath10k.inf
    FAMILY net wifi wifi-chips
    LINUX
    drivers/net/wireless/ath/dfs_pattern_detector.c
    drivers/net/wireless/ath/dfs_pri_detector.c
    drivers/net/wireless/ath/hw.c
    drivers/net/wireless/ath/key.c
    drivers/net/wireless/ath/main.c
    drivers/net/wireless/ath/regd.c
    drivers/net/wireless/ath/ath10k/bmi.c
    drivers/net/wireless/ath/ath10k/ce.c
    drivers/net/wireless/ath/ath10k/core.c
    drivers/net/wireless/ath/ath10k/debug.c
    drivers/net/wireless/ath/ath10k/htc.c
    drivers/net/wireless/ath/ath10k/htt.c
    drivers/net/wireless/ath/ath10k/htt_rx.c
    drivers/net/wireless/ath/ath10k/htt_tx.c
    drivers/net/wireless/ath/ath10k/hw.c
    drivers/net/wireless/ath/ath10k/mac.c
    drivers/net/wireless/ath/ath10k/p2p.c
    drivers/net/wireless/ath/ath10k/pci.c
    drivers/net/wireless/ath/ath10k/swap.c
    drivers/net/wireless/ath/ath10k/txrx.c
    drivers/net/wireless/ath/ath10k/wmi-tlv.c
    drivers/net/wireless/ath/ath10k/wmi.c)
