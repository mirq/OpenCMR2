// Input on AmigaOS: the IDCMP event loop (amiga_sys.cpp) is the source of
// truth. It keeps the held-key state current while Sys_PollEvent drains the
// window port; this layer turns that state into the action interface of
// port/input.h for the two keyboard players, and exposes the raw keyboard
// for text entry. A joystick or CD32 pad (lowlevel.library) drives each
// player next to the keyboard; there is no mouse.
//
// The bindings are DirectInput scan codes (INPUT_KEY_* / DIK_*), two per
// action. They live in "controls.amiga" in the user directory, as one line of
// hexadecimal key pairs per keyboard player. The pads share one set of
// bindings, shown as the Gamepad profile once a pad has been seen: one mask
// of pad buttons per action, on one line of "pad.amiga".
#include "port/input.h"
#include "port/sys.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include "platform/amiga/amiga_joyport.h"
#include "platform/amiga/amiga_keys.h"
#include "platform/amiga/amiga_sys.h"

struct InputDevice {
    int kind;
};

namespace {
InputDevice s_keyboard = { 1 };
InputDevice s_mouse = { 2 };

const int KEYS_PER_ACTION = 2;
struct Bindings {
    unsigned char key[INPUT_ACTION_COUNT][KEYS_PER_ACTION];
};

// DIK codes of the two keyboard players: the defaults of the SDL build,
// except player 2's gears, which are Page Up/Page Down there; an Amiga
// keyboard has neither, so they are Keypad + (up) and Keypad - (down).
const Bindings s_defaults[INPUT_PLAYERS] = {
    { {
        { 0xCB, 0 }, { 0xCD, 0 }, { 0xC8, 0 }, { 0xD0, 0 }, { 0x39, 0 },
        { 0x1B, 0 }, { 0x1A, 0 }, { 0x2E, 0 }, { 0x13, 0 }, { 0x01, 0 },
        { 0xCB, 0 }, { 0xCD, 0 }, { 0xC8, 0 }, { 0xD0, 0 }, { 0x1C, 0x9C }, { 0x01, 0 },
    } },
    { {
        { 0x4B, 0 }, { 0x4D, 0 }, { 0x48, 0 }, { 0x50, 0 }, { 0x51, 0 },
        { 0x4E, 0 }, { 0x4A, 0 }, { 0x49, 0 }, { 0x47, 0 }, { 0x01, 0 },
        { 0xCB, 0 }, { 0xCD, 0 }, { 0xC8, 0 }, { 0xD0, 0 }, { 0x1C, 0x9C }, { 0x01, 0 },
    } },
};

Bindings s_bindings[INPUT_PLAYERS];
Bindings s_saved[INPUT_PLAYERS];
bool s_loaded = false;
bool s_fileExists = false;
bool s_changed = false;
int s_localPlayers = 2;
bool s_textEntryOpen = false;

// Delete or Backspace clears a binding on the controls pages; the Amiga has
// no gamepad, so the west face button never does.
const unsigned char DIK_CLEAR_DELETE = 0xD3;
const unsigned char DIK_CLEAR_BACKSPACE = 0x0E;
bool s_clearHeld = false;
bool s_clearPressed = false;
int s_shownProfile = -1;

// Each player's game port ([input] joyport and joyport2: 1 the joystick
// port, 0 the mouse port, -1 none), read once each Input_Update, and the
// default pad bindings: up and down are throttle and brake, so a one-button
// joystick drives; a CD32 pad adds the other buttons.
bool s_joyOpened = false;
int s_joyPort[INPUT_PLAYERS] = { -1, -1 };
unsigned s_joyBits[INPUT_PLAYERS];
bool s_padSeen = false;
const int kPadProfile = INPUT_PLAYERS;
const unsigned s_padDefaults[INPUT_ACTION_COUNT] = {
    AMIGA_JOY_LEFT,                       // INPUT_STEER_LEFT
    AMIGA_JOY_RIGHT,                      // INPUT_STEER_RIGHT
    AMIGA_JOY_UP,                         // INPUT_THROTTLE
    AMIGA_JOY_DOWN,                       // INPUT_BRAKE
    AMIGA_JOY_RED,                        // INPUT_HANDBRAKE
    AMIGA_JOY_FORWARD,                    // INPUT_SHIFT_UP
    AMIGA_JOY_REVERSE,                    // INPUT_SHIFT_DOWN
    AMIGA_JOY_YELLOW,                     // INPUT_CAMERA
    AMIGA_JOY_GREEN,                      // INPUT_LOOK_BACK
    AMIGA_JOY_PLAY,                       // INPUT_PAUSE
    AMIGA_JOY_LEFT,                       // INPUT_MENU_LEFT
    AMIGA_JOY_RIGHT,                      // INPUT_MENU_RIGHT
    AMIGA_JOY_UP,                         // INPUT_MENU_UP
    AMIGA_JOY_DOWN,                       // INPUT_MENU_DOWN
    AMIGA_JOY_RED,                        // INPUT_MENU_CONFIRM
    AMIGA_JOY_BLUE,                       // INPUT_MENU_BACK
};
unsigned s_pad[INPUT_ACTION_COUNT];
unsigned s_padSaved[INPUT_ACTION_COUNT];
unsigned s_capturePadBase = 0;

const char *const s_padButtonNames[] = {
    "Left", "Right", "Up", "Down", "Red", "Blue", "Yellow", "Green", "Right shoulder", "Left shoulder", "Play",
};

// Capture of the next key for an action.
bool s_capturing = false;
int s_capturePlayer = 0;
int s_captureAction = 0;
unsigned char s_captureBase[256];
clock_t s_captureStart = 0;

bool UserPath(char *path, size_t size, const char *name = "controls.amiga")
{
    const char *dir = AmigaSys_GetUserDir();
    if (dir == NULL || dir[0] == '\0')
        return false;
    size_t length = strlen(dir);
    const char *separator = (dir[length - 1] == ':' || dir[length - 1] == '/') ? "" : "/";
    return snprintf(path, size, "%s%s%s", dir, separator, name) < (int)size;
}

void LoadPad(void)
{
    memcpy(s_pad, s_padDefaults, sizeof(s_pad));
    char path[512];
    if (!UserPath(path, sizeof(path), "pad.amiga"))
        return;
    FILE *file = fopen(path, "r");
    if (file == NULL)
        return;
    unsigned loaded[INPUT_ACTION_COUNT];
    bool ok = true;
    for (int action = 0; action < INPUT_ACTION_COUNT && ok; action++)
        ok = fscanf(file, "%x", &loaded[action]) == 1 && (loaded[action] & ~(unsigned)AMIGA_JOY_BUTTONS) == 0;
    fclose(file);
    if (ok)
        memcpy(s_pad, loaded, sizeof(s_pad));
    else
        Sys_Log("controls: %s is not valid; the default pad bindings are used", path);
}

bool IsPadProfile(int profile)
{
    return profile == kPadProfile && s_padSeen;
}

// The buttons held on any pad, for the Gamepad profile the pads share.
unsigned PadButtons(void)
{
    return (s_joyBits[0] | s_joyBits[1]) & AMIGA_JOY_BUTTONS;
}

void Load(void)
{
    if (s_loaded)
        return;
    s_loaded = true;
    memcpy(s_bindings, s_defaults, sizeof(s_bindings));
    char path[512];
    if (UserPath(path, sizeof(path))) {
        if (FILE *file = fopen(path, "r")) {
            Bindings loaded[INPUT_PLAYERS];
            memcpy(loaded, s_bindings, sizeof(loaded));
            bool ok = true;
            for (int player = 0; player < INPUT_PLAYERS && ok; player++) {
                for (int action = 0; action < INPUT_ACTION_COUNT && ok; action++) {
                    for (int k = 0; k < KEYS_PER_ACTION && ok; k++) {
                        unsigned value = 0;
                        if (fscanf(file, "%x", &value) != 1 || value > 0xFF)
                            ok = false;
                        else
                            loaded[player].key[action][k] = (unsigned char)value;
                    }
                }
            }
            fclose(file);
            if (ok) {
                memcpy(s_bindings, loaded, sizeof(loaded));
                s_fileExists = true;
            }
        }
    }
    memcpy(s_saved, s_bindings, sizeof(s_saved));
    LoadPad();
    memcpy(s_padSaved, s_pad, sizeof(s_padSaved));
}

// [input] joytype / joytype2: auto (default), pad or joystick.
int JoyType(const char *name)
{
    const char *text = Sys_GetOptionText(name, "auto");
    if (strcmp(text, "pad") == 0)
        return AMIGA_JOY_PAD;
    if (strcmp(text, "joystick") == 0)
        return AMIGA_JOY_JOYSTICK;
    if (strcmp(text, "auto") != 0)
        Sys_Log("input: %s = %s is not auto, pad or joystick; using auto", name, text);
    return AMIGA_JOY_AUTOSENSE;
}

void OpenJoyPorts(void)
{
    static const char *const portKeys[INPUT_PLAYERS] = { "input.joyport", "input.joyport2" };
    static const char *const typeKeys[INPUT_PLAYERS] = { "input.joytype", "input.joytype2" };
    static const int defaults[INPUT_PLAYERS] = { 1, -1 };

    s_joyOpened = true;
    for (int player = 0; player < INPUT_PLAYERS; player++) {
        const int port = Sys_GetOption(portKeys[player], defaults[player]);
        if (port < 0)
            continue;
        if (port > 1 || (player == 1 && port == s_joyPort[0])) {
            Sys_Log("input: %s = %d: not a free game port (0 or 1); ignored", portKeys[player], port);
            continue;
        }
        if (AmigaJoy_Open(port, JoyType(typeKeys[player])))
            s_joyPort[player] = port;
    }
}

bool ActionDown(const Bindings &bindings, int action)
{
    for (int k = 0; k < KEYS_PER_ACTION; k++) {
        if (bindings.key[action][k] != 0 && AmigaSys_IsKeyDown(bindings.key[action][k]))
            return true;
    }
    return false;
}
}

