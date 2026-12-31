add_grafted_network_driver(lxigc
    DESCRIPTION "Intel 2.5 gigabit network, I225/I226 (Linux igc), grafted"
    RC lxigc.rc
    INF netlxigc.inf
    CAREFUL
    FAMILY net
    LINUX
    drivers/net/ethernet/intel/igc/igc_main.c
    drivers/net/ethernet/intel/igc/igc_mac.c
    drivers/net/ethernet/intel/igc/igc_i225.c
    drivers/net/ethernet/intel/igc/igc_base.c
    drivers/net/ethernet/intel/igc/igc_nvm.c
    drivers/net/ethernet/intel/igc/igc_phy.c
    drivers/net/ethernet/intel/igc/igc_ptp.c
    drivers/net/ethernet/intel/igc/igc_diag.c
    drivers/net/ethernet/intel/igc/igc_ethtool.c
    drivers/net/ethernet/intel/igc/igc_dump.c
    drivers/net/ethernet/intel/igc/igc_tsn.c
    drivers/net/ethernet/intel/igc/igc_xdp.c)
