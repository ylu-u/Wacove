#include "SystemHudService.h"
#include "Log.h"
#include "NotchWindow.h"

#include <comdef.h>
#include <devguid.h>
#include <devpkey.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propsys.h>
#include <setupapi.h>
#include <wbemidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace yland {

namespace {

using Microsoft::WRL::ComPtr;

// Unique event context GUID stamped onto YLand's own volume write-backs so we distinguish
// user-initiated HUD drags from external volume-key presses.
// {94A5E6C2-58B3-4F81-9F1E-32C6D91A4B08}
constexpr GUID kYLandAudioContext = {
    0x94a5e6c2, 0x58b3, 0x4f81, { 0x9f, 0x1e, 0x32, 0xc6, 0xd9, 0x1a, 0x4b, 0x08 }
};

constexpr PROPERTYKEY kPkeyDeviceFriendlyName = {
    { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14
};
constexpr PROPERTYKEY kPkeyAudioEndpointFormFactor = {
    { 0x1da5d803, 0xd492, 0x4edd, { 0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e } }, 0
};

// Undocumented Windows Vista/7/10/11 IPolicyConfig COM interface used by EarTrumpet / SoundSwitch
// to switch the system default audio render endpoint seamlessly.
MIDL_INTERFACE("f8679f50-850a-41cf-9c72-430f290290c8")
IPolicyConfig : public IUnknown {
public:
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, BOOL, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, BOOL, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole eRole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

constexpr CLSID kClsidPolicyConfigClient = {
    0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 }
};

std::wstring ToLowerAudio(std::wstring s) {
    for (auto& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

AudioDeviceKind ClassifyAudioDevice(const std::wstring& name, DWORD formFactor) {
    const std::wstring low = ToLowerAudio(name);
    if (low.find(L"bluetooth") != std::wstring::npos ||
        low.find(L"airpods") != std::wstring::npos ||
        low.find(L"buds") != std::wstring::npos ||
        low.find(L"wh-") != std::wstring::npos ||
        low.find(L"wf-") != std::wstring::npos ||
        low.find(L"freebuds") != std::wstring::npos ||
        low.find(L"蓝牙") != std::wstring::npos ||
        low.find(L"无线") != std::wstring::npos) {
        return AudioDeviceKind::Bluetooth;
    }
    if (formFactor == Headphones || formFactor == Headset) {
        return AudioDeviceKind::Headphones;
    }
    if (formFactor == SPDIF || formFactor == DigitalAudioDisplayDevice ||
        low.find(L"hdmi") != std::wstring::npos ||
        low.find(L"display") != std::wstring::npos ||
        low.find(L"monitor") != std::wstring::npos ||
        low.find(L"显示器") != std::wstring::npos) {
        return AudioDeviceKind::Monitor;
    }
    if (formFactor == Speakers ||
        low.find(L"speaker") != std::wstring::npos ||
        low.find(L"扬声器") != std::wstring::npos) {
        return AudioDeviceKind::Speaker;
    }
    return AudioDeviceKind::Generic;
}

bool AudioDeviceListsEqual(
    const std::vector<AudioOutputDevice>& a,
    const std::vector<AudioOutputDevice>& b
) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].id != b[i].id || a[i].name != b[i].name ||
            a[i].isDefault != b[i].isDefault || a[i].kind != b[i].kind) {
            return false;
        }
    }
    return true;
}

constexpr DEVPROPKEY kDevPkeyBluetoothBattery = {
    { 0x104ea319, 0x6ee2, 0x4701, { 0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5 } }, 2
};
constexpr DEVPROPKEY kDevPkeyDeviceIsConnected = {
    { 0x83da6326, 0x97a6, 0x4088, { 0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29 } }, 15
};
constexpr DEVPROPKEY kDevPkeyBluetoothCod = {
    { 0x2bd67d8b, 0x8beb, 0x48d5, { 0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a } }, 10
};
constexpr DEVPROPKEY kDevPkeyDeviceContainerId = {
    { 0x8c7ed206, 0x3f8a, 0x4827, { 0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c } }, 2
};
constexpr DEVPROPKEY kDevPkeyDeviceFriendlyName = {
    { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14
};
constexpr GUID kGuidDevClassBluetooth = {
    0xe0cbf06c, 0xcd8b, 0x4647, { 0xbb, 0x8a, 0x26, 0x3b, 0x43, 0xf0, 0xf9, 0x74 }
};

std::wstring FormatGuidKey(const GUID& g) {
    wchar_t buf[64]{};
    _snwprintf_s(
        buf, _TRUNCATE,
        L"%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
        g.Data1, g.Data2, g.Data3,
        g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
        g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]
    );
    return buf;
}

bool ReadDevPropString(HDEVINFO devInfo, SP_DEVINFO_DATA* devData, const DEVPROPKEY& key, std::wstring& out) {
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    DWORD needed = 0;
    SetupDiGetDevicePropertyW(devInfo, devData, &key, &type, nullptr, 0, &needed, 0);
    if (needed < sizeof(wchar_t) || type != DEVPROP_TYPE_STRING) {
        return false;
    }
    std::vector<wchar_t> buf(needed / sizeof(wchar_t) + 1, 0);
    if (!SetupDiGetDevicePropertyW(
        devInfo, devData, &key, &type,
        reinterpret_cast<PBYTE>(buf.data()), needed, nullptr, 0
    )) {
        return false;
    }
    out = buf.data();
    return !out.empty();
}

bool ReadDevPropGuid(HDEVINFO devInfo, SP_DEVINFO_DATA* devData, const DEVPROPKEY& key, GUID& out) {
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    DWORD needed = 0;
    if (!SetupDiGetDevicePropertyW(
        devInfo, devData, &key, &type,
        reinterpret_cast<PBYTE>(&out), sizeof(out), &needed, 0
    )) {
        return false;
    }
    return type == DEVPROP_TYPE_GUID && needed == sizeof(GUID);
}

bool ReadDevPropBool(HDEVINFO devInfo, SP_DEVINFO_DATA* devData, const DEVPROPKEY& key, bool& out) {
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    DEVPROP_BOOLEAN val = DEVPROP_FALSE;
    DWORD needed = 0;
    if (!SetupDiGetDevicePropertyW(
        devInfo, devData, &key, &type,
        reinterpret_cast<PBYTE>(&val), sizeof(val), &needed, 0
    )) {
        return false;
    }
    if (type != DEVPROP_TYPE_BOOLEAN) {
        return false;
    }
    out = (val != DEVPROP_FALSE);
    return true;
}

