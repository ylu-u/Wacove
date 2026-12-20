#include "NotificationService.h"
#include "Log.h"
#include "NotchWindow.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <deque>
#include <utility>

namespace yland {

namespace {

using Microsoft::WRL::ComPtr;

// Dynamic bindings to built-in Windows System32\winsqlite3.dll (zero external runtime dependency)
struct SqliteApi {
    HMODULE dll = nullptr;
    int (__cdecl* open_v2)(const char*, void**, int, const char*) = nullptr;
    int (__cdecl* close)(void*) = nullptr;
    int (__cdecl* busy_timeout)(void*, int) = nullptr;
    int (__cdecl* prepare_v2)(void*, const char*, int, void**, const char**) = nullptr;
    int (__cdecl* bind_int64)(void*, int, int64_t) = nullptr;
    int (__cdecl* step)(void*) = nullptr;
    int (__cdecl* finalize)(void*) = nullptr;
    int64_t (__cdecl* column_int64)(void*, int) = nullptr;
    const unsigned char* (__cdecl* column_text)(void*, int) = nullptr;
    const void* (__cdecl* column_blob)(void*, int) = nullptr;
    int (__cdecl* column_bytes)(void*, int) = nullptr;

    bool Load() {
        dll = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) {
            dll = LoadLibraryW(L"winsqlite3.dll");
        }
        if (!dll) {
            return false;
        }
        auto loadSym = [&](auto& fn, const char* name) -> bool {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(dll, name));
            return fn != nullptr;
        };
        return loadSym(open_v2, "sqlite3_open_v2") &&
               loadSym(close, "sqlite3_close") &&
               loadSym(busy_timeout, "sqlite3_busy_timeout") &&
               loadSym(prepare_v2, "sqlite3_prepare_v2") &&
               loadSym(bind_int64, "sqlite3_bind_int64") &&
               loadSym(step, "sqlite3_step") &&
               loadSym(finalize, "sqlite3_finalize") &&
               loadSym(column_int64, "sqlite3_column_int64") &&
               loadSym(column_text, "sqlite3_column_text") &&
               loadSym(column_blob, "sqlite3_column_blob") &&
               loadSym(column_bytes, "sqlite3_column_bytes");
    }

    void Unload() {
        if (dll) {
            FreeLibrary(dll);
            dll = nullptr;
        }
    }
};

constexpr int kSqliteOk = 0;
constexpr int kSqliteRow = 100;
constexpr int kSqliteOpenReadOnly = 1;

