/*
 * PROJECT:     PawOS Community
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads what the forum answers (JSON)
 * COPYRIGHT:   Copyright 2027 Rune Paw
 */

#include <stdlib.h>
#include <string.h>
#include "json.h"

#define DEEPEST 40

typedef struct { const char *At, *End; } IN;

static void Skip(IN *in)
{
    while (in->At < in->End && (*in->At == ' ' || *in->At == '\t' || *in->At == '\r' || *in->At == '\n'))
        in->At++;
}

static int Hex4(IN *in, unsigned *value)
{
    int i;
    *value = 0;
    if (in->End - in->At < 4)
        return 0;
    for (i = 0; i < 4; i++)
    {
        char c = *in->At++;
        *value <<= 4;
        if (c >= '0' && c <= '9') *value |= c - '0';
        else if (c >= 'a' && c <= 'f') *value |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') *value |= c - 'A' + 10;
        else return 0;
    }
    return 1;
}

static char *Utf8(char *to, unsigned c)
{
    if (c < 0x80)
        *to++ = (char)c;
    else if (c < 0x800)
    {
        *to++ = (char)(0xC0 | c >> 6);
        *to++ = (char)(0x80 | (c & 0x3F));
    }
    else if (c < 0x10000)
    {
        *to++ = (char)(0xE0 | c >> 12);
        *to++ = (char)(0x80 | (c >> 6 & 0x3F));
        *to++ = (char)(0x80 | (c & 0x3F));
    }
    else
    {
        *to++ = (char)(0xF0 | c >> 18);
        *to++ = (char)(0x80 | (c >> 12 & 0x3F));
        *to++ = (char)(0x80 | (c >> 6 & 0x3F));
        *to++ = (char)(0x80 | (c & 0x3F));
    }
    return to;
}

/* What is in quotes never gets longer by unpacking it */
static char *String(IN *in)
{
    const char *end;
    char *text, *to;

    if (in->At >= in->End || *in->At != '"')
        return NULL;
    in->At++;
    for (end = in->At; end < in->End && *end != '"'; end++)
    {
        if (*end == '\\')
            end++;
    }
    if (end >= in->End || !(text = malloc(end - in->At + 1)))
        return NULL;
    for (to = text; in->At < end; )
    {
        char c = *in->At++;
        unsigned u, low;
        if (c != '\\')
        {
            *to++ = c ? c : ' ';
            continue;
        }
        switch (c = *in->At++)
        {
            case 'n': *to++ = '\n'; break;
            case 'r': *to++ = '\r'; break;
            case 't': *to++ = '\t'; break;
            case 'b': case 'f': *to++ = ' '; break;
            case '"': case '\\': case '/': *to++ = c; break;
            case 'u':
                if (!Hex4(in, &u))
                    goto Bad;
                if (u >= 0xD800 && u < 0xDC00 && in->End - in->At >= 6 && in->At[0] == '\\' && in->At[1] == 'u')
                {
                    IN ahead = *in;
                    ahead.At += 2;
                    if (Hex4(&ahead, &low) && low >= 0xDC00 && low < 0xE000)
                    {
                        *in = ahead;
                        u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
                    }
                }
                if (u >= 0xD800 && u < 0xE000)
                    u = 0xFFFD;                 /* half a letter */
                to = Utf8(to, u ? u : ' ');
                break;
            default:
                goto Bad;
        }
    }
    if (in->At != end)
        goto Bad;
    in->At = end + 1;
    *to = 0;
    return text;
Bad:
    free(text);
    return NULL;
}

static int Word(IN *in, const char *word)
{
    size_t size = strlen(word);
    if ((size_t)(in->End - in->At) < size || memcmp(in->At, word, size))
        return 0;
    in->At += size;
    return 1;
}