bool ReadDevPropUint32(HDEVINFO devInfo, SP_DEVINFO_DATA* devData, const DEVPROPKEY& key, uint32_t& out) {
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    DWORD needed = 0;
    BYTE raw[8]{};
    if (!SetupDiGetDevicePropertyW(
        devInfo, devData, &key, &type,
        raw, sizeof(raw), &needed, 0
    )) {
        return false;
    }
    if (type == DEVPROP_TYPE_BYTE && needed >= 1) {
        out = raw[0];
        return true;
    }
    if (type == DEVPROP_TYPE_UINT32 && needed >= 4) {
        uint32_t v = 0;
        memcpy(&v, raw, sizeof(v));
        out = v;
        return true;
    }
    return false;
}

std::wstring CleanBtDeviceName(std::wstring name) {
    static constexpr const wchar_t* kSuffixes[] = {
        L" Hands-Free AG Audio",
        L" Hands-Free AG",
        L" Hands-Free",
        L" Stereo",
        L" Avrcp 传输",
        L" Avrcp Transport",
        L" Avrcp"
    };
    for (const wchar_t* suf : kSuffixes) {
        const size_t sufLen = wcslen(suf);
        if (name.size() > sufLen &&
            _wcsicmp(name.c_str() + name.size() - sufLen, suf) == 0) {
            name.resize(name.size() - sufLen);
            break;
        }
    }
    while (!name.empty() && std::iswspace(name.back())) {
        name.pop_back();
    }
    return name;
}

bool IsTransportSubnodeName(const std::wstring& name) {
    const std::wstring low = ToLowerAudio(name);
    return low.find(L"avrcp") != std::wstring::npos ||
           low.find(L"hands-free") != std::wstring::npos ||
           low.find(L"service") != std::wstring::npos;
}

BatteryDeviceKind ClassifyBatteryKind(
    const std::wstring& name,
    const std::wstring& instanceId,
    uint32_t cod
) {
    const std::wstring low = ToLowerAudio(name);
    if (low.find(L"airpods") != std::wstring::npos ||
        low.find(L"buds") != std::wstring::npos ||
        low.find(L"wf-") != std::wstring::npos ||
        low.find(L"freebuds") != std::wstring::npos ||
        low.find(L"pods") != std::wstring::npos ||
        low.find(L"耳塞") != std::wstring::npos) {
        return BatteryDeviceKind::Earbuds;
    }

    const uint32_t major = (cod >> 8) & 0x1Fu;
    const uint32_t minor = (cod >> 2) & 0x3Fu;
    if ((major == 5 && (minor & 0x20u) != 0) ||
        low.find(L"mouse") != std::wstring::npos ||
        low.find(L"mx master") != std::wstring::npos ||
        low.find(L"mx anywhere") != std::wstring::npos ||
        low.find(L"g pro") != std::wstring::npos ||
        low.find(L"viper") != std::wstring::npos ||
        low.find(L"鼠标") != std::wstring::npos) {
        return BatteryDeviceKind::Mouse;
    }
    if ((major == 5 && (minor & 0x10u) != 0) ||
        low.find(L"keyboard") != std::wstring::npos ||
        low.find(L"keychron") != std::wstring::npos ||
        low.find(L"hhkb") != std::wstring::npos ||
        low.find(L"mx keys") != std::wstring::npos ||
        low.find(L"键盘") != std::wstring::npos) {
        return BatteryDeviceKind::Keyboard;
    }
    if ((major == 5 && ((minor & 0x0Fu) == 1 || (minor & 0x0Fu) == 2)) ||
        low.find(L"xbox") != std::wstring::npos ||
        low.find(L"dualsense") != std::wstring::npos ||
        low.find(L"controller") != std::wstring::npos ||
        low.find(L"gamepad") != std::wstring::npos ||
        low.find(L"手柄") != std::wstring::npos) {
        return BatteryDeviceKind::Gamepad;
    }
    const bool isPhoneWord =
        low.find(L"phone") != std::wstring::npos &&
        low.find(L"headphone") == std::wstring::npos &&
        low.find(L"earphone") == std::wstring::npos;
    if (major == 2 ||
        low.find(L"iphone") != std::wstring::npos ||
        low.find(L"galaxy") != std::wstring::npos ||
        low.find(L"pixel") != std::wstring::npos ||
        low.find(L"xiaomi") != std::wstring::npos ||
        low.find(L"huawei") != std::wstring::npos ||
        low.find(L"oneplus") != std::wstring::npos ||
        low.find(L"oppo") != std::wstring::npos ||
        low.find(L"vivo") != std::wstring::npos ||
        low.find(L"手机") != std::wstring::npos ||
        isPhoneWord) {
        return BatteryDeviceKind::Phone;
    }
    const std::wstring idLow = ToLowerAudio(instanceId);
    if (major == 4 ||
        low.find(L"hands-free") != std::wstring::npos ||
        low.find(L"wh-") != std::wstring::npos ||
        low.find(L"ult ") != std::wstring::npos ||
        low.find(L"headphone") != std::wstring::npos ||
        low.find(L"headset") != std::wstring::npos ||
        low.find(L"bose") != std::wstring::npos ||
        low.find(L"beats") != std::wstring::npos ||
        low.find(L"耳机") != std::wstring::npos ||
        idLow.find(L"{0000111e-") != std::wstring::npos) {
        return BatteryDeviceKind::Headphones;
    }
    return BatteryDeviceKind::Bluetooth;
}

bool BatteryListsEqual(
    const std::vector<BatteryDeviceInfo>& a,
    const std::vector<BatteryDeviceInfo>& b
) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].id != b[i].id || a[i].name != b[i].name ||
            a[i].percent != b[i].percent || a[i].charging != b[i].charging ||
            a[i].kind != b[i].kind) {
            return false;
        }
    }
    return true;
}

