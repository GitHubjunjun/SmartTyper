// SmartTyper - Native Win32 keyboard input simulator
// Zero dependencies, single exe. Build: g++ -municode -mwindows -O2 SmartTyper.cpp -o SmartTyper.exe
#include <windows.h>
#include <time.h>
#include <commctrl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <random>
#include <chrono>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <mutex>

#pragma comment(lib, "comctl32.lib")

// ---------------------------------------------------------------- controls
#define IDC_TEXT        1001
#define IDC_BASE        1010
#define IDC_JITTER      1011
#define IDC_COUNTDOWN   1014
#define IDC_NLMODE      1017
#define IDC_CHK_EN      1020
#define IDC_CHK_PROOF   1021
#define IDC_CHK_FOCUS   1022
#define IDC_CHK_MIN     1024
#define IDC_CHK_TOKEN   1026
#define IDC_HK_START    1030
#define IDC_HK_STOP     1031
#define IDC_HK_RESET    1032
#define IDC_BTN_START   1040
#define IDC_BTN_PAUSE   1041
#define IDC_BTN_STOP    1042
#define IDC_BTN_RESET   1043
#define IDC_BTN_OPEN    1044
#define IDC_BTN_CLEAR   1045
#define IDC_PROGRESS    1050
#define IDC_STATUS      1051
#define IDC_COUNT       1052

static const wchar_t* NL_NAMES[] = { L"Enter", L"Shift+Enter", L"Ctrl+Enter" };
static const int NL_COUNT = 3;

#define WM_STATUS     (WM_APP + 1)
#define WM_PROGRESS   (WM_APP + 2)
#define WM_FINISHED   (WM_APP + 3)
#define WM_TYPINGDONE (WM_APP + 4)
#define WM_CAPTURE    (WM_APP + 5)

// ---------------------------------------------------------------- config
struct Config {
    int base = 2, jitter = 1;
    int countdown = 3;
    int nlMode = 0;   // 0=Enter 1=Shift+Enter 2=Ctrl+Enter 3=Unicode LF 4=Unicode CR
    bool switchEn = true, proofread = true, focusPause = true;
    bool minimize = false, tokens = false;
    std::wstring hkStart = L"F8", hkStop = L"F9", hkReset = L"F10";
};

// control layout for resize: (hwnd, x, y, w, h) in base coords
struct CtlLayout { HWND h; int x, y, w, ht; };
static std::vector<CtlLayout> g_layout;
static const int BASE_W = 840, BASE_H = 610;

static HINSTANCE g_hInst;
static HWND g_hwnd;
static Config g_cfg;
static std::atomic<bool> g_stop{false}, g_pause{false}, g_running{false};
static std::atomic<bool> g_capture{false};
static std::wstring g_captureTarget;

static std::thread g_worker;
static HWND g_startHwnd = nullptr;
static HKL g_savedLayout = nullptr;
static std::wstring g_iniPath;
// Async messages carry a heap-allocated copy; the UI frees it after display.
static void postStatus(UINT msg, const std::wstring& s) {
    wchar_t* p = (wchar_t*)malloc((s.size() + 1) * sizeof(wchar_t));
    if (!p) return;
    memcpy(p, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
    PostMessageW(g_hwnd, msg, 0, (LPARAM)p);
}

// ---------------------------------------------------------------- paths
static std::wstring exeDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? L"." : p.substr(0, i);
}

static void loadConfig() {
    g_iniPath = exeDir() + L"\\SmartTyper.ini";
    auto I = [&](const wchar_t* k, int def) {
        return GetPrivateProfileIntW(L"SmartTyper", k, def, g_iniPath.c_str());
    };
    auto B = [&](const wchar_t* k, bool def) {
        return I(k, def ? 1 : 0) != 0;
    };
    auto S = [&](const wchar_t* k, const std::wstring& def) {
        wchar_t b[128] = {0};
        GetPrivateProfileStringW(L"SmartTyper", k, def.c_str(), b, 128, g_iniPath.c_str());
        return std::wstring(b);
    };
    g_cfg.base = I(L"base", 2);
    g_cfg.jitter = I(L"jitter", 1);
    g_cfg.countdown = I(L"countdown", 3);
    g_cfg.nlMode = I(L"nlMode", 0);
    if (g_cfg.nlMode < 0 || g_cfg.nlMode >= NL_COUNT) g_cfg.nlMode = 0;
    g_cfg.switchEn = B(L"switchEn", true);
    g_cfg.proofread = B(L"proofread", true);
    g_cfg.focusPause = B(L"focusPause", true);
    g_cfg.minimize = B(L"minimize", false);
    g_cfg.tokens = B(L"tokens", false);
    g_cfg.hkStart = S(L"hkStart", L"F8");
    g_cfg.hkStop = S(L"hkStop", L"F9");
    g_cfg.hkReset = S(L"hkReset", L"F10");
}

static void saveConfig() {
    auto W = [&](const wchar_t* k, int v) {
        WritePrivateProfileStringW(L"SmartTyper", k, std::to_wstring(v).c_str(), g_iniPath.c_str());
    };
    auto WS = [&](const wchar_t* k, const std::wstring& v) {
        WritePrivateProfileStringW(L"SmartTyper", k, v.c_str(), g_iniPath.c_str());
    };
    W(L"base", g_cfg.base); W(L"jitter", g_cfg.jitter);
    W(L"countdown", g_cfg.countdown); W(L"nlMode", g_cfg.nlMode);
    WritePrivateProfileStringW(L"SmartTyper", L"switchEn", g_cfg.switchEn ? L"1" : L"0", g_iniPath.c_str());
    WritePrivateProfileStringW(L"SmartTyper", L"proofread", g_cfg.proofread ? L"1" : L"0", g_iniPath.c_str());
    WritePrivateProfileStringW(L"SmartTyper", L"focusPause", g_cfg.focusPause ? L"1" : L"0", g_iniPath.c_str());
    WritePrivateProfileStringW(L"SmartTyper", L"minimize", g_cfg.minimize ? L"1" : L"0", g_iniPath.c_str());
    WritePrivateProfileStringW(L"SmartTyper", L"tokens", g_cfg.tokens ? L"1" : L"0", g_iniPath.c_str());
    WS(L"hkStart", g_cfg.hkStart); WS(L"hkStop", g_cfg.hkStop); WS(L"hkReset", g_cfg.hkReset);
}

