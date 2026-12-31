#pragma once

/* Weekly: 1 if the user wants PawOS to look once a week. Asked: when it last did, in hours. Remind: not before that hour,
 * because the user said "next week" */
#define UPDATE_KEY      L"Software\\Rune Paw\\PawOS\\Updates"
#define UPDATE_HOURS    (7 * 24)

static inline DWORD Update_Hour()
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return (DWORD)((((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime) / 36000000000ULL);
}

static inline BOOL Update_IsWeekly()
{
    DWORD value = 0, cb = sizeof(value);
    return !SHGetValueW(HKEY_CURRENT_USER, UPDATE_KEY, L"Weekly", NULL, &value, &cb) && value == 1;
}