std::vector<BatteryDeviceInfo> QueryBatteryDevicesNative() {
    std::vector<BatteryDeviceInfo> out;
    out.reserve(4);

    // Slot 0: System battery via zero-overhead Win32 GetSystemPowerStatus
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps) &&
        sps.BatteryFlag != 128 &&
        sps.BatteryFlag != 255 &&
        sps.BatteryLifePercent <= 100) {
        const bool isCharging = (sps.ACLineStatus == 1) || ((sps.BatteryFlag & 8) != 0);
        out.push_back(BatteryDeviceInfo{
            L"system-battery",
            L"本机",
            static_cast<int>(sps.BatteryLifePercent),
            isCharging,
            BatteryDeviceKind::Laptop
        });
    }

    // Pass 1: Build authoritative map of CONNECTED Bluetooth physical containers
    // (avoids ghost cached battery values from disconnected HFP sub-nodes on Windows 11).
    struct ConnectedContainerInfo {
        std::wstring name;
        uint32_t cod = 0;
    };
    std::unordered_map<std::wstring, ConnectedContainerInfo> connectedContainers;

    auto scanConnected = [&](const GUID* classGuid, const wchar_t* enumerator, DWORD flags) {
        HDEVINFO hDev = SetupDiGetClassDevsW(classGuid, enumerator, nullptr, flags);
        if (hDev == INVALID_HANDLE_VALUE) {
            return;
        }
        SP_DEVINFO_DATA data{};
        data.cbSize = sizeof(data);
        for (DWORD idx = 0; SetupDiEnumDeviceInfo(hDev, idx, &data); ++idx) {
            bool isConnected = false;
            if (!ReadDevPropBool(hDev, &data, kDevPkeyDeviceIsConnected, isConnected) || !isConnected) {
                continue;
            }
            GUID cid{};
            if (!ReadDevPropGuid(hDev, &data, kDevPkeyDeviceContainerId, cid)) {
                continue;
            }
            const std::wstring key = FormatGuidKey(cid);
            auto& entry = connectedContainers[key];

            std::wstring name;
            if (ReadDevPropString(hDev, &data, kDevPkeyDeviceFriendlyName, name)) {
                if (entry.name.empty() || (!IsTransportSubnodeName(name) && IsTransportSubnodeName(entry.name))) {
                    entry.name = CleanBtDeviceName(name);
                }
            }
            uint32_t cod = 0;
            if (entry.cod == 0 && ReadDevPropUint32(hDev, &data, kDevPkeyBluetoothCod, cod)) {
                entry.cod = cod;
            }
        }
        SetupDiDestroyDeviceInfoList(hDev);
    };

    scanConnected(&kGuidDevClassBluetooth, nullptr, DIGCF_PRESENT);
    scanConnected(nullptr, L"BTHLE", DIGCF_ALLCLASSES | DIGCF_PRESENT);

    // Pass 2: Read Bluetooth battery percentage strictly for connected containers
    std::unordered_set<std::wstring> seenContainers;
    static constexpr const wchar_t* kEnumerators[3] = { L"BTHENUM", L"BTHLEDEVICE", L"BTHLE" };
    for (const wchar_t* enumerator : kEnumerators) {
        if (out.size() >= 4) {
            break;
        }
        HDEVINFO hDev = SetupDiGetClassDevsW(nullptr, enumerator, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
        if (hDev == INVALID_HANDLE_VALUE) {
            continue;
        }
        SP_DEVINFO_DATA data{};
        data.cbSize = sizeof(data);
        for (DWORD idx = 0; SetupDiEnumDeviceInfo(hDev, idx, &data) && out.size() < 4; ++idx) {
            uint32_t batteryPct = 255;
            if (!ReadDevPropUint32(hDev, &data, kDevPkeyBluetoothBattery, batteryPct) || batteryPct > 100) {
                continue;
            }
            GUID cid{};
            const bool hasCid = ReadDevPropGuid(hDev, &data, kDevPkeyDeviceContainerId, cid);
            const std::wstring cKey = hasCid ? FormatGuidKey(cid) : std::wstring();
            bool selfConnected = false;
            ReadDevPropBool(hDev, &data, kDevPkeyDeviceIsConnected, selfConnected);

            const auto itConn = hasCid ? connectedContainers.find(cKey) : connectedContainers.end();
            const bool isConnected = selfConnected || (itConn != connectedContainers.end());
            if (!isConnected) {
                continue;
            }
            if (hasCid && !seenContainers.insert(cKey).second) {
                continue;
            }

            wchar_t instBuf[256]{};
            SetupDiGetDeviceInstanceIdW(hDev, &data, instBuf, static_cast<DWORD>(std::size(instBuf)), nullptr);
            const std::wstring instId(instBuf);

            std::wstring devName;
            if (itConn != connectedContainers.end() && !itConn->second.name.empty()) {
                devName = itConn->second.name;
            } else {
                ReadDevPropString(hDev, &data, kDevPkeyDeviceFriendlyName, devName);
                devName = CleanBtDeviceName(devName);
            }
            if (devName.empty()) {
                devName = L"蓝牙设备";
            }
            const uint32_t cod = (itConn != connectedContainers.end()) ? itConn->second.cod : 0u;
            const BatteryDeviceKind kind = ClassifyBatteryKind(devName, instId, cod);
            out.push_back(BatteryDeviceInfo{
                hasCid ? cKey : instId,
                std::move(devName),
                static_cast<int>(batteryPct),
                false,
                kind
            });
        }
        SetupDiDestroyDeviceInfoList(hDev);
    }

    return out;
}

class VolumeCallback final : public IAudioEndpointVolumeCallback {
public:
    using CallbackFn = std::function<void(float volume, bool muted, bool isSelf)>;

    explicit VolumeCallback(CallbackFn fn) : m_fn(std::move(fn)) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(m_ref.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = static_cast<ULONG>(m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1);
        if (r == 0) {
            delete this;
        }
        return r;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioEndpointVolumeCallback)) {
            *ppv = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) override {
        if (pNotify && m_fn) {
            const bool isSelf = (IsEqualGUID(pNotify->guidEventContext, kYLandAudioContext) != FALSE);
            m_fn(std::clamp(pNotify->fMasterVolume, 0.0f, 1.0f), pNotify->bMuted != FALSE, isSelf);
        }
        return S_OK;
    }

private:
    std::atomic<LONG> m_ref{ 1 };
    CallbackFn m_fn;
};

class DeviceNotificationClient final : public IMMNotificationClient {
public:
    using NotifyFn = std::function<void(bool defaultChanged)>;

