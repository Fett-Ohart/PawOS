/*
 * PROJECT:     PawOS Community
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Turns a post (HTML) into text for a rich edit field (RTF)
 * COPYRIGHT:   Copyright 2027 Rune Paw
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "words.h"

static const char *Letter(const char *at, unsigned *letter)
{
    const unsigned char *s = (const unsigned char *)at;
    int more = s[0] >= 0xF0 && s[0] < 0xF8 ? 3 : s[0] >= 0xE0 && s[0] < 0xF0 ? 2 : s[0] >= 0xC2 && s[0] < 0xE0 ? 1 : 0, i;
    unsigned c = s[0];
    if (c < 0x80)
    {
        *letter = c;
        return at + 1;
    }
    *letter = 0xFFFD;
    if (!more)
        return at + 1;
    c &= 0x3F >> more;
    for (i = 1; i <= more; i++)
    {
        if ((s[i] & 0xC0) != 0x80)
            return at + i;
        c = c << 6 | (s[i] & 0x3F);
    }
    if (c < 0x110000 && !(c >= 0xD800 && c < 0xE000))
        *letter = c;
    return at + 1 + more;
}

static void Unit(TEXTBUF *out, unsigned unit)
{
    char text[16];
    sprintf(text, "\\u%d?", (int)(short)unit);
    Buf_Str(out, text);
}

static void Put(TEXTBUF *out, unsigned c)
{
    char one = (char)c;
    /* letters that turn the direction of writing could make an address look like another one */
    if ((c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069))
        return;
    if (c == '\\' || c == '{' || c == '}')
    {
        Buf_Add(out, "\\", 1);
        Buf_Add(out, &one, 1);
    }
    else if (c == '\n')
        Buf_Str(out, "\\line ");
    else if (c == '\t')
        Buf_Str(out, "\\tab ");
    else if (c < 0x20)
        return;
    else if (c < 0x7F)
        Buf_Add(out, &one, 1);
    else if (c < 0x10000)
        Unit(out, c);
    else
    {
        Unit(out, 0xD800 + ((c - 0x10000) >> 10));
        Unit(out, 0xDC00 + ((c - 0x10000) & 0x3FF));
    }
}

void Rtf_Text(TEXTBUF *out, const char *utf8)
{
    unsigned c;
    while (*utf8)
    {
        utf8 = Letter(utf8, &c);
        Put(out, c);
    }
}

/* "&amp;" and its friends. Gives back what stands behind it. */
static const char *Entity(const char *at, unsigned *letter)
{
    static const struct { const char *Name; unsigned Letter; } names[] =
    {
        { "amp;", '&' }, { "lt;", '<' }, { "gt;", '>' }, { "quot;", '"' }, { "apos;", '\'' }, { "nbsp;", 0xA0 },
    };
    size_t i;
    at++;
    if (*at == '#')
    {
        char *end;
        const int hex = at[1] == 'x' || at[1] == 'X';
        const char *digits = at + 1 + hex;
        const unsigned long c = strtoul(digits, &end, hex ? 16 : 10);
        if (*digits != '-' && *digits != '+' && *digits != ' ' && end != digits && *end == ';')
        {
            *letter = c && c < 0x110000 && !(c >= 0xD800 && c < 0xE000) ? (unsigned)c : 0xFFFD;
            return end + 1;
        }
    }
    for (i = 0; i < sizeof(names) / sizeof(*names); i++)
    {
        if (!strncmp(at, names[i].Name, strlen(names[i].Name)))
        {
            *letter = names[i].Letter;
            return at + strlen(names[i].Name);
        }
    }
    *letter = '&';
    return at;
}

/* The value of an attribute, unpacked. Returns 0 if the tag doesn't have it. */
static int Attribute(const char *tag, const char *end, const char *name, TEXTBUF *value)
{
    const size_t size = strlen(name);
    value->Size = 0;
    while (tag < end)
    {
        const char *from, *to;
        size_t length;
        while (tag < end && !strchr(" \t\r\n/", *tag))
            tag++;
        while (tag < end && strchr(" \t\r\n/", *tag))
            tag++;
        from = tag;
        while (tag < end && !strchr("= \t\r\n/", *tag))
            tag++;
        length = tag - from;
        if (tag >= end || *tag != '=')
            continue;
        if (++tag < end && (*tag == '"' || *tag == '\''))
        {
            const char quote = *tag++;
            for (to = tag; to < end && *to != quote; to++);
        }
        else
            for (to = tag; to < end && !strchr(" \t\r\n", *to); to++);
        if (length == size && !memcmp(from, name, size))
        {
            while (tag < to)
            {
                unsigned c;
                if (*tag == '&')
                {
                    char letter[8];
                    tag = Entity(tag, &c);
                    /* addresses and names only need the plain ones */
                    sprintf(letter, "%c", c < 0x80 ? (char)c : '?');
                    Buf_Str(value, letter);
                }
                else
                    Buf_Add(value, tag++, 1);
            }
            return !value->Failed && value->Size;
        }
        tag = to < end ? to + 1 : end;
        if (tag > from && tag < end)
            tag--;
    }
    return 0;
}

