#!/usr/bin/env python3
"""Build TriPhase Chorus for macOS from any OS: AU + VST2 + a .pkg installer.

  python3 "plugins/TriPhase Chorus/build_mac.py"

Output in plugins/TriPhase Chorus/build/mac/:
  TriPhase Chorus.vst3              VST3 (Reason, Cubase, Live, Bitwig, Studio One, Reaper, ...)
  TriPhase Chorus.component         Audio Unit (Logic, GarageBand, MainStage, Live, ...)
  TriPhase Chorus.vst               VST2 (Live, Reaper, Bitwig, Reason, ...)
  TriPhase-Chorus-<version>.pkg     installer: puts all three in /Library/Audio/Plug-Ins
  TriPhase-Chorus-macOS.zip         the installer, the bundles and INSTALL.txt

How:
  * Universal (arm64 + x86_64) binaries, cross-compiled with the SDK's Zig
    toolchain from desktop/desktop_plugin.cpp (src/TriPhaseChorus.cpp + the AU and
    VST3 wrappers + the SX-240 style editor). Each exports the VST2, AU and VST3
    entry points. The .component's copy also links the AU's Objective-C view
    factory (desktop/au_cocoa_view.m) and libobjc; the .vst/.vst3 copy links only
    libSystem. CoreFoundation, AudioToolbox, AppKit and CoreGraphics are
    looked up at run time.
  * The .pkg is written directly (xar archive + cpio scripts archive), because
    pkgbuild/productbuild only exist on macOS. It is a payload-free product
    archive whose postinstall script copies the bundles into place, ad-hoc
    signs them with the Mac's own codesign (Apple Silicon requires a signature;
    signing on the target also seals the bundle), clears quarantine and
    refreshes the Audio Unit registry so Logic sees the plugin straight away.
  * Signing (macOS only, automatic when the identities are in the keychain):
    the bundles are signed with "Developer ID Application" (hardened runtime,
    secure timestamp), notarized with notarytool and stapled; then the .pkg is
    built with pkgbuild/productbuild, signed with "Developer ID Installer",
    notarized and stapled. Gatekeeper then opens both without a warning.
      notarytool keychain profile:  NOTARY_PROFILE (default "proxi-notary"),
        created once with  xcrun notarytool store-credentials proxi-notary ...
      identities: found by name, or set DEVELOPER_ID_APP / DEVELOPER_ID_INSTALLER
      --no-sign       unsigned build (the postinstall then signs ad hoc on the target)
      --no-notarize   sign only (quick local test builds)
    Without the identities (or on Linux/Windows) the build falls back to the
    unsigned installer, which macOS asks to confirm the first time it is opened.
"""
import gzip
import hashlib
import io
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import time
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SDK = os.path.abspath(os.path.join(HERE, "..", ".."))
OUT = os.path.join(HERE, "build", "mac")
SLUG = "triphase-chorus"
TARGETS = [("aarch64-macos.11.0", 14), ("x86_64-macos.10.13", 12)]   # (zig target, fat alignment 2^n)
AU_TYPE, AU_SUBTYPE, AU_MANU = "aufx", "PgND", "Prxi"                  # must match desktop/au_wrapper.cpp
PKG_ID = "com.proxi.triphase-chorus"
NOTARY_PROFILE = os.environ.get("NOTARY_PROFILE", "proxi-notary")


def zig_cmd():
    venv_py = os.path.join(SDK, ".sdk-tools", "zigenv", "bin", "python")
    if os.path.isfile(venv_py):
        return [venv_py, "-m", "ziglang"]
    if shutil.which("zig"):
        return ["zig"]
    sys.exit("zig not found: run  python3 tools/build.py \"plugins/TriPhase Chorus\"  once to install it")


