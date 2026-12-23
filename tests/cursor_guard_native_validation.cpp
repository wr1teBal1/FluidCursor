// Validation-only integration probe. Run ONLY in a disposable interactive
// Windows CI desktop. It invokes actual Win32 cursor APIs and CursorGuard;
// it is not a D3D/DirectComposition or Bilibili browser playback test.
#include "../src/cursor_guard.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <vector>

namespace {
bool appHidesCursor = false;

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_SETCURSOR) {
        SetCursor(appHidesCursor ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

struct WindowHandle {
    HWND hwnd = nullptr;
    ~WindowHandle() { if (hwnd) DestroyWindow(hwnd); }
};

struct ShowBalance {
    int calls = 0;
    bool Hide() {
        for (; calls < 16;) {
            ++calls;
            if (ShowCursor(FALSE) < 0) return true;
        }
        return false;
    }
    void Restore() {
        while (calls > 0) { ShowCursor(TRUE); --calls; }
    }
    ~ShowBalance() { Restore(); }
};

void PumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

bool IsInteractive() {
    DWORD session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) || session == 0) {
        std::puts("SKIP: process is not in an interactive logon session");
        return false;
    }
    HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) {
        std::printf("SKIP: input desktop unavailable (%lu)\n", GetLastError());
        return false;
    }
    wchar_t currentName[128]{}, inputName[128]{};
    bool ok = GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
                  currentName, sizeof(currentName), nullptr) &&
              GetUserObjectInformationW(input, UOI_NAME,
                  inputName, sizeof(inputName), nullptr) &&
              std::wcscmp(currentName, inputName) == 0;
    CloseDesktop(input);
    POINT p{};
    if (!ok || !GetCursorPos(&p)) {
        std::puts("SKIP: test thread is not on the active input desktop");
        return false;
    }
    return true;
}