std::wstring Utf8ToWide(const char* data, int len) {
    if (!data || len <= 0) {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, data, len, nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, data, len, out.data(), needed);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring ToLowerW(std::wstring s) {
    for (auto& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

std::wstring SanitizeSingleLine(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    bool prevSpace = true;
    for (wchar_t ch : s) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t' || ch == L' ') {
            if (!prevSpace) {
                out.push_back(L' ');
                prevSpace = true;
            }
        } else if (ch >= 0x20) {
            out.push_back(ch);
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == L' ') {
        out.pop_back();
    }
    return out;
}

std::wstring DecodeXmlEntities(const std::wstring& src) {
    std::wstring out;
    out.reserve(src.size());
    for (size_t i = 0; i < src.size(); ++i) {
        if (src[i] == L'&') {
            const size_t semi = src.find(L';', i + 1);
            if (semi != std::wstring::npos && semi - i <= 10) {
                const std::wstring ent = src.substr(i + 1, semi - i - 1);
                if (ent == L"amp") { out.push_back(L'&'); i = semi; continue; }
                if (ent == L"lt") { out.push_back(L'<'); i = semi; continue; }
                if (ent == L"gt") { out.push_back(L'>'); i = semi; continue; }
                if (ent == L"quot") { out.push_back(L'"'); i = semi; continue; }
                if (ent == L"apos") { out.push_back(L'\''); i = semi; continue; }
                if (!ent.empty() && ent[0] == L'#') {
                    uint32_t cp = 0;
                    if (ent.size() > 2 && (ent[1] == L'x' || ent[1] == L'X')) {
                        cp = wcstoul(ent.c_str() + 2, nullptr, 16);
                    } else if (ent.size() > 1) {
                        cp = wcstoul(ent.c_str() + 1, nullptr, 10);
                    }
                    if (cp >= 0x20 && cp <= 0xFFFF) {
                        out.push_back(static_cast<wchar_t>(cp));
                        i = semi;
                        continue;
                    } else if (cp > 0xFFFF && cp <= 0x10FFFF) {
                        cp -= 0x10000;
                        out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
                        out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
                        i = semi;
                        continue;
                    }
                }
            }
        }
        out.push_back(src[i]);
    }
    return out;
}

std::wstring ExtractXmlAttribute(const std::wstring& tag, const wchar_t* attrName) {
    const std::wstring key = std::wstring(attrName) + L"=";
    const std::wstring lowTag = ToLowerW(tag);
    const std::wstring lowKey = ToLowerW(key);
    size_t pos = 0;
    while ((pos = lowTag.find(lowKey, pos)) != std::wstring::npos) {
        if (pos > 0 && !std::iswspace(lowTag[pos - 1]) && lowTag[pos - 1] != L'<') {
            pos += lowKey.size();
            continue;
        }
        size_t valStart = pos + lowKey.size();
        if (valStart >= tag.size()) {
            break;
        }
        const wchar_t quote = tag[valStart];
        if (quote != L'"' && quote != L'\'') {
            pos = valStart;
            continue;
        }
        ++valStart;
        const size_t valEnd = tag.find(quote, valStart);
        if (valEnd == std::wstring::npos) {
            break;
        }
        return DecodeXmlEntities(tag.substr(valStart, valEnd - valStart));
    }
    return {};
}

void ParseToastXml(
    const std::wstring& xml,
    std::vector<std::wstring>& outTexts,
    std::wstring& outImageSrc,
    bool& outIsAvatar
) {
    outTexts.clear();
    outImageSrc.clear();
    outIsAvatar = false;
    if (xml.empty()) {
        return;
    }

    const std::wstring low = ToLowerW(xml);

    // Extract <text ...>...</text> elements (skip attribution footer lines)
    size_t pos = 0;
    while ((pos = low.find(L"<text", pos)) != std::wstring::npos) {
        const size_t afterName = pos + 5;
        if (afterName < low.size() && !std::iswspace(low[afterName]) && low[afterName] != L'>' && low[afterName] != L'/') {
            pos = afterName;
            continue;
        }
        const size_t tagEnd = xml.find(L'>', pos);
        if (tagEnd == std::wstring::npos) {
            break;
        }
        if (tagEnd > pos && xml[tagEnd - 1] == L'/') {
            pos = tagEnd + 1;
            continue;
        }
        const std::wstring openTag = xml.substr(pos, tagEnd - pos + 1);
        const std::wstring placement = ToLowerW(ExtractXmlAttribute(openTag, L"placement"));
        const size_t closePos = low.find(L"</text>", tagEnd + 1);
        if (closePos == std::wstring::npos) {
            break;
        }
        if (placement != L"attribution") {
            const std::wstring inner = SanitizeSingleLine(DecodeXmlEntities(xml.substr(tagEnd + 1, closePos - tagEnd - 1)));
            if (!inner.empty()) {
                outTexts.push_back(inner);
            }
        }
        pos = closePos + 7;
    }

    // Extract <image ... src="..." /> preferring appLogoOverride (sender avatar / brand override)
    std::wstring fallbackImg;
    pos = 0;
    while ((pos = low.find(L"<image", pos)) != std::wstring::npos) {
        const size_t afterName = pos + 6;
        if (afterName < low.size() && !std::iswspace(low[afterName]) && low[afterName] != L'>' && low[afterName] != L'/') {
            pos = afterName;
            continue;
        }
        const size_t tagEnd = xml.find(L'>', pos);
        if (tagEnd == std::wstring::npos) {
            break;
        }
        const std::wstring tag = xml.substr(pos, tagEnd - pos + 1);
        const std::wstring src = ExtractXmlAttribute(tag, L"src");
        const std::wstring placement = ToLowerW(ExtractXmlAttribute(tag, L"placement"));
        if (!src.empty()) {
            if (placement == L"applogooverride") {
                outImageSrc = src;
                outIsAvatar = true;
                break;
            }
            if (fallbackImg.empty() && placement != L"hero") {
                fallbackImg = src;
            }
        }
        pos = tagEnd + 1;
    }
    if (outImageSrc.empty() && !fallbackImg.empty()) {
        outImageSrc = fallbackImg;
        outIsAvatar = false;
    }
}

std::wstring UriToLocalFilePath(const std::wstring& uri) {
    if (uri.empty()) {
        return {};
    }
    std::wstring low = ToLowerW(uri);
    if (low.rfind(L"http://", 0) == 0 || low.rfind(L"https://", 0) == 0 ||
        low.rfind(L"ms-appx://", 0) == 0 || low.rfind(L"ms-resource:", 0) == 0) {
        return {};
    }

    std::wstring path = uri;
    if (low.rfind(L"file:///", 0) == 0) {
        path = path.substr(8);
    } else if (low.rfind(L"file://", 0) == 0) {
        path = path.substr(7);
    }

    // Strip query string if present
    const size_t q = path.find(L'?');
    if (q != std::wstring::npos) {
        path.resize(q);
    }

    // Decode UTF-8 percent escapes (%XX)
    std::string rawBytes;
    rawBytes.reserve(path.size());
    bool hadPercent = false;
    for (size_t i = 0; i < path.size(); ++i) {
        if (path[i] == L'%' && i + 2 < path.size() &&
            std::iswxdigit(path[i + 1]) && std::iswxdigit(path[i + 2])) {
            auto hexVal = [](wchar_t c) -> int {
                if (c >= L'0' && c <= L'9') return c - L'0';
                if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
                if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
                return 0;
            };
            rawBytes.push_back(static_cast<char>((hexVal(path[i + 1]) << 4) | hexVal(path[i + 2])));
            i += 2;
            hadPercent = true;
        } else if (path[i] < 0x80) {
            rawBytes.push_back(static_cast<char>(path[i]));
        } else {
            const std::string utf8Ch = WideToUtf8(std::wstring(1, path[i]));
            rawBytes.append(utf8Ch);
        }
    }
    if (hadPercent) {
        path = Utf8ToWide(rawBytes.data(), static_cast<int>(rawBytes.size()));
    }

    for (auto& ch : path) {
        if (ch == L'/') ch = L'\\';
    }
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return {};
    }
    return path;
}

bool DecodeWicSourceToPbgra(
    IWICImagingFactory* wic,
    IWICBitmapSource* source,
    uint32_t maxDim,
    std::shared_ptr<std::vector<uint8_t>>& outPixels,
    uint32_t& outW,
    uint32_t& outH
) {
    if (!wic || !source) {
        return false;
    }
    UINT w = 0, h = 0;
    if (FAILED(source->GetSize(&w, &h)) || w == 0 || h == 0) {
        return false;
    }

    ComPtr<IWICBitmapSource> current = source;
    if (w > maxDim || h > maxDim) {
        const float scale = static_cast<float>(maxDim) / static_cast<float>(std::max(w, h));
        const UINT dstW = std::max(1u, static_cast<UINT>(std::lround(w * scale)));
        const UINT dstH = std::max(1u, static_cast<UINT>(std::lround(h * scale)));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(source, dstW, dstH, WICBitmapInterpolationModeFant))) {
            current = scaler;
            w = dstW;
            h = dstH;
        }
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter)) || !converter) {
        return false;
    }
    if (FAILED(converter->Initialize(
        current.Get(),
        GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0f,
        WICBitmapPaletteTypeCustom
    ))) {
        return false;
    }

    const uint32_t stride = w * 4u;
    auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(stride) * h);
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixels->size()), pixels->data()))) {
        return false;
    }
    outPixels = std::move(pixels);
    outW = w;
    outH = h;
    return true;
}

