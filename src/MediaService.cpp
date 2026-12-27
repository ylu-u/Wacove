#include "MediaService.h"
#include "Log.h"
#include "NotchWindow.h"
#include "Version.h"

#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <unknwn.h>
#include <wincodec.h>
#include <winhttp.h>
#include <winver.h>
#include <wrl/client.h>

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <unordered_map>

namespace yland {

namespace {

using namespace winrt::Windows::Media::Control;
using namespace winrt::Windows::Storage::Streams;

int64_t QueryQpcNow() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

int64_t QueryQpcFreq() {
    static const int64_t freq = []() {
        LARGE_INTEGER li{};
        QueryPerformanceFrequency(&li);
        return li.QuadPart > 0 ? li.QuadPart : 1;
    }();
    return freq;
}

std::wstring ToLower(std::wstring s) {
    for (auto& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

std::wstring CanonicalMediaAppKey(const std::wstring& aumid) {
    if (aumid.empty()) {
        return L"system_media";
    }
    std::wstring key = ToLower(aumid);
    while (!key.empty() && std::iswspace(key.front())) key.erase(key.begin());
    while (!key.empty() && std::iswspace(key.back())) key.pop_back();
    if (key.empty()) {
        return L"system_media";
    }

    // Normalize Win32 .exe paths, MSIX/Store AUMIDs, and multi-profile Chromium AUMIDs into one canonical family key
    if (key.find(L"cloudmusic") != std::wstring::npos) return L"cloudmusic";
    if (key.find(L"qqmusic") != std::wstring::npos) return L"qqmusic";
    if (key.find(L"kugou") != std::wstring::npos) return L"kugou";
    if (key.find(L"kuwo") != std::wstring::npos) return L"kuwo";
    if (key.find(L"applemusic") != std::wstring::npos || key.find(L"appleinc.applemusic") != std::wstring::npos) return L"applemusic";
    if (key.find(L"itunes") != std::wstring::npos) return L"itunes";
    if (key.find(L"spotify") != std::wstring::npos) return L"spotify";
    if (key.find(L"zunemusic") != std::wstring::npos) return L"zunemusic";
    if (key.find(L"douyin") != std::wstring::npos) return L"douyin";
    if (key.find(L"bilibili") != std::wstring::npos || key.find(L"bililive") != std::wstring::npos) return L"bilibili";
    if (key.find(L"msedge") != std::wstring::npos || key.find(L"microsoftedge") != std::wstring::npos) return L"msedge";
    if (key.find(L"chrome") != std::wstring::npos) return L"chrome";
    if (key.find(L"firefox") != std::wstring::npos || key.find(L"308046b0af4a39cb") != std::wstring::npos) return L"firefox";
    if (key.find(L"brave") != std::wstring::npos) return L"brave";
    if (key.find(L"potplayer") != std::wstring::npos) return L"potplayer";
    if (key.find(L"foobar2000") != std::wstring::npos) return L"foobar2000";
    if (key.find(L"videolan.vlc") != std::wstring::npos || key == L"vlc" ||
        (key.size() >= 8 && (key.substr(key.size() - 8) == L"\\vlc.exe" || key.substr(key.size() - 8) == L"/vlc.exe"))) {
        return L"vlc";
    }
    if (key.find(L"musicbee") != std::wstring::npos) return L"musicbee";
    if (key.find(L"aimp") != std::wstring::npos) return L"aimp";
    if (key.find(L"lx-music") != std::wstring::npos || key.find(L"lxmusic") != std::wstring::npos) return L"lx-music";
    if (key.find(L"yesplaymusic") != std::wstring::npos) return L"yesplaymusic";
    if (key.find(L"cider") != std::wstring::npos) return L"cider";
    if (key.find(L"weixin") != std::wstring::npos || key.find(L"wechat") != std::wstring::npos) return L"wechat";

    const size_t bang = key.find(L'!');
    const bool hadBang = (bang != std::wstring::npos);
    if (hadBang && bang > 0) {
        key.resize(bang);
    }
    const size_t slash = key.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        key = key.substr(slash + 1);
    }
    if (hadBang) {
        const size_t under = key.rfind(L'_');
        if (under != std::wstring::npos && under > 0) {
            key.resize(under);
        }
    }
    if (key.size() > 4 && key.substr(key.size() - 4) == L".exe") {
        key.resize(key.size() - 4);
    }
    while (!key.empty() && std::iswspace(key.front())) key.erase(key.begin());
    while (!key.empty() && std::iswspace(key.back())) key.pop_back();
    return key.empty() ? L"system_media" : key;
}

std::wstring MapKnownBrandName(const std::wstring& lowAumid) {
    if (lowAumid.find(L"cloudmusic") != std::wstring::npos) return L"网易云音乐";
    if (lowAumid.find(L"qqmusic") != std::wstring::npos) return L"QQ音乐";
    if (lowAumid.find(L"kugou") != std::wstring::npos) return L"酷狗音乐";
    if (lowAumid.find(L"kuwo") != std::wstring::npos) return L"酷我音乐";
    if (lowAumid.find(L"applemusic") != std::wstring::npos || lowAumid.find(L"appleinc.applemusic") != std::wstring::npos) return L"Apple Music";
    if (lowAumid.find(L"itunes") != std::wstring::npos) return L"iTunes";
    if (lowAumid.find(L"spotify") != std::wstring::npos) return L"Spotify";
    if (lowAumid.find(L"zunemusic") != std::wstring::npos) return L"媒体播放器";
    if (lowAumid.find(L"douyin") != std::wstring::npos) return L"抖音";
    if (lowAumid.find(L"bilibili") != std::wstring::npos || lowAumid.find(L"bililive") != std::wstring::npos) return L"哔哩哔哩";
    if (lowAumid.find(L"msedge") != std::wstring::npos || lowAumid.find(L"microsoftedge") != std::wstring::npos) return L"Microsoft Edge";
    if (lowAumid.find(L"chrome") != std::wstring::npos) return L"Google Chrome";
    if (lowAumid.find(L"firefox") != std::wstring::npos || lowAumid.find(L"308046b0af4a39cb") != std::wstring::npos) return L"Firefox";
    if (lowAumid.find(L"brave") != std::wstring::npos) return L"Brave";
    if (lowAumid.find(L"potplayer") != std::wstring::npos) return L"PotPlayer";
    if (lowAumid.find(L"foobar2000") != std::wstring::npos) return L"foobar2000";
    if (lowAumid == L"vlc" || lowAumid.find(L"videolan.vlc") != std::wstring::npos) return L"VLC";
    if (lowAumid.find(L"musicbee") != std::wstring::npos) return L"MusicBee";
    if (lowAumid.find(L"aimp") != std::wstring::npos) return L"AIMP";
    if (lowAumid.find(L"lx-music") != std::wstring::npos || lowAumid.find(L"lxmusic") != std::wstring::npos) return L"洛雪音乐";
    if (lowAumid.find(L"yesplaymusic") != std::wstring::npos) return L"YesPlayMusic";
    if (lowAumid.find(L"cider") != std::wstring::npos) return L"Cider";
    if (lowAumid.find(L"wechat") != std::wstring::npos || lowAumid.find(L"weixin") != std::wstring::npos) return L"微信";
    return {};
}

std::wstring MapAppName(const std::wstring& aumid) {
    if (aumid.empty()) {
        return L"系统媒体";
    }
    const std::wstring low = ToLower(aumid);
    const std::wstring known = MapKnownBrandName(low);
    if (!known.empty()) {
        return known;
    }

    // Extract filename portion of AUMID
    std::wstring name = aumid;
    size_t bang = name.find(L'!');
    if (bang != std::wstring::npos && bang > 0) {
        name = name.substr(0, bang);
    }
    size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        name = name.substr(slash + 1);
    }
    size_t under = name.find(L'_');
    if (under != std::wstring::npos && under > 0) {
        name = name.substr(0, under);
    }
    std::wstring lowName = ToLower(name);
    if (lowName.size() > 4 && lowName.substr(lowName.size() - 4) == L".exe") {
        name.resize(name.size() - 4);
    }
    return name.empty() ? L"系统媒体" : name;
}

bool ExtractHbitmapToPbgra(
    HBITMAP hbm,
    std::shared_ptr<std::vector<uint8_t>>& outPixels,
    uint32_t& outW,
    uint32_t& outH
) {
    if (!hbm) return false;
    BITMAP bm{};
    if (GetObjectW(hbm, sizeof(bm), &bm) != sizeof(bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return false;
    }
    const uint32_t w = static_cast<uint32_t>(bm.bmWidth);
    const uint32_t h = static_cast<uint32_t>(bm.bmHeight);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(w);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(h);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w) * h * 4u);
    HDC hdc = GetDC(nullptr);
    const int rows = hdc ? GetDIBits(hdc, hbm, 0, h, pixels->data(), &bmi, DIB_RGB_COLORS) : 0;
    if (hdc) ReleaseDC(nullptr, hdc);
    if (rows <= 0) return false;

    const size_t count = static_cast<size_t>(w) * h;
    bool anyAlpha = false;
    for (size_t i = 0; i < count; ++i) {
        if ((*pixels)[i * 4u + 3u] > 0) {
            anyAlpha = true;
            break;
        }
    }
    if (anyAlpha) {
        for (size_t i = 0; i < count; ++i) {
            uint8_t* p = pixels->data() + i * 4u;
            const uint32_t a = p[3];
            if (a < 255u) {
                p[0] = static_cast<uint8_t>((static_cast<uint32_t>(p[0]) * a + 127u) / 255u);
                p[1] = static_cast<uint8_t>((static_cast<uint32_t>(p[1]) * a + 127u) / 255u);
                p[2] = static_cast<uint8_t>((static_cast<uint32_t>(p[2]) * a + 127u) / 255u);
            }
        }
    } else {
        bool anyRgb = false;
        for (size_t i = 0; i < count; ++i) {
            const uint8_t* p = pixels->data() + i * 4u;
            if (p[0] | p[1] | p[2]) { anyRgb = true; break; }
        }
        if (!anyRgb) return false;
        for (size_t i = 0; i < count; ++i) {
            (*pixels)[i * 4u + 3u] = 255;
        }
    }
    outPixels = std::move(pixels);
    outW = w;
    outH = h;
    return true;
}

std::wstring FindRunningProcessPathByStem(const std::wstring& lowStem) {
    if (lowStem.empty()) return {};
    const std::wstring targetExe = lowStem + L".exe";
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return {};

    auto queryExePath = [](DWORD pid) -> std::wstring {
        std::wstring path;
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (hProc) {
            wchar_t fullPath[MAX_PATH * 2]{};
            DWORD sz = static_cast<DWORD>(std::size(fullPath));
            if (QueryFullProcessImageNameW(hProc, 0, fullPath, &sz) && sz > 0) {
                path.assign(fullPath, sz);
            }
            CloseHandle(hProc);
        }
        return path;
    };

    std::wstring exactResult;
    DWORD prefixPid = 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            const std::wstring exeName = ToLower(pe.szExeFile);
            if (exeName == targetExe || exeName == lowStem) {
                exactResult = queryExePath(pe.th32ProcessID);
                if (!exactResult.empty()) break;
            } else if (prefixPid == 0 && exeName.rfind(lowStem, 0) == 0) {
                prefixPid = pe.th32ProcessID;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    if (!exactResult.empty()) {
        return exactResult;
    }
    return (prefixPid != 0) ? queryExePath(prefixPid) : std::wstring{};
}

std::wstring QueryExeFileDescription(const std::wstring& exePath) {
    if (exePath.empty()) return {};
    DWORD dummy = 0;
    const DWORD verSize = GetFileVersionInfoSizeW(exePath.c_str(), &dummy);
    if (verSize == 0 || verSize > 256 * 1024) return {};

    std::vector<uint8_t> verBuf(verSize);
    if (!GetFileVersionInfoW(exePath.c_str(), 0, verSize, verBuf.data())) return {};

    struct LangCodePage { WORD lang; WORD cp; };
    LangCodePage* trans = nullptr;
    UINT transBytes = 0;
    if (!VerQueryValueW(verBuf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<LPVOID*>(&trans), &transBytes) ||
        !trans || transBytes < sizeof(LangCodePage)) {
        return {};
    }

    wchar_t subBlock[96]{};
    _snwprintf_s(subBlock, _TRUNCATE, L"\\StringFileInfo\\%04x%04x\\FileDescription", trans[0].lang, trans[0].cp);
    wchar_t* desc = nullptr;
    UINT descChars = 0;
    if (VerQueryValueW(verBuf.data(), subBlock, reinterpret_cast<LPVOID*>(&desc), &descChars) &&
        desc && descChars > 1) {
        std::wstring s(desc);
        while (!s.empty() && std::iswspace(s.back())) s.pop_back();
        return s;
    }
    return {};
}

struct CachedAppIdentity {
    std::wstring displayName;
    std::shared_ptr<std::vector<uint8_t>> iconPixels;
    uint32_t iconW = 0;
    uint32_t iconH = 0;
    bool triedWhileRunning = false;
};

template <typename TAsync>
bool AwaitBoolOp(TAsync op, int timeoutMs = 1200) {
    try {
        if (!op) return false;
        if (op.wait_for(std::chrono::milliseconds(timeoutMs)) == winrt::Windows::Foundation::AsyncStatus::Completed) {
            return op.GetResults();
        }
        op.Cancel();
    } catch (...) {
    }
    return false;
}

CachedAppIdentity ResolveMediaAppIdentity(IWICImagingFactory* wic, const std::wstring& rawAumid, const std::wstring& appKey) {
    CachedAppIdentity out{};
    const std::wstring knownBrand = MapKnownBrandName(ToLower(rawAumid));
    if (!knownBrand.empty()) {
        out.displayName = knownBrand;
    }

    // 1. Try shell:AppsFolder\<AUMID> for official localized display name + crisp square app icon (in-memory only)
    if (!rawAumid.empty()) {
        const std::wstring parsing = L"shell:AppsFolder\\" + rawAumid;
        Microsoft::WRL::ComPtr<IShellItem> shellItem;
        if (SUCCEEDED(SHCreateItemFromParsingName(parsing.c_str(), nullptr, IID_PPV_ARGS(&shellItem))) && shellItem) {
            if (out.displayName.empty()) {
                PWSTR pszName = nullptr;
                if (SUCCEEDED(shellItem->GetDisplayName(SIGDN_NORMALDISPLAY, &pszName)) && pszName) {
                    std::wstring nm(pszName);
                    CoTaskMemFree(pszName);
                    const std::wstring lowNm = ToLower(nm);
                    if (!nm.empty() && !(lowNm.size() > 4 && lowNm.substr(lowNm.size() - 4) == L".exe")) {
                        out.displayName = std::move(nm);
                    }
                }
            }
            Microsoft::WRL::ComPtr<IShellItemImageFactory> imgFac;
            if (SUCCEEDED(shellItem.As(&imgFac)) && imgFac) {
                HBITMAP hbm = nullptr;
                const SIZE sz{ 64, 64 };
                if (FAILED(imgFac->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm)) || !hbm) {
                    imgFac->GetImage(sz, SIIGBF_BIGGERSIZEOK, &hbm);
                }
                if (hbm) {
                    ExtractHbitmapToPbgra(hbm, out.iconPixels, out.iconW, out.iconH);
                    DeleteObject(hbm);
                }
            }
        }
    }

    // 2. Fallback for Win32 desktop / Electron / portable .exe apps (e.g. douyin.exe, cloudmusic.exe)
    if (!out.iconPixels || out.displayName.empty()) {
        std::wstring exePath;
        if (!rawAumid.empty() && GetFileAttributesW(rawAumid.c_str()) != INVALID_FILE_ATTRIBUTES) {
            exePath = rawAumid;
        } else {
            exePath = FindRunningProcessPathByStem(appKey);
        }

        if (!exePath.empty()) {
            if (out.displayName.empty()) {
                out.displayName = QueryExeFileDescription(exePath);
            }
            if (!out.iconPixels && wic) {
                SHFILEINFOW sfi{};
                if (SHGetFileInfoW(exePath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
                    Microsoft::WRL::ComPtr<IWICBitmap> wicBmp;
                    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
                    if (SUCCEEDED(wic->CreateBitmapFromHICON(sfi.hIcon, &wicBmp)) && wicBmp &&
                        SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv &&
                        SUCCEEDED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA,
                                                   WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                        UINT w = 0, h = 0;
                        if (SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0) {
                            auto px = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w) * h * 4u);
                            if (SUCCEEDED(conv->CopyPixels(nullptr, w * 4u, static_cast<UINT>(px->size()), px->data()))) {
                                out.iconPixels = std::move(px);
                                out.iconW = w;
                                out.iconH = h;
                            }
                        }
                    }
                    DestroyIcon(sfi.hIcon);
                }
            }
        }
    }

