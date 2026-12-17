# SmartTyper

[简体中文](README.md) | **English**

A zero-dependency Windows keyboard-input simulator. It "types" text character by character into any window — useful when pasting is disabled, when you need a human-like typing rhythm, or when you must avoid the clipboard.

Built as a single native Win32 (C++17) source file; the compiled result is one standalone exe with no runtime dependencies.

![License](https://img.shields.io/badge/license-MIT-blue.svg)
![Platform](https://img.shields.io/badge/platform-Windows--x64-blue.svg)

---

## What it solves

Some input fields **block pasting** (online exams, certain web forms, remote desktops, some games/clients), or you want text to appear at a realistic human pace. SmartTyper sends keystrokes one character at a time via `SendInput`, never relying on the clipboard — so it works in all of those cases.

## Features

- **Two trigger modes**
  - Click **Start** in the UI → type the text from the edit box, with a countdown
  - Press a global hotkey (default `F8`) → type the **clipboard** content instantly, no countdown
- **Real per-character typing**: `SendInput` + `KEYEVENTF_UNICODE` — Chinese, emoji and rare characters all work, with no clipboard pollution
- **Adjustable rhythm**: base per-character delay plus random jitter to mimic a human
- **Three newline modes**: `Enter` / `Shift+Enter` / `Ctrl+Enter` (click the button to cycle) — works in code editors and chat apps alike
- **Auto-indent handling**: after Enter, selects the indentation the editor inserted, preventing double indentation in code
- **Post-typing proofread**: reads back the result and compares it with the source; fixes wrong lines in place first, falls back to a full retype only when needed — never touches the clipboard
- **Auto-switch to English layout**: temporarily switches to an English keyboard layout while typing and restores it afterwards, avoiding IME character loss
- **Customizable global hotkeys**: start/pause, stop, reset — all recordable
- **Focus guard**: auto-pauses when the target window loses focus, resumes when it returns
- **Progress & status**: progress bar, character counter, status messages

---

## Quick start

### Run directly

Download `SmartTyper.exe` from [Releases](https://github.com/GitHubjunjun/SmartTyper/releases/latest) and double-click it. No installation, no dependencies.

### Build from source

Requires MinGW-w64 (or MSVC) with C++17 support. The icon comes from `SmartTyper.ico` + `SmartTyper.rc` and must be compiled in:

```bash
windres -O coff SmartTyper.rc SmartTyper.res
g++ -municode -mwindows -O2 -std=c++17 SmartTyper.cpp SmartTyper.res -o SmartTyper.exe \
    -lcomctl32 -luser32 -lkernel32 -lgdi32 -lcomdlg32
```

For MSVC, add `SmartTyper.rc` to the Win32 project's resource compilation (link `comctl32`).

With MSVC, create a Win32 project with `SmartTyper.cpp` and link `comctl32`.

---

## Usage

### 1. Prepare content

Pick one of two ways:

- **Edit box**: paste the text into the "Text to type" box (multiline, Chinese and special characters supported)
- **Clipboard**: copy your text first, then trigger via hotkey

You can also click **Open file** to load a text file directly.

### 2. Set the rhythm

| Option | Description | Default |
|---|---|---|
| Delay per char (ms) | Base delay between characters | 2 |
| Jitter range (ms) | Random ±N ms added to the base delay | 1 |
| Countdown (sec) | Time to switch to the target window before UI-triggered typing | 3 |
| Newline key | Click to cycle `Enter` / `Shift+Enter` / `Ctrl+Enter` | Enter |

> If the target app drops characters, raising the delay to 10–20 ms usually fixes it.

### 3. Start typing

- **UI trigger**: click **Start** → countdown begins → click the target input field during the countdown → typing starts
- **Hotkey trigger**: copy content to clipboard → focus the target field → press `F8` → clipboard content is typed immediately, no countdown

While typing:
- `F8`: pause / resume
- `F9`: stop
- `F10`: reset and start over

### 4. Proofread & fix

With **Proofread** enabled, the result is read back and compared to the source after typing:

- Identical → done
- Different with the same line count → only the wrong lines are rewritten (located by line number, immune to CJK/indent counting issues)
- Line count changed or fix didn't converge → select-all, delete, then retype everything

The correction process **does not use the clipboard** and will not overwrite its contents.

---

## Settings

| Option | Description | Default |
|---|---|---|
| Switch to English IME | Temporarily use an English layout while typing, then restore | On |
| Proofread | Compare and fix the result after typing | On |
| Pause on focus loss | Pause when switching away, resume on return | On |
| Minimize on start | Minimize the window when typing starts, to avoid covering the target | Off |
| Parse special keys | Treat `{{ENTER}}` / `{{TAB}}` / `{{BACK}}` / `{{CTRL+X}}` as control tokens | Off |

Settings are saved to `SmartTyper.ini` next to the exe when the app exits.

---

## Recording global hotkeys

The "Global hotkeys" section has three buttons: start/pause, stop, reset.

1. Click the button you want to change
2. The status bar shows "Press a new key combination (Esc to cancel)"
3. Press your combination (e.g. `Ctrl+Alt+K`) — `Ctrl` / `Alt` / `Shift` plus letters, digits, function keys and arrow keys are supported
4. The button label updates and the setting is saved automatically

Recording uses `GetAsyncKeyState` polling; the old hotkey is unregistered first so recording never triggers the action. Press `Esc` to cancel and keep the previous setting.

---

## Newline modes

Different programs interpret newlines differently, so three modes are provided:

| Mode | Best for |
|---|---|
| `Enter` | Notepad, code editors, most documents |
| `Shift+Enter` | WeChat, QQ, Telegram and other chat apps (where Enter sends the message) |
| `Ctrl+Enter` | Some chat apps and forum input boxes |

Click the "Newline key" button to cycle; the button shows the current mode.

---

## How it works

- **Character input**: `SendInput` with `KEYEVENTF_UNICODE`, one UTF-16 code unit at a time, with correct surrogate-pair handling for emoji
- **Key simulation**: virtual-key `keyDown` / `keyUp` combinations for hotkeys and control keys
- **Read-back proofread**: `Ctrl+A` + `Ctrl+C` reads the target text; fixes are located by line (`Ctrl+Home` + `Down × line number`) to avoid character-count drift caused by CJK text and indentation
- **Global hotkeys**: registered via `RegisterHotKey`; recording uses `GetAsyncKeyState` polling
- **Focus guard**: records the foreground window handle on trigger, polls `GetForegroundWindow`, pauses on focus loss
- **Config persistence**: `GetPrivateProfileStringW` / `WritePrivateProfileStringW` for the ini file
- **UI**: native Win32 controls, proportional layout scaling on resize, DPI awareness for crisp text

---

## Known limitations

- **Windows only** (Win32 API), x64
- A few target apps respond poorly to `SendInput` Unicode events — try a larger delay or a different newline mode
- Auto-indent handling applies to Enter mode only; Shift/Ctrl+Enter (chat) modes skip it, as those usually don't need it
- Proofread requires the target control to support `Ctrl+A` / `Ctrl+C`; disable it for controls that don't
- The full-retype path is a last resort and rewrites the entire text

---

## License

MIT License — free to use, modify and distribute.

> Use only where you have permission to type, and comply with the terms of the target platform or software.
