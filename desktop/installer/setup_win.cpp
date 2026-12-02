// setup_win.cpp - the Windows installer for TriPhase Chorus (VST3 + VST2).
//
// SPDX-License-Identifier: MIT
//
// One self-contained "TriPhase Chorus Setup.exe" for people who just want to
// double-click and be done:
//   * shows a small window with a picture of the plugin's panel (rendered by
//     the plugin's own drawing code), one sentence of explanation and an
//     Install button;
//   * the manifest asks Windows for administrator rights (the usual UAC
//     prompt), because VST3 plugins live in C:\Program Files\Common Files\VST3;
//   * installs the VST3 bundle there (64-bit Intel/AMD and ARM64 builds, both
//     embedded in this .exe as resources), the VST2 plugin (same 64-bit DLL)
//     in C:\Program Files\Common Files\Steinberg\VST2 for VST2-only hosts such as
//     Reason 9.5 to 12.2, and an uninstaller in
//     C:\Program Files\Proxi\TriPhase Chorus, registered in Settings > Apps;
//   * then tests what it installed, the way a DAW loads it (probe.h): both
//     formats are loaded in a separate process, run audio and open their
//     window off-screen. The result is shown in plain words, with details
//     that can be photographed and sent to whoever helps;
//   * if a music program has the old version loaded, the old file is moved
//     aside so the update still works (it takes effect when the program is
//     restarted), and is removed at the next reboot.
// Command line: /S = silent install, /uninstall [/S] = remove,
// /check vst3|vst2 = run one test (used internally; prints to stdout).
//
// Built by build_windows.py (zig c++, MinGW-w64) together with setup.rc.

#ifndef UNICODE
#define UNICODE 1    // same spelling as the VST3 headers (pluginterfaces/base/ftypes.h)
#endif
#ifndef _UNICODE
#define _UNICODE 1
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <string>
#include <vector>

#include "mpc_plugin.h"
#undef MPC_PLUGIN_ENTRY
#define MPC_PLUGIN_ENTRY(cls)              // the installer is not a plugin: no VSTPluginMain export
#include "../../src/TriPhaseChorus.cpp"   // parameter names / programs for the panel picture
#include "../ui_panel.h"
#include "probe.h"

#ifndef TRIPHASE_SETUP_VERSION
#define TRIPHASE_SETUP_VERSION "1.0.1"
#endif
#define TP_WIDEN2(x) L##x
#define TP_WIDEN(x) TP_WIDEN2(x)

