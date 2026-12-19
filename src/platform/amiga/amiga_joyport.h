/* A joystick or CD32 pad in a game port, through lowlevel.library. */
#ifndef OPENCMR2_AMIGA_JOYPORT_H
#define OPENCMR2_AMIGA_JOYPORT_H

#ifdef __cplusplus
extern "C" {
#endif

/* AmigaJoy_Read's bits: the directions and the CD32 pad's buttons (a
 * joystick's fire button is AMIGA_JOY_RED). */
enum {
    AMIGA_JOY_LEFT = 1 << 0,
    AMIGA_JOY_RIGHT = 1 << 1,
    AMIGA_JOY_UP = 1 << 2,
    AMIGA_JOY_DOWN = 1 << 3,
    AMIGA_JOY_RED = 1 << 4,
    AMIGA_JOY_BLUE = 1 << 5,
    AMIGA_JOY_YELLOW = 1 << 6,
    AMIGA_JOY_GREEN = 1 << 7,
    AMIGA_JOY_FORWARD = 1 << 8,
    AMIGA_JOY_REVERSE = 1 << 9,
    AMIGA_JOY_PLAY = 1 << 10,
    AMIGA_JOY_BUTTONS = (1 << 11) - 1,
    /* Set whenever the port holds a joystick or pad, pressed or not. */
    AMIGA_JOY_PRESENT = 1 << 15
};

/* What AmigaJoy_Open is told the port holds. */
enum {
    AMIGA_JOY_AUTOSENSE = 0,
    AMIGA_JOY_PAD = 1,
    AMIGA_JOY_JOYSTICK = 3
};

/* Prepares game port `port` (0 or 1; 0 is the mouse port) for reading:
 * opens lowlevel.library on the first call and sets the port to autosense or
 * forces `type` (CD32 pad detection is not reliable on every pad); where the
 * port refuses that, it is read with autosense. Returns 0 when the library is
 * missing or the port number is not 0 or 1. */
int AmigaJoy_Open(int port, int type);

/* The state of the joystick or pad in an opened port, or 0 when it holds
 * none (or a mouse). One 68k call on WarpOS. */
unsigned AmigaJoy_Read(int port);

/* Gives the opened ports back to autosense and closes lowlevel.library. */
void AmigaJoy_Close(void);

#ifdef __cplusplus
}
#endif

#endif
