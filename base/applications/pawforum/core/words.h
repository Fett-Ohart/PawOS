/*
 * PROJECT:     PawOS Community
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Turns a post (HTML) into text for a rich edit field (RTF). Knows nothing of PawOS
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * This is no web browser on purpose: no scripts, no pictures, no styles, nothing gets loaded. Words, bold, lists,
 * quotes, program text and the addresses of links are all that comes through.
 */

#pragma once
#include "json.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Colors in the RTF's table, the caller writes the table */
enum { INK_TEXT = 1, INK_DIM, INK_ACCENT };

void Rtf_Text(TEXTBUF *out, const char *utf8);      /* plain words, safe whatever is in them */
void Rtf_Post(TEXTBUF *out, const char *html);      /* ends with a paragraph */

#ifdef __cplusplus
}
#endif
