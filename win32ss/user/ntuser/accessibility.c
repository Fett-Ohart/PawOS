/*
 * PROJECT:     PawOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     StickyKeys, FilterKeys, ToggleKeys, MouseKeys and SoundSentry
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Written from the public description of the STICKYKEYS, FILTERKEYS, TOGGLEKEYS,
 * MOUSEKEYS, SOUNDSENTRY and ACCESSTIMEOUT structures.
 *
 * Every key of a real keyboard passes through here on its way to
 * UserSendKeyboardInput(), in this order:
 *   shortcuts (five times Shift, ...) -> FilterKeys -> MouseKeys -> StickyKeys
 * Input made by programs (SendInput) does not. Everything runs under the user lock,
 * the waiting parts in AccessProcessTimers() of the raw input thread.
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserKbd);

typedef struct _ACCESS_KEY
{
    KEYBDINPUT Input;
    WORD wScan;     /* With the 0xE000 or 0xE100 prefix */
} ACCESS_KEY, *PACCESS_KEY;

/* A key is known by its virtual key and if it is an extended one */
#define KEY_ID(pInput) \
    (((pInput)->wVk & 0xFF) | (((pInput)->dwFlags & KEYEVENTF_EXTENDEDKEY) ? 0x100 : 0))

typedef struct _KEY_SET
{
    ULONG Bits[512 / 32];
} KEY_SET;

#define SET_HAS(Set, Id)    (!!((Set).Bits[(Id) / 32] & (1UL << ((Id) % 32))))
#define SET_ADD(Set, Id)    ((Set).Bits[(Id) / 32] |= (1UL << ((Id) % 32)))
#define SET_REMOVE(Set, Id) ((Set).Bits[(Id) / 32] &= ~(1UL << ((Id) % 32)))

/* Is the moment Due (a tick count) reached? Works across the overflow of the counter */
#define IS_DUE(Now, Due) ((LONG)((Now) - (Due)) >= 0)

static KEY_SET gHeldKeys;       /* Down on the real keyboard */
static KEY_SET gSwallowedKeys;  /* Down, but nobody heard of it: drop the release as well */

/* Shortcuts */
#define SHIFT_PRESSES       5
#define HOLD_RSHIFT_MSEC    8000
#define HOLD_NUMLOCK_MSEC   5000
static UINT gcShiftPresses;
static WORD gwHoldVk;
static DWORD gdwHoldDue;

/* FilterKeys */
static BOOL gbPendingKey, gbRepeatKey;
static ACCESS_KEY gPendingKey, gRepeatKey;
static DWORD gdwPendingDue, gdwRepeatDue;
static INT giLastReleased = -1;
static DWORD gdwLastReleased;

/* MouseKeys */
#define MOUSE_STEP_MSEC     20
#define MOUSE_SLOW_SPEED    20  /* Pixels per second */
static KEY_SET gMouseKeys;      /* Down and used for the mouse */
static INT giMoveKey = -1;
static LONG glMoveX, glMoveY, glMoveRest;
static DWORD gdwMoveStart, gdwMoveLast;
#define MKF_RUNTIME (MKF_LEFTBUTTONDOWN | MKF_RIGHTBUTTONDOWN | \
                     MKF_LEFTBUTTONSEL | MKF_RIGHTBUTTONSEL | MKF_MOUSEMODE)

/* StickyKeys, one bit for each of these */
static const struct
{
    WORD wVk;
    DWORD Latched;
    DWORD Locked;
} gModifiers[] =
{
    { VK_LSHIFT,   SKF_LSHIFTLATCHED, SKF_LSHIFTLOCKED },
    { VK_RSHIFT,   SKF_RSHIFTLATCHED, SKF_RSHIFTLOCKED },
    { VK_LCONTROL, SKF_LCTLLATCHED,   SKF_LCTLLOCKED   },
    { VK_RCONTROL, SKF_RCTLLATCHED,   SKF_RCTLLOCKED   },
    { VK_LMENU,    SKF_LALTLATCHED,   SKF_LALTLOCKED   },
    { VK_RMENU,    SKF_RALTLATCHED,   SKF_RALTLOCKED   },
    { VK_LWIN,     SKF_LWINLATCHED,   SKF_LWINLOCKED   },
    { VK_RWIN,     SKF_RWINLATCHED,   SKF_RWINLOCKED   },
};
#define SKF_RUNTIME 0xFFFF0000
static KEYBDINPUT gModifierInput[RTL_NUMBER_OF(gModifiers)];
static UCHAR gfModHeld;     /* Down on the real keyboard since StickyKeys saw it */
static UCHAR gfModUsed;     /* Held together with another key, so it doesn't stick */
static UCHAR gfModLatched;  /* Stays down for one key */
static UCHAR gfModLocked;   /* Stays down until pressed again */
static INT giLatchUser = -1;/* The key that uses up the latched ones, still down */

/* Idle time */
static DWORD gdwTimeoutCheck;

/* SoundSentry */
#define SENTRY_FLASH_MSEC   200
#define SENTRY_PAUSE_MSEC   600
static BOOL gbFlashing;
static HWND ghwndFlash;
static RECTL grcFlash;
static DWORD gdwFlashEnd, gdwLastFlash;

