#include "Config.h"
#include "DropBridgeProtocol.h"
#include "DropIngestor.h"

#include <windows.h>
#include <imm.h>
#include <objidl.h>
#include <ole2.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <string>

namespace {

constexpr UINT_PTR kTimerDragWatch = 1;

struct HelperState {
    HWND hwnd = nullptr;
    HWND notchHwnd = nullptr;
    DWORD parentPid = 0;
    UINT wmBridge = 0;
    HWINEVENTHOOK captureHook = nullptr;
    HANDLE parentProc = nullptr;
    HANDLE parentWait = nullptr;
    Microsoft::WRL::ComPtr<IDropTarget> dropTarget;
    bool dropRegistered = false;

    bool allowed = true;
    RECT triggerRect{};
    RECT expandedRect{};

    bool dragInFlight = false;
    bool insideDrop = false;
    bool captureEnded = false;
    HWND captureHwnd = nullptr;
    int dragTickCount = 0;
    int captureEndTicks = 0;
    int buttonUpTicks = 0;
    uint64_t lastOverPostMs = 0;

    void ApplyRect(const RECT& rc, bool show) const {
        if (!hwnd || rc.right <= rc.left || rc.bottom <= rc.top) {
            return;
        }
        UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        if (show) {
            flags |= SWP_SHOWWINDOW;
        }
        SetWindowPos(
            hwnd,
            HWND_TOPMOST,
            rc.left,
            rc.top,
            rc.right - rc.left,
            rc.bottom - rc.top,
            flags
        );
    }

    void EndDrag(bool notifyNotch) {
        if (hwnd) {
            KillTimer(hwnd, kTimerDragWatch);
            if (IsWindowVisible(hwnd)) {
                ShowWindow(hwnd, SW_HIDE);
            }
        }
        const bool wasInFlight = dragInFlight;
        dragInFlight = false;
        insideDrop = false;
        captureEnded = false;
        captureHwnd = nullptr;
        dragTickCount = 0;
        captureEndTicks = 0;
        buttonUpTicks = 0;
        if (notifyNotch && wasInFlight && notchHwnd && IsWindow(notchHwnd)) {
            PostMessageW(notchHwnd, wmBridge, yland::kBridgeExternalDragEnd, 0);
        }
    }

    void BeginDrag(HWND capHwnd) {
        if (!allowed || !notchHwnd || !IsWindow(notchHwnd) || !IsWindowVisible(notchHwnd)) {
            return;
        }
        if (triggerRect.right <= triggerRect.left || triggerRect.bottom <= triggerRect.top) {
            return;
        }
        dragInFlight = true;
        insideDrop = false;
        captureEnded = false;
        captureHwnd = capHwnd;
        dragTickCount = 0;
        captureEndTicks = 0;
        buttonUpTicks = 0;
        PostMessageW(notchHwnd, wmBridge, yland::kBridgeExternalDragBegin, 0);
        ApplyRect(triggerRect, true);
        if (hwnd) {
            SetTimer(hwnd, kTimerDragWatch, 45, nullptr);
        }
    }
};

HelperState* g_state = nullptr;

class HelperDropTarget final : public IDropTarget {
public:
    explicit HelperDropTarget(HelperState* state) : m_state(state) {}

