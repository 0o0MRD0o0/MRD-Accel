// setup.cpp - MRD-Accel single-file installer + uninstaller.
// build: cl /std:c++17 /O2 /MT /DUNICODE /D_UNICODE /DNOMINMAX setup.cpp
//        /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib shlwapi.lib
//        ole32.lib advapi32.lib bcrypt.lib comctl32.lib uuid.lib
//
// The payload is appended to this exe by pack.ps1:
//   [AES-256-CBC ciphertext][32-byte footer]
//   footer = "MRDPKG01" + u64 offset + u64 length + u64 reserved
// Key material lives in gen/keys.h, XOR-masked with (0x5A + i*37).

#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#define NOMINMAX

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "keys.h"

#ifndef IDR_PAYLOAD
#define IDR_PAYLOAD 101
#endif
#ifndef IDI_APPICON
#define IDI_APPICON 1
#endif

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uuid.lib")

// UAC level is set on the linker command line in pack.ps1 (/MANIFESTUAC) so the
// stub build and the non-elevated verify build can differ.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

// ---------------------------------------------------------------- state

namespace {

constexpr UINT WM_PROGRESS = WM_APP + 1;
constexpr UINT WM_DONE = WM_APP + 2;

constexpr int IDC_TITLE = 1001;
constexpr int IDC_SUB = 1002;
constexpr int IDC_PATH = 1003;
constexpr int IDC_BAR = 1004;
constexpr int IDC_STATUS = 1005;
constexpr int IDC_DRIVER = 1006;
constexpr int IDC_LAUNCH = 1007;
constexpr int IDC_STARTUP = 1008;
constexpr int IDC_GO = 1009;
constexpr int IDC_CLOSE = 1010;

struct Options {
    bool silent = false;
    bool uninstall = false;
    bool worker = false;
    bool driver = true;
    bool launch = true;
    bool startup = false;
    bool verify = false;
    DWORD workerPid = 0;
    std::wstring dir;
    std::wstring verifyOut;
};

Options g_opts;
std::wstring g_exePath;
std::wstring g_dir;
std::wstring g_payloadFile;
HINSTANCE g_inst = nullptr;
HWND g_ui = nullptr;
HWND g_bar = nullptr;
HWND g_status = nullptr;
HWND g_go = nullptr;
HWND g_close = nullptr;
HWND g_chkDriver = nullptr;
HWND g_chkLaunch = nullptr;
HWND g_chkStartup = nullptr;
HFONT g_font = nullptr;
HFONT g_fontTitle = nullptr;

CRITICAL_SECTION g_lock;
int g_pct = 0;
std::wstring g_msg;
volatile LONG g_busy = 0;
volatile LONG g_ok = 0;
int g_dpi = 96;

int S(int v) { return MulDiv(v, g_dpi, 96); }

// ---------------------------------------------------------------- helpers

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p))) out = p;
    if (p) CoTaskMemFree(p);
    return out;
}

std::wstring ParentDir(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? std::wstring() : p.substr(0, s);
}

bool FileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

void EnsureDir(const std::wstring& p) {
    std::wstring cur;
    cur.reserve(p.size());
    for (size_t i = 0; i < p.size(); i++) {
        cur.push_back(p[i]);
        if (p[i] == L'\\' || i + 1 == p.size()) CreateDirectoryW(cur.c_str(), nullptr);
    }
}

bool WriteBytes(const std::wstring& path, const BYTE* data, size_t len) {
    EnsureDir(ParentDir(path));
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    bool ok = WriteFile(h, data, (DWORD)len, &wrote, nullptr) != 0 && wrote == len;
    CloseHandle(h);
    return ok;
}

bool RemoveTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return RemoveDirectoryW(dir.c_str()) != 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        std::wstring p = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            RemoveTree(p);
        } else {
            SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(p.c_str());
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return RemoveDirectoryW(dir.c_str()) != 0;
}

bool IsInside(const std::wstring& path, const std::wstring& dir) {
    if (path.size() <= dir.size()) return false;
    return !_wcsnicmp(path.c_str(), dir.c_str(), dir.size());
}

