#include "NotchWindow.h"
#include "DropBridgeProtocol.h"
#include "Log.h"
#include "Resource.h"

#include <windows.h>
#include <dbt.h>
#include <imm.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace yland {

namespace {
constexpr wchar_t kNotchClassName[] = L"WacoveNotch";
constexpr wchar_t kImeSinkClassName[] = L"WacoveImeSink";

bool ProcessHasUiAccess() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken) || !hToken) {
        return false;
    }
    DWORD uiAccess = 0;
    DWORD retLen = 0;
    const BOOL ok = GetTokenInformation(hToken, TokenUIAccess, &uiAccess, sizeof(uiAccess), &retLen);
    CloseHandle(hToken);
    return (ok != FALSE) && (uiAccess != 0);
}
} // namespace

NotchWindow* NotchWindow::s_captureInstance = nullptr;
HHOOK NotchWindow::s_kbHook = nullptr;
HHOOK NotchWindow::s_mouseHook = nullptr;

NotchWindow::~NotchWindow() {
    Destroy();
}

void NotchWindow::ComputePrimaryGeometry(
    int& outX, int& outY, uint32_t& outW, uint32_t& outH,
    float& outDpi, HMONITOR& outMon, RECT& outMonRect
) const {
    outMon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(outMon, &mi)) {
        outMonRect = RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    } else {
        outMonRect = mi.rcMonitor;
    }

    UINT dpiX = 96, dpiY = 96;
    if (FAILED(GetDpiForMonitor(outMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0) {
        dpiX = 96;
    }
    outDpi = static_cast<float>(dpiX);
    const float scale = outDpi / 96.0f;

    outW = std::max<uint32_t>(1u, static_cast<uint32_t>(std::ceil(m_canvasDipW * scale)));
    outH = std::max<uint32_t>(1u, static_cast<uint32_t>(std::ceil(m_canvasDipH * scale)));

    const int monW = outMonRect.right - outMonRect.left;
    outX = outMonRect.left + (monW - static_cast<int>(outW)) / 2;
    outY = outMonRect.top;
}

bool NotchWindow::Create(HINSTANCE hInst, float canvasDipW, float canvasDipH, WindowCallbacks callbacks) {
    m_hInst = hInst;
    m_canvasDipW = canvasDipW;
    m_canvasDipH = canvasDipH;
    m_callbacks = std::move(callbacks);
    m_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kNotchClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
        LR_DEFAULTCOLOR | LR_SHARED
    ));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR | LR_SHARED
    ));
    RegisterClassExW(&wc);

    int x = 0, y = 0;
    ComputePrimaryGeometry(x, y, m_pixelWidth, m_pixelHeight, m_dpi, m_monitor, m_monitorRect);

    const DWORD exStyle = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    const DWORD style = WS_POPUP;
    const bool hasUiAccess = ProcessHasUiAccess();

    if (hasUiAccess) {
        using CreateWindowInBandFn = HWND(WINAPI*)(
            DWORD dwExStyle,
            LPCWSTR lpClassName,
            LPCWSTR lpWindowName,
            DWORD dwStyle,
            int x,
            int y,
            int nWidth,
            int nHeight,
            HWND hWndParent,
            HMENU hMenu,
            HINSTANCE hInstance,
            LPVOID lpParam,
            DWORD dwBand
        );
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        auto fnCreateWindowInBand = hUser32
            ? reinterpret_cast<CreateWindowInBandFn>(GetProcAddress(hUser32, "CreateWindowInBand"))
            : nullptr;
        if (fnCreateWindowInBand) {
            constexpr DWORD kZbidUiAccess = 2;
            m_hwnd = fnCreateWindowInBand(
                exStyle,
                kNotchClassName,
                L"Wacove",
                style,
                x, y,
                static_cast<int>(m_pixelWidth),
                static_cast<int>(m_pixelHeight),
                nullptr, nullptr, hInst, this,
                kZbidUiAccess
            );
            if (!m_hwnd) {
                Log::Warn(L"CreateWindowInBand(ZBID_UIACCESS) failed (err=%lu); falling back to CreateWindowExW", GetLastError());
            }
        }
    }

    if (!m_hwnd) {
        m_hwnd = CreateWindowExW(
            exStyle,
            kNotchClassName,
            L"Wacove",
            style,
            x, y,
            static_cast<int>(m_pixelWidth),
            static_cast<int>(m_pixelHeight),
            nullptr, nullptr, hInst, this
        );
    }
    if (!m_hwnd) {
        Log::Error(L"CreateWindowExW failed: %lu", GetLastError());
        return false;
    }

    m_windowRect = RECT{ x, y, x + static_cast<int>(m_pixelWidth), y + static_cast<int>(m_pixelHeight) };
    // Permanently detach IME on the notch window; text input uses the invisible 1x1 m_imeHwnd sink
    ImmAssociateContext(m_hwnd, nullptr);
    m_wmShellHook = RegisterWindowMessageW(L"SHELLHOOK");
    m_shellHookRegistered = (RegisterShellHookWindow(m_hwnd) != FALSE);
    m_clipboardRegistered = (AddClipboardFormatListener(m_hwnd) != FALSE);
    m_wmDropBridge = RegisterWindowMessageW(kDropBridgeMsgName);
    ChangeWindowMessageFilterEx(m_hwnd, m_wmDropBridge, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, 0x0049, MSGFLT_ALLOW, nullptr); // WM_COPYGLOBALDATA
    if (!ProcessNeedsMediumIlDropBridge()) {
        DragAcceptFiles(m_hwnd, TRUE);
    }
    Log::Info(L"NotchWindow created at [%d,%d,%d,%d] dpi=%.0f uiAccess=%d shellHook=%d clip=%d",
        m_windowRect.left, m_windowRect.top, m_windowRect.right, m_windowRect.bottom,
        m_dpi, hasUiAccess ? 1 : 0, m_shellHookRegistered ? 1 : 0, m_clipboardRegistered ? 1 : 0);
    return true;
}