namespace {

const wchar_t* const kVersion = TP_WIDEN(TRIPHASE_SETUP_VERSION);
const wchar_t* const kProduct = L"TriPhase Chorus";
const wchar_t* const kPublisher = L"Proxi";
const wchar_t* const kBundle = L"TriPhase Chorus.vst3";
const wchar_t* const kUninstallKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Proxi.TriPhaseChorus";
const wchar_t* const kUninstallerName = L"Uninstall TriPhase Chorus.exe";
const wchar_t* const kVst2File = L"TriPhase Chorus.dll";
const int kVst2Resource = 101;   // the x64 DLL: it is VST2 and VST3 at once

struct Payload { const wchar_t* subdir; int resource; };
const Payload kPayload[] = { {L"Contents\\x86_64-win", 101}, {L"Contents\\arm64-win", 102} };

// FOLDERID_ProgramFilesCommon / FOLDERID_ProgramFiles
const GUID kFolderCommon = {0xF7F1ED05, 0x9F6D, 0x47A2, {0xAA, 0xAE, 0x29, 0xD3, 0x17, 0xC6, 0xF0, 0x66}};
const GUID kFolderProgramFiles = {0x905E63B6, 0xC1BF, 0x494E, {0xB2, 0x9C, 0x65, 0xB7, 0x32, 0xD3, 0xD2, 0x1A}};

std::wstring knownFolder(const GUID& id, const wchar_t* env, const wchar_t* fallback)
{
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p != nullptr)
    {
        std::wstring s = p;
        CoTaskMemFree(p);
        return s;
    }
    wchar_t buf[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(env, buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(buf) : std::wstring(fallback);
}
std::wstring bundleDir() { return knownFolder(kFolderCommon, L"CommonProgramFiles", L"C:\\Program Files\\Common Files") + L"\\VST3\\" + kBundle; }
std::wstring vst2Dir() { return knownFolder(kFolderCommon, L"CommonProgramFiles", L"C:\\Program Files\\Common Files") + L"\\Steinberg\\VST2"; }
std::wstring vst2Path() { return vst2Dir() + L"\\" + kVst2File; }
std::wstring vst3Path() { return bundleDir() + L"\\" + kPayload[0].subdir + L"\\" + kBundle; }
std::wstring appDir() { return knownFolder(kFolderProgramFiles, L"ProgramFiles", L"C:\\Program Files") + L"\\Proxi\\TriPhase Chorus"; }
std::wstring selfPath()
{
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    return std::wstring(buf, n);
}
bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool isInstalled() { return exists(vst3Path()) || exists(vst2Path()); }

bool ensureDir(const std::wstring& path)
{
    for (size_t i = 3; i <= path.size(); ++i)   // skip "C:\"
        if (i == path.size() || path[i] == L'\\')
        {
            const std::wstring sub = path.substr(0, i);
            if (!CreateDirectoryW(sub.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
        }
    return true;
}

bool resource(int id, const void*& data, DWORD& size)
{
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));   // RT_RCDATA
    if (r == nullptr) return false;
    HGLOBAL g = LoadResource(nullptr, r);
    if (g == nullptr) return false;
    data = LockResource(g);
    size = SizeofResource(nullptr, r);
    return data != nullptr && size > 0;
}

// Write a file; if the old one is in use (a music program has it loaded),
// move it aside first and delete it at the next reboot.
bool writeReplacing(const std::wstring& target, const void* data, DWORD size)
{
    const std::wstring tmp = target + L".new", old = target + L".old";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, data, size, &written, nullptr) && written == size;
    FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    // A virus scanner may hold the new file for a moment, so try a few times.
    for (int attempt = 0; attempt < 15; ++attempt)
    {
        if (attempt > 0) Sleep(200);
        if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        if (!exists(target)) continue;
        // The old file is loaded by a running program: it cannot be overwritten, but it can be renamed.
        DeleteFileW(old.c_str());
        if (!MoveFileExW(target.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) continue;
        if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH))
        {
            MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            return true;
        }
        MoveFileExW(old.c_str(), target.c_str(), 0);   // put the old one back; never leave no plugin at all
    }
    DeleteFileW(tmp.c_str());
    return false;
}

void setString(HKEY key, const wchar_t* name, const std::wstring& value)
{
    RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), (DWORD)((value.size() + 1) * sizeof(wchar_t)));
}
void setDword(HKEY key, const wchar_t* name, DWORD value)
{
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
}

// Returns an empty string on success, else a message for the user.
std::wstring install()
{
    const std::wstring bundle = bundleDir();
    DWORD totalBytes = 0;
    for (const Payload& p : kPayload)
    {
        const void* data = nullptr; DWORD size = 0;
        if (!resource(p.resource, data, size)) return L"This installer is damaged (a plugin file is missing). Please download it again.";
        const std::wstring dir = bundle + L"\\" + p.subdir;
        if (!ensureDir(dir)) return L"Could not create the folder\n" + dir;
        if (!writeReplacing(dir + L"\\" + kBundle, data, size))
            return L"Could not write the plugin file. Please close Reason and any other music program, then click Install again.";
        totalBytes += size;
    }
    {
        const void* data = nullptr; DWORD size = 0;
        if (!resource(kVst2Resource, data, size)) return L"This installer is damaged (a plugin file is missing). Please download it again.";
        if (!ensureDir(vst2Dir())) return L"Could not create the folder\n" + vst2Dir();
        if (!writeReplacing(vst2Path(), data, size))
            return L"Could not write the plugin file. Please close Reason and any other music program, then click Install again.";
        totalBytes += size;
    }

    // Uninstaller + entry in Settings > Apps
    const std::wstring app = appDir(), uninstaller = app + L"\\" + kUninstallerName, self = selfPath();
    if (ensureDir(app) && lstrcmpiW(self.c_str(), uninstaller.c_str()) != 0) CopyFileW(self.c_str(), uninstaller.c_str(), FALSE);
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &key, nullptr) == ERROR_SUCCESS)
    {
        setString(key, L"DisplayName", std::wstring(kProduct) + L" (VST3 plugin)");
        setString(key, L"DisplayVersion", kVersion);
        setString(key, L"Publisher", kPublisher);
        setString(key, L"DisplayIcon", uninstaller + L",0");
        setString(key, L"InstallLocation", bundle);
        setString(key, L"UninstallString", L"\"" + uninstaller + L"\" /uninstall");
        setString(key, L"QuietUninstallString", L"\"" + uninstaller + L"\" /uninstall /S");
        setDword(key, L"NoModify", 1);
        setDword(key, L"NoRepair", 1);
        setDword(key, L"EstimatedSize", totalBytes / 1024 + 600);
        RegCloseKey(key);
    }
    return std::wstring();
}

