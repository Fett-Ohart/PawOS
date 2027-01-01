/* pawdrm */
#pragma once
#ifndef major
#define major(d) ((int)(((unsigned)(d) >> 8) & 0xff))
#define minor(d) ((int)((unsigned)(d) & 0xff))
#define makedev(a, b) ((dev_t)(((a) << 8) | (b)))
#endif
