#define PROGRAM Foo2oak
#include "program.h"
#undef isdigit
#define isdigit Foo2oak_isdigit
#include "src/foo2oak.c"