static VOID AccessTurn(_In_ UINT uFeature, _In_ BOOL bOn);

/* HELPERS *******************************************************************/

static VOID
AccessNotify(_In_ LPARAM lParam)
{
    /* Winlogon plays the sounds and starts the questions, on the right desktop */
    if (hwndSAS)
        UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_ACCESSNOTIFY, lParam);
}

static VOID
AccessSound(_In_ UINT uSound)
{
    AccessNotify(ACCESSNOTIFY_SOUND | uSound);
}

static VOID
AccessShellNotify(_In_ UINT uFeature)
{
    co_IntShellHookNotify(HSHELL_ACCESSIBILITYSTATE, uFeature, 0);
}

static INT
AccessModifierIndex(_In_ WORD wVk)
{
    INT i;

    for (i = 0; i < RTL_NUMBER_OF(gModifiers); i++)
    {
        if (gModifiers[i].wVk == wVk)
            return i;
    }
    return -1;
}

/* Some layouts give the keys without left and right */
static WORD
AccessFixVk(_In_ const ACCESS_KEY *pKey)
{
    BOOL bExt = !!(pKey->Input.dwFlags & KEYEVENTF_EXTENDEDKEY);

    switch (pKey->Input.wVk)
    {
        case VK_SHIFT:
            return ((pKey->wScan & 0x7F) == 0x36) ? VK_RSHIFT : VK_LSHIFT;
        case VK_CONTROL:
            return bExt ? VK_RCONTROL : VK_LCONTROL;
        case VK_MENU:
            return bExt ? VK_RMENU : VK_LMENU;
    }
    return pKey->Input.wVk;
}

/* MOUSEKEYS *****************************************************************/

static BOOL
AccessMouseMode(VOID)
{
    BOOL bNumLock = !!IS_KEY_LOCKED(gafAsyncKeyState, VK_NUMLOCK);

    return (gspv.mousekeys.dwFlags & MKF_MOUSEKEYSON) &&
           bNumLock == !!(gspv.mousekeys.dwFlags & MKF_REPLACENUMBERS);
}

/* Shows the state in the flags, from where the icon beside the clock takes it */
static VOID
AccessUpdateMouseState(_In_ BOOL bForce)
{
    static DWORD dwShown = 0;
    DWORD dwFlags = gspv.mousekeys.dwFlags;

    if (AccessMouseMode())
        dwFlags |= MKF_MOUSEMODE;
    else
        dwFlags &= ~MKF_MOUSEMODE;

    if (!(dwFlags & (MKF_LEFTBUTTONSEL | MKF_RIGHTBUTTONSEL)))
        dwFlags |= MKF_LEFTBUTTONSEL;

    gspv.mousekeys.dwFlags = dwFlags;
    if (bForce || dwFlags != dwShown)
    {
        dwShown = dwFlags;
        AccessShellNotify(ACCESS_MOUSEKEYS);
    }
}

static VOID
AccessSendMouse(_In_ DWORD dwFlags, _In_ LONG dx, _In_ LONG dy)
{
    MOUSEINPUT Input = { 0 };

    Input.dx = dx;
    Input.dy = dy;
    Input.dwFlags = dwFlags;
    UserSendMouseInput(&Input, FALSE);
}

static VOID
AccessMouseButtons(_In_ BOOL bDown)
{
    DWORD dwFlags = gspv.mousekeys.dwFlags;

    if (bDown)
    {
        if ((dwFlags & MKF_LEFTBUTTONSEL) && !(dwFlags & MKF_LEFTBUTTONDOWN))
        {
            gspv.mousekeys.dwFlags |= MKF_LEFTBUTTONDOWN;
            AccessSendMouse(MOUSEEVENTF_LEFTDOWN, 0, 0);
        }
        if ((dwFlags & MKF_RIGHTBUTTONSEL) && !(dwFlags & MKF_RIGHTBUTTONDOWN))
        {
            gspv.mousekeys.dwFlags |= MKF_RIGHTBUTTONDOWN;
            AccessSendMouse(MOUSEEVENTF_RIGHTDOWN, 0, 0);
        }
        AccessMouseButtonEvent(TRUE, FALSE);
    }
    else
    {
        if (dwFlags & MKF_LEFTBUTTONDOWN)
        {
            gspv.mousekeys.dwFlags &= ~MKF_LEFTBUTTONDOWN;
            AccessSendMouse(MOUSEEVENTF_LEFTUP, 0, 0);
        }
        if (dwFlags & MKF_RIGHTBUTTONDOWN)
        {
            gspv.mousekeys.dwFlags &= ~MKF_RIGHTBUTTONDOWN;
            AccessSendMouse(MOUSEEVENTF_RIGHTUP, 0, 0);
        }
        AccessMouseButtonEvent(FALSE, TRUE);
    }
}

static VOID
AccessMouseClick(VOID)
{
    /* A button that is held down is only let go */
    if (!(gspv.mousekeys.dwFlags & (MKF_LEFTBUTTONDOWN | MKF_RIGHTBUTTONDOWN)))
        AccessMouseButtons(TRUE);
    AccessMouseButtons(FALSE);
}