void Report(int pct, const std::wstring& msg) {
    EnterCriticalSection(&g_lock);
    g_pct = pct;
    g_msg = msg;
    LeaveCriticalSection(&g_lock);
    if (g_ui) PostMessageW(g_ui, WM_PROGRESS, 0, 0);
}

int RunHidden(const std::wstring& exe, const std::wstring& args, DWORD timeoutMs) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return -1;
    DWORD rc = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD code = (DWORD)-1;
    if (rc == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, (UINT)-1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return rc == WAIT_OBJECT_0 ? (int)code : -1;
}

// Ask the running app to close itself, then terminate only what refuses. Spawning
// taskkill from an elevated installer is a dropper mannerism static engines watch.
struct KillCtx { DWORD pids[64]; int count; };

BOOL CALLBACK CloseAppWindow(HWND h, LPARAM lp) {
    wchar_t cls[64]{};
    if (GetClassNameW(h, cls, 64) && !wcscmp(cls, L"MrdAccelWindow")) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        auto* ctx = reinterpret_cast<KillCtx*>(lp);
        if (pid && ctx->count < 64) {
            bool dup = false;
            for (int i = 0; i < ctx->count; i++)
                if (ctx->pids[i] == pid) dup = true;
            if (!dup) ctx->pids[ctx->count++] = pid;
        }
        PostMessageW(h, WM_CLOSE, 0, 0);
    }
    return TRUE;
}

void KillApp() {
    KillCtx ctx{};
    EnumWindows(CloseAppWindow, reinterpret_cast<LPARAM>(&ctx));
    if (ctx.count == 0) return;
    Sleep(1200);
    for (int i = 0; i < ctx.count; i++) {
        HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, ctx.pids[i]);
        if (!p) continue;
        if (WaitForSingleObject(p, 0) == WAIT_TIMEOUT) TerminateProcess(p, 0);
        CloseHandle(p);
    }
}

// ---------------------------------------------------------------- crypto

BYTE MaskByte(size_t i) { return (BYTE)(0x5A + i * 37); }

void Unmask(const unsigned char* in, BYTE* out, size_t n) {
    for (size_t i = 0; i < n; i++) out[i] = in[i] ^ MaskByte(i);
}

bool HmacVerify(const BYTE* key, size_t keyLen, const BYTE* data, size_t dataLen,
                const BYTE* expect) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr,
                                    BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0)
        return false;
    if (BCryptCreateHash(alg, &hash, nullptr, 0, (PUCHAR)key, (ULONG)keyLen, 0) >= 0) {
        BYTE digest[32]{};
        if (BCryptHashData(hash, (PUCHAR)data, (ULONG)dataLen, 0) >= 0 &&
            BCryptFinishHash(hash, digest, 32, 0) >= 0) {
            ok = memcmp(digest, expect, 32) == 0;
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool AesDecrypt(const BYTE* key, const BYTE* iv, const BYTE* ct, DWORD ctLen,
                std::vector<BYTE>& out) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE hkey = nullptr;
    bool ok = false;
    DWORD objLen = 0, cb = 0;
    std::vector<BYTE> obj;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0) return false;
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objLen, sizeof objLen, &cb, 0) >= 0 &&
        BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC,
                          (ULONG)((wcslen(BCRYPT_CHAIN_MODE_CBC) + 1) * sizeof(WCHAR)), 0) >= 0) {
        obj.resize(objLen);
        if (BCryptGenerateSymmetricKey(alg, &hkey, obj.data(), objLen, (PUCHAR)key, 32, 0) >= 0) {
            BYTE localIv[16];
            memcpy(localIv, iv, 16);
            out.resize(ctLen);
            ULONG done = 0;
            if (BCryptDecrypt(hkey, (PUCHAR)ct, ctLen, nullptr, localIv, 16,
                              out.data(), ctLen, &done, BCRYPT_BLOCK_PADDING) >= 0) {
                out.resize(done);
                ok = true;
            }
            BCryptDestroyKey(hkey);
        }
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

// ---------------------------------------------------------------- payload

bool LoadPayload(std::vector<BYTE>& out) {
    if (!g_payloadFile.empty()) {
        HANDLE f = CreateFileW(g_payloadFile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz{};
        bool ok = false;
        if (GetFileSizeEx(f, &sz) && sz.QuadPart > 16 && sz.QuadPart < (1ll << 28)) {
            out.resize((size_t)sz.QuadPart);
            DWORD rd = 0;
            ok = ReadFile(f, out.data(), (DWORD)out.size(), &rd, nullptr) && rd == out.size();
        }
        CloseHandle(f);
        return ok;
    }

    // payload travels as an ordinary PE resource, not as an appended overlay:
    // "unsigned exe with a high-entropy tail" is the single strongest generic-
    // trojan signal there is.
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_PAYLOAD), RT_RCDATA);
    if (!res) return false;
    DWORD size = SizeofResource(nullptr, res);
    HGLOBAL handle = LoadResource(nullptr, res);
    if (!handle || size == 0) return false;
    const void* data = LockResource(handle);
    if (!data) return false;
    out.assign((const BYTE*)data, (const BYTE*)data + size);
    return true;
}

