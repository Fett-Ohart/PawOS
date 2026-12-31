/*
 * 	    errlog.h                  (C) 2006-2008, Aurélien Croc (AP²C)
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; version 2 of the License.
 * 
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the
 *  Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 *
 *  $Id$
 * 
 */
#ifndef _ERRLOG_H_
#define _ERRLOG_H_

#include <stdio.h>

#define _(X)            X

/* PawOS: errors only, the rest isn't for anybody */
#define ERRORMSG(X, args ...) fprintf(stderr, "ERROR: SpliX " X "\n", ##args);
#define WARNMSG(X, args ...)
#define DEBUGMSG(X, args ...)

/* PawOS: SpliX writes to the standard output, here it goes where the driver was told to write to */
#include <string.h>
#include <time.h>
#include <unistd.h>
extern FILE *SplixOutput;
static inline int SplixWrite(const void *data, size_t size)
{
    return fwrite(data, 1, size, SplixOutput) == size ? (int)size : -1;
}
#define printf(args ...) fprintf(SplixOutput, args)
#define write(fd, data, size) SplixWrite(data, size)
#undef stdout
#define stdout SplixOutput
#undef STDOUT_FILENO
#define STDOUT_FILENO 1


#endif /* _ERRLOG_H_ */

/* vim: set expandtab tabstop=4 shiftwidth=4 smarttab tw=80 cin enc=utf8: */

