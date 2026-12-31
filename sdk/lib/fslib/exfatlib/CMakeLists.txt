
list(APPEND SOURCE
    check.c
    exfatlib.c
    format.c
    upcase.c)

add_library(exfatlib STATIC ${SOURCE})
add_dependencies(exfatlib psdk)