extern "C" void Input_Update(void)
{
    Load();
    if (!s_joyOpened)
        OpenJoyPorts();
    for (int player = 0; player < INPUT_PLAYERS; player++) {
        s_joyBits[player] = s_joyPort[player] >= 0 ? AmigaJoy_Read(s_joyPort[player]) : 0;
        if (s_joyBits[player] & AMIGA_JOY_PRESENT)
            s_padSeen = true;
    }
    bool clear = AmigaSys_IsKeyDown(DIK_CLEAR_DELETE) || AmigaSys_IsKeyDown(DIK_CLEAR_BACKSPACE);
    s_clearPressed = clear && !s_clearHeld;
    s_clearHeld = clear;
}

extern "C" void Input_SetLocalPlayers(int count)
{
    s_localPlayers = count < 1 ? 1 : count > INPUT_PLAYERS ? INPUT_PLAYERS : count;
}

extern "C" void Input_SetTextEntryOpen(BOOL open)
{
    s_textEntryOpen = open != 0;
}

extern "C" int Input_GetAction(int player, int action)
{
    Load();
    if (s_textEntryOpen || player < 0 || player >= INPUT_PLAYERS || action < 0 || action >= INPUT_ACTION_COUNT)
        return 0;
    if (ActionDown(s_bindings[player], action))
        return INPUT_FULL;
    if ((s_joyBits[player] & s_pad[action]) != 0)
        return INPUT_FULL;
    // With one local player, player 1 also takes the keys of player 2.
    if (player == 0 && s_localPlayers == 1
        && (ActionDown(s_bindings[1], action) || (s_joyBits[1] & s_pad[action]) != 0))
        return INPUT_FULL;
    return 0;
}

