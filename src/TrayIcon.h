#pragma once

#include <windows.h>
#include <shellapi.h>

#include <functional>

namespace yland {

class TrayIcon {
public:
    struct Callbacks {
        std::function<bool()> isExpanded;
        std::function<void()> onToggleExpand;
        std::function<void()> onOpenSettings;
        std::function<void(bool)> onAutoStartChanged;
        std::function<void()> onRestart;
        std::function<void()> onExit;
    };

    TrayIcon() = default;
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    bool Initialize(HINSTANCE hInst, Callbacks callbacks);
    void Shutdown();

    void RebuildIcon();
    void ShowContextMenu(POINT screenPt);

    HWND HelperHwnd() const { return m_helperHwnd; }

private:
    static LRESULT CALLBACK HelperWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HICON CreateCapsuleIcon();
    bool AddIcon();
    void RemoveIcon();

    static bool IsAutoStartEnabled();
    static void ToggleAutoStart();
    static void OpenAppDirectory();
    static void OpenConfigDirectory();
    static void OpenLogDirectory();

    HINSTANCE m_hInst = nullptr;
    HWND m_helperHwnd = nullptr;
    HICON m_icon = nullptr;
    NOTIFYICONDATAW m_nid{};
    bool m_added = false;
    UINT m_wmTaskbarCreated = 0;
    Callbacks m_callbacks;
};

} // namespace yland