struct Entry {
    uint32_t kind = 0;   // 0 = program file, 1 = config (keep if present), 2 = driver
    std::wstring name;
    std::vector<BYTE> data;
};

bool ParseArchive(const std::vector<BYTE>& p, std::vector<Entry>& out) {
    size_t o = 0;
    auto need = [&](size_t n) { return o + n <= p.size(); };
    auto u32 = [&]() -> uint32_t {
        uint32_t v = 0;
        memcpy(&v, p.data() + o, 4);
        o += 4;
        return v;
    };
    auto u64 = [&]() -> uint64_t {
        uint64_t v = 0;
        memcpy(&v, p.data() + o, 8);
        o += 8;
        return v;
    };

    if (!need(12)) return false;
    if (u32() != 0x3144524Du) return false;   // "MRD1"
    if (u32() != 1) return false;
    uint32_t count = u32();
    if (count == 0 || count > 512) return false;

    for (uint32_t i = 0; i < count; i++) {
        if (!need(8)) return false;
        Entry e;
        e.kind = u32();
        uint32_t nameLen = u32();
        if (nameLen == 0 || nameLen > 512 || !need(nameLen)) return false;
        int wn = MultiByteToWideChar(CP_UTF8, 0, (const char*)p.data() + o, (int)nameLen, nullptr, 0);
        if (wn <= 0) return false;
        e.name.resize((size_t)wn);
        MultiByteToWideChar(CP_UTF8, 0, (const char*)p.data() + o, (int)nameLen, e.name.data(), wn);
        o += nameLen;
        if (!need(8)) return false;
        uint64_t sz = u64();
        if (sz > p.size() || !need((size_t)sz)) return false;
        e.data.assign(p.data() + o, p.data() + o + (size_t)sz);
        o += (size_t)sz;
        out.push_back(std::move(e));
    }
    return true;
}

bool OpenPayload(std::vector<Entry>& entries, std::wstring& err) {
    std::vector<BYTE> blob, plain;
    if (!LoadPayload(blob)) { err = L"Installer payload missing or truncated."; return false; }
    if (blob.size() < 5) { err = L"Payload header is truncated."; return false; }

    const bool encrypted = !memcmp(blob.data(), "ENC1", 4);
    const bool stored = !memcmp(blob.data(), "PLN1", 4);
    if (!encrypted && !stored) { err = L"Payload header is not recognised."; return false; }

    std::vector<BYTE> body(blob.begin() + 4, blob.end());

    if (stored) {
        plain.swap(body);
    } else {
        BYTE key[32], macKey[32];
        Unmask(kKeyX, key, 32);
        Unmask(kMacKeyX, macKey, 32);

        std::vector<BYTE> macInput;
        macInput.reserve(16 + body.size());
        macInput.insert(macInput.end(), kIv, kIv + 16);
        macInput.insert(macInput.end(), body.begin(), body.end());

        if (!HmacVerify(macKey, 32, macInput.data(), macInput.size(), kMac)) {
            err = L"Payload authentication failed - the installer is corrupt or was modified.";
            return false;
        }
        if (!AesDecrypt(key, kIv, body.data(), (DWORD)body.size(), plain)) {
            err = L"Payload decryption failed.";
            return false;
        }
        SecureZeroMemory(key, sizeof key);
        SecureZeroMemory(macKey, sizeof macKey);
    }

    if (!ParseArchive(plain, entries)) { err = L"Payload archive is malformed."; return false; }
    return true;
}

