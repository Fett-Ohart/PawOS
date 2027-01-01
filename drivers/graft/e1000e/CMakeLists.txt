add_grafted_network_driver(lxe1000e
    DESCRIPTION "Intel gigabit network (Linux e1000e), grafted"
    RC lxe1000e.rc
    INF netlxe1000e.inf
    FAMILY net
    LINUX
    drivers/net/ethernet/intel/e1000e/80003es2lan.c
    drivers/net/ethernet/intel/e1000e/82571.c
    drivers/net/ethernet/intel/e1000e/ethtool.c
    drivers/net/ethernet/intel/e1000e/ich8lan.c
    drivers/net/ethernet/intel/e1000e/mac.c
    drivers/net/ethernet/intel/e1000e/manage.c
    drivers/net/ethernet/intel/e1000e/netdev.c
    drivers/net/ethernet/intel/e1000e/nvm.c
    drivers/net/ethernet/intel/e1000e/param.c
    drivers/net/ethernet/intel/e1000e/phy.c
    drivers/net/ethernet/intel/e1000e/ptp.c)
