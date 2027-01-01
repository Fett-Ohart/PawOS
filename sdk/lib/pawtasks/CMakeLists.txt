
# Reading, writing and timing tasks
add_library(pawtasks xml.c when.c words.c)
add_dependencies(pawtasks psdk)

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)
# Asking the task service. Link it together with pawtasks and rpcrt4.
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/pawtask.idl)
add_library(pawtaskc client.c ${CMAKE_CURRENT_BINARY_DIR}/pawtask_c.c)
add_dependencies(pawtaskc psdk)
target_include_directories(pawtaskc PUBLIC ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(pawtaskc PRIVATE pseh)
# Those who use pawtaskc.h need pawtask_c.h first
add_custom_target(pawtask_client_header DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/pawtask_c.h)
add_dependencies(pawtaskc pawtask_client_header)
