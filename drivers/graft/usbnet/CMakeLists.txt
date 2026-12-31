add_grafted_network_driver(lxusbnet
    DESCRIPTION "USB network adapters with a cable (Linux r8152, asix, ax88179, cdc_ether, cdc_ncm), grafted"
    RC lxusbnet.rc
    INF netlxusbnet.inf
    FAMILY net usb usb-net
    LINUX
    drivers/net/mii.c
    drivers/net/phy/ax88796b.c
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
    drivers/net/phy/swphy.c
    drivers/net/usb/asix_common.c
    drivers/net/usb/asix_devices.c
    drivers/net/usb/ax88172a.c
    drivers/net/usb/ax88179_178a.c
    drivers/net/usb/cdc_ether.c
    drivers/net/usb/cdc_ncm.c
    drivers/net/usb/r8152.c
    drivers/net/usb/usbnet.c
    lib/crypto/sha256.c
    CAREFUL)