void NotchWindow::Destroy() {
    SetTextInputMode(false);
    SetInlineInputCapture(false, RECT{});
    if (m_imeHwnd) {
        DestroyWindow(m_imeHwnd);
        m_imeHwnd = nullptr;
    }
    if (m_hwnd) {
        if (m_clipboardRegistered) {
            RemoveClipboardFormatListener(m_hwnd);
            m_clipboardRegistered = false;
        }
        if (m_shellHookRegistered) {
            DeregisterShellHookWindow(m_hwnd);
            m_shellHookRegistered = false;
        }
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    m_trackingMouse = false;
}

bool NotchWindow::EnsureImeSinkWindow() {
    if (m_imeHwnd && IsWindow(m_imeHwnd)) {
        return true;
    }
    static bool s_classRegistered = false;
    if (!s_classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ImeSinkWndProc;
        wc.hInstance = m_hInst;
        wc.lpszClassName = kImeSinkClassName;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            s_classRegistered = true;
        }
    }
    m_imeHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TOPMOST,
        kImeSinkClassName,
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        nullptr, nullptr, m_hInst, this
    );
    if (!m_imeHwnd) {
        Log::Warn(L"Failed to create WacoveImeSink (err=%lu)", GetLastError());
        return false;
    }
    SetLayeredWindowAttributes(m_imeHwnd, 0, 0, LWA_ALPHA);
    return true;
}

void NotchWindow::SetTextInputMode(bool enabled, POINT caretClientPx) {
    if (!m_hwnd) {
        return;
    }
    if (enabled) {
        if (!EnsureImeSinkWindow()) {
            return;
        }
        m_lastCaretClientPx = caretClientPx;
        if (m_textInputMode) {
            UpdateTextInputCaret(caretClientPx);
            return;
        }
        HWND fg = GetForegroundWindow();
        if (fg && fg != m_hwnd && fg != m_imeHwnd) {
            m_prevForeground = fg;
        }
        // Keep the invisible 1x1 IME sink well below MyFinder's top bar so MyFinder never pushes it or YLandNotch
        const int sinkX = m_windowRect.left + caretClientPx.x;
        const int sinkY = std::max<int>(m_monitorRect.top + 80, m_windowRect.top + caretClientPx.y);
        SetWindowPos(
            m_imeHwnd, HWND_TOPMOST, sinkX, sinkY, 1, 1,
            SWP_NOACTIVATE | SWP_NOOWNERZORDER
        );
        m_textInputMode = true;
        ShowWindow(m_imeHwnd, SW_SHOW);
        SetForegroundWindow(m_imeHwnd);
        SetFocus(m_imeHwnd);
        UpdateTextInputCaret(caretClientPx);
        SetWindowPos(
            m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER
        );
    } else {
        if (!m_textInputMode) {
            return;
        }
        // Clear flag before hiding / restoring foreground to avoid re-entrant WA_INACTIVE
        m_textInputMode = false;
        if (m_imeHwnd && IsWindow(m_imeHwnd)) {
            if (HIMC imc = ImmGetContext(m_imeHwnd)) {
                ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
                ImmReleaseContext(m_imeHwnd, imc);
            }
            ShowWindow(m_imeHwnd, SW_HIDE);
        }
        if (GetForegroundWindow() == m_imeHwnd && m_prevForeground && IsWindow(m_prevForeground)) {
            SetForegroundWindow(m_prevForeground);
        }
        m_prevForeground = nullptr;
        SetWindowPos(
            m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER
        );
    }
}

