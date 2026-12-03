# TriPhase Chorus (Proxi)

A circuit model of the **Kawai SX-240 "Ensemble"**, the triple-phase bucket-brigade chorus on the SX-240's ST-17 board. It runs as an insert effect on Akai MPC standalones (including the MPC Key 37) and as a desktop plugin: VST3, Audio Unit and VST2 on the Mac, VST3 and VST2 on Windows, all with an SX-240 style panel.

It models the board itself, not a generic chorus:

- three MN3009 BBDs (256 stages) clocked at their own, continuously varying rates;
- the board's real anti-aliasing and reconstruction filters, built from the service-manual component values;
- two three-phase LFOs: rings of three CD4049 inverters, simulated as circuits, giving ~0.66 Hz chorus plus ~6.6 Hz vibrato with phases 120° apart;
- the NE571 compander wrapped around the BBDs;
- the board's output summers: left = BBD a + b, right = BBD b + c.

The design notes and research are in [RESEARCH.md](RESEARCH.md).

## Building from source

This project is a plugin folder for the [MPC Plugin Builder SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk), whose framework, Zig toolchain and host simulator it builds with. Clone it into the SDK's `plugins` folder under this exact name:

```bash
git clone https://github.com/inmusic-software/mpc-plugin-builder-sdk
git clone https://github.com/mansj/triphase-chorus "mpc-plugin-builder-sdk/plugins/TriPhase Chorus"
cd mpc-plugin-builder-sdk
python3 tools/build.py "plugins/TriPhase Chorus"                  # MPC (also installs the toolchain on first run)
.sdk-tools/host_sim "plugins/TriPhase Chorus/build/native/triphase-chorus.so" test   # .dylib on macOS, .dll on Windows
python3 "plugins/TriPhase Chorus/build_mac.py"                    # macOS: VST3 + AU + VST2 + .pkg
python3 "plugins/TriPhase Chorus/build_windows.py"                # Windows: VST3 + VST2 + Setup.exe
```

All of it cross-compiles from Linux, macOS or Windows. The outputs land in `build/` and `dist/`. Ready-made downloads and material for the download page are in [`site/`](site/).

## Install on the MPC

1. Copy the folder `build/Proxi - VST - TriPhase Chorus/` into a folder named exactly `VST2 Plugins` at the top level of a USB drive or SD card.
2. The MPC needs **MPC OS 3.10.1 or later**.
3. Turn plugins on in **Preferences → Enhancements (Beta)**: enable **Enable Enhancements** and **External Plugin Support**.
4. Load it as an insert effect. It is listed under External Plugins.

The folder contains both the 32-bit (`arm32`) and 64-bit (`arm64`) libraries, and each MPC loads the one that matches its CPU.