    if (out.displayName.empty()) {
        out.displayName = MapAppName(rawAumid);
    }
    return out;
}

void RgbToHsl(float r, float g, float b, float& h, float& s, float& l) {
    float maxC = std::max({ r, g, b });
    float minC = std::min({ r, g, b });
    l = (maxC + minC) * 0.5f;
    float d = maxC - minC;
    if (d < 1e-5f) {
        h = 0.0f;
        s = 0.0f;
        return;
    }
    s = (l > 0.5f) ? d / (2.0f - maxC - minC) : d / (maxC + minC);
    if (maxC == r) {
        h = (g - b) / d + (g < b ? 6.0f : 0.0f);
    } else if (maxC == g) {
        h = (b - r) / d + 2.0f;
    } else {
        h = (r - g) / d + 4.0f;
    }
    h /= 6.0f;
}

float HueToRgb(float p, float q, float t) {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 1.0f / 2.0f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}

D2D1_COLOR_F HslToRgb(float h, float s, float l) {
    if (s < 1e-5f) {
        return D2D1::ColorF(l, l, l, 1.0f);
    }
    float q = (l < 0.5f) ? (l * (1.0f + s)) : (l + s - l * s);
    float p = 2.0f * l - q;
    return D2D1::ColorF(
        HueToRgb(p, q, h + 1.0f / 3.0f),
        HueToRgb(p, q, h),
        HueToRgb(p, q, h - 1.0f / 3.0f),
        1.0f
    );
}

float Smoothstep01(float e0, float e1, float x) {
    const float u = std::clamp((x - e0) / std::max(e1 - e0, 1e-5f), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

float LerpF(float a, float b, float t) {
    return a + (b - a) * t;
}

bool ExtractAccentColor(const uint8_t* pbgra, uint32_t w, uint32_t h, D2D1_COLOR_F& out) {
    out = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
    if (!pbgra || w == 0 || h == 0) {
        return false;
    }

    constexpr int kHueBins = 24;
    double binW[kHueBins]{};
    double binR[kHueBins]{};
    double binG[kHueBins]{};
    double binB[kHueBins]{};

    double lumSumR = 0.0;
    double lumSumG = 0.0;
    double lumSumB = 0.0;
    double lumSumW = 0.0;
    double nonBlackGateSum = 0.0;
    float maxObservedC = 0.0f;

    const uint32_t step = std::max(1u, std::min(w, h) / 48u);
    const float invW = 1.0f / static_cast<float>(w);
    const float invH = 1.0f / static_cast<float>(h);

    for (uint32_t y = 0; y < h; y += step) {
        const float ny = (static_cast<float>(y) + 0.5f) * invH;
        const float borderY = std::min(ny, 1.0f - ny);
        const uint8_t* row = pbgra + static_cast<size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; x += step) {
            const float a = row[x * 4 + 3] / 255.0f;
            if (a < 0.1f) {
                continue;
            }
            const float b = std::clamp((row[x * 4 + 0] / 255.0f) / a, 0.0f, 1.0f);
            const float g = std::clamp((row[x * 4 + 1] / 255.0f) / a, 0.0f, 1.0f);
            const float r = std::clamp((row[x * 4 + 2] / 255.0f) / a, 0.0f, 1.0f);

            const float maxC = std::max({ r, g, b });
            const float minC = std::min({ r, g, b });
            const float chroma = maxC - minC;
            const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;

            if (maxC > maxObservedC) {
                maxObservedC = maxC;
            }

            // Ignore black/near-black pixels completely (the black notch itself supplies the black base)
            if (maxC <= 0.08f && lum <= 0.07f) {
                continue;
            }
            const float blackGate = Smoothstep01(0.08f, 0.20f, maxC);
            if (blackGate <= 1e-4f) {
                continue;
            }

            const float nx = (static_cast<float>(x) + 0.5f) * invW;
            const float borderDist = std::min(borderY, std::min(nx, 1.0f - nx));
            const float spatialW = (borderDist < 0.08f) ? (0.35f + 0.65f * (borderDist / 0.08f)) : 1.0f;

            const double baseW = static_cast<double>(spatialW * blackGate);
            nonBlackGateSum += baseW;

            // Track A: Brightness-weighted non-black luminous tone (captures white/silver/cream cleanly)
            const double lumW = baseW * static_cast<double>(0.20f + 0.80f * maxC * maxC);
            lumSumR += static_cast<double>(r) * lumW;
            lumSumG += static_cast<double>(g) * lumW;
            lumSumB += static_cast<double>(b) * lumW;
            lumSumW += lumW;

            // Track B: 24-bin circular hue histogram for chromatic pixels (prevents opposite colors canceling to gray)
            float hh = 0.0f, ss = 0.0f, ll = 0.0f;
            RgbToHsl(r, g, b, hh, ss, ll);
            if (chroma > 0.045f && ss > 0.06f) {
                const float midLightFactor = 0.30f + 0.70f * (1.0f - std::min(1.0f, std::fabs(ll - 0.52f) * 1.45f));
                const double chrW = baseW * static_cast<double>(chroma * (0.35f + 0.65f * ss) * midLightFactor);
                int bin = static_cast<int>(std::floor(hh * static_cast<float>(kHueBins))) % kHueBins;
                if (bin < 0) {
                    bin += kHueBins;
                }
                binW[bin] += chrW;
                binR[bin] += static_cast<double>(r) * chrW;
                binG[bin] += static_cast<double>(g) * chrW;
                binB[bin] += static_cast<double>(b) * chrW;
            }
        }
    }

    // Only pure all-black covers emit no glow
    if (nonBlackGateSum < 1e-4 || lumSumW < 1e-5 || maxObservedC < 0.11f) {
        return false;
    }

    const float nbR = static_cast<float>(lumSumR / lumSumW);
    const float nbG = static_cast<float>(lumSumG / lumSumW);
    const float nbB = static_cast<float>(lumSumB / lumSumW);

    // Find winning 3-bin circular hue cluster
    int bestBin = -1;
    double bestScore = 0.0;
    for (int i = 0; i < kHueBins; ++i) {
        const int prev = (i + kHueBins - 1) % kHueBins;
        const int next = (i + 1) % kHueBins;
        const double score = binW[prev] * 0.65 + binW[i] + binW[next] * 0.65;
        if (score > bestScore) {
            bestScore = score;
            bestBin = i;
        }
    }

    float finalR = nbR;
    float finalG = nbG;
    float finalB = nbB;
    if (bestBin >= 0) {
        const int prev = (bestBin + kHueBins - 1) % kHueBins;
        const int next = (bestBin + 1) % kHueBins;
        const double clusterRawW = binW[prev] + binW[bestBin] + binW[next];
        if (clusterRawW > 1e-6) {
            const float clusterR = static_cast<float>((binR[prev] + binR[bestBin] + binR[next]) / clusterRawW);
            const float clusterG = static_cast<float>((binG[prev] + binG[bestBin] + binG[next]) / clusterRawW);
            const float clusterB = static_cast<float>((binB[prev] + binB[bestBin] + binB[next]) / clusterRawW);
            const float chromaDominance = static_cast<float>(clusterRawW / nonBlackGateSum);
            const float colorBlend = Smoothstep01(0.008f, 0.032f, chromaDominance);
            finalR = LerpF(nbR, clusterR, colorBlend);
            finalG = LerpF(nbG, clusterG, colorBlend);
            finalB = LerpF(nbB, clusterB, colorBlend);
        }
    }

    float hh = 0.0f, ss = 0.0f, ll = 0.0f;
    RgbToHsl(finalR, finalG, finalB, hh, ss, ll);

    // Smooth saturation & lightness calibration (zero saturation cutoff; keeps B&W crisp white/silver while keeping colors vibrant)
    const float boostT = Smoothstep01(0.03f, 0.26f, ss);
    float ssOut = ss;
    if (ss < 0.03f) {
        ssOut = ss * 0.4f;
    } else {
        const float targetVividS = std::clamp(std::max(ss * 1.25f, 0.54f), 0.54f, 0.90f);
        ssOut = LerpF(ss, targetVividS, boostT);
    }

    const float llMin = LerpF(0.56f, 0.46f, boostT);
    const float llMax = LerpF(0.86f, 0.62f, boostT);
    float llOut = std::clamp(ll, llMin, llMax);
    if (maxObservedC > 0.65f) {
        llOut = std::max(llOut, LerpF(0.74f, 0.52f, boostT));
    }

    out = HslToRgb(hh, ssOut, llOut);
    return true;
}

uint64_t ComputeFnv1a64(const uint8_t* data, size_t len) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ull;
    }
    return h == 0 ? 1ull : h;
}

bool ReadThumbnailBytes(
    const IRandomAccessStreamReference& thumbRef,
    std::vector<uint8_t>& outBytes,
    uint64_t& outHash
) {
    outBytes.clear();
    outHash = 0;
    if (!thumbRef) {
        return false;
    }
    try {
        auto openOp = thumbRef.OpenReadAsync();
        if (openOp.wait_for(std::chrono::milliseconds(1500)) != winrt::Windows::Foundation::AsyncStatus::Completed) {
            openOp.Cancel();
            Log::Warn(L"Thumbnail OpenReadAsync timed out");
            return false;
        }
        auto stream = openOp.GetResults();
        if (!stream) {
            return false;
        }

        const uint64_t rawSize = stream.Size();
        if (rawSize == 0 || rawSize > 16ull * 1024ull * 1024ull) {
            stream.Close();
            return false;
        }

        const uint32_t targetSize = static_cast<uint32_t>(rawSize);
        outBytes.resize(targetSize);

        DataReader reader(stream.GetInputStreamAt(0));
        uint32_t totalRead = 0;
        while (totalRead < targetSize) {
            auto loadOp = reader.LoadAsync(targetSize - totalRead);
            if (loadOp.wait_for(std::chrono::milliseconds(1500)) != winrt::Windows::Foundation::AsyncStatus::Completed) {
                loadOp.Cancel();
                reader.DetachStream();
                stream.Close();
                outBytes.clear();
                Log::Warn(L"Thumbnail DataReader::LoadAsync timed out");
                return false;
            }
            const uint32_t loaded = loadOp.GetResults();
            if (loaded == 0) {
                break;
            }
            const uint32_t toCopy = std::min(loaded, targetSize - totalRead);
            reader.ReadBytes(winrt::array_view<uint8_t>(outBytes.data() + totalRead, outBytes.data() + totalRead + toCopy));
            totalRead += toCopy;
        }
        reader.DetachStream();
        stream.Close();

        if (totalRead == 0) {
            outBytes.clear();
            return false;
        }
        outBytes.resize(totalRead);
        outHash = ComputeFnv1a64(outBytes.data(), outBytes.size());
        return true;
    } catch (const winrt::hresult_error& e) {
        Log::Warn(L"Thumbnail stream read WinRT error: 0x%08X %s", static_cast<unsigned>(e.code().value), e.message().c_str());
        outBytes.clear();
        return false;
    } catch (...) {
        Log::Warn(L"Thumbnail stream read unknown error");
        outBytes.clear();
        return false;
    }
}