void NotchWindow::UpdateTextInputCaret(POINT caretClientPx) {
    m_lastCaretClientPx = caretClientPx;
    if (!m_textInputMode || !m_imeHwnd || !IsWindow(m_imeHwnd)) {
        return;
    }
    const int sinkX = m_windowRect.left + caretClientPx.x;
    const int sinkY = std::max<int>(m_monitorRect.top + 80, m_windowRect.top + caretClientPx.y);
    SetWindowPos(
        m_imeHwnd, nullptr, sinkX, sinkY, 1, 1,
        SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER
    );
    if (HIMC imc = ImmGetContext(m_imeHwnd)) {
        COMPOSITIONFORM cf{};
        cf.dwStyle = CFS_POINT;
        cf.ptCurrentPos = POINT{ 0, 0 };
        ImmSetCompositionWindow(imc, &cf);

        CANDIDATEFORM cand{};
        cand.dwIndex = 0;
        cand.dwStyle = CFS_CANDIDATEPOS;
        cand.ptCurrentPos = POINT{ 0, 22 };
        ImmSetCandidateWindow(imc, &cand);

        ImmReleaseContext(m_imeHwnd, imc);
    }
}

void NotchWindow::SetInlineInputCapture(bool enabled, const RECT& activeNotchScreenRect) {
    if (enabled) {
        m_activeNotchScreenRect = activeNotchScreenRect;
        s_captureInstance = this;
        HMODULE hMod = GetModuleHandleW(nullptr);
        if (!s_kbHook) {
            s_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, hMod, 0);
        }
        if (!s_mouseHook) {
            s_mouseHook = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, hMod, 0);
        }
    } else {
        if (s_kbHook) {
            UnhookWindowsHookEx(s_kbHook);
            s_kbHook = nullptr;
        }
        if (s_mouseHook) {
            UnhookWindowsHookEx(s_mouseHook);
            s_mouseHook = nullptr;
        }
        if (s_captureInstance == this) {
            s_captureInstance = nullptr;
        }
    }
}

LRESULT CALLBACK NotchWindow::LowLevelKeyboardProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode == HC_ACTION && s_captureInstance && s_captureInstance->m_hwnd) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        const bool isDown = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
        const bool isUp = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
        const UINT vk = kb->vkCode;

        const bool hasAlt = (kb->flags & LLKHF_ALTDOWN) != 0;
        const bool hasCtrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool hasWin = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
                            ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0) ||
                            vk == VK_LWIN || vk == VK_RWIN;
        const bool hasShift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;

        if (hasAlt || hasCtrl || hasWin) {
            if (isDown && (vk == VK_TAB || vk == VK_LWIN || vk == VK_RWIN)) {
                PostMessageW(s_captureInstance->m_hwnd, WM_APP_EDIT_OUTSIDE, 0, 0);
            }
            return CallNextHookEx(s_kbHook, nCode, wp, lp);
        }

        // Top-row digits 0..9 (unshifted)
        if (!hasShift && vk >= '0' && vk <= '9') {
            if (isDown) {
                PostMessageW(s_captureInstance->m_hwnd, WM_APP_EDIT_KEY, vk, static_cast<LPARAM>(L'0' + (vk - '0')));
            }
            if (isDown || isUp) {
                return 1;
            }
        }

        // Numpad digits 0..9
        if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
            if (isDown) {
                PostMessageW(s_captureInstance->m_hwnd, WM_APP_EDIT_KEY, vk, static_cast<LPARAM>(L'0' + (vk - VK_NUMPAD0)));
            }
            if (isDown || isUp) {
                return 1;
            }
        }

        // Editing / commit / cancel / navigation keys
        switch (vk) {
        case VK_RETURN:
        case VK_ESCAPE:
        case VK_BACK:
        case VK_DELETE:
        case VK_LEFT:
        case VK_RIGHT:
        case VK_END:
        case VK_UP:
        case VK_DOWN:
            if (isDown) {
                PostMessageW(s_captureInstance->m_hwnd, WM_APP_EDIT_KEY, vk, 0);
            }
            if (isDown || isUp) {
                return 1;
            }
            break;
        default:
            break;
        }

        // Swallow stray printable keys (letters/punctuation/space) while editing numeric field
        // so typos never leak into the background window, while media/function keys pass through.
        const bool isPrintable =
            (vk >= 'A' && vk <= 'Z') ||
            (vk >= '0' && vk <= '9') ||
            vk == VK_SPACE ||
            (vk >= VK_OEM_1 && vk <= VK_OEM_8);
        if (isPrintable && (isDown || isUp)) {
            return 1;
        }
    }
    return CallNextHookEx(s_kbHook, nCode, wp, lp);
}