extern "C" BOOL Input_IsAnalogSteering(int player)
{
    (void)player;
    return FALSE;
}

extern "C" BOOL Input_IsAnalogPedals(int player)
{
    (void)player;
    return FALSE;
}

extern "C" BOOL Input_IsSmoothSteering(int player)
{
    (void)player;
    return FALSE;
}

extern "C" BOOL Input_DevicesChanged(void)
{
    return FALSE;
}

extern "C" InputDevice *Input_GetFeedbackDevice(int player)
{
    (void)player;
    return NULL;
}

extern "C" void Input_SetRumble(int player, int low, int high)
{
    (void)player; (void)low; (void)high;
}

extern "C" void Input_ImportKeyboardKeys(int player, const BYTE keys[9])
{
    Load();
    if (s_fileExists || player < 0 || player >= INPUT_PLAYERS)
        return;
    for (int action = 0; action < 9; action++) {
        if (keys[action] != 0) {
            s_bindings[player].key[action][0] = keys[action];
            s_bindings[player].key[action][1] = 0;
        }
    }
    s_changed = true;
}

extern "C" void Input_SaveBindings(void)
{
    char path[512];
    if (!s_loaded || !s_changed || !UserPath(path, sizeof(path)))
        return;
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        Sys_Log("controls: cannot write %s", path);
        return;
    }
    for (int player = 0; player < INPUT_PLAYERS; player++) {
        for (int action = 0; action < INPUT_ACTION_COUNT; action++)
            fprintf(file, "%02x %02x%c", s_bindings[player].key[action][0], s_bindings[player].key[action][1],
                    action + 1 == INPUT_ACTION_COUNT ? '\n' : ' ');
    }
    fclose(file);
    memcpy(s_saved, s_bindings, sizeof(s_saved));
    s_fileExists = true;
    if (memcmp(s_pad, s_padSaved, sizeof(s_pad)) != 0 && UserPath(path, sizeof(path), "pad.amiga")) {
        if (FILE *padFile = fopen(path, "w")) {
            for (int action = 0; action < INPUT_ACTION_COUNT; action++)
                fprintf(padFile, "%03x%c", s_pad[action], action + 1 == INPUT_ACTION_COUNT ? '\n' : ' ');
            fclose(padFile);
            memcpy(s_padSaved, s_pad, sizeof(s_padSaved));
        } else {
            Sys_Log("controls: cannot write %s", path);
        }
    }
    s_changed = false;
}