static VOID
AccessMouseSelect(_In_ DWORD dwButtons)
{
    gspv.mousekeys.dwFlags &= ~(MKF_LEFTBUTTONSEL | MKF_RIGHTBUTTONSEL);
    gspv.mousekeys.dwFlags |= dwButtons;
}

/* Returns TRUE if the key was one for the mouse */
static BOOL
AccessMouseKey(_In_ const ACCESS_KEY *pKey, _In_ BOOL bRepeat)
{
    INT iKey = KEY_ID(&pKey->Input);
    LONG x = 0, y = 0;

    if (pKey->Input.dwFlags & KEYEVENTF_KEYUP)
    {
        if (!SET_HAS(gMouseKeys, iKey))
            return FALSE;
        SET_REMOVE(gMouseKeys, iKey);
        if (giMoveKey == iKey)
            giMoveKey = -1;
        return TRUE;
    }

    if (SET_HAS(gMouseKeys, iKey) && bRepeat)
        return TRUE;

    /* Alt and the numeric keypad still make special characters */
    if (!AccessMouseMode() || IS_KEY_DOWN(gafAsyncKeyState, VK_MENU))
        return FALSE;

    switch (pKey->wScan)
    {
        case 0x47: x = -1; y = -1; break;   /* 7 */
        case 0x48:         y = -1; break;   /* 8 */
        case 0x49: x =  1; y = -1; break;   /* 9 */
        case 0x4B: x = -1;         break;   /* 4 */
        case 0x4D: x =  1;         break;   /* 6 */
        case 0x4F: x = -1; y =  1; break;   /* 1 */
        case 0x50:         y =  1; break;   /* 2 */
        case 0x51: x =  1; y =  1; break;   /* 3 */

        case 0x4C:                          /* 5: click */
            AccessMouseClick();
            break;
        case 0x4E:                          /* +: double-click */
            AccessMouseClick();
            AccessMouseClick();
            break;
        case 0x52:                          /* 0: hold the button down */
            AccessMouseButtons(TRUE);
            break;
        case 0x53:                          /* .: let it go */
            AccessMouseButtons(FALSE);
            break;
        case 0xE035:                        /* /: left button */
            AccessMouseSelect(MKF_LEFTBUTTONSEL);
            break;
        case 0x4A:                          /* -: right button */
            AccessMouseSelect(MKF_RIGHTBUTTONSEL);
            break;
        case 0x37:                          /* *: both buttons */
            AccessMouseSelect(MKF_LEFTBUTTONSEL | MKF_RIGHTBUTTONSEL);
            break;

        default:
            return FALSE;
    }

    SET_ADD(gMouseKeys, iKey);
    if (x || y)
    {
        /* One pixel at once, the rest in AccessMoveMouse() */
        giMoveKey = iKey;
        glMoveX = x;
        glMoveY = y;
        glMoveRest = 0;
        gdwMoveStart = gdwMoveLast = EngGetTickCount32();
        AccessSendMouse(MOUSEEVENTF_MOVE, x, y);
    }
    AccessUpdateMouseState(FALSE);
    return TRUE;
}

static VOID
AccessMoveMouse(_In_ DWORD dwNow)
{
    DWORD dwPassed = dwNow - gdwMoveLast;
    LONG lSpeed, lWay;
    ULONG ulRamp, ulHeld;

    if (dwPassed < MOUSE_STEP_MSEC)
        return;
    gdwMoveLast = dwNow;
    dwPassed = min(dwPassed, 100);

    /* iMaxSpeed is from the days of 640 pixels: with the usual 80, crossing the
     * screen takes about five seconds, whatever its size. */
    lSpeed = max(gspv.mousekeys.iMaxSpeed, 10) * UserGetSystemMetrics(SM_CXSCREEN) / 400;
    ulRamp = max(gspv.mousekeys.iTimeToMaxSpeed, 1);
    ulHeld = dwNow - gdwMoveStart;
    if (ulHeld < ulRamp)
        lSpeed = (LONG)((ULONGLONG)lSpeed * ulHeld / ulRamp);
    lSpeed = max(lSpeed, MOUSE_SLOW_SPEED);

    if (gspv.mousekeys.dwFlags & MKF_MODIFIERS)
    {
        if (IS_KEY_DOWN(gafAsyncKeyState, VK_SHIFT))
            lSpeed = MOUSE_SLOW_SPEED;
        else if (IS_KEY_DOWN(gafAsyncKeyState, VK_CONTROL))
            lSpeed *= max(gspv.mousekeys.iCtrlSpeed, 1);
    }

    glMoveRest += lSpeed * (LONG)dwPassed;
    lWay = glMoveRest / 1000;
    glMoveRest %= 1000;
    if (lWay)
        AccessSendMouse(MOUSEEVENTF_MOVE, glMoveX * lWay, glMoveY * lWay);
}

/* STICKYKEYS ****************************************************************/

