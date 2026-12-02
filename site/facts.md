# TriPhase Chorus: facts for the download page

Version 1.0.2 · by Proxi · MIT licence

## Description

TriPhase Chorus is a circuit model of the Kawai SX-240's "Ensemble", the triple-phase bucket-brigade chorus on the synth's ST-17 board. It is not a generic chorus with an SX-240 label. It models the board, with the component values taken from the service manual:
- three MN3009 BBD delay lines, each clocked at its own continuously moving rate;
- two three-phase LFOs: a slow chorus and a fast vibrato, each set 120° apart;
- the NE571 compander around the BBDs, and the original anti-aliasing and reconstruction filters;
- the board's stereo summing: left = a + b, right = b + c.

The result is the wide, shimmering, slightly noisy ensemble sound of early-80s string machines and polysynths. It runs on Akai MPC standalones, and on Mac and Windows as a plugin with a panel styled after the SX-240's front panel.

## Downloads (`downloads/`)

| File | For | What's inside |
|---|---|---|
| `TriPhase-Chorus-Windows-Setup.zip` | Windows 10 / 11 | `TriPhase Chorus Setup 1.0.2.exe` (one-click installer: VST3 + VST2, tests itself after installing) and `How to install.txt` |
| `TriPhase-Chorus-macOS.zip` | macOS 10.13+ | `TriPhase-Chorus-1.0.2.pkg` (installs VST3 + Audio Unit + VST2 for all users), the bundles for manual install, `INSTALL.txt` |
| `triphase-chorus-1.0.2-mpc.zip` | Akai MPC | The `Proxi - VST - TriPhase Chorus` folder for the `VST2 Plugins` folder on a drive, plus `INSTALL.txt` |

## Images and audio

- `panel@2x.png`: the plugin's panel at 2× (1800 × 628), rendered by the plugin's own drawing code.
- `icon-256.png`: the plugin/installer icon (a three-phase sine motif), 256 × 256.
- `../demo/*.mp3`: a synth-pad progression, dry and through six presets: SX-240 Ensemble, Ensemble Clean, Subtle Chorus, Wide Strings, Vibrato Shimmer, Dirty BBD. MP3 at 192 kbit/s, about 12 s each, rendered by the plugin itself.

## Parameters (11)

| Name | Range | Default | What it does |
|---|---|---|---|
| Output | −24 … +12 dB | 0 dB | Output level |
| Mix | 0–100 % | 100 % | Dry/wet (constant power). The SX-240's ensemble is fully wet |
| Depth | 0–200 % | 100 % | Modulation depth. 100 % = the factory calibration |
| Rate | 0.1–4 Hz | 0.66 Hz | Chorus LFO rate. The vibrato LFO always runs 10× faster, as on the board |
| Vibrato | 0–300 % | 100 % | Amount of the fast LFO. 100 % = the original mix |
| Delay | 1–6 ms | 1.94 ms | Centre BBD delay (sets the BBD clock) |
| Width | 0–150 % | 100 % | Stereo width. 100 % = the SX-240's L/R summing, 0 % = mono |
| Drive | −12 … +12 dB | 0 dB | Level into the board: above 0 dB the input stage saturates, audible from about +6 dB on loud sources; same loudness |
| Hiss | 0–300 % | 100 % | BBD noise. 100 % = the MN3009 datasheet level (buried by the compander); rises 20 dB per 100 % above that, to clearly audible hiss at 300 % |
| Compander | On / Off | On | The NE571 noise-reduction compander around the BBDs |
| Ensemble | On / Off | On | The SX-240's Ensemble button |

## Presets (8)

| Preset | Character |
|---|---|
| SX-240 Ensemble | The original, as calibrated at the factory |
| Ensemble Clean | The same without hiss |
| Subtle Chorus | 45 % mix, shallow, little vibrato |
| Wide Strings | Deeper, more vibrato, 150 % width |
| Slow Swirl | 0.25 Hz, deep, longer delay |
| Vibrato Shimmer | 2.5× vibrato |
| Long Chorus | 3.5 ms delay, chorus LFO only, 50 % mix |
| Dirty BBD | +9 dB drive, compander off, 2.5× hiss, 4 ms |

## Formats and hosts