// Remove everything; files still in use are removed at the next reboot.
void removePath(const std::wstring& p, bool directory, bool& later)
{
    const BOOL ok = directory ? RemoveDirectoryW(p.c_str()) : DeleteFileW(p.c_str());
    if (!ok && exists(p)) { MoveFileExW(p.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT); later = true; }
}
bool uninstall()
{
    bool later = false;
    const std::wstring bundle = bundleDir();
    for (const Payload& p : kPayload)
    {
        const std::wstring dir = bundle + L"\\" + p.subdir;
        removePath(dir + L"\\" + kBundle, false, later);
        removePath(dir + L"\\" + kBundle + L".old", false, later);
        removePath(dir, true, later);
    }
    removePath(bundle + L"\\Contents", true, later);
    removePath(bundle, true, later);
    removePath(vst2Path(), false, later);              // the shared VST2 folder itself stays
    removePath(vst2Path() + L".old", false, later);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, KEY_WOW64_64KEY, 0);
    const std::wstring app = appDir(), uninstaller = app + L"\\" + kUninstallerName;
    if (lstrcmpiW(selfPath().c_str(), uninstaller.c_str()) == 0)
    {
        // we are the uninstaller: remove ourselves (and the folders) at the next reboot
        MoveFileExW(uninstaller.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(app.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    else
    {
        bool dummy = false;
        removePath(uninstaller, false, dummy);
        removePath(app, true, dummy);
    }
    const std::wstring proxi = app.substr(0, app.find_last_of(L'\\'));
    RemoveDirectoryW(proxi.c_str());   // only if empty
    return later;
}

// ---------------------------------------------------------------------------
// The test after installing. The installer starts itself with "/check vst3"
// or "/check vst2"; that process loads the installed plugin and reports each
// step on stdout, so a crash or hang inside the plugin cannot take the
// installer down: it is reported instead.
// ---------------------------------------------------------------------------
HANDLE gCheckOut = nullptr;
void checkOut(const char* line)
{
    std::string s = std::string(line) + "\r\n";
    DWORD w = 0;
    if (gCheckOut != nullptr && gCheckOut != INVALID_HANDLE_VALUE) WriteFile(gCheckOut, s.data(), (DWORD)s.size(), &w, nullptr);
}
std::string narrowPath(const std::wstring& w)
{
    std::string r;
    for (wchar_t c : w) r += (c < 128) ? (char)c : '?';
    return r;
}
LONG WINAPI crashFilter(EXCEPTION_POINTERS* ep)
{
    void* addr = ep->ExceptionRecord->ExceptionAddress;
    HMODULE m = nullptr;
    wchar_t name[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(addr), &m) && m != nullptr)
        GetModuleFileNameW(m, name, MAX_PATH);
    std::wstring base = name;
    base = base.substr(base.find_last_of(L'\\') + 1);
    char buf[512];
    std::snprintf(buf, sizeof(buf), "CRASH: exception 0x%08lX in %s at offset 0x%llX", (unsigned long)ep->ExceptionRecord->ExceptionCode,
                  narrowPath(base).c_str(), (unsigned long long)((ULONG_PTR)addr - (ULONG_PTR)m));
    checkOut(buf);
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_EXECUTE_HANDLER;
}
template <class T>
T procAddress(HMODULE m, const char* name)
{
    FARPROC f = GetProcAddress(m, name);
    T t;
    static_assert(sizeof(t) == sizeof(f), "function pointer size");
    std::memcpy(&t, &f, sizeof(t));
    return t;
}

// An invisible (fully transparent, no taskbar button) window to open the plugin's editor in.
struct HiddenParent : tpprobe::EditorTarget
{
    HWND wnd = nullptr;
    HiddenParent()
    {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"TriPhaseChorusCheckHost";
        RegisterClassExW(&wc);
        wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, wc.lpszClassName, L"", WS_POPUP,
                              0, 0, 1000, 400, nullptr, nullptr, wc.hInstance, nullptr);
        if (wnd != nullptr)
        {
            SetLayeredWindowAttributes(wnd, 0, 0, LWA_ALPHA);
            ShowWindow(wnd, SW_SHOWNOACTIVATE);
        }
    }
    ~HiddenParent() { if (wnd != nullptr) DestroyWindow(wnd); }
    const char* platform() override { return "HWND"; }
    void* parent() override { return wnd; }
    void pump(int ms) override
    {
        const DWORD end = GetTickCount() + (DWORD)ms;
        MSG m;
        while ((int)(end - GetTickCount()) > 0)
        {
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
            Sleep(10);
        }
    }
};

