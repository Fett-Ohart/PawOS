/*
* PROJECT:     ReactOS Device Manager
* LICENSE:     GPL - See COPYING in the top level directory
* FILE:        dll/win32/devmgr/devmgmt/RootNode.cpp
* PURPOSE:     Root object for
* COPYRIGHT:   Copyright 2015 Ged Murphy <gedmurphy@reactos.org>
*
*/

#include "precomp.h"
#include "devmgmt.h"
#include "RootNode.h"


CRootNode::CRootNode(_In_ PSP_CLASSIMAGELIST_DATA ImageListData) :
    CNode(RootNode, ImageListData)
{
}


CRootNode::~CRootNode()
{
}


bool
CRootNode::SetupNode()
{

    // Load the icon we'll be using as the root image
    int cx = 16, cy = 16;
    ImageList_GetIconSize(m_ImageListData->ImageList, &cx, &cy);
    HICON hRootImage = (HICON)LoadImageW(g_hThisInstance,
                                         MAKEINTRESOURCEW(IDI_MAIN_ICON),
                                         IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR);
    if (hRootImage == NULL)
        return false;

    // Add this icon to the device image list. This is a bit hacky, but it's safe
    m_ClassImage = ImageList_AddIcon(m_ImageListData->ImageList, hRootImage);
    DestroyIcon(hRootImage);


    // Get the root instance
    CONFIGRET cr;
    cr = CM_Locate_DevNodeW(&m_DevInst,
                            NULL,
                            CM_LOCATE_DEVNODE_NORMAL);
    if (cr != CR_SUCCESS)
    {
        return false;
    }

    // The root name is the computer name
    DWORD Size = _countof(m_DisplayName);
    GetComputerNameW(m_DisplayName, &Size);

    return true;
}