# ---------------------------------------------------------------------------
# Binary + bundles
# ---------------------------------------------------------------------------
def build_universal_binary(au_view=False):
    """au_view=True: the .component build, which also links the AU's Objective-C
    view factory (desktop/au_cocoa_view.m, against desktop/libobjc.tbd)."""
    mac = os.path.join(HERE, "desktop")
    flags = ["-std=c++17", "-fPIC", "-shared", "-fvisibility=hidden", "-fvisibility-inlines-hidden",
             "-O2", "-Wall", "-Wextra", "-I" + os.path.join(SDK, "framework"), "-I" + os.path.join(HERE, "src"),
             "-I" + os.path.join(mac, "vst3sdk")]
    src = os.path.join(mac, "desktop_plugin.cpp")   # VST2 + AU + VST3 in one binary
    tag = "au" if au_view else "vst"
    slices = []
    for target, align in TARGETS:
        out = os.path.join(OUT, "%s-%s-%s.dylib" % (SLUG, tag, target))
        print("compiling", tag, target)
        extra = []
        if au_view:
            obj = os.path.join(OUT, "au_cocoa_view-%s.o" % target)
            subprocess.run(zig_cmd() + ["cc", "-target", target, "-c", "-fPIC", "-O2", "-Wall",
                                        os.path.join(mac, "au_cocoa_view.m"), "-o", obj], check=True)
            extra = ["-DTP_AU_COCOA_VIEW=1", obj, os.path.join(mac, "libobjc.tbd")]
        subprocess.run(zig_cmd() + ["c++"] + flags + ["-target", target, "-o", out, src] + extra, check=True)
        slices.append((open(out, "rb").read(), align))
    offset, entries = 4096, []
    for data, align in slices:
        offset = (offset + (1 << align) - 1) // (1 << align) * (1 << align)
        _, cpu, sub = struct.unpack("<Iii", data[:12])
        entries.append((cpu, sub & 0x00FFFFFF, offset, len(data), align))
        offset += len(data)
    fat = bytearray(offset)
    fat[0:8] = struct.pack(">II", 0xCAFEBABE, len(entries))
    for i, (cpu, sub, off, size, align) in enumerate(entries):
        fat[8 + 20 * i:28 + 20 * i] = struct.pack(">iiIII", cpu, sub, off, size, align)
        fat[off:off + size] = slices[i][0]
    return bytes(fat)


def plist(entries_xml):
    return ('<?xml version="1.0" encoding="UTF-8"?>\n'
            '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n'
            '<plist version="1.0"><dict>\n%s</dict></plist>\n' % entries_xml)


def write_bundle(path, binary, info_xml, pkginfo):
    if os.path.isdir(path):
        shutil.rmtree(path)
    os.makedirs(os.path.join(path, "Contents", "MacOS"))
    exe = os.path.join(path, "Contents", "MacOS", SLUG)
    with open(exe, "wb") as fh:
        fh.write(binary)
    os.chmod(exe, 0o755)
    with open(os.path.join(path, "Contents", "Info.plist"), "w") as fh:
        fh.write(plist(info_xml))
    with open(os.path.join(path, "Contents", "PkgInfo"), "w") as fh:
        fh.write(pkginfo)


def au_version(v):
    parts = [int(x) for x in (v.split(".") + ["0", "0"])[:3]]
    return (parts[0] << 16) | (parts[1] << 8) | parts[2]


# ---------------------------------------------------------------------------
# Installer (.pkg = xar archive)
# ---------------------------------------------------------------------------
def cpio_odc(root):
    """cpio archive, 'odc' (portable ASCII) format, as pkgbuild writes it."""
    out = io.BytesIO()
    ino = [1]

    def entry(name, mode, data=b""):
        name_b = name.encode() + b"\0"
        hdr = "070707%06o%06o%06o%06o%06o%06o%06o%011o%06o%011o" % (
            0, ino[0], mode, 0, 80, 1, 0, int(time.time()), len(name_b), len(data))   # uid 0 (root), gid 80 (admin)
        ino[0] += 1
        out.write(hdr.encode() + name_b + data)

    entry(".", stat.S_IFDIR | 0o755)
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        rel = os.path.relpath(dirpath, root)
        if rel != ".":
            entry("./" + rel, stat.S_IFDIR | 0o755)
        for f in sorted(filenames):
            full = os.path.join(dirpath, f)
            mode = 0o755 if os.access(full, os.X_OK) else 0o644
            entry("./" + os.path.normpath(os.path.join(rel, f)), stat.S_IFREG | mode, open(full, "rb").read())
    entry("TRAILER!!!", 0)
    return out.getvalue()


