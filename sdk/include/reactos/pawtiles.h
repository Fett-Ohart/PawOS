/*
 * PROJECT:     PawOS common controls
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Wide tiles in a list: the picture on the left, lines of text beside it, sorted into groups
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Only the places and the clicks are done by the list. Whoever asks for tiles draws them (NM_CUSTOMDRAW).
 */

#pragma once

/* On a list in the view for large icons. wParam: 0, lParam: LVPAWTILES, or NULL for normal icons again.
 * TRUE: done. Lists that don't know the message return 0. */
#define LVM_PAWTILES    (LVM_FIRST + 0xE0)

typedef struct _LVPAWTILES
{
    UINT cbSize;
    SIZE Tile;                  /* the least. Tiles grow until they fill the width, up to MaxWidth */
    INT MaxWidth;
    INT Text;                   /* where the text starts, from the left side of the tile */
    INT Margin;                 /* around all tiles */
    INT Header;                 /* free room above every group */
    /* The group of an item. The smallest number comes first. NULL: no groups */
    INT (CALLBACK *GroupOf)(LPARAM lContext, INT iItem);
    LPARAM lContext;
} LVPAWTILES;
