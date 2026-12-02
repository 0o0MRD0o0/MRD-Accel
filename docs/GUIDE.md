# MRD-Accel — user guide

Everything in the window, in the order it appears, and what to change when. If you only
read one section, read [First five minutes](#first-five-minutes) and
[Calibration](#calibration-card).

---

## First five minutes

1. **Install.** Run `MRD-Accel-Setup-<version>.exe`, accept UAC. The app opens in
   `preview` mode.
2. **Get filtering.** Install the [Interception driver](https://github.com/oblitum/Interception/releases)
   (`install-interception.exe /install`, elevated), reboot, and copy the x64
   `interception.dll` next to `MRD-Accel.exe`. `setup-interception.ps1` does the check and
   the copy for you. The pill in the top-right corner flips from `PREVIEW` to `FILTERING`.
3. **See what the field does.** Click **Load example** in the DIRECTIONAL FIELD card. The
   ring becomes a lopsided shape — gain is now higher in some directions than others.
   Move the mouse in a slow circle and watch the big number in the middle change.
4. **Make it yours.** Drag nodes on the ring until the shape matches where your aim is
   weak. **Reset 1.00×** puts it back to a neutral circle at any time.
5. **Measure instead of guessing.** Run the [calibration](#calibration-card), then press
   **Apply bias to field**.

---

## The window

```
+----------------------------------------------------------+
| MRD-ACCEL            directional sensitivity engine  [PILL]|
|                                                            |
|  +---------------------------+   +----------------------+  |
|  |  Directional field        |   | ENGINE               |  |
|  |  (the radar)              |   | CALIBRATION          |  |
|  |                           |   | DIRECTIONAL FIELD    |  |
|  |                           |   | ACCELERATION         |  |
|  +---------------------------+   | OUTPUT               |  |
|                                                            |
| default                                       1.00x · 0 in/s · 180° · 0 ev/s |
+----------------------------------------------------------+
```

**The pill** — `FILTERING` means packets are being modified. `PREVIEW` means they are only
being read: the radar, the numbers and the calibration all work, but your movement is not
changed. A user-mode program cannot consume a packet Windows has already delivered, so
`PREVIEW` is honest, not broken.

**The footer** — left is the profile name and the file it saves to. Right is live state:
current gain (`1.11×`), speed (`in/s`), direction in degrees (`180°`), and event rate
(`ev/s`).

---

## The field (left card)

A closed curve over compass angles. `0°` is up, `90°` right, `180°` down, `270°` left.
Radius is gain: a node at `90°` of `1.20×` makes rightward movement 20% faster.

| action | result |
|---|---|
| **drag a node** outward / inward | sets that direction's gain, clamped to `0.05× – 4.00×` |
| **hold Shift while dragging** | snaps to 0.05 steps |
| **right-click the chart** | resets every node to `1.00×` |
| **hover a node** | tooltip shows its exact angle and gain |

The big number in the middle is the gain being applied *right now*, for the direction you
are currently moving. The legend under the chart:

- **your field** — the solid polygon, what you have set.
- **neutral 1.00×** — the dashed circle, no change.
- **measured bias** — the dotted polygon, your calibration result. Only appears after you
  run the calibration task.

When the solid polygon sits on the dashed circle, the field is doing nothing.

---

## ENGINE card

| control | what it does |
|---|---|
| status line | `Interception · filtering` or `Preview — no filtering` |
| `800 dpi · 1000 Hz · output 800 · 1 device` | mouse DPI, polling rate, output DPI, number of devices seen |
| **Filter mouse input** | master on/off, same as `F8` |
| hint line | the three hotkeys |

If the status says `Preview` while you expected filtering, the driver or the DLL is
missing — see [Troubleshooting](#troubleshooting).

---

## CALIBRATION card

Measures how far you actually flick in each direction and compares it to how far you
should have. The result is a per-direction correction you can apply to the field.

**Running it**

1. Press **Start**. The left card switches from *Directional field* to *Calibration*.
2. A target appears somewhere on the ring. Flick toward it and **stop** — do not correct
   yourself.
3. When your movement settles, the distance you actually travelled is compared with the
   ring radius and recorded for that direction.
4. Repeat for 12 targets. That is one session; there are 3, so 36 flicks total.
5. Press **Stop** at any time to end early — what you have already measured is kept.

**What it records**

- A flick that never covers **35% of the ring radius** counts as a miss and is not
  sampled. Otherwise a twitch would be recorded as a 0.2× overshoot and poison that
  direction.
- Samples land in **36 direction bins** of 10° each. Bins between samples are interpolated.
- Repeats in the same bin move by 35% toward the new value, so the measurement converges
  instead of jumping.
- Confidence scales the result: one sample has a third of the authority of three. A single
  stray flick cannot own a direction.

**The buttons**

| button | what it does |
|---|---|
| **Start** / **Stop** | begins or ends the flick task |
| **Apply bias to field** | divides your current field by the measured bias, so directions you overshoot get softened and directions you undershoot get raised. Only enabled once there is data. |
| **Clear** | discards all measurements. Does not touch the field. |

The line under the title reads `vertical +0% · horizontal +0%` — a quick summary of the
measured asymmetry. `no data — run the flick task` means exactly that.

Calibration samples persist in `settings.json`, so the dotted polygon survives a restart.

---

## DIRECTIONAL FIELD card

| control | range | notes |
|---|---|---|
| **Nodes** | `8`, `16`, `32`, `64` | how many draggable points sit around the compass, evenly spaced from 0° |
| **Interpolation** | `linear`, `smooth`, `curved` | how the curve is drawn between nodes. `linear` is straight lines, `smooth` is a cosine ease, `curved` is a periodic Catmull-Rom that passes exactly through every node. `curved` is the default and the best-looking. |
| **Gain floor** | `0.02× – 1.00×` | the lowest value the interpolated curve may take. Stops a sharp notch between two nodes from collapsing toward zero and stalling your aim. |
| range readout | — | the current minimum and maximum of your field, e.g. `range 0.90× – 1.30×` |
| **Reset 1.00×** | — | every node back to neutral |
| **Load example** | — | writes a mild shape with a vertical/horizontal preference, so you can feel what a non-neutral field does before designing your own |

More nodes = finer control, more work to tune. Start at 8 or 16; 64 is for people who
have measured a specific asymmetry and want to chase it precisely.

---

## ACCELERATION card

This is RawAccel's acceleration stage, unchanged. It runs **before** the directional
field: acceleration scales by speed, the field scales by direction, and they compose.

| control | range | notes |
|---|---|---|
| **Mode** | `classic`, `jump`, `natural`, `synchronous`, `power`, `lut`, `none` | the curve family. `none` disables acceleration entirely and leaves only the field. `jump` is a gain that applies above a velocity threshold. `classic` and `power` are the traditional shapes; `natural` is smooth and monotonic; `synchronous` and `lut` are for imported RawAccel profiles. |
| **Gain curve (off = velocity)** | on / off | switches the meaning of the numbers below. On: the curve describes gain versus velocity. Off: it describes output versus input. Same fields, different reading — copy the setting from your RawAccel profile rather than guessing. |
| **Acceleration** | `0.0001 – 0.05` | how hard gain climbs with speed. Higher = reaches your cap sooner. |
| **Gain cap** | `1.01× – 5.00×` | the ceiling the acceleration curve may reach. |
| **Cap mode** | `in/out`, `input`, `output` | whether the cap limits the input speed, the output speed, or both. `output` is the common choice. |
| **Input offset** | `0 – 40` | velocity (in/s) below which there is no acceleration at all. Use it to keep slow, precise movement completely untouched. |
| **Smooth** | `0 – 1` | temporal smoothing on the gain value, so a fast flick does not step the gain abruptly. `0` is instant. |

If you do not want acceleration at all, set **Mode** to `none` and tune only the field.
That is a valid configuration — the field works on its own.

---

## OUTPUT card

The final stage, applied after acceleration and the field.

| control | range | notes |
|---|---|---|
| **Mouse DPI** | `400 – 3200`, step 100 | what your mouse reports. Set it to match your mouse, not what you want to feel. |
| **Output DPI** | `400 – 3200`, step 10 | the sensitivity the game receives. This is the knob for overall sensitivity: `output ÷ mouse` is the multiplier, so `1600 → 800` halves everything. |
| **Polling Hz** | `125`, `250`, `500`, `1000`, `2000`, `4000`, `8000` | your mouse's report rate. Must match the device or the packet timing is wrong. |
| **Lock packet interval** | on / off | forces a fixed interval between output packets instead of passing through whatever timing arrived. Smoother on some mice, adds latency on others. Off by default. |
| **Rotation** | `-180° – 180°` | rotates the whole field and the compass. Use it if you hold the mouse at an angle and want "up" to mean your up, not the desk's. |
| **Angle snap** | `0° – 45°` | quantises movement direction. `0` is off. Anything above zero rounds directions to the nearest step, which makes the field apply in blocks instead of smoothly — most people leave it at 0. |
| **Input smoothing** | `0 – 20 ms` | low-pass filter on the incoming movement. Adds latency; only useful if your sensor is noisy. |

**Sensitivity maths, once:** the multiplier your game sees is
`output DPI ÷ mouse DPI × acceleration gain × directional gain`. Everything else in the
app is one of those three factors.

---

## Hotkeys

| key | action |
|---|---|
| `F8` | toggle filtering on / off (same as the ENGINE toggle) |
| `F9` | show / hide the window |
| `F10` | reload `settings.json` from disk |

Closing the window writes the config and exits. There is no tray-only mode; the tray icon
mirrors the same toggle and exit.

---

## Profiles

One profile, stored as `settings.json`:

- next to `MRD-Accel.exe`, or
- `%LOCALAPPDATA%\MRD-Accel\settings.json` when the install folder is read-only (Program
  Files installs).

Edit it by hand if you like, then press `F10` to reload without restarting. On first run
the app looks for a RawAccel `settings.json` in the parent folders and imports the
acceleration profile, DPI and polling rate, so an existing curve carries over unchanged.

Full format is documented in the [README](../README.md#profile-format).

---

## What to change, by symptom

| symptom | change this |
|---|---|
| I overshoot flicks to the right | drag the `90°` node down to about `0.85×` |
| my vertical is slower than my horizontal | raise `0°` and `180°` above `1.00×` |
| the field feels like nothing | check the polygon is not sitting on the dashed circle, and that the pill says `FILTERING` |
| acceleration fights the field | set **Mode** to `none` and use the field alone |
| my overall sensitivity is wrong | adjust **Output DPI**, not the field |
| the shape is lumpy and unpredictable | fewer nodes, and raise **Gain floor** |
| I want the app to stop touching my mouse | `F8`, or untick **Filter mouse input** |

---

## Troubleshooting

**Pill says `PREVIEW` instead of `FILTERING`.**
The Interception driver is not installed, or `interception.dll` is not next to the exe.
Run `setup-interception.ps1`; it reports which of the two is missing.

**Windows SmartScreen blocks the installer.**
The build is unsigned. *More info → Run anyway*. Verify the SHA-256 from the release notes
against your download.

**Settings do not persist.**
The install folder is read-only, so the app writes to
`%LOCALAPPDATA%\MRD-Accel\settings.json` instead. Both locations are valid; `F10` reloads
whichever one is in use.

**Calibration says `no data — run the flick task`.**
Nothing has been sampled yet. Press **Start** and complete at least a few targets. Flicks
shorter than 35% of the ring radius are discarded as misses.

**Calibration is not improving my aim.**
Measured bias only helps if it is applied: press **Apply bias to field** after the
sessions, then re-test. If the bias is tiny (`±2%`), leave the field neutral — you are
chasing noise.

**The app closed and my mouse feels odd.**
Kill any leftover `MRD-Accel.exe` from Task Manager. The driver re-injects packets, so a
half-dead process is the only state that can leave input stuck.