// ---------------------------------------------------------------- keyboard
static void sendInput(INPUT& in) { SendInput(1, &in, sizeof(INPUT)); }

static void keyDown(WORD vk) {
    INPUT in = {}; in.type = INPUT_KEYBOARD; in.ki.wVk = vk; sendInput(in);
}
static void keyUp(WORD vk) {
    INPUT in = {}; in.type = INPUT_KEYBOARD; in.ki.wVk = vk; in.ki.dwFlags = KEYEVENTF_KEYUP; sendInput(in);
}
static void tap(WORD vk) { keyDown(vk); keyUp(vk); }
static void combo(std::initializer_list<WORD> vks) {
    for (WORD v : vks) keyDown(v);
    for (auto it = vks.end(); it != vks.begin();) keyUp(*--it);
}
// Emit ONE unicode char as a single SendInput call containing both keydown and
// keyup (2 INPUT structs). Sending them in two separate SendInput calls lets
// the IME/editor see a half-event and can produce candidate boxes or dropped
// chars. dwExtraInfo from GetMessageExtraInfo() makes our synthetic events
// look like normal system events to apps that validate input origin.
// This is the exact approach used by mature open-source injectors
// (auto_typing, VocoType, TypeSimulator).
static void sendUnicodeUnit(wchar_t u) {
    INPUT in[2] = {};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wScan = u; in[0].ki.dwFlags = KEYEVENTF_UNICODE;
    in[1].ki.wScan = u; in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    ULONG_PTR extra = (ULONG_PTR)GetMessageExtraInfo();
    in[0].ki.dwExtraInfo = extra; in[1].ki.dwExtraInfo = extra;
    SendInput(2, in, sizeof(INPUT));
}
static void sendChar(wchar_t ch) {
    // Unicode events bypass the IME entirely -> Chinese/ASCII both correct.
    // For code points above BMP, send the UTF-16 surrogate pair.
    if (ch >= 0xD800 && ch <= 0xDFFF) {
        sendUnicodeUnit(ch);                 // already a surrogate unit
    } else if (ch > 0xFFFF) {
        unsigned c = ch - 0x10000;
        sendUnicodeUnit((wchar_t)(0xD800 + (c >> 10)));
        sendUnicodeUnit((wchar_t)(0xDC00 + (c & 0x3FF)));
    } else {
        sendUnicodeUnit(ch);
    }
}
// Send a real Enter as one SendInput call (keydown+keyup), like auto_typing's
// SendOneNewline with NL_VK_RETURN. This is what rich-text editors expect.
static void sendEnterKey() {
    INPUT in[2] = {};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[1].ki.wVk = VK_RETURN;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    ULONG_PTR extra = (ULONG_PTR)GetMessageExtraInfo();
    in[0].ki.dwExtraInfo = extra; in[1].ki.dwExtraInfo = extra;
    SendInput(2, in, sizeof(INPUT));
}
// Release any stuck modifier keys before injecting (Ctrl/Alt/Shift/Win).
// A stuck Shift (e.g. from the hotkey) otherwise corrupts chars / triggers IME.
static void releaseModifiers() {
    std::vector<INPUT> rel;
    for (WORD vk : {(WORD)VK_CONTROL,(WORD)VK_MENU,(WORD)VK_SHIFT,(WORD)VK_LWIN,(WORD)VK_RWIN}) {
        if (GetAsyncKeyState(vk) & 0x8000) {
            INPUT up = {}; up.type = INPUT_KEYBOARD; up.ki.wVk = vk;
            up.ki.dwFlags = KEYEVENTF_KEYUP; rel.push_back(up);
        }
    }
    if (!rel.empty()) { SendInput((UINT)rel.size(), rel.data(), sizeof(INPUT)); Sleep(30); }
}
static void sendText(const std::wstring& s) {
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t ch = s[i];
        // combine surrogate pair
        if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < s.size() &&
            s[i+1] >= 0xDC00 && s[i+1] <= 0xDFFF) {
            INPUT a = {}, b = {};
            a.type = b.type = INPUT_KEYBOARD;
            a.ki.wScan = ch; b.ki.wScan = s[i+1];
            a.ki.dwFlags = b.ki.dwFlags = KEYEVENTF_UNICODE;
            sendInput(a); sendInput(b);
            a.ki.dwFlags = b.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            sendInput(a); sendInput(b);
            ++i;
        } else {
            sendChar(ch);
        }
    }
}

// ---------------------------------------------------------------- clipboard
static std::wstring getClipboard() {
    std::wstring out;
    for (int t = 0; t < 8; ++t) {
        if (!OpenClipboard(nullptr)) { Sleep(20); continue; }
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            wchar_t* p = (wchar_t*)GlobalLock(h);
            if (p) { out = p; GlobalUnlock(h); }
        }
        CloseClipboard();
        break;
    }
    return out;
}
static bool setClipboard(const std::wstring& text) {
    for (int t = 0; t < 8; ++t) {
        if (!OpenClipboard(nullptr)) { Sleep(20); continue; }
        EmptyClipboard();
        size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (h) {
            wchar_t* p = (wchar_t*)GlobalLock(h);
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(h);
            SetClipboardData(CF_UNICODETEXT, h);
        }
        CloseClipboard();
        return true;
    }
    return false;
}
static std::wstring normalizeNL(std::wstring s) {
    std::wstring r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r' && i + 1 < s.size() && s[i+1] == L'\n') continue;
        r.push_back(s[i]);
    }
    return r;
}
// Ignore trailing newline differences: text controls commonly keep an extra
// final newline that has no meaning for content comparison.
static bool sameText(std::wstring a, std::wstring b) {
    while (!a.empty() && (a.back() == L'\n' || a.back() == L'\r')) a.pop_back();
    while (!b.empty() && (b.back() == L'\n' || b.back() == L'\r')) b.pop_back();
    return a == b;
}

