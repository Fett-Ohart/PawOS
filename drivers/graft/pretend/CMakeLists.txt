# A Wi-Fi card that only pretends, with three access points inside, on QEMU's practice card (-device edu). Not on the disc.
add_grafted_wifi_driver(lxpretend
    DESCRIPTION "Pretend Wi-Fi card (test)"
    RC lxpretend.rc
    FAMILY net wifi
    SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/radio.c)