bool DecodeImageFileToPbgra(
    IWICImagingFactory* wic,
    const std::wstring& filePath,
    std::shared_ptr<std::vector<uint8_t>>& outPixels,
    uint32_t& outW,
    uint32_t& outH
) {
    if (!wic || filePath.empty()) {
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(
        filePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder
    )) || !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return false;
    }
    return DecodeWicSourceToPbgra(wic, frame.Get(), 96, outPixels, outW, outH);
}

bool ExtractExeIconToPbgra(
    IWICImagingFactory* wic,
    const std::wstring& exePath,
    std::shared_ptr<std::vector<uint8_t>>& outPixels,
    uint32_t& outW,
    uint32_t& outH
) {
    if (!wic || exePath.empty() || GetFileAttributesW(exePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    SHFILEINFOW sfi{};
    if (!SHGetFileInfoW(exePath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) || !sfi.hIcon) {
        return false;
    }
    ComPtr<IWICBitmap> wicBmp;
    const bool ok = SUCCEEDED(wic->CreateBitmapFromHICON(sfi.hIcon, &wicBmp)) && wicBmp &&
                    DecodeWicSourceToPbgra(wic, wicBmp.Get(), 96, outPixels, outW, outH);
    DestroyIcon(sfi.hIcon);
    return ok;
}

// Extracts native UWP / Packaged / Shell app icon strictly in-memory (zero disk cache or temp files)
bool ExtractShellAppIconToPbgra(
    const std::wstring& appId,
    std::shared_ptr<std::vector<uint8_t>>& outPixels,
    uint32_t& outW,
    uint32_t& outH
) {
    if (appId.empty() || appId.rfind(L"NotifyIconGeneratedAumid", 0) == 0) {
        return false;
    }
    const std::wstring parsingName = L"shell:AppsFolder\\" + appId;
    ComPtr<IShellItemImageFactory> imgFactory;
    if (FAILED(SHCreateItemFromParsingName(
        parsingName.c_str(), nullptr, IID_PPV_ARGS(&imgFactory)
    )) || !imgFactory) {
        return false;
    }

    HBITMAP hbm = nullptr;
    const SIZE sz{ 96, 96 };
    HRESULT hr = imgFactory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm);
    if (FAILED(hr) || !hbm) {
        hr = imgFactory->GetImage(sz, SIIGBF_BIGGERSIZEOK, &hbm);
    }
    if (FAILED(hr) || !hbm) {
        return false;
    }

    bool ok = false;
    BITMAP bm{};
    if (GetObjectW(hbm, sizeof(bm), &bm) == sizeof(bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
        const uint32_t w = static_cast<uint32_t>(bm.bmWidth);
        const uint32_t h = static_cast<uint32_t>(bm.bmHeight);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(w);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(h); // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(w) * h * 4u);
        HDC hdc = GetDC(nullptr);
        if (hdc && GetDIBits(hdc, hbm, 0, h, pixels->data(), &bmi, DIB_RGB_COLORS) > 0) {
            bool anyVisible = false;
            bool anyAlpha = false;
            const size_t count = static_cast<size_t>(w) * h;
            for (size_t i = 0; i < count; ++i) {
                const uint8_t a = (*pixels)[i * 4u + 3u];
                if (a > 0) {
                    anyAlpha = true;
                    anyVisible = true;
                    break;
                }
            }
            if (anyAlpha) {
                // Convert straight BGRA to premultiplied PBGRA for Direct2D
                for (size_t i = 0; i < count; ++i) {
                    uint8_t* p = pixels->data() + i * 4u;
                    const uint32_t a = p[3];
                    if (a < 255) {
                        p[0] = static_cast<uint8_t>((static_cast<uint32_t>(p[0]) * a + 127u) / 255u);
                        p[1] = static_cast<uint8_t>((static_cast<uint32_t>(p[1]) * a + 127u) / 255u);
                        p[2] = static_cast<uint8_t>((static_cast<uint32_t>(p[2]) * a + 127u) / 255u);
                    }
                }
            } else {
                // Rare legacy 32bpp HBITMAP with zero alpha channel: check if RGB has content
                for (size_t i = 0; i < count; ++i) {
                    const uint8_t* p = pixels->data() + i * 4u;
                    if (p[0] | p[1] | p[2]) {
                        anyVisible = true;
                        break;
                    }
                }
                if (anyVisible) {
                    for (size_t i = 0; i < count; ++i) {
                        (*pixels)[i * 4u + 3u] = 255;
                    }
                }
            }
            if (anyVisible) {
                outPixels = std::move(pixels);
                outW = w;
                outH = h;
                ok = true;
            }
        }
        if (hdc) {
            ReleaseDC(nullptr, hdc);
        }
    }

    DeleteObject(hbm);
    return ok;
}

bool ExtractIconAccentColor(const uint8_t* pbgra, uint32_t w, uint32_t h, D2D1_COLOR_F& out) {
    if (!pbgra || w == 0 || h == 0) {
        return false;
    }
    double sumR = 0.0, sumG = 0.0, sumB = 0.0, sumW = 0.0;
    const uint32_t step = std::max(1u, std::min(w, h) / 24u);
    for (uint32_t y = 0; y < h; y += step) {
        for (uint32_t x = 0; x < w; x += step) {
            const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
            const float a = static_cast<float>(pbgra[idx + 3]) / 255.0f;
            if (a < 0.35f) continue;
            // Un-premultiply
            const float r = std::clamp(static_cast<float>(pbgra[idx + 2]) / (255.0f * a), 0.0f, 1.0f);
            const float g = std::clamp(static_cast<float>(pbgra[idx + 1]) / (255.0f * a), 0.0f, 1.0f);
            const float b = std::clamp(static_cast<float>(pbgra[idx + 0]) / (255.0f * a), 0.0f, 1.0f);
            const float maxC = std::max({ r, g, b });
            const float minC = std::min({ r, g, b });
            const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            if (maxC <= 0.10f && lum <= 0.09f) continue; // ignore black
            const float sat = (maxC > 0.001f) ? (maxC - minC) / maxC : 0.0f;
            const double weight = static_cast<double>(a) * (0.25 + 2.2 * static_cast<double>(sat) * static_cast<double>(sat));
            sumR += r * weight;
            sumG += g * weight;
            sumB += b * weight;
            sumW += weight;
        }
    }
    if (sumW < 0.5) {
        return false;
    }
    float r = static_cast<float>(sumR / sumW);
    float g = static_cast<float>(sumG / sumW);
    float b = static_cast<float>(sumB / sumW);
    // Lift luminance slightly so ambient glow reads cleanly on pure black notch
    const float maxC = std::max({ r, g, b, 0.001f });
    if (maxC < 0.65f) {
        const float boost = 0.65f / maxC;
        r = std::min(1.0f, r * boost);
        g = std::min(1.0f, g * boost);
        b = std::min(1.0f, b * boost);
    }
    out = D2D1::ColorF(r, g, b, 1.0f);
    return true;
}

void ClassifyNotificationBrand(NotificationItem& item, const std::wstring& rawDisplayName) {
    const std::wstring lowId = ToLowerW(item.appId);
    const std::wstring lowName = ToLowerW(rawDisplayName);
    const std::wstring combined = lowId + L" " + lowName;

    if (combined.find(L"weixin") != std::wstring::npos ||
        combined.find(L"wechat") != std::wstring::npos ||
        rawDisplayName.find(L"微信") != std::wstring::npos) {
        item.brand = NotifyBrand::WeChat;
        item.appName = L"微信";
        item.processHint = L"Weixin.exe";
        item.accentColor = D2D1::ColorF(0.03f, 0.76f, 0.38f, 1.0f); // WeChat emerald #07C160
        item.hasAccent = true;
        return;
    }

    const bool isQq = (lowId == L"qq") ||
                      (lowId.find(L"\\qq.exe") != std::wstring::npos) ||
                      (lowId.find(L"/qq.exe") != std::wstring::npos) ||
                      (lowId.find(L"tencent.qq") != std::wstring::npos) ||
                      (lowId.find(L"tencent.tim") != std::wstring::npos) ||
                      (lowName == L"qq") || (lowName == L"tim");
    if (isQq) {
        item.brand = NotifyBrand::QQ;
        item.appName = (lowName == L"tim") ? L"TIM" : L"QQ";
        item.processHint = (lowName == L"tim") ? L"TIM.exe" : L"QQ.exe";
        item.accentColor = D2D1::ColorF(0.07f, 0.72f, 0.96f, 1.0f); // QQ sky blue #12B7F5
        item.hasAccent = true;
        return;
    }

    if (combined.find(L"microsoftedge") != std::wstring::npos || combined.find(L"msedge") != std::wstring::npos) {
        item.brand = NotifyBrand::Edge;
        item.appName = L"Edge";
        item.processHint = L"msedge.exe";
        item.accentColor = D2D1::ColorF(0.06f, 0.64f, 0.96f, 1.0f);
        item.hasAccent = true;
        return;
    }

    if (combined.find(L"screensketch") != std::wstring::npos) {
        item.brand = NotifyBrand::System;
        item.appName = L"截图工具";
        item.accentColor = D2D1::ColorF(0.04f, 0.52f, 1.0f, 1.0f);
        item.hasAccent = true;
        return;
    }
    if (combined.find(L"defender") != std::wstring::npos ||
        combined.find(L"windows.systemtoast") != std::wstring::npos ||
        combined.find(L"windows.actioncenter") != std::wstring::npos) {
        item.brand = NotifyBrand::System;
        item.appName = rawDisplayName.empty() ? L"系统通知" : rawDisplayName;
        item.accentColor = D2D1::ColorF(0.04f, 0.52f, 1.0f, 1.0f);
        item.hasAccent = true;
        return;
    }

    item.brand = NotifyBrand::Generic;
    if (!rawDisplayName.empty() && rawDisplayName.find(L"ms-resource:") == std::wstring::npos) {
        item.appName = rawDisplayName;
    } else {
        // Clean AUMID / path into readable app name
        std::wstring clean = item.appId;
        const size_t bang = clean.find(L'!');
        if (bang != std::wstring::npos && bang > 0) clean.resize(bang);
        const size_t slash = clean.find_last_of(L"\\/");
        if (slash != std::wstring::npos) clean = clean.substr(slash + 1);
        const size_t under = clean.find(L'_');
        if (under != std::wstring::npos && under > 0) clean.resize(under);
        if (clean.size() > 4 && ToLowerW(clean.substr(clean.size() - 4)) == L".exe") {
            item.processHint = clean;
            clean.resize(clean.size() - 4);
        }
        if (clean.rfind(L"electron.app.", 0) == 0) {
            clean = clean.substr(13);
        }
        if (clean.empty() || clean.rfind(L"NotifyIconGeneratedAumid", 0) == 0 || clean[0] == L'{') {
            clean = L"系统通知";
        }
        item.appName = clean;
    }
    item.accentColor = D2D1::ColorF(0.24f, 0.54f, 1.0f, 1.0f);
    item.hasAccent = true;
}

std::wstring GetWindowProcessBaseName(HWND hwnd) {
    if (!hwnd) {
        return {};
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) {
        return {};
    }
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) {
        return {};
    }
    wchar_t buf[MAX_PATH * 2]{};
    DWORD len = static_cast<DWORD>(std::size(buf));
    std::wstring base;
    if (QueryFullProcessImageNameW(hProc, 0, buf, &len) && len > 0) {
        std::wstring full(buf, len);
        const size_t slash = full.find_last_of(L"\\/");
        base = (slash != std::wstring::npos) ? full.substr(slash + 1) : full;
    }
    CloseHandle(hProc);
    return base;
}

HWND FindMainWindowByProcessNames(const std::vector<std::wstring>& targetNames) {
    struct SearchCtx {
        const std::vector<std::wstring>* names = nullptr;
        HWND bestVisible = nullptr;
        HWND bestHidden = nullptr;
    };
    SearchCtx ctx{ &targetNames, nullptr, nullptr };

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<SearchCtx*>(lp);
        if (!c || !c->names) return FALSE;
        const std::wstring proc = ToLowerW(GetWindowProcessBaseName(hwnd));
        if (proc.empty()) return TRUE;

        bool matched = false;
        for (const auto& n : *c->names) {
            if (proc == n) {
                matched = true;
                break;
            }
        }
        if (!matched) return TRUE;

        const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((exStyle & WS_EX_TOOLWINDOW) != 0) return TRUE;
        if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;

        wchar_t title[64]{};
        const int titleLen = GetWindowTextW(hwnd, title, static_cast<int>(std::size(title)));
        if (IsWindowVisible(hwnd) && titleLen > 0) {
            c->bestVisible = hwnd;
            return FALSE;
        }
        if (!c->bestHidden && titleLen > 0) {
            c->bestHidden = hwnd;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return ctx.bestVisible ? ctx.bestVisible : ctx.bestHidden;
}

void BringWindowToFrontCleanly(HWND target) {
    if (!target || !IsWindow(target)) {
        return;
    }
    AllowSetForegroundWindow(ASFW_ANY);
    if (IsIconic(target) || !IsWindowVisible(target)) {
        ShowWindow(target, SW_RESTORE);
    }
    SwitchToThisWindow(target, TRUE);
    SetForegroundWindow(target);
}

} // namespace

NotificationService::~NotificationService() {
    Stop();
}

void NotificationService::Start(HWND notifyHwnd, bool mockMode) {
    Stop();
    m_notifyHwnd = notifyHwnd;
    m_mockMode = mockMode;
    m_stop.store(false, std::memory_order_release);

    if (m_mockMode) {
        return;
    }

    m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_worker = std::thread(&NotificationService::WorkerLoop, this);
}

void NotificationService::Stop() {
    m_stop.store(true, std::memory_order_release);
    if (m_stopEvent) {
        SetEvent(m_stopEvent);
    }
    if (m_worker.joinable()) {
        m_worker.join();
    }
    if (m_stopEvent) {
        CloseHandle(m_stopEvent);
        m_stopEvent = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_queue.clear();
    }
    m_notifyHwnd = nullptr;
}

bool NotificationService::PopNext(NotificationItem& outItem) {
    std::lock_guard<std::mutex> lock(m_queueMutex);
    if (m_queue.empty()) {
        return false;
    }
    outItem = std::move(m_queue.front());
    m_queue.pop_front();
    return true;
}

void NotificationService::EnqueueNotification(NotificationItem item, bool fromWpn) {
    const uint64_t nowMs = GetTickCount64();
    item.arrivalTickMs = nowMs;

    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        item.seq = ++m_seqCounter;
        if (fromWpn) {
            if (item.brand == NotifyBrand::WeChat) m_lastWpnWeChatMs = nowMs;
            else if (item.brand == NotifyBrand::QQ) m_lastWpnQqMs = nowMs;
        }
        // Keep queue bounded so bursts never grow memory
        while (m_queue.size() >= 6) {
            m_queue.pop_front();
        }
        m_queue.push_back(std::move(item));
    }

    if (m_notifyHwnd) {
        PostMessageW(m_notifyHwnd, WM_APP_NOTIF, 0, 0);
    }
}