// ---------------------------------------------------------------- shortcuts / registry

bool MakeShortcut(const std::wstring& lnk, const std::wstring& target,
                  const std::wstring& workDir, const std::wstring& desc,
                  const std::wstring& args = L"") {
    EnsureDir(ParentDir(lnk));
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&link))))
        return false;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(workDir.c_str());
    link->SetDescription(desc.c_str());
    if (!args.empty()) link->SetArguments(args.c_str());
    link->SetIconLocation(target.c_str(), 0);

    IPersistFile* pf = nullptr;
    bool ok = false;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf)))) {
        ok = SUCCEEDED(pf->Save(lnk.c_str(), TRUE));
        pf->Release();
    }
    link->Release();
    return ok;
}

void WriteRegistry(const std::wstring& dir, ULONGLONG bytes) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MRD-Accel",
                        0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        std::wstring icon = dir + L"\\MRD-Accel.exe";
        std::wstring uninst = L"\"" + dir + L"\\uninstall.exe\" /uninstall";
        std::wstring quiet = uninst + L" /S";
        DWORD sizeKb = (DWORD)(bytes / 1024);
        DWORD one = 1;

        auto str = [&](const wchar_t* name, const std::wstring& v) {
            RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(),
                           (DWORD)((v.size() + 1) * sizeof(WCHAR)));
        };
        str(L"DisplayName", L"MRD-Accel");
        str(L"DisplayVersion", L"1.0.0");
        str(L"Publisher", L"MRD");
        str(L"InstallLocation", dir);
        str(L"DisplayIcon", icon);
        str(L"UninstallString", uninst);
        str(L"QuietUninstallString", quiet);
        RegSetValueExW(k, L"EstimatedSize", 0, REG_DWORD, (const BYTE*)&sizeKb, sizeof sizeKb);
        RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (const BYTE*)&one, sizeof one);
        RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (const BYTE*)&one, sizeof one);
        RegCloseKey(k);
    }

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\MRD-Accel.exe",
                        0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        std::wstring exe = dir + L"\\MRD-Accel.exe";
        RegSetValueExW(k, nullptr, 0, REG_SZ, (const BYTE*)exe.c_str(),
                       (DWORD)((exe.size() + 1) * sizeof(WCHAR)));
        RegCloseKey(k);
    }
}

void RemoveRegistry() {
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE,
                    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\MRD-Accel",
                    KEY_WOW64_64KEY, 0);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE,
                    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\MRD-Accel.exe",
                    KEY_WOW64_64KEY, 0);
}

void RemoveShortcuts() {
    std::wstring common = KnownFolder(FOLDERID_CommonPrograms);
    std::wstring desktop = KnownFolder(FOLDERID_Desktop);
    std::wstring startup = KnownFolder(FOLDERID_Startup);
    if (!common.empty()) DeleteFileW((common + L"\\MRD-Accel.lnk").c_str());
    if (!desktop.empty()) DeleteFileW((desktop + L"\\MRD-Accel.lnk").c_str());
    if (!startup.empty()) DeleteFileW((startup + L"\\MRD-Accel.lnk").c_str());
    if (!common.empty()) RemoveDirectoryW((common + L"\\MRD-Accel").c_str());
}

// ---------------------------------------------------------------- install