// ---- controls pages: the two keyboard players, then the pads ---------------------

extern "C" int Input_GetProfileCount(void)
{
    return INPUT_PLAYERS + (s_padSeen ? 1 : 0);
}

extern "C" int Input_GetProfileKind(int profile)
{
    if (IsPadProfile(profile))
        return INPUT_PROFILE_GAMEPAD;
    return profile == 1 ? INPUT_PROFILE_KEYBOARD2 : INPUT_PROFILE_KEYBOARD;
}

extern "C" int Input_GetLastUsedProfile(void)
{
    return -1;
}

extern "C" const char *Input_GetProfileName(int profile)
{
    (void)profile;
    return "";
}

extern "C" void Input_GetBindingText(int profile, int action, char *text, int size)
{
    Load();
    if (text == NULL || size <= 0)
        return;
    text[0] = '\0';
    if (action < 0 || action >= INPUT_ACTION_COUNT)
        return;
    if (IsPadProfile(profile)) {
        for (int bit = 0; bit < (int)(sizeof(s_padButtonNames) / sizeof(s_padButtonNames[0])); bit++) {
            if ((s_pad[action] & (1u << bit)) == 0)
                continue;
            size_t used = strlen(text);
            snprintf(text + used, (size_t)size - used, "%s%s", used ? " / " : "", s_padButtonNames[bit]);
        }
        return;
    }
    if (profile < 0 || profile >= INPUT_PLAYERS)
        return;
    for (int k = 0; k < KEYS_PER_ACTION; k++) {
        unsigned char key = s_bindings[profile].key[action][k];
        if (key == 0)
            continue;
        const char *name = AmigaKey_DIKName(key);
        size_t used = strlen(text);
        snprintf(text + used, (size_t)size - used, "%s%s", used ? " / " : "", name ? name : "?");
    }
}

