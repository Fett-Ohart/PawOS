/*
 * PROJECT:     Test this PC
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keeps names, addresses and serial numbers out of the file
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Plain C without Windows, so that tests/hidetest.c runs on any PC.
 */

#include <ctype.h>
#include <string.h>
#include "hide.h"

#define HIDDEN "(hidden)"

static char g_Names[4][64];
static int g_NameCount;

static int Lower(char c) { return tolower((unsigned char)c); }
static int Hex(char c) { return isxdigit((unsigned char)c) != 0; }
static int Word(char c) { return isalnum((unsigned char)c) || c == '_' || (c & 0x80); }

static int
Starts(const char *Text, const char *With)
{
    while (*With)
    {
        if (Lower(*Text++) != Lower(*With++))
            return 0;
    }
    return 1;
}

static const char *
Find(const char *Text, const char *What)
{
    for (; *Text; ++Text)
    {
        if (Starts(Text, What))
            return Text;
    }
    return NULL;
}

/* Puts "(hidden)" over the letters from Start to End and returns the place behind it */
static char *
Cover(char *Line, size_t Size, char *Start, char *End)
{
    size_t Rest = strlen(End) + 1, Before = Start - Line, New = strlen(HIDDEN);

    if (Before + New + 1 > Size)
    {
        *Start = 0;
        return Start;
    }
    if (Before + New + Rest > Size)
    {
        Rest = Size - Before - New;
        End[Rest - 1] = 0;
    }
    memmove(Start + New, End, Rest);
    memcpy(Start, HIDDEN, New);
    return Start + New;
}

void
HideName(const char *Name)
{
    static const char *const Usual[] =
        { "administrator", "pawos", "reactos", "system", "user", "default", "public", "live", "livecd" };
    size_t i;

    /* Names that every PawOS has tell nothing, and hiding them would hide half the start log */
    for (i = 0; i < sizeof(Usual) / sizeof(Usual[0]); ++i)
    {
        if (Starts(Name, Usual[i]) && strlen(Name) == strlen(Usual[i]))
            return;
    }
    if (strlen(Name) < 2 || strlen(Name) >= sizeof(g_Names[0]) || g_NameCount >= 4)
        return;
    strcpy(g_Names[g_NameCount++], Name);
}

/* "192.168.1.20", but not "10.0.19041.1": every part of an address is 255 at most */
static char *
AddressV4(char *p)
{
    int Part, Digits, Value;

    for (Part = 0; Part < 4; ++Part)
    {
        for (Digits = Value = 0; isdigit((unsigned char)*p) && Digits < 4; ++Digits)
            Value = Value * 10 + *p++ - '0';
        if (!Digits || Value > 255 || (Part < 3 && *p++ != '.'))
            return NULL;
    }
    return Word(*p) || (*p == '.' && isdigit((unsigned char)p[1])) ? NULL : p;
}

/* 00-11-22-33-44-55 or with colons */
static char *
AddressMac(char *p)
{
    char Between = p[0] && p[1] ? p[2] : 0;
    int i;

    if (Between != '-' && Between != ':')
        return NULL;
    for (i = 0; i < 6; ++i)
    {
        if (!Hex(p[0]) || !Hex(p[1]))
            return NULL;
        p += 2;
        if (i < 5 && *p++ != Between)
            return NULL;
    }
    return Word(*p) || *p == Between ? NULL : p;
}

/* fe80::1234:5678, at least three colons */
static char *
AddressV6(char *p)
{
    int Colons = 0, Digits = 0;

    for (; Hex(*p) || *p == ':'; ++p)
    {
        if (*p == ':')
            Colons++, Digits = 0;
        else if (++Digits > 4)
            return NULL;
    }
    return Colons >= 3 && !Word(*p) ? p : NULL;
}

/* A Bluetooth gadget's address: exactly twelve digits behind one of the signs that IDs are glued with */
static char *
AddressGlued(char *p)
{
    int i;

    for (i = 0; i < 12; ++i)
    {
        if (!Hex(p[i]))
            return NULL;
    }
    return Word(p[12]) && p[12] != '_' ? NULL : p + 12;
}

/* USB\VID_1234&PID_5678\SERIAL and usb#vid_1234&pid_5678#serial#{...}. PawOS makes up a number
 * with "&" in it for gadgets that have no serial number, that one may stay. */