**The MPC screen** (`ui.json`) matches the desktop panel: black, with white section bars and red controls. The first three columns are the three Q-Link groups: **MODULATION** (Depth, Rate, Vibrato, Delay), **CHARACTER** (Width, Drive, Hiss, Compander) and **LEVEL** (Mix and Output faders). Ensemble (the SX-240's on/off button) is left off the MPC screen, because the MPC's own effect bypass does the same; it is still saved and automatable. The fourth column carries the PROXI and TRIPHASE CHORUS lettering. The eight programs are in the MPC's own preset selector. The background is `assets/mpc_background.png`, drawn by `python3 desktop/tools/make_mpc_background.py` from `site/panel@2x.png` (needs Pillow). The MPC shows its standard "External plugin" icon for every third-party plugin, so the plugin has no icon of its own there.

**MPC Sample** (firmware v1.4.0 or later):
- **Enable plugins:** MIDI Config → Dev Enhancements (Beta) → turn on Dev Enhancements (Beta), then Custom Plug-In Support.
- **Install:** copy the same folder to `VST2 Plugins` on the microSD card in SD Card Access mode.
- **Where to find it:** it appears as a Knob FX at the bottom of the FX Select list.
- **Knobs:** Depth / Rate / Mix; with SHIFT held: Vibrato / Delay / Drive.
- **Other parameters:** they stay at the "SX-240 Ensemble" program's values.

## Install on a Mac (VST3 + Audio Unit + VST2)

Open **`build/mac/TriPhase-Chorus-1.0.3.pkg`**. It installs for all users:
- the **VST3** to `/Library/Audio/Plug-Ins/VST3`, for Reason, Cubase, Live, Bitwig, Studio One, Reaper and others;
- the **Audio Unit** to `/Library/Audio/Plug-Ins/Components`, for Logic Pro, GarageBand, MainStage, Live and others;
- the **VST2** to `/Library/Audio/Plug-Ins/VST`, for hosts that still load VST2.

In **Reason**, quit and restart it after installing, because it scans for plugins at launch. The plugin is under Effects → Proxi. If both the VST3 and the VST2 show up, you can hide one in Preferences → Plugins.

Both are universal (Apple Silicon and Intel), macOS 10.13 or later. In Logic Pro it is under **Audio Units → Proxi → TriPhase Chorus**. Use it in Stereo, or Mono → Stereo on a mono channel (the SX-240 ensemble is mono in, stereo out).

The installer and the three plugins are signed with Proxi's Apple **Developer ID** and **notarized** by Apple, so macOS opens the .pkg without a Gatekeeper warning.

What the installer does (its `postinstall` script):
1. copies the three bundles into place (their signatures and notarization tickets come with them);
2. clears the quarantine flag;
3. removes a copy of the VST you installed by hand earlier, so it doesn't show up twice;
4. restarts the Audio Unit registry, so Logic sees the plugin without a reboot.

A log goes to `/tmp/TriPhaseChorus-install.log`. `build/mac/TriPhase-Chorus-macOS.zip` holds the .pkg, both bundles and `INSTALL.txt` with manual-install and uninstall steps.

How it is built: `python3 "plugins/TriPhase Chorus/build_mac.py"`.
- **Signing (macOS):** the bundles are signed with "Developer ID Application" (hardened runtime), notarized with `notarytool` and stapled; then the .pkg is built with `pkgbuild`/`productbuild`, signed with "Developer ID Installer", notarized and stapled. It needs both certificates in the keychain and a notarytool keychain profile named `proxi-notary` (set `NOTARY_PROFILE` to use another): `xcrun notarytool store-credentials proxi-notary --apple-id <email> --team-id <team>`. `--no-notarize` signs only; `--no-sign` (and any build on Linux or Windows) makes the old unsigned installer, which signs the plugins ad hoc on the target Mac and needs "Open Anyway" the first time.
- **One binary for all three formats:** a single universal binary is cross-compiled with the SDK's Zig toolchain from `desktop/desktop_plugin.cpp` and serves as the VST2, the AU and the VST3.
- **The VST3 wrapper** (`desktop/vst3_wrapper.cpp`) is a standard processor + controller VST3 built on Steinberg's interface headers only (VST 3.8.1, MIT licence, vendored in `desktop/vst3sdk/`). It passes Steinberg's own validator: 47/47 tests, and 537/537 in extensive mode (run on a Linux build of the same code).
- **The AU wrapper** (`desktop/au_wrapper.cpp`) is a clean-room Audio Unit v2 implementation around the same DSP object the MPC build uses.
- **No Apple SDK needed:** CoreFoundation and AudioToolbox are looked up at run time.
- **The installer** is written directly in the macOS package format (xar), because `pkgbuild` exists only on macOS.
- **Tests:** `desktop/au_test.cpp` runs the AU through an auval-style test on any OS (365 checks: properties, parameters, presets, state save/restore, channel configurations, sample rates, render errors, bypass, notifications, no CoreFoundation leaks).

**Status:** the VST3 loads and processes audio in Reason on a Mac (confirmed with 1.0.0, before the editor existed). The editor, the AU and the VST2 have not been confirmed on a Mac yet. The AU was tested through a simulated host, the VST3 with Steinberg's validator, and the package with an independent reader (libarchive). If Logic rejects the AU, run `auval -v aufx PgND Prxi` in Terminal and send the output.

### The editor (VST3 and Audio Unit)

![TriPhase Chorus editor](desktop/editor.png)

The VST3 (Reason, Cubase, Live, ...) and the Audio Unit (Logic, GarageBand, MainStage, ...) open a panel styled after the SX-240's front panel: matte black, silver rules, white header bars, tall buttons with LED windows, a round DATA ENTRY dial, an "IDENTIFIER" display with red 16-segment LEDs, two vertical faders, speckled end cheeks and a striped logotype. It does not use the Kawai name or logo.

- **Parameter buttons** (MODULATION / CHARACTER): click to select (the display shows it), drag up or down to change, double-click (or Cmd-click) for the default. Hold Shift for fine control; the mouse wheel works too.
- **DATA ENTRY dial:** drag or scroll to change the selected parameter. **◀ ▶** select the previous or next parameter, **▲▼** step it up or down.
- **MIX / OUTPUT faders**, **ENSEMBLE** (the SX-240's own on/off button) and **COMPANDER** switches, and **PROGRAM MEMORY 1–8** load the factory programs (listed along the bottom strip).

How it works:
- **Rendering:** the panel draws itself with a small anti-aliased software renderer (`desktop/ui_canvas.h`, `desktop/ui_panel.h`) at 2× for Retina. Text comes from glyphs pre-rendered from DejaVu fonts (Bitstream Vera licence, `desktop/tools/make_ui_assets.py` → `desktop/ui_assets.h`).
- **macOS layer:** a thin layer (`desktop/ui_mac.h`) shows it in an NSView through the Objective-C runtime, so it builds without Apple's SDK.
- **AU view lookup:** for the Audio Unit, hosts find the editor through `kAudioUnitProperty_CocoaUI`. That needs a class compiled into the bundle, so the `.component` gets its own build with a small Objective-C view factory (`desktop/au_cocoa_view.m`, linked against `desktop/libobjc.tbd`).
- **AU edits:** these go through `AUParameterSet` between begin/end gesture events, so Logic records automation (touch mode included). Program buttons set the AU's preset, so the host's preset menu follows.
- **Tests:** `desktop/ui_test.cpp` renders it to images and tests the controls on any OS.

The Mac VST2 has no custom editor (VST2 hosts show their parameter list); on Windows the VST2 has the same panel (see below).

## Install on Windows (VST3 and VST2)

`python3 "plugins/TriPhase Chorus/build_windows.py"` (runs on any OS) builds:

- **`build/windows/TriPhase-Chorus-Windows-Setup.zip`**: the one-click installer `TriPhase Chorus Setup 1.0.3.exe` plus a plain-language `How to install.txt`. This is the one to give to people.
- `build/windows/TriPhase-Chorus-Windows-VST3.zip`, for installing by hand: the `TriPhase Chorus.vst3` bundle (64-bit Intel/AMD in `Contents/x86_64-win`, ARM64 in `Contents/arm64-win`) and `VST2/TriPhase Chorus.dll`.

**Which format:** VST3 for Reason 12.5 and newer and most current DAWs. VST2 for hosts without VST3, notably **Reason 9.5 to 12.2**. The VST2 file is the same 64-bit DLL as the VST3: on Windows its `VSTPluginMain` is wrapped by `desktop/vst2_editor.h`, so VST2 hosts also get the SX-240 panel, with knob moves sent to the host as automation. (The Mac VST2 has no editor; Mac hosts use the VST3 or AU.) A host that reads both formats lists the plugin twice; use the VST3.

**With the installer:** double-click it. If SmartScreen says "Windows protected your PC" (Swedish: "Windows har skyddat datorn"), click *More info* → *Run anyway* (*Mer information* → *Kör ändå*). Click *Yes* on the permission prompt, then *Install*. Wait a few seconds for the test, then restart Reason. To update, run a newer Setup. To remove it, go to Settings → Apps → TriPhase Chorus → Uninstall (or run Setup again and click *Uninstall*).

The installer (`desktop/installer/setup_win.cpp`) is a small native Win32 program (x64, so on ARM PCs it runs under Windows 11's emulation). The plugin DLLs are embedded in it as resources, and it shows a picture of the panel drawn by the plugin's own UI code. It:

- installs the VST3 bundle to `C:\Program Files\Common Files\VST3\TriPhase Chorus.vst3`;
- installs the VST2 plugin to `C:\Program Files\Common Files\Steinberg\VST2\TriPhase Chorus.dll`, one of the folders Reason scans by default;
- **then tests what it installed** (`desktop/installer/probe.h`). It loads each format in a separate process, the way a DAW does: VST3 factory, processor, 2 s of audio, state, controller, editor; VST2 open, audio, chunk, editor. Each editor is opened in an invisible window. A crash or hang is caught and reported, never fatal. The result is a plain "Done!" or "found a problem: please send a photo of this window", with step-by-step details under *Show test details*;
- copies itself to `C:\Program Files\Proxi\TriPhase Chorus\Uninstall TriPhase Chorus.exe` and registers that in Settings → Apps;
- copes with an old version still loaded in a running DAW: it renames the old file, installs the new one (used after the DAW restarts) and deletes the old one at the next reboot;
- retries if a virus scanner briefly holds the new file, and never leaves the plugin half-installed;
- also runs from the command line: `/S` installs silently, `/uninstall [/S]` removes, and `/check vst3` or `/check vst2` runs one test, printing to stdout.

It is not code-signed, so SmartScreen warns about it, and Windows 11 with *Smart App Control* switched on may block it outright. In that case use the manual zip.

**By hand:** copy the **whole folder** `TriPhase Chorus.vst3` into `C:\Program Files\Common Files\VST3\`, and/or `TriPhase Chorus.dll` into `C:\Program Files\Common Files\Steinberg\VST2\`, then restart the DAW. In older Reason, *Edit → Preferences → Advanced → VST Plugin Folders* must list (and tick) the VST2 folder.

Both formats show the same SX-240 panel as on the Mac, drawn in a native Win32 window (`desktop/ui_win.h`). The VST3 follows the display scale the host reports (100–200 %, through `IPlugViewContentScaleSupport`). The VST2 uses the system scale in DPI-aware hosts, and Windows scales it in others. Ctrl-click or double-click resets a control; Shift-drag gives fine control.

The DLLs import only Windows system libraries (kernel32, user32, gdi32 and the Universal C Runtime that ships with Windows 10/11), so nothing extra needs installing.

**Status: not yet run on Windows by me.** The VST3 code is the same as the build that passes Steinberg's validator on Linux. The VST2 editor wrapper is tested on Linux with a stand-in window (`desktop/vst2_test.cpp`, 35 checks under ASan/UBSan). The installer's plugin test passes for both formats against the Linux build. The Windows-only parts (entry points, windows, the installer itself) are compile-checked, and their export, import and resource tables were inspected, but they have not been executed. Once installed, the installer's own test is the first real check on a Windows PC.

## Parameters

| # | Name | Range | Default | What it does |
|---|---|---|---|---|
| 0 | Output | −24…+12 dB | 0 dB | Output level |
| 1 | Mix | 0–100 % | 100 % | Dry/wet, constant power. The SX-240's ensemble output is fully wet (100 %) |
| 2 | Depth | 0–200 % | 100 % | Clock modulation depth. 100 % = the factory calibration (2.5 Vp-p, ADJ1) |
| 3 | Rate | 0.1–4 Hz | 0.66 Hz | Chorus LFO rate. The vibrato LFO always runs 10× faster, as on the board (56 nF vs 5.6 nF) |
| 4 | Vibrato | 0–300 % | 100 % | How much of the fast LFO is mixed in. 100 % = the board's 4.7K : 39K mix |
| 5 | Delay | 1–6 ms | 1.94 ms | Centre BBD delay, which sets the clock frequency. 1.94 ms is the estimated original |
| 6 | Width | 0–150 % | 100 % | Stereo width. 100 % = L = a + b, R = b + c. 0 % = mono |
| 7 | Drive | −12…+12 dB | 0 dB | Level into the board. Above 0 dB the input stage saturates: audible grit from about +6 dB on loud sources, at the same loudness |
| 8 | Hiss | 0–300 % | 100 % | BBD noise. 0–100 % = up to the MN3009 datasheet level (inaudible under the compander, as on the real board); above 100 % it rises 20 dB per 100 %, to clearly audible, breathing hiss at 300 % |
| 9 | Compander | On/Off | On | NE571 2:1 compressor before the BBDs, 1:2 expanders after them |
| 10 | Ensemble | On/Off | On | The SX-240's Ensemble button (crossfades to dry) |

The input is summed to mono, because the SX-240 ensemble is mono-in, stereo-out. The dry signal keeps its stereo image.

## Demo audio

`demo/` has a synth-pad progression rendered dry (`00 dry pad.mp3`) and through six of the programs (MP3, 192 kbit/s). The renders come from the plugin binary itself, so you can judge it before installing.

## Programs

| Program | Character |
|---|---|
| SX-240 Ensemble | The original, as calibrated |
| Ensemble Clean | The same without hiss |
| Subtle Chorus | 45 % mix, shallow, little vibrato |
| Wide Strings | Deeper, more vibrato, 150 % width |
| Slow Swirl | 0.25 Hz, deep, longer delay |
| Vibrato Shimmer | 2.5× vibrato |
| Long Chorus | 3.5 ms, chorus LFO only, 50 % mix |
| Dirty BBD | +9 dB drive, compander off, 2.5× hiss, 4 ms |

## How accurate is it?

**Taken from the service manual schematic** (ST-17, pp. 33–34, and the adjustment notes on p. 45):

- **Topology:** three channels, each with an MN3009 BBD.
- **Filters:** the component values of the input and output filters, the Sallen-Key high-pass and the coupling capacitors. The filter responses come from nodal analysis of those values.
- **LFOs:** the CD4049 ring values and the 4.7K/39K modulation mix.
- **Compander:** the NE571 with 3.3 µF rectifier caps.
- **Mixing:** the L/R output summers.
- **Calibration:** the 2.5 Vp-p modulation setting.

**Estimated** (the 100 dpi scan of the clock circuit was not readable well enough to model at transistor level):

- **BBD clock:** the centre frequency (66 kHz, so 1.94 ms) and the swing at factory depth (±30 %). They were chosen from the MN3009's 100 kHz limit and from the ~20 kHz filters, which only make sense with a clock above about 45 kHz. The Delay and Depth controls let you move them.
- **Levels:** the MN3009 noise and distortion levels come from its datasheet, and the signal level relative to the NE571's 0 dB point is a choice.

The model reproduces these behaviours:
- the real BBD's sampling at a moving clock rate, including aliasing at long delays;
- NE571 mistracking: bass removed by the wet path's 50 Hz high-pass makes the expander under-expand;
- the noise "breathing" with the signal;
- the CD4049 rings' rounded-trapezoid waveform.

## CPU

On a desktop CPU in the SDK's host simulator: about 1 % of one core per instance at 44.1 kHz with 128-frame blocks. The BBDs run at 2× oversampling (88.2 kHz) at 44.1/48 kHz host rates, and at 1× at 88.2 kHz and above. No allocation, locks or transcendental functions on the audio thread.

## Levels

Wet loudness matches the input for typical material. On bright sawtooth chords the wet peaks can be up to about 4 dB above the input peaks, because two delay channels sum per side. Use Output if the next stage clips.

## Licence and credits

All code in this repository is MIT licensed ([LICENSE](LICENSE)), except the vendored VST3 interface headers (Steinberg, also MIT, `desktop/vst3sdk/LICENSE.txt`). The builds also contain:
- the MPC Plugin Builder SDK framework (inMusic Brands, MIT);
- glyphs pre-rendered from the DejaVu fonts (Bitstream Vera licence, notice in [desktop/FONT-LICENSE.txt](desktop/FONT-LICENSE.txt));
- the static C++ runtime of the Zig/LLVM toolchain (libc++, Apache 2.0 with LLVM exception).

The DSP in `src/` is original. Methods used:
- M. Holters and J. Parker, "A Combined Model for a Bucket Brigade Device and its Input and Output Filters", DAFx-18, 2018 (the BBD core; clean-room implementation);
- Valenzuela and Constantinides, polyphase IIR half-band filters, 1983 (the oversampling);
- circuit facts from the Kawai SX-240 service manual.

"Kawai" and "SX-240" are trademarks of their owners. This plugin is not affiliated with or endorsed by Kawai.
