/*
 * Frame burst capture (see amiga_frame_capture.h). The pixels are copied
 * by CopyMem and written by DOS, both on the 68k side, so on WarpOS the
 * PowerPC never reads the buffer and needs no cache maintenance for it.
 *
 * RAM:cap<number>.raw: a 32-byte big-endian header ("OCMRCAP1", width, height,
 * bytes per row, cybergraphics pixel format, frame count, 0) and then each
 * frame's rows as the screen holds them.
 */
#include "platform/amiga/amiga_frame_capture.h"
#include "port/sys.h"

#include <stdio.h>

#include "platform/amiga/amiga_os_begin.h"
#include <exec/types.h>

struct Library;
static struct Library *CyberGfxBase;

#include <exec/memory.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <dos/dos.h>
#include <dos/var.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/cybergraphics.h>
#include <cybergraphx/cybergraphics.h>
#include "platform/amiga/amiga_os_end.h"

static UBYTE *s_buffer;
static APTR s_base;
static ULONG s_width, s_height, s_bytesPerRow, s_format, s_frameBytes;
static int s_frames, s_taken, s_number;

static void PutBE32(UBYTE *out, ULONG value)
{
    out[0] = (UBYTE)(value >> 24);
    out[1] = (UBYTE)(value >> 16);
    out[2] = (UBYTE)(value >> 8);
    out[3] = (UBYTE)value;
}

int AmigaCapture_Active(void)
{
    return s_buffer != NULL;
}

int AmigaCapture_Taken(void)
{
    return s_taken;
}

int AmigaCapture_TakeRequest(void)
{
    char value[12];
    int number = 0, i;

    if (GetVar((STRPTR)"OPENCMR2_CAPTURE", (STRPTR)value, sizeof(value), GVF_GLOBAL_ONLY) < 0)
        return -1;
    DeleteVar((STRPTR)"OPENCMR2_CAPTURE", GVF_GLOBAL_ONLY);
    for (i = 0; value[i] >= '0' && value[i] <= '9' && number < 100000; ++i)
        number = number * 10 + (value[i] - '0');
    return number;
}

int AmigaCapture_Begin(void *window, int frames, int number)
{
    struct Window *w = (struct Window *)window;
    struct BitMap *bitmap;
    APTR handle;
    ULONG base = 0;

    if (s_buffer != NULL || w == NULL || w->WScreen == NULL || frames <= 0)
        return 0;
    bitmap = w->WScreen->RastPort.BitMap;
    CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 40);
    if (CyberGfxBase == NULL) {
        Sys_Log("capture: no cybergraphics.library 40");
        return 0;
    }
    handle = LockBitMapTags(bitmap, LBMI_BASEADDRESS, (ULONG)&base, LBMI_BYTESPERROW, (ULONG)&s_bytesPerRow,
                            LBMI_PIXFMT, (ULONG)&s_format, LBMI_WIDTH, (ULONG)&s_width,
                            LBMI_HEIGHT, (ULONG)&s_height, TAG_DONE);
    if (handle != NULL)
        UnLockBitMap(handle);
    CloseLibrary(CyberGfxBase);
    CyberGfxBase = NULL;
    if (handle == NULL || base == 0 || s_bytesPerRow == 0 || s_height == 0) {
        Sys_Log("capture: the screen bitmap cannot be locked");
        return 0;
    }
    s_frameBytes = s_bytesPerRow * s_height;
    s_buffer = (UBYTE *)AllocVec(32 + s_frameBytes * (ULONG)frames, MEMF_PUBLIC);
    if (s_buffer == NULL) {
        Sys_Log("capture: no memory for %d frames of %lu bytes", frames, (unsigned long)s_frameBytes);
        return 0;
    }
    s_base = (APTR)base;
    s_frames = frames;
    s_taken = 0;
    s_number = number;
    Sys_Log("capture: %d frames of %lux%lu, %lu bytes a row, pixel format %lu, from %08lx", frames,
            (unsigned long)s_width, (unsigned long)s_height, (unsigned long)s_bytesPerRow,
            (unsigned long)s_format, (unsigned long)base);
    return 1;
}

void AmigaCapture_Frame(void)
{
    BPTR file;
    LONG size, written;
    char name[24];

    if (s_buffer == NULL)
        return;
    CopyMem(s_base, s_buffer + 32 + s_frameBytes * (ULONG)s_taken, s_frameBytes);
    if (++s_taken < s_frames)
        return;
    CopyMem((APTR)"OCMRCAP1", s_buffer, 8);
    PutBE32(s_buffer + 8, s_width);
    PutBE32(s_buffer + 12, s_height);
    PutBE32(s_buffer + 16, s_bytesPerRow);
    PutBE32(s_buffer + 20, s_format);
    PutBE32(s_buffer + 24, (ULONG)s_frames);
    PutBE32(s_buffer + 28, 0);
    size = (LONG)(32 + s_frameBytes * (ULONG)s_frames);
    /* Written under a temporary name and renamed, so a script waiting for
     * the final name never copies half a file. */
    snprintf(name, sizeof(name), "RAM:cap%d.raw", s_number);
    written = -1;
    file = Open((CONST_STRPTR)"RAM:cap.tmp", MODE_NEWFILE);
    if (file != 0) {
        written = Write(file, s_buffer, size);
        Close(file);
    }
    if (written == size && Rename((CONST_STRPTR)"RAM:cap.tmp", (CONST_STRPTR)name))
        Sys_Log("capture: %d frames written to %s", s_frames, name);
    else
        Sys_Log("capture: writing %s failed (IoErr %ld)", name, (long)IoErr());
    FreeVec(s_buffer);
    s_buffer = NULL;
}