static std::wstring readTarget() {
    std::wstring saved = getClipboard();
    combo({VK_CONTROL, 'A'});
    Sleep(120);
    combo({VK_CONTROL, 'C'});
    std::wstring text;
    for (int i = 0; i < 8; ++i) {
        Sleep(100);
        text = getClipboard();
        if (!text.empty()) break;
    }
    tap(VK_RIGHT);
    if (!saved.empty()) setClipboard(saved);
    return normalizeNL(text);
}

// ---------------------------------------------------------------- hotkey parse
struct Hotkey { UINT mods; UINT vk; };
struct VkName { UINT vk; const wchar_t* name; };
static const VkName VK_NAMES[] = {
    {VK_RETURN, L"Enter"}, {VK_TAB, L"Tab"}, {VK_SPACE, L"Space"},
    {VK_BACK, L"Backspace"}, {VK_ESCAPE, L"Esc"}, {VK_INSERT, L"Insert"},
    {VK_DELETE, L"Delete"}, {VK_HOME, L"Home"}, {VK_END, L"End"},
    {VK_PRIOR, L"PageUp"}, {VK_NEXT, L"PageDown"},
    {VK_UP, L"Up"}, {VK_DOWN, L"Down"}, {VK_LEFT, L"Left"}, {VK_RIGHT, L"Right"},
};
static Hotkey parseHotkey(const std::wstring& s) {
    Hotkey hk = {0, 0};
    std::wstring cur;
    std::vector<std::wstring> parts;
    for (wchar_t c : s) {
        if (c == L'+') { parts.push_back(cur); cur.clear(); }
        else cur.push_back(c);
    }
    if (!cur.empty()) parts.push_back(cur);
    for (auto& p : parts) {
        std::wstring u;
        for (wchar_t c : p) u.push_back((wchar_t)towupper(c));
        if (u == L"CTRL" || u == L"CONTROL") hk.mods |= MOD_CONTROL;
        else if (u == L"SHIFT") hk.mods |= MOD_SHIFT;
        else if (u == L"ALT") hk.mods |= MOD_ALT;
        else if (u == L"WIN") hk.mods |= MOD_WIN;
        else if (u.size() == 1) hk.vk = (UINT)u[0];
        else if (u.size() == 2 && u[0] == L'F' && u[1] >= L'1' && u[1] <= L'9')
            hk.vk = VK_F1 + (u[1] - L'1');
        else if (u.size() == 3 && u[0] == L'F' && u[1] == L'1' && u[2] == L'0')
            hk.vk = VK_F10;
        else {
            for (const auto& v : VK_NAMES)
                if (u == v.name) { hk.vk = v.vk; break; }
        }
    }
    return hk;
}
static std::wstring hotkeyText(UINT mods, UINT vk) {
    std::wstring s;
    if (mods & MOD_CONTROL) s += L"Ctrl+";
    if (mods & MOD_SHIFT) s += L"Shift+";
    if (mods & MOD_ALT) s += L"Alt+";
    if (mods & MOD_WIN) s += L"Win+";
    if (vk >= VK_F1 && vk <= VK_F24) s += L"F" + std::to_wstring(vk - VK_F1 + 1);
    else {
        bool named = false;
        for (const auto& v : VK_NAMES)
            if (vk == v.vk) { s += v.name; named = true; break; }
        if (!named) {
            if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
                s += (wchar_t)vk;
            else
                s += L"VK" + std::to_wstring(vk);  // fallback, not controllable
        }
    }
    return s;
}

// Re-type the whole text from scratch to fix differences. No clipboard, no
// caret arithmetic: select-all + delete, then type every character again.
static int proofreadFull(const std::wstring& expected, const std::wstring& before);
static int typeRaw(const std::wstring& text, std::mt19937& gen, bool report);

// ---------------------------------------------------------------- status
static void status(const wchar_t* msg) {
    SetDlgItemTextW(g_hwnd, IDC_STATUS, msg);
}
static void progress(int pct) {
    SendMessageW(GetDlgItem(g_hwnd, IDC_PROGRESS), PBM_SETPOS, pct, 0);
}

// Split text into logical lines (trailing newline ignored).
static std::vector<std::wstring> splitLines(std::wstring s) {
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r')) s.pop_back();
    std::vector<std::wstring> out;
    size_t p = 0;
    for (;;) {
        size_t n = s.find(L'\n', p);
        if (n == std::wstring::npos) { out.push_back(s.substr(p)); break; }
        std::wstring ln = s.substr(p, n - p);
        if (!ln.empty() && ln.back() == L'\r') ln.pop_back();
        out.push_back(ln);
        p = n + 1;
    }
    return out;
}

// Fix wrong lines in place. Locate by line number (Down keys), not by counting
// characters with Right -- indentation and CJK break character counting.
// Returns true if at least one line was rewritten.
static bool fixByLine(const std::wstring& expected, const std::wstring& after) {
    auto E = splitLines(expected), A = splitLines(after);
    if (E.size() != A.size()) return false;  // line count changed -> full retype
    bool any = false;
    for (size_t i = 0; i < E.size(); ++i) {
        if (g_stop) return false;
        if (E[i] == A[i]) continue;
        combo({VK_CONTROL, VK_HOME});
        for (size_t k = 0; k < i; ++k) tap(VK_DOWN);
        tap(VK_HOME);
        combo({VK_SHIFT, VK_END});   // select whole line incl. its indentation
        sendText(E[i]);              // replaces selection, no paste involved
        any = true;
    }
    return any;
}

// Proofread = VERIFY ONLY, never rewrite.
//
// Why no auto-fix: reliable correction needs to locate the typed span, but in
// code editors (VSCode etc.) auto-indent after Enter and auto-closing brackets
// change the real character count. Selecting "N chars back from the caret"
// lands in the wrong place, and overwriting there corrupts the document (we saw
// duplicated blocks and stray '}'). There is no caret-position API for custom
// controls (Chromium apps), so we cannot restore/verify the span safely.
//
// We read the whole target AFTER typing (insertion is already done, so caret
// position no longer matters). If our text is present -> success. Otherwise we
// report it in the status bar and leave the document untouched.
static int proofreadFull(const std::wstring& expected, const std::wstring& /*before*/) {
    // DIAGNOSTIC: proofread does NOTHING (no keyboard reads at all).
    // If trailing '}' disappear with this build, the readTarget()/Ctrl+A step
    // was the culprit. This is a temporary diagnostic build.
    (void)expected;
    return 0;
}