int childCheck(const wchar_t* kind)
{
    gCheckOut = GetStdHandle(STD_OUTPUT_HANDLE);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(crashFilter);
    const bool vst2 = lstrcmpiW(kind, L"vst2") == 0;
    const std::wstring path = vst2 ? vst2Path() : vst3Path();
    tpprobe::say(checkOut, "file: %s", narrowPath(path).c_str());
    HMODULE m = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (m == nullptr)
    {
        const DWORD err = GetLastError();
        char msg[256] = {0};
        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), msg, sizeof(msg), nullptr);
        for (char& c : msg) if (c == '\r' || c == '\n') c = ' ';
        tpprobe::say(checkOut, "FAIL: Windows could not load the plugin file (error %lu: %s)", (unsigned long)err, msg);
        return 20;
    }
    HiddenParent win;
    int r = 0;
    if (vst2)
        r = tpprobe::runVst2(procAddress<AEffect* (*)(audioMasterCallback)>(m, "VSTPluginMain"), checkOut, &win);
    else
    {
        auto init = procAddress<bool (*)()>(m, "InitDll");
        auto exitDll = procAddress<bool (*)()>(m, "ExitDll");
        auto factory = procAddress<Steinberg::IPluginFactory* (PLUGIN_API*)()>(m, "GetPluginFactory");
        if (init == nullptr || factory == nullptr) { checkOut("FAIL: the VST3 entry points are missing"); return 21; }
        if (!init()) { checkOut("FAIL: InitDll returned false"); return 22; }
        r = tpprobe::run(factory(), checkOut, &win);
        if (exitDll != nullptr) exitDll();
    }
    return r;   // the library is left loaded: the process ends here anyway
}

struct CheckResult { bool ok = false; std::string log; };

CheckResult runCheck(const wchar_t* kind)
{
    CheckResult res;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { res.log = "FAIL: could not start the test (pipe)\r\n"; return res; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    std::wstring cmd = L"\"" + selfPath() + L"\" /check " + kind;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
    {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "FAIL: could not start the test (error %lu)\r\n", (unsigned long)GetLastError());
        res.log = buf;
        CloseHandle(rd); CloseHandle(wr);
        return res;
    }
    CloseHandle(wr);
    auto drain = [&]()
    {
        DWORD avail = 0;
        while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0)
        {
            char buf[2048];
            DWORD n = 0;
            if (!ReadFile(rd, buf, avail < sizeof(buf) ? avail : (DWORD)sizeof(buf), &n, nullptr) || n == 0) break;
            res.log.append(buf, n);
        }
    };
    const DWORD start = GetTickCount();
    bool timedOut = false;
    for (;;)
    {
        drain();
        if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) { drain(); break; }
        if (GetTickCount() - start > 30000) { TerminateProcess(pi.hProcess, 1); timedOut = true; drain(); break; }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread); CloseHandle(rd);
    if (timedOut) res.log += "FAIL: the test did not finish within 30 seconds\r\n";
    else if (code >= 0xC0000000u && res.log.find("CRASH") == std::string::npos)
    {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "CRASH: the test process stopped with code 0x%08lX\r\n", (unsigned long)code);
        res.log += buf;
    }
    res.ok = !timedOut && code == 0;
    return res;
}

