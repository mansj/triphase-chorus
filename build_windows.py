#!/usr/bin/env python3
"""Build TriPhase Chorus as a Windows VST3 from any OS.

  python3 "plugins/TriPhase Chorus/build_windows.py"

Output in plugins/TriPhase Chorus/build/windows/:
  TriPhase Chorus.vst3/                     the VST3 bundle (folder)
      Contents/x86_64-win/TriPhase Chorus.vst3    64-bit Intel/AMD Windows
      Contents/arm64-win/TriPhase Chorus.vst3     Windows on ARM (native ARM64 hosts)
  TriPhase-Chorus-Windows-VST3.zip          VST3 bundle + VST2 .dll + INSTALL.txt (manual install)
  TriPhase Chorus Setup <version>.exe       one-click installer (both DLLs inside)
  TriPhase-Chorus-Windows-Setup.zip         the installer + "How to install.txt"

Same source as the macOS build (desktop/desktop_plugin.cpp: the plugin, the
VST3 wrapper and the SX-240 style editor, shown in a Win32 child window by
desktop/ui_win.h), cross-compiled with the SDK's Zig toolchain (MinGW-w64,
static libc++). The x64 DLL is also the VST2 plugin (copied as
"TriPhase Chorus.dll"; on Windows its VST2 entry point opens the same panel,
desktop/vst2_editor.h), for hosts without VST3 such as Reason before 12.5.
The DLLs import only Windows system libraries (kernel32,
user32, gdi32 and the Universal C Runtime that ships with Windows 10/11).

The installer (desktop/installer/setup_win.cpp) is a small native Win32 program
with the two plugin DLLs embedded as resources; it installs to
C:\\Program Files\\Common Files\\VST3 and registers an uninstaller in
Settings > Apps.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
SDK = os.path.abspath(os.path.join(HERE, "..", ".."))
OUT = os.path.join(HERE, "build", "windows")
TARGETS = [("x86_64-windows-gnu", "x86_64-win"), ("aarch64-windows-gnu", "arm64-win")]


def zig_cmd():
    for py in (os.path.join(SDK, ".sdk-tools", "zigenv", "bin", "python"),
               os.path.join(SDK, ".sdk-tools", "zigenv", "Scripts", "python.exe")):
        if os.path.isfile(py):
            return [py, "-m", "ziglang"]
    if shutil.which("zig"):
        return ["zig"]
    sys.exit("zig not found: run  python3 tools/build.py \"plugins/TriPhase Chorus\"  once to install it")


INSTALL_TXT = """TriPhase Chorus {version} (Proxi) - VST3 and VST2 for Windows 10 / 11 (64-bit)

Easiest: use "TriPhase Chorus Setup {version}.exe" instead; it does all of this.

VST3 (Reason 12.5 and newer, Cubase, Live 11+, FL Studio, Bitwig, ...)
  Copy the folder "TriPhase Chorus.vst3" (the whole FOLDER) into
      C:\\Program Files\\Common Files\\VST3\\
  (Windows asks for administrator permission; click Continue.)

VST2 (Reason 9.5 to 12.2, and other programs without VST3)
  Copy "VST2\\TriPhase Chorus.dll" into
      C:\\Program Files\\Common Files\\Steinberg\\VST2\\
  (or any folder your music program scans for VST plugins).

Then restart your music program. It appears as "TriPhase Chorus" by Proxi.
Both versions open the SX-240 style panel.

IF IT DOES NOT SHOW UP
  - If the zip came from the internet, Windows may have marked it as blocked:
    right-click the zip > Properties > tick "Unblock" > OK, then unzip again.
  - Older Reason: Edit > Preferences > Advanced > VST Plugin Folders must
    include (and tick) the folder you copied the .dll into. Restart Reason.
  - Use a 64-bit program (32-bit programs are not supported).

UNINSTALL: delete the folder and the .dll you copied.
"""

HOW_TO_INSTALL = """TriPhase Chorus {version} - how to install it on a Windows PC
==========================================================