| Platform | Formats | Notes |
|---|---|---|
| Akai MPC standalones | MPC plugin (VST2-based) | MPC OS 3.10.1 or later. Enable Preferences → Enhancements (Beta) → Enable Enhancements + External Plugin Support. Loads as an insert effect under External Plugins. |
| MPC Sample | Knob FX | Firmware 1.4.0 or later (MIDI Config → Dev Enhancements (Beta) → Custom Plug-In Support), installed via the microSD card. Knobs: Depth / Rate / Mix, with SHIFT: Vibrato / Delay / Drive. |
| macOS | VST3, Audio Unit, VST2 | Universal (Apple Silicon + Intel), macOS 10.13 or later. Logic Pro, GarageBand, MainStage (AU); Reason, Live, Cubase, Bitwig, Studio One, Reaper (VST3). |
| Windows | VST3, VST2 | 64-bit Windows 10 / 11. VST3: Reason 12.5+, Live, Cubase, FL Studio, Bitwig, Studio One, Reaper. VST2: older hosts, e.g. Reason 9.5–12.2. |

- The SX-240 panel is in the VST3 and AU on Mac, and in the VST3 and VST2 on Windows. The Mac VST2 shows the host's generic controls.
- Not supported: 32-bit hosts, AAX (Pro Tools), CLAP, Linux, and the Reason Rack Plugin (which doesn't load VSTs).
- CPU: about 1 % of one desktop core per instance.

## Windows requirements

- Windows 10 or 11, 64-bit. Intel/AMD PCs; ARM PCs with Windows 11 (the installer runs under emulation, and the VST3 includes a native ARM64 build).
- A 64-bit music program. Nothing else to install: the plugin uses only libraries that come with Windows 10/11.
- The installer asks for administrator permission once, because plugins go into `C:\Program Files\Common Files\VST3` (VST3) and `C:\Program Files\Common Files\Steinberg\VST2` (VST2).
- Uninstall: Settings → Apps → TriPhase Chorus → Uninstall.

### The installer is not code-signed

Windows SmartScreen warns the first time:
- English: "Windows protected your PC" → click **More info** → **Run anyway**.
- Swedish: "Windows har skyddat datorn" → click **Mer information** → **Kör ändå**.
- Then click **Yes** (Swedish: **Ja**) on the permission prompt, and **Install**.
- If there is no "Run anyway" button: right-click the .exe → Properties → tick **Unblock** → OK.
- Windows 11 with *Smart App Control* on may block it with no way past. Some virus scanners flag new unsigned programs.

### Mac

The .pkg is not signed with an Apple Developer ID:
- macOS 15 and later: open it, click Done, then System Settings → Privacy & Security → **Open Anyway**.
- macOS 14 and earlier: Control-click → Open → Open.

## Status (check before publishing)

- **MPC:** passes the SDK's host simulator (20/20 checks, about 0.7 % CPU on a desktop). No report from real MPC hardware in the build notes yet.
- **Mac:** the VST3 loaded and processed audio in Reason (1.0.0, before the panel existed). The panel, the AU and the VST2 have not been confirmed on a real Mac yet.
- **Windows:** 1.0.2 installs VST3 + VST2 and tests both on the PC right after installing. The first real install was on a PC with an older Reason, using VST2; I have reports that it works, but confirm before publishing.
- **Not signed:** neither the Windows installer nor the Mac package (see above).

## Licence and credits

- **Licence:** © 2026 Proxi, MIT licence. The source code is in this repository.
- **DSP:**
  - BBD model after M. Holters and J. Parker, "A Combined Model for a Bucket Brigade Device and its Input and Output Filters" (DAFx-18, 2018), clean-room implementation;
  - polyphase IIR half-band oversampling after Valenzuela and Constantinides (1983);
  - circuit values from the Kawai SX-240 service manual.
- **Built with:**
  - the MPC Plugin Builder SDK (inMusic Brands, MIT);
  - Steinberg's VST 3 interface headers (MIT);
  - the Zig / LLVM toolchain.
- **Panel text:** DejaVu fonts (Bitstream Vera licence).
- **Trademarks:**
  - "Kawai" and "SX-240" are trademarks of their owners; TriPhase Chorus is not affiliated with or endorsed by Kawai;
  - VST is a trademark of Steinberg Media Technologies GmbH;
  - Audio Units is a trademark of Apple Inc.;
  - MPC is a trademark of inMusic Brands.
