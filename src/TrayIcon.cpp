#include "TrayIcon.h"
#include "Config.h"
#include "Log.h"
#include "Resource.h"
#include "Version.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace yland {

namespace {
constexpr UINT kWmTrayCallback = WM_APP + 101;
constexpr UINT kTrayIconId = 1;

constexpr UINT kCmdToggleExpand = 1001;
constexpr UINT kCmdAutoStart = 1002;
constexpr UINT kCmdOpenConfig = 1003;
constexpr UINT kCmdOpenLogDir = 1004;
constexpr UINT kCmdExit = 1005;
constexpr UINT kCmdOpenAppDir = 1006;
constexpr UINT kCmdRestart = 1007;
constexpr UINT kCmdVersionInfo = 1008;
constexpr UINT kCmdOpenSettings = 1009;

constexpr wchar_t kHelperClassName[] = L"WacoveTrayHelper";
constexpr wchar_t kRunRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"Wacove";
} // namespace

TrayIcon::~TrayIcon() {
    Shutdown();
}

bool TrayIcon::Initialize(HINSTANCE hInst, Callbacks callbacks) {
    m_hInst = hInst;
    m_callbacks = std::move(callbacks);
    m_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HelperWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kHelperClassName;
    RegisterClassExW(&wc);

    // Regular hidden top-level window (NOT HWND_MESSAGE) so SetForegroundWindow + TrackPopupMenu work cleanly.
    m_helperHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        kHelperClassName,
        L"WacoveTray",
        WS_POPUP,
        0, 0, 0, 0,
        nullptr, nullptr, hInst, this
    );
    if (!m_helperHwnd) {
        return false;
    }

    m_icon = static_cast<HICON>(LoadImageW(
        m_hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR
    ));
    if (!m_icon) {
        m_icon = CreateCapsuleIcon();
    }
    return AddIcon();
}

void TrayIcon::Shutdown() {
    RemoveIcon();
    if (m_icon) {
        DestroyIcon(m_icon);
        m_icon = nullptr;
    }
    if (m_helperHwnd) {
        DestroyWindow(m_helperHwnd);
        m_helperHwnd = nullptr;
    }
}

HICON TrayIcon::CreateCapsuleIcon() {
    constexpr int kSize = 32;

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = kSize;
    bi.bV5Height = -kSize; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC screenDc = GetDC(nullptr);
    HBITMAP colorBmp = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screenDc);

    if (!colorBmp || !bits) {
        if (colorBmp) DeleteObject(colorBmp);
        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    auto* pixels = static_cast<uint32_t*>(bits);
    // Capsule: centered horizontally, y in [8, 24], x in [2, 30], radius 8
    const float cx = 15.5f;
    const float cy = 15.5f;
    const float halfLen = 6.5f; // segment half-length
    const float outerR = 7.5f;
    const float borderW = 1.4f;

    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            float dx = std::max(std::fabs(x - cx) - halfLen, 0.0f);
            float dy = y - cy;
            float dist = std::sqrt(dx * dx + dy * dy) - outerR;

            // Smooth anti-aliased edge
            float alpha = std::clamp(0.5f - dist, 0.0f, 1.0f);
            if (alpha <= 0.001f) {
                pixels[y * kSize + x] = 0;
                continue;
            }

            // Crisp subtle light rim on outer border so black pill stays visible on dark taskbars
            float rimT = std::clamp((dist + borderW) / borderW, 0.0f, 1.0f);
            uint8_t rgb = static_cast<uint8_t>(std::round(rimT * 210.0f + (1.0f - rimT) * 14.0f));
            // Subtle white camera dot on right side inside pill
            float dotDx = x - 20.5f;
            float dotDy = y - 15.5f;
            float dotDist = std::sqrt(dotDx * dotDx + dotDy * dotDy) - 2.0f;
            if (dotDist < 0.5f) {
                float dotA = std::clamp(0.5f - dotDist, 0.0f, 1.0f);
                rgb = static_cast<uint8_t>(std::round(rgb * (1.0f - dotA) + 95.0f * dotA));
            }

            uint8_t a = static_cast<uint8_t>(std::round(alpha * 255.0f));
            pixels[y * kSize + x] = (static_cast<uint32_t>(a) << 24) |
                                    (static_cast<uint32_t>(rgb) << 16) |
                                    (static_cast<uint32_t>(rgb) << 8) |
                                    static_cast<uint32_t>(rgb);
        }
    }

    HBITMAP maskBmp = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = maskBmp;
    ii.hbmColor = colorBmp;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(maskBmp);
    DeleteObject(colorBmp);
    return icon;
}

bool TrayIcon::AddIcon() {
    if (!m_helperHwnd) {
        return false;
    }
    m_nid = {};
    m_nid.cbSize = sizeof(m_nid);
    m_nid.hWnd = m_helperHwnd;
    m_nid.uID = kTrayIconId;
    m_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    m_nid.uCallbackMessage = kWmTrayCallback;
    m_nid.hIcon = m_icon;
    wcscpy_s(m_nid.szTip, L"Wacove " WACOVE_VERSION_WSTR);

    m_added = Shell_NotifyIconW(NIM_ADD, &m_nid) == TRUE;
    return m_added;
}