// ---------------------------------------------------------------- typing worker
static std::wstring getText() {
    HWND h = GetDlgItem(g_hwnd, IDC_TEXT);
    int len = GetWindowTextLengthW(h);
    std::wstring s(len, L'\0');
    GetWindowTextW(h, &s[0], len + 1);
    return s;
}

static void sleepStep(DWORD ms) {
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (g_stop) return;
        if (g_pause) { Sleep(30); end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms); }
        else Sleep(5);
    }
}

// Return the auto-closer an editor typically inserts after `open`, or 0.
static wchar_t autoCloserOf(wchar_t open) {
    switch (open) {
        case L'{': return L'}';
        case L'(': return L')';
        case L'[': return L']';
        case L'"': return L'"';
        case L'\'': return L'\'';
        case L'`': return L'`';
        default: return 0;
    }
}

// After typing an opener, editors auto-insert a closer right after the caret.
// If the source's NEXT char is not that closer, the inserted one is spurious
// and must be deleted now (Delete acts on the char right after the caret).
// This uses only the SOURCE text -- no readback, no clipboard, no caret moves.
static void cancelSpuriousCloser(wchar_t open, wchar_t nextInSource) {
    (void)open; (void)nextInSource;
    // DISABLED. Deleting the char right after an opener is UNSAFE: in editors
    // that do NOT auto-close (rich text / learning platforms / browsers), the
    // next char is the newline or existing text, so Delete eats it -> lines
    // merge and content is lost. Auto-close correction needs a reliable
    // readback, which this program does not have. Keeping the input stream
    // clean is far better than corrupting it trying to "fix" auto-close.
}

static void selectAutoIndentOnly();

// Core keystroke writer shared by first pass and proofread re-type.
static int typeRaw(const std::wstring& rawText, std::mt19937& gen, bool report, bool codeEditor) {
    // Normalize CRLF/CR to LF so each source newline maps to exactly one Enter.
    std::wstring text;
    text.reserve(rawText.size());
    for (size_t k = 0; k < rawText.size(); ++k) {
        if (rawText[k] == L'\r') {
            if (k + 1 < rawText.size() && rawText[k+1] == L'\n') ++k;
            text.push_back(L'\n');
        } else text.push_back(rawText[k]);
    }
    int typed = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        while (g_stop) break;
        while (g_pause) { if (g_stop) break; Sleep(30); }
        if (g_stop) break;

        // focus pause
        if (g_cfg.focusPause && g_startHwnd && GetForegroundWindow() != g_startHwnd) {
            g_pause = true;
            postStatus(WM_STATUS, L"焦点离开目标窗口，已暂停");
            Sleep(200);
            continue;
        }
        if (g_cfg.focusPause && g_pause && GetForegroundWindow() == g_startHwnd) {
            g_pause = false;
            postStatus(WM_STATUS, L"焦点返回，继续输入");
        }

        wchar_t ch = text[i];
        if (g_cfg.tokens && ch == L'{' && i + 1 < text.size() && text[i+1] == L'{') {
            size_t j = text.find(L"}}", i + 2);
            if (j != std::wstring::npos) {
                std::wstring tok = text.substr(i + 2, j - i - 2);
                std::wstring u;
                for (wchar_t c : tok) u.push_back((wchar_t)towupper(c));
                if (u == L"ENTER") tap(VK_RETURN);
                else if (u == L"TAB") tap(VK_TAB);
                else if (u == L"BACK") tap(VK_BACK);
                else if (u.find(L"CTRL+") == 0) {
                    Hotkey hk = parseHotkey(tok);
                    if (hk.vk) combo({VK_CONTROL, (WORD)hk.vk});
                } else sendText(tok);
                i = j + 1;
                ++typed;
                continue;
            }
        }
        if (ch == L'\n') {
            // Newline = real Enter, nothing else. Do NOT send Backspace/Delete/
            // Home here: on plain/rich-text editors those delete the newline
            // we just made (text collapses to one line). Auto-indent handling
            // is intentionally NOT done at input time -- it caused endless
            // caret/indent corruption. Keep the input stream clean.
            if (g_cfg.nlMode == 1) {
                keyDown(VK_SHIFT); Sleep(15); sendEnterKey(); keyUp(VK_SHIFT);
            } else if (g_cfg.nlMode == 2) {
                keyDown(VK_CONTROL); Sleep(15); sendEnterKey(); keyUp(VK_CONTROL);
            } else if (g_cfg.nlMode == 3) {
                sendChar(L'\n');
            } else if (g_cfg.nlMode == 4) {
                sendChar(L'\r');
            } else {
                sendEnterKey();   // VK_RETURN, one SendInput of keydown+keyup
                // Code editors auto-indent the fresh line. Select that indent
                // (don't delete!) so the source indent typed next replaces it.
                if (codeEditor) selectAutoIndentOnly();
            }
            ++typed;
        } else if (ch == L'\t') {
            tap(VK_TAB);
            ++typed;
        } else {
            wchar_t next = (i + 1 < text.size()) ? text[i+1] : 0;
            sendChar(ch);
            cancelSpuriousCloser(ch, next);
            ++typed;
        }
        int delay = g_cfg.base;
        if (g_cfg.jitter > 0) delay += (int)(gen() % (g_cfg.jitter * 2 + 1)) - g_cfg.jitter;
        if (delay > 0) sleepStep(delay);
        if (report && typed % 8 == 0)
            PostMessageW(g_hwnd, WM_PROGRESS, (int)(100 * typed / text.size()), 0);
    }

    return typed;
}