static VOID
AccessUpdateStickyState(VOID)
{
    DWORD dwFlags = gspv.stickykeys.dwFlags & ~SKF_RUNTIME;
    INT i;

    for (i = 0; i < RTL_NUMBER_OF(gModifiers); i++)
    {
        if (gfModLatched & (1 << i))
            dwFlags |= gModifiers[i].Latched;
        if (gfModLocked & (1 << i))
            dwFlags |= gModifiers[i].Locked;
    }

    if (gspv.stickykeys.dwFlags != dwFlags)
    {
        gspv.stickykeys.dwFlags = dwFlags;
        AccessShellNotify(ACCESS_STICKYKEYS);
    }
}

static VOID
AccessReleaseModifiers(_In_ UCHAR fMask)
{
    KEYBDINPUT Input;
    INT i;

    giLatchUser = -1;
    for (i = 0; i < RTL_NUMBER_OF(gModifiers); i++)
    {
        UCHAR fBit = (UCHAR)(1 << i);

        if (!((gfModLatched | gfModLocked) & fMask & fBit))
            continue;

        gfModLatched &= ~fBit;
        gfModLocked &= ~fBit;

        /* A finger is still on it: the real release will come */
        if (gfModHeld & fBit)
            continue;

        Input = gModifierInput[i];
        Input.dwFlags |= KEYEVENTF_KEYUP;
        UserSendKeyboardInput(&Input, FALSE);
    }
    AccessUpdateStickyState();
}

static VOID
AccessStickyFeedback(_In_ UINT uSound)
{
    if (gspv.stickykeys.dwFlags & SKF_AUDIBLEFEEDBACK)
        AccessSound(uSound);
}

static VOID
AccessStickyKey(_In_ ACCESS_KEY *pKey, _In_ BOOL bRepeat)
{
    BOOL bUp = !!(pKey->Input.dwFlags & KEYEVENTF_KEYUP);
    INT iKey = KEY_ID(&pKey->Input);
    INT iMod = AccessModifierIndex(AccessFixVk(pKey));
    UCHAR fBit = (iMod >= 0) ? (UCHAR)(1 << iMod) : 0;
    BOOL bCanLock;

    if (!bUp && !bRepeat)
    {
        /* The key that used the latched ones is still down, but this is the next one */
        if (giLatchUser >= 0)
            AccessReleaseModifiers(gfModLatched);

        if (gfModHeld)
        {
            /* Somebody can press two keys at once */
            gfModUsed |= gfModHeld;
            if (gspv.stickykeys.dwFlags & SKF_TWOKEYSOFF)
            {
                AccessTurn(ACCESS_STICKYKEYS, FALSE);
                UserSendKeyboardInput(&pKey->Input, FALSE);
                return;
            }
        }
    }

    if (iMod < 0)
    {
        UserSendKeyboardInput(&pKey->Input, FALSE);
        if (!bUp && gfModLatched)
            giLatchUser = iKey;
        else if (bUp && giLatchUser == iKey)
            AccessReleaseModifiers(gfModLatched);
        return;
    }

    if (!bUp)
    {
        if (bRepeat)
            return;
        gfModHeld |= fBit;
        gfModUsed &= ~fBit;
        gModifierInput[iMod] = pKey->Input;
        if (!((gfModLatched | gfModLocked) & fBit))
            UserSendKeyboardInput(&pKey->Input, FALSE);
        return;
    }

    /* Was already down when StickyKeys came on */
    if (!(gfModHeld & fBit))
    {
        UserSendKeyboardInput(&pKey->Input, FALSE);
        return;
    }
    gfModHeld &= ~fBit;

    /* Locking the Windows key helps nobody. This way pressing it twice opens the Start menu */
    bCanLock = (gspv.stickykeys.dwFlags & SKF_TRISTATE) &&
               gModifiers[iMod].wVk != VK_LWIN && gModifiers[iMod].wVk != VK_RWIN;

    if (gfModUsed & fBit)
    {
        gfModUsed &= ~fBit;
        gfModLatched &= ~fBit;
        gfModLocked &= ~fBit;
        UserSendKeyboardInput(&pKey->Input, FALSE);
    }
    else if (gfModLocked & fBit)
    {
        gfModLocked &= ~fBit;
        UserSendKeyboardInput(&pKey->Input, FALSE);
        AccessStickyFeedback(ACCESS_SOUND_LOW);
    }
    else if (!(gfModLatched & fBit))
    {
        gfModLatched |= fBit;
        AccessStickyFeedback(ACCESS_SOUND_LATCH);
    }
    else
    {
        gfModLatched &= ~fBit;
        if (bCanLock)
        {
            gfModLocked |= fBit;
            AccessStickyFeedback(ACCESS_SOUND_HIGH);
        }
        else
        {
            UserSendKeyboardInput(&pKey->Input, FALSE);
            AccessStickyFeedback(ACCESS_SOUND_LOW);
        }
    }
    AccessUpdateStickyState();
}

/*
 * A button of the mouse was pressed or let go, also by MouseKeys
 */
VOID
AccessMouseButtonEvent(_In_ BOOL bDown, _In_ BOOL bUp)
{
    if (bDown)
    {
        gcShiftPresses = 0;
        gwHoldVk = 0;
        gfModUsed |= gfModHeld;
    }
    if (bUp && gfModLatched && giLatchUser < 0)
        AccessReleaseModifiers(gfModLatched);
}