// ---------------------------------------------------------------------------
// The panel picture (rendered with the plugin's own panel code)
// ---------------------------------------------------------------------------
struct BannerHost : tpui::ParamHost
{
    TriPhaseChorus p;
    int numParams() override { return p.numParams(); }
    const char* paramName(int i) override { return p.param(i).name.c_str(); }
    const char* paramUnit(int i) override { return p.param(i).unit.c_str(); }
    int paramSteps(int i) override
    {
        const mpc::Param& q = p.param(i);
        return q.kind == mpc::Param::Kind::Bool ? 1 : q.kind == mpc::Param::Kind::Choice ? (int)q.choices.size() - 1 : 0;
    }
    float defaultNorm(int i) override { return p.param(i).toNormalised(p.param(i).def); }
    float getNorm(int i) override { return p.getNormalised(i); }
    std::string valueText(int i, float norm) override
    {
        std::string s;
        const float plain = p.param(i).toPlain(norm);
        if (!p.formatValue(i, plain, s)) s = p.param(i).display(plain);
        return s;
    }
    void beginEdit(int) override {}
    void performEdit(int, float) override {}
    void endEdit(int) override {}
    int numPrograms() override { return p.numPrograms(); }
    std::string programName(int i) override { return p.programName(i); }
    void loadProgram(int) override {}
};

// ---------------------------------------------------------------------------
// The window
// ---------------------------------------------------------------------------
enum { kIdInstall = 1001, kIdCancel = 1002, kIdUninstall = 1003, kIdDetails = 1004 };
const UINT kMsgChecked = WM_APP + 1;
const int kBaseW = 620, kBaseH = 474;

struct Ui
{
    HWND wnd = nullptr, install = nullptr, cancel = nullptr, remove = nullptr, detailsButton = nullptr, details = nullptr;
    HFONT title = nullptr, text = nullptr, small = nullptr, mono = nullptr;
    HBRUSH bg = nullptr;
    float scale = 1.0f;
    std::vector<uint8_t> banner;   // BGRX
    int bannerW = 0, bannerH = 0;
    std::wstring status;
    COLORREF statusColor = RGB(225, 225, 225);
    bool done = false;
    bool showDetails = false;

    int s(int v) const { return (int)(v * scale + 0.5f); }
} ui;