static int Is(const char *name, size_t size, const char *list)
{
    while (*list)
    {
        const size_t one = strcspn(list, " ");
        if (one == size && !memcmp(list, name, size))
            return 1;
        list += one;
        while (*list == ' ')
            list++;
    }
    return 0;
}

#define LISTS 6

typedef struct
{
    TEXTBUF *Out;
    int Bold, Italic, Code, Pre, Quote, List, Number[LISTS];
    int Empty;                  /* nothing stands in this paragraph yet */
    int Space;                  /* a space is waiting for the next word */
    int Any;
} POST;

static void Style(POST *p)
{
    char text[120];
    sprintf(text, "\\pard\\plain\\li%d\\sa80\\f%d\\fs%d\\cf%d%s%s ",
            (p->Quote > 8 ? 8 : p->Quote) * 300 + (p->List > LISTS ? LISTS : p->List) * 300,
            p->Code || p->Pre ? 1 : 0, p->Code || p->Pre ? 18 : 20, p->Quote ? INK_DIM : INK_TEXT,
            p->Bold ? "\\b" : "", p->Italic ? "\\i" : "");
    Buf_Str(p->Out, text);
}

static void NewParagraph(POST *p)
{
    if (!p->Empty)
        Buf_Str(p->Out, "\\par\r\n");
    p->Empty = 1;
    p->Space = 0;
    Style(p);
}

static void Say(POST *p, unsigned c)
{
    if (!p->Pre && (c == ' ' || c == '\n' || c == '\r' || c == '\t'))
    {
        p->Space = !p->Empty;
        return;
    }
    if (p->Space)
        Buf_Add(p->Out, " ", 1);
    p->Space = 0;
    p->Empty = 0;
    p->Any = 1;
    Put(p->Out, c);
}

static void SayAll(POST *p, const char *text)
{
    unsigned c;
    while (*text)
    {
        text = Letter(text, &c);
        Say(p, c);
    }
}

static int IsWeb(const char *url)
{
    return !strncmp(url, "https://", 8) || !strncmp(url, "http://", 7);
}

