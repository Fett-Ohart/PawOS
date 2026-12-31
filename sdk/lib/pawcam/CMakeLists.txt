
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs/pawcam
                    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs/libjpeg)

add_library(pawcamlib camclient.c convert.c)
target_include_directories(pawcamlib INTERFACE ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs/pawcam)
add_dependencies(pawcamlib psdk)
target_link_libraries(pawcamlib ${PSEH_LIB})