static void
HideInstance(char *Line, size_t Size, const char *Bus, int Always)
{
    char *p = Line, *Start, *End;

    while ((p = (char *)Find(p, Bus)) != NULL)
    {
        p += strlen(Bus);
        if (*p != '\\' && *p != '#')
            continue;
        for (Start = p + 1; *Start && !strchr("\\# \t\"", *Start); ++Start)
            ;
        if (*Start != '\\' && *Start != '#')
            continue;
        Start++;
        for (End = Start; *End && !strchr("\\# \t\",;)'", *End); ++End)
            ;
        if (End > Start && (Always || !memchr(Start, '&', End - Start)))
            p = Cover(Line, Size, Start, End);
    }
}

/* "Serial number: 12345", "ssid=Home": everything behind the sign goes */
static void
HideBehind(char *Line, size_t Size, const char *What)
{
    char *p = Line, *Sign;

    while ((p = (char *)Find(p, What)) != NULL)
    {
        Sign = p += strlen(What);
        while (*Sign && (Word(*Sign) || *Sign == ' ' || *Sign == '"') && Sign - p < 12)
            Sign++;
        if (*Sign != ':' && *Sign != '=')
            continue;
        for (++Sign; *Sign == ' '; ++Sign)
            ;
        if (*Sign && *Sign != '\r' && *Sign != '\n')
        {
            for (p = Sign; *p && *p != '\r' && *p != '\n'; ++p)
                ;
            Cover(Line, Size, Sign, p);
        }
        return;
    }
}

/* Whatever lies in somebody's own folder is nobody's business, the names of the files too */
static void
HideFolder(char *Line, size_t Size, const char *Folder)
{
    char *p = Line, *End;

    while ((p = (char *)Find(p, Folder)) != NULL)
    {
        p += strlen(Folder);
        if (*p != '\\' && *p != '/')
            continue;
        for (End = ++p; *End && !strchr("\"'<>|,;)\r\n", *End); ++End)
            ;
        if (End > p)
            p = Cover(Line, Size, p, End);
    }
}

void
HideLine(char *Line, size_t Size)
{
    char *p, *End, *Start;
    int i;

    HideFolder(Line, Size, "\\Users");
    HideFolder(Line, Size, "\\Documents and Settings");
    HideFolder(Line, Size, "\\Profiles");

    HideInstance(Line, Size, "USB", 0);
    HideInstance(Line, Size, "USBSTOR", 1);
    HideInstance(Line, Size, "BTHENUM", 1);
    HideInstance(Line, Size, "WPDBUSENUM", 1);

    HideBehind(Line, Size, "serial");
    HideBehind(Line, Size, "ssid");
    HideBehind(Line, Size, "passw");
    HideBehind(Line, Size, "passphrase");
    HideBehind(Line, Size, "psk");
    HideBehind(Line, Size, "productid");
    HideBehind(Line, Size, "product id");
    HideBehind(Line, Size, "productkey");
    HideBehind(Line, Size, "product key");

    for (p = Line; *p; )
    {
        if (p == Line || !Word(p[-1]))
        {
            End = NULL;
            if (isdigit((unsigned char)*p) && (p == Line || p[-1] != '.'))
                End = AddressV4(p);
            if (!End && Hex(*p))
                End = AddressMac(p);
            if (!End && (Hex(*p) || *p == ':'))
                End = AddressV6(p);

            /* 0.0.0.0 and 127.0.0.1 are the same on every PC */
            if (End && (Starts(p, "0.0.0.0") || Starts(p, "127.")))
                End = NULL;
            for (i = 0; !End && i < g_NameCount; ++i)
            {
                if (Starts(p, g_Names[i]) && !Word(p[strlen(g_Names[i])]))
                    End = p + strlen(g_Names[i]);
            }
            if (End)
            {
                p = Cover(Line, Size, p, End);
                continue;
            }
        }
        if (p > Line && strchr("&_\\#", p[-1]) && (End = AddressGlued(p)) != NULL)
        {
            p = Cover(Line, Size, p, End);
            continue;
        }
        /* somebody@somewhere.com */
        if (*p == '@' && p > Line && Word(p[-1]) && Word(p[1]))
        {
            for (Start = p; Start > Line && (Word(Start[-1]) || strchr(".+-", Start[-1])); --Start)
                ;
            for (End = p + 1; *End && (Word(*End) || strchr(".-", *End)); ++End)
                ;
            if (memchr(p, '.', End - p))
            {
                p = Cover(Line, Size, Start, End);
                continue;
            }
        }
        ++p;
    }
}
