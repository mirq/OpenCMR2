/*
 * Game port reader check on the target: opens lowlevel.library through
 * AmigaJoy_Open, reads both ports for a few seconds and prints every change.
 * The mouse in port 0 must read as nothing (a mouse is ignored); port 1 reads
 * what is plugged in. Closing hands both ports back to autosense, after
 * which the mouse must still move the pointer. Arguments: seconds (default 5).
 */
#include "platform/amiga/amiga_joyport.h"

#include <dos/dos.h>
#include <proto/dos.h>

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    const int seconds = argc > 1 ? atoi(argv[1]) : 5;
    unsigned last[2] = { 0xffffffffu, 0xffffffffu };
    int mouseRead = 0;
    int port;
    int tick;

    if (AmigaJoy_Read(1) != 0) {
        printf("FAIL: a port read before it was opened\n");
        return 20;
    }
    for (port = 0; port < 2; ++port) {
        if (!AmigaJoy_Open(port, AMIGA_JOY_AUTOSENSE)) {
            printf("FAIL: AmigaJoy_Open(%d) (lowlevel.library 40?)\n", port);
            AmigaJoy_Close();
            return 20;
        }
    }
    for (tick = 0; tick < seconds * 50; ++tick) {
        for (port = 0; port < 2; ++port) {
            const unsigned bits = AmigaJoy_Read(port);
            if (port == 0 && (bits & AMIGA_JOY_PRESENT) != 0)
                mouseRead = 1;
            if (bits != last[port]) {
                printf("tick %d port %d: %04x%s\n", tick, port, bits,
                       (bits & AMIGA_JOY_PRESENT) ? " (joystick or pad)" : "");
                last[port] = bits;
            }
        }
        Delay(1);
    }
    AmigaJoy_Close();
    if (AmigaJoy_Read(1) != 0) {
        printf("FAIL: a port read after AmigaJoy_Close\n");
        return 20;
    }
    if (mouseRead) {
        printf("NOTE: port 0 read as a joystick or pad (no mouse there?)\n");
    }
    printf("PASS: lowlevel.library open, both ports read and handed back\n");
    return 0;
}
