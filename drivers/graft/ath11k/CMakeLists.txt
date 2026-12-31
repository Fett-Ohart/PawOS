add_grafted_wifi_driver(lxath11k
    DESCRIPTION "Qualcomm Wi-Fi 6 (Linux ath11k), grafted"
    RC lxath11k.rc
    INF netlxath11k.inf
    FAMILY net wifi wifi-chips qrtr
    LINUX
    drivers/net/wireless/ath/dfs_pattern_detector.c
    drivers/net/wireless/ath/dfs_pri_detector.c
    drivers/net/wireless/ath/hw.c
    drivers/net/wireless/ath/key.c
    drivers/net/wireless/ath/main.c
    drivers/net/wireless/ath/regd.c
    drivers/bus/mhi/host/boot.c
    drivers/bus/mhi/host/init.c
    drivers/bus/mhi/host/main.c
    drivers/bus/mhi/host/pm.c
    drivers/net/wireless/ath/ath11k/ce.c
    drivers/net/wireless/ath/ath11k/core.c
    drivers/net/wireless/ath/ath11k/dbring.c
    drivers/net/wireless/ath/ath11k/debug.c
    drivers/net/wireless/ath/ath11k/dp.c
    drivers/net/wireless/ath/ath11k/dp_rx.c
    drivers/net/wireless/ath/ath11k/dp_tx.c
    drivers/net/wireless/ath/ath11k/fw.c
    drivers/net/wireless/ath/ath11k/hal.c
    drivers/net/wireless/ath/ath11k/hal_rx.c
    drivers/net/wireless/ath/ath11k/hal_tx.c
    drivers/net/wireless/ath/ath11k/htc.c
    drivers/net/wireless/ath/ath11k/hw.c
    drivers/net/wireless/ath/ath11k/mac.c
    drivers/net/wireless/ath/ath11k/mhi.c
    drivers/net/wireless/ath/ath11k/p2p.c
    drivers/net/wireless/ath/ath11k/pci.c
    drivers/net/wireless/ath/ath11k/pcic.c
    drivers/net/wireless/ath/ath11k/peer.c
    drivers/net/wireless/ath/ath11k/qmi.c
    drivers/net/wireless/ath/ath11k/reg.c
    drivers/net/wireless/ath/ath11k/wmi.c
    drivers/soc/qcom/qmi_encdec.c
    drivers/soc/qcom/qmi_interface.c
    net/qrtr/af_qrtr.c
    net/qrtr/mhi.c
    net/qrtr/ns.c)
