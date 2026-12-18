/*
 * The fullscreen resolutions for the MiniGL renderer, from the display
 * database. MiniGL's vid_OpenDisplay opens a screen only in a PIXFMT_BGRA32
 * cybergraphics mode of exactly the requested size, so the list offers those
 * sizes and nothing else.
 */
#include "platform/amiga/amiga_modes.h"
#include "port/sys.h"

#include <stdio.h>

#include "platform/amiga/amiga_os_begin.h"
#include <exec/types.h>

/* Private bases, opened for the walk only. Declared static before the proto/
 * headers so their extern declarations keep internal linkage (as in
 * render/gles2/ogles2_display.c); the inline stubs use these names. */
struct GfxBase;
struct Library;
static struct GfxBase *GfxBase;
static struct Library *CyberGfxBase;
static struct Library *AslBase;
static struct Library *IconBase;

#include <dos/dos.h>
#include <dos/dosextens.h>
#include <graphics/displayinfo.h>
#include <graphics/modeid.h>
#include <libraries/asl.h>
#include <utility/tagitem.h>
#include <workbench/workbench.h>
#include <proto/asl.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/icon.h>
#include <proto/cybergraphics.h>
#include <cybergraphx/cybergraphics.h>
#include "platform/amiga/amiga_os_end.h"

int AmigaModes_ListBGRA32(DisplayModeSize *list, int capacity)
{
    ULONG modeId;
    int count = 0;
    int seen = 0;

    if (list == NULL || capacity <= 0)
        return 0;
    GfxBase = (struct GfxBase *)OpenLibrary((CONST_STRPTR)"graphics.library", 39);
    CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 40);
    if (GfxBase == NULL || CyberGfxBase == NULL) {
        Sys_Log("gfx: modes: %s missing; using the fixed list",
                GfxBase == NULL ? "graphics.library 39" : "cybergraphics.library 40");
    } else {
        for (modeId = NextDisplayInfo(INVALID_ID); modeId != INVALID_ID; modeId = NextDisplayInfo(modeId)) {
            if (!IsCyberModeID(modeId))
                continue;
            if (GetCyberIDAttr(CYBRIDATTR_PIXFMT, modeId) != PIXFMT_BGRA32)
                continue;
            ++seen;
            count = DisplayModes_Add(list, count, capacity, (int)GetCyberIDAttr(CYBRIDATTR_WIDTH, modeId),
                                     (int)GetCyberIDAttr(CYBRIDATTR_HEIGHT, modeId));
        }
        Sys_Log("gfx: modes: %d BGRA32 modes, %d sizes of at least 640x480", seen, count);
    }
    if (CyberGfxBase != NULL)
        CloseLibrary(CyberGfxBase);
    if (GfxBase != NULL)
        CloseLibrary((struct Library *)GfxBase);
    CyberGfxBase = NULL;
    GfxBase = NULL;
    return count;
}

int AmigaModes_PickToolType(void)
{
    struct Process *me = (struct Process *)FindTask(NULL);
    struct DiskObject *icon;
    const char *file;
    char name[108];
    char path[128];
    int found = 0;

    /* Workbench names the process after the icon it started; a Shell
     * command's name is in the CLI structure. */
    if (me->pr_CLI == 0) {
        file = (const char *)me->pr_Task.tc_Node.ln_Name;
        if (file == NULL)
            return 0;
    } else {
        if (!GetProgramName((STRPTR)name, sizeof(name)))
            return 0;
        file = (const char *)FilePart((STRPTR)name);
    }
    if (snprintf(path, sizeof(path), "PROGDIR:%s", file) >= (int)sizeof(path))
        return 0;
    IconBase = OpenLibrary((CONST_STRPTR)"icon.library", 36);
    if (IconBase == NULL) {
        Sys_Log("gfx: PICKVIDEOMODE: icon.library 36 missing; tool types not read");
        return 0;
    }
    /* No icon is the normal case for a Shell start. */
    icon = GetDiskObject((STRPTR)path);
    if (icon != NULL) {
        found = icon->do_ToolTypes != NULL
            && FindToolType((STRPTR *)icon->do_ToolTypes, (STRPTR)"PICKVIDEOMODE") != NULL;
        FreeDiskObject(icon);
    }
    CloseLibrary(IconBase);
    IconBase = NULL;
    return found;
}

int AmigaModes_Request(unsigned long *modeId, int *width, int *height)
{
    /* A tag array, not the varargs call, and no filter hook: on WarpOS a
     * hook would be a 68k callback into PPC code. */
    struct TagItem tags[] = {
        { ASLSM_TitleText, (ULONG)"OpenCMR2 screen mode" },
        { ASLSM_MinWidth, 640 },
        { ASLSM_MinHeight, 480 },
        { ASLSM_MinDepth, 15 },
        { TAG_DONE, 0 },
    };
    struct ScreenModeRequester *request = NULL;
    int picked = 0;

    if (modeId == NULL || width == NULL || height == NULL)
        return 0;
    AslBase = OpenLibrary((CONST_STRPTR)"asl.library", 38);
    CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 40);
    if (AslBase == NULL || CyberGfxBase == NULL) {
        Sys_Log("gfx: PICKVIDEOMODE: %s missing",
                AslBase == NULL ? "asl.library 38" : "cybergraphics.library 40");
    } else if ((request = (struct ScreenModeRequester *)AllocAslRequest(ASL_ScreenModeRequest, tags)) == NULL) {
        Sys_Log("gfx: PICKVIDEOMODE: AllocAslRequest failed");
    } else if (!AslRequest(request, NULL)) {
        /* IoErr() is 0 for Cancel. */
        Sys_Log("gfx: PICKVIDEOMODE: no mode chosen (IoErr %ld)", (long)IoErr());
    } else if (!IsCyberModeID(request->sm_DisplayID)) {
        Sys_Log("gfx: PICKVIDEOMODE: mode %lx is not an RTG mode; ignored",
                (unsigned long)request->sm_DisplayID);
    } else {
        *modeId = request->sm_DisplayID;
        *width = (int)GetCyberIDAttr(CYBRIDATTR_WIDTH, request->sm_DisplayID);
        *height = (int)GetCyberIDAttr(CYBRIDATTR_HEIGHT, request->sm_DisplayID);
        picked = *width >= 640 && *height >= 480;
        Sys_Log("gfx: PICKVIDEOMODE: mode %lx, %dx%d, %ld bits%s", *modeId, *width, *height,
                (long)GetCyberIDAttr(CYBRIDATTR_DEPTH, request->sm_DisplayID),
                picked ? "" : "; too small, ignored");
    }
    if (request != NULL)
        FreeAslRequest(request);
    if (CyberGfxBase != NULL)
        CloseLibrary(CyberGfxBase);
    if (AslBase != NULL)
        CloseLibrary(AslBase);
    CyberGfxBase = NULL;
    AslBase = NULL;
    return picked;
}
