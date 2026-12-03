<p align="center"><img src="docs/icon.png" width="96" alt="MRD-Accel"></p>

# MRD-Accel

Directional mouse sensitivity for Windows. Same acceleration pipeline as RawAccel,
extended so that gain is a function of the direction you are moving, not just X and Y.

The field is a closed curve over compass angles: 0° up, 90° right, 180° down, 270° left.
Every node can be dragged. Between nodes the curve is interpolated, so 45°, 135°, 225°,
315° and everything between get their own multiplier.

![MRD-Accel - the directional gain field at full screen, 16 nodes, Interception backend filtering](docs/app-field.png)

▶ **[Watch the 5-minute walkthrough](https://github.com/0o0MRD0o0/MRD-Accel/releases/download/v1.0.0/MRD-ACCEL.mp4)** — install, the field, calibration, and what each card does.

Download: [Releases](../../releases/latest) - or build it yourself: `bin\MRD-Accel.exe`.

**New here?** Read the [user guide](docs/GUIDE.md) — every card in the window, what each
slider does, and how to run the calibration task. It is the difference between installing
this and getting anything out of it.

---

## Which games does this help with?

The field is per-direction, so it pays off wherever your flicks are asymmetric — you
overshoot left but undershoot right, or your vertical is slower than your horizontal.
It filters the raw mouse device, so any Windows game that reads raw input gets the same
treatment. There is no per-game profile to maintain.

| game | where directional gain earns its keep |
|---|---|
| **Counter-Strike 2** | flick and counter-strafe aim, vertical recoil control |
| **Valorant** | one-tap flicks and spray transfer — identical gain in every direction is not how hands work |
| **Rainbow Six Siege** | wide horizontal swings around corners, small vertical holds |
| **Call of Duty / Warzone** | tracking and recoil, where vertical and horizontal want different gains |
| **Apex Legends** | close-range tracking with asymmetric strafe |
| **Aim Lab / KovaaK's** | measure the asymmetry first, correct it, re-test |
| **GTA VI and anything else on Windows** | same pipeline — the filter sits under the game, not inside it |

This is not a cheat and not an overlay: it never reads or writes game memory, never
touches the game process, and has no injection. It filters mouse packets at the driver
level, the same way RawAccel does. Check your game's terms before running any input
filter — that is true of every tool in this category.

## Install

Grab **`MRD-Accel-Setup-<version>.exe`** from the
[latest release](../../releases/latest) and run it. Windows 10/11 x64, nothing else
required — single file, static CRT, no redistributable, no loose DLLs to place by hand.

- Installs to `%ProgramFiles%\MRD-Accel` by default.
- Start Menu entry always; desktop shortcut if you leave the box ticked.
- Registers an uninstaller in *Apps & features* and under
  `HKCU\Software\Microsoft\Windows\CurrentVersion\App Paths`.
- Closes a running MRD-Accel before replacing files, then relaunches it.
- Config lives in `settings.json` next to the exe, or in
  `%LOCALAPPDATA%\MRD-Accel\settings.json` when the install folder is read-only.

Silent install, custom path, silent uninstall:

```bat
MRD-Accel-Setup-1.0.0.exe /S /NOLAUNCH /D=C:\Tools\MRD-Accel
"%ProgramFiles%\MRD-Accel\uninstall.exe" /S
```

The Interception driver is **not** bundled — the setup offers to open its release page.
Until you install it, the app runs in `preview` mode. See
[Installing the Interception backend](#installing-the-interception-backend).

### Unsigned build

The setup carries no Authenticode signature, so SmartScreen shows
*Windows protected your PC* — choose **More info → Run anyway**. A handful of engines
also return generic machine-learning verdicts (`Trojan:Win32/Wacatac` and friends) that
fire on any unsigned installer which drops an executable; these are not behavioural
detections. Check the SHA-256 in the release notes against your download before running
it:

```powershell
Get-FileHash .\MRD-Accel-Setup-1.0.0.exe -Algorithm SHA256
```

## What it does

- Ports RawAccel's acceleration math 1:1 — classic (gain + legacy), jump, natural,
  synchronous, power, lookup and none — including domain/range weights, whole vs
  by-component, lp-norm distance, speed clamp, angle snap, rotation, and the
  fractional-carry output stage.
- Adds an angular gain field applied at the output stage, after acceleration and
  alongside the DPI adjust. It scales what leaves the filter, it does not change the
  measured input speed, so the acceleration curve behaves exactly as it did before.
- Measures your own overshoot per direction with an in-app flick task and overlays the
  result on the same radar as a dashed polygon.

## Backends

| mode | what happens | when |
|---|---|---|
| `interception` | mouse packets are received before Windows sees them, transformed, and re-injected | `interception.dll` + driver installed |
| `preview` | raw input is read for the charts and calibration only; nothing is modified | default when the driver is absent |

Preview is a real mode, not a stub: the radar, the calibration task and every number in
the UI are driven by your actual mouse. It simply cannot change movement, because a
user-mode hook cannot consume the packet that Windows already delivered — doing it with
Raw Input plus `SendInput` would double your movement instead of scaling it.

### Which games does this help with?

The field is per-direction, so it pays off wherever your flicks are asymmetric — you
overshoot left but undershoot right, or your vertical is slower than your horizontal.
It filters the raw mouse device, so any Windows game that reads raw input gets the same
treatment. There is no per-game profile to maintain.

| game | where directional gain earns its keep |
|---|---|
| **Counter-Strike 2** | flick and counter-strafe aim, vertical recoil control |
| **Valorant** | one-tap flicks and spray transfer — identical gain in every direction is not how hands work |
| **Rainbow Six Siege** | wide horizontal swings around corners, small vertical holds |
| **Call of Duty / Warzone** | tracking and recoil, where vertical and horizontal want different gains |
| **Apex Legends** | close-range tracking with asymmetric strafe |
| **Aim Lab / KovaaK's** | measure the asymmetry first, correct it, re-test |
| **GTA VI and anything else on Windows** | same pipeline — the filter sits under the game, not inside it |

This is not a cheat and not an overlay: it never reads or writes game memory, never
touches the game process, and has no injection. It filters mouse packets at the driver
level, the same way RawAccel does. Check your game's terms before running any input
filter — that is true of every tool in this category.

## Installing the Interception backend

The filter runs through the Interception driver (a signed keyboard/mouse filter driver).
Nothing in this repo ships it.

1. Get the driver from https://github.com/oblitum/Interception/releases and run
   `install-interception.exe /install` from an elevated prompt. Reboot.
2. Copy the x64 `interception.dll` next to `MRD-Accel.exe` (in `bin\`). The app also
   falls back to a `interception.dll` already on `PATH`.
3. Start MRD-Accel. The header pill switches from `PREVIEW` to `FILTERING`.

`setup-interception.ps1` checks all of this for you:

```powershell
powershell -ExecutionPolicy Bypass -File setup-interception.ps1
```

It reports whether the `interception` service exists, whether the DLL is reachable, and
copies it into `bin\` if you point it at the folder you extracted.

If the service is missing, the app stays in preview and says so in the ENGINE card —
it never pretends to be filtering.

## The field

- **Drag a node** radially to set its gain. Values clamp to 0.05–4.00.
- **Shift while dragging** snaps to 0.05 steps.
- **Right-click the chart** resets every node to 1.00×.
- **Nodes** — 8, 16, 32 or 64, evenly spaced from 0°.
- **Interpolation** — `linear`, `smooth` (cosine), `curved` (periodic Catmull-Rom,
  the default; it passes exactly through every node).
- **Gain floor** — the lowest value the interpolated curve may take, so a sharp notch
  between two nodes cannot collapse to zero.

A node at 90° of 1.20× means rightward movement is 20% faster than neutral. The
neutral circle is dashed; the field polygon is solid. When they coincide, the field is
doing nothing.

## Calibration

`Start` runs three sessions of twelve targets. A target appears on the ring; flick
toward it and stop. Once movement settles, the distance you actually travelled is
compared against the ring radius and recorded for that direction.

- A flick that never covers 35% of the ring counts as a miss and is not sampled —
  otherwise a twitch would be recorded as a 0.2× overshoot and poison the sector.
- Each of the 36 direction bins shrinks toward neutral by confidence: one sample has
  a third of the authority of three. A single stray flick cannot own a direction.
- `Apply bias to field` divides the field by the measured bias, so directions you
  overshoot get softened. `Clear` discards the measurements.

Bias, bins and counts persist in `settings.json`, so the overlay survives a restart.

## Hotkeys

| key | action |
|---|---|
| `F8` | toggle filtering on/off |
| `F9` | show/hide the window |
| `F10` | reload `settings.json` from disk |

Closing the window writes the config and exits. There is no tray-only mode; the tray
icon mirrors the same toggle and exit.

## Profile format

`settings.json` next to the exe:

```jsonc
{
  "version": 1,
  "profile": {
    "name": "default",
    "output_dpi": 900,
    "degrees_rotation": 0,
    "degrees_snap": 0,
    "dir_count": 16,              // nodes around the compass
    "dir_interp": 2,              // 0 linear, 1 smooth, 2 curved
    "dir_floor": 0.05,
    "dir_gain": [1.0, ...],       // dir_count entries, node k at k*360/dir_count
    "accel_x": { "mode": "jump", "acceleration": 0.005, "cap": { "x": 3.3, "y": 4.0 } },
    "accel_y": { ... }
  },
  "device": { "enabled": true, "dpi": 1600, "poll_rate": 1000, "poll_lock": false },
  "backend": "interception",
  "calibration": { "ratio": [...36], "count": [...36] }
}
```

On first run the app looks for a RawAccel `settings.json` in the parent folders and
imports the acceleration profile, DPI and polling rate, so an existing curve carries
over unchanged.

## Build

Needs MSVC (VS 2022/2026 with the C++ desktop workload). No external libraries; GDI+
and the Win32 SDK are the only dependencies.

```bat
build.bat
```

Compiles `bin\MRD-Accel.exe` and then builds and runs `bin\selftest.exe`, which checks
the acceleration math, the field interpolation, DPI handling, fractional carry and
calibrator convergence. The build fails if the selftest fails.

## Verification status

Verified by building and running on this machine:

- selftest: 13 checks, all passing — field node hits, wraparound, neutral/disabled,
  jump gain below and above threshold, direction composition, 1:1 DPI, fractional
  carry, calibrator convergence.
- the app renders and runs; the radar, cards and calibration view were exercised
  end to end, and a synthetic flick sweep produced real samples and a bias overlay.
- calibration bins round-trip through `settings.json`.

Not verified:

- the Interception path was never executed here — the driver is not installed on this
  machine, so `filtering` mode is code-complete and dynamically loaded but unrun. The
  engine degrades to preview instead of failing.
- no kernel driver is included. RawAccel's own signed `rawaccel.sys` cannot be reused,
  because its gain is a function of speed only; per-direction gain would have to live
  in a new driver, and the WDK is not installed here.

## FAQ

**Is this a cheat?** No. No memory reads, no injection, no overlay, no game process
access. It filters mouse packets in the driver, like RawAccel.

**How is this different from RawAccel?** RawAccel's gain is a function of speed.
MRD-Accel adds a stage after acceleration that scales output by the angle you are moving
in. Your curve is unchanged; the field rides on top of it.

**Does it work without the Interception driver?** Yes, in `preview` mode â€” every number
on screen is driven by your real mouse, but movement is not modified.

**Will it work in CS2 / Valorant / Siege / Warzone / Apex / Aim Lab?** It works on the
raw mouse device, so any Windows game that reads raw input gets the same treatment.

**Does it support a 1000 Hz mouse?** Yes, with an optional polling-rate lock.

**Why does SmartScreen warn me?** The build is not code-signed yet. More info â†’ Run
anyway, and check the SHA-256 published in the release notes.
