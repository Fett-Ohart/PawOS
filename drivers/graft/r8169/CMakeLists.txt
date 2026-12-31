add_grafted_network_driver(lxr8169
    DESCRIPTION "Realtek network, 100 megabit to 5 gigabit (Linux r8169), grafted"
    RC lxr8169.rc
    INF netlxr8169.inf
    CAREFUL
    FAMILY net
    LINUX
    drivers/net/ethernet/realtek/r8169_firmware.c
    drivers/net/ethernet/realtek/r8169_main.c
    drivers/net/ethernet/realtek/r8169_phy_config.c
    drivers/net/phy/linkmode.c
    drivers/net/phy/mdio_bus.c
    drivers/net/phy/mdio_bus_provider.c
    drivers/net/phy/mdio_device.c
    drivers/net/phy/mdio_devres.c
    drivers/net/phy/phy-c45.c
    drivers/net/phy/phy-core.c
    drivers/net/phy/phy.c
    drivers/net/phy/phy_caps.c
    drivers/net/phy/phy_device.c
    drivers/net/phy/phy_fixup.c
    drivers/net/phy/phy_link_topology.c
    drivers/net/phy/phy_package.c
    drivers/net/phy/phy_port.c
    drivers/net/phy/phylink.c
    drivers/net/phy/realtek/realtek_main.c
    drivers/net/phy/stubs.c
    drivers/net/phy/swphy.c)
