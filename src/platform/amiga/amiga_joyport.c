/*
 * Game port input through lowlevel.library's ReadJoyPort, which senses a
 * joystick or a CD32 pad by itself.
 */
#include "platform/amiga/amiga_joyport.h"
#include "port/sys.h"

#include "platform/amiga/amiga_os_begin.h"
#include <exec/types.h>

/* Private base, declared static before the proto/ header (as in
 * amiga_modes.c); the inline stubs use this name. */
struct Library;
static struct Library *LowLevelBase;

#include <libraries/lowlevel.h>
#include <proto/exec.h>
#include <proto/lowlevel.h>
#include "platform/amiga/amiga_os_end.h"

#include <utility/tagitem.h>

static int s_tried;
static int s_opened[2];
static ULONG s_lastType[2];

int AmigaJoy_Open(int port, int type)
{
    struct TagItem tags[] = {
        { SJA_Type, (ULONG)type },
        { TAG_DONE, 0 },
    };

    if (port < 0 || port > 1)
        return 0;
    if (!s_tried) {
        s_tried = 1;
        LowLevelBase = OpenLibrary((CONST_STRPTR)"lowlevel.library", 40);
        if (LowLevelBase == NULL)
            Sys_Log("input: lowlevel.library 40 missing; no joystick or pad");
    }
    if (LowLevelBase == NULL)
        return 0;
    /* Refused for the mouse port while input.device owns it (A4000, 3.1);
     * ReadJoyPort still autosenses there, so read the port anyway, as
     * Quake 2's in_joy.c does. */
    if (!SetJoyPortAttrsA((ULONG)port, tags))
        Sys_Log("input: game port %d: SetJoyPortAttrs refused; reading it with autosense", port);
    s_opened[port] = 1;
    s_lastType[port] = JP_TYPE_NOTAVAIL;
    Sys_Log("input: game port %d open, %s", port,
            type == AMIGA_JOY_PAD ? "CD32 pad" : type == AMIGA_JOY_JOYSTICK ? "joystick" : "autosense");
    return 1;
}

static const char *TypeName(ULONG type)
{
    switch (type) {
    case JP_TYPE_GAMECTLR: return "CD32 pad";
    case JP_TYPE_JOYSTK: return "joystick";
    case JP_TYPE_MOUSE: return "mouse (ignored)";
    case JP_TYPE_NOTAVAIL: return "nothing";
    default: return "unknown device (ignored)";
    }
}

unsigned AmigaJoy_Read(int port)
{
    ULONG state;
    ULONG type;
    unsigned bits = 0;

    if (port < 0 || port > 1 || !s_opened[port])
        return 0;
    state = ReadJoyPort((ULONG)port);
    type = state & JP_TYPE_MASK;
    if (type != s_lastType[port]) {
        /* Once per change: autosense settles after a few reads. */
        s_lastType[port] = type;
        Sys_Log("input: game port %d: %s", port, TypeName(type));
    }
    if (type != JP_TYPE_JOYSTK && type != JP_TYPE_GAMECTLR)
        return 0;
    bits = AMIGA_JOY_PRESENT;
    if (state & JPF_JOY_LEFT)
        bits |= AMIGA_JOY_LEFT;
    if (state & JPF_JOY_RIGHT)
        bits |= AMIGA_JOY_RIGHT;
    if (state & JPF_JOY_UP)
        bits |= AMIGA_JOY_UP;
    if (state & JPF_JOY_DOWN)
        bits |= AMIGA_JOY_DOWN;
    if (state & JPF_BUTTON_RED)
        bits |= AMIGA_JOY_RED;
    /* A joystick reports only the directions and red: the pad's other bits
     * are not valid for it. */
    if (type == JP_TYPE_GAMECTLR) {
        if (state & JPF_BUTTON_BLUE)
            bits |= AMIGA_JOY_BLUE;
        if (state & JPF_BUTTON_YELLOW)
            bits |= AMIGA_JOY_YELLOW;
        if (state & JPF_BUTTON_GREEN)
            bits |= AMIGA_JOY_GREEN;
        if (state & JPF_BUTTON_FORWARD)
            bits |= AMIGA_JOY_FORWARD;
        if (state & JPF_BUTTON_REVERSE)
            bits |= AMIGA_JOY_REVERSE;
        if (state & JPF_BUTTON_PLAY)
            bits |= AMIGA_JOY_PLAY;
    }
    return bits;
}

void AmigaJoy_Close(void)
{
    static const struct TagItem reset[] = {
        { SJA_Reinitialize, TRUE },
        { TAG_DONE, 0 },
    };
    int port;

    if (LowLevelBase != NULL) {
        /* Free the port's lines and hand it back to autosense for the next
         * program, as it was before we forced a type. */
        for (port = 0; port < 2; ++port) {
            if (s_opened[port])
                SetJoyPortAttrsA((ULONG)port, (struct TagItem *)reset);
        }
        CloseLibrary(LowLevelBase);
    }
    LowLevelBase = NULL;
    s_opened[0] = s_opened[1] = 0;
    s_tried = 0;
}