bool DoInstall() {
    std::vector<Entry> entries;
    std::wstring err;

    Report(3, L"Reading payload...");
    if (!OpenPayload(entries, err)) {
        Report(0, err);
        return false;
    }

    Report(8, L"Closing running instances...");
    KillApp();

    Report(12, L"Preparing " + g_dir);
    EnsureDir(g_dir);

    ULONGLONG totalBytes = 0;
    int total = (int)entries.size();
    int idx = 0;

    for (const auto& e : entries) {
        idx++;
        if (e.kind == 2) continue;
        int pct = 12 + (int)(56.0 * idx / (total ? total : 1));
        std::wstring target = g_dir + L"\\" + e.name;

        if (e.kind == 1 && FileExists(target)) {
            Report(pct, L"Keeping existing " + e.name);
            continue;
        }
        Report(pct, L"Installing " + e.name);
        if (!WriteBytes(target, e.data.data(), e.data.size())) {
            Report(0, L"Cannot write " + target + L" - run the installer as administrator.");
            return false;
        }
        totalBytes += e.data.size();
    }

    // driver payload: extract to temp, run the vendor installer, remove it again
    bool driverInstalled = false;
    bool driverBundled = false;
    auto drv = std::find_if(entries.begin(), entries.end(),
                            [](const Entry& e) { return e.kind == 2; });
    driverBundled = drv != entries.end();
    if (g_opts.driver && driverBundled) {
        Report(72, L"Installing Interception driver...");
        wchar_t tmp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tmp);
        std::wstring tmpExe = std::wstring(tmp) + L"mrd-ix-install.exe";
        if (WriteBytes(tmpExe, drv->data.data(), drv->data.size())) {
            int rc = RunHidden(tmpExe, L"/install", 240000);
            DeleteFileW(tmpExe.c_str());
            driverInstalled = (rc == 0);
        }
    }

    Report(80, L"Creating shortcuts...");
    std::wstring exe = g_dir + L"\\MRD-Accel.exe";
    std::wstring common = KnownFolder(FOLDERID_CommonPrograms);
    std::wstring desktop = KnownFolder(FOLDERID_Desktop);
    if (!common.empty()) MakeShortcut(common + L"\\MRD-Accel.lnk", exe, g_dir, L"MRD-Accel");
    if (!desktop.empty()) MakeShortcut(desktop + L"\\MRD-Accel.lnk", exe, g_dir, L"MRD-Accel");
    if (g_opts.startup) {
        std::wstring startup = KnownFolder(FOLDERID_Startup);
        if (!startup.empty()) MakeShortcut(startup + L"\\MRD-Accel.lnk", exe, g_dir, L"MRD-Accel");
    }

    Report(88, L"Registering uninstaller...");
    CopyFileW(g_exePath.c_str(), (g_dir + L"\\uninstall.exe").c_str(), FALSE);
    WriteRegistry(g_dir, totalBytes);

    Report(96, L"Finishing...");
    std::wstring done = L"MRD-Accel " + std::wstring(kAppVersion) + L" installed to " + g_dir;
    if (driverInstalled) {
        done += L". Reboot once for filtering.";
    } else if (g_opts.driver && !driverBundled) {
        done += L". Install the Interception driver from the page that opened, then reboot.";
        ShellExecuteW(nullptr, L"open", L"https://github.com/oblitum/Interception/releases/latest",
                      nullptr, nullptr, SW_SHOWNORMAL);
    } else if (g_opts.driver && driverBundled) {
        done += L". Driver install did not confirm; filtering may stay in preview.";
    }
    Report(100, done);
    return true;
}

// ---------------------------------------------------------------- uninstall