    explicit DeviceNotificationClient(NotifyFn fn) : m_fn(std::move(fn)) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(m_ref.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = static_cast<ULONG>(m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1);
        if (r == 0) {
            delete this;
        }
        return r;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        if (m_fn) m_fn(false);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        if (m_fn) m_fn(false);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        if (m_fn) m_fn(false);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) override {
        if (m_fn && key.pid == kPkeyDeviceFriendlyName.pid && IsEqualGUID(key.fmtid, kPkeyDeviceFriendlyName.fmtid)) {
            m_fn(false);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && (role == eConsole || role == eMultimedia) && m_fn) {
            m_fn(true);
        }
        return S_OK;
    }

private:
    std::atomic<LONG> m_ref{ 1 };
    NotifyFn m_fn;
};

class BrightnessSink final : public IWbemObjectSink {
public:
    using CallbackFn = std::function<void(int level0To100)>;

    BrightnessSink(std::atomic<bool>* stopFlag, CallbackFn fn)
        : m_stop(stopFlag), m_fn(std::move(fn)) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(m_ref.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = static_cast<ULONG>(m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1);
        if (r == 0) {
            delete this;
        }
        return r;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IWbemObjectSink)) {
            *ppv = static_cast<IWbemObjectSink*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    void Invalidate() {
        std::lock_guard<std::mutex> lock(m_cbMutex);
        m_fn = nullptr;
    }

    HRESULT STDMETHODCALLTYPE Indicate(LONG lObjectCount, IWbemClassObject** apObjArray) override {
        if (!apObjArray || (m_stop && m_stop->load(std::memory_order_acquire))) {
            return WBEM_S_NO_ERROR;
        }
        CallbackFn fnCopy;
        {
            std::lock_guard<std::mutex> lock(m_cbMutex);
            fnCopy = m_fn;
        }
        if (!fnCopy) {
            return WBEM_S_NO_ERROR;
        }
        for (LONG i = 0; i < lObjectCount; ++i) {
            IWbemClassObject* obj = apObjArray[i];
            if (!obj) continue;
            VARIANT vB{};
            VariantInit(&vB);
            if (SUCCEEDED(obj->Get(L"Brightness", 0, &vB, nullptr, nullptr))) {
                int val = -1;
                if (vB.vt == VT_UI1) val = vB.bVal;
                else if (vB.vt == VT_I4) val = vB.lVal;
                else if (vB.vt == VT_UI4) val = static_cast<int>(vB.ulVal);
                else if (vB.vt == VT_I2) val = vB.iVal;
                if (val >= 0 && val <= 100) {
                    fnCopy(val);
                }
            }
            VariantClear(&vB);
        }
        return WBEM_S_NO_ERROR;
    }

    HRESULT STDMETHODCALLTYPE SetStatus(LONG, HRESULT, BSTR, IWbemClassObject*) override {
        return WBEM_S_NO_ERROR;
    }

private:
    std::atomic<LONG> m_ref{ 1 };
    std::atomic<bool>* m_stop = nullptr;
    std::mutex m_cbMutex;
    CallbackFn m_fn;
};

void ApplyWmiProxyBlanket(IUnknown* proxy) {
    if (!proxy) {
        return;
    }
    CoSetProxyBlanket(
        proxy,
        RPC_C_AUTHN_WINNT,
        RPC_C_AUTHZ_NONE,
        nullptr,
        RPC_C_AUTHN_LEVEL_CALL,
        RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr,
        EOAC_NONE
    );
}

bool QueryInitialWmiBrightness(IWbemServices* svc, float& outNorm, std::wstring& outInstancePath) {
    if (!svc) {
        return false;
    }
    ComPtr<IEnumWbemClassObject> enumerator;
    HRESULT hr = svc->ExecQuery(
        _bstr_t(L"WQL"),
        _bstr_t(L"SELECT CurrentBrightness, InstanceName FROM WmiMonitorBrightness WHERE Active = TRUE"),
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
        nullptr,
        &enumerator
    );
    if (FAILED(hr) || !enumerator) {
        return false;
    }
    ApplyWmiProxyBlanket(enumerator.Get());

    ComPtr<IWbemClassObject> obj;
    ULONG returned = 0;
    hr = enumerator->Next(1500, 1, &obj, &returned);
    if (FAILED(hr) || returned == 0 || !obj) {
        return false;
    }

    VARIANT vBright{};
    VariantInit(&vBright);
    bool ok = false;
    if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &vBright, nullptr, nullptr))) {
        int val = -1;
        if (vBright.vt == VT_UI1) val = vBright.bVal;
        else if (vBright.vt == VT_I4) val = vBright.lVal;
        else if (vBright.vt == VT_UI4) val = static_cast<int>(vBright.ulVal);
        else if (vBright.vt == VT_I2) val = vBright.iVal;
        if (val >= 0 && val <= 100) {
            outNorm = static_cast<float>(val) / 100.0f;
            ok = true;
        }
    }
    VariantClear(&vBright);

    VARIANT vInst{};
    VariantInit(&vInst);
    if (SUCCEEDED(obj->Get(L"InstanceName", 0, &vInst, nullptr, nullptr)) &&
        vInst.vt == VT_BSTR && vInst.bstrVal) {
        outInstancePath = vInst.bstrVal;
    }
    VariantClear(&vInst);
    return ok;
}