LRESULT CALLBACK NotchWindow::LowLevelMouseProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode == HC_ACTION && s_captureInstance && s_captureInstance->m_hwnd) {
        if (wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN || wp == WM_MBUTTONDOWN) {
            const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
            if (!PtInRect(&s_captureInstance->m_activeNotchScreenRect, ms->pt)) {
                PostMessageW(s_captureInstance->m_hwnd, WM_APP_EDIT_OUTSIDE, 0, 0);
            }
        }
    }
    return CallNextHookEx(s_mouseHook, nCode, wp, lp);
}

void NotchWindow::UpdateCanvasSize(float canvasDipW, float canvasDipH) {
    m_canvasDipW = canvasDipW;
    m_canvasDipH = canvasDipH;
    RepositionForPrimaryMonitor();
}

void NotchWindow::EnsureMouseLeaveTracking() {
    if (!m_hwnd || m_trackingMouse) {
        return;
    }
    TRACKMOUSEEVENT tme{};
    tme.cbSize = sizeof(tme);
    tme.dwFlags = TME_LEAVE;
    tme.hwndTrack = m_hwnd;
    if (TrackMouseEvent(&tme)) {
        m_trackingMouse = true;
    }
}

void NotchWindow::RepositionForPrimaryMonitor() {
    if (!m_hwnd) {
        return;
    }

    int x = 0, y = 0;
    uint32_t newW = 1, newH = 1;
    float newDpi = 96.0f;
    HMONITOR newMon = nullptr;
    RECT newMonRect{};
    ComputePrimaryGeometry(x, y, newW, newH, newDpi, newMon, newMonRect);

    m_pixelWidth = newW;
    m_pixelHeight = newH;
    m_dpi = newDpi;
    m_monitor = newMon;
    m_monitorRect = newMonRect;
    m_windowRect = RECT{ x, y, x + static_cast<int>(newW), y + static_cast<int>(newH) };

    m_allowSelfReposition = true;
    SetWindowPos(
        m_hwnd,
        HWND_TOPMOST,
        x, y,
        static_cast<int>(newW),
        static_cast<int>(newH),
        SWP_NOACTIVATE | SWP_NOOWNERZORDER
    );
    m_allowSelfReposition = false;

    if (m_callbacks.onDisplayChanged) {
        m_callbacks.onDisplayChanged(m_pixelWidth, m_pixelHeight, m_dpi, m_monitor, m_monitorRect);
    }
}

