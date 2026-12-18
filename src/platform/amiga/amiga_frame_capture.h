/* A burst of consecutive presented frames, copied from the visible screen's
 * bitmap and written to one file: SetEnv OPENCMR2_CAPTURE 1 (diagnostic). */
#ifndef OPENCMR2_AMIGA_FRAME_CAPTURE_H
#define OPENCMR2_AMIGA_FRAME_CAPTURE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Takes ENV:OPENCMR2_CAPTURE (a 68k call: check it at most once a second):
 * its number, or -1 when it is not set. */
int AmigaCapture_TakeRequest(void);

/* Starts a burst of `frames` frames of the screen `window` is on, to be
 * written to RAM:cap<number>.raw. Returns 0 (and logs why) when the screen's
 * bitmap cannot be read or there is no memory, or while a burst is running. */
int AmigaCapture_Begin(void *window, int frames, int number);

/* Non-zero while a burst is running. */
int AmigaCapture_Active(void);

/* Frames copied so far in the running burst. */
int AmigaCapture_Taken(void);

/* Copies the screen as it is now (the last presented frame; the caller has
 * waited for the card). After the last frame the burst is written to
 * RAM:cap<number>.raw and its memory freed. */
void AmigaCapture_Frame(void);

#ifdef __cplusplus
}
#endif

#endif