extern "C" int Input_GetSetting(int profile, int setting)
{
    (void)profile; (void)setting;
    return 0;
}

extern "C" void Input_SetSetting(int profile, int setting, int value)
{
    (void)profile; (void)setting; (void)value;
}

extern "C" void Input_RestoreDefaults(int profile)
{
    Load();
    if (IsPadProfile(profile)) {
        memcpy(s_pad, s_padDefaults, sizeof(s_pad));
        s_changed = true;
        return;
    }
    if (profile < 0 || profile >= INPUT_PLAYERS)
        return;
    s_bindings[profile] = s_defaults[profile];
    s_changed = true;
}

extern "C" void Input_BeginCapture(int profile, int action)
{
    Load();
    s_capturing = (IsPadProfile(profile) || (profile >= 0 && profile < INPUT_PLAYERS)) && action >= 0 &&
                  action < INPUT_ACTION_COUNT;
    s_capturePlayer = profile;
    s_capturePadBase = PadButtons();
    s_captureAction = action;
    s_captureStart = clock();
    AmigaSys_GetKeyState(s_captureBase);
}

extern "C" int Input_UpdateCapture(void)
{
    if (!s_capturing)
        return -1;
    unsigned char now[256];
    AmigaSys_GetKeyState(now);
    if (IsPadProfile(s_capturePlayer)) {
        // A pad button; Escape gives up, as for a controller elsewhere.
        const unsigned held = PadButtons();
        const unsigned pressed = held & ~s_capturePadBase;
        s_capturePadBase &= held;
        if (now[INPUT_KEY_ESCAPE] && !s_captureBase[INPUT_KEY_ESCAPE]) {
            s_capturing = false;
            return -1;
        }
        s_captureBase[INPUT_KEY_ESCAPE] = now[INPUT_KEY_ESCAPE];
        if (pressed != 0) {
            const unsigned button = pressed & (0u - pressed);   // the lowest one
            // A button bound to another driving action trades places with
            // this action's own.
            const unsigned previous = s_pad[s_captureAction];
            for (int other = 0; other < 9; other++) {
                if (other != s_captureAction && (s_pad[other] & button) != 0)
                    s_pad[other] = (s_pad[other] & ~button) | previous;
            }
            s_pad[s_captureAction] = button;
            s_changed = true;
            s_capturing = false;
            return 1;
        }
        if ((clock() - s_captureStart) / CLOCKS_PER_SEC >= 10) {
            s_capturing = false;
            return -1;
        }
        return 0;
    }
    for (int key = 1; key < 256; key++) {
        if (!now[key]) {
            s_captureBase[key] = 0;
            continue;
        }
        if (s_captureBase[key])
            continue;   // held since the capture began
        Bindings &bindings = s_bindings[s_capturePlayer];
        // A key bound to another driving action trades places with this one.
        unsigned char previous[KEYS_PER_ACTION];
        memcpy(previous, bindings.key[s_captureAction], sizeof(previous));
        for (int other = 0; other < 9; other++) {
            if (other == s_captureAction)
                continue;
            for (int k = 0; k < KEYS_PER_ACTION; k++) {
                if (bindings.key[other][k] == key)
                    bindings.key[other][k] = previous[0];
            }
        }
        bindings.key[s_captureAction][0] = (unsigned char)key;
        bindings.key[s_captureAction][1] = 0;
        s_changed = true;
        s_capturing = false;
        return 1;
    }
    if ((clock() - s_captureStart) / CLOCKS_PER_SEC >= 10) {
        s_capturing = false;
        return -1;
    }
    return 0;
}

extern "C" void Input_ReloadBindings(void)
{
    Load();
    memcpy(s_bindings, s_saved, sizeof(s_bindings));
    memcpy(s_pad, s_padSaved, sizeof(s_pad));
    s_changed = false;
}