static JS *Value(IN *in, int deep)
{
    JS *js, **last;
    char close;

    Skip(in);
    if (in->At >= in->End || deep > DEEPEST || !(js = calloc(1, sizeof(*js))))
        return NULL;
    last = &js->First;

    switch (*in->At)
    {
        case '"':
            js->Kind = JS_TEXT;
            if (!(js->Text = String(in)))
                goto Bad;
            return js;
        case 't': js->Kind = JS_TRUE; if (Word(in, "true")) return js; goto Bad;
        case 'f': js->Kind = JS_FALSE; if (Word(in, "false")) return js; goto Bad;
        case 'n': js->Kind = JS_NULL; if (Word(in, "null")) return js; goto Bad;
        case '[': js->Kind = JS_LIST; close = ']'; break;
        case '{': js->Kind = JS_OBJECT; close = '}'; break;
        default:
        {
            const char *from = in->At;
            while (in->At < in->End && *in->At && strchr("+-.0123456789eE", *in->At))
                in->At++;
            if (in->At == from || !(js->Text = malloc(in->At - from + 1)))
                goto Bad;
            memcpy(js->Text, from, in->At - from);
            js->Text[in->At - from] = 0;
            js->Kind = JS_NUMBER;
            return js;
        }
    }

    in->At++;
    Skip(in);
    if (in->At < in->End && *in->At == close)
    {
        in->At++;
        return js;
    }
    for (;;)
    {
        char *name = NULL;
        Skip(in);
        if (close == '}')
        {
            if (!(name = String(in)))
                goto Bad;
            Skip(in);
            if (in->At >= in->End || *in->At++ != ':')
            {
                free(name);
                goto Bad;
            }
        }
        if (!(*last = Value(in, deep + 1)))
        {
            free(name);
            goto Bad;
        }
        (*last)->Name = name;
        last = &(*last)->Next;
        Skip(in);
        if (in->At >= in->End)
            goto Bad;
        if (*in->At == close)
        {
            in->At++;
            return js;
        }
        if (*in->At++ != ',')
            goto Bad;
    }
Bad:
    Js_Free(js);
    return NULL;
}

JS *Js_Read(const char *data, size_t size)
{
    IN in = { data, data + size };
    JS *js = Value(&in, 0);
    Skip(&in);
    if (js && in.At != in.End)
    {
        Js_Free(js);
        return NULL;
    }
    return js;
}

void Js_Free(JS *js)
{
    while (js)
    {
        JS *next = js->Next;
        Js_Free(js->First);
        free(js->Name);
        free(js->Text);
        free(js);
        js = next;
    }
}

const JS *Js_At(const JS *js, const char *path)
{
    while (js && *path)
    {
        size_t size = strcspn(path, ".");
        const JS *child = js->First;
        if (js->Kind == JS_LIST)
        {
            long pick = strtol(path, NULL, 10);
            while (child && pick-- > 0)
                child = child->Next;
        }
        else
        {
            while (child && (!child->Name || strlen(child->Name) != size || memcmp(child->Name, path, size)))
                child = child->Next;
        }
        js = child;
        path += size;
        if (*path == '.')
            path++;
    }
    return js;
}

const char *Js_Text(const JS *js, const char *path)
{
    js = Js_At(js, path);
    return js && js->Text ? js->Text : "";
}

long Js_Number(const JS *js, const char *path)
{
    return strtol(Js_Text(js, path), NULL, 10);
}

void Buf_Add(TEXTBUF *buf, const char *text, size_t size)
{
    if (buf->Failed)
        return;
    if (buf->Size + size + 1 > buf->Room)
    {
        size_t room = (buf->Size + size + 1) * 2;
        char *bigger = realloc(buf->Data, room);
        if (!bigger)
        {
            buf->Failed = 1;
            return;
        }
        buf->Data = bigger;
        buf->Room = room;
    }
    memcpy(buf->Data + buf->Size, text, size);
    buf->Size += size;
    buf->Data[buf->Size] = 0;
}

void Buf_Str(TEXTBUF *buf, const char *text)
{
    Buf_Add(buf, text, strlen(text));
}

void Buf_Json(TEXTBUF *buf, const char *text)
{
    static const char hex[] = "0123456789abcdef";
    Buf_Add(buf, "\"", 1);
    for (; *text; text++)
    {
        unsigned char c = (unsigned char)*text;
        if (c == '"' || c == '\\')
        {
            Buf_Add(buf, "\\", 1);
            Buf_Add(buf, text, 1);
        }
        else if (c < 0x20)
        {
            char u[6] = { '\\', 'u', '0', '0', hex[c >> 4], hex[c & 15] };
            Buf_Add(buf, u, 6);
        }
        else
            Buf_Add(buf, text, 1);
    }
    Buf_Add(buf, "\"", 1);
}

void Buf_Url(TEXTBUF *buf, const char *text)
{
    static const char hex[] = "0123456789ABCDEF";
    for (; *text; text++)
    {
        unsigned char c = (unsigned char)*text;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.' || c == '~')
            Buf_Add(buf, text, 1);
        else
        {
            char p[3] = { '%', hex[c >> 4], hex[c & 15] };
            Buf_Add(buf, p, 3);
        }
    }
}