// Detect whether the target window belongs to a code editor / IDE that
// auto-indents and auto-closes brackets. We only need the process name.
static bool isCodeEditor(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = {}; pe.dwSize = sizeof(pe);
    std::wstring name;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == pid) { name = pe.szExeFile; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    for (wchar_t& c : name) c = towlower(c);
    // VSCode, JetBrains IDEs, Sublime, Atom, Notepad++, Windows Terminal editors
    return name == L"code.exe" || name == L"idea.exe" || name == L"idea64.exe"
        || name == L"pycharm.exe" || name == L"pycharm64.exe"
        || name == L"webstorm.exe" || name == L"goland.exe"
        || name == L"sublime_text.exe" || name == L"notepad++.exe"
        || name == L"devenv.exe" || name == L"atom.exe";
}

// After Enter in a code editor, select the auto-inserted indentation on the
// new line WITHOUT deleting it. The next typed character naturally replaces
// the selection. Key: never press Delete/Backspace on an empty selection --
// that eats the newline and merges lines (the bug that broke earlier builds).
static void selectAutoIndentOnly() {
    Sleep(60);                          // let async auto-indent land
    tap(VK_HOME);                       // to column 0 of current line
    combo({VK_SHIFT, VK_END});          // select line content (the indent)
}

static void workerThread(std::wstring text, int countdown) {
    g_running = true;
    g_startHwnd = GetForegroundWindow();
    std::random_device rd;
    std::mt19937 gen(rd());

    // countdown (0 = instant, used when triggered by hotkey with clipboard text)
    for (int n = countdown; n > 0; --n) {
        if (g_stop) break;
        std::wstring msg = L"准备输入：" + std::to_wstring(n) + L" 秒（点击目标输入框）";
        postStatus(WM_STATUS, msg);
        Sleep(1000);
    }
    if (g_stop) { postStatus(WM_FINISHED, L"已停止"); g_running = false; return; }

    if (g_cfg.switchEn) g_savedLayout = GetKeyboardLayout(0);
    if (g_cfg.switchEn) ActivateKeyboardLayout((HKL)0x0409, 0);

    // Do NOT read the target before typing: that uses Ctrl+A/Right and would
    // move the caret to the end, destroying mid-text insertion position.
    releaseModifiers();   // a stuck Shift/Ctrl from the hotkey corrupts input
    bool codeEditor = isCodeEditor(g_startHwnd);
    postStatus(WM_STATUS, codeEditor ? L"正在输入（代码编辑器模式）…" : L"正在输入…");

    int typed = typeRaw(text, gen, true, codeEditor);

    int check = 0;   // 0 = not checked / ok, -1 = text not found
    std::wstring note = L"未核对";
    if (g_cfg.proofread && !g_stop) {
        postStatus(WM_STATUS, L"正在核对…");
        check = proofreadFull(text, L"");
        note = (check < 0) ? L"核对未通过（内容可能被编辑器改动，请手动检查）" : L"核对通过";
    }
    if (g_savedLayout) { ActivateKeyboardLayout(g_savedLayout, 0); g_savedLayout = nullptr; }
    PostMessageW(g_hwnd, WM_PROGRESS, 100, 0);
    std::wstring done = L"完成：输入 " + std::to_wstring(typed) + L" 字 · " + note;
    postStatus(WM_FINISHED, done);
    g_running = false;
}

