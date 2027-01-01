/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What pawguard.exe and pawsign.exe say to each other
 *
 * The same conversation as with the scanner engines, see ../engines/engine.h. What lies in the
 * memory is a SIGN_ASK and then the signature. The answer is PG_ENGINE_CLEAN with an index into
 * SignMakers in Level, or PG_ENGINE_BAD for "nobody we know".
 */

#pragma once

#define SIGN_MAGIC      0x31475350  /* PSG1 */
#define SIGN_MAX        (4u * 1024 * 1024)

typedef struct _SIGN_ASK
{
    unsigned int Magic;
    unsigned int Size;              /* of the signature (a PKCS #7 message) that comes after this */
    unsigned char Sha1[20];         /* the fingerprints that the signature has to speak of, */
    unsigned char Sha256[32];       /* as Authenticode counts them */
} SIGN_ASK;

typedef struct _SIGN_MAKER_NAME
{
    const char *Organization;       /* exactly as in their certificates */
    const char *Country;
    const char *Name;               /* for people */
} SIGN_MAKER_NAME;

/* Only names that were read off real files of theirs. New ones go to the end. */
static const SIGN_MAKER_NAME SignMakers[] =
{
    { "Valve Corp.", "US", "Valve" },
    { "Valve", "US", "Valve" },
    { "Epic Games Inc.", "US", "Epic Games" },
    { "NVIDIA Corporation", "US", "NVIDIA" },
    { "Nvidia Corporation", "US", "NVIDIA" },
    { "Mozilla Corporation", "US", "Mozilla" },
    { "Discord Inc.", "US", "Discord" },
    { "Brave Software, Inc.", "US", "Brave" },
    { "Google LLC", "US", "Google" },
    { "Blizzard Entertainment, Inc.", "US", "Blizzard" },
    { "Spotify AB", "SE", "Spotify" },
    { "Opera Norway AS", "NO", "Opera" },
    { "Simon Tatham", "GB", "Simon Tatham" },
    { "Notepad++", "FR", "Notepad++" },
    { "VideoLAN", "FR", "VideoLAN" },
    { "GOG  sp. z o.o", "PL", "GOG" },
};

#define SIGN_MAKERS     (sizeof(SignMakers) / sizeof(SignMakers[0]))

/* sign.c. Now: seconds since 1970. Returns an index into SignMakers, or -1 */
int SignFindMaker(const SIGN_ASK *Ask, const unsigned char *Message, long long Now);