def xar(tree):
    """Write a xar archive. tree: list of (name, bytes) for files, or (name, [children]) for directories."""
    heap = bytearray(b"\0" * 20)          # the TOC checksum goes first
    next_id = [1]

    def esc(s):
        return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")

    def node(name, content, indent):
        fid = next_id[0]
        next_id[0] += 1
        pad = " " * indent
        if isinstance(content, list):
            inner = "".join(node(n, c, indent + 1) for n, c in content)
            return ('%s<file id="%d">\n%s <name>%s</name>\n%s <type>directory</type>\n'
                    '%s <mode>0755</mode>\n%s <uid>0</uid>\n%s <gid>0</gid>\n%s <user>root</user>\n%s <group>wheel</group>\n'
                    '%s%s</file>\n') % (pad, fid, pad, esc(name), pad, pad, pad, pad, pad, pad, inner, pad)
        off = len(heap)
        heap.extend(content)
        sha = hashlib.sha1(content).hexdigest()
        return ('%s<file id="%d">\n%s <name>%s</name>\n%s <type>file</type>\n'
                '%s <data>\n%s  <length>%d</length>\n%s  <offset>%d</offset>\n%s  <size>%d</size>\n'
                '%s  <encoding style="application/octet-stream"/>\n'
                '%s  <extracted-checksum style="sha1">%s</extracted-checksum>\n'
                '%s  <archived-checksum style="sha1">%s</archived-checksum>\n%s </data>\n'
                '%s <mode>0644</mode>\n%s <uid>0</uid>\n%s <gid>0</gid>\n%s <user>root</user>\n%s <group>wheel</group>\n'
                '%s</file>\n') % (pad, fid, pad, esc(name), pad, pad, pad, len(content), pad, off, pad, len(content),
                                  pad, pad, sha, pad, sha, pad, pad, pad, pad, pad, pad, pad)

    files = "".join(node(n, c, 2) for n, c in tree)
    toc = ('<?xml version="1.0" encoding="UTF-8"?>\n<xar>\n <toc>\n'
           '  <checksum style="sha1">\n   <offset>0</offset>\n   <size>20</size>\n  </checksum>\n'
           '  <creation-time>%s</creation-time>\n%s </toc>\n</xar>\n') % (time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime()), files)
    toc_raw = toc.encode()
    toc_z = zlib.compress(toc_raw, 9)
    heap[0:20] = hashlib.sha1(toc_z).digest()
    header = struct.pack(">IHHQQI", 0x78617221, 28, 1, len(toc_z), len(toc_raw), 1)   # 'xar!', sha1
    return header + toc_z + bytes(heap)


ADHOC_SIGN = ('    # Unsigned build: Apple Silicon only runs signed code, so sign ad hoc here.\n'
              '    /usr/bin/codesign --force --sign - "$B" >> "$LOG" 2>&1 || echo "codesign failed for $B" >> "$LOG"')
KEEP_SIGNATURE = '    : # signed with Developer ID and notarized: keep that signature'