void TrayIcon::RemoveIcon() {
    if (m_added) {
        Shell_NotifyIconW(NIM_DELETE, &m_nid);
        m_added = false;
    }
}

void TrayIcon::RebuildIcon() {
    RemoveIcon();
    AddIcon();
}

void TrayIcon::ShowContextMenu(POINT screenPt) {
    if (!m_helperHwnd) {
        return;
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    const bool expanded = m_callbacks.isExpanded ? m_callbacks.isExpanded() : false;
    AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, kCmdVersionInfo, L"Wacove v" WACOVE_VERSION_WSTR);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdOpenSettings, L"偏好设置…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdToggleExpand, expanded ? L"收起刘海" : L"展开刘海");

    UINT autoFlags = MF_STRING | (IsAutoStartEnabled() ? MF_CHECKED : MF_UNCHECKED);
    AppendMenuW(menu, autoFlags, kCmdAutoStart, L"开机自启");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdOpenAppDir, L"打开程序所在文件夹");
    AppendMenuW(menu, MF_STRING, kCmdOpenConfig, L"打开配置文件");
    AppendMenuW(menu, MF_STRING, kCmdOpenLogDir, L"打开日志目录");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdRestart, L"重新启动");
    AppendMenuW(menu, MF_STRING, kCmdExit, L"退出 Wacove");

    HWND prevFg = GetForegroundWindow();
    SetForegroundWindow(m_helperHwnd);
    UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        screenPt.x,
        screenPt.y,
        0,
        m_helperHwnd,
        nullptr
    );
    PostMessageW(m_helperHwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    const bool opensExternalWindow = (cmd == kCmdOpenSettings || cmd == kCmdOpenAppDir || cmd == kCmdOpenConfig || cmd == kCmdOpenLogDir || cmd == kCmdRestart || cmd == kCmdExit);
    if (!opensExternalWindow && prevFg && IsWindow(prevFg) && prevFg != m_helperHwnd) {
        SetForegroundWindow(prevFg);
    }

    switch (cmd) {
    case kCmdOpenSettings:
        if (m_callbacks.onOpenSettings) {
            m_callbacks.onOpenSettings();
        }
        break;
    case kCmdToggleExpand:
        if (m_callbacks.onToggleExpand) {
            m_callbacks.onToggleExpand();
        }
        break;
    case kCmdAutoStart:
        ToggleAutoStart();
        if (m_callbacks.onAutoStartChanged) {
            m_callbacks.onAutoStartChanged(IsAutoStartEnabled());
        }
        break;
    case kCmdOpenAppDir:
        OpenAppDirectory();
        break;
    case kCmdOpenConfig:
        OpenConfigFile();
        break;
    case kCmdOpenLogDir:
        OpenLogDirectory();
        break;
    case kCmdRestart:
        if (m_callbacks.onRestart) {
            m_callbacks.onRestart();
        }
        break;
    case kCmdExit:
        if (m_callbacks.onExit) {
            m_callbacks.onExit();
        }
        break;
    default:
        break;
    }
}

LRESULT CALLBACK TrayIcon::HelperWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<TrayIcon*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        return self->HandleMessage(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT TrayIcon::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kWmTrayCallback) {
        if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
            POINT pt{};
            GetCursorPos(&pt);
            ShowContextMenu(pt);
            return 0;
        }
        if (lp == WM_LBUTTONUP) {
            if (m_callbacks.onToggleExpand) {
                m_callbacks.onToggleExpand();
            }
            return 0;
        }
        return 0;
    }
    if (m_wmTaskbarCreated != 0 && msg == m_wmTaskbarCreated) {
        RebuildIcon();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool TrayIcon::IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LONG res = RegQueryValueExW(hKey, kRunValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t);
}

void TrayIcon::ToggleAutoStart() {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegPath, 0, nullptr, 0, KEY_SET_VALUE | KEY_READ, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return;
    }

    if (IsAutoStartEnabled()) {
        RegDeleteValueW(hKey, kRunValueName);
        Log::Info(L"Auto-start disabled");
    } else {
        wchar_t exePath[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0) {
            std::wstring quoted = std::wstring(L"\"") + exePath + L"\"";
            RegSetValueExW(
                hKey,
                kRunValueName,
                0,
                REG_SZ,
                reinterpret_cast<const BYTE*>(quoted.c_str()),
                static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t))
            );
            Log::Info(L"Auto-start enabled: %s", quoted.c_str());
        }
    }
    RegCloseKey(hKey);
}

void TrayIcon::OpenAppDirectory() {
    wchar_t exePath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0) {
        std::wstring args = std::wstring(L"/select,\"") + exePath + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    }
}

void TrayIcon::OpenConfigFile() {
    Config::EnsureDefaultFileExists();
    std::wstring path = Config::ConfigFilePath();
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void TrayIcon::OpenLogDirectory() {
    std::wstring dir = Log::LogDirectory();
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace yland