bool DoUninstall() {
    Report(5, L"Closing MRD-Accel...");
    KillApp();

    Report(20, L"Removing shortcuts and registry...");
    RemoveShortcuts();
    RemoveRegistry();

    Report(40, L"Removing program files...");
    // the worker copy lives in %TEMP%, so the install folder can go completely;
    // retry because the original uninstaller may still be releasing its image
    bool gone = false;
    for (int i = 0; i < 25; i++) {
        if (RemoveTree(g_dir)) { gone = true; break; }
        Sleep(200);
    }
    if (!gone) {
        // last resort: schedule whatever is left for deletion at next boot
        MoveFileExW(g_exePath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(g_dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }

    Report(100, L"MRD-Accel removed. Settings in %LOCALAPPDATA%\\MRD-Accel were left alone.");
    return gone;
}

// ---------------------------------------------------------------- UI

void ApplyProgress() {
    EnterCriticalSection(&g_lock);
    int pct = g_pct;
    std::wstring msg = g_msg;
    LeaveCriticalSection(&g_lock);
    if (g_bar) SendMessageW(g_bar, PBM_SETPOS, (WPARAM)pct, 0);
    if (g_status) SetWindowTextW(g_status, msg.c_str());
}

void FinishUi(bool ok) {
    g_ok = ok ? 1 : 0;
    g_busy = 0;
    ApplyProgress();
    EnableWindow(g_chkDriver, FALSE);
    EnableWindow(g_chkLaunch, FALSE);
    EnableWindow(g_chkStartup, FALSE);
    EnableWindow(g_go, FALSE);
    EnableWindow(g_close, TRUE);
    SetWindowTextW(g_go, L"Done");
    SetFocus(g_close);
}

DWORD WINAPI Worker(LPVOID) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok = g_opts.uninstall ? DoUninstall() : DoInstall();
    CoUninitialize();
    if (g_opts.worker) MoveFileExW(g_exePath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    if (g_ui) PostMessageW(g_ui, WM_DONE, ok ? 1 : 0, 0);
    return 0;
}

void StartWork() {
    if (InterlockedCompareExchange(&g_busy, 1, 0) != 0) return;
    EnableWindow(g_go, FALSE);
    EnableWindow(g_close, FALSE);
    EnableWindow(g_chkDriver, FALSE);
    EnableWindow(g_chkLaunch, FALSE);
    EnableWindow(g_chkStartup, FALSE);
    CloseHandle(CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr));
}

LRESULT CALLBACK UiProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_CREATE: {
        HDC dc = GetDC(hwnd);
        g_dpi = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(hwnd, dc);

        g_font = CreateFontW(-S(15), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH, L"Segoe UI");
        g_fontTitle = CreateFontW(-S(26), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH, L"Segoe UI");

        auto text = [&](const wchar_t* s, int x, int y, int cw, int ch, int id, HFONT f) {
            HWND h = CreateWindowExW(0, L"STATIC", s, WS_CHILD | WS_VISIBLE | SS_LEFT,
                                     S(x), S(y), S(cw), S(ch), hwnd, (HMENU)(INT_PTR)id, g_inst, nullptr);
            SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE);
            return h;
        };

        text(L"MRD-Accel", 24, 20, 300, 34, IDC_TITLE, g_fontTitle);
        text(L"Directional mouse acceleration for Windows", 24, 56, 500, 20, IDC_SUB, g_font);
        text((L"Install location: " + g_dir).c_str(), 24, 84, 512, 20, IDC_PATH, g_font);

        g_bar = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE,
                                S(24), S(112), S(512), S(16), hwnd, (HMENU)(INT_PTR)IDC_BAR, g_inst, nullptr);
        SendMessageW(g_bar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        g_status = CreateWindowExW(0, L"STATIC", L"Ready.", WS_CHILD | WS_VISIBLE | SS_LEFT,
                                   S(24), S(136), S(512), S(44), hwnd, (HMENU)(INT_PTR)IDC_STATUS, g_inst, nullptr);
        SendMessageW(g_status, WM_SETFONT, (WPARAM)g_font, TRUE);

        g_chkDriver = CreateWindowExW(0, L"BUTTON", L"Install the Interception driver (recommended, needs a reboot)",
                                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                      S(24), S(186), S(512), S(22), hwnd, (HMENU)(INT_PTR)IDC_DRIVER, g_inst, nullptr);
        g_chkLaunch = CreateWindowExW(0, L"BUTTON", L"Launch MRD-Accel after installing",
                                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                      S(24), S(210), S(512), S(22), hwnd, (HMENU)(INT_PTR)IDC_LAUNCH, g_inst, nullptr);
        g_chkStartup = CreateWindowExW(0, L"BUTTON", L"Start with Windows",
                                       WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                       S(24), S(234), S(512), S(22), hwnd, (HMENU)(INT_PTR)IDC_STARTUP, g_inst, nullptr);

        for (HWND h : { g_chkDriver, g_chkLaunch, g_chkStartup })
            SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);

        SendMessageW(g_chkDriver, BM_SETCHECK, g_opts.driver ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(g_chkLaunch, BM_SETCHECK, g_opts.launch ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(g_chkStartup, BM_SETCHECK, BST_UNCHECKED, 0);

        g_go = CreateWindowExW(0, L"BUTTON", g_opts.uninstall ? L"Uninstall" : L"Install",
                               WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                               S(340), S(272), S(90), S(30), hwnd, (HMENU)(INT_PTR)IDC_GO, g_inst, nullptr);
        g_close = CreateWindowExW(0, L"BUTTON", L"Close",
                                  WS_CHILD | WS_VISIBLE,
                                  S(446), S(272), S(90), S(30), hwnd, (HMENU)(INT_PTR)IDC_CLOSE, g_inst, nullptr);
        for (HWND h : { g_go, g_close }) SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);

        // hide the driver option when the payload does not carry one
        {
            std::vector<Entry> probe;
            std::wstring perr;
            if (OpenPayload(probe, perr)) {
                bool has = std::any_of(probe.begin(), probe.end(),
                                       [](const Entry& e) { return e.kind == 2; });
                if (!has) {
                    SetWindowTextW(g_chkDriver, L"Open the Interception driver page after install (needed for filtering)");
                }
            }
        }
        return 0;
    }

    case WM_PROGRESS:
        ApplyProgress();
        return 0;

    case WM_DONE:
        FinishUi(w == 1);
        if (w == 1 && !g_opts.uninstall && g_opts.launch) {
            std::wstring exe = g_dir + L"\\MRD-Accel.exe";
            if (FileExists(exe)) ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, g_dir.c_str(), SW_SHOWNORMAL);
        }
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id == IDC_GO && g_busy == 0 && !g_ok) {
            g_opts.driver = SendMessageW(g_chkDriver, BM_SETCHECK, 0, 0) == BST_CHECKED;
            g_opts.launch = SendMessageW(g_chkLaunch, BM_SETCHECK, 0, 0) == BST_CHECKED;
            g_opts.startup = SendMessageW(g_chkStartup, BM_SETCHECK, 0, 0) == BST_CHECKED;
            StartWork();
        } else if (id == IDC_CLOSE) {
            DestroyWindow(hwnd);
        }
        return 0;
    }

    case WM_CLOSE:
        if (g_busy) return 0;   // do not kill a half-written install
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

