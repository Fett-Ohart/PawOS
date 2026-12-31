// SPDX-License-Identifier: GPL-2.0-only
/* Small words that Linux's camera files ask for. No program has the pictures in its own memory here, so most only have to be there */
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/vmalloc.h>

void *vmalloc_user_noprof(unsigned long n) { return vzalloc(n); }

int param_get_uint(char *buf, const struct kernel_param *p) { return scnprintf(buf, PAGE_SIZE, "%u\n", *(unsigned int *)p->arg); }
int param_set_bool(const char *v, const struct kernel_param *p) { return v ? kstrtobool(v, p->arg) : (*(bool *)p->arg = true, 0); }