bool DecodeThumbnailFromMemory(
    const uint8_t* encoded,
    size_t encodedLen,
    IWICImagingFactory* wic,
    std::shared_ptr<std::vector<uint8_t>>& outPixels,
    uint32_t& outW,
    uint32_t& outH,
    bool& outHasAccent,
    D2D1_COLOR_F& outAccent
) {
    outHasAccent = false;
    outAccent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
    if (!encoded || encodedLen == 0 || encodedLen > 16ull * 1024ull * 1024ull || !wic) {
        return false;
    }

    Microsoft::WRL::ComPtr<IWICStream> wicStream;
    HRESULT hr = wic->CreateStream(&wicStream);
    if (FAILED(hr) || !wicStream) {
        return false;
    }
    hr = wicStream->InitializeFromMemory(
        const_cast<BYTE*>(encoded),
        static_cast<DWORD>(encodedLen)
    );
    if (FAILED(hr)) {
        return false;
    }

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    hr = wic->CreateDecoderFromStream(
        wicStream.Get(),
        nullptr,
        WICDecodeMetadataCacheOnLoad,
        &decoder
    );
    if (FAILED(hr) || !decoder) {
        return false;
    }

    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || !frame) {
        return false;
    }

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0) {
        return false;
    }

    constexpr UINT kMaxDim = 160;
    UINT dstW = srcW;
    UINT dstH = srcH;
    if (srcW > kMaxDim || srcH > kMaxDim) {
        if (srcW >= srcH) {
            dstW = kMaxDim;
            dstH = std::max(1u, static_cast<UINT>(std::round(static_cast<double>(srcH) * kMaxDim / srcW)));
        } else {
            dstH = kMaxDim;
            dstW = std::max(1u, static_cast<UINT>(std::round(static_cast<double>(srcW) * kMaxDim / srcH)));
        }
    }

    Microsoft::WRL::ComPtr<IWICBitmapSource> source = frame;
    if (dstW != srcW || dstH != srcH) {
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
            source = scaler;
        } else {
            dstW = srcW;
            dstH = srcH;
        }
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    hr = wic->CreateFormatConverter(&converter);
    if (FAILED(hr)) {
        return false;
    }

    hr = converter->Initialize(
        source.Get(),
        GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeCustom
    );
    if (FAILED(hr)) {
        return false;
    }

    const UINT stride = dstW * 4;
    auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(stride) * dstH);
    hr = converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixels->size()), pixels->data());
    if (FAILED(hr)) {
        return false;
    }

    outPixels = std::move(pixels);
    outW = dstW;
    outH = dstH;
    outHasAccent = ExtractAccentColor(outPixels->data(), outW, outH, outAccent);
    return true;
}

// ============================================================================
// Precision Non-SMTC NetEase Cloud Music Fallback (activates ONLY when NetEase
// desktop client runs without Windows SMTC registration; zero overhead otherwise)
// ============================================================================

struct NetEaseProbeResult {
    bool running = false;
    bool hasTrack = false;
    HWND hwnd = nullptr;
    std::wstring title;
    std::wstring artist;
    std::wstring exePath;
};

std::wstring TrimWideStr(const std::wstring& s) {
    size_t b = 0;
    while (b < s.size() && std::iswspace(s[b])) ++b;
    size_t e = s.size();
    while (e > b && std::iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

NetEaseProbeResult ProbeNetEaseWindow(bool needExePath) {
    NetEaseProbeResult res{};
    HWND hwnd = FindWindowW(L"OrpheusBrowserHost", nullptr);
    if (!hwnd) {
        return res;
    }
    res.running = true;
    res.hwnd = hwnd;

    if (needExePath) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != 0) {
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (hProc) {
                wchar_t buf[MAX_PATH * 2]{};
                DWORD len = static_cast<DWORD>(std::size(buf));
                if (QueryFullProcessImageNameW(hProc, 0, buf, &len) && len > 0) {
                    res.exePath.assign(buf, len);
                }
                CloseHandle(hProc);
            }
        }
    }

    wchar_t titleBuf[512]{};
    const int n = GetWindowTextW(hwnd, titleBuf, static_cast<int>(std::size(titleBuf)));
    if (n <= 0) {
        return res;
    }
    const std::wstring raw = TrimWideStr(std::wstring(titleBuf, static_cast<size_t>(n)));
    if (raw.empty() || raw == L"网易云音乐") {
        return res;
    }

    // NetEase desktop window title format: "<Song Title> - <Artist>"
    size_t sep = raw.rfind(L" - ");
    size_t sepLen = 3;
    if (sep == std::wstring::npos) {
        sep = raw.rfind(L" \u2013 ");
    }
    if (sep != std::wstring::npos && sep > 0 && sep + sepLen < raw.size()) {
        res.title = TrimWideStr(raw.substr(0, sep));
        res.artist = TrimWideStr(raw.substr(sep + sepLen));
        res.hasTrack = !res.title.empty();
    }
    return res;
}

class CoreAudioProcessMeter {
public:
    void QueryProcessActivity(const std::wstring& exeLower, bool& outAnyActive, float& outMaxPeak) {
        outAnyActive = false;
        outMaxPeak = 0.0f;

        // Fast path: 2 in-proc vtable calls when we already hold an active cached session
        if (m_cachedCtrl && m_cachedTargetExe == exeLower) {
            AudioSessionState st = AudioSessionStateInactive;
            if (SUCCEEDED(m_cachedCtrl->GetState(&st)) && st == AudioSessionStateActive) {
                outAnyActive = true;
                if (m_cachedMeter) {
                    float peak = 0.0f;
                    if (SUCCEEDED(m_cachedMeter->GetPeakValue(&peak))) {
                        outMaxPeak = peak;
                    }
                }
                return;
            }
            m_cachedCtrl.Reset();
            m_cachedMeter.Reset();
        }

        // Throttle full session enumeration when no active audio session is cached
        const uint64_t nowMs = GetTickCount64();
        if (m_lastFullScanMs != 0 && m_cachedTargetExe == exeLower && (nowMs - m_lastFullScanMs) < 1500) {
            return;
        }
        m_lastFullScanMs = nowMs;
        m_cachedTargetExe = exeLower;

        if (!m_enumerator) {
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&m_enumerator))) || !m_enumerator) {
                return;
            }
        }

        Microsoft::WRL::ComPtr<IMMDevice> device;
        if (FAILED(m_enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
            return;
        }
        Microsoft::WRL::ComPtr<IAudioSessionManager2> mgr;
        if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(mgr.GetAddressOf()))) || !mgr) {
            return;
        }
        Microsoft::WRL::ComPtr<IAudioSessionEnumerator> sesEnum;
        if (FAILED(mgr->GetSessionEnumerator(&sesEnum)) || !sesEnum) {
            return;
        }

        int count = 0;
        if (FAILED(sesEnum->GetCount(&count)) || count <= 0) {
            return;
        }

        if (m_pidMatchCache.size() > 96) {
            m_pidMatchCache.clear();
        }

        for (int i = 0; i < count; ++i) {
            Microsoft::WRL::ComPtr<IAudioSessionControl> ctrl;
            if (FAILED(sesEnum->GetSession(i, &ctrl)) || !ctrl) continue;

            AudioSessionState st = AudioSessionStateInactive;
            if (FAILED(ctrl->GetState(&st)) || st != AudioSessionStateActive) continue;

            Microsoft::WRL::ComPtr<IAudioSessionControl2> ctrl2;
            if (FAILED(ctrl.As(&ctrl2)) || !ctrl2) continue;

            DWORD pid = 0;
            if (FAILED(ctrl2->GetProcessId(&pid)) || pid == 0) continue;

            bool matched = false;
            auto it = m_pidMatchCache.find(pid);
            if (it != m_pidMatchCache.end()) {
                matched = it->second;
            } else {
                HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                if (hProc) {
                    wchar_t pathBuf[MAX_PATH * 2]{};
                    DWORD sz = static_cast<DWORD>(std::size(pathBuf));
                    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &sz) && sz > 0) {
                        std::wstring full(pathBuf, sz);
                        const size_t sl = full.find_last_of(L"\\/");
                        const std::wstring base = ToLower((sl != std::wstring::npos) ? full.substr(sl + 1) : full);
                        matched = (base == exeLower);
                    }
                    CloseHandle(hProc);
                }
                m_pidMatchCache[pid] = matched;
            }

            if (!matched) continue;
            outAnyActive = true;

            Microsoft::WRL::ComPtr<IAudioMeterInformation> meter;
            float peak = 0.0f;
            if (SUCCEEDED(ctrl.As(&meter)) && meter) {
                SUCCEEDED(meter->GetPeakValue(&peak));
            }
            if (!m_cachedCtrl || peak > outMaxPeak) {
                m_cachedCtrl = ctrl;
                m_cachedMeter = meter;
            }
            if (peak > outMaxPeak) {
                outMaxPeak = peak;
            }
        }
    }

    void Reset() {
        m_cachedCtrl.Reset();
        m_cachedMeter.Reset();
        m_cachedTargetExe.clear();
        m_lastFullScanMs = 0;
        m_pidMatchCache.clear();
        m_enumerator.Reset();
    }

private:
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> m_enumerator;
    Microsoft::WRL::ComPtr<IAudioSessionControl> m_cachedCtrl;
    Microsoft::WRL::ComPtr<IAudioMeterInformation> m_cachedMeter;
    std::wstring m_cachedTargetExe;
    uint64_t m_lastFullScanMs = 0;
    std::unordered_map<DWORD, bool> m_pidMatchCache;
};

void SendFallbackMediaCommand(HWND targetHwnd, MediaCommand cmd, bool hasAnyGsmtcSession) {
    WORD appCmd = 0;
    WORD vk = 0;
    switch (cmd) {
    case MediaCommand::TogglePlayPause:
        appCmd = APPCOMMAND_MEDIA_PLAY_PAUSE;
        vk = VK_MEDIA_PLAY_PAUSE;
        break;
    case MediaCommand::Next:
        appCmd = APPCOMMAND_MEDIA_NEXTTRACK;
        vk = VK_MEDIA_NEXT_TRACK;
        break;
    case MediaCommand::Previous:
        appCmd = APPCOMMAND_MEDIA_PREVIOUSTRACK;
        vk = VK_MEDIA_PREV_TRACK;
        break;
    }
    if (vk == 0) return;

    if (targetHwnd && IsWindow(targetHwnd)) {
        DWORD_PTR cmdRes = 0;
        const LRESULT sent = SendMessageTimeoutW(
            targetHwnd,
            WM_APPCOMMAND,
            reinterpret_cast<WPARAM>(targetHwnd),
            MAKELPARAM(0, FAPPCOMMAND_KEY | appCmd),
            SMTO_ABORTIFHUNG,
            120,
            &cmdRes
        );
        if (sent != 0 && cmdRes != 0) {
            return;
        }
    }

    // Only emit global VK_MEDIA_* when NO SMTC session exists (prevents hijacking blocked Douyin/Edge tabs)
    if (!hasAnyGsmtcSession) {
        INPUT inputs[2]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = vk;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = vk;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, inputs, sizeof(INPUT));
    }
}

struct ScopedWinHttpHandle {
    HINTERNET h = nullptr;
    ScopedWinHttpHandle() = default;
    explicit ScopedWinHttpHandle(HINTERNET handle) : h(handle) {}
    ~ScopedWinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    ScopedWinHttpHandle(const ScopedWinHttpHandle&) = delete;
    ScopedWinHttpHandle& operator=(const ScopedWinHttpHandle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

std::wstring UrlEncodeUtf8Media(const std::wstring& input) {
    if (input.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string utf8(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), utf8.data(), n, nullptr, nullptr);
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(utf8.size() * 3);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            out.push_back(L'%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::wstring Utf8BytesToWide(const std::string& bytes) {
    if (bytes.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), w.data(), n);
    return w;
}

bool HttpGetUrlBytes(const std::wstring& url, const wchar_t* extraHeaders, size_t maxBytes, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
        return false;
    }
    const bool isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    const std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    const INTERNET_PORT port = uc.nPort ? uc.nPort : (isHttps ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT);

    auto tryAccess = [&](DWORD accessType) -> bool {
        outBytes.clear();
        ScopedWinHttpHandle sess(WinHttpOpen(L"Mozilla/5.0 Wacove/" WACOVE_VERSION_WSTR, accessType,
                                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!sess) return false;
        WinHttpSetTimeouts(sess.h, 2500, 3000, 3000, 4000);

        ScopedWinHttpHandle conn(WinHttpConnect(sess.h, host.c_str(), port, 0));
        if (!conn) return false;
        ScopedWinHttpHandle req(WinHttpOpenRequest(conn.h, L"GET", path.c_str(), nullptr,
                                                   WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                   isHttps ? WINHTTP_FLAG_SECURE : 0));
        if (!req) return false;
        WinHttpSetTimeouts(req.h, 2500, 3000, 3000, 4000);

        const wchar_t* hdr = extraHeaders ? extraHeaders : WINHTTP_NO_ADDITIONAL_HEADERS;
        const DWORD hdrLen = extraHeaders ? static_cast<DWORD>(-1) : 0;
        if (!WinHttpSendRequest(req.h, hdr, hdrLen, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(req.h, nullptr)) {
            return false;
        }
        DWORD status = 0, stLen = sizeof(status);
        if (!WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &stLen, WINHTTP_NO_HEADER_INDEX) || status != 200) {
            return false;
        }

        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req.h, &avail)) return false;
            if (avail == 0) break;
            if (outBytes.size() + avail > maxBytes) {
                avail = static_cast<DWORD>(maxBytes - outBytes.size());
                if (avail == 0) break;
            }
            const size_t oldSz = outBytes.size();
            outBytes.resize(oldSz + avail);
            DWORD got = 0;
            if (!WinHttpReadData(req.h, outBytes.data() + oldSz, avail, &got)) return false;
            outBytes.resize(oldSz + got);
            if (got == 0 || outBytes.size() >= maxBytes) break;
        }
        return !outBytes.empty();
    };

    if (tryAccess(WINHTTP_ACCESS_TYPE_NO_PROXY)) return true;
    return tryAccess(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY);
}