POSTINSTALL = r"""#!/bin/sh
# TriPhase Chorus installer: copies the VST3, AU and VST2 into /Library/Audio/Plug-Ins.
# $3 is the target volume ("/" for the startup disk).
SRC="$(cd "$(dirname "$0")" && pwd)/payload"
VOL="$3"; [ "$VOL" = "/" ] && VOL=""
AU_DIR="$VOL/Library/Audio/Plug-Ins/Components"
VST_DIR="$VOL/Library/Audio/Plug-Ins/VST"
VST3_DIR="$VOL/Library/Audio/Plug-Ins/VST3"
AU="TriPhase Chorus.component"
VST="TriPhase Chorus.vst"
VST3="TriPhase Chorus.vst3"
LOG="/tmp/TriPhaseChorus-install.log"

echo "TriPhase Chorus install $(date)" > "$LOG"
mkdir -p "$AU_DIR" "$VST_DIR" "$VST3_DIR"
rm -rf "${AU_DIR:?}/${AU:?}" "${VST_DIR:?}/${VST:?}" "${VST3_DIR:?}/${VST3:?}"
/usr/bin/ditto "$SRC/$AU" "$AU_DIR/$AU" >> "$LOG" 2>&1 || exit 1
/usr/bin/ditto "$SRC/$VST" "$VST_DIR/$VST" >> "$LOG" 2>&1 || exit 1
/usr/bin/ditto "$SRC/$VST3" "$VST3_DIR/$VST3" >> "$LOG" 2>&1 || exit 1
chown -R root:wheel "$AU_DIR/$AU" "$VST_DIR/$VST" "$VST3_DIR/$VST3"
chmod -R 755 "$AU_DIR/$AU" "$VST_DIR/$VST" "$VST3_DIR/$VST3"

for B in "$AU_DIR/$AU" "$VST_DIR/$VST" "$VST3_DIR/$VST3"; do
    /usr/bin/xattr -cr "$B" >> "$LOG" 2>&1
@ADHOC@
done

# A copy installed by hand earlier (from the zip) would show up twice in hosts: remove it.
USER_NAME="$(/usr/bin/stat -f %Su /dev/console 2>/dev/null)"
if [ -n "$USER_NAME" ] && [ "$USER_NAME" != "root" ]; then
    for OLD in "/Users/$USER_NAME/Library/Audio/Plug-Ins/VST/$VST" "/Users/$USER_NAME/Library/Audio/Plug-Ins/Components/$AU" \
               "/Users/$USER_NAME/Library/Audio/Plug-Ins/VST3/$VST3"; do
        [ -d "$OLD" ] && rm -rf "$OLD" && echo "removed older copy $OLD" >> "$LOG"
    done
fi

# Make the new Audio Unit visible without a restart.
/usr/bin/killall -9 AudioComponentRegistrar >> "$LOG" 2>&1 || true
echo "done" >> "$LOG"
exit 0
"""

WELCOME = """<!DOCTYPE html><html><head><meta charset="utf-8"></head>
<body style="font-family:-apple-system,Helvetica,sans-serif;font-size:13px">
<h2>TriPhase Chorus %(version)s</h2>
<p>A circuit model of the Kawai SX-240 triple-phase BBD ensemble, by Proxi.</p>
<p>This installs, for all users:</p>
<ul>
<li><b>VST3</b> to /Library/Audio/Plug-Ins/VST3 (Reason, Cubase, Live, Bitwig, Studio One, Reaper, &hellip;)</li>
<li><b>Audio Unit</b> to /Library/Audio/Plug-Ins/Components (Logic Pro, GarageBand, MainStage, Live, &hellip;)</li>
<li><b>VST2</b> to /Library/Audio/Plug-Ins/VST (hosts that still load VST2)</li>
</ul>
<p>Universal: Apple Silicon and Intel, macOS 10.13 or later.</p>
<p>In Logic Pro it appears under Audio Units &rarr; Proxi &rarr; TriPhase Chorus. Use it in
<b>Stereo</b> or <b>Mono &rarr; Stereo</b> on a channel: the original SX-240 ensemble is mono in, stereo out.</p>
<p>In Reason, restart it after installing: it scans for new plugins at launch (TriPhase Chorus appears under Proxi).</p>
<p>If you installed the VST by hand before, that copy in your user Library is replaced.</p>
</body></html>
"""