bool WriteWmiBrightness(IWbemServices* svc, const std::wstring& instanceName, int level0To100) {
    if (!svc || instanceName.empty()) {
        return false;
    }
    level0To100 = std::clamp(level0To100, 0, 100);

    ComPtr<IWbemClassObject> cls;
    HRESULT hr = svc->GetObject(_bstr_t(L"WmiMonitorBrightnessMethods"), 0, nullptr, &cls, nullptr);
    if (FAILED(hr) || !cls) {
        Log::Warn(L"SystemHudService: WmiMonitorBrightnessMethods GetObject failed (0x%08X)", static_cast<unsigned>(hr));
        return false;
    }

    ComPtr<IWbemClassObject> inParamsDef;
    hr = cls->GetMethod(L"WmiSetBrightness", 0, &inParamsDef, nullptr);
    if (FAILED(hr) || !inParamsDef) {
        Log::Warn(L"SystemHudService: WmiSetBrightness GetMethod failed (0x%08X)", static_cast<unsigned>(hr));
        return false;
    }

    ComPtr<IWbemClassObject> inParams;
    hr = inParamsDef->SpawnInstance(0, &inParams);
    if (FAILED(hr) || !inParams) {
        Log::Warn(L"SystemHudService: WmiSetBrightness SpawnInstance failed (0x%08X)", static_cast<unsigned>(hr));
        return false;
    }

    VARIANT vTimeout{};
    VariantInit(&vTimeout);
    vTimeout.vt = VT_I4;
    vTimeout.lVal = 0;
    hr = inParams->Put(L"Timeout", 0, &vTimeout, 0);
    VariantClear(&vTimeout);
    if (FAILED(hr)) {
        Log::Warn(L"SystemHudService: WmiSetBrightness Put(Timeout) failed (0x%08X)", static_cast<unsigned>(hr));
        return false;
    }

    VARIANT vLevel{};
    VariantInit(&vLevel);
    vLevel.vt = VT_UI1;
    vLevel.bVal = static_cast<BYTE>(level0To100);
    hr = inParams->Put(L"Brightness", 0, &vLevel, 0);
    VariantClear(&vLevel);
    if (FAILED(hr)) {
        Log::Warn(L"SystemHudService: WmiSetBrightness Put(Brightness) failed (0x%08X)", static_cast<unsigned>(hr));
        return false;
    }

    // Escape backslashes and double quotes inside WMI object path literal;
    // WmiMonitorBrightnessMethods requires double-quoted key strings matching __RELPATH
    // (single quotes fail with WBEM_E_NOT_FOUND / 0x80041002).
    std::wstring escaped;
    escaped.reserve(instanceName.size() + 16);
    for (wchar_t ch : instanceName) {
        if (ch == L'\\' || ch == L'"') {
            escaped.push_back(L'\\');
        }
        escaped.push_back(ch);
    }
    const std::wstring objPath = L"WmiMonitorBrightnessMethods.InstanceName=\"" + escaped + L"\"";

    ComPtr<IWbemClassObject> outParams;
    hr = svc->ExecMethod(
        _bstr_t(objPath.c_str()),
        _bstr_t(L"WmiSetBrightness"),
        0,
        nullptr,
        inParams.Get(),
        &outParams,
        nullptr
    );
    if (FAILED(hr)) {
        Log::Warn(L"SystemHudService: WmiSetBrightness failed (level=%d, hr=0x%08X)",
            level0To100, static_cast<unsigned>(hr));
        return false;
    }
    return true;
}

} // namespace

SystemHudService::~SystemHudService() {
    Stop();
}

void SystemHudService::Start(HWND notifyHwnd, bool mockMode) {
    Stop();
    m_notifyHwnd = notifyHwnd;
    m_mockMode = mockMode;
    m_stop.store(false, std::memory_order_release);

    if (m_mockMode) {
        {
            std::lock_guard<std::mutex> lock(m_snapMutex);
            m_snapshot = {};
            m_snapshot.hasBrightness = true;
            m_lastVolume = 0.62f;
            m_lastMuted = false;
            m_lastBrightness = 0.78f;
            m_hasBrightness = true;
        }
        {
            std::lock_guard<std::mutex> lock(m_devicesMutex);
            m_audioOutputs = {
                AudioOutputDevice{ L"mock-speaker", L"扬声器 (Realtek Audio)", true, AudioDeviceKind::Speaker },
                AudioOutputDevice{ L"mock-airpods", L"AirPods Pro", false, AudioDeviceKind::Bluetooth },
                AudioOutputDevice{ L"mock-monitor", L"Studio Display", false, AudioDeviceKind::Monitor }
            };
        }
        {
            std::lock_guard<std::mutex> lock(m_batteryMutex);
            m_batteryDevices = {
                BatteryDeviceInfo{ L"mock-laptop", L"本机", 100, true, BatteryDeviceKind::Laptop },
                BatteryDeviceInfo{ L"mock-headset", L"ULT WEAR", 50, false, BatteryDeviceKind::Headphones }
            };
        }
        return;
    }

    m_audioWakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_audioThread = std::thread(&SystemHudService::AudioWorkerLoop, this);
    m_brightnessThread = std::thread(&SystemHudService::BrightnessWorkerLoop, this);
}

void SystemHudService::Stop() {
    m_stop.store(true, std::memory_order_release);
    if (m_audioWakeEvent) {
        SetEvent(m_audioWakeEvent);
    }
    m_brightCmdCv.notify_all();

    if (m_audioThread.joinable()) {
        m_audioThread.join();
    }
    if (m_brightnessThread.joinable()) {
        m_brightnessThread.join();
    }
    if (m_audioWakeEvent) {
        CloseHandle(m_audioWakeEvent);
        m_audioWakeEvent = nullptr;
    }
    m_notifyHwnd = nullptr;
}

HudSnapshot SystemHudService::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(m_snapMutex);
    return m_snapshot;
}

std::vector<AudioOutputDevice> SystemHudService::GetAudioOutputs() const {
    std::lock_guard<std::mutex> lock(m_devicesMutex);
    return m_audioOutputs;
}

std::vector<BatteryDeviceInfo> SystemHudService::GetBatteryDevices() const {
    std::lock_guard<std::mutex> lock(m_batteryMutex);
    return m_batteryDevices;
}

void SystemHudService::RefreshBatteryDevices() {
    if (m_mockMode) {
        if (m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_BATTERY, 0, 0);
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_audioCmdMutex);
        m_pendingBatteryRefresh = true;
    }
    if (m_audioWakeEvent) {
        SetEvent(m_audioWakeEvent);
    }
}

void SystemHudService::RefreshAudioOutputs() {
    if (m_mockMode) {
        if (m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_AUDIO_DEVICES, 0, 0);
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_audioCmdMutex);
        m_pendingDeviceListRefresh = true;
    }
    if (m_audioWakeEvent) {
        SetEvent(m_audioWakeEvent);
    }
}

void SystemHudService::SetDefaultAudioOutput(const std::wstring& deviceId) {
    if (deviceId.empty()) {
        return;
    }
    if (m_mockMode) {
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(m_devicesMutex);
            for (auto& d : m_audioOutputs) {
                const bool want = (d.id == deviceId);
                if (d.isDefault != want) {
                    d.isDefault = want;
                    changed = true;
                }
            }
        }
        if (changed && m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_AUDIO_DEVICES, 0, 0);
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_audioCmdMutex);
        m_pendingSetDefaultDevice = true;
        m_pendingDefaultDeviceId = deviceId;
    }
    if (m_audioWakeEvent) {
        SetEvent(m_audioWakeEvent);
    }
}