1. Double-click  "TriPhase Chorus Setup {version}.exe"
   (If you are looking at this inside the zip: first click "Extract all"
   at the top of the window, then double-click the file in the new folder.)

2. Windows may show a blue box "Windows protected your PC".
   That is because this plugin is new and not from a big company.
   Click "More info", then click "Run anyway".

3. Windows asks "Do you want to allow this app to make changes to your device?"
   Click "Yes". (Plugins go in a system folder, so Windows asks permission.)

4. Click "Install".

5. Wait a few seconds: the installer tests the plugin on your PC.
   When it says "Done!", click "Close".
   (If it says it found a problem: take a photo of the window and send it
   to the person who gave you the plugin.)

6. Start your music program (if it was open, close it and start it again).
   TriPhase Chorus (by Proxi) is now in its list of effects.
   In Reason (any version from 9.5 on): type "TriPhase" in the search box
   of the Browser.

That's it.


IF SOMETHING GOES WRONG
- Windows blocked it and there is no "Run anyway" button:
  right-click the Setup file > Properties > tick "Unblock" at the bottom > OK,
  then double-click it again.
- Your virus scanner complains: that happens with new programs that are not
  from a big company. Ask the person who sent you this file.
- It says "Could not write the plugin file": close your music program
  completely, then click Install again.
- It does not show up in your music program: close the program completely and
  start it again (some programs have a "Rescan plugins" button).
- Older Reason (before 12.5): Edit > Preferences > Advanced > "VST Plugin
  Folders". Make sure this folder is in the list and ticked:
      C:\\Program Files\\Common Files\\Steinberg\\VST2
  If it is missing, click "Add" and choose it. Then restart Reason.


TO UPDATE: just run a newer Setup file the same way.

TO REMOVE: Start menu > Settings > Apps > find "TriPhase Chorus" > Uninstall.
   (Or run the Setup file again and click "Uninstall".)