/* THE WAY OF A KEY **********************************************************/

/* A key that FilterKeys let through */
static VOID
AccessAcceptedKey(_In_ ACCESS_KEY *pKey, _In_ BOOL bRepeat)
{
    WORD wVk = pKey->Input.wVk;

    if (AccessMouseKey(pKey, bRepeat))
        return;

    if (gspv.stickykeys.dwFlags & SKF_STICKYKEYSON)
        AccessStickyKey(pKey, bRepeat);
    else
        UserSendKeyboardInput(&pKey->Input, FALSE);

    if (bRepeat || (pKey->Input.dwFlags & KEYEVENTF_KEYUP))
        return;

    if ((gspv.togglekeys.dwFlags & TKF_TOGGLEKEYSON) &&
        (wVk == VK_CAPITAL || wVk == VK_NUMLOCK || wVk == VK_SCROLL))
    {
        AccessSound(IS_KEY_LOCKED(gafAsyncKeyState, wVk) ? ACCESS_SOUND_HIGH : ACCESS_SOUND_LOW);
    }

    if (wVk == VK_NUMLOCK && (gspv.mousekeys.dwFlags & MKF_MOUSEKEYSON))
        AccessUpdateMouseState(FALSE);
}

static VOID
AccessStartRepeat(_In_ const ACCESS_KEY *pKey, _In_ DWORD dwNow)
{
    gbRepeatKey = FALSE;
    if (gspv.filterkeys.iDelayMSec && AccessModifierIndex(AccessFixVk(pKey)) < 0)
    {
        gRepeatKey = *pKey;
        gdwRepeatDue = dwNow + gspv.filterkeys.iDelayMSec;
        gbRepeatKey = TRUE;
    }
}

/* Returns TRUE if the key may go on now */
static BOOL
AccessFilterKey(_In_ const ACCESS_KEY *pKey, _In_ BOOL bRepeat, _In_ DWORD dwNow)
{
    BOOL bUp = !!(pKey->Input.dwFlags & KEYEVENTF_KEYUP);
    INT iKey = KEY_ID(&pKey->Input);

    /* Ignore the same key if it comes again too soon */
    if (gspv.filterkeys.iBounceMSec)
    {
        if (bUp)
        {
            giLastReleased = iKey;
            gdwLastReleased = dwNow;
            return TRUE;
        }
        if (bRepeat)
            return TRUE;
        if (giLastReleased == iKey && dwNow - gdwLastReleased < gspv.filterkeys.iBounceMSec)
        {
            SET_ADD(gSwallowedKeys, iKey);
            return FALSE;
        }
        if (gspv.filterkeys.dwFlags & FKF_CLICKON)
            AccessSound(ACCESS_SOUND_CLICK);
        return TRUE;
    }

    /* Only take keys that are held for a while, and repeat them slowly */
    if (bUp)
    {
        if (gbRepeatKey && KEY_ID(&gRepeatKey.Input) == iKey)
            gbRepeatKey = FALSE;
        if (gbPendingKey && KEY_ID(&gPendingKey.Input) == iKey)
        {
            gbPendingKey = FALSE;
            return FALSE;
        }
        return TRUE;
    }

    /* The repeats of the keyboard are not wanted, AccessProcessTimers() makes its own */
    if (bRepeat)
        return FALSE;

    if (gspv.filterkeys.dwFlags & FKF_CLICKON)
        AccessSound(ACCESS_SOUND_CLICK);

    if (gbPendingKey)
    {
        SET_ADD(gSwallowedKeys, KEY_ID(&gPendingKey.Input));
        gbPendingKey = FALSE;
    }
    gbRepeatKey = FALSE;

    if (gspv.filterkeys.iWaitMSec)
    {
        gPendingKey = *pKey;
        gdwPendingDue = dwNow + gspv.filterkeys.iWaitMSec;
        gbPendingKey = TRUE;
        return FALSE;
    }

    AccessStartRepeat(pKey, dwNow);
    return TRUE;
}

