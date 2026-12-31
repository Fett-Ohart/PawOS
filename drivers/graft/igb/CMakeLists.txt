add_grafted_network_driver(lxigb
    DESCRIPTION "Intel server and desktop network, I210/I211 (Linux igb), grafted"
    RC lxigb.rc
    INF netlxigb.inf
    FAMILY net
    LINUX
    drivers/net/ethernet/intel/igb/e1000_82575.c
    drivers/net/ethernet/intel/igb/e1000_i210.c
    drivers/net/ethernet/intel/igb/e1000_mac.c
    drivers/net/ethernet/intel/igb/e1000_mbx.c
    drivers/net/ethernet/intel/igb/e1000_nvm.c
    drivers/net/ethernet/intel/igb/e1000_phy.c
    drivers/net/ethernet/intel/igb/igb_ethtool.c
    drivers/net/ethernet/intel/igb/igb_hwmon.c
    drivers/net/ethernet/intel/igb/igb_main.c
    drivers/net/ethernet/intel/igb/igb_ptp.c
    drivers/net/ethernet/intel/igb/igb_xsk.c)