Works on Windows 10 and 11 on normal (Intel/AMD) PCs, and on ARM PCs with Windows 11.
Your music program must be 64-bit (all current ones are).
"""


def write_rc(build_dir, version, dlls):
    """Resource script for the installer: manifest, icon, version info and the two DLLs."""
    # Zig's resource compiler fails ("FileSystemFailure") when the .rc file sits in a
    # folder whose path has a space, so everything is copied into a temporary
    # folder under simple names and referenced relative to it.
    def q(path):
        return '"' + path + '"'
    inst = os.path.join(HERE, "desktop", "installer")
    shutil.copy(os.path.join(inst, "app.ico"), os.path.join(build_dir, "app.ico"))
    shutil.copy(dlls[0], os.path.join(build_dir, "plugin-x64.dll"))
    shutil.copy(dlls[1], os.path.join(build_dir, "plugin-arm64.dll"))
    manifest = os.path.join(build_dir, "setup.manifest")
    with open(os.path.join(inst, "setup.manifest")) as f:
        text = f.read()
    v4 = ".".join((version.split(".") + ["0", "0", "0", "0"])[:4])
    with open(manifest, "w") as f:
        f.write(text.replace('version="1.0.0.0"', 'version="%s"' % v4))
    vc = v4.replace(".", ",")
    lines = [
        "1 24 " + q("setup.manifest"),
        "1 ICON " + q("app.ico"),
        "101 RCDATA " + q("plugin-x64.dll"),
        "102 RCDATA " + q("plugin-arm64.dll"),
        "1 VERSIONINFO",
        "FILEVERSION " + vc,
        "PRODUCTVERSION " + vc,
        "FILEFLAGSMASK 0x3F",
        "FILEFLAGS 0x0",
        "FILEOS 0x40004",
        "FILETYPE 0x1",
        "FILESUBTYPE 0x0",
        "BEGIN",
        '  BLOCK "StringFileInfo"',
        "  BEGIN",
        '    BLOCK "040904B0"',
        "    BEGIN",
        '      VALUE "CompanyName", "Proxi"',
        '      VALUE "FileDescription", "TriPhase Chorus Setup"',
        '      VALUE "FileVersion", "%s"' % version,
        '      VALUE "InternalName", "TriPhaseChorusSetup"',
        '      VALUE "LegalCopyright", "Proxi"',
        '      VALUE "OriginalFilename", "TriPhase Chorus Setup %s.exe"' % version,
        '      VALUE "ProductName", "TriPhase Chorus"',
        '      VALUE "ProductVersion", "%s"' % version,
        "    END",
        "  END",
        '  BLOCK "VarFileInfo"',
        "  BEGIN",
        '    VALUE "Translation", 0x409, 1200',
        "  END",
        "END",
    ]
    rc = os.path.join(build_dir, "setup.rc")
    with open(rc, "w") as f:
        f.write("\n".join(lines) + "\n")
    return rc


def build_installer(version, dlls):
    tmp = tempfile.mkdtemp(prefix="tpsetup")
    exe = os.path.join(OUT, "TriPhase Chorus Setup %s.exe" % version)
    print("compiling installer")
    try:
        write_rc(tmp, version, dlls)
        subprocess.run(zig_cmd() + ["c++", "-std=c++17", "-O2", "-s", "-municode", "-Wall", "-Wextra",
                                    "-target", "x86_64-windows-gnu", "-Wl,--subsystem,windows",
                                    '-DTRIPHASE_SETUP_VERSION="%s"' % version,
                                    "-I" + os.path.join(SDK, "framework"), "-I" + os.path.join(HERE, "src"),
                                    "-I" + os.path.join(HERE, "desktop", "vst3sdk"),
                                    os.path.join(HERE, "desktop", "installer", "setup_win.cpp"), "setup.rc",
                                    "-luser32", "-lgdi32", "-lshell32", "-lole32", "-ladvapi32", "-o", exe],
                       check=True, cwd=tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    for f in os.listdir(OUT):
        if f.lower().endswith((".lib", ".pdb", ".exp")):
            os.remove(os.path.join(OUT, f))
    zpath = os.path.join(OUT, "TriPhase-Chorus-Windows-Setup.zip")
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        z.write(exe, os.path.basename(exe))
        z.writestr("How to install.txt", HOW_TO_INSTALL.format(version=version).replace("\n", "\r\n"))
    return exe, zpath


def main():
    manifest = json.load(open(os.path.join(HERE, "plugin.json")))
    name, version = manifest["name"], manifest["version"]
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    bundle = os.path.join(OUT, name + ".vst3")
    flags = ["-std=c++17", "-O2", "-shared", "-s", "-Wall", "-Wextra",
             "-I" + os.path.join(SDK, "framework"), "-I" + os.path.join(HERE, "src"),
             "-I" + os.path.join(HERE, "desktop", "vst3sdk")]
    src = os.path.join(HERE, "desktop", "desktop_plugin.cpp")
    dlls = []
    for target, arch_dir in TARGETS:
        d = os.path.join(bundle, "Contents", arch_dir)
        os.makedirs(d, exist_ok=True)
        out = os.path.join(d, name + ".vst3")
        print("compiling", target)
        subprocess.run(zig_cmd() + ["c++"] + flags + ["-target", target, src, "-luser32", "-lgdi32", "-o", out], check=True)
        for f in os.listdir(d):   # the linker's import library / symbols: not part of a plugin
            if f.lower().endswith((".lib", ".pdb", ".exp")):
                os.remove(os.path.join(d, f))
        dlls.append(out)
    zpath = os.path.join(OUT, "TriPhase-Chorus-Windows-VST3.zip")
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for root, _, files in os.walk(bundle):
            for f in files:
                full = os.path.join(root, f)
                z.write(full, os.path.relpath(full, OUT))
        z.write(dlls[0], "VST2/" + name + ".dll")   # the x64 DLL doubles as the VST2 plugin
        z.writestr("INSTALL.txt", INSTALL_TXT.format(version=version).replace("\n", "\r\n"))
    exe, setup_zip = build_installer(version, dlls)
    print("VST3:     ", bundle)
    print("zip:      ", zpath)
    print("installer:", exe)
    print("setup zip:", setup_zip)


if __name__ == "__main__":
    main()
