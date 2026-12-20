#pragma once

#include <d2d1_1.h>
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace yland {

enum class NotifyBrand {
    Generic = 0,
    WeChat,
    QQ,
    Edge,
    System
};

struct NotificationItem {
    uint64_t seq = 0;
    int64_t wpnId = 0;
    std::wstring appId;
    std::wstring appName;
    std::wstring title;
    std::wstring body;
    std::wstring processHint;
    HWND targetHwnd = nullptr;
    NotifyBrand brand = NotifyBrand::Generic;
    D2D1_COLOR_F accentColor = D2D1::ColorF(0.24f, 0.54f, 1.0f, 1.0f);
    bool hasAccent = false;

    std::shared_ptr<std::vector<uint8_t>> iconPixels; // 32bpp PBGRA premultiplied
    uint32_t iconWidth = 0;
    uint32_t iconHeight = 0;
    bool iconIsAvatar = false;
    uint64_t arrivalTickMs = 0;
};

class NotificationService {
public:
    NotificationService() = default;
    ~NotificationService();

    NotificationService(const NotificationService&) = delete;
    NotificationService& operator=(const NotificationService&) = delete;

    void Start(HWND notifyHwnd, bool mockMode);
    void Stop();

    // Drains the next pending notification item (returns false if queue is empty)
    bool PopNext(NotificationItem& outItem);

    // Lightweight WeChat/QQ taskbar flash fallback called from UI thread on HSHELL_FLASH
    void OnShellFlash(HWND flashingHwnd);

    // Mock injection for deterministic stress testing
    void PushMockNotification(NotifyBrand brand, const std::wstring& title, const std::wstring& body);

    // Activates/brings to foreground the source app window associated with a notification
    static void ActivateSourceApp(const NotificationItem& item);

private:
    void WorkerLoop();
    void EnqueueNotification(NotificationItem item, bool fromWpn);

    HWND m_notifyHwnd = nullptr;
    bool m_mockMode = false;

    std::atomic<bool> m_stop{ false };
    HANDLE m_stopEvent = nullptr;
    std::thread m_worker;

    std::mutex m_queueMutex;
    std::deque<NotificationItem> m_queue;
    uint64_t m_seqCounter = 0;
    uint64_t m_lastWpnWeChatMs = 0;
    uint64_t m_lastWpnQqMs = 0;
    uint64_t m_lastFlashWeChatMs = 0;
    uint64_t m_lastFlashQqMs = 0;
};

} // namespace yland
