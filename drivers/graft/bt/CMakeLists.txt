# A pretend adapter behind a serial port, for tests in a virtual PC (tests/btworld.py is the other end). Not on the disc.
graft_kernel_object(lxbtwire FAMILY bt SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/wire.c)
add_grafted_driver(lxbtwire bt/pretend_glue.c ${lxbtwire_OBJ} lxbtwire.rc "Bluetooth behind a serial port (Linux, grafted, test)")
target_sources(lxbtwire PRIVATE btdoor_nt.c rfcomm_nt.c ${GRAFT_DIR}/door/nodoor.c)
set_target_properties(lxbtwire lxbtwire_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