void SystemHudService::PublishEvent(HudKind kind, float value, bool muted, bool notifyUi, bool isExternal) {
    value = std::clamp(value, 0.0f, 1.0f);
    {
        std::lock_guard<std::mutex> lock(m_snapMutex);
        int edgePulse = 0;
        bool muteChanged = false;
        if (kind == HudKind::Volume) {
            muteChanged = (muted != m_lastMuted);
            if (isExternal && !muteChanged && std::fabs(value - m_lastVolume) < 0.002f) {
                if (value >= 0.995f) edgePulse = 1;
                else if (value <= 0.005f) edgePulse = -1;
            }
            m_lastVolume = value;
            m_lastMuted = muted;
            m_hasInitialVolume = true;
        } else if (kind == HudKind::Brightness) {
            if (isExternal && std::fabs(value - m_lastBrightness) < 0.002f) {
                if (value >= 0.995f) edgePulse = 1;
                else if (value <= 0.005f) edgePulse = -1;
            }
            m_lastBrightness = value;
            m_hasBrightness = true;
        }

        if (notifyUi) {
            m_snapshot.kind = kind;
            m_snapshot.value = value;
            m_snapshot.muted = (kind == HudKind::Volume) ? muted : false;
            m_snapshot.hasBrightness = m_hasBrightness;
            m_snapshot.edgePulse = edgePulse;
            m_snapshot.muteChanged = muteChanged;
            m_snapshot.tickMs = GetTickCount64();
            ++m_snapshot.version;
        } else {
            m_snapshot.hasBrightness = m_hasBrightness;
        }
    }

    if (notifyUi && m_notifyHwnd) {
        PostMessageW(m_notifyHwnd, WM_APP_HUD, 0, 0);
    }
}

void SystemHudService::SetVolume(float scalar) {
    scalar = std::clamp(scalar, 0.0f, 1.0f);
    if (m_mockMode) {
        PublishEvent(HudKind::Volume, scalar, scalar <= 0.001f ? m_lastMuted : false, true, false);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_audioCmdMutex);
        m_pendingVolSet = true;
        m_pendingVolVal = scalar;
    }
    if (m_audioWakeEvent) {
        SetEvent(m_audioWakeEvent);
    }
}

void SystemHudService::AdjustVolume(float delta) {
    float cur = 0.5f;
    {
        std::lock_guard<std::mutex> lock(m_snapMutex);
        cur = m_lastVolume;
    }
    SetVolume(cur + delta);
}

void SystemHudService::ToggleMute() {
    if (m_mockMode) {
        PublishEvent(HudKind::Volume, m_lastVolume, !m_lastMuted, true, false);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_audioCmdMutex);
        m_pendingMuteToggle = true;
    }
    if (m_audioWakeEvent) {
        SetEvent(m_audioWakeEvent);
    }
}

void SystemHudService::SetBrightness(float scalar) {
    scalar = std::clamp(scalar, 0.0f, 1.0f);
    if (m_mockMode) {
        PublishEvent(HudKind::Brightness, scalar, false, true, false);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_brightCmdMutex);
        m_pendingBrightSet = true;
        m_pendingBrightVal = scalar;
    }
    m_brightCmdCv.notify_all();
}

void SystemHudService::AdjustBrightness(float delta) {
    float cur = 0.7f;
    {
        std::lock_guard<std::mutex> lock(m_snapMutex);
        cur = m_lastBrightness;
    }
    SetBrightness(cur + delta);
}

