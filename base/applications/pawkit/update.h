/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads media/pawos/update/latest.txt. It comes from the internet, so nothing in it is trusted
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * No Windows functions in here, so tests/update_test.cpp can run on any computer.
 */

#pragma once

#include <string.h>

#define UPDATE_MAX_FILE     (16 * 1024)
#define UPDATE_HOME         "https://github.com/Fett-Ohart/PawOS"

struct CLatest
{
    char Version[24], Page[200];
    int Year, Month, Day;           /* 0 if not said */
    char News[UPDATE_MAX_FILE + 1];
};

/* Numbers with dots, up to four of them */
static inline bool ReadVersion(const char *text, unsigned parts[4])
{
    int count = 0;
    parts[0] = parts[1] = parts[2] = parts[3] = 0;
    for (;;)
    {
        int digits = 0;
        while (*text >= '0' && *text <= '9')
        {
            if (++digits > 6)
                return false;
            parts[count] = parts[count] * 10 + (*text++ - '0');
        }
        if (!digits)
            return false;
        count++;
        if (!*text)
            return true;
        if (*text++ != '.' || count == 4)
            return false;
    }
}

/* 0.10 is newer than 0.9 */
static inline bool IsNewer(const char *version, const char *than)
{
    unsigned a[4], b[4];
    if (!ReadVersion(version, a) || !ReadVersion(than, b))
        return false;
    for (int i = 0; i < 4; i++)
    {
        if (a[i] != b[i])
            return a[i] > b[i];
    }
    return false;
}

/* Only pages of our own project, and only letters that belong into an address */
static inline bool IsOurPage(const char *page)
{
    size_t home = strlen(UPDATE_HOME);
    if (strncmp(page, UPDATE_HOME, home) || (page[home] && page[home] != '/'))
        return false;
    for (const char *p = page; *p; p++)
    {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/:.-_", *p)))
            return false;
    }
    return !strstr(page, "..");
}

static inline int ReadNumber(const char *&p, int digits)
{
    int value = 0;
    for (; digits; digits--, p++)
    {
        if (*p < '0' || *p > '9')
            return 0;
        value = value * 10 + (*p - '0');
    }
    return value;
}

/* FALSE: this isn't our file */
static inline bool ReadLatest(const char *data, size_t size, CLatest *latest)
{
    memset(latest, 0, sizeof(*latest));
    strcpy(latest->Page, UPDATE_HOME);
    if (size > UPDATE_MAX_FILE || memchr(data, 0, size))
        return false;
    const char *end = data + size;
    if (size >= 3 && !memcmp(data, "\xEF\xBB\xBF", 3))
        data += 3;

    while (data < end)
    {
        char line[256];
        size_t length = 0;
        const char *next = data;
        while (next < end && *next != '\n')
            next++;
        for (const char *p = data; p < next && length < sizeof(line) - 1; p++)
            line[length++] = *p;
        while (length && (line[length - 1] == '\r' || line[length - 1] == ' '))
            length--;
        line[length] = 0;
        data = next < end ? next + 1 : end;
        if (!length)
            break;                  /* from here on it is the news */

        char *value = strchr(line, ':');
        if (!value)
            continue;
        *value++ = 0;
        while (*value == ' ')
            value++;
        if (!strcmp(line, "Version") && strlen(value) < sizeof(latest->Version))
            strcpy(latest->Version, value);
        else if (!strcmp(line, "Page") && strlen(value) < sizeof(latest->Page) && IsOurPage(value))
            strcpy(latest->Page, value);
        else if (!strcmp(line, "Date") && strlen(value) == 10 && value[4] == '-' && value[7] == '-')
        {
            const char *p = value;
            latest->Year = ReadNumber(p, 4);
            p = value + 5;
            latest->Month = ReadNumber(p, 2);
            p = value + 8;
            latest->Day = ReadNumber(p, 2);
        }
    }

    /* the news: every other sign that isn't a letter or a new line goes */
    size_t length = 0;
    for (; data < end; data++)
    {
        unsigned char c = (unsigned char)*data;
        if ((c >= 32 && c != 127) || c == '\n')
            latest->News[length++] = c;
    }
    while (length && (latest->News[length - 1] == '\n' || latest->News[length - 1] == ' '))
        length--;
    latest->News[length] = 0;

    unsigned parts[4];
    return ReadVersion(latest->Version, parts);
}