void NotificationService::OnShellFlash(HWND flashingHwnd) {
    if (m_mockMode || !flashingHwnd || !IsWindow(flashingHwnd)) {
        return;
    }
    const std::wstring proc = ToLowerW(GetWindowProcessBaseName(flashingHwnd));
    if (proc.empty()) {
        return;
    }

    NotifyBrand brand = NotifyBrand::Generic;
    std::wstring appName;
    D2D1_COLOR_F accent{};
    if (proc == L"weixin.exe" || proc == L"wechat.exe") {
        brand = NotifyBrand::WeChat;
        appName = L"微信";
        accent = D2D1::ColorF(0.03f, 0.76f, 0.38f, 1.0f);
    } else if (proc == L"qq.exe" || proc == L"tim.exe") {
        brand = NotifyBrand::QQ;
        appName = (proc == L"tim.exe") ? L"TIM" : L"QQ";
        accent = D2D1::ColorF(0.07f, 0.72f, 0.96f, 1.0f);
    } else {
        return;
    }

    const uint64_t nowMs = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        if (brand == NotifyBrand::WeChat) {
            if ((nowMs - m_lastWpnWeChatMs) < 2800 || (nowMs - m_lastFlashWeChatMs) < 4500) {
                return;
            }
            m_lastFlashWeChatMs = nowMs;
        } else {
            if ((nowMs - m_lastWpnQqMs) < 2800 || (nowMs - m_lastFlashQqMs) < 4500) {
                return;
            }
            m_lastFlashQqMs = nowMs;
        }
    }

    NotificationItem item{};
    item.brand = brand;
    item.appName = appName;
    item.title = appName;
    item.body = L"收到一条新消息";
    item.processHint = proc;
    item.targetHwnd = flashingHwnd;
    item.accentColor = accent;
    item.hasAccent = true;

    Log::Verbose(L"Notification fallback (ShellFlash): app='%s'", appName.c_str());
    EnqueueNotification(std::move(item), false);
}