/* One tag, from behind "<" to the ">" */
static void Tag(POST *p, const char *tag, const char *end, TEXTBUF *link, TEXTBUF *value, size_t *linkFrom)
{
    const int close = *tag == '/';
    const char *name = tag + close;
    size_t size = 0;
    while (name + size < end && !strchr(" \t\r\n/>", name[size]))
        size++;

#define COUNT(field) do { if (!close) p->field++; else if (p->field) p->field--; } while (0)
    if (Is(name, size, "strong b"))
    {
        COUNT(Bold);
        Buf_Str(p->Out, p->Bold ? "\\b " : "\\b0 ");
    }
    else if (Is(name, size, "em i"))
    {
        COUNT(Italic);
        Buf_Str(p->Out, p->Italic ? "\\i " : "\\i0 ");
    }
    else if (Is(name, size, "pre"))
    {
        NewParagraph(p);
        COUNT(Pre);
        Style(p);
    }
    else if (Is(name, size, "code"))
    {
        COUNT(Code);
        if (!p->Pre)
        {
            if (p->Space)
                Buf_Add(p->Out, " ", 1);
            p->Space = 0;
            Buf_Str(p->Out, p->Code ? "\\f1\\fs18 " : "\\f0\\fs20 ");
        }
    }
    else if (Is(name, size, "h1 h2 h3 h4 h5 h6 summary"))
    {
        NewParagraph(p);
        COUNT(Bold);
        Style(p);
    }
    else if (Is(name, size, "blockquote"))
    {
        NewParagraph(p);
        COUNT(Quote);
        Style(p);
    }
    else if (Is(name, size, "ul ol"))
    {
        NewParagraph(p);
        COUNT(List);
        if (!close && p->List <= LISTS)
            p->Number[p->List - 1] = *name == 'o';
        Style(p);
    }
    else if (Is(name, size, "li"))
    {
        NewParagraph(p);
        if (!close)
        {
            const int list = p->List > LISTS ? LISTS : p->List;
            char mark[24] = "\\bullet  ";
            if (list && p->Number[list - 1])
                sprintf(mark, "%d. ", p->Number[list - 1]++);
            Buf_Str(p->Out, mark);
        }
    }
    else if (Is(name, size, "br"))
    {
        Buf_Str(p->Out, "\\line ");
        p->Space = 0;
    }
    else if (Is(name, size, "hr"))
    {
        NewParagraph(p);
        SayAll(p, "\xE2\x80\x94 \xE2\x80\x94 \xE2\x80\x94");
        NewParagraph(p);
    }
    else if (Is(name, size, "p div table tr details section"))
        NewParagraph(p);
    else if (Is(name, size, "td th"))
    {
        if (close)
            Buf_Str(p->Out, "\\tab ");
    }
    else if (Is(name, size, "a"))
    {
        if (!close)
        {
            Attribute(tag, end, "href", link);
            if (p->Space)
                Buf_Add(p->Out, " ", 1);
            p->Space = 0;
            *linkFrom = p->Out->Size;
        }
        else if (link->Size)
        {
            /* Where a link leads always stands beside it: nobody gets sent somewhere else by a nice name */
            TEXTBUF shown = { 0 };
            Rtf_Text(&shown, link->Data);
            if (IsWeb(link->Data) && !shown.Failed && shown.Data && !p->Out->Failed && *linkFrom <= p->Out->Size &&
                strcmp(p->Out->Data + *linkFrom, shown.Data))
            {
                SayAll(p, " ( ");
                Buf_Add(p->Out, " ", 1);
                p->Space = 0;
                SayAll(p, link->Data);
                SayAll(p, " )");
            }
            free(shown.Data);
            link->Size = 0;
        }
    }
    else if (Is(name, size, "img") && !close)
    {
        const int emoji = Attribute(tag, end, "class", value) && strstr(value->Data, "emoji");
        if (emoji)
        {
            const char *at = tag;
            /* the picture's other text is the letter itself */
            while (at < end && strncmp(at, "alt=\"", 5))
                at++;
            for (at += 5; at < end && *at != '"'; )
            {
                unsigned c;
                at = Letter(at, &c);
                Say(p, c);
            }
        }
        else if (Attribute(tag, end, "src", value) && IsWeb(value->Data))
        {
            SayAll(p, "[Picture: ");
            Buf_Add(p->Out, " ", 1);
            p->Space = 0;
            SayAll(p, value->Data);
            SayAll(p, " ]");
        }
    }
#undef COUNT
}

void Rtf_Post(TEXTBUF *out, const char *html)
{
    POST post = { 0 };
    TEXTBUF link = { 0 }, value = { 0 };
    size_t linkFrom = 0;

    post.Out = out;
    post.Empty = 1;
    Style(&post);
    while (*html)
    {
        unsigned c;
        if (*html == '<' && (html[1] == '/' || html[1] == '!' || (html[1] >= 'a' && html[1] <= 'z') || (html[1] >= 'A' && html[1] <= 'Z')))
        {
            const char *tag = ++html;
            char quote = 0;
            static const char *const silent[] = { "script", "style", "iframe", "noscript", "template", "svg" };
            size_t i;
            if (!strncmp(html, "!--", 3))
            {
                const char *end = strstr(html, "-->");
                html = end ? end + 3 : html + strlen(html);
                continue;
            }
            for (; *html && (quote || *html != '>'); html++)
            {
                if (quote ? *html == quote : *html == '"' || *html == '\'')
                    quote = quote ? 0 : *html;
            }
            Tag(&post, tag, html, &link, &value, &linkFrom);
            if (*html)
                html++;
            for (i = 0; i < sizeof(silent) / sizeof(*silent); i++)
            {
                const size_t size = strlen(silent[i]);
                if (!strncmp(tag, silent[i], size) && strchr(" \t\r\n/>", tag[size]))
                {
                    /* nothing in between is for reading */
                    while (*html && !(html[0] == '<' && html[1] == '/' && !strncmp(html + 2, silent[i], size)))
                        html++;
                }
            }
            continue;
        }
        if (*html == '&')
            html = Entity(html, &c);
        else
            html = Letter(html, &c);
        Say(&post, c);
    }
    if (!post.Empty || !post.Any)
        Buf_Str(out, "\\par\r\n");
    Buf_Str(out, "\\pard\\plain ");
    free(link.Data);
    free(value.Data);
}