HFONT makeFont(int pt, int weight)
{
    HDC dc = GetDC(nullptr);
    const int h = -MulDiv(pt, GetDeviceCaps(dc, LOGPIXELSY), 72);
    ReleaseDC(nullptr, dc);
    return CreateFontW(h, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

void setStatus(const std::wstring& t, COLORREF c)
{
    ui.status = t;
    ui.statusColor = c;
    InvalidateRect(ui.wnd, nullptr, TRUE);
}

void layoutButtons()
{
    const int bw = ui.s(112), bh = ui.s(32), y = ui.s(kBaseH - 52);
    SetWindowPos(ui.install, nullptr, ui.s(kBaseW - 20) - bw, y, bw, bh, SWP_NOZORDER);
    const int cancelX = ui.done ? ui.s(kBaseW - 20) - bw : ui.s(kBaseW - 20) - 2 * bw - ui.s(10);   // "Close" takes Install's place
    SetWindowPos(ui.cancel, nullptr, cancelX, y, bw, bh, SWP_NOZORDER);
    SetWindowPos(ui.remove, nullptr, ui.s(20), y, bw, bh, SWP_NOZORDER);
    SetWindowPos(ui.detailsButton, nullptr, ui.s(20), y, ui.s(150), bh, SWP_NOZORDER);
    const int bx = ui.s(20), by = ui.s(20), bwid = ui.s(kBaseW - 40);
    SetWindowPos(ui.details, nullptr, bx, by, bwid, bwid * 314 / 900, SWP_NOZORDER);   // where the panel picture is
}

void setDetailsVisible(bool on)
{
    ui.showDetails = on;
    ShowWindow(ui.details, on ? SW_SHOW : SW_HIDE);
    SetWindowTextW(ui.detailsButton, on ? L"Hide test details" : L"Show test details");
    InvalidateRect(ui.wnd, nullptr, TRUE);
}

void initialStatus()
{
    if (isInstalled())
    {
        setStatus(L"TriPhase Chorus is already installed on this PC. Click Install to update it, or Uninstall to remove it.", RGB(225, 225, 225));
        ShowWindow(ui.remove, SW_SHOW);
    }
    else
    {
        setStatus(L"Click Install. It takes a second.", RGB(225, 225, 225));
        ShowWindow(ui.remove, SW_HIDE);
    }
}

void finished(const std::wstring& message, COLORREF color = RGB(120, 220, 140))
{
    ui.done = true;
    ShowWindow(ui.install, SW_HIDE);
    ShowWindow(ui.remove, SW_HIDE);
    EnableWindow(ui.cancel, TRUE);
    SetWindowTextW(ui.cancel, L"Close");
    layoutButtons();
    SendMessageW(ui.cancel, BM_SETSTYLE, BS_DEFPUSHBUTTON, TRUE);
    SetFocus(ui.cancel);
    setStatus(message, color);
}

DWORD WINAPI checkThread(void*)
{
    auto* results = new CheckResult[2]{runCheck(L"vst3"), runCheck(L"vst2")};
    if (!PostMessageW(ui.wnd, kMsgChecked, 0, reinterpret_cast<LPARAM>(results))) delete[] results;
    return 0;
}

void showCheckResults(const CheckResult* r)
{
    std::string text = "TriPhase Chorus " + narrowPath(kVersion) + " - test on this PC\r\n\r\n";
    text += std::string("VST3 (Reason 12.5 and newer, most programs): ") + (r[0].ok ? "OK" : "PROBLEM") + "\r\n" + r[0].log + "\r\n";
    text += std::string("VST2 (older Reason and other older programs): ") + (r[1].ok ? "OK" : "PROBLEM") + "\r\n" + r[1].log;
    std::wstring w;
    for (char c : text) w += (wchar_t)(unsigned char)c;
    // the log uses \n from the probe; the edit control needs \r\n
    std::wstring fixedText;
    for (size_t i = 0; i < w.size(); ++i)
    {
        if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r')) fixedText += L'\r';
        fixedText += w[i];
    }
    SetWindowTextW(ui.details, fixedText.c_str());
    ShowWindow(ui.detailsButton, SW_SHOW);
    if (r[0].ok && r[1].ok)
    {
        finished(L"Done! Installed and tested on this PC. Start (or restart) your music program: TriPhase Chorus by Proxi "
                 L"is in its list of effects.");
        setDetailsVisible(false);
    }
    else
    {
        finished(L"Installed, but the test found a problem. Please take a photo of this window and send it to "
                 L"the person who gave you the plugin.", RGB(255, 170, 90));
        setDetailsVisible(true);
    }
}

void paint(HWND wnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(wnd, &ps);
    RECT rc; GetClientRect(wnd, &rc);
    FillRect(dc, &rc, ui.bg);

    // panel picture (the test details take its place when shown)
    const int bx = ui.s(20), by = ui.s(20), bw = ui.s(kBaseW - 40), bh = bw * 314 / 900;
    if (!ui.banner.empty() && !ui.showDetails)
    {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = ui.bannerW;
        bmi.bmiHeader.biHeight = -ui.bannerH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchDIBits(dc, bx, by, bw, bh, 0, 0, ui.bannerW, ui.bannerH, ui.banner.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    }

    SetBkMode(dc, TRANSPARENT);
    int y = by + bh + ui.s(16);
    SelectObject(dc, ui.title);
    SetTextColor(dc, RGB(245, 245, 242));
    std::wstring t = std::wstring(kProduct) + L"  " + kVersion;
    RECT r{bx, y, bx + bw, y + ui.s(30)};
    DrawTextW(dc, t.c_str(), -1, &r, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
    y += ui.s(30);
    SelectObject(dc, ui.small);
    SetTextColor(dc, RGB(165, 165, 165));
    r = RECT{bx, y, bx + bw, y + ui.s(20)};
    DrawTextW(dc, L"Triple-phase BBD ensemble chorus, after the Kawai SX-240  \x00B7  by Proxi", -1, &r, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
    y += ui.s(28);
    SelectObject(dc, ui.text);
    SetTextColor(dc, RGB(225, 225, 225));
    r = RECT{bx, y, bx + bw, y + ui.s(44)};
    DrawTextW(dc, L"This adds the TriPhase Chorus plugin (VST3 and VST2) to this PC, for music programs such as "
                  L"Reason (old and new), Ableton Live, FL Studio and Cubase.", -1, &r, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    y += ui.s(52);
    SetTextColor(dc, ui.statusColor);
    r = RECT{bx, y, bx + bw, y + ui.s(48)};
    DrawTextW(dc, ui.status.c_str(), -1, &r, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    EndPaint(wnd, &ps);
}

void doUninstall(bool askFirst)
{
    if (askFirst && MessageBoxW(ui.wnd, L"Remove TriPhase Chorus from this PC?", L"Uninstall TriPhase Chorus", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    const bool later = uninstall();
    if (ui.wnd == nullptr) return;
    finished(later ? L"TriPhase Chorus was removed. A few files were still in use; they disappear after the next restart of the PC."
                   : L"TriPhase Chorus was removed from this PC.");
}

LRESULT CALLBACK wndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT: paint(wnd); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_CTLCOLORBTN: return reinterpret_cast<LRESULT>(ui.bg);
        case WM_CTLCOLORSTATIC:   // the read-only details box
        case WM_CTLCOLOREDIT:
        {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, RGB(220, 220, 220));
            SetBkColor(dc, RGB(36, 36, 40));
            static HBRUSH box = CreateSolidBrush(RGB(36, 36, 40));
            return reinterpret_cast<LRESULT>(box);
        }
        case kMsgChecked:
        {
            CheckResult* r = reinterpret_cast<CheckResult*>(lp);
            SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW)));
            showCheckResults(r);
            delete[] r;
            return 0;
        }
        case DM_GETDEFID:   // Enter (via IsDialogMessage) presses the highlighted button
            return MAKELRESULT(ui.done ? kIdCancel : kIdInstall, DC_HASDEFID);
        case WM_COMMAND:
            switch (LOWORD(wp))
            {
                case IDOK:
                    if (ui.done) { DestroyWindow(wnd); return 0; }
                    [[fallthrough]];
                case kIdInstall:
                {
                    SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_WAIT)));
                    const std::wstring err = install();
                    SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW)));
                    if (!err.empty()) { setStatus(err, RGB(255, 110, 90)); return 0; }
                    // installed: now test it (in the background, so the window stays responsive)
                    EnableWindow(ui.install, FALSE);
                    EnableWindow(ui.remove, FALSE);
                    EnableWindow(ui.cancel, FALSE);
                    setStatus(L"Installed. Now testing the plugin on this PC (a few seconds)...", RGB(225, 225, 225));
                    HANDLE t = CreateThread(nullptr, 0, checkThread, nullptr, 0, nullptr);
                    if (t != nullptr) CloseHandle(t);
                    else finished(L"Done! Start (or restart) your music program: TriPhase Chorus by Proxi is in its list of effects.");
                    return 0;
                }
                case kIdUninstall: doUninstall(true); return 0;
                case kIdDetails: setDetailsVisible(!ui.showDetails); return 0;
                case kIdCancel: case IDCANCEL: DestroyWindow(wnd); return 0;
            }
            break;
        case WM_CLOSE: DestroyWindow(wnd); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