/* Somebody used the shortcut of a feature */
static VOID
AccessShortcut(_In_ UINT uFeature)
{
    DWORD dwFlags;

    switch (uFeature)
    {
        case ACCESS_STICKYKEYS:
            dwFlags = gspv.stickykeys.dwFlags;
            break;
        case ACCESS_FILTERKEYS:
            dwFlags = gspv.filterkeys.dwFlags;
            break;
        case ACCESS_MOUSEKEYS:
            dwFlags = gspv.mousekeys.dwFlags;
            break;
        case ACCESS_TOGGLEKEYS:
            dwFlags = gspv.togglekeys.dwFlags;
            break;
        case ACCESS_HIGHCONTRAST:
            dwFlags = gspv.highcontrast.dwFlags;
            break;
        default:
            return;
    }

    /* The flags have the same values in all the structures */
    C_ASSERT(SKF_STICKYKEYSON == 1 && FKF_FILTERKEYSON == 1 && MKF_MOUSEKEYSON == 1 &&
             TKF_TOGGLEKEYSON == 1 && HCF_HIGHCONTRASTON == 1);
    C_ASSERT(FKF_CONFIRMHOTKEY == SKF_CONFIRMHOTKEY && MKF_CONFIRMHOTKEY == SKF_CONFIRMHOTKEY &&
             TKF_CONFIRMHOTKEY == SKF_CONFIRMHOTKEY && HCF_CONFIRMHOTKEY == SKF_CONFIRMHOTKEY);
    C_ASSERT(FKF_HOTKEYSOUND == SKF_HOTKEYSOUND && MKF_HOTKEYSOUND == SKF_HOTKEYSOUND &&
             TKF_HOTKEYSOUND == SKF_HOTKEYSOUND && HCF_HOTKEYSOUND == SKF_HOTKEYSOUND);

    if (dwFlags & SKF_HOTKEYSOUND)
        AccessSound((dwFlags & SKF_STICKYKEYSON) ? ACCESS_SOUND_OFF : ACCESS_SOUND_ON);

    if (!(dwFlags & SKF_STICKYKEYSON) && (dwFlags & SKF_CONFIRMHOTKEY))
        AccessNotify(ACCESSNOTIFY_ASK | uFeature);
    else
        AccessTurn(uFeature, !(dwFlags & SKF_STICKYKEYSON));
}

/*
 * Every key of a real keyboard. wScan is with its 0xE000 or 0xE100 prefix.
 */
VOID
AccessKeyboardInput(_In_ const KEYBDINPUT *pInput, _In_ WORD wScan)
{
    ACCESS_KEY Key;
    DWORD dwNow = EngGetTickCount32();
    BOOL bUp = !!(pInput->dwFlags & KEYEVENTF_KEYUP);
    INT iKey = KEY_ID(pInput);
    BOOL bRepeat, bShift, bSticky = FALSE;
    WORD wVk;

    Key.Input = *pInput;
    Key.wScan = wScan;
    wVk = AccessFixVk(&Key);

    bRepeat = !bUp && SET_HAS(gHeldKeys, iKey);
    if (bUp)
        SET_REMOVE(gHeldKeys, iKey);
    else
        SET_ADD(gHeldKeys, iKey);

    if (!bRepeat)
    {
        /* Held for some seconds, alone */
        gwHoldVk = 0;
        if (!bUp && wVk == VK_RSHIFT && (gspv.filterkeys.dwFlags & FKF_HOTKEYACTIVE))
        {
            gwHoldVk = wVk;
            gdwHoldDue = dwNow + HOLD_RSHIFT_MSEC;
        }
        else if (!bUp && wVk == VK_NUMLOCK && (gspv.togglekeys.dwFlags & TKF_HOTKEYACTIVE))
        {
            gwHoldVk = wVk;
            gdwHoldDue = dwNow + HOLD_NUMLOCK_MSEC;
        }

        /* Shift five times, and nothing else in between */
        bShift = (wVk == VK_LSHIFT || wVk == VK_RSHIFT);
        if (!bUp)
            gcShiftPresses = bShift ? gcShiftPresses + 1 : 0;
        else if (bShift && gcShiftPresses >= SHIFT_PRESSES)
        {
            gcShiftPresses = 0;
            bSticky = !!(gspv.stickykeys.dwFlags & SKF_HOTKEYACTIVE);
        }

        /* Left Alt + left Shift + a key */
        if (!bUp && (wVk == VK_NUMLOCK || wVk == VK_SNAPSHOT) &&
            IS_KEY_DOWN(gafAsyncKeyState, VK_LMENU) &&
            IS_KEY_DOWN(gafAsyncKeyState, VK_LSHIFT) &&
            !IS_KEY_DOWN(gafAsyncKeyState, VK_CONTROL))
        {
            BOOL bMouse = (wVk == VK_NUMLOCK);

            if ((bMouse ? gspv.mousekeys.dwFlags : gspv.highcontrast.dwFlags) & MKF_HOTKEYACTIVE)
            {
                gwHoldVk = 0;
                SET_ADD(gSwallowedKeys, iKey);
                if (giLatchUser < 0)
                    AccessReleaseModifiers(gfModLatched);
                AccessShortcut(bMouse ? ACCESS_MOUSEKEYS : ACCESS_HIGHCONTRAST);
                return;
            }
        }
        else if (!bUp)
        {
            SET_REMOVE(gSwallowedKeys, iKey);
        }
    }

    if (SET_HAS(gSwallowedKeys, iKey))
    {
        if (bUp)
            SET_REMOVE(gSwallowedKeys, iKey);
        return;
    }

    if (!(gspv.filterkeys.dwFlags & FKF_FILTERKEYSON) || AccessFilterKey(&Key, bRepeat, dwNow))
        AccessAcceptedKey(&Key, bRepeat);

    /* After the fifth release arrived everywhere */
    if (bSticky)
        AccessShortcut(ACCESS_STICKYKEYS);
}

/* SOUNDSENTRY ***************************************************************/