def build_pkg(manifest, bundles, path, installer_id=None):
    version = manifest["version"]
    stage = os.path.join(OUT, "_pkgscripts")
    if os.path.isdir(stage):
        shutil.rmtree(stage)
    os.makedirs(os.path.join(stage, "payload"))
    for b in bundles:
        shutil.copytree(b, os.path.join(stage, "payload", os.path.basename(b)))
    with open(os.path.join(stage, "postinstall"), "w", newline="\n") as fh:
        fh.write(POSTINSTALL.replace("@ADHOC@", KEEP_SIGNATURE if installer_id else ADHOC_SIGN))
    os.chmod(os.path.join(stage, "postinstall"), 0o755)
    if not installer_id:
        scripts = gzip.compress(cpio_odc(stage), 9, mtime=0)
        shutil.rmtree(stage)
    kbytes = (os.path.getsize(os.path.join(bundles[0], "Contents", "MacOS", SLUG)) * len(bundles)) // 1024 + 16
    package_info = ('<?xml version="1.0" encoding="utf-8"?>\n'
                    '<pkg-info format-version="2" identifier="%s" version="%s" install-location="/" auth="root" '
                    'postinstall-action="none">\n'
                    '    <scripts>\n        <postinstall file="./postinstall"/>\n    </scripts>\n'
                    '</pkg-info>\n') % (PKG_ID, version)
    distribution = ('<?xml version="1.0" encoding="utf-8"?>\n'
                    '<installer-gui-script minSpecVersion="2">\n'
                    '    <title>TriPhase Chorus</title>\n'
                    '    <welcome file="welcome.html" mime-type="text/html"/>\n'
                    '    <options customize="never" require-scripts="false" rootVolumeOnly="true" hostArchitectures="arm64,x86_64"/>\n'
                    '    <domains enable_anywhere="false" enable_currentUserHome="false" enable_localSystem="true"/>\n'
                    '    <volume-check><allowed-os-versions><os-version min="10.13"/></allowed-os-versions></volume-check>\n'
                    '    <choices-outline>\n        <line choice="default">\n            <line choice="%(id)s"/>\n        </line>\n    </choices-outline>\n'
                    '    <choice id="default"/>\n'
                    '    <choice id="%(id)s" visible="false">\n        <pkg-ref id="%(id)s"/>\n    </choice>\n'
                    '    <pkg-ref id="%(id)s" version="%(v)s" installKBytes="%(kb)d" onConclusion="none">#core.pkg</pkg-ref>\n'
                    '</installer-gui-script>\n') % {"id": PKG_ID, "v": version, "kb": kbytes}
    welcome = (WELCOME % {"version": version}).encode()
    if installer_id:
        # macOS: let Apple's tools write and sign the archive.
        work = os.path.join(OUT, "_pkgwork")
        if os.path.isdir(work):
            shutil.rmtree(work)
        os.makedirs(os.path.join(work, "resources", "en.lproj"))
        for rel in ("welcome.html", os.path.join("en.lproj", "welcome.html")):
            with open(os.path.join(work, "resources", rel), "wb") as fh:
                fh.write(welcome)
        with open(os.path.join(work, "Distribution"), "w") as fh:
            fh.write(distribution)
        subprocess.run(["pkgbuild", "--nopayload", "--scripts", stage, "--identifier", PKG_ID,
                        "--version", version, os.path.join(work, "core.pkg")], check=True)
        if os.path.exists(path):
            os.remove(path)
        subprocess.run(["productbuild", "--distribution", os.path.join(work, "Distribution"),
                        "--resources", os.path.join(work, "resources"), "--package-path", work,
                        "--sign", installer_id, "--timestamp", path], check=True)
        shutil.rmtree(work)
        shutil.rmtree(stage)
        return
    tree = [
        ("Distribution", distribution.encode()),
        ("Resources", [("welcome.html", welcome), ("en.lproj", [("welcome.html", welcome)])]),
        ("core.pkg", [("PackageInfo", package_info.encode()), ("Scripts", scripts)]),
    ]
    with open(path, "wb") as fh:
        fh.write(xar(tree))