void NotificationService::PushMockNotification(NotifyBrand brand, const std::wstring& title, const std::wstring& body) {
    NotificationItem item{};
    item.brand = brand;
    item.title = title;
    item.body = body;
    if (brand == NotifyBrand::WeChat) {
        item.appName = L"微信";
        item.accentColor = D2D1::ColorF(0.03f, 0.76f, 0.38f, 1.0f);
    } else if (brand == NotifyBrand::QQ) {
        item.appName = L"QQ";
        item.accentColor = D2D1::ColorF(0.07f, 0.72f, 0.96f, 1.0f);
    } else {
        item.appName = L"系统通知";
        item.accentColor = D2D1::ColorF(0.04f, 0.52f, 1.0f, 1.0f);
    }
    item.hasAccent = true;
    EnqueueNotification(std::move(item), false);
}

void NotificationService::ActivateSourceApp(const NotificationItem& item) {
    if (item.targetHwnd && IsWindow(item.targetHwnd)) {
        BringWindowToFrontCleanly(item.targetHwnd);
        return;
    }

    std::vector<std::wstring> procCandidates;
    if (item.brand == NotifyBrand::WeChat) {
        procCandidates = { L"weixin.exe", L"wechat.exe" };
    } else if (item.brand == NotifyBrand::QQ) {
        procCandidates = { L"qq.exe", L"tim.exe" };
    } else if (!item.processHint.empty()) {
        procCandidates = { ToLowerW(item.processHint) };
    }

    if (!procCandidates.empty()) {
        HWND found = FindMainWindowByProcessNames(procCandidates);
        if (found) {
            BringWindowToFrontCleanly(found);
            return;
        }
    }

    // UWP / Packaged app fallback via shell:AppsFolder\<AUMID>
    if (!item.appId.empty() && item.appId.find(L'!') != std::wstring::npos) {
        const std::wstring arg = L"shell:AppsFolder\\" + item.appId;
        ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    }
}