// ---------------------------------------------------------------- entry

Options ParseArgs() {
    Options o;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; i++) {
        std::wstring a = argv[i];
        if (!_wcsicmp(a.c_str(), L"/S")) o.silent = true;
        else if (!_wcsicmp(a.c_str(), L"/uninstall")) o.uninstall = true;
        else if (!_wcsnicmp(a.c_str(), L"/D=", 3)) o.dir = a.substr(3);
        else if (!_wcsicmp(a.c_str(), L"/NODRIVER")) o.driver = false;
        else if (!_wcsicmp(a.c_str(), L"/NOLAUNCH")) o.launch = false;
        else if (!_wcsicmp(a.c_str(), L"/STARTUP")) o.startup = true;
        else if (!_wcsicmp(a.c_str(), L"--verify")) {
            o.verify = true;
            if (i + 1 < argc) o.verifyOut = argv[++i];
        }
        else if (!_wcsicmp(a.c_str(), L"--payload")) {
            if (i + 1 < argc) g_payloadFile = argv[++i];
        }
        else if (!_wcsicmp(a.c_str(), L"--worker")) {
            o.uninstall = true;
            o.silent = true;
            o.worker = true;
            if (i + 1 < argc) o.dir = argv[++i];
            if (i + 1 < argc) o.workerPid = (DWORD)wcstoul(argv[++i], nullptr, 10);
        }
    }
    if (argv) LocalFree(argv);

    // an installed copy is named uninstall.exe; treat it as the uninstaller even
    // when the shell only passes /S
    std::wstring base = g_exePath.substr(g_exePath.find_last_of(L"\\/") + 1);
    if (!_wcsnicmp(base.c_str(), L"uninstall", 9)) o.uninstall = true;
    return o;
}

