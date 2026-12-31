spec2def(firewall.cpl firewall.spec)
add_rc_deps(firewall.rc ${CMAKE_CURRENT_SOURCE_DIR}/resources/firewall.ico)

add_library(firewallcpl MODULE
    firewall.c
    firewall.rc
    ${CMAKE_CURRENT_BINARY_DIR}/firewall.def)

set_module_type(firewallcpl cpl UNICODE)
set_target_properties(firewallcpl PROPERTIES OUTPUT_NAME firewall)
add_importlibs(firewallcpl user32 comctl32 gdi32 msvcrt kernel32)
add_cd_file(TARGET firewallcpl DESTINATION reactos/system32 FOR all)
add_registry_inf(firewall_reg.inf)