struct FallbackTrackMeta {
    uint64_t reqId = 0;
    std::wstring album;
    int64_t durationMs = 0;
    std::shared_ptr<std::vector<uint8_t>> coverPixels;
    uint32_t coverW = 0;
    uint32_t coverH = 0;
    bool hasAccent = false;
    D2D1_COLOR_F accent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
    uint64_t coverHash = 0;
};

void FetchFallbackTrackMetadata(
    const std::wstring& title,
    const std::wstring& artist,
    IWICImagingFactory* wic,
    FallbackTrackMeta& out
) {
    using namespace winrt::Windows::Data::Json;
    if (title.empty()) return;

    const std::wstring query = artist.empty() ? title : (title + L" " + artist);
    const std::wstring encQuery = UrlEncodeUtf8Media(query);
    std::wstring coverUrl;

    // 1. Primary: NetEase Cloud Music 1-shot metadata (exact match for songs playing in NetEase!)
    {
        const std::wstring url = L"https://music.163.com/api/cloudsearch/pc?s=" + encQuery + L"&type=1&limit=3";
        std::vector<uint8_t> raw;
        if (HttpGetUrlBytes(url, L"Referer: https://music.163.com/\r\n", 128 * 1024, raw)) {
            const std::wstring wJson = Utf8BytesToWide(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()));
            JsonObject root{ nullptr };
            if (JsonObject::TryParse(winrt::hstring(wJson), root) && root && root.HasKey(L"result")) {
                auto resVal = root.GetNamedValue(L"result");
                if (resVal.ValueType() == JsonValueType::Object) {
                    auto resObj = resVal.GetObject();
                    if (resObj.HasKey(L"songs") && resObj.GetNamedValue(L"songs").ValueType() == JsonValueType::Array) {
                        auto songs = resObj.GetNamedValue(L"songs").GetArray();
                        const std::wstring lowTitle = ToLower(title);
                        JsonObject bestSong{ nullptr };
                        for (uint32_t i = 0; i < songs.Size(); ++i) {
                            if (songs.GetAt(i).ValueType() != JsonValueType::Object) continue;
                            auto sObj = songs.GetAt(i).GetObject();
                            if (!bestSong) bestSong = sObj;
                            if (sObj.HasKey(L"name") && sObj.GetNamedValue(L"name").ValueType() == JsonValueType::String) {
                                const std::wstring cand = ToLower(sObj.GetNamedValue(L"name").GetString().c_str());
                                if (cand == lowTitle || cand.find(lowTitle) != std::wstring::npos || lowTitle.find(cand) != std::wstring::npos) {
                                    bestSong = sObj;
                                    break;
                                }
                            }
                        }
                        if (bestSong) {
                            if (bestSong.HasKey(L"dt") && bestSong.GetNamedValue(L"dt").ValueType() == JsonValueType::Number) {
                                out.durationMs = std::max<int64_t>(0, static_cast<int64_t>(bestSong.GetNamedValue(L"dt").GetNumber()));
                            }
                            if (bestSong.HasKey(L"al") && bestSong.GetNamedValue(L"al").ValueType() == JsonValueType::Object) {
                                auto al = bestSong.GetNamedValue(L"al").GetObject();
                                if (al.HasKey(L"name") && al.GetNamedValue(L"name").ValueType() == JsonValueType::String) {
                                    out.album = al.GetNamedValue(L"name").GetString().c_str();
                                }
                                if (al.HasKey(L"picUrl") && al.GetNamedValue(L"picUrl").ValueType() == JsonValueType::String) {
                                    std::wstring pic = al.GetNamedValue(L"picUrl").GetString().c_str();
                                    if (pic.rfind(L"http://", 0) == 0) {
                                        pic = L"https://" + pic.substr(7);
                                    }
                                    if (!pic.empty()) {
                                        coverUrl = pic + L"?param=240y240";
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // 2. Fallback: Kugou catalog (covers tracks unlicensed on NetEase, e.g. Jay Chou)
    if (coverUrl.empty() || out.durationMs <= 0) {
        const std::wstring sUrl = L"http://mobilecdn.kugou.com/api/v3/search/song?format=json&keyword=" + encQuery + L"&page=1&pagesize=2";
        std::vector<uint8_t> raw;
        if (HttpGetUrlBytes(sUrl, nullptr, 64 * 1024, raw)) {
            const std::wstring wJson = Utf8BytesToWide(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()));
            JsonObject root{ nullptr };
            if (JsonObject::TryParse(winrt::hstring(wJson), root) && root && root.HasKey(L"data") &&
                root.GetNamedValue(L"data").ValueType() == JsonValueType::Object) {
                auto dataObj = root.GetNamedValue(L"data").GetObject();
                if (dataObj.HasKey(L"info") && dataObj.GetNamedValue(L"info").ValueType() == JsonValueType::Array) {
                    auto arr = dataObj.GetNamedValue(L"info").GetArray();
                    if (arr.Size() > 0 && arr.GetAt(0).ValueType() == JsonValueType::Object) {
                        auto item = arr.GetAt(0).GetObject();
                        if (out.durationMs <= 0 && item.HasKey(L"duration") && item.GetNamedValue(L"duration").ValueType() == JsonValueType::Number) {
                            out.durationMs = static_cast<int64_t>(item.GetNamedValue(L"duration").GetNumber()) * 1000LL;
                        }
                        if (out.album.empty() && item.HasKey(L"album_name") && item.GetNamedValue(L"album_name").ValueType() == JsonValueType::String) {
                            out.album = item.GetNamedValue(L"album_name").GetString().c_str();
                        }
                        if (coverUrl.empty() && item.HasKey(L"hash") && item.GetNamedValue(L"hash").ValueType() == JsonValueType::String) {
                            const std::wstring hash = item.GetNamedValue(L"hash").GetString().c_str();
                            if (!hash.empty()) {
                                std::vector<uint8_t> infoRaw;
                                const std::wstring infoUrl = L"http://m.kugou.com/app/i/getSongInfo.php?cmd=playInfo&hash=" + hash;
                                if (HttpGetUrlBytes(infoUrl, nullptr, 64 * 1024, infoRaw)) {
                                    const std::wstring infoW = Utf8BytesToWide(std::string(reinterpret_cast<const char*>(infoRaw.data()), infoRaw.size()));
                                    JsonObject infoRoot{ nullptr };
                                    if (JsonObject::TryParse(winrt::hstring(infoW), infoRoot) && infoRoot &&
                                        infoRoot.HasKey(L"album_img") && infoRoot.GetNamedValue(L"album_img").ValueType() == JsonValueType::String) {
                                        std::wstring img = infoRoot.GetNamedValue(L"album_img").GetString().c_str();
                                        const size_t ph = img.find(L"{size}");
                                        if (ph != std::wstring::npos) {
                                            img.replace(ph, 6, L"240");
                                        }
                                        if (!img.empty()) {
                                            coverUrl = std::move(img);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // 3. In-memory cover decode (zero disk cache!)
    if (!coverUrl.empty() && wic) {
        std::vector<uint8_t> imgBytes;
        if (HttpGetUrlBytes(coverUrl, nullptr, 384 * 1024, imgBytes) && !imgBytes.empty()) {
            if (DecodeThumbnailFromMemory(imgBytes.data(), imgBytes.size(), wic,
                                          out.coverPixels, out.coverW, out.coverH, out.hasAccent, out.accent)) {
                out.coverHash = ComputeFnv1a64(imgBytes.data(), imgBytes.size());
            }
        }
    }
}

} // namespace

int64_t ComputeExtrapolatedPositionMs(const MediaSnapshot& snap) {
    if (!snap.hasSession) {
        return 0;
    }
    int64_t pos = snap.positionMs;
    if (snap.isPlaying && snap.sampleQpc > 0) {
        int64_t now = QueryQpcNow();
        int64_t elapsedMs = ((now - snap.sampleQpc) * 1000) / QueryQpcFreq();
        if (elapsedMs > 0) {
            pos += elapsedMs;
        }
    }
    if (snap.durationMs > 0) {
        pos = std::clamp<int64_t>(pos, 0, snap.durationMs);
    }
    return std::max<int64_t>(0, pos);
}

MediaService::~MediaService() {
    Stop();
}

void MediaService::Start(HWND notifyHwnd, bool mockMode, bool mockMono) {
    Stop();
    m_notifyHwnd = notifyHwnd;
    m_mockMode = mockMode;

    if (m_mockMode) {
        PopulateMockData(mockMono);
        if (m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_MEDIA, 0, 0);
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_stop = false;
        m_dirtySessions = true;
        m_dirtyMediaProps = true;
        m_dirtyPlayback = true;
        m_dirtyTimeline = true;
        m_dirtyFallbackMeta = false;
        m_commands.clear();
    }
    m_worker = std::thread(&MediaService::WorkerLoop, this);
}

void MediaService::Stop() {
    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_stop = true;
    }
    m_wakeCv.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
    m_notifyHwnd = nullptr;
}

MediaSnapshot MediaService::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(m_snapMutex);
    return m_snapshot;
}

std::vector<MediaSourceItem> MediaService::GetKnownSources() const {
    std::lock_guard<std::mutex> lock(m_snapMutex);
    return m_knownSources;
}

void MediaService::SetBlockedApps(const std::vector<BlockedMediaAppEntry>& blocked) {
    std::vector<BlockedMediaAppEntry> normalized;
    normalized.reserve(blocked.size());
    for (const auto& entry : blocked) {
        BlockedMediaAppEntry norm = entry;
        norm.appKey = CanonicalMediaAppKey(!entry.rawAumid.empty() ? entry.rawAumid : entry.appKey);
        if (norm.appKey.empty()) continue;
        bool dup = false;
        for (const auto& ex : normalized) {
            if (ex.appKey == norm.appKey) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            normalized.push_back(std::move(norm));
        }
    }

    if (m_mockMode) {
        {
            std::lock_guard<std::mutex> lock(m_snapMutex);
            for (auto& src : m_knownSources) {
                bool blk = false;
                for (const auto& b : normalized) {
                    if (b.appKey == src.appKey) { blk = true; break; }
                }
                src.isBlocked = blk;
            }
            bool curBlocked = false;
            for (const auto& b : normalized) {
                if (b.appKey == L"spotify") { curBlocked = true; break; }
            }
            m_snapshot.hasSession = !curBlocked;
            ++m_snapshot.version;
        }
        if (m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_MEDIA, 0, 0);
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_blockedApps = std::move(normalized);
        m_dirtySessions = true;
    }
    m_wakeCv.notify_one();
}

void MediaService::RequestRefreshSessions() {
    if (m_mockMode) return;
    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_dirtySessions = true;
    }
    m_wakeCv.notify_one();
}

void MediaService::Send(MediaCommand cmd) {
    if (m_mockMode) {
        std::lock_guard<std::mutex> lock(m_snapMutex);
        if (cmd == MediaCommand::TogglePlayPause) {
            m_snapshot.positionMs = ComputeExtrapolatedPositionMs(m_snapshot);
            m_snapshot.sampleQpc = QueryQpcNow();
            m_snapshot.isPlaying = !m_snapshot.isPlaying;
            ++m_snapshot.version;
        } else if (cmd == MediaCommand::Next) {
            m_snapshot.positionMs = 0;
            m_snapshot.sampleQpc = QueryQpcNow();
            ++m_snapshot.version;
        } else if (cmd == MediaCommand::Previous) {
            m_snapshot.positionMs = 0;
            m_snapshot.sampleQpc = QueryQpcNow();
            ++m_snapshot.version;
        }
        if (m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_MEDIA, 0, 0);
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_wakeMutex);
        m_commands.push_back(cmd);
    }
    m_wakeCv.notify_one();
}

void MediaService::PopulateMockData(bool mono) {
    constexpr uint32_t kDim = 160;
    auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(kDim) * kDim * 4);

    // Stylish moody blue/indigo album art gradient with subtle vinyl highlight (or grayscale when mono=true)
    for (uint32_t y = 0; y < kDim; ++y) {
        float ny = static_cast<float>(y) / (kDim - 1);
        for (uint32_t x = 0; x < kDim; ++x) {
            float nx = static_cast<float>(x) / (kDim - 1);
            float dx = nx - 0.5f;
            float dy = ny - 0.42f;
            float dist = std::sqrt(dx * dx + dy * dy);

            float r = 22.0f + 58.0f * (1.0f - ny) + 95.0f * std::exp(-dist * dist * 5.5f);
            float g = 46.0f + 85.0f * (1.0f - nx * 0.5f) + 115.0f * std::exp(-dist * dist * 5.0f);
            float b = 95.0f + 125.0f * (0.4f + 0.6f * (1.0f - ny)) + 85.0f * std::exp(-dist * dist * 4.5f);

            // Minimalist geometric center emblem
            if (dist > 0.14f && dist < 0.165f) {
                r += 85.0f;
                g += 95.0f;
                b += 110.0f;
            }
            if (std::fabs(ny - 0.50f) < 0.032f && std::fabs(nx - 0.50f) < 0.24f) {
                r = 242.0f;
                g = 246.0f;
                b = 255.0f;
            }

            if (mono) {
                float luma = 0.30f * r + 0.59f * g + 0.11f * b;
                r = g = b = luma;
            }

            size_t idx = (static_cast<size_t>(y) * kDim + x) * 4;
            (*pixels)[idx + 0] = static_cast<uint8_t>(std::clamp(b, 0.0f, 255.0f));
            (*pixels)[idx + 1] = static_cast<uint8_t>(std::clamp(g, 0.0f, 255.0f));
            (*pixels)[idx + 2] = static_cast<uint8_t>(std::clamp(r, 0.0f, 255.0f));
            (*pixels)[idx + 3] = 255;
        }
    }

    D2D1_COLOR_F accent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
    bool hasAccent = ExtractAccentColor(pixels->data(), kDim, kDim, accent);

    std::lock_guard<std::mutex> lock(m_snapMutex);
    m_snapshot = {};
    m_snapshot.hasSession = true;
    m_snapshot.title = L"a lot";
    m_snapshot.artist = L"21 Savage, J. Cole";
    m_snapshot.album = L"i am > i was";
    m_snapshot.appName = L"Spotify";
    m_snapshot.isPlaying = true;
    m_snapshot.durationMs = 289000;
    m_snapshot.positionMs = 156000;
    m_snapshot.sampleQpc = QueryQpcNow();
    m_snapshot.canPrev = true;
    m_snapshot.canNext = true;
    m_snapshot.canPlayPause = true;
    m_snapshot.coverPixels = std::move(pixels);
    m_snapshot.coverWidth = kDim;
    m_snapshot.coverHeight = kDim;
    m_snapshot.hasAccent = hasAccent;
    m_snapshot.accentColor = accent;
    m_snapshot.version = 1;
    m_snapshot.coverVersion = 1;

    m_knownSources.clear();
    m_knownSources.push_back(MediaSourceItem{ L"spotify", L"Spotify.exe", L"Spotify", true, true, false, nullptr, 0, 0 });
    m_knownSources.push_back(MediaSourceItem{ L"douyin", L"douyin.exe", L"抖音", true, false, false, nullptr, 0, 0 });
    m_knownSources.push_back(MediaSourceItem{ L"msedge", L"msedge.exe", L"Microsoft Edge", true, false, false, nullptr, 0, 0 });
}

void MediaService::WorkerLoop() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    Microsoft::WRL::ComPtr<IWICImagingFactory> wicFactory;
    CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&wicFactory)
    );

    GlobalSystemMediaTransportControlsSessionManager manager{ nullptr };
    GlobalSystemMediaTransportControlsSession currentSession{ nullptr };

    winrt::event_token tokCurrentChanged{};
    winrt::event_token tokSessionsChanged{};
    winrt::event_token tokMediaProps{};
    winrt::event_token tokPlayback{};
    winrt::event_token tokTimeline{};

    auto revokeSessionEvents = [&]() {
        if (currentSession) {
            try {
                if (tokMediaProps) currentSession.MediaPropertiesChanged(tokMediaProps);
                if (tokPlayback) currentSession.PlaybackInfoChanged(tokPlayback);
                if (tokTimeline) currentSession.TimelinePropertiesChanged(tokTimeline);
            } catch (...) {
            }
            tokMediaProps = {};
            tokPlayback = {};
            tokTimeline = {};
            currentSession = nullptr;
        }
    };

    auto bindSession = [&](const GlobalSystemMediaTransportControlsSession& session) {
        revokeSessionEvents();
        currentSession = session;
        if (!currentSession) {
            return;
        }
        try {
            tokMediaProps = currentSession.MediaPropertiesChanged([this](auto&&, auto&&) {
                {
                    std::lock_guard<std::mutex> lock(m_wakeMutex);
                    m_dirtyMediaProps = true;
                }
                m_wakeCv.notify_one();
            });
            tokPlayback = currentSession.PlaybackInfoChanged([this](auto&&, auto&&) {
                {
                    std::lock_guard<std::mutex> lock(m_wakeMutex);
                    m_dirtyPlayback = true;
                }
                m_wakeCv.notify_one();
            });
            tokTimeline = currentSession.TimelinePropertiesChanged([this](auto&&, auto&&) {
                {
                    std::lock_guard<std::mutex> lock(m_wakeMutex);
                    m_dirtyTimeline = true;
                }
                m_wakeCv.notify_one();
            });
        } catch (const winrt::hresult_error& e) {
            Log::Warn(L"GSMTC bindSession failed: 0x%08X %s", static_cast<unsigned>(e.code().value), e.message().c_str());
        } catch (...) {
            Log::Warn(L"GSMTC bindSession unknown error");
        }
    };

    struct WatchedSession {
        GlobalSystemMediaTransportControlsSession session{ nullptr };
        winrt::event_token tok{};
    };
    std::vector<WatchedSession> watchedSessions;

    auto clearWatchedSessions = [&]() {
        for (auto& w : watchedSessions) {
            try {
                if (w.session && w.tok) {
                    w.session.PlaybackInfoChanged(w.tok);
                }
            } catch (...) {
            }
        }
        watchedSessions.clear();
    };

    auto syncWatchedSessions = [&](const std::vector<GlobalSystemMediaTransportControlsSession>& liveList) {
        for (auto it = watchedSessions.begin(); it != watchedSessions.end(); ) {
            bool stillLive = false;
            for (const auto& s : liveList) {
                if (s == it->session) {
                    stillLive = true;
                    break;
                }
            }
            if (!stillLive) {
                try {
                    if (it->session && it->tok) {
                        it->session.PlaybackInfoChanged(it->tok);
                    }
                } catch (...) {
                }
                it = watchedSessions.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto& s : liveList) {
            if (!s) continue;
            bool alreadyWatched = false;
            for (const auto& w : watchedSessions) {
                if (w.session == s) {
                    alreadyWatched = true;
                    break;
                }
            }
            if (!alreadyWatched) {
                WatchedSession ws{};
                ws.session = s;
                try {
                    ws.tok = s.PlaybackInfoChanged([this](auto&&, auto&&) {
                        {
                            std::lock_guard<std::mutex> lock(m_wakeMutex);
                            m_dirtySessions = true;
                            m_dirtyPlayback = true;
                        }
                        m_wakeCv.notify_one();
                    });
                    watchedSessions.push_back(std::move(ws));
                } catch (...) {
                }
            }
        }
    };

    try {
        auto reqOp = GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
        if (reqOp.wait_for(std::chrono::milliseconds(2500)) == winrt::Windows::Foundation::AsyncStatus::Completed) {
            manager = reqOp.GetResults();
        } else {
            reqOp.Cancel();
            Log::Warn(L"GSMTC RequestAsync timed out");
        }
        if (manager) {
            tokCurrentChanged = manager.CurrentSessionChanged([this](auto&&, auto&&) {
                {
                    std::lock_guard<std::mutex> lock(m_wakeMutex);
                    m_dirtySessions = true;
                }
                m_wakeCv.notify_one();
            });
            tokSessionsChanged = manager.SessionsChanged([this](auto&&, auto&&) {
                {
                    std::lock_guard<std::mutex> lock(m_wakeMutex);
                    m_dirtySessions = true;
                }
                m_wakeCv.notify_one();
            });
            Log::Info(L"GSMTC SessionManager initialized");
        }
    } catch (const winrt::hresult_error& e) {
        Log::Warn(L"GSMTC RequestAsync failed: 0x%08X %s", static_cast<unsigned>(e.code().value), e.message().c_str());
    } catch (...) {
        Log::Warn(L"GSMTC RequestAsync unknown error");
    }

    std::wstring cachedAppName;
    std::wstring cachedTitle;
    std::wstring cachedArtist;
    std::wstring cachedAlbum;
    bool cachedIsPlaying = false;
    bool cachedCanPrev = false;
    bool cachedCanNext = false;
    bool cachedCanPlayPause = false;
    int64_t cachedDurationMs = 0;
    int64_t cachedPositionMs = 0;
    int64_t cachedSampleQpc = 0;

    std::shared_ptr<std::vector<uint8_t>> cachedCover;
    uint32_t cachedCoverW = 0;
    uint32_t cachedCoverH = 0;
    bool cachedHasAccent = false;
    D2D1_COLOR_F cachedAccent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
    uint64_t currentCoverHash = 0;
    uint64_t stalePrevAlbumCoverHash = 0;

    // SMTC timeline tracking. Several desktop players (NetEase Cloud Music native SMTC, older/unconfigured
    // QQ Music, ...) publish title/artist/playback status but never (or only sporadically) call
    // UpdateTimelineProperties: Position stays 0, EndTime stays 0 and LastUpdatedTime is stale/unset.
    // Blindly trusting such a timeline yields garbage positions (Position + age-of-stale-timestamp) and
    // no re-anchoring on pause/resume. We therefore keep an authoritative local playback clock and only
    // let SMTC override it with FRESH, plausible samples.
    constexpr int64_t kTlUnset = -0x7FFFFFFFFFFFFFFFLL;
    int64_t tlLastLuTicks = kTlUnset;
    int64_t tlLastRelMs = kTlUnset;
    int64_t tlLastDurMs = kTlUnset;
    bool tlPosEverNonZero = false;   // provider has reported a real (non-zero) position this session
    bool tlBindPending = true;       // next timeline read is the first one after (re)binding a session
    uint64_t tlTrackChangeTick = 0;  // GetTickCount64() at last detected track change
    std::wstring smtcMetaReqKey;     // title/artist for which an online duration lookup was requested
    uint64_t snapVersion = 0;
    uint64_t coverVersion = 0;

    auto clearCover = [&]() {
        const bool hadCover = (cachedCover != nullptr || currentCoverHash != 0 || cachedHasAccent);
        cachedCover.reset();
        cachedCoverW = 0;
        cachedCoverH = 0;
        cachedHasAccent = false;
        cachedAccent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
        currentCoverHash = 0;
        if (hadCover) {
            ++coverVersion;
        }
    };

    auto resetSessionCache = [&]() {
        cachedAppName.clear();
        cachedTitle.clear();
        cachedArtist.clear();
        cachedAlbum.clear();
        cachedIsPlaying = false;
        cachedCanPrev = false;
        cachedCanNext = false;
        cachedCanPlayPause = false;
        cachedDurationMs = 0;
        cachedPositionMs = 0;
        cachedSampleQpc = 0;
        stalePrevAlbumCoverHash = 0;
        tlLastLuTicks = kTlUnset;
        tlLastRelMs = kTlUnset;
        tlLastDurMs = kTlUnset;
        tlPosEverNonZero = false;
        tlBindPending = true;
        tlTrackChangeTick = GetTickCount64();
        smtcMetaReqKey.clear();
        clearCover();
    };

    // Local playback clock: current estimated position from the last anchor
    auto localPositionNow = [&]() -> int64_t {
        int64_t pos = cachedPositionMs;
        if (cachedIsPlaying && cachedSampleQpc > 0) {
            const int64_t elapsedMs = ((QueryQpcNow() - cachedSampleQpc) * 1000) / QueryQpcFreq();
            if (elapsedMs > 0) pos += elapsedMs;
        }
        if (cachedDurationMs > 0) pos = std::min(pos, cachedDurationMs);
        return std::max<int64_t>(0, pos);
    };

    // Playing/paused transitions re-anchor the local clock so the position freezes while paused and
    // resumes from the right spot, even when the player never pushes a timeline update.
    auto setPlayingState = [&](bool playing) {
        if (playing == cachedIsPlaying) return;
        cachedPositionMs = localPositionNow();
        cachedSampleQpc = QueryQpcNow();
        cachedIsPlaying = playing;
    };

    std::vector<uint8_t> encodedBuf;
    std::unordered_map<std::wstring, CachedAppIdentity> identityCache;
    std::vector<std::wstring> seenOrder;
    std::unordered_map<std::wstring, std::wstring> seenRawAumid;
    std::unordered_map<std::wstring, bool> sessionHasMedia;
    std::wstring currentSessionKey;
    std::wstring currentRawAumid;
    std::wstring lastOwnedAllowedKey;
    bool anyGsmtcSessionExists = false;
    bool hasOtherEligibleNonEmpty = false;

    // Non-SMTC NetEase fallback state (lazy, zero-overhead when SMTC is active)
    CoreAudioProcessMeter audioMeter;
    bool fallbackActive = false;
    bool gsmtcHasCloudMusic = false;
    bool gsmtcHasPlayingAllowed = false;
    bool netEasePrevKnownRunning = false;
    uint64_t fallbackLastSignalMs = 0;
    uint64_t fallbackPlayGuardUntilMs = 0;
    uint64_t fallbackMetaReqSeq = 0;
    std::wstring fallbackExePathCache;

    // Lazy 1-thread async cover/duration fetcher with 8-entry in-memory LRU cache
    struct MetaSlot {
        std::mutex mtx;
        std::condition_variable cv;
        bool stop = false;
        bool hasReq = false;
        uint64_t reqId = 0;
        std::wstring title;
        std::wstring artist;
        bool wantCover = true;
        bool hasResult = false;
        FallbackTrackMeta result;
        std::thread worker;
    } metaSlot;

    auto requestFallbackMeta = [&](const std::wstring& title, const std::wstring& artist, bool wantCover) {
        const uint64_t nextId = ++fallbackMetaReqSeq;
        if (!metaSlot.worker.joinable()) {
            metaSlot.worker = std::thread([this, &metaSlot]() {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                Microsoft::WRL::ComPtr<IWICImagingFactory> wicLocal;
                CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicLocal));
                std::deque<std::pair<std::wstring, FallbackTrackMeta>> metaCache;
                while (true) {
                    uint64_t myId = 0;
                    std::wstring t, a;
                    bool withCover = true;
                    {
                        std::unique_lock<std::mutex> lk(metaSlot.mtx);
                        metaSlot.cv.wait(lk, [&]() { return metaSlot.stop || metaSlot.hasReq; });
                        if (metaSlot.stop) break;
                        myId = metaSlot.reqId;
                        t = metaSlot.title;
                        a = metaSlot.artist;
                        withCover = metaSlot.wantCover;
                        metaSlot.hasReq = false;
                    }
                    FallbackTrackMeta res{};
                    res.reqId = myId;
                    const std::wstring cacheKey = ToLower(t + L"\n" + a) + (withCover ? L"\n1" : L"\n0");
                    bool cacheHit = false;
                    for (auto it = metaCache.begin(); it != metaCache.end(); ++it) {
                        if (it->first == cacheKey) {
                            res = it->second;
                            res.reqId = myId;
                            auto moved = std::move(*it);
                            metaCache.erase(it);
                            metaCache.push_back(std::move(moved));
                            cacheHit = true;
                            break;
                        }
                    }
                    if (!cacheHit) {
                        FetchFallbackTrackMetadata(t, a, withCover ? wicLocal.Get() : nullptr, res);
                        if (res.durationMs > 0 || res.coverPixels != nullptr) {
                            if (metaCache.size() >= 8) {
                                metaCache.pop_front();
                            }
                            FallbackTrackMeta cached = res;
                            cached.reqId = 0;
                            metaCache.emplace_back(cacheKey, std::move(cached));
                        }
                    }
                    {
                        std::lock_guard<std::mutex> lk(metaSlot.mtx);
                        if (!metaSlot.stop && myId == metaSlot.reqId) {
                            metaSlot.result = std::move(res);
                            metaSlot.hasResult = true;
                        }
                    }
                    {
                        std::lock_guard<std::mutex> lk(m_wakeMutex);
                        m_dirtyFallbackMeta = true;
                    }
                    m_wakeCv.notify_one();
                }
                wicLocal.Reset();
                winrt::uninit_apartment();
            });
        }
        {
            std::lock_guard<std::mutex> lk(metaSlot.mtx);
            metaSlot.reqId = nextId;
            metaSlot.title = title;
            metaSlot.artist = artist;
            metaSlot.wantCover = wantCover;
            metaSlot.hasReq = true;
            metaSlot.hasResult = false;
        }
        metaSlot.cv.notify_one();
    };

    auto ensureIdentity = [&](const std::wstring& key, const std::wstring& rawAumid,
                              const std::wstring& fallbackName, bool isRunning) -> const CachedAppIdentity& {
        auto it = identityCache.find(key);
        if (it != identityCache.end()) {
            if (!it->second.iconPixels && isRunning && !it->second.triedWhileRunning) {
                it->second.triedWhileRunning = true;
                if (!rawAumid.empty()) {
                    CachedAppIdentity fresh = ResolveMediaAppIdentity(wicFactory.Get(), rawAumid, key);
                    fresh.triedWhileRunning = true;
                    if (fresh.iconPixels) {
                        it->second = std::move(fresh);
                    }
                }
            }
            if (it->second.displayName.empty() && !fallbackName.empty()) {
                it->second.displayName = fallbackName;
            }
            return it->second;
        }
        CachedAppIdentity id = ResolveMediaAppIdentity(wicFactory.Get(), rawAumid, key);
        id.triedWhileRunning = isRunning;
        if (id.displayName.empty() && !fallbackName.empty()) {
            id.displayName = fallbackName;
        }
        return identityCache.emplace(key, std::move(id)).first->second;
    };

    while (true) {
        bool doSessions = false;
        bool doMediaProps = false;
        bool doPlayback = false;
        bool doTimeline = false;
        bool doFallbackMeta = false;
        std::deque<MediaCommand> pendingCmds;
        std::vector<BlockedMediaAppEntry> blockedCopy;

        {
            std::unique_lock<std::mutex> lock(m_wakeMutex);
            auto wakePred = [this]() {
                return m_stop || m_dirtySessions || m_dirtyMediaProps ||
                       m_dirtyPlayback || m_dirtyTimeline || m_dirtyFallbackMeta || !m_commands.empty();
            };

            if (gsmtcHasPlayingAllowed) {
                // Active SMTC player is playing: block indefinitely (0% CPU, zero fallback polling)
                m_wakeCv.wait(lock, wakePred);
            } else if (fallbackActive && cachedIsPlaying) {
                m_wakeCv.wait_for(lock, std::chrono::milliseconds(500), wakePred);
            } else if (netEasePrevKnownRunning) {
                m_wakeCv.wait_for(lock, std::chrono::milliseconds(1500), wakePred);
            } else {
                m_wakeCv.wait_for(lock, std::chrono::milliseconds(3000), wakePred);
            }
            if (m_stop) {
                break;
            }
            doSessions = m_dirtySessions;
            doMediaProps = m_dirtyMediaProps;
            doPlayback = m_dirtyPlayback;
            doTimeline = m_dirtyTimeline;
            doFallbackMeta = m_dirtyFallbackMeta;
            m_dirtySessions = false;
            m_dirtyMediaProps = false;
            m_dirtyPlayback = false;
            m_dirtyTimeline = false;
            m_dirtyFallbackMeta = false;
            blockedCopy = m_blockedApps;
            pendingCmds.swap(m_commands);
        }

        auto isKeyBlocked = [&](const std::wstring& key) -> bool {
            for (const auto& b : blockedCopy) {
                if (b.appKey == key) return true;
            }
            return false;
        };

        auto isSessionMarkedEmpty = [&](const std::wstring& rawAumid) -> bool {
            auto it = sessionHasMedia.find(rawAumid);
            return (it != sessionHasMedia.end() && !it->second);
        };

        if (!lastOwnedAllowedKey.empty() && isKeyBlocked(lastOwnedAllowedKey)) {
            lastOwnedAllowedKey.clear();
        }

        bool sessionChanged = false;
        bool sourcesUpdated = false;
        bool fallbackPublish = false;

        // Probe NetEase non-SMTC window only when idle/paused or re-evaluating sessions
        NetEaseProbeResult ncmProbe{};
        bool ncmAudioQueried = false;
        bool ncmAudioPlaying = false;
        auto queryNcmAudio = [&]() -> bool {
            if (ncmAudioQueried) return ncmAudioPlaying;
            ncmAudioQueried = true;
            const uint64_t nowMs = GetTickCount64();
            bool anyActive = false;
            float maxPeak = 0.0f;
            audioMeter.QueryProcessActivity(L"cloudmusic.exe", anyActive, maxPeak);
            if (anyActive && maxPeak > 0.00025f) {
                fallbackLastSignalMs = nowMs;
                ncmAudioPlaying = true;
            } else if (!anyActive) {
                ncmAudioPlaying = false;
            } else {
                ncmAudioPlaying = (nowMs - fallbackLastSignalMs) < 1200;
            }
            return ncmAudioPlaying;
        };

        if (!gsmtcHasPlayingAllowed || doSessions) {
            ncmProbe = ProbeNetEaseWindow(fallbackExePathCache.empty());
            if (!ncmProbe.exePath.empty()) {
                fallbackExePathCache = ncmProbe.exePath;
            }
            if (!ncmProbe.running) {
                audioMeter.Reset();
            }
            if (ncmProbe.running != netEasePrevKnownRunning) {
                netEasePrevKnownRunning = ncmProbe.running;
                doSessions = true;
            }
            if (!doSessions && !fallbackActive && !gsmtcHasPlayingAllowed &&
                !gsmtcHasCloudMusic && !isKeyBlocked(L"cloudmusic") &&
                ncmProbe.running && ncmProbe.hasTrack) {
                if (queryNcmAudio() || !currentSession) {
                    doSessions = true;
                }
            }
        }

        if (manager && doSessions) {
            try {
                struct SessionCand {
                    GlobalSystemMediaTransportControlsSession session{ nullptr };
                    GlobalSystemMediaTransportControlsSessionPlaybackInfo pb{ nullptr };
                    std::wstring rawAumid;
                    std::wstring key;
                    GlobalSystemMediaTransportControlsSessionPlaybackStatus status =
                        GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed;
                    bool isPlaying = false;
                    bool isClosed = false;
                    bool isBlocked = false;
                    bool isCurSys = false;
                };
                struct LiveAppStat {
                    std::wstring rawAumid;
                    bool isPlaying = false;
                };

                std::vector<SessionCand> cands;
                std::vector<GlobalSystemMediaTransportControlsSession> liveList;
                std::unordered_map<std::wstring, LiveAppStat> runningApps;

                auto appendCand = [&](const GlobalSystemMediaTransportControlsSession& s, bool isCur) -> SessionCand* {
                    if (!s) return nullptr;
                    for (auto& ex : cands) {
                        if (ex.session == s) {
                            if (isCur) ex.isCurSys = true;
                            return &ex;
                        }
                    }
                    SessionCand c{};
                    c.session = s;
                    c.rawAumid = s.SourceAppUserModelId().c_str();
                    c.key = CanonicalMediaAppKey(c.rawAumid);
                    c.isBlocked = isKeyBlocked(c.key);
                    c.isCurSys = isCur;
                    try {
                        c.pb = s.GetPlaybackInfo();
                        if (c.pb) {
                            c.status = c.pb.PlaybackStatus();
                            c.isPlaying = (c.status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing);
                            c.isClosed = (c.status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed);
                        }
                    } catch (...) {
                    }
                    liveList.push_back(s);
                    cands.push_back(std::move(c));
                    SessionCand& ref = cands.back();

                    auto& st = runningApps[ref.key];
                    if (st.rawAumid.empty()) st.rawAumid = ref.rawAumid;
                    st.isPlaying = st.isPlaying || ref.isPlaying;
                    if (std::find(seenOrder.begin(), seenOrder.end(), ref.key) == seenOrder.end() && seenOrder.size() < 24) {
                        seenOrder.push_back(ref.key);
                    }
                    if (!ref.rawAumid.empty()) {
                        seenRawAumid[ref.key] = ref.rawAumid;
                    }
                    return &ref;
                };

                auto sessions = manager.GetSessions();
                const uint32_t sessionCnt = sessions ? sessions.Size() : 0u;
                cands.reserve(sessionCnt + 1);
                liveList.reserve(sessionCnt + 1);
                for (uint32_t idx = 0; idx < sessionCnt; ++idx) {
                    appendCand(sessions.GetAt(idx), false);
                }
                if (auto curSys = manager.GetCurrentSession()) {
                    appendCand(curSys, true);
                }

                syncWatchedSessions(liveList);
                anyGsmtcSessionExists = !cands.empty();
                gsmtcHasCloudMusic = (runningApps.find(L"cloudmusic") != runningApps.end());

                const bool ncmBlocked = isKeyBlocked(L"cloudmusic");
                const bool ncmEligible = (!gsmtcHasCloudMusic && !ncmBlocked && ncmProbe.running && ncmProbe.hasTrack);
                if (ncmEligible) {
                    queryNcmAudio();
                }

                // 6-Tier Deterministic Arbitration across allowed SMTC candidates + eligible non-SMTC NetEase
                const SessionCand* chosenCand = nullptr;
                bool wantFallbackWinner = false;

                // Tier 1: Windows CurrentSession if allowed, non-closed, and Playing
                for (const auto& c : cands) {
                    if (!c.isBlocked && !c.isClosed && c.isCurSys && c.isPlaying) {
                        chosenCand = &c;
                        break;
                    }
                }
                // Tier 2: Currently active owner if still Playing and allowed
                if (!chosenCand) {
                    if (!fallbackActive && currentSession) {
                        for (const auto& c : cands) {
                            if (!c.isBlocked && !c.isClosed && c.session == currentSession && c.isPlaying) {
                                chosenCand = &c;
                                break;
                            }
                        }
                    } else if (fallbackActive && ncmEligible && ncmAudioPlaying) {
                        wantFallbackWinner = true;
                    }
                }
                // Tier 3: Any other allowed SMTC candidate currently Playing (prefer lastOwnedAllowedKey on ties)
                if (!chosenCand && !wantFallbackWinner) {
                    for (const auto& c : cands) {
                        if (!c.isBlocked && !c.isClosed && c.isPlaying) {
                            if (!chosenCand || (!lastOwnedAllowedKey.empty() && c.key == lastOwnedAllowedKey)) {
                                chosenCand = &c;
                                if (!lastOwnedAllowedKey.empty() && c.key == lastOwnedAllowedKey) {
                                    break;
                                }
                            }
                        }
                    }
                }
                // Tier 4: Eligible non-SMTC NetEase actively outputting audio
                if (!chosenCand && !wantFallbackWinner && ncmEligible && ncmAudioPlaying) {
                    wantFallbackWinner = true;
                }
                // Tier 5: Sticky paused continuity for lastOwnedAllowedKey
                if (!chosenCand && !wantFallbackWinner && !lastOwnedAllowedKey.empty()) {
                    if (lastOwnedAllowedKey == L"cloudmusic" && ncmEligible) {
                        wantFallbackWinner = true;
                    } else {
                        for (const auto& c : cands) {
                            if (!c.isBlocked && !c.isClosed && c.key == lastOwnedAllowedKey &&
                                (c.status != GlobalSystemMediaTransportControlsSessionPlaybackStatus::Stopped ||
                                 !isSessionMarkedEmpty(c.rawAumid))) {
                                chosenCand = &c;
                                break;
                            }
                        }
                    }
                }
                // Tier 6: Deterministic paused fallback discovery
                if (!chosenCand && !wantFallbackWinner) {
                    // 6a: Allowed curSys with media & not stopped
                    for (const auto& c : cands) {
                        if (!c.isBlocked && !c.isClosed && c.isCurSys &&
                            !isSessionMarkedEmpty(c.rawAumid) &&
                            c.status != GlobalSystemMediaTransportControlsSessionPlaybackStatus::Stopped) {
                            chosenCand = &c;
                            break;
                        }
                    }
                    // 6b: First allowed SMTC candidate with media & not stopped
                    if (!chosenCand) {
                        for (const auto& c : cands) {
                            if (!c.isBlocked && !c.isClosed &&
                                !isSessionMarkedEmpty(c.rawAumid) &&
                                c.status != GlobalSystemMediaTransportControlsSessionPlaybackStatus::Stopped) {
                                chosenCand = &c;
                                break;
                            }
                        }
                    }
                    // 6c: Eligible non-SMTC NetEase with parsed track
                    if (!chosenCand && ncmEligible) {
                        wantFallbackWinner = true;
                    }
                    // 6d: Any remaining allowed non-closed SMTC candidate
                    if (!chosenCand && !wantFallbackWinner) {
                        for (const auto& c : cands) {
                            if (!c.isBlocked && !c.isClosed) {
                                chosenCand = &c;
                                break;
                            }
                        }
                    }
                }

                // Track whether an alternative non-empty allowed source exists (prevents spin-loop on lone empty tabs)
                hasOtherEligibleNonEmpty = false;
                if (chosenCand) {
                    if (ncmEligible) {
                        hasOtherEligibleNonEmpty = true;
                    } else {
                        for (const auto& c : cands) {
                            if (c.session != chosenCand->session && !c.isBlocked && !c.isClosed &&
                                !isSessionMarkedEmpty(c.rawAumid)) {
                                hasOtherEligibleNonEmpty = true;
                                break;
                            }
                        }
                    }
                }

                // Include non-SMTC NetEase Cloud Music in Settings -> 媒体来源控制 cleanly
                if (!gsmtcHasCloudMusic && ncmProbe.running) {
                    const std::wstring ncmRaw = !fallbackExePathCache.empty() ? fallbackExePathCache : L"cloudmusic.exe";
                    runningApps[L"cloudmusic"] = LiveAppStat{ ncmRaw, (wantFallbackWinner || fallbackActive) && ncmAudioPlaying };
                    if (std::find(seenOrder.begin(), seenOrder.end(), L"cloudmusic") == seenOrder.end() && seenOrder.size() < 24) {
                        seenOrder.push_back(L"cloudmusic");
                    }
                    seenRawAumid[L"cloudmusic"] = ncmRaw;
                }

                // Rebuild stable ordered MediaSourceItem list
                std::vector<MediaSourceItem> nextSources;
                auto appendSource = [&](const std::wstring& key, const std::wstring& raw, const std::wstring& fallbackDisp,
                                        bool running, bool playing, bool blocked) {
                    for (const auto& ex : nextSources) {
                        if (ex.appKey == key) return;
                    }
                    const auto& id = ensureIdentity(key, raw, fallbackDisp, running);
                    MediaSourceItem item{};
                    item.appKey = key;
                    item.rawAumid = raw;
                    item.displayName = id.displayName.empty() ? fallbackDisp : id.displayName;
                    item.isRunning = running;
                    item.isPlaying = playing;
                    item.isBlocked = blocked;
                    item.iconPixels = id.iconPixels;
                    item.iconWidth = id.iconW;
                    item.iconHeight = id.iconH;
                    nextSources.push_back(std::move(item));
                };

                for (const auto& key : seenOrder) {
                    auto itRun = runningApps.find(key);
                    if (itRun == runningApps.end()) continue;
                    appendSource(key, itRun->second.rawAumid, {}, true, itRun->second.isPlaying, isKeyBlocked(key));
                }
                for (const auto& blk : blockedCopy) {
                    if (runningApps.find(blk.appKey) != runningApps.end()) continue;
                    const std::wstring raw = !blk.rawAumid.empty()
                        ? blk.rawAumid
                        : (seenRawAumid.count(blk.appKey) ? seenRawAumid[blk.appKey] : L"");
                    appendSource(blk.appKey, raw, blk.displayName, false, false, true);
                }
                for (const auto& key : seenOrder) {
                    if (runningApps.find(key) != runningApps.end()) continue;
                    const std::wstring raw = seenRawAumid.count(key) ? seenRawAumid[key] : L"";
                    appendSource(key, raw, {}, false, false, isKeyBlocked(key));
                }

                {
                    std::lock_guard<std::mutex> lock(m_snapMutex);
                    m_knownSources = std::move(nextSources);
                }
                sourcesUpdated = true;

                // Apply winning session without redundant GetPlaybackInfo() RPCs
                auto applyPlaybackInfo = [&](const GlobalSystemMediaTransportControlsSessionPlaybackInfo& pb) {
                    if (!pb) return;
                    const auto status = pb.PlaybackStatus();
                    if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {
                        setPlayingState(true);
                        gsmtcHasPlayingAllowed = true;
                    } else if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Changing) {
                        // Ignore transient buffering/track-switch status so icon never flickers
                    } else {
                        setPlayingState(false);
                        gsmtcHasPlayingAllowed = false;
                    }
                    if (auto ctrls = pb.Controls()) {
                        cachedCanPrev = ctrls.IsPreviousEnabled();
                        cachedCanNext = ctrls.IsNextEnabled();
                        cachedCanPlayPause = ctrls.IsPlayPauseToggleEnabled() || ctrls.IsPlayEnabled() || ctrls.IsPauseEnabled();
                    }
                };

                if (chosenCand) {
                    if (fallbackActive) {
                        fallbackActive = false;
                        ++fallbackMetaReqSeq;
                    }
                    if (chosenCand->session != currentSession) {
                        bindSession(chosenCand->session);
                        resetSessionCache();
                        currentSessionKey = chosenCand->key;
                        currentRawAumid = chosenCand->rawAumid;
                        sessionChanged = true;
                        doMediaProps = true;
                        doTimeline = true;
                        if (chosenCand->pb) {
                            applyPlaybackInfo(chosenCand->pb);
                            doPlayback = false;
                        } else {
                            doPlayback = true;
                        }
                    } else {
                        gsmtcHasPlayingAllowed = chosenCand->isPlaying;
                        if (doPlayback && chosenCand->pb) {
                            applyPlaybackInfo(chosenCand->pb);
                            doPlayback = false;
                            sessionChanged = true; // Force publish with updated playback status
                        }
                    }
                } else if (wantFallbackWinner) {
                    if (currentSession) {
                        bindSession(nullptr);
                        resetSessionCache();
                        currentSessionKey.clear();
                        currentRawAumid.clear();
                    }
                    gsmtcHasPlayingAllowed = false;
                } else {
                    if (currentSession) {
                        bindSession(nullptr);
                        resetSessionCache();
                        currentSessionKey.clear();
                        currentRawAumid.clear();
                        sessionChanged = true;
                    }
                    gsmtcHasPlayingAllowed = false;
                }
            } catch (const winrt::hresult_error& e) {
                Log::Warn(L"GSMTC get session error: 0x%08X", static_cast<unsigned>(e.code().value));
            } catch (...) {
                Log::Warn(L"GSMTC get session unknown error");
            }
        }

        // Evaluate non-SMTC NetEase Cloud Music fallback when no allowed SMTC session owns playback
        const bool ncmBlocked = isKeyBlocked(L"cloudmusic");
        const bool ncmEligible = (!gsmtcHasCloudMusic && !gsmtcHasPlayingAllowed && !ncmBlocked && ncmProbe.running && ncmProbe.hasTrack);
        if (ncmEligible && !currentSession) {
            queryNcmAudio();
            const uint64_t nowMs = GetTickCount64();
            if (!fallbackActive) {
                resetSessionCache();
                fallbackActive = true;
                cachedAppName = L"网易云音乐";
                cachedCanPrev = true;
                cachedCanNext = true;
                cachedCanPlayPause = true;
                cachedIsPlaying = ncmAudioPlaying;
                cachedPositionMs = 0;
                cachedSampleQpc = QueryQpcNow();
                cachedTitle = ncmProbe.title;
                cachedArtist = ncmProbe.artist;
                lastOwnedAllowedKey = L"cloudmusic";
                requestFallbackMeta(cachedTitle, cachedArtist, true);
                fallbackPublish = true;
                Log::Info(L"MediaService: NetEase non-SMTC fallback active ('%s' - '%s')",
                          cachedTitle.c_str(), cachedArtist.c_str());
            } else {
                if (ncmProbe.title != cachedTitle || ncmProbe.artist != cachedArtist) {
                    cachedTitle = ncmProbe.title;
                    cachedArtist = ncmProbe.artist;
                    cachedAlbum.clear();
                    cachedDurationMs = 0;
                    cachedPositionMs = 0;
                    cachedSampleQpc = QueryQpcNow();
                    clearCover();
                    if (ncmAudioPlaying) {
                        cachedIsPlaying = true;
                    }
                    requestFallbackMeta(cachedTitle, cachedArtist, true);
                    fallbackPublish = true;
                }
                if (nowMs >= fallbackPlayGuardUntilMs && ncmAudioPlaying != cachedIsPlaying) {
                    if (cachedIsPlaying && cachedSampleQpc > 0) {
                        const int64_t elapsedMs = ((QueryQpcNow() - cachedSampleQpc) * 1000) / QueryQpcFreq();
                        if (elapsedMs > 0) cachedPositionMs += elapsedMs;
                        if (cachedDurationMs > 0) cachedPositionMs = std::min(cachedPositionMs, cachedDurationMs);
                    }
                    cachedSampleQpc = QueryQpcNow();
                    cachedIsPlaying = ncmAudioPlaying;
                    fallbackPublish = true;
                }
            }
        } else if (fallbackActive) {
            fallbackActive = false;
            ++fallbackMetaReqSeq;
            resetSessionCache();
            fallbackPublish = true;
            if (!currentSession) {
                std::lock_guard<std::mutex> lock(m_wakeMutex);
                m_dirtySessions = true;
            }
        }

        // Apply completed async cover/duration metadata for non-SMTC fallback
        // (or online duration lookup for SMTC players that do not publish a timeline)
        if (doFallbackMeta && (fallbackActive || currentSession)) {
            FallbackTrackMeta doneMeta{};
            bool gotMeta = false;
            {
                std::lock_guard<std::mutex> lk(metaSlot.mtx);
                if (metaSlot.hasResult && metaSlot.result.reqId == fallbackMetaReqSeq) {
                    doneMeta = std::move(metaSlot.result);
                    metaSlot.hasResult = false;
                    gotMeta = true;
                }
            }
            if (gotMeta && !fallbackActive) {
                if (cachedDurationMs <= 0 && doneMeta.durationMs > 0) {
                    cachedDurationMs = doneMeta.durationMs;
                    if (cachedPositionMs > cachedDurationMs) cachedPositionMs = cachedDurationMs;
                    fallbackPublish = true;
                }
            } else if (gotMeta) {
                if (!doneMeta.album.empty()) cachedAlbum = std::move(doneMeta.album);
                if (doneMeta.durationMs > 0) cachedDurationMs = doneMeta.durationMs;
                if (doneMeta.coverPixels) {
                    cachedCover = std::move(doneMeta.coverPixels);
                    cachedCoverW = doneMeta.coverW;
                    cachedCoverH = doneMeta.coverH;
                    cachedHasAccent = doneMeta.hasAccent;
                    cachedAccent = doneMeta.accent;
                    currentCoverHash = doneMeta.coverHash;
                    ++coverVersion;
                }
                fallbackPublish = true;
            }
        }

        bool ranTogglePlayPause = false;
        while (!pendingCmds.empty()) {
            MediaCommand cmd = pendingCmds.front();
            pendingCmds.pop_front();
            if (fallbackActive) {
                SendFallbackMediaCommand(ncmProbe.hwnd, cmd, anyGsmtcSessionExists);
                const uint64_t nowMs = GetTickCount64();
                if (cmd == MediaCommand::TogglePlayPause) {
                    if (cachedIsPlaying && cachedSampleQpc > 0) {
                        const int64_t elapsedMs = ((QueryQpcNow() - cachedSampleQpc) * 1000) / QueryQpcFreq();
                        if (elapsedMs > 0) cachedPositionMs += elapsedMs;
                        if (cachedDurationMs > 0) cachedPositionMs = std::min(cachedPositionMs, cachedDurationMs);
                    }
                    cachedSampleQpc = QueryQpcNow();
                    cachedIsPlaying = !cachedIsPlaying;
                    if (cachedIsPlaying) fallbackLastSignalMs = nowMs;
                    fallbackPlayGuardUntilMs = nowMs + 650;
                    fallbackPublish = true;
                } else if (cmd == MediaCommand::Next || cmd == MediaCommand::Previous) {
                    fallbackPlayGuardUntilMs = nowMs + 500;
                }
                continue;
            }
            if (!currentSession) {
                continue;
            }
            try {
                switch (cmd) {
                case MediaCommand::TogglePlayPause: {
                    ranTogglePlayPause = true;
                    bool ok = false;
                    auto pb = currentSession.GetPlaybackInfo();
                    auto ctrls = pb ? pb.Controls() : nullptr;
                    const bool playing = pb && (pb.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing);
                    if (ctrls && ctrls.IsPlayPauseToggleEnabled()) {
                        ok = AwaitBoolOp(currentSession.TryTogglePlayPauseAsync());
                    }
                    if (!ok) {
                        if (playing && ctrls && ctrls.IsPauseEnabled()) {
                            ok = AwaitBoolOp(currentSession.TryPauseAsync());
                        } else if (!playing && ctrls && ctrls.IsPlayEnabled()) {
                            ok = AwaitBoolOp(currentSession.TryPlayAsync());
                        } else {
                            AwaitBoolOp(currentSession.TryTogglePlayPauseAsync());
                        }
                    }
                    break;
                }
                case MediaCommand::Next:
                    AwaitBoolOp(currentSession.TrySkipNextAsync());
                    break;
                case MediaCommand::Previous:
                    AwaitBoolOp(currentSession.TrySkipPreviousAsync());
                    break;
                }
            } catch (const winrt::hresult_error& e) {
                Log::Warn(L"GSMTC command failed: 0x%08X", static_cast<unsigned>(e.code().value));
            } catch (...) {
                Log::Warn(L"GSMTC command unknown error");
            }
        }

        // Only skip stale pre-command PlaybackInfo poll right after TogglePlayPause; never drop MediaPropertiesChanged
        if (ranTogglePlayPause && !sessionChanged) {
            doPlayback = false;
        }

        if (sessionChanged || doMediaProps || doPlayback || doTimeline || fallbackPublish) {
            bool publish = sessionChanged || fallbackPublish;
            bool sessionHealthy = true;

            if (!fallbackActive && currentSession) {
                try {
                    if (cachedAppName.empty()) {
                        cachedAppName = MapAppName(currentRawAumid.empty()
                            ? std::wstring(currentSession.SourceAppUserModelId().c_str())
                            : currentRawAumid);
                    }

                    if (doPlayback) {
                        auto pb = currentSession.GetPlaybackInfo();
                        if (pb) {
                            const auto status = pb.PlaybackStatus();
                            if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {
                                setPlayingState(true);
                                gsmtcHasPlayingAllowed = true;
                            } else if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Changing) {
                                // Ignore transient buffering/track-switch status so icon never flickers
                            } else {
                                setPlayingState(false);
                                gsmtcHasPlayingAllowed = false;
                            }
                            if (auto ctrls = pb.Controls()) {
                                cachedCanPrev = ctrls.IsPreviousEnabled();
                                cachedCanNext = ctrls.IsNextEnabled();
                                cachedCanPlayPause = ctrls.IsPlayPauseToggleEnabled() || ctrls.IsPlayEnabled() || ctrls.IsPauseEnabled();
                            }
                            if (!currentSessionKey.empty()) {
                                std::lock_guard<std::mutex> lock(m_snapMutex);
                                for (auto& src : m_knownSources) {
                                    if (src.appKey == currentSessionKey) {
                                        src.isPlaying = cachedIsPlaying;
                                        break;
                                    }
                                }
                            }
                            publish = true;
                        }
                    }

                    bool trackChanged = false;
                    if (doMediaProps) {
                        auto propsOp = currentSession.TryGetMediaPropertiesAsync();
                        if (propsOp.wait_for(std::chrono::milliseconds(1500)) == winrt::Windows::Foundation::AsyncStatus::Completed) {
                            auto props = propsOp.GetResults();
                            if (props) {
                                const std::wstring newTitle = props.Title().c_str();
                                const std::wstring newArtist = props.Artist().c_str();
                                const std::wstring newAlbum = props.AlbumTitle().c_str();

                                const bool hasMeta = (!newTitle.empty() || !newArtist.empty());
                                if (!currentRawAumid.empty()) {
                                    sessionHasMedia[currentRawAumid] = hasMeta;
                                }
                                if (hasMeta && !currentSessionKey.empty()) {
                                    lastOwnedAllowedKey = currentSessionKey;
                                } else if (!hasMeta && !cachedIsPlaying && hasOtherEligibleNonEmpty) {
                                    hasOtherEligibleNonEmpty = false;
                                    std::lock_guard<std::mutex> lock(m_wakeMutex);
                                    m_dirtySessions = true;
                                }

                                trackChanged = (newTitle != cachedTitle || newArtist != cachedArtist);
                                if (trackChanged) {
                                    const bool confirmedSameAlbum = !newAlbum.empty() && (newAlbum == cachedAlbum);
                                    stalePrevAlbumCoverHash = confirmedSameAlbum ? 0 : currentCoverHash;
                                    cachedTitle = newTitle;
                                    cachedArtist = newArtist;
                                    cachedAlbum = newAlbum;
                                    doTimeline = true;
                                    // New track: forget previous timeline sample so the next read is re-evaluated,
                                    // drop the previous track's duration and invalidate in-flight duration lookups.
                                    tlTrackChangeTick = GetTickCount64();
                                    tlLastLuTicks = kTlUnset;
                                    tlLastRelMs = kTlUnset;
                                    tlLastDurMs = kTlUnset;
                                    cachedDurationMs = 0;
                                    smtcMetaReqKey.clear();
                                    ++fallbackMetaReqSeq;
                                } else if (newAlbum != cachedAlbum) {
                                    cachedAlbum = newAlbum;
                                }

                                if (auto thumb = props.Thumbnail()) {
                                    uint64_t streamHash = 0;
                                    if (ReadThumbnailBytes(thumb, encodedBuf, streamHash)) {
                                        if (stalePrevAlbumCoverHash != 0 && streamHash == stalePrevAlbumCoverHash) {
                                            clearCover();
                                        } else if (streamHash != currentCoverHash || !cachedCover) {
                                            stalePrevAlbumCoverHash = 0;
                                            std::shared_ptr<std::vector<uint8_t>> newPixels;
                                            uint32_t newW = 0, newH = 0;
                                            bool newHasAccent = false;
                                            D2D1_COLOR_F newAccent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
                                            if (DecodeThumbnailFromMemory(
                                                encodedBuf.data(), encodedBuf.size(), wicFactory.Get(),
                                                newPixels, newW, newH, newHasAccent, newAccent
                                            )) {
                                                cachedCover = std::move(newPixels);
                                                cachedCoverW = newW;
                                                cachedCoverH = newH;
                                                cachedHasAccent = newHasAccent;
                                                cachedAccent = newAccent;
                                                currentCoverHash = streamHash;
                                                ++coverVersion;
                                            } else if (trackChanged) {
                                                clearCover();
                                            }
                                        }
                                    } else if (trackChanged) {
                                        clearCover();
                                    }
                                } else if (cachedCover || trackChanged) {
                                    clearCover();
                                }

                                publish = true;
                            }
                        } else {
                            propsOp.Cancel();
                            Log::Warn(L"GSMTC TryGetMediaPropertiesAsync timed out");
                        }
                    }

                    if (doTimeline) {
                        auto tl = currentSession.GetTimelineProperties();
                        if (tl) {
                            using std::chrono::duration_cast;
                            using std::chrono::milliseconds;
                            constexpr int64_t kDayMs = 24LL * 3600 * 1000;
                            const int64_t startMs = duration_cast<milliseconds>(tl.StartTime()).count();
                            const int64_t endMs = duration_cast<milliseconds>(tl.EndTime()).count();
                            const int64_t maxSeekMs = duration_cast<milliseconds>(tl.MaxSeekTime()).count();
                            const int64_t rawPosMs = duration_cast<milliseconds>(tl.Position()).count();
                            const auto lastUpdated = tl.LastUpdatedTime();
                            const int64_t luTicks = static_cast<int64_t>(lastUpdated.time_since_epoch().count());
                            const int64_t luAgeMs = duration_cast<milliseconds>(winrt::clock::now() - lastUpdated).count();
                            // Unset LastUpdatedTime is 1601-01-01 (ticks 0) -> invalid; allow tiny clock skew
                            const bool luValid = (luTicks > 0 && luAgeMs > -2000 && luAgeMs < 6LL * 3600 * 1000);

                            const int64_t startBase = std::max<int64_t>(0, startMs);
                            int64_t tlDur = 0;
                            if (endMs > startBase) {
                                tlDur = endMs - startBase;
                            } else if (maxSeekMs > startBase + 1000) {
                                tlDur = maxSeekMs - startBase;
                            }
                            if (tlDur < 1000 || tlDur > kDayMs) tlDur = 0;
                            const int64_t tlRel = std::max<int64_t>(0, rawPosMs - ((rawPosMs >= startBase) ? startBase : 0));

                            const bool degenerate = (tlRel <= 0 && tlDur <= 0);
                            const bool sane = (tlRel < kDayMs) && !(tlDur > 0 && tlRel > tlDur + 2000);
                            const bool fresh = (luTicks != tlLastLuTicks || tlRel != tlLastRelMs || tlDur != tlLastDurMs);
                            tlLastLuTicks = luTicks;
                            tlLastRelMs = tlRel;
                            tlLastDurMs = tlDur;

                            const bool bindMode = tlBindPending;
                            tlBindPending = false;
                            const bool newTrack = trackChanged && !bindMode;
                            // On a track switch only trust a timeline the player refreshed around the switch;
                            // otherwise it still describes the previous track.
                            const bool recentForTrack = luValid && luAgeMs <= 3000;
                            const bool trustSample = fresh && sane && (bindMode || !newTrack || recentForTrack);
                            const int64_t localNow = localPositionNow();
                            const uint64_t nowTick = GetTickCount64();

                            if (trustSample && tlDur > 0) {
                                cachedDurationMs = tlDur;
                            }

                            bool acceptPos = false;
                            if (trustSample && !degenerate) {
                                if (bindMode || newTrack || tlRel > 0 || tlPosEverNonZero) {
                                    acceptPos = true;
                                } else {
                                    // Provider has only ever reported Position=0 (duration-only timeline):
                                    // treat 0 as real only near a track start or a loop restart.
                                    acceptPos = (localNow < 3000) ||
                                                (nowTick - tlTrackChangeTick < 5000) ||
                                                (cachedDurationMs > 0 && localNow >= cachedDurationMs - 3000);
                                }
                            }

                            if (acceptPos) {
                                int64_t posMs = tlRel;
                                if (cachedIsPlaying && luValid && luAgeMs > 0) {
                                    posMs += luAgeMs;
                                }
                                if (cachedDurationMs > 0) {
                                    posMs = std::min(posMs, cachedDurationMs);
                                }
                                cachedPositionMs = std::max<int64_t>(0, posMs);
                                cachedSampleQpc = QueryQpcNow();
                                if (tlRel > 0) tlPosEverNonZero = true;
                            } else {
                                if (newTrack) {
                                    // Track switched without a usable timeline: restart the local clock at 0
                                    cachedPositionMs = 0;
                                    cachedSampleQpc = QueryQpcNow();
                                } else if (cachedSampleQpc == 0) {
                                    cachedSampleQpc = QueryQpcNow();
                                }
                            }
                            publish = true;
                        }
                    }

                    // Player did not publish a duration: look it up online (duration only, no cover download)
                    // so the progress bar works and lyrics matching gets a duration hint.
                    if (cachedDurationMs <= 0 && !cachedTitle.empty()) {
                        const std::wstring metaKey = cachedTitle + L"\n" + cachedArtist;
                        if (metaKey != smtcMetaReqKey) {
                            smtcMetaReqKey = metaKey;
                            requestFallbackMeta(cachedTitle, cachedArtist, false);
                        }
                    }
                } catch (const winrt::hresult_error& e) {
                    Log::Warn(L"GSMTC poll error: 0x%08X %s", static_cast<unsigned>(e.code().value), e.message().c_str());
                    sessionHealthy = false;
                    publish = true;
                } catch (...) {
                    Log::Warn(L"GSMTC poll unknown error");
                    sessionHealthy = false;
                    publish = true;
                }
            }

            if (publish) {
                if (fallbackActive) {
                    std::lock_guard<std::mutex> lock(m_snapMutex);
                    for (auto& src : m_knownSources) {
                        if (src.appKey == L"cloudmusic") {
                            src.isRunning = true;
                            src.isPlaying = cachedIsPlaying;
                            break;
                        }
                    }
                }
                MediaSnapshot nextSnap{};
                const bool hasVisibleTrack = (!cachedTitle.empty() || !cachedArtist.empty() || cachedIsPlaying);
                if ((currentSession || fallbackActive) && sessionHealthy && hasVisibleTrack) {
                    nextSnap.hasSession = true;
                    nextSnap.appName = cachedAppName;
                    nextSnap.title = cachedTitle;
                    nextSnap.artist = cachedArtist;
                    nextSnap.album = cachedAlbum;
                    nextSnap.isPlaying = cachedIsPlaying;
                    nextSnap.canPrev = cachedCanPrev;
                    nextSnap.canNext = cachedCanNext;
                    nextSnap.canPlayPause = cachedCanPlayPause;
                    nextSnap.durationMs = cachedDurationMs;
                    nextSnap.positionMs = cachedPositionMs;
                    nextSnap.sampleQpc = cachedSampleQpc;
                    nextSnap.coverPixels = cachedCover;
                    nextSnap.coverWidth = cachedCoverW;
                    nextSnap.coverHeight = cachedCoverH;
                    nextSnap.hasAccent = cachedHasAccent;
                    nextSnap.accentColor = cachedAccent;
                    nextSnap.coverVersion = coverVersion;
                }
                nextSnap.version = ++snapVersion;
                {
                    std::lock_guard<std::mutex> lock(m_snapMutex);
                    m_snapshot = std::move(nextSnap);
                }
                if (m_notifyHwnd) {
                    PostMessageW(m_notifyHwnd, WM_APP_MEDIA, 0, 0);
                }
                sourcesUpdated = false;
            }
        }

        if (sourcesUpdated && m_notifyHwnd) {
            PostMessageW(m_notifyHwnd, WM_APP_MEDIA, 0, 0);
        }
    }

    {
        std::lock_guard<std::mutex> lk(metaSlot.mtx);
        metaSlot.stop = true;
    }
    metaSlot.cv.notify_all();
    if (metaSlot.worker.joinable()) {
        metaSlot.worker.join();
    }
    audioMeter.Reset();
    clearWatchedSessions();
    revokeSessionEvents();
    if (manager) {
        try {
            if (tokCurrentChanged) manager.CurrentSessionChanged(tokCurrentChanged);
            if (tokSessionsChanged) manager.SessionsChanged(tokSessionsChanged);
        } catch (...) {
        }
    }
    wicFactory.Reset();
    winrt::uninit_apartment();
}

} // namespace yland
