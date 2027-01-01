# Which Wi-Fi channels are allowed in which country (wireless-regdb, ISC licence). The one file of linux-firmware's kind that
# may be part of PawOS. What chips need themselves is never here: media/pawos/EXTRAS.md
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/regulatory.db DESTINATION reactos/system32/drivers/firmware FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE.regulatory.db DESTINATION reactos/system32/drivers/firmware FOR all)
