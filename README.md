<p align="center">
  <img src="docs/logo.jpeg" width="320" alt="OpenCMR2 logo">
</p>

# OpenCMR2 for AmigaOS / PiStorm

A native AmigaOS 3.2 port of [OpenCMR2](https://github.com/pablocpas/OpenCMR2),
the open reimplementation of **Colin McRae Rally 2.0** (PC, 2000). It runs the
original game code natively on a PiStorm-accelerated Amiga, with a MiniGL (or
GLES2) renderer, AHI sound and keyboard controls. There is no emulation.

> [!WARNING]
> This repository contains no game assets. You need your own copy of the
> original PC version of Colin McRae Rally 2.0 to play.

## What works

- The intro and country movies and the menus
- Driving the stages with the keyboard, with the HUD and sound
- Music in the menus and the arcade race
- Saving and loading games
- Network races over TCP/IP with other OpenCMR2 players (tested against the
  Linux version)
- Fullscreen on an RTG screen, or a window on Workbench

## Requirements

- AmigaOS 3.2
- A PiStorm running Emu68 (the game is built for a 68040 with FPU). Tested
  only on a PiStorm32 with Emu68 1.1 beta on a CM4 (4 GB) at stock clock; it
  has not been tested on a real 68040/68060 or other accelerators.
- An RTG card mode with 32-bit colour, 640x480 or larger
- AHI (without AHI the game runs silently)
- For network play: a TCP/IP stack with bsdsocket.library 4 or newer
  (Roadshow, Miami or Genesis)
- `minigl.library` 29.1 or newer in `LIBS:` (not included; version 29.0 does
  not work)
- Optional, for the GLES2 renderer: ogles2.library 1.3.3 or newer
- The original PC installation of Colin McRae Rally 2.0

## Installing

1. Download `OpenCMR2-amiga-<version>.lha` from the
   [releases](https://github.com/mariuszk911/OpenCMR2/releases) page and
   extract it with `lha x`.
2. Make a **copy** of your PC installation on an Amiga drive. Do not use your
   only copy: the Amiga version writes its settings and driver profiles in its
   own format, which the PC version cannot read. Saved games are kept apart
   from PC saves, and PC saves are never changed.
3. Copy `opencmr2`, `opencmr2.info` and the `shaders` drawer into that copy,
   next to the game data.
4. Start the game from its icon, or from a Shell in that drawer:

   ```
   opencmr2
   ```

The first start resets the game's configuration once. This is expected.

## Playing

The game is played with the keyboard; keys are set in the game's own
controller menu. The mouse is not used. Ctrl-C in the Shell, or the window's
close gadget, quits like the menu's Quit.

Joysticks, gamepads and wheels are not supported yet, and there is no force
feedback.

## Settings

`opencmr2.ini`, next to the game, holds the port's own settings. The game's
options are set in its menus.

```ini
[video]
fullscreen = 1
renderer = minigl
cube_faces_per_frame = 1
```

| Setting | Meaning |
| --- | --- |
| `fullscreen` | `1` opens a screen, `0` a window on Workbench. |
| `renderer` | `minigl` (default) or `gles2`. `gles2` needs ogles2.library; the game falls back to MiniGL when GLES2 cannot start. |
| `frame_meter` | MiniGL only: `1` shows FPS and average frame time in milliseconds in the top-left corner; default `0`. |
| `render_log` | MiniGL diagnostics in `opencmr2.log`: `0` off (default), `1` model reads, failed texture uploads and GL errors, `2` also every texture upload, every GL error after a draw and the driver's limits. See [MiniGL diagnostics](docs/AMIGA_PORT.md#minigl-diagnostics). |
| `cube_faces_per_frame` | GLES2 only: how many faces (1-6) of the car's reflection map are redrawn each frame. `6` is the original behaviour and is slow. |

A joystick or CD32 pad drives a player through lowlevel.library (40 or
newer), next to the keyboard: left/right steer, up accelerates, down brakes,
fire (red) is the handbrake and confirms in the menus. A CD32 pad adds: blue
back, yellow camera, green look back, the shoulder buttons shift up (right)
and down (left), play pauses. Options, Controls shows a Gamepad page once a
pad has been seen, where the buttons are bound like keys (Escape gives up,
Delete clears; the dead zone, curve and rumble settings do nothing on these
digital pads). The pads share these bindings; they are kept in `pad.amiga`.
Under `[input]` in `opencmr2.ini`:

| Setting | Meaning |
| --- | --- |
| `joyport` | Player 1's port: `1` the joystick port (default), `0` the mouse port, `-1` none. |
| `joyport2` | Player 2's port, the same values; default `-1`. With one player, player 1 also takes it. |
| `joytype`, `joytype2` | `auto` (default), `pad` or `joystick`: force the type when a CD32 pad is not recognised. |

To choose the fullscreen screen mode yourself, add the tool type
`PICKVIDEOMODE` to the game's icon, or start it from a Shell with the
argument `PICKVIDEOMODE`. A screen mode requester opens at every start while
the tool type is there; the chosen mode is stored as `mode_id`, `mode_width`
and `mode_height` and is then the only fullscreen resolution (MiniGL
renderer). Remove those three lines to return to the automatic choice.

Network settings (`[net]`) and how to host or join a race are described in
[docs/NETWORK.md](docs/NETWORK.md).

## Known differences from the PC version

- MiniGL renderer: no car reflections. The GLES2 renderer draws them, but has
  no distance fade.
- No 3D sound effects (AHI has none).
- Settings, profiles and saved games are not shared with the PC version.

## Reporting problems

The game writes `opencmr2.log` next to itself. Please attach it to any
[issue](https://github.com/mariuszk911/OpenCMR2/issues) you open, together
with your Amiga setup (PiStorm model, CPU, RTG mode, AHI driver).

## Building from source

The port is cross-compiled on Linux with Bebbo's m68k-amigaos GCC against the
PiStorm3D, ogles2 and AHI SDKs, which are downloaded, not included here.
Release archives are built by GitHub Actions for every version tag. See
[docs/AMIGA_PORT.md](docs/AMIGA_PORT.md) for the toolchain, build and
packaging, and [AGENTS.md](AGENTS.md) for the contribution rules. The original
OpenCMR2 README for the Linux, Windows, macOS and Android builds is kept in
[README.upstream.md](README.upstream.md).

## Licence

OpenCMR2 is free software under the GNU General Public License version 3
(see [LICENSE](LICENSE)). Colin McRae Rally 2.0 and its data belong to their owners.
This project is not affiliated with Codemasters.
