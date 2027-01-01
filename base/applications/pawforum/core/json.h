/*
 * PROJECT:     PawOS Community
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads what the forum answers (JSON). Knows nothing of PawOS, tests/run.sh tests it anywhere
 * COPYRIGHT:   Copyright 2027 Rune Paw
 */

#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { JS_NULL, JS_FALSE, JS_TRUE, JS_NUMBER, JS_TEXT, JS_LIST, JS_OBJECT } JS_KIND;

typedef struct _JS
{
    JS_KIND Kind;
    char *Name;                 /* in an object */
    char *Text;                 /* UTF-8; numbers as they were written */
    struct _JS *First, *Next;
} JS;

JS *Js_Read(const char *data, size_t size);     /* NULL if it isn't JSON from start to end */
void Js_Free(JS *js);

/* None of these mind a NULL. Path: "data.attributes.title", a number picks from a list. */
const JS *Js_At(const JS *js, const char *path);
const char *Js_Text(const JS *js, const char *path);    /* never NULL, "" if it isn't there */
long Js_Number(const JS *js, const char *path);

/* A growing text. After Failed it takes nothing more. */
typedef struct { char *Data; size_t Size, Room; int Failed; } TEXTBUF;
void Buf_Add(TEXTBUF *buf, const char *text, size_t size);
void Buf_Str(TEXTBUF *buf, const char *text);
void Buf_Json(TEXTBUF *buf, const char *text);  /* with the quotes around it */
void Buf_Url(TEXTBUF *buf, const char *text);   /* for a part of an address */

#ifdef __cplusplus
}
#endif