void SystemHudService::AudioWorkerLoop() {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInit = SUCCEEDED(hrCo);

    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(
            __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(enumerator.GetAddressOf())
        )) || !enumerator) {
            Log::Warn(L"SystemHudService: failed to create MMDeviceEnumerator");
            if (comInit) CoUninitialize();
            return;
        }

        ComPtr<DeviceNotificationClient> devClient;
        devClient.Attach(new DeviceNotificationClient([this](bool defaultChanged) {
            {
                std::lock_guard<std::mutex> lock(m_audioCmdMutex);
                if (defaultChanged) {
                    m_pendingDeviceRebind = true;
                }
                m_pendingDeviceListRefresh = true;
            }
            if (m_audioWakeEvent) {
                SetEvent(m_audioWakeEvent);
            }
        }));
        enumerator->RegisterEndpointNotificationCallback(devClient.Get());

        auto refreshAudioOutputList = [&](bool forceNotify) {
            std::wstring defaultId;
            {
                ComPtr<IMMDevice> defDev;
                if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
                    LPWSTR rawId = nullptr;
                    if (SUCCEEDED(defDev->GetId(&rawId)) && rawId) {
                        defaultId = rawId;
                        CoTaskMemFree(rawId);
                    }
                }
            }

            std::vector<AudioOutputDevice> list;
            ComPtr<IMMDeviceCollection> collection;
            if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) && collection) {
                UINT count = 0;
                collection->GetCount(&count);
                list.reserve(count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<IMMDevice> dev;
                    if (FAILED(collection->Item(i, &dev)) || !dev) {
                        continue;
                    }
                    AudioOutputDevice item{};
                    LPWSTR rawId = nullptr;
                    if (SUCCEEDED(dev->GetId(&rawId)) && rawId) {
                        item.id = rawId;
                        CoTaskMemFree(rawId);
                    }
                    if (item.id.empty()) {
                        continue;
                    }
                    item.isDefault = (!defaultId.empty() && _wcsicmp(item.id.c_str(), defaultId.c_str()) == 0);

                    DWORD formFactor = UnknownFormFactor;
                    ComPtr<IPropertyStore> props;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
                        PROPVARIANT varName{};
                        PropVariantInit(&varName);
                        if (SUCCEEDED(props->GetValue(kPkeyDeviceFriendlyName, &varName)) &&
                            varName.vt == VT_LPWSTR && varName.pwszVal) {
                            item.name = varName.pwszVal;
                        }
                        PropVariantClear(&varName);

                        PROPVARIANT varForm{};
                        PropVariantInit(&varForm);
                        if (SUCCEEDED(props->GetValue(kPkeyAudioEndpointFormFactor, &varForm))) {
                            if (varForm.vt == VT_UI4) formFactor = varForm.ulVal;
                            else if (varForm.vt == VT_I4) formFactor = static_cast<DWORD>(varForm.lVal);
                        }
                        PropVariantClear(&varForm);
                    }
                    if (item.name.empty()) {
                        item.name = L"音频输出设备";
                    }
                    item.kind = ClassifyAudioDevice(item.name, formFactor);
                    list.push_back(std::move(item));
                }
            }

            std::stable_sort(list.begin(), list.end(), [](const AudioOutputDevice& a, const AudioOutputDevice& b) {
                if (a.isDefault != b.isDefault) return a.isDefault > b.isDefault;
                return false;
            });

            bool changed = false;
            {
                std::lock_guard<std::mutex> lock(m_devicesMutex);
                changed = !AudioDeviceListsEqual(m_audioOutputs, list);
                if (changed) {
                    m_audioOutputs = std::move(list);
                }
            }
            if ((changed || forceNotify) && m_notifyHwnd) {
                PostMessageW(m_notifyHwnd, WM_APP_AUDIO_DEVICES, 0, 0);
            }
        };

        ComPtr<IAudioEndpointVolume> endpointVol;
        ComPtr<VolumeCallback> volCb;
        volCb.Attach(new VolumeCallback([this](float vol, bool muted, bool isSelf) {
            if (m_stop.load(std::memory_order_acquire)) {
                return;
            }
            PublishEvent(HudKind::Volume, vol, muted, !isSelf, !isSelf);
        }));

        auto bindDefaultEndpoint = [&](bool initialSilent) {
            if (endpointVol) {
                endpointVol->UnregisterControlChangeNotify(volCb.Get());
                endpointVol.Reset();
            }
            ComPtr<IMMDevice> device;
            if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) && device) {
                if (SUCCEEDED(device->Activate(
                    __uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                    reinterpret_cast<void**>(endpointVol.GetAddressOf())
                )) && endpointVol) {
                    float vol = 0.5f;
                    BOOL muted = FALSE;
                    endpointVol->GetMasterVolumeLevelScalar(&vol);
                    endpointVol->GetMute(&muted);
                    PublishEvent(HudKind::Volume, vol, muted != FALSE, !initialSilent, false);
                    endpointVol->RegisterControlChangeNotify(volCb.Get());
                }
            }
        };

        auto refreshBatteryDevices = [&](bool logCount) {
            std::vector<BatteryDeviceInfo> list = QueryBatteryDevicesNative();
            bool changed = false;
            size_t count = list.size();
            {
                std::lock_guard<std::mutex> lock(m_batteryMutex);
                changed = !BatteryListsEqual(m_batteryDevices, list);
                if (changed) {
                    m_batteryDevices = std::move(list);
                }
                count = m_batteryDevices.size();
            }
            if (logCount) {
                Log::Info(L"SystemHudService: battery devices=%zu", count);
            }
            if (changed && m_notifyHwnd) {
                PostMessageW(m_notifyHwnd, WM_APP_BATTERY, 0, 0);
            }
        };

        bindDefaultEndpoint(true);
        refreshAudioOutputList(false);
        refreshBatteryDevices(true);
        uint64_t lastBatteryScanMs = GetTickCount64();
        Log::Info(L"SystemHudService: Core Audio listener active (endpoint=%d)", endpointVol ? 1 : 0);

        while (!m_stop.load(std::memory_order_acquire)) {
            if (m_audioWakeEvent) {
                WaitForSingleObject(m_audioWakeEvent, 1000);
            } else {
                Sleep(100);
            }
            if (m_stop.load(std::memory_order_acquire)) {
                break;
            }

            bool doRebind = false;
            bool doRefreshList = false;
            bool doBatteryRefresh = false;
            bool doSetDefault = false;
            std::wstring targetDeviceId;
            bool doVolSet = false;
            float volVal = 0.0f;
            bool doMuteToggle = false;
            {
                std::lock_guard<std::mutex> lock(m_audioCmdMutex);
                doRebind = m_pendingDeviceRebind;
                m_pendingDeviceRebind = false;
                doRefreshList = m_pendingDeviceListRefresh;
                m_pendingDeviceListRefresh = false;
                doBatteryRefresh = m_pendingBatteryRefresh;
                m_pendingBatteryRefresh = false;
                doSetDefault = m_pendingSetDefaultDevice;
                if (doSetDefault) {
                    targetDeviceId = std::move(m_pendingDefaultDeviceId);
                    m_pendingDefaultDeviceId.clear();
                    m_pendingSetDefaultDevice = false;
                }
                doVolSet = m_pendingVolSet;
                volVal = m_pendingVolVal;
                m_pendingVolSet = false;
                doMuteToggle = m_pendingMuteToggle;
                m_pendingMuteToggle = false;
            }

            if (doSetDefault && !targetDeviceId.empty()) {
                ComPtr<IPolicyConfig> policy;
                if (SUCCEEDED(CoCreateInstance(
                    kClsidPolicyConfigClient, nullptr, CLSCTX_ALL,
                    __uuidof(IPolicyConfig), reinterpret_cast<void**>(policy.GetAddressOf())
                )) && policy) {
                    const HRESULT hrC = policy->SetDefaultEndpoint(targetDeviceId.c_str(), eConsole);
                    policy->SetDefaultEndpoint(targetDeviceId.c_str(), eMultimedia);
                    policy->SetDefaultEndpoint(targetDeviceId.c_str(), eCommunications);
                    if (FAILED(hrC)) {
                        Log::Warn(L"SystemHudService: SetDefaultEndpoint failed (0x%08X)", static_cast<unsigned>(hrC));
                    }
                } else {
                    Log::Warn(L"SystemHudService: failed to create IPolicyConfig client");
                }
                doRebind = true;
                doRefreshList = true;
            }

            if (doRebind) {
                bindDefaultEndpoint(true);
            }
            if (doRefreshList) {
                refreshAudioOutputList(false);
            }
            const uint64_t nowMs = GetTickCount64();
            if (doBatteryRefresh || (nowMs - lastBatteryScanMs) >= 45000) {
                lastBatteryScanMs = nowMs;
                refreshBatteryDevices(false);
            }

            if (endpointVol) {
                if (doVolSet) {
                    BOOL wasMuted = FALSE;
                    endpointVol->GetMute(&wasMuted);
                    if (wasMuted && volVal > 0.002f) {
                        endpointVol->SetMute(FALSE, &kYLandAudioContext);
                    }
                    endpointVol->SetMasterVolumeLevelScalar(volVal, &kYLandAudioContext);
                    BOOL nowMuted = FALSE;
                    endpointVol->GetMute(&nowMuted);
                    PublishEvent(HudKind::Volume, volVal, nowMuted != FALSE, true, false);
                }
                if (doMuteToggle) {
                    BOOL wasMuted = FALSE;
                    endpointVol->GetMute(&wasMuted);
                    const BOOL nextMuted = wasMuted ? FALSE : TRUE;
                    endpointVol->SetMute(nextMuted, &kYLandAudioContext);
                    float curVol = 0.5f;
                    endpointVol->GetMasterVolumeLevelScalar(&curVol);
                    PublishEvent(HudKind::Volume, curVol, nextMuted != FALSE, true, false);
                }
            }
        }

        if (endpointVol) {
            endpointVol->UnregisterControlChangeNotify(volCb.Get());
            endpointVol.Reset();
        }
        enumerator->UnregisterEndpointNotificationCallback(devClient.Get());
    }

    if (comInit) {
        CoUninitialize();
    }
}