// Check whether the installed shared arrow's glyph is transparent by drawing
// onto two colors. This is a pixel test of the actual cursor resource, not a
// screenshot of the hardware/DWM-composited screen cursor.
bool ReadArrowGlyph(bool& visible) {
    HCURSOR arrow = LoadCursorW(nullptr, IDC_ARROW);
    if (!arrow) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 32;
    bi.bmiHeader.biHeight = -64;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = bmp ? SelectObject(dc, bmp) : nullptr;
    bool ok = false;
    if (old && bits) {
        auto* p = static_cast<DWORD*>(bits);
        for (int i = 0; i < 2048; ++i) p[i] = i < 1024 ? 0u : 0xffffffu;
        ok = DrawIconEx(dc, 0, 0, arrow, 32, 32, 0, nullptr, DI_NORMAL) &&
             DrawIconEx(dc, 0, 32, arrow, 32, 32, 0, nullptr, DI_NORMAL) &&
             GdiFlush();
        visible = false;
        if (ok) {
            for (int i = 0; i < 2048; ++i)
                visible |= (p[i] & 0xffffffu) != (i < 1024 ? 0u : 0xffffffu);
        }
    }
    if (old) SelectObject(dc, old);
    if (bmp) DeleteObject(bmp);
    DeleteDC(dc);
    return ok;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    // This test must never change cursor state on a user's normal desktop.
    wchar_t ci[16]{};
    if (argc != 2 || GetEnvironmentVariableW(L"GITHUB_ACTIONS", ci, 16) != 4 ||
        std::wcscmp(ci,L"true") != 0 ||
        (std::wcscmp(argv[1],L"--baseline") && std::wcscmp(argv[1],L"--candidate"))) {
        std::puts("SKIP: only for disposable GitHub Actions runners");
        return 77;
    }
    const bool baseline = std::wcscmp(argv[1],L"--baseline") == 0;
    std::printf("Native cursor transition probe (%s)\n", baseline ? "baseline" : "candidate");
    if (!IsInteractive()) return 77;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.hInstance = inst;
    cls.lpszClassName = L"FluidCursorValidationProbe";
    cls.lpfnWndProc = WindowProc;
    if (!RegisterClassW(&cls)) return 77;
    WindowHandle app{CreateWindowExW(0,cls.lpszClassName,L"Cursor transition probe",
        WS_OVERLAPPEDWINDOW|WS_VISIBLE,100,100,500,350,nullptr,nullptr,inst,nullptr)};
    WindowHandle overlay{CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOPMOST|
        WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP|WS_VISIBLE,
        100,100,500,350,nullptr,nullptr,inst,nullptr)};
    if (!app.hwnd || !overlay.hwnd ||
        !SetLayeredWindowAttributes(overlay.hwnd,0,1,LWA_ALPHA) ||
        !SetWindowPos(overlay.hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE)) {
        std::puts("SKIP: could not create representative interactive windows");
        return 77;
    }
    SetForegroundWindow(app.hwnd);
    if (GetForegroundWindow() != app.hwnd || !SetCursorPos(260,240)) {
        std::puts("SKIP: could not activate the test window in the runner");
        return 77;
    }
    PumpMessages();
    // Hosted Windows may suppress its cursor until receiving mouse input.
    // Send mouse motion only, inside this disposable runner's own window;
    // no click, keyboard input, or device/desktop security changes.
    INPUT motion[2]{};
    motion[0].type = motion[1].type = INPUT_MOUSE;
    motion[0].mi.dx = 2;
    motion[1].mi.dx = -2;
    motion[0].mi.dwFlags = motion[1].mi.dwFlags = MOUSEEVENTF_MOVE;
    const UINT injected = SendInput(2, motion, sizeof(INPUT));
    std::printf("Initial native mouse motion: %u/2 events inserted\n", injected);
    Sleep(100);
    PumpMessages();
    SetCursorPos(260,240);
    PumpMessages();
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    POINT pt{};
    if (!GetCursorPos(&pt) || pt.x != 260 || pt.y != 240) return 77;

    bool nativeVisible = false;
    if (!ReadArrowGlyph(nativeVisible) || !nativeVisible) {
        std::puts("SKIP: unable to establish a visible native arrow before guard initialization");
        return 77;
    }
    std::atexit(fc::CursorGuard::EmergencyRestoreSystemCursors);
    fc::CursorGuard guard;
    if (!guard.Initialize()) {
        std::puts("SKIP: CursorGuard initialization failed");
        return 77;
    }
    const std::vector<HWND> overlays{overlay.hwnd};
    auto update = [&]() {
        auto state = guard.Update(true,true,false,true,pt,overlays);
        if (state.requestTopmostRefresh) {
            SetWindowPos(overlay.hwnd, HWND_TOPMOST, 0,0,0,0,
                         SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        }
        return state;
    };
    auto prepare = [&]() {
        appHidesCursor = false;
        for (int attempt = 0; attempt < 8; ++attempt) {
            PumpMessages();
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            auto state = update();
            bool glyph = true;
            const bool glyphRead = ReadArrowGlyph(glyph);
            if (state.mode == fc::CursorControlMode::CustomCursorAndTrail &&
                guard.AreSystemCursorsHidden() && glyphRead && !glyph) return true;
            CURSORINFO ci{};
            ci.cbSize = sizeof(ci);
            const bool infoOk = GetCursorInfo(&ci) != FALSE;
            std::printf("prepare %d: mode=%d slots_hidden=%d arrow_glyph_read=%d arrow_glyph_visible=%d info_ok=%d flags=%lu handle_null=%d topmost_refresh=%d\n",
                attempt, static_cast<int>(state.mode), guard.AreSystemCursorsHidden(),
                glyphRead, glyph, infoOk, ci.flags, ci.hCursor == nullptr,
                state.requestTopmostRefresh);
            Sleep(30);
        }
        return false;
    };
    if (!prepare()) {
        std::puts("SKIP: unable to install and confirm transparent standard arrow in runner");
        return 77;
    }

    unsigned exercised = 0, baselineFlashes = 0;
    for (bool useShowCounter : {false,true}) {
        if (!prepare()) return 2;
        ShowBalance balance;
        if (useShowCounter) {
            if (!balance.Hide()) {
                std::puts("SKIP case: unable to hide with ShowCursor");
                continue;
            }
        } else {
            appHidesCursor = true;
            SetCursor(nullptr);
        }
        CURSORINFO hidden{};
        hidden.cbSize = sizeof(hidden);
        if (!GetCursorInfo(&hidden) || (hidden.flags & CURSOR_SUPPRESSED) ||
            ((hidden.flags & CURSOR_SHOWING) && hidden.hCursor)) {
            std::puts("SKIP case: OS did not report an app-hidden cursor");
            appHidesCursor = false;
            balance.Restore();
            continue;
        }
        auto state = update();
        bool retained = guard.AreSystemCursorsHidden();

        // Simulate the app showing its cursor *before* guard polls again.
        appHidesCursor = false;
        balance.Restore();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        bool beforeNextPoll = false;
        if (!ReadArrowGlyph(beforeNextPoll)) return 3;
        std::printf("%s: CURSORINFO flags=%lu handle_null=%d retained=%d native_glyph_before_next_poll=%d suspended=%d\n",
            useShowCounter ? "ShowCursor(FALSE)" : "SetCursor(nullptr)",
            hidden.flags, hidden.hCursor == nullptr, retained, beforeNextPoll,
            state.mode == fc::CursorControlMode::Suspended);
        ++exercised;
        if (baseline) {
            baselineFlashes += beforeNextPoll;
        } else if (!retained || beforeNextPoll ||
                   state.mode != fc::CursorControlMode::Suspended) {
            std::puts("FAIL: candidate did not retain transparent slots while suspended");
            return 4;
        }
        if (!prepare()) return 5;
    }
    if (!exercised) return 77;
    guard.Update(false,true,false,true,pt,overlays);
    bool restoredArrow = false;
    if (guard.AreSystemCursorsHidden() || !ReadArrowGlyph(restoredArrow) || !restoredArrow) {
        std::puts("FAIL: disabling cursor guard did not restore native arrow");
        return 6;
    }
    if (baseline) {
        std::printf("Baseline exposed native arrow glyph in %u/%u tested transitions\n",
            baselineFlashes, exercised);
    } else {
        std::printf("PASS: fixed native guard retained transparency in %u/%u transitions and restored when disabled\n",
            exercised, exercised);
    }
    return 0;
}