extern "C" int Input_GetProfileAction(int profile, int action)
{
    Load();
    if (IsPadProfile(profile))
        return action >= 0 && action < INPUT_ACTION_COUNT && (PadButtons() & s_pad[action]) != 0 ? INPUT_FULL : 0;
    if (profile < 0 || profile >= INPUT_PLAYERS || action < 0 || action >= INPUT_ACTION_COUNT)
        return 0;
    return ActionDown(s_bindings[profile], action) ? INPUT_FULL : 0;
}

extern "C" void Input_ClearBinding(int profile, int action)
{
    Load();
    if (IsPadProfile(profile)) {
        if (action >= 0 && action < INPUT_ACTION_COUNT && s_pad[action] != 0) {
            s_pad[action] = 0;
            s_changed = true;
        }
        return;
    }
    if (profile < 0 || profile >= INPUT_PLAYERS || action < 0 || action >= INPUT_ACTION_COUNT)
        return;
    if (s_bindings[profile].key[action][0] == 0 && s_bindings[profile].key[action][1] == 0)
        return;
    s_bindings[profile].key[action][0] = 0;
    s_bindings[profile].key[action][1] = 0;
    s_changed = true;
}

extern "C" BOOL Input_IsClearPressed(void)
{
    return s_clearPressed;
}

extern "C" const char *Input_GetClearButtonName(void)
{
    return NULL;
}

extern "C" void Input_SetShownProfile(int profile)
{
    s_shownProfile = IsPadProfile(profile) || (profile >= 0 && profile < INPUT_PLAYERS) ? profile : -1;
}

extern "C" BOOL Input_HasForceFeedback(int profile)
{
    (void)profile;
    return FALSE;
}

extern "C" unsigned int Input_GetFeedbackStrength(int player)
{
    (void)player;
    return 0x8000;
}

// ---- raw keyboard and mouse ---------------------------------------------------------

extern "C" InputDevice *Input_OpenKeyboard(void)
{
    AmigaSys_InputInit();
    return &s_keyboard;
}

extern "C" InputDevice *Input_OpenMouse(void)
{
    return &s_mouse;
}

extern "C" void Input_CloseDevice(InputDevice *device)
{
    (void)device;
}

extern "C" void Input_SetMouseExclusive(InputDevice *device, int exclusive)
{
    (void)device;
    (void)exclusive;
}

extern "C" int Input_ReadKeyboard(InputDevice *device, BYTE keys[256])
{
    if (device == NULL || keys == NULL || device->kind != 1)
        return 0;
    AmigaSys_GetKeyState(keys);
    return 1;
}

extern "C" int Input_ReadMouse(InputDevice *device, InputMouseState *state)
{
    (void)device;
    if (state != NULL)
        memset(state, 0, sizeof(*state));
    return device != NULL;
}

extern "C" int Input_IsKeyDown(int key)
{
    return AmigaSys_IsKeyDown(key);
}

extern "C" void Input_GetKeyRepeat(DWORD *delay, DWORD *interval)
{
    if (delay != NULL)
        *delay = 500;
    if (interval != NULL)
        *interval = 33;
}

extern "C" const char *Input_GetKeyName(int key)
{
    return AmigaKey_DIKName(key);
}

extern "C" InputEffect *Input_CreateEffect(InputDevice *device, const InputEffectParams *params)
{
    (void)device;
    (void)params;
    return NULL;
}

extern "C" void Input_UpdateEffect(InputEffect *effect, const InputEffectParams *params)
{
    (void)effect;
    (void)params;
}

extern "C" void Input_StartEffect(InputEffect *effect)
{
    (void)effect;
}

extern "C" int Input_IsEffectPlaying(InputEffect *effect)
{
    (void)effect;
    return 0;
}

extern "C" void Input_DestroyEffect(InputEffect *effect)
{
    (void)effect;
}

extern "C" void Input_StopAllEffects(InputDevice *device)
{
    (void)device;
}

extern "C" void Input_SetAutocenter(InputDevice *device, int enable)
{
    (void)device;
    (void)enable;
}