void SystemHudService::BrightnessWorkerLoop() {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInit = SUCCEEDED(hrCo);

    {
        ComPtr<IWbemLocator> locator;
        ComPtr<IWbemServices> services;
        if (SUCCEEDED(CoCreateInstance(
            CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
            IID_IWbemLocator, reinterpret_cast<void**>(locator.GetAddressOf())
        )) && locator) {
            if (SUCCEEDED(locator->ConnectServer(
                _bstr_t(L"ROOT\\WMI"),
                nullptr, nullptr, nullptr, 0, nullptr, nullptr,
                &services
            )) && services) {
                ApplyWmiProxyBlanket(services.Get());
            }
        }

        float initBright = 0.7f;
        std::wstring instanceName;
        const bool hasWmi = services && QueryInitialWmiBrightness(services.Get(), initBright, instanceName);
        if (!hasWmi) {
            Log::Info(L"SystemHudService: WMI brightness unavailable (external/desktop display)");
            if (comInit) CoUninitialize();
            return;
        }

        PublishEvent(HudKind::Brightness, initBright, false, false, false);
        Log::Info(L"SystemHudService: WMI brightness listener active (initial=%d%%)",
            static_cast<int>(std::lround(initBright * 100.0f)));

        std::mutex echoMutex;
        uint64_t lastSelfWriteMs = 0;
        int lastWrittenLevel = -1;

        ComPtr<BrightnessSink> sink;
        sink.Attach(new BrightnessSink(&m_stop, [&](int val) {
            bool isEcho = false;
            {
                std::lock_guard<std::mutex> lock(echoMutex);
                const uint64_t nowMs = GetTickCount64();
                isEcho = (val == lastWrittenLevel && (nowMs - lastSelfWriteMs) < 350);
                if (!isEcho) {
                    lastWrittenLevel = val;
                }
            }
            if (!isEcho) {
                PublishEvent(HudKind::Brightness, static_cast<float>(val) / 100.0f, false, true, true);
            }
        }));

        const HRESULT hrSub = services->ExecNotificationQueryAsync(
            _bstr_t(L"WQL"),
            _bstr_t(L"SELECT * FROM WmiMonitorBrightnessEvent"),
            WBEM_FLAG_SEND_STATUS,
            nullptr,
            sink.Get()
        );
        const bool subscribed = SUCCEEDED(hrSub);
        if (!subscribed) {
            Log::Warn(L"SystemHudService: WmiMonitorBrightnessEvent async subscribe failed (0x%08X)", static_cast<unsigned>(hrSub));
        }

        // Pure zero-CPU idle wait; coalesces fast slider drags (~28ms) so slow WMI drivers never lag
        uint64_t lastWmiWriteTickMs = 0;
        constexpr uint64_t kWmiCoalesceMs = 28;
        while (!m_stop.load(std::memory_order_acquire)) {
            bool doWrite = false;
            float targetVal = 0.7f;
            {
                std::unique_lock<std::mutex> lock(m_brightCmdMutex);
                m_brightCmdCv.wait(lock, [this]() {
                    return m_stop.load(std::memory_order_acquire) || m_pendingBrightSet;
                });
                if (m_stop.load(std::memory_order_acquire)) {
                    break;
                }

                const uint64_t nowMs = GetTickCount64();
                const uint64_t elapsed = nowMs - lastWmiWriteTickMs;
                if (elapsed < kWmiCoalesceMs) {
                    m_brightCmdCv.wait_for(
                        lock,
                        std::chrono::milliseconds(kWmiCoalesceMs - elapsed),
                        [this]() { return m_stop.load(std::memory_order_acquire); }
                    );
                    if (m_stop.load(std::memory_order_acquire)) {
                        break;
                    }
                }

                if (m_pendingBrightSet) {
                    doWrite = true;
                    targetVal = m_pendingBrightVal;
                    m_pendingBrightSet = false;
                }
            }

            if (doWrite) {
                const int level = std::clamp(static_cast<int>(std::lround(targetVal * 100.0f)), 0, 100);
                bool changed = false;
                int prevWrittenLevel = -1;
                {
                    std::lock_guard<std::mutex> lock(echoMutex);
                    changed = (level != lastWrittenLevel);
                    if (changed) {
                        prevWrittenLevel = lastWrittenLevel;
                        lastWrittenLevel = level;
                        lastSelfWriteMs = GetTickCount64();
                    }
                }
                bool ok = true;
                if (changed) {
                    ok = WriteWmiBrightness(services.Get(), instanceName, level);
                    if (!ok) {
                        std::lock_guard<std::mutex> lock(echoMutex);
                        if (lastWrittenLevel == level) {
                            lastWrittenLevel = prevWrittenLevel;
                        }
                    }
                    lastWmiWriteTickMs = GetTickCount64();
                }
                if (ok) {
                    PublishEvent(HudKind::Brightness, static_cast<float>(level) / 100.0f, false, true, false);
                }
            }
        }

        if (sink) {
            sink->Invalidate();
        }
        if (subscribed && services && sink) {
            services->CancelAsyncCall(sink.Get());
        }
    }

    if (comInit) {
        CoUninitialize();
    }
}

} // namespace yland