void NotificationService::WorkerLoop() {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInit = SUCCEEDED(hrCo);

    SqliteApi sql{};
    if (!sql.Load()) {
        Log::Warn(L"NotificationService: winsqlite3.dll unavailable; WPN toast monitor disabled");
        if (comInit) CoUninitialize();
        return;
    }

    wchar_t* localAppData = nullptr;
    std::wstring wpnDir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        wpnDir = std::wstring(localAppData) + L"\\Microsoft\\Windows\\Notifications";
        CoTaskMemFree(localAppData);
    }
    if (wpnDir.empty()) {
        sql.Unload();
        if (comInit) CoUninitialize();
        return;
    }

    const std::wstring dbPathW = wpnDir + L"\\wpndatabase.db";
    const std::string dbPathUtf8 = WideToUtf8(dbPathW);

    auto openDb = [&]() -> void* {
        void* db = nullptr;
        if (sql.open_v2(dbPathUtf8.c_str(), &db, kSqliteOpenReadOnly, nullptr) == kSqliteOk && db) {
            sql.busy_timeout(db, 500);
            return db;
        }
        if (db) {
            sql.close(db);
        }
        return nullptr;
    };

    int64_t watermarkOrder = 0;
    int64_t watermarkArrival = 0;

    // Initialize watermark so existing historical notifications are never replayed at launch
    if (void* db = openDb()) {
        void* stmt = nullptr;
        const char* initSql = "SELECT COALESCE(MAX(\"Order\"), 0), COALESCE(MAX(ArrivalTime), 0) FROM Notification WHERE Type='toast';";
        if (sql.prepare_v2(db, initSql, -1, &stmt, nullptr) == kSqliteOk && stmt) {
            if (sql.step(stmt) == kSqliteRow) {
                watermarkOrder = sql.column_int64(stmt, 0);
                watermarkArrival = sql.column_int64(stmt, 1);
            }
            sql.finalize(stmt);
        }
        sql.close(db);
    }

    std::deque<std::pair<int64_t, int64_t>> seenKeys;
    auto isSeenAndMark = [&](int64_t id, int64_t arrival) -> bool {
        for (const auto& kv : seenKeys) {
            if (kv.first == id && kv.second == arrival) {
                return true;
            }
        }
        if (seenKeys.size() >= 32) {
            seenKeys.pop_front();
        }
        seenKeys.emplace_back(id, arrival);
        return false;
    };

    auto pollNewToasts = [&]() {
        void* db = openDb();
        if (!db) {
            return;
        }

        const char* query =
            "SELECT n.\"Order\", n.Id, n.ArrivalTime, n.Payload, h.PrimaryId, "
            "(SELECT a.AssetValue FROM HandlerAssets a WHERE a.HandlerId = h.RecordId AND a.AssetKey = 'DisplayName' LIMIT 1), "
            "(SELECT a.AssetValue FROM HandlerAssets a WHERE a.HandlerId = h.RecordId AND a.AssetKey = 'IconUri' LIMIT 1) "
            "FROM Notification n "
            "JOIN NotificationHandler h ON n.HandlerId = h.RecordId "
            "WHERE n.Type = 'toast' AND (n.\"Order\" > ?1 OR n.ArrivalTime > ?2) "
            "ORDER BY n.ArrivalTime ASC, n.\"Order\" ASC "
            "LIMIT 8;";

        void* stmt = nullptr;
        if (sql.prepare_v2(db, query, -1, &stmt, nullptr) == kSqliteOk && stmt) {
            sql.bind_int64(stmt, 1, watermarkOrder);
            sql.bind_int64(stmt, 2, watermarkArrival);

            while (sql.step(stmt) == kSqliteRow) {
                const int64_t orderVal = sql.column_int64(stmt, 0);
                const int64_t idVal = sql.column_int64(stmt, 1);
                const int64_t arrivalVal = sql.column_int64(stmt, 2);

                watermarkOrder = std::max(watermarkOrder, orderVal);
                watermarkArrival = std::max(watermarkArrival, arrivalVal);

                if (isSeenAndMark(idVal, arrivalVal)) {
                    continue;
                }

                const void* payloadPtr = sql.column_blob(stmt, 3);
                const int payloadBytes = sql.column_bytes(stmt, 3);
                const unsigned char* primaryPtr = sql.column_text(stmt, 4);
                const unsigned char* dispPtr = sql.column_text(stmt, 5);
                const unsigned char* iconPtr = sql.column_text(stmt, 6);

                const std::wstring appId = primaryPtr
                    ? Utf8ToWide(reinterpret_cast<const char*>(primaryPtr), static_cast<int>(strlen(reinterpret_cast<const char*>(primaryPtr))))
                    : L"";
                const std::wstring lowAppId = ToLowerW(appId);
                if (lowAppId.find(L"yland") != std::wstring::npos) {
                    continue;
                }

                const std::wstring displayName = dispPtr
                    ? Utf8ToWide(reinterpret_cast<const char*>(dispPtr), static_cast<int>(strlen(reinterpret_cast<const char*>(dispPtr))))
                    : L"";
                const std::wstring iconUri = iconPtr
                    ? Utf8ToWide(reinterpret_cast<const char*>(iconPtr), static_cast<int>(strlen(reinterpret_cast<const char*>(iconPtr))))
                    : L"";
                const std::wstring xmlPayload = (payloadPtr && payloadBytes > 0)
                    ? Utf8ToWide(reinterpret_cast<const char*>(payloadPtr), payloadBytes)
                    : L"";

                std::vector<std::wstring> texts;
                std::wstring toastImgSrc;
                bool isAvatar = false;
                ParseToastXml(xmlPayload, texts, toastImgSrc, isAvatar);

                NotificationItem item{};
                item.wpnId = idVal;
                item.appId = appId;
                ClassifyNotificationBrand(item, displayName);

                if (texts.empty()) {
                    item.title = item.appName;
                    item.body = L"收到一条新通知";
                } else if (texts.size() == 1) {
                    item.title = item.appName;
                    item.body = texts[0];
                } else {
                    item.title = texts[0];
                    item.body = texts[1];
                    if (texts.size() >= 3 && !texts[2].empty() && item.body.size() < 48) {
                        item.body += L" · " + texts[2];
                    }
                }

                // Decode toast avatar/logo image -> HandlerAssets IconUri -> Shell AppsFolder HD icon -> desktop EXE icon
                // All decoding is strictly in-memory (WIC factory created on-demand & released immediately)
                bool loadedIcon = false;
                const bool needWic = !toastImgSrc.empty() || !iconUri.empty() ||
                    (item.brand != NotifyBrand::WeChat && item.brand != NotifyBrand::QQ &&
                     appId.size() > 4 && ToLowerW(appId.substr(appId.size() - 4)) == L".exe");
                ComPtr<IWICImagingFactory> wic;
                if (needWic) {
                    CoCreateInstance(
                        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                        IID_IWICImagingFactory, reinterpret_cast<void**>(wic.GetAddressOf())
                    );
                }
                if (wic && !toastImgSrc.empty()) {
                    const std::wstring localImg = UriToLocalFilePath(toastImgSrc);
                    if (!localImg.empty() && DecodeImageFileToPbgra(wic.Get(), localImg, item.iconPixels, item.iconWidth, item.iconHeight)) {
                        item.iconIsAvatar = isAvatar;
                        loadedIcon = true;
                    }
                }
                if (!loadedIcon && wic && !iconUri.empty()) {
                    const std::wstring localIcon = UriToLocalFilePath(iconUri);
                    if (!localIcon.empty() && DecodeImageFileToPbgra(wic.Get(), localIcon, item.iconPixels, item.iconWidth, item.iconHeight)) {
                        item.iconIsAvatar = false;
                        loadedIcon = true;
                    }
                }
                if (!loadedIcon && item.brand != NotifyBrand::WeChat && item.brand != NotifyBrand::QQ) {
                    if (ExtractShellAppIconToPbgra(appId, item.iconPixels, item.iconWidth, item.iconHeight)) {
                        item.iconIsAvatar = false;
                        loadedIcon = true;
                    }
                }
                if (!loadedIcon && wic && item.brand != NotifyBrand::WeChat && item.brand != NotifyBrand::QQ &&
                    appId.size() > 4 && ToLowerW(appId.substr(appId.size() - 4)) == L".exe") {
                    std::wstring exePath = appId;
                    for (auto& ch : exePath) {
                        if (ch == L'/') ch = L'\\';
                    }
                    if (ExtractExeIconToPbgra(wic.Get(), exePath, item.iconPixels, item.iconWidth, item.iconHeight)) {
                        item.iconIsAvatar = false;
                        loadedIcon = true;
                    }
                }

                // For non-WeChat/QQ apps with a decoded icon, extract perceptual dominant color for ambient glow
                if (item.brand != NotifyBrand::WeChat && item.brand != NotifyBrand::QQ &&
                    item.iconPixels && item.iconWidth > 0 && item.iconHeight > 0) {
                    D2D1_COLOR_F extracted{};
                    if (ExtractIconAccentColor(item.iconPixels->data(), item.iconWidth, item.iconHeight, extracted)) {
                        item.accentColor = extracted;
                        item.hasAccent = true;
                    }
                }

                Log::Verbose(L"Notification captured (WPN): app='%s' brand=%d hasIcon=%d",
                    item.appName.c_str(), static_cast<int>(item.brand), loadedIcon ? 1 : 0);
                EnqueueNotification(std::move(item), true);
            }
            sql.finalize(stmt);
        }
        sql.close(db);
    };

    HANDLE hDir = CreateFileW(
        wpnDir.c_str(),
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
        nullptr
    );
    if (hDir == INVALID_HANDLE_VALUE) {
        Log::Warn(L"NotificationService: failed to watch WPN folder (%lu)", GetLastError());
        sql.Unload();
        if (comInit) CoUninitialize();
        return;
    }

    HANDLE ovEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Log::Info(L"NotificationService: WPN watcher active (watermarkOrder=%lld)", static_cast<long long>(watermarkOrder));

    alignas(4) BYTE notifyBuf[4096]{};
    while (!m_stop.load(std::memory_order_acquire)) {
        ResetEvent(ovEvent);
        OVERLAPPED ov{};
        ov.hEvent = ovEvent;
        DWORD bytesReturned = 0;

        if (!ReadDirectoryChangesW(
            hDir,
            notifyBuf,
            sizeof(notifyBuf),
            FALSE,
            FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_FILE_NAME,
            &bytesReturned,
            &ov,
            nullptr
        )) {
            if (WaitForSingleObject(m_stopEvent, 500) == WAIT_OBJECT_0) {
                break;
            }
            continue;
        }

        HANDLE waitHandles[2] = { m_stopEvent, ovEvent };
        const DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
        if (waitRes == WAIT_OBJECT_0 || m_stop.load(std::memory_order_acquire)) {
            CancelIoEx(hDir, &ov);
            GetOverlappedResult(hDir, &ov, &bytesReturned, TRUE);
            break;
        }
        if (waitRes == WAIT_OBJECT_0 + 1) {
            if (GetOverlappedResult(hDir, &ov, &bytesReturned, FALSE)) {
                // Brief interruptible debounce so SQLite WAL flush finishes before read
                if (WaitForSingleObject(m_stopEvent, 55) == WAIT_OBJECT_0) {
                    break;
                }
                pollNewToasts();
            }
        }
    }

    CloseHandle(ovEvent);
    CloseHandle(hDir);
    sql.Unload();

    if (comInit) {
        CoUninitialize();
    }
}

} // namespace yland