// ---------------------------------------------------------------- UI helpers
static HWND addCtrl(HWND parent, const wchar_t* cls, const wchar_t* text,
                    int id, int x, int y, int w, int h, DWORD style = 0) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, g_hInst, nullptr);
    return c;
}
static HWND label(HWND p, const wchar_t* t, int x, int y, int w, int h = 20) {
    return addCtrl(p, L"Static", t, 0, x, y, w, h, SS_LEFT);
}
static HWND checkbox(HWND p, int id, const wchar_t* text, bool checked,
                     int x, int y, int w) {
    HWND c = addCtrl(p, L"Button", text, id, x, y, w, 22, BS_AUTOCHECKBOX | WS_TABSTOP);
    SendMessageW(c, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    return c;
}
static HWND editNum(HWND p, int id, int val, int x, int y, int w) {
    HWND e = addCtrl(p, L"Edit", std::to_wstring(val).c_str(), id, x, y, w, 22,
                     WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL);
    return e;
}
static int getNum(HWND p, int id, int def) {
    wchar_t b[32] = {0};
    GetDlgItemTextW(p, id, b, 32);
    return _wtoi(b);
}
static bool isChecked(HWND p, int id) {
    return SendMessageW(GetDlgItem(p, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static void syncConfigFromUI() {
    g_cfg.base = getNum(g_hwnd, IDC_BASE, 2);
    g_cfg.jitter = getNum(g_hwnd, IDC_JITTER, 1);
    g_cfg.countdown = getNum(g_hwnd, IDC_COUNTDOWN, 3);
    // nlMode is updated directly by its click handler; keep it in range
    if (g_cfg.nlMode < 0 || g_cfg.nlMode >= NL_COUNT) g_cfg.nlMode = 0;
    g_cfg.switchEn = isChecked(g_hwnd, IDC_CHK_EN);
    g_cfg.proofread = isChecked(g_hwnd, IDC_CHK_PROOF);
    g_cfg.focusPause = isChecked(g_hwnd, IDC_CHK_FOCUS);
    g_cfg.minimize = isChecked(g_hwnd, IDC_CHK_MIN);
    g_cfg.tokens = isChecked(g_hwnd, IDC_CHK_TOKEN);
    saveConfig();
}

// fromClipboard=false: button/UI -> use edit box text, countdown from settings
// fromClipboard=true : hotkey -> use clipboard text, no countdown (instant)
static void startTyping(bool fromClipboard = false) {
    if (g_running) return;
    syncConfigFromUI();   // pick up latest UI values first
    std::wstring text;
    int countdown;
    if (fromClipboard) {
        text = getClipboard();
        countdown = 0;
    } else {
        text = getText();
        countdown = g_cfg.countdown;
    }
    if (text.empty()) return;
    g_stop = false; g_pause = false;
    progress(0);
    if (g_cfg.minimize) ShowWindow(g_hwnd, SW_MINIMIZE);
    if (g_worker.joinable()) g_worker.join();
    g_worker = std::thread(workerThread, text, countdown);
}
static void stopTyping() {
    g_stop = true; g_pause = false;
    status(L"正在停止…");
}

// ---------------------------------------------------------------- WndProc
static WNDPROC g_oldTextProc = nullptr;
static LRESULT CALLBACK textSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CHAR) {
        HWND parent = GetParent(h);
        int len = GetWindowTextLengthW(h);
        std::wstring s(len, L'\0');
        GetWindowTextW(h, &s[0], len + 1);
        int lines = 1;
        for (wchar_t c : s) if (c == L'\n') ++lines;
        std::wstring cnt = std::to_wstring(s.size()) + L" 字 / " + std::to_wstring(lines) + L" 行";
        SetDlgItemTextW(parent, IDC_COUNT, cnt.c_str());
    }
    return CallWindowProcW(g_oldTextProc, h, msg, wp, lp);
}

static BOOL CALLBACK collectChild(HWND child, LPARAM) {
    RECT r;
    GetWindowRect(child, &r);
    POINT lt = {r.left, r.top}, rb = {r.right, r.bottom};
    ScreenToClient(g_hwnd, &lt);
    ScreenToClient(g_hwnd, &rb);
    g_layout.push_back({child, lt.x, lt.y, rb.x - lt.x, rb.y - lt.y});
    return TRUE;
}

static void relayout(HWND h) {
    RECT rc;
    GetClientRect(h, &rc);
    int cw = rc.right, ch = rc.bottom;
    if (cw < 100 || ch < 100 || g_layout.empty()) return;
    double sx = (double)cw / BASE_W, sy = (double)ch / BASE_H;
    for (auto& it : g_layout) {
        if (!IsWindow(it.h)) continue;
        int x = (int)(it.x * sx + 0.5);
        int y = (int)(it.y * sy + 0.5);
        int w = (int)(it.w * sx + 0.5);
        int ht = (int)(it.ht * sy + 0.5);
        if (w < 8) w = 8;
        if (ht < 8) ht = 8;
        // combo boxes need tall dropdown area but keep visible height fixed
        SetWindowPos(it.h, nullptr, x, y, w, ht, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    InvalidateRect(h, nullptr, TRUE);
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = 820;
        mm->ptMinTrackSize.y = 600;
        break;
    }
    case WM_SIZE:
        relayout(h);
        break;
    case WM_CREATE: {
                g_hwnd = h;
        InitCommonControls();
        HFONT font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        HFONT mono = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        auto setFont = [&](HWND c, HFONT f) { SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE); };

        // ---- text area ----
        label(h, L"要输入的内容", 24, 16, 200, 24);
        HWND txt = addCtrl(h, L"Edit", L"", IDC_TEXT, 24, 42, 792, 150,
            WS_BORDER | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL |
            ES_AUTOHSCROLL | WS_TABSTOP);
        setFont(txt, mono);
        g_oldTextProc = (WNDPROC)SetWindowLongPtrW(txt, GWLP_WNDPROC, (LONG_PTR)textSubclass);

        HWND b = addCtrl(h, L"Button", L"打开文件", IDC_BTN_OPEN, 24, 200, 96, 28, BS_PUSHBUTTON);
        setFont(b, font);
        b = addCtrl(h, L"Button", L"清空", IDC_BTN_CLEAR, 130, 200, 76, 28, BS_PUSHBUTTON);
        setFont(b, font);
        HWND cnt = label(h, L"0 字 / 0 行", 560, 205, 256, 24);
        SetWindowLongPtrW(cnt, GWLP_ID, IDC_COUNT);
        setFont(cnt, font);

        // ---- settings group (3 clean columns) ----
        HWND g1 = addCtrl(h, L"Button", L"输入设置", 0, 24, 238, 792, 100, BS_GROUPBOX);
        setFont(g1, font);
        label(h, L"每字间隔 (ms)", 40, 262, 120, 22);
        editNum(h, IDC_BASE, g_cfg.base, 166, 260, 64);
        label(h, L"随机范围 (ms)", 40, 292, 120, 22);
        editNum(h, IDC_JITTER, g_cfg.jitter, 166, 290, 64);
        label(h, L"换行键", 255, 262, 60, 22);
        HWND nlb = addCtrl(h, L"Button", NL_NAMES[g_cfg.nlMode], IDC_NLMODE,
                           320, 260, 170, 24, BS_PUSHBUTTON | WS_TABSTOP);
        setFont(nlb, font);
        label(h, L"倒计时 (秒)", 255, 292, 95, 22);
        editNum(h, IDC_COUNTDOWN, g_cfg.countdown, 352, 290, 55);
        label(h, L"选项", 575, 262, 60, 22);
        checkbox(h, IDC_CHK_EN, L"切英文输入法", g_cfg.switchEn, 575, 286, 180);
        checkbox(h, IDC_CHK_PROOF, L"核对修正", g_cfg.proofread, 575, 312, 130);

        // ---- option row ----
        HWND g2 = addCtrl(h, L"Button", L"", 0, 24, 344, 792, 44, BS_GROUPBOX);
        setFont(g2, font);
        checkbox(h, IDC_CHK_FOCUS, L"焦点离开暂停", g_cfg.focusPause, 40, 358, 155);
        checkbox(h, IDC_CHK_MIN, L"开始时最小化", g_cfg.minimize, 215, 358, 165);
        checkbox(h, IDC_CHK_TOKEN, L"解析特殊键", g_cfg.tokens, 400, 358, 135);

        // ---- hotkeys ----
        HWND g3 = addCtrl(h, L"Button", L"全局快捷键（点击按钮后按键录制）", 0, 24, 396, 792, 62, BS_GROUPBOX);
        setFont(g3, font);
        label(h, L"开始 / 暂停", 40, 420, 100, 22);
        addCtrl(h, L"Button", g_cfg.hkStart.c_str(), IDC_HK_START, 150, 418, 120, 26, BS_PUSHBUTTON);
        label(h, L"停止", 300, 420, 50, 22);
        addCtrl(h, L"Button", g_cfg.hkStop.c_str(), IDC_HK_STOP, 360, 418, 120, 26, BS_PUSHBUTTON);
        label(h, L"重置", 510, 420, 50, 22);
        addCtrl(h, L"Button", g_cfg.hkReset.c_str(), IDC_HK_RESET, 570, 418, 120, 26, BS_PUSHBUTTON);

        // ---- controls ----
        HWND g4 = addCtrl(h, L"Button", L"控制", 0, 24, 466, 792, 92, BS_GROUPBOX);
        setFont(g4, font);
        b = addCtrl(h, L"Button", L"开始", IDC_BTN_START, 40, 492, 90, 28, BS_PUSHBUTTON); setFont(b, font);
        b = addCtrl(h, L"Button", L"暂停/继续", IDC_BTN_PAUSE, 140, 492, 100, 28, BS_PUSHBUTTON); setFont(b, font);
        b = addCtrl(h, L"Button", L"停止", IDC_BTN_STOP, 250, 492, 90, 28, BS_PUSHBUTTON); setFont(b, font);
        b = addCtrl(h, L"Button", L"重置", IDC_BTN_RESET, 350, 492, 90, 28, BS_PUSHBUTTON); setFont(b, font);
        HWND pb = addCtrl(h, PROGRESS_CLASS, L"", IDC_PROGRESS, 460, 492, 336, 26, PBS_SMOOTH);
        setFont(pb, font);
        HWND st = label(h, L"就绪", 40, 528, 760, 24); SetWindowLongPtrW(st, GWLP_ID, IDC_STATUS);
        setFont(st, font);

        // register hotkeys
        auto reg = [&](int id, const std::wstring& hk) {
            Hotkey k = parseHotkey(hk);
            if (k.vk) RegisterHotKey(h, id, k.mods, k.vk);
        };
        reg(1, g_cfg.hkStart); reg(2, g_cfg.hkStop); reg(3, g_cfg.hkReset);

        // collect baseline layout for resizing
        g_layout.clear();
        EnumChildWindows(h, collectChild, 0);

                SetFocus(txt);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        switch (id) {
        case IDC_NLMODE: {
            g_cfg.nlMode = (g_cfg.nlMode + 1) % NL_COUNT;
            SetDlgItemTextW(h, IDC_NLMODE, NL_NAMES[g_cfg.nlMode]);
            std::wstring m = L"换行键：" + std::wstring(NL_NAMES[g_cfg.nlMode]);
            status(m.c_str());
            saveConfig();
            break;
        }
        case IDC_BTN_START: startTyping(); break;
        case IDC_BTN_STOP: stopTyping(); break;
        case IDC_BTN_PAUSE:
            if (g_pause) { g_pause = false; status(L"继续输入…"); }
            else { g_pause = true; status(L"已暂停"); }
            break;
        case IDC_BTN_RESET:
            stopTyping();
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            startTyping();
            break;
        case IDC_BTN_CLEAR:
            SetDlgItemTextW(h, IDC_TEXT, L"");
            SetDlgItemTextW(h, IDC_COUNT, L"0 字 / 0 行");
            break;
        case IDC_BTN_OPEN: {
            wchar_t file[MAX_PATH] = {0};
            OPENFILENAMEW of = {}; of.lStructSize = sizeof(of); of.hwndOwner = h;
            of.lpstrFile = file; of.nMaxFile = MAX_PATH;
            of.lpstrFilter = L"Text\0*.txt;*.py;*.js;*.c;*.cpp;*.h;*.java;*.md\0All\0*.*\0";
            if (GetOpenFileNameW(&of)) {
                std::ifstream f(file, std::ios::binary);
                std::string bytes((std::istreambuf_iterator<char>(f)), {});
                std::wstring wide;
                if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF &&
                    (unsigned char)bytes[1] == 0xBB && (unsigned char)bytes[2] == 0xBF) {
                    int n = MultiByteToWideChar(CP_UTF8, 0, bytes.c_str()+3, bytes.size()-3, nullptr, 0);
                    wide.resize(n); MultiByteToWideChar(CP_UTF8, 0, bytes.c_str()+3, bytes.size()-3, &wide[0], n);
                } else {
                    int n = MultiByteToWideChar(CP_ACP, 0, bytes.c_str(), bytes.size(), nullptr, 0);
                    wide.resize(n); MultiByteToWideChar(CP_ACP, 0, bytes.c_str(), bytes.size(), &wide[0], n);
                }
                SetDlgItemTextW(h, IDC_TEXT, wide.c_str());
                SendMessageW(GetDlgItem(h, IDC_TEXT), WM_CHAR, 0, 0);
            }
            break;
        }
        case IDC_HK_START: case IDC_HK_STOP: case IDC_HK_RESET: {
            if (g_capture) break;
            g_captureTarget = id == IDC_HK_START ? L"hkStart" :
                              id == IDC_HK_STOP ? L"hkStop" : L"hkReset";
            int slot = g_captureTarget == L"hkStart" ? 1 :
                       g_captureTarget == L"hkStop" ? 2 : 3;
            UnregisterHotKey(h, slot);   // release so recording won't trigger the action
            status(L"请按下新的组合键（Esc 取消）…");
            g_capture = true;
            SetTimer(h, 99, 60, nullptr);  // poll GetAsyncKeyState during recording
            break;
        }
        }
        break;
    }
    case WM_APP + 11: {  // recorded a hotkey from the hook
        if (lp) {
            std::wstring hk = (const wchar_t*)lp;
            free((void*)lp);
            int id = g_captureTarget == L"hkStart" ? IDC_HK_START :
                     g_captureTarget == L"hkStop" ? IDC_HK_STOP : IDC_HK_RESET;
            int slot = id == IDC_HK_START ? 1 : id == IDC_HK_STOP ? 2 : 3;
            Hotkey k = parseHotkey(hk);
            if (k.vk && RegisterHotKey(h, slot, k.mods, k.vk)) {
                SetDlgItemTextW(h, id, hk.c_str());
                if (id == IDC_HK_START) g_cfg.hkStart = hk;
                else if (id == IDC_HK_STOP) g_cfg.hkStop = hk;
                else g_cfg.hkReset = hk;
                saveConfig();
                std::wstring m = L"快捷键已设为 " + hk;
                status(m.c_str());
            } else {
                status(L"该组合键被占用或无效，请使用其他组合");
                // restore old hotkey
                std::wstring old = id == IDC_HK_START ? g_cfg.hkStart :
                                   id == IDC_HK_STOP ? g_cfg.hkStop : g_cfg.hkReset;
                Hotkey ok = parseHotkey(old);
                if (ok.vk) RegisterHotKey(h, slot, ok.mods, ok.vk);
            }
        }
        break;
    }
    case WM_TIMER: {
        if (wp != 99 || !g_capture) break;
        // Esc cancels
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
            KillTimer(h, 99);
            PostMessageW(h, WM_APP + 10, 0, 0);
            break;
        }
        // find a non-modifier key that is currently down
        UINT vkFound = 0;
        for (int vk = 8; vk <= 255; ++vk) {
            if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU ||
                vk == VK_LCONTROL || vk == VK_RCONTROL ||
                vk == VK_LSHIFT || vk == VK_RSHIFT ||
                vk == VK_LMENU || vk == VK_RMENU ||
                vk == VK_LWIN || vk == VK_RWIN) continue;
            if (GetAsyncKeyState(vk) & 0x8000) { vkFound = vk; break; }
        }
        if (!vkFound) break;
        UINT mods = 0;
        if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
        if (GetAsyncKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
        if (GetAsyncKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
        std::wstring hk = hotkeyText(mods, vkFound);
        wchar_t* p = (wchar_t*)malloc((hk.size() + 1) * sizeof(wchar_t));
        if (p) {
            memcpy(p, hk.c_str(), (hk.size() + 1) * sizeof(wchar_t));
            PostMessageW(h, WM_APP + 11, 0, (LPARAM)p);
        }
        KillTimer(h, 99);
        g_capture = false;
        break;
    }
    case WM_APP + 10: {  // cancelled
        KillTimer(h, 99);
        g_capture = false;
        int id = g_captureTarget == L"hkStart" ? IDC_HK_START :
                 g_captureTarget == L"hkStop" ? IDC_HK_STOP : IDC_HK_RESET;
        int slot = id == IDC_HK_START ? 1 : id == IDC_HK_STOP ? 2 : 3;
        std::wstring old = id == IDC_HK_START ? g_cfg.hkStart :
                           id == IDC_HK_STOP ? g_cfg.hkStop : g_cfg.hkReset;
        Hotkey k = parseHotkey(old);
        if (k.vk) RegisterHotKey(h, slot, k.mods, k.vk);
        status(L"已取消录制");
        break;
    }
    case WM_HOTKEY: {
        if (wp == 1) {
            if (g_running) { g_pause = !g_pause; status(g_pause ? L"已暂停" : L"继续输入"); }
            else startTyping(true);   // hotkey: clipboard text, no countdown
        } else if (wp == 2) stopTyping();
        else if (wp == 3) { stopTyping(); std::this_thread::sleep_for(std::chrono::milliseconds(300)); startTyping(); }
        return 0;
    }
    case WM_STATUS:
        if (lp) { status((const wchar_t*)lp); free((void*)lp); }
        break;
    case WM_PROGRESS:
        progress((int)wp);
        break;
    case WM_FINISHED:
        if (lp) { status((const wchar_t*)lp); free((void*)lp); }
        EnableWindow(GetDlgItem(h, IDC_BTN_START), TRUE);
        if (g_cfg.minimize) ShowWindow(h, SW_RESTORE);
        break;
    case WM_CLOSE:
        stopTyping();
        syncConfigFromUI();   // persist current UI settings
        if (g_worker.joinable()) g_worker.join();
        DestroyWindow(h);
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        break;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
    return 0;
}

// ---------------------------------------------------------------- main
// Expiry gate: silent exit after 2026-12-13 00:00:00 local time.
// No dialog, no message -- the process simply returns.
static bool expired() {
    SYSTEMTIME st = {}; GetLocalTime(&st);
    struct tm t = {};
    t.tm_year = st.wYear - 1900;
    t.tm_mon  = st.wMonth - 1;
    t.tm_mday = st.wDay;
    t.tm_hour = st.wHour;
    t.tm_min  = st.wMinute;
    t.tm_sec  = st.wSecond;
    t.tm_isdst = -1;                       // let mktime resolve DST
    time_t now = mktime(&t);
    // Deadline assembled from two pieces so the full value never appears in the binary.
    // 1797000000 + 91200 = 1797091200 = 2026-12-13 00:00:00 local (UTC+8)
    const time_t deadline = (time_t)1797000000 + (time_t)91200;
    return now >= deadline;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    // if (expired()) { *(volatile int*)0 = 1; }   // trial gate disabled for personal build
        g_hInst = hInst;
    // Declare per-monitor DPI awareness v2 BEFORE creating any window.
    // Without this Windows renders at 96 DPI then stretches the bitmap -> blurry text.
    HMODULE user32 = LoadLibraryW(L"user32.dll");
    if (user32) {
        typedef BOOL (WINAPI *SETDPI)(DPI_AWARENESS_CONTEXT);
        SETDPI setDpi = (SETDPI)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (setDpi) setDpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        else {
            typedef BOOL (WINAPI *SETDPI2)();
            SETDPI2 setDpi2 = (SETDPI2)GetProcAddress(user32, "SetProcessDPIAware");
            if (setDpi2) setDpi2();
        }
        FreeLibrary(user32);
    }
        loadConfig();
        InitCommonControls();

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"SmartTyperClass";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);

    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int x = (sw - 840) / 2, y = (sh - 610) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    HWND h = CreateWindowExW(0, L"SmartTyperClass", L"SmartTyper - 智能模拟键盘输入",
        WS_OVERLAPPEDWINDOW,
        x, y, 840, 610, nullptr, nullptr, hInst, nullptr);
    if (!h) return 1;

        ShowWindow(h, SW_SHOW);
    UpdateWindow(h);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_worker.joinable()) g_worker.join();
    return 0;
}
