#pragma once

#include <windows.h>
#include <imm.h>
#include <shellapi.h>

#include <cstdint>
#include <functional>
#include <string>

namespace yland {

constexpr UINT WM_APP_MEDIA = WM_APP + 1;
constexpr UINT WM_APP_LYRICS = WM_APP + 2;
constexpr UINT WM_APP_EDIT_KEY = WM_APP + 3;
constexpr UINT WM_APP_EDIT_OUTSIDE = WM_APP + 4;
constexpr UINT WM_APP_WEATHER = WM_APP + 5;
constexpr UINT WM_APP_HUD = WM_APP + 6;
constexpr UINT WM_APP_NOTIF = WM_APP + 7;
constexpr UINT WM_APP_AUDIO_DEVICES = WM_APP + 8;
constexpr UINT WM_APP_BATTERY = WM_APP + 9;
constexpr UINT WM_APP_DRAWER_DIR = WM_APP + 10;

struct WindowCallbacks {
    std::function<void(float dipX, float dipY)> onMouseMove;
    std::function<void()> onMouseLeave;
    std::function<void(float dipX, float dipY)> onLButtonDown;
    std::function<void(float dipX, float dipY)> onLButtonUp;
    std::function<void()> onCancelMode;
    std::function<void(POINT screenPt)> onRButtonUp;
    std::function<void(int delta, bool isHorizontal, float dipX, float dipY)> onMouseWheel;
    std::function<void(wchar_t ch)> onChar;
    std::function<void(UINT vk)> onKeyDown;
    std::function<void(const std::wstring& comp)> onImeComposition;
    std::function<void(const std::wstring& text)> onPasteText;
    std::function<void()> onOutsideClick;
    std::function<void(UINT_PTR timerId)> onTimer;
    std::function<void()> onMediaUpdate;
    std::function<void()> onLyricsUpdate;
    std::function<void()> onWeatherUpdate;
    std::function<void()> onHudUpdate;
    std::function<void()> onNotificationUpdate;
    std::function<void()> onAudioDevicesUpdate;
    std::function<void()> onBatteryUpdate;
    std::function<void()> onClipboardUpdate;
    std::function<void()> onDrawerDirChanged;
    std::function<void(HDROP hDrop)> onDropFiles;
    std::function<void(WPARAM wp, LPARAM lp)> onDropBridgeMessage;
    std::function<void()> onPowerOrDeviceChange;
    std::function<void(HWND flashingHwnd)> onShellFlash;
    std::function<void(uint32_t pxW, uint32_t pxH, float dpi, HMONITOR mon, const RECT& monRect)> onDisplayChanged;
    std::function<void()> onTaskbarCreated;
    std::function<void()> onDestroy;
};

class NotchWindow {
public:
    NotchWindow() = default;
    ~NotchWindow();

    NotchWindow(const NotchWindow&) = delete;
    NotchWindow& operator=(const NotchWindow&) = delete;

    bool Create(HINSTANCE hInst, float canvasDipW, float canvasDipH, WindowCallbacks callbacks);
    void Destroy();

    void UpdateCanvasSize(float canvasDipW, float canvasDipH);
    void RepositionForPrimaryMonitor();
    void EnsureMouseLeaveTracking();
    void SetInlineInputCapture(bool enabled, const RECT& activeNotchScreenRect);
    void SetTextInputMode(bool enabled, POINT caretClientPx = POINT{});
    void UpdateTextInputCaret(POINT caretClientPx);
    bool IsTextInputMode() const { return m_textInputMode; }
    void UpdateActiveNotchScreenRect(const RECT& rect) { m_activeNotchScreenRect = rect; }

    HWND Hwnd() const { return m_hwnd; }
    HMONITOR Monitor() const { return m_monitor; }
    RECT MonitorRect() const { return m_monitorRect; }
    RECT WindowRect() const { return m_windowRect; }
    uint32_t PixelWidth() const { return m_pixelWidth; }
    uint32_t PixelHeight() const { return m_pixelHeight; }
    float Dpi() const { return m_dpi; }
    float Scale() const { return m_dpi / 96.0f; }

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK ImeSinkWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wp, LPARAM lp);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleImeSinkMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    bool EnsureImeSinkWindow();

    void ComputePrimaryGeometry(int& outX, int& outY, uint32_t& outW, uint32_t& outH, float& outDpi, HMONITOR& outMon, RECT& outMonRect) const;

    HWND m_hwnd = nullptr;
    HINSTANCE m_hInst = nullptr;
    WindowCallbacks m_callbacks;

    float m_canvasDipW = 670.0f;
    float m_canvasDipH = 220.0f;
    uint32_t m_pixelWidth = 1;
    uint32_t m_pixelHeight = 1;
    float m_dpi = 96.0f;
    HMONITOR m_monitor = nullptr;
    RECT m_monitorRect{};
    RECT m_windowRect{};
    RECT m_activeNotchScreenRect{};
    bool m_trackingMouse = false;
    UINT m_wmTaskbarCreated = 0;
    UINT m_wmShellHook = 0;
    UINT m_wmDropBridge = 0;
    bool m_shellHookRegistered = false;
    bool m_clipboardRegistered = false;
    HWND m_imeHwnd = nullptr;
    bool m_allowSelfReposition = false;
    bool m_textInputMode = false;
    HWND m_prevForeground = nullptr;
    POINT m_lastCaretClientPx{};

    static NotchWindow* s_captureInstance;
    static HHOOK s_kbHook;
    static HHOOK s_mouseHook;
};

} // namespace yland
