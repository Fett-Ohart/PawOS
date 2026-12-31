/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What foo2zjs' programs get instead of the outside world
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#ifndef _FOO_PAGES_H_
#define _FOO_PAGES_H_

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

extern FILE *FooInput;      /* Never opened, only a name for the pages */
extern FILE *FooOutput;

int FooGetc(FILE *file);
int FooUngetc(int c, FILE *file);
int FooScan(FILE *file, const char *format, unsigned long *number);
size_t FooRead(void *data, size_t size, size_t count, FILE *file);

extern char *FooOptArg;
extern int FooOptInd;
int FooGetopt(int argc, char *const *argv, const char *options);

/* The end of the job, good or bad */
void FooExit(int code);

#ifdef __cplusplus
}
#endif

#endif /* _FOO_PAGES_H_ */