static VOID
AccessInvert(_In_ const RECTL *prc)
{
    PWND pDesktop = UserGetDesktopWindow();
    HDC hdc;

    if (!pDesktop)
        return;

    hdc = UserGetDCEx(pDesktop, NULL, DCX_WINDOW | DCX_CACHE | DCX_LOCKWINDOWUPDATE);
    if (hdc)
    {
        NtGdiPatBlt(hdc, prc->left, prc->top, prc->right - prc->left, prc->bottom - prc->top, DSTINVERT);
        UserReleaseDC(pDesktop, hdc, FALSE);
    }
}

static VOID
AccessEndFlash(VOID)
{
    PWND pWnd = ghwndFlash ? ValidateHwndNoErr(ghwndFlash) : UserGetDesktopWindow();

    gbFlashing = FALSE;
    AccessInvert(&grcFlash);

    /* Whatever was drawn in the meantime has the wrong colors now */
    if (pWnd)
        co_UserRedrawWindow(pWnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

/*
 * A sound is played: show it, for those who can't hear it
 */
BOOL
AccessSoundSentry(VOID)
{
    PWND pWnd = NULL;
    DWORD dwNow, dwEffect = gspv.soundsentry.iWindowsEffect;

    if (!(gspv.soundsentry.dwFlags & SSF_SOUNDSENTRYON) || dwEffect == SSWF_NONE)
        return TRUE;

    /* Not more than one or two flashes in a second: faster ones can cause seizures.
     * One beep also arrives here twice, from the program and from its player. */
    dwNow = EngGetTickCount32();
    if (gbFlashing || dwNow - gdwLastFlash < SENTRY_PAUSE_MSEC)
        return TRUE;

    if (dwEffect != SSWF_DISPLAY)
    {
        if (gpqForeground)
            pWnd = gpqForeground->spwndActive;
        if (!pWnd || !(pWnd->style & WS_VISIBLE) || (pWnd->style & WS_MINIMIZE))
            dwEffect = SSWF_DISPLAY;
        else if (dwEffect == SSWF_TITLE &&
                 ((pWnd->style & WS_CAPTION) != WS_CAPTION || MsqIsHung(pWnd->head.pti, MSQ_HUNG)))
            dwEffect = SSWF_WINDOW;
    }

    gdwLastFlash = dwNow;

    if (dwEffect == SSWF_TITLE)
    {
        USER_REFERENCE_ENTRY Ref;
        FLASHWINFO Info = { sizeof(Info), UserHMGetHandle(pWnd), FLASHW_CAPTION, 2, 150 };

        UserRefObjectCo(pWnd, &Ref);
        IntFlashWindowEx(pWnd, &Info);
        UserDerefObjectCo(pWnd);
        return TRUE;
    }

    if (dwEffect == SSWF_DISPLAY)
    {
        pWnd = UserGetDesktopWindow();
        if (!pWnd)
            return FALSE;
        ghwndFlash = NULL;
    }
    else
    {
        ghwndFlash = UserHMGetHandle(pWnd);
    }

    grcFlash = pWnd->rcWindow;
    AccessInvert(&grcFlash);
    gdwFlashEnd = dwNow + SENTRY_FLASH_MSEC;
    gbFlashing = TRUE;
    return TRUE;
}

/* SETTINGS ******************************************************************/

/* The part of the flags that only we change */
DWORD
AccessKeepStickyState(_In_ DWORD dwFlags)
{
    return (dwFlags & ~SKF_RUNTIME) | (gspv.stickykeys.dwFlags & SKF_RUNTIME) | SKF_AVAILABLE;
}

DWORD
AccessKeepMouseState(_In_ DWORD dwFlags)
{
    return (dwFlags & ~MKF_RUNTIME) | (gspv.mousekeys.dwFlags & MKF_RUNTIME) | MKF_AVAILABLE;
}

/*
 * The settings of a feature are new, or it was switched on or off
 */
VOID
AccessSettingsChanged(_In_ UINT uFeature)
{
    switch (uFeature)
    {
        case ACCESS_STICKYKEYS:
            if (!(gspv.stickykeys.dwFlags & SKF_STICKYKEYSON))
            {
                AccessReleaseModifiers(0xFF);
                gfModHeld = gfModUsed = 0;
            }
            break;

        case ACCESS_FILTERKEYS:
            if (gbPendingKey)
                SET_ADD(gSwallowedKeys, KEY_ID(&gPendingKey.Input));
            gbPendingKey = gbRepeatKey = FALSE;
            giLastReleased = -1;
            break;

        case ACCESS_MOUSEKEYS:
            if (!(gspv.mousekeys.dwFlags & MKF_MOUSEKEYSON))
            {
                giMoveKey = -1;
                if (gspv.mousekeys.dwFlags & (MKF_LEFTBUTTONDOWN | MKF_RIGHTBUTTONDOWN))
                    AccessMouseButtons(FALSE);
            }
            AccessUpdateMouseState(TRUE);
            return;

        case ACCESS_HIGHCONTRAST:
            AccessNotify(ACCESSNOTIFY_CONTRAST);
            return;

        default:
            return;
    }
    AccessShellNotify(uFeature);
}

static VOID
AccessTurn(_In_ UINT uFeature, _In_ BOOL bOn)
{
    DWORD *pdwFlags;

    switch (uFeature)
    {
        case ACCESS_STICKYKEYS:
            pdwFlags = &gspv.stickykeys.dwFlags;
            break;
        case ACCESS_FILTERKEYS:
            pdwFlags = &gspv.filterkeys.dwFlags;
            break;
        case ACCESS_MOUSEKEYS:
            pdwFlags = &gspv.mousekeys.dwFlags;
            break;
        case ACCESS_TOGGLEKEYS:
            pdwFlags = &gspv.togglekeys.dwFlags;
            break;
        case ACCESS_HIGHCONTRAST:
            pdwFlags = &gspv.highcontrast.dwFlags;
            break;
        default:
            return;
    }

    if (bOn)
        *pdwFlags |= SKF_STICKYKEYSON;
    else
        *pdwFlags &= ~SKF_STICKYKEYSON;
    AccessSettingsChanged(uFeature);
}

/*
 * Another person's settings were loaded
 */
VOID
AccessUserChanged(VOID)
{
    /* The new flags don't know what the last person left pressed */
    gspv.stickykeys.dwFlags &= ~SKF_RUNTIME;
    gspv.mousekeys.dwFlags &= ~MKF_RUNTIME;
    AccessReleaseModifiers(0xFF);
    gfModHeld = gfModUsed = 0;
    gcShiftPresses = 0;
    gwHoldVk = 0;
    giMoveKey = -1;
    AccessSettingsChanged(ACCESS_FILTERKEYS);
    AccessUpdateMouseState(FALSE);
}

static VOID
AccessCheckIdle(_In_ DWORD dwNow)
{
    static const UINT Features[] =
        { ACCESS_STICKYKEYS, ACCESS_FILTERKEYS, ACCESS_MOUSEKEYS, ACCESS_TOGGLEKEYS, ACCESS_HIGHCONTRAST };
    BOOL bAny = FALSE;
    INT i;

    if (!(gspv.accesstimeout.dwFlags & ATF_TIMEOUTON) || !gspv.accesstimeout.iTimeOutMSec ||
        dwNow - gpsi->dwLastRITEventTickCount < gspv.accesstimeout.iTimeOutMSec)
    {
        return;
    }

    for (i = 0; i < RTL_NUMBER_OF(Features); i++)
    {
        DWORD dwFlags = (Features[i] == ACCESS_STICKYKEYS) ? gspv.stickykeys.dwFlags :
                        (Features[i] == ACCESS_FILTERKEYS) ? gspv.filterkeys.dwFlags :
                        (Features[i] == ACCESS_MOUSEKEYS)  ? gspv.mousekeys.dwFlags :
                        (Features[i] == ACCESS_TOGGLEKEYS) ? gspv.togglekeys.dwFlags :
                                                             gspv.highcontrast.dwFlags;
        if (dwFlags & SKF_STICKYKEYSON)
        {
            AccessTurn(Features[i], FALSE);
            bAny = TRUE;
        }
    }

    if (bAny && (gspv.accesstimeout.dwFlags & ATF_ONOFFFEEDBACK))
        AccessSound(ACCESS_SOUND_OFF);
}

/*
 * Called by the raw input thread about every 10 ms, without the user lock.
 */
VOID
AccessProcessTimers(VOID)
{
    DWORD dwNow = EngGetTickCount32();
    BOOL bIdleCheck = dwNow - gdwTimeoutCheck >= 1000;

    /* Looking without the lock is fine: the next call is only 10 ms away */
    if (!gwHoldVk && !gbPendingKey && !gbRepeatKey && giMoveKey < 0 && !gbFlashing && !bIdleCheck)
        return;

    UserEnterExclusive();

    if (gwHoldVk && IS_DUE(dwNow, gdwHoldDue))
    {
        WORD wVk = gwHoldVk;

        gwHoldVk = 0;
        gcShiftPresses = 0;
        AccessShortcut(wVk == VK_NUMLOCK ? ACCESS_TOGGLEKEYS : ACCESS_FILTERKEYS);
    }

    if (gbPendingKey && IS_DUE(dwNow, gdwPendingDue))
    {
        ACCESS_KEY Key = gPendingKey;

        gbPendingKey = FALSE;
        if (gspv.filterkeys.dwFlags & FKF_CLICKON)
            AccessSound(ACCESS_SOUND_LATCH);
        AccessStartRepeat(&Key, dwNow);
        AccessAcceptedKey(&Key, FALSE);
    }

    if (gbRepeatKey && IS_DUE(dwNow, gdwRepeatDue))
    {
        ACCESS_KEY Key = gRepeatKey;

        gdwRepeatDue = dwNow + max(gspv.filterkeys.iRepeatMSec, 30);
        AccessAcceptedKey(&Key, TRUE);
    }

    if (giMoveKey >= 0)
        AccessMoveMouse(dwNow);

    if (gbFlashing && IS_DUE(dwNow, gdwFlashEnd))
        AccessEndFlash();

    if (bIdleCheck)
    {
        gdwTimeoutCheck = dwNow;
        AccessCheckIdle(dwNow);
    }

    UserLeave();
}

/* EOF */
