/* pawanv: Intel's optional library of performance counters is looked for with dlopen; there is none in PawOS */
#pragma once
#define RTLD_NOW 2
#define RTLD_LOCAL 0
static inline void *dlopen(const char *name, int flags) { (void)name; (void)flags; return 0; }
static inline void *dlsym(void *library, const char *name) { (void)library; (void)name; return 0; }
static inline int dlclose(void *library) { (void)library; return 0; }
static inline char *dlerror(void) { return (char *)"not in PawOS"; }