# ---------------------------------------------------------------------------
# Developer ID signing + notarization (macOS only)
# ---------------------------------------------------------------------------
def find_identity(kind, env, policy):
    if os.environ.get(env):
        return os.environ[env]
    cmd = ["security", "find-identity", "-v"] + (["-p", policy] if policy else [])
    out = subprocess.run(cmd, capture_output=True, text=True).stdout
    for line in out.splitlines():
        if '"%s: ' % kind in line:
            return line.split('"')[1]
    return None


def codesign(bundle, identity):
    subprocess.run(["codesign", "--force", "--options", "runtime", "--timestamp",
                    "--sign", identity, bundle], check=True)
    subprocess.run(["codesign", "--verify", "--deep", "--strict", "--verbose=2", bundle], check=True)


def notarize(path):
    """Submit a .zip/.pkg to Apple's notary service and wait for the verdict."""
    print("notarizing", os.path.basename(path), "(usually a few minutes)")
    r = subprocess.run(["xcrun", "notarytool", "submit", path, "--keychain-profile", NOTARY_PROFILE,
                        "--wait", "--output-format", "json"], capture_output=True, text=True)
    try:
        result = json.loads(r.stdout)
    except ValueError:
        sys.exit("notarytool failed:\n" + r.stdout + r.stderr +
                 "\n(no keychain profile? run: xcrun notarytool store-credentials %s ...)" % NOTARY_PROFILE)
    print("  ", result.get("status"), result.get("id"))
    if result.get("status") != "Accepted":
        subprocess.run(["xcrun", "notarytool", "log", result.get("id", ""), "--keychain-profile", NOTARY_PROFILE])
        sys.exit("notarization was not accepted")


def staple(path):
    subprocess.run(["xcrun", "stapler", "staple", path], check=True)


INSTALL_SIGNED = """EASIEST: open TriPhase-Chorus-%(version)s.pkg and follow the installer.
  The installer and the plugins are signed with Proxi's Apple Developer ID and notarized by Apple.

BY HAND (this zip):
  Copy "TriPhase Chorus.vst3"      to /Library/Audio/Plug-Ins/VST3/         (Reason, Cubase, Live, Bitwig, ...)
  Copy "TriPhase Chorus.component" to /Library/Audio/Plug-Ins/Components/   (Logic, GarageBand, ...)
  Copy "TriPhase Chorus.vst"       to /Library/Audio/Plug-Ins/VST/          (VST2 hosts)
  Then, so Logic sees the new Audio Unit straight away, run in Terminal:  killall -9 AudioComponentRegistrar
"""

INSTALL_UNSIGNED = """EASIEST: open TriPhase-Chorus-%(version)s.pkg and follow the installer.
  The installer is not signed with an Apple Developer ID, so the first time macOS refuses to open it:
    - macOS 15 (Sequoia) and later: double-click it once, click Done, then open
      System Settings > Privacy & Security, scroll down and click "Open Anyway".
    - macOS 14 and earlier: right-click (Control-click) the .pkg, choose Open, then Open.
  Or in Terminal:  xattr -d com.apple.quarantine ~/Downloads/TriPhase-Chorus-%(version)s.pkg

BY HAND (this zip):
  Copy "TriPhase Chorus.vst3"      to /Library/Audio/Plug-Ins/VST3/         (Reason, Cubase, Live, Bitwig, ...)
  Copy "TriPhase Chorus.component" to /Library/Audio/Plug-Ins/Components/   (Logic, GarageBand, ...)
  Copy "TriPhase Chorus.vst"       to /Library/Audio/Plug-Ins/VST/          (VST2 hosts)
  Then in Terminal, for each of the three:
    sudo xattr -cr "/Library/Audio/Plug-Ins/VST3/TriPhase Chorus.vst3"
    sudo codesign --force --sign - "/Library/Audio/Plug-Ins/VST3/TriPhase Chorus.vst3"
  and finally:  killall -9 AudioComponentRegistrar
"""