LRESULT CALLBACK NotchWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<NotchWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        return self->WndProc(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK NotchWindow::ImeSinkWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<NotchWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        return self->HandleImeSinkMessage(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT NotchWindow::HandleImeSinkMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ACTIVATE:
        if (m_textInputMode && LOWORD(wp) == WA_INACTIVE && m_callbacks.onOutsideClick) {
            m_callbacks.onOutsideClick();
        }
        return 0;

    case WM_IME_STARTCOMPOSITION:
        if (m_textInputMode) {
            UpdateTextInputCaret(m_lastCaretClientPx);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_IME_COMPOSITION:
        if (m_textInputMode) {
            if (HIMC imc = ImmGetContext(hwnd)) {
                if ((lp & GCS_COMPSTR) != 0) {
                    const LONG bytes = ImmGetCompositionStringW(imc, GCS_COMPSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring comp(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                        ImmGetCompositionStringW(imc, GCS_COMPSTR, comp.data(), static_cast<DWORD>(bytes));
                        if (m_callbacks.onImeComposition) {
                            m_callbacks.onImeComposition(comp);
                        }
                    } else if (m_callbacks.onImeComposition) {
                        m_callbacks.onImeComposition(L"");
                    }
                }
                if ((lp & GCS_RESULTSTR) != 0) {
                    if (m_callbacks.onImeComposition) {
                        m_callbacks.onImeComposition(L"");
                    }
                    const LONG bytes = ImmGetCompositionStringW(imc, GCS_RESULTSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring res(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                        ImmGetCompositionStringW(imc, GCS_RESULTSTR, res.data(), static_cast<DWORD>(bytes));
                        if (m_callbacks.onChar) {
                            for (wchar_t ch : res) {
                                if (ch != L'\r' && ch != L'\n' && ch >= 0x20 && ch != 0x7F) {
                                    m_callbacks.onChar(ch);
                                }
                            }
                        }
                    }
                }
                ImmReleaseContext(hwnd, imc);
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_IME_ENDCOMPOSITION:
        if (m_textInputMode) {
            if (m_callbacks.onImeComposition) {
                m_callbacks.onImeComposition(L"");
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_CHAR:
        if (m_textInputMode) {
            if (wp >= 0x20 && wp != 0x7F && m_callbacks.onChar) {
                m_callbacks.onChar(static_cast<wchar_t>(wp));
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_KEYDOWN:
        if (m_textInputMode) {
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 && wp == 'V') {
                if (OpenClipboard(hwnd)) {
                    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                    if (hData) {
                        if (const auto* raw = static_cast<const wchar_t*>(GlobalLock(hData))) {
                            std::wstring text;
                            for (const wchar_t* p = raw; *p != L'\0' && text.size() < 256; ++p) {
                                if (*p == L'\r' || *p == L'\n') {
                                    if (!text.empty() && text.back() != L' ') {
                                        text.push_back(L' ');
                                    }
                                } else if (*p >= 0x20 && *p != 0x7F) {
                                    text.push_back(*p);
                                }
                            }
                            GlobalUnlock(hData);
                            if (!text.empty() && m_callbacks.onPasteText) {
                                m_callbacks.onPasteText(text);
                            }
                        }
                    }
                    CloseClipboard();
                }
                return 0;
            }
            if (m_callbacks.onKeyDown) {
                m_callbacks.onKeyDown(static_cast<UINT>(wp));
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);

    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT NotchWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (m_wmTaskbarCreated != 0 && msg == m_wmTaskbarCreated) {
        if (m_callbacks.onTaskbarCreated) {
            m_callbacks.onTaskbarCreated();
        }
        return 0;
    }
    if (m_wmShellHook != 0 && msg == m_wmShellHook) {
        if (wp == HSHELL_FLASH && lp != 0 && m_callbacks.onShellFlash) {
            m_callbacks.onShellFlash(reinterpret_cast<HWND>(lp));
        }
        return 0;
    }
    if (m_wmDropBridge != 0 && msg == m_wmDropBridge) {
        if (m_callbacks.onDropBridgeMessage) {
            m_callbacks.onDropBridgeMessage(wp, lp);
        }
        return 0;
    }

    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_WINDOWPOSCHANGING: {
        // Hard-pin notch window at monitor top edge so external shell utilities (e.g., MyFinder)
        // can never push YLandNotch downward.
        if (!m_allowSelfReposition && m_windowRect.right > m_windowRect.left) {
            auto* wpStruct = reinterpret_cast<WINDOWPOS*>(lp);
            if (wpStruct) {
                wpStruct->x = m_windowRect.left;
                wpStruct->y = m_windowRect.top;
                wpStruct->cx = m_windowRect.right - m_windowRect.left;
                wpStruct->cy = m_windowRect.bottom - m_windowRect.top;
                wpStruct->flags |= SWP_NOMOVE | SWP_NOSIZE;
            }
            return 0;
        }
        break;
    }

    case WM_MOUSEMOVE: {
        if (!m_trackingMouse) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            if (TrackMouseEvent(&tme)) {
                m_trackingMouse = true;
            }
        }
        if (m_callbacks.onMouseMove) {
            const float scale = Scale();
            const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            m_callbacks.onMouseMove(dipX, dipY);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_callbacks.onMouseLeave) {
            m_callbacks.onMouseLeave();
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (m_callbacks.onLButtonDown) {
            const float scale = Scale();
            const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            m_callbacks.onLButtonDown(dipX, dipY);
        }
        return 0;

    case WM_LBUTTONUP:
        if (m_callbacks.onLButtonUp) {
            const float scale = Scale();
            const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            m_callbacks.onLButtonUp(dipX, dipY);
        }
        return 0;

    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        if (m_callbacks.onCancelMode) {
            m_callbacks.onCancelMode();
        }
        return 0;

    case WM_RBUTTONUP:
        if (m_callbacks.onRButtonUp) {
            POINT pt{};
            GetCursorPos(&pt);
            m_callbacks.onRButtonUp(pt);
        }
        return 0;

    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        if (m_callbacks.onMouseWheel) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            const bool isHorizontal = (msg == WM_MOUSEHWHEEL) || ((GET_KEYSTATE_WPARAM(wp) & MK_SHIFT) != 0);
            if (msg == WM_MOUSEHWHEEL) {
                delta = -delta;
            }
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(hwnd, &pt);
            const float scale = Scale();
            m_callbacks.onMouseWheel(delta, isHorizontal, static_cast<float>(pt.x) / scale, static_cast<float>(pt.y) / scale);
        }
        return 0;

    case WM_APP_EDIT_KEY:
        if (lp != 0) {
            if (m_callbacks.onChar) {
                m_callbacks.onChar(static_cast<wchar_t>(lp));
            }
        } else {
            if (m_callbacks.onKeyDown) {
                m_callbacks.onKeyDown(static_cast<UINT>(wp));
            }
        }
        return 0;

    case WM_APP_EDIT_OUTSIDE:
        if (m_callbacks.onOutsideClick) {
            m_callbacks.onOutsideClick();
        }
        return 0;

    case WM_TIMER:
        if (m_callbacks.onTimer) {
            m_callbacks.onTimer(wp);
        }
        return 0;

    case WM_APP_MEDIA:
        if (m_callbacks.onMediaUpdate) {
            m_callbacks.onMediaUpdate();
        }
        return 0;

    case WM_APP_LYRICS:
        if (m_callbacks.onLyricsUpdate) {
            m_callbacks.onLyricsUpdate();
        }
        return 0;

    case WM_APP_WEATHER:
        if (m_callbacks.onWeatherUpdate) {
            m_callbacks.onWeatherUpdate();
        }
        return 0;

    case WM_APP_HUD:
        if (m_callbacks.onHudUpdate) {
            m_callbacks.onHudUpdate();
        }
        return 0;

    case WM_APP_NOTIF:
        if (m_callbacks.onNotificationUpdate) {
            m_callbacks.onNotificationUpdate();
        }
        return 0;

    case WM_APP_AUDIO_DEVICES:
        if (m_callbacks.onAudioDevicesUpdate) {
            m_callbacks.onAudioDevicesUpdate();
        }
        return 0;

    case WM_APP_BATTERY:
        if (m_callbacks.onBatteryUpdate) {
            m_callbacks.onBatteryUpdate();
        }
        return 0;

    case WM_CLIPBOARDUPDATE:
        if (m_callbacks.onClipboardUpdate) {
            m_callbacks.onClipboardUpdate();
        }
        return 0;

    case WM_APP_DRAWER_DIR:
        if (m_callbacks.onDrawerDirChanged) {
            m_callbacks.onDrawerDirChanged();
        }
        return 0;

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wp);
        if (m_callbacks.onDropFiles && hDrop) {
            m_callbacks.onDropFiles(hDrop);
        }
        if (hDrop) {
            DragFinish(hDrop);
        }
        return 0;
    }

    case WM_POWERBROADCAST:
        if ((wp == PBT_APMPOWERSTATUSCHANGE || wp == PBT_POWERSETTINGCHANGE) && m_callbacks.onPowerOrDeviceChange) {
            m_callbacks.onPowerOrDeviceChange();
        }
        return TRUE;

    case WM_DEVICECHANGE:
        if (wp == DBT_DEVNODES_CHANGED && m_callbacks.onPowerOrDeviceChange) {
            m_callbacks.onPowerOrDeviceChange();
        }
        return TRUE;

    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
        RepositionForPrimaryMonitor();
        return 0;

    case WM_SETTINGCHANGE:
        if (wp == SPI_SETWORKAREA) {
            RepositionForPrimaryMonitor();
        }
        return 0;

    case WM_DESTROY:
        if (m_callbacks.onDestroy) {
            m_callbacks.onDestroy();
        }
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace yland