void renderBanner()
{
    BannerHost host;
    tpui::Panel panel(&host);
    panel.update();
    const tpui::Canvas& img = panel.image();
    ui.bannerW = img.width();
    ui.bannerH = img.height();
    ui.banner.resize((size_t)ui.bannerW * (size_t)ui.bannerH * 4);
    const uint8_t* src = img.data();
    for (size_t i = 0, n = (size_t)ui.bannerW * (size_t)ui.bannerH; i < n; ++i)
    {
        ui.banner[4 * i] = src[4 * i + 2]; ui.banner[4 * i + 1] = src[4 * i + 1]; ui.banner[4 * i + 2] = src[4 * i]; ui.banner[4 * i + 3] = 255;
    }
}

int runWindow(HINSTANCE inst, bool startUninstall)
{
    HDC dc = GetDC(nullptr);
    ui.scale = (float)GetDeviceCaps(dc, LOGPIXELSX) / 96.0f;
    ReleaseDC(nullptr, dc);
    ui.bg = CreateSolidBrush(RGB(24, 24, 26));
    ui.title = makeFont(15, FW_SEMIBOLD);
    ui.text = makeFont(10, FW_NORMAL);
    ui.small = makeFont(9, FW_NORMAL);
    ui.mono = CreateFontW(-MulDiv(8, (int)(96 * ui.scale + 0.5f), 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    renderBanner();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = ui.bg;
    wc.lpszClassName = L"TriPhaseChorusSetup";
    RegisterClassExW(&wc);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;   // painting never covers the buttons
    RECT r{0, 0, ui.s(kBaseW), ui.s(kBaseH)};
    AdjustWindowRect(&r, style, FALSE);
    const int w = r.right - r.left, h = r.bottom - r.top;
    const int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2, y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    ui.wnd = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, startUninstall ? L"Uninstall TriPhase Chorus" : L"TriPhase Chorus Setup",
                             style, x, y, w, h, nullptr, nullptr, inst, nullptr);
    if (ui.wnd == nullptr) return 1;
    ui.install = CreateWindowExW(0, L"BUTTON", L"Install", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 10, 10, ui.wnd, (HMENU)(INT_PTR)kIdInstall, inst, nullptr);
    ui.cancel = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10, ui.wnd, (HMENU)(INT_PTR)kIdCancel, inst, nullptr);
    ui.remove = CreateWindowExW(0, L"BUTTON", L"Uninstall", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10, ui.wnd, (HMENU)(INT_PTR)kIdUninstall, inst, nullptr);
    ui.detailsButton = CreateWindowExW(0, L"BUTTON", L"Show test details", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10, 10, ui.wnd, (HMENU)(INT_PTR)kIdDetails, inst, nullptr);
    ui.details = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 0, 10, 10, ui.wnd, nullptr, inst, nullptr);
    for (HWND b : {ui.install, ui.cancel, ui.remove, ui.detailsButton}) SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(ui.text), TRUE);
    SendMessageW(ui.details, WM_SETFONT, reinterpret_cast<WPARAM>(ui.mono), TRUE);
    layoutButtons();
    initialStatus();
    ShowWindow(ui.wnd, SW_SHOWNORMAL);
    UpdateWindow(ui.wnd);
    SetFocus(ui.install);
    if (startUninstall) doUninstall(true);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0)
    {
        if (IsDialogMessageW(ui.wnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    bool silent = false, removeMode = false;
    std::wstring check;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv != nullptr && i < argc; ++i)
    {
        if (lstrcmpiW(argv[i], L"/S") == 0 || lstrcmpiW(argv[i], L"/silent") == 0) silent = true;
        if (lstrcmpiW(argv[i], L"/uninstall") == 0) removeMode = true;
        if (lstrcmpiW(argv[i], L"/check") == 0 && i + 1 < argc) check = argv[++i];
    }
    if (argv != nullptr) LocalFree(argv);

    if (!check.empty()) return childCheck(check.c_str());
    if (silent) return removeMode ? (uninstall(), 0) : (install().empty() ? 0 : 1);
    return runWindow(inst, removeMode);
}