INSTALL_TXT = """TriPhase Chorus %(version)s (Proxi) - macOS: VST3 + Audio Unit + VST2, universal (Apple Silicon + Intel), macOS 10.13+

%(install)s
REASON: quit and restart Reason after installing (it scans plugins at launch). The plugin is in the
  browser under Effects > Proxi (VST3 and VST2 both appear; you can hide one in Preferences > Plugins).
  If it is missing, check Reason > Preferences > Plugins: it lists every plugin found and whether it failed.

LOGIC PRO: Audio Units > Proxi > TriPhase Chorus (Stereo, or Mono -> Stereo on a mono channel).
  If Logic lists it as failed: Logic Pro > Settings > Plug-in Manager, select it, "Reset & Rescan Selection".
  To see Apple's validation report, run in Terminal:  auval -v aufx %(sub)s %(manu)s

UNINSTALL: delete the bundles from /Library/Audio/Plug-Ins/VST3, /Library/Audio/Plug-Ins/Components and /Library/Audio/Plug-Ins/VST.
"""


def main():
    sign = sys.platform == "darwin" and "--no-sign" not in sys.argv
    app_id = installer_id = None
    if sign:
        app_id = find_identity("Developer ID Application", "DEVELOPER_ID_APP", "codesigning")
        installer_id = find_identity("Developer ID Installer", "DEVELOPER_ID_INSTALLER", None)
        if not (app_id and installer_id):
            sys.exit("Developer ID Application/Installer certificates not found in the keychain.\n"
                     "Create them in Xcode > Settings > Accounts > Manage Certificates, or build with --no-sign.")
        print("signing as", app_id, "/", installer_id)
    notarize_on = sign and "--no-notarize" not in sys.argv
    manifest = json.load(open(os.path.join(HERE, "plugin.json")))
    name, uid, version = manifest["name"], manifest["uid"], manifest["version"]
    os.makedirs(OUT, exist_ok=True)
    binary = build_universal_binary()                  # .vst / .vst3
    au_binary = build_universal_binary(au_view=True)   # .component (with the Cocoa view factory)

    vst = os.path.join(OUT, name + ".vst")
    write_bundle(vst, binary, (
        '<key>CFBundleDevelopmentRegion</key><string>English</string>\n'
        '<key>CFBundleExecutable</key><string>%s</string>\n'
        '<key>CFBundleIdentifier</key><string>%s.vst</string>\n'
        '<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>\n'
        '<key>CFBundleName</key><string>%s</string>\n'
        '<key>CFBundlePackageType</key><string>BNDL</string>\n'
        '<key>CFBundleSignature</key><string>%s</string>\n'
        '<key>CFBundleShortVersionString</key><string>%s</string>\n'
        '<key>CFBundleVersion</key><string>%s</string>\n'
        '<key>LSMinimumSystemVersion</key><string>10.13</string>\n') % (SLUG, PKG_ID, name, uid, version, version),
        "BNDL" + uid)

    au = os.path.join(OUT, name + ".component")
    write_bundle(au, au_binary, (
        '<key>CFBundleDevelopmentRegion</key><string>English</string>\n'
        '<key>CFBundleExecutable</key><string>%s</string>\n'
        '<key>CFBundleIdentifier</key><string>%s.component</string>\n'
        '<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>\n'
        '<key>CFBundleName</key><string>%s</string>\n'
        '<key>CFBundlePackageType</key><string>BNDL</string>\n'
        '<key>CFBundleSignature</key><string>????</string>\n'
        '<key>CFBundleShortVersionString</key><string>%s</string>\n'
        '<key>CFBundleVersion</key><string>%s</string>\n'
        '<key>LSMinimumSystemVersion</key><string>10.13</string>\n'
        '<key>AudioComponents</key>\n<array>\n<dict>\n'
        '  <key>type</key><string>%s</string>\n'
        '  <key>subtype</key><string>%s</string>\n'
        '  <key>manufacturer</key><string>%s</string>\n'
        '  <key>name</key><string>Proxi: %s</string>\n'
        '  <key>description</key><string>Kawai SX-240 style triple-phase BBD ensemble</string>\n'
        '  <key>version</key><integer>%d</integer>\n'
        '  <key>factoryFunction</key><string>TriPhaseChorusAUFactory</string>\n'
        '  <key>sandboxSafe</key><true/>\n'
        '  <key>tags</key><array><string>Effects</string></array>\n'
        '</dict>\n</array>\n') % (SLUG, PKG_ID, name, version, version, AU_TYPE, AU_SUBTYPE, AU_MANU, name, au_version(version)),
        "BNDL????")

    vst3 = os.path.join(OUT, name + ".vst3")
    write_bundle(vst3, binary, (
        '<key>CFBundleDevelopmentRegion</key><string>English</string>\n'
        '<key>CFBundleExecutable</key><string>%s</string>\n'
        '<key>CFBundleIdentifier</key><string>%s.vst3</string>\n'
        '<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>\n'
        '<key>CFBundleName</key><string>%s</string>\n'
        '<key>CFBundlePackageType</key><string>BNDL</string>\n'
        '<key>CFBundleSignature</key><string>????</string>\n'
        '<key>CFBundleShortVersionString</key><string>%s</string>\n'
        '<key>CFBundleVersion</key><string>%s</string>\n'
        '<key>LSMinimumSystemVersion</key><string>10.13</string>\n') % (SLUG, PKG_ID, name, version, version),
        "BNDL????")

    if sign:
        for b in (vst3, au, vst):
            codesign(b, app_id)
        if notarize_on:
            # One submission covers all three bundles (ditto -c takes one source: stage them).
            bz = os.path.join(OUT, "_notarize-bundles.zip")
            stage = os.path.join(OUT, "_notarize")
            if os.path.isdir(stage):
                shutil.rmtree(stage)
            os.makedirs(stage)
            for b in (vst3, au, vst):
                subprocess.run(["ditto", b, os.path.join(stage, os.path.basename(b))], check=True)
            subprocess.run(["ditto", "-c", "-k", stage, bz], check=True)
            shutil.rmtree(stage)
            notarize(bz)
            os.remove(bz)
            for b in (vst3, au, vst):
                staple(b)

    pkg = os.path.join(OUT, "TriPhase-Chorus-%s.pkg" % version)
    build_pkg(manifest, [vst3, au, vst], pkg, installer_id if sign else None)
    if notarize_on:
        notarize(pkg)
        staple(pkg)
        subprocess.run(["spctl", "--assess", "--type", "install", "-vv", pkg])
        for b in (vst3, au, vst):
            subprocess.run(["spctl", "--assess", "--type", "open", "--context", "context:primary-signature", "-vv", b])

    zpath = os.path.join(OUT, "TriPhase-Chorus-macOS.zip")
    old = os.path.join(OUT, "TriPhase-Chorus-macOS-VST2.zip")
    if os.path.exists(old):
        os.remove(old)
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        z.write(pkg, os.path.basename(pkg))
        for bundle in (vst3, au, vst):
            for root, _, files in os.walk(bundle):
                for f in files:
                    full = os.path.join(root, f)
                    info = zipfile.ZipInfo(os.path.relpath(full, OUT))
                    info.external_attr = (os.stat(full).st_mode & 0xFFFF) << 16
                    info.compress_type = zipfile.ZIP_DEFLATED
                    z.writestr(info, open(full, "rb").read())
        install = (INSTALL_SIGNED if sign else INSTALL_UNSIGNED) % {"version": version}
        z.writestr("INSTALL.txt", INSTALL_TXT % {"version": version, "sub": AU_SUBTYPE, "manu": AU_MANU,
                                                 "install": install})
    print("VST3:   ", vst3)
    print("AU:     ", au)
    print("VST2:   ", vst)
    print("pkg:    ", pkg, "(%d KB)" % (os.path.getsize(pkg) // 1024))
    print("zip:    ", zpath)


if __name__ == "__main__":
    main()
