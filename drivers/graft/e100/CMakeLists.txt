
add_grafted_net_driver(lxe100
    DESCRIPTION "Intel PRO/100 (Linux e100 driver, grafted)"
    INF netlxe100.inf
    RC lxe100.rc
    LINUX
        drivers/net/ethernet/intel/e100.c
        drivers/net/mii.c)