    void Detach() { m_state = nullptr; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* dataObj, DWORD, POINTL pt, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        m_canAccept = false;
        if (!m_state || !m_state->allowed || !yland::DropIngestor::HasDroppableFormat(dataObj)) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        m_canAccept = true;
        m_state->insideDrop = true;
        m_state->lastOverPostMs = GetTickCount64();
        *pdwEffect = DROPEFFECT_COPY;
        if (m_state->expandedRect.right > m_state->expandedRect.left &&
            m_state->expandedRect.bottom > m_state->expandedRect.top) {
            m_state->ApplyRect(m_state->expandedRect, true);
        }
        if (m_state->notchHwnd && IsWindow(m_state->notchHwnd)) {
            PostMessageW(m_state->notchHwnd, m_state->wmBridge, yland::kBridgeDragEnter, 0);
            PostMessageW(m_state->notchHwnd, m_state->wmBridge, yland::kBridgeDragOver, MAKELPARAM(pt.x, pt.y));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        if (!m_state || !m_canAccept || !m_state->allowed) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        *pdwEffect = DROPEFFECT_COPY;
        const uint64_t now = GetTickCount64();
        if (now - m_state->lastOverPostMs >= 100 && m_state->notchHwnd && IsWindow(m_state->notchHwnd)) {
            m_state->lastOverPostMs = now;
            PostMessageW(m_state->notchHwnd, m_state->wmBridge, yland::kBridgeDragOver, MAKELPARAM(pt.x, pt.y));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        m_canAccept = false;
        if (m_state) {
            m_state->insideDrop = false;
            if (m_state->notchHwnd && IsWindow(m_state->notchHwnd)) {
                PostMessageW(m_state->notchHwnd, m_state->wmBridge, yland::kBridgeDragLeave, 0);
            }
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* dataObj, DWORD, POINTL, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        const bool accept = m_canAccept;
        m_canAccept = false;
        if (!m_state || !accept || !m_state->allowed) {
            *pdwEffect = DROPEFFECT_NONE;
            if (m_state) {
                m_state->EndDrag(true);
            }
            return S_OK;
        }

        const std::wstring drawerDir = yland::Config::EffectiveDrawerDirectory(yland::Config::Load());
        const HWND notchHwnd = m_state->notchHwnd;
        const UINT wmBridge = m_state->wmBridge;
        const int added = yland::DropIngestor::IngestDataObject(
            dataObj,
            drawerDir,
            [notchHwnd, wmBridge](int n) {
                if (n > 0 && notchHwnd && IsWindow(notchHwnd)) {
                    PostMessageW(notchHwnd, wmBridge, yland::kBridgeDropCompleted, static_cast<LPARAM>(n));
                }
            }
        );

        *pdwEffect = (added > 0) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        m_state->EndDrag(false);
        if (notchHwnd && IsWindow(notchHwnd)) {
            PostMessageW(notchHwnd, wmBridge, yland::kBridgeDropCompleted, static_cast<LPARAM>(added));
            PostMessageW(notchHwnd, wmBridge, yland::kBridgeExternalDragEnd, 0);
        }
        return S_OK;
    }

private:
    ~HelperDropTarget() = default;
    LONG m_ref = 1;
    HelperState* m_state = nullptr;
    bool m_canAccept = false;
};

void CALLBACK WinEventProc(
    HWINEVENTHOOK,
    DWORD event,
    HWND hwnd,
    LONG,
    LONG,
    DWORD,
    DWORD
) {
    if (!g_state || !g_state->hwnd) {
        return;
    }
    if (!g_state->notchHwnd || !IsWindow(g_state->notchHwnd)) {
        PostMessageW(g_state->hwnd, WM_CLOSE, 0, 0);
        return;
    }
    if (event == EVENT_SYSTEM_CAPTURESTART) {
        if (!hwnd) return;
        wchar_t cls[64]{};
        if (GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls))) <= 0) return;
        if (wcscmp(cls, L"CLIPBRDWNDCLASS") != 0) return;

        DWORD capPid = 0;
        GetWindowThreadProcessId(hwnd, &capPid);
        if (capPid == 0 || capPid == g_state->parentPid || capPid == GetCurrentProcessId()) {
            return;
        }
        g_state->BeginDrag(hwnd);
    } else if (event == EVENT_SYSTEM_CAPTUREEND) {
        if (g_state->dragInFlight && (hwnd == g_state->captureHwnd || !IsWindow(g_state->captureHwnd))) {
            g_state->captureEnded = true;
        }
    }
}

void CALLBACK ParentExitedCallback(PVOID lpParameter, BOOLEAN) {
    HWND target = reinterpret_cast<HWND>(lpParameter);
    if (target && IsWindow(target)) {
        PostMessageW(target, WM_CLOSE, 0, 0);
    }
}

LRESULT CALLBACK HelperWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_state && g_state->wmBridge != 0 && msg == g_state->wmBridge) {
        switch (wp) {
        case yland::kBridgeSetAllowed:
            g_state->allowed = (lp != 0);
            if (!g_state->allowed && g_state->dragInFlight) {
                g_state->EndDrag(true);
            }
            return 0;

        case yland::kBridgeSetTriggerPos: {
            const LONG w = g_state->triggerRect.right - g_state->triggerRect.left;
            const LONG h = g_state->triggerRect.bottom - g_state->triggerRect.top;
            const LONG x = static_cast<LONG>(static_cast<short>(LOWORD(lp)));
            const LONG y = static_cast<LONG>(static_cast<short>(HIWORD(lp)));
            g_state->triggerRect = RECT{ x, y, x + w, y + h };
            if (g_state->dragInFlight && !g_state->insideDrop) {
                g_state->ApplyRect(g_state->triggerRect, true);
            }
            return 0;
        }

        case yland::kBridgeSetTriggerSize: {
            const LONG w = static_cast<LONG>(LOWORD(lp));
            const LONG h = static_cast<LONG>(HIWORD(lp));
            g_state->triggerRect.right = g_state->triggerRect.left + w;
            g_state->triggerRect.bottom = g_state->triggerRect.top + h;
            if (g_state->dragInFlight && !g_state->insideDrop) {
                g_state->ApplyRect(g_state->triggerRect, true);
            }
            return 0;
        }

        case yland::kBridgeSetExpandedPos: {
            const LONG w = g_state->expandedRect.right - g_state->expandedRect.left;
            const LONG h = g_state->expandedRect.bottom - g_state->expandedRect.top;
            const LONG x = static_cast<LONG>(static_cast<short>(LOWORD(lp)));
            const LONG y = static_cast<LONG>(static_cast<short>(HIWORD(lp)));
            g_state->expandedRect = RECT{ x, y, x + w, y + h };
            if (g_state->dragInFlight && g_state->insideDrop) {
                g_state->ApplyRect(g_state->expandedRect, true);
            }
            return 0;
        }

        case yland::kBridgeSetExpandedSize: {
            const LONG w = static_cast<LONG>(LOWORD(lp));
            const LONG h = static_cast<LONG>(HIWORD(lp));
            g_state->expandedRect.right = g_state->expandedRect.left + w;
            g_state->expandedRect.bottom = g_state->expandedRect.top + h;
            if (g_state->dragInFlight && g_state->insideDrop) {
                g_state->ApplyRect(g_state->expandedRect, true);
            }
            return 0;
        }

        case yland::kBridgeShutdown:
            DestroyWindow(hwnd);
            return 0;

        default:
            return 0;
        }
    }

    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_TIMER:
        if (wp == kTimerDragWatch && g_state && g_state->dragInFlight) {
            if (!g_state->notchHwnd || !IsWindow(g_state->notchHwnd)) {
                g_state->EndDrag(false);
                DestroyWindow(hwnd);
                return 0;
            }
            ++g_state->dragTickCount;
            if (g_state->dragTickCount == 1) {
                SetWindowPos(
                    hwnd,
                    HWND_TOPMOST,
                    0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER
                );
            }
            if (g_state->captureEnded) {
                ++g_state->captureEndTicks;
                if (g_state->captureEndTicks >= 3) {
                    g_state->EndDrag(true);
                    return 0;
                }
            }
            const bool lDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            const bool rDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
            if (!lDown && !rDown) {
                ++g_state->buttonUpTicks;
                if (g_state->buttonUpTicks >= 4) {
                    g_state->EndDrag(true);
                }
            } else {
                g_state->buttonUpTicks = 0;
            }
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

bool ParseHelperArgs(DWORD& outParentPid, HWND& outNotchHwnd) {
    outParentPid = 0;
    outNotchHwnd = nullptr;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    for (int i = 1; i + 1 < argc; ++i) {
        if (wcscmp(argv[i], L"--parent-pid") == 0) {
            outParentPid = static_cast<DWORD>(_wcstoui64(argv[++i], nullptr, 10));
        } else if (wcscmp(argv[i], L"--notch-hwnd") == 0) {
            const uint64_t raw = _wcstoui64(argv[++i], nullptr, 0);
            outNotchHwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(raw));
        }
    }
    LocalFree(argv);
    return (outNotchHwnd != nullptr && IsWindow(outNotchHwnd));
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    DWORD parentPid = 0;
    HWND notchHwnd = nullptr;
    if (!ParseHelperArgs(parentPid, notchHwnd)) {
        return 1;
    }

    const UINT wmBridge = RegisterWindowMessageW(yland::kDropBridgeMsgName);
    HANDLE singleMutex = CreateMutexW(nullptr, FALSE, yland::kDropHelperMutexName);
    if (singleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(yland::kDropHelperClassName, nullptr);
        if (existing) {
            const DWORD existingParent = static_cast<DWORD>(
                reinterpret_cast<uintptr_t>(GetPropW(existing, L"WacoveParentPid"))
            );
            if (existingParent == parentPid && parentPid != 0) {
                CloseHandle(singleMutex);
                return 0;
            }
            PostMessageW(existing, wmBridge, yland::kBridgeShutdown, 0);
            for (int i = 0; i < 6 && IsWindow(existing); ++i) {
                Sleep(50);
            }
        } else {
            CloseHandle(singleMutex);
            return 0;
        }
    }

    if (FAILED(OleInitialize(nullptr))) {
        if (singleMutex) CloseHandle(singleMutex);
        return 2;
    }

    HelperState state{};
    state.notchHwnd = notchHwnd;
    state.parentPid = parentPid;
    state.wmBridge = wmBridge;
    g_state = &state;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HelperWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = yland::kDropHelperClassName;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassExW(&wc);

    state.hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        yland::kDropHelperClassName,
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        nullptr, nullptr, hInst, nullptr
    );
    if (!state.hwnd) {
        g_state = nullptr;
        OleUninitialize();
        if (singleMutex) CloseHandle(singleMutex);
        return 3;
    }

    SetLayeredWindowAttributes(state.hwnd, 0, 1, LWA_ALPHA);
    SetPropW(state.hwnd, L"WacoveParentPid", reinterpret_cast<HANDLE>(static_cast<uintptr_t>(parentPid)));
    ImmAssociateContext(state.hwnd, nullptr);
    ShowWindow(state.hwnd, SW_HIDE);

    auto* dt = new HelperDropTarget(&state);
    state.dropTarget.Attach(dt);
    state.dropRegistered = SUCCEEDED(RegisterDragDrop(state.hwnd, state.dropTarget.Get()));

    if (parentPid != 0) {
        state.parentProc = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
        if (state.parentProc) {
            RegisterWaitForSingleObject(
                &state.parentWait,
                state.parentProc,
                ParentExitedCallback,
                state.hwnd,
                INFINITE,
                WT_EXECUTEONLYONCE
            );
        }
    }

    state.captureHook = SetWinEventHook(
        EVENT_SYSTEM_CAPTURESTART,
        EVENT_SYSTEM_CAPTUREEND,
        nullptr,
        WinEventProc,
        0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );

    PostMessageW(notchHwnd, wmBridge, yland::kBridgeHello, reinterpret_cast<LPARAM>(state.hwnd));

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (state.captureHook) {
        UnhookWinEvent(state.captureHook);
        state.captureHook = nullptr;
    }
    if (state.parentWait) {
        UnregisterWaitEx(state.parentWait, INVALID_HANDLE_VALUE);
        state.parentWait = nullptr;
    }
    if (state.parentProc) {
        CloseHandle(state.parentProc);
        state.parentProc = nullptr;
    }
    if (state.dropRegistered && state.hwnd) {
        RevokeDragDrop(state.hwnd);
        state.dropRegistered = false;
    }
    if (state.dropTarget) {
        dt->Detach();
        state.dropTarget.Reset();
    }
    g_state = nullptr;
    OleUninitialize();
    if (singleMutex) {
        CloseHandle(singleMutex);
    }
    return 0;
}