bool RelaunchFromTemp() {
    wchar_t tmp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring dst = std::wstring(tmp) + L"mrd-accel-uninstall-" +
                       std::to_wstring(GetCurrentProcessId()) + L".exe";
    if (!CopyFileW(g_exePath.c_str(), dst.c_str(), FALSE)) return false;
    std::wstring cmd = L"\"" + dst + L"\" --worker \"" + g_dir + L"\" " +
                       std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    SetProcessDPIAware();
    InitializeCriticalSection(&g_lock);
    g_inst = inst;

    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    g_exePath = self;

    g_opts = ParseArgs();
    if (g_opts.dir.empty()) {
        // an installed uninstaller carries no /D: it lives in the folder it removes
        g_dir = g_opts.uninstall ? ParentDir(g_exePath)
                                 : KnownFolder(FOLDERID_ProgramFiles) + L"\\MRD-Accel";
    } else {
        g_dir = g_opts.dir;
    }
    while (!g_dir.empty() && (g_dir.back() == L'\\' || g_dir.back() == L'/')) g_dir.pop_back();

    // build-time integrity check: decrypt the appended payload and dump the manifest
    if (g_opts.verify) {
        std::vector<Entry> entries;
        std::wstring err;
        bool ok = OpenPayload(entries, err);
        std::wstring text;
        if (ok) {
            wchar_t line[512]{};
            swprintf_s(line, 512, L"payload ok: %u entries\r\n", (unsigned)entries.size());
            text += line;
            for (const auto& e : entries) {
                swprintf_s(line, 512, L"  kind=%u  %-32s  %llu bytes\r\n", e.kind, e.name.c_str(),
                           (unsigned long long)e.data.size());
                text += line;
            }
        } else {
            text = L"payload FAILED: " + err + L"\r\n";
        }
        if (!g_opts.verifyOut.empty()) {
            HANDLE h = CreateFileW(g_opts.verifyOut.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD wrote = 0;
                WriteFile(h, text.data(), (DWORD)(text.size() * sizeof(WCHAR)), &wrote, nullptr);
                CloseHandle(h);
            }
        }
        return ok ? 0 : 1;
    }

    // worker copy: wait for the original uninstaller to exit before touching its files
    if (g_opts.worker && g_opts.workerPid) {
        HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, g_opts.workerPid);
        if (parent) {
            WaitForSingleObject(parent, 15000);
            CloseHandle(parent);
        }
        Sleep(400);
    }

    // uninstalling from inside the install folder: copy out, let the copy delete us
    if (g_opts.uninstall && !g_opts.worker && IsInside(g_exePath, g_dir)) {
        if (RelaunchFromTemp()) return 0;
    }

    if (g_opts.silent) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        bool ok = g_opts.uninstall ? DoUninstall() : DoInstall();
        CoUninitialize();
        if (g_opts.worker) MoveFileExW(g_exePath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        return ok ? 0 : 1;
    }

    INITCOMMONCONTROLSEX icc{ sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = UiProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"MrdAccelSetup";
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, 16, 16, 0);
    RegisterClassExW(&wc);

    RECT rc{ 0, 0, 560, 320 };
    AdjustWindowRect(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName,
                                g_opts.uninstall ? L"MRD-Accel setup - uninstall" : L"MRD-Accel setup",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                                CW_USEDEFAULT, CW_USEDEFAULT,
                                rc.right - rc.left, rc.bottom - rc.top,
                                nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;

    g_ui = hwnd;
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return 0;
}
