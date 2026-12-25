#pragma once

#include <windows.h>

#include <cstdint>

namespace yland {

constexpr wchar_t kDropBridgeMsgName[] = L"Wacove.DropBridge.Msg.v1";
constexpr wchar_t kDropHelperClassName[] = L"WacoveDropZone";
constexpr wchar_t kDropHelperMutexName[] = L"Local\\Wacove.DropHelper";

// WPARAM opcodes sent over kDropBridgeMsgName
// Helper -> Notch
constexpr WPARAM kBridgeHello = 1;             // lParam = reinterpret_cast<LPARAM>(helperHwnd)
constexpr WPARAM kBridgeExternalDragBegin = 2; // lParam = 0
constexpr WPARAM kBridgeExternalDragEnd = 3;   // lParam = 0
constexpr WPARAM kBridgeDragEnter = 4;         // lParam = 0
constexpr WPARAM kBridgeDragOver = 5;          // lParam = MAKELPARAM(pt.x, pt.y)
constexpr WPARAM kBridgeDragLeave = 6;         // lParam = 0
constexpr WPARAM kBridgeDropCompleted = 7;     // lParam = addedCount

// Notch -> Helper
constexpr WPARAM kBridgeSetAllowed = 20;       // lParam = 0 or 1
constexpr WPARAM kBridgeSetTriggerPos = 21;    // lParam = MAKELPARAM(left, top)
constexpr WPARAM kBridgeSetTriggerSize = 22;   // lParam = MAKELPARAM(width, height)
constexpr WPARAM kBridgeSetExpandedPos = 23;   // lParam = MAKELPARAM(left, top)
constexpr WPARAM kBridgeSetExpandedSize = 24;  // lParam = MAKELPARAM(width, height)
constexpr WPARAM kBridgeShutdown = 25;         // lParam = 0

inline DWORD GetProcessIntegrityRid(HANDLE hProcess) {
    if (!hProcess) {
        return 0;
    }
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(hProcess, TOKEN_QUERY, &hToken) || !hToken) {
        return 0;
    }
    DWORD retLen = 0;
    GetTokenInformation(hToken, TokenIntegrityLevel, nullptr, 0, &retLen);
    DWORD rid = 0;
    if (retLen > 0) {
        BYTE stackBuf[128]{};
        BYTE* buf = (retLen <= sizeof(stackBuf)) ? stackBuf : new BYTE[retLen];
        if (GetTokenInformation(hToken, TokenIntegrityLevel, buf, retLen, &retLen)) {
            const auto* til = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf);
            if (til->Label.Sid) {
                const PUCHAR subCountPtr = GetSidSubAuthorityCount(til->Label.Sid);
                if (subCountPtr && *subCountPtr > 0) {
                    const PDWORD subAuthPtr = GetSidSubAuthority(til->Label.Sid, static_cast<DWORD>(*subCountPtr - 1));
                    if (subAuthPtr) {
                        rid = *subAuthPtr;
                    }
                }
            }
        }
        if (buf != stackBuf) {
            delete[] buf;
        }
    }
    CloseHandle(hToken);
    return rid;
}

inline bool ProcessHasUiAccessToken() {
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

inline bool ProcessNeedsMediumIlDropBridge() {
    return ProcessHasUiAccessToken() || GetProcessIntegrityRid(GetCurrentProcess()) > SECURITY_MANDATORY_MEDIUM_RID;
}

} // namespace yland
