#include "MediaService.h"
#include "Log.h"
#include "NotchWindow.h"

#include <unknwn.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>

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

std::wstring MapAppName(const std::wstring& aumid) {
    if (aumid.empty()) {
        return L"系统媒体";
    }
    std::wstring low = ToLower(aumid);
    if (low.find(L"cloudmusic") != std::wstring::npos) {
        return L"网易云音乐";
    }
    if (low.find(L"qqmusic") != std::wstring::npos) {
        return L"QQ音乐";
    }
    if (low.find(L"spotify") != std::wstring::npos) {
        return L"Spotify";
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
        // Store package family name like SpotifyAB.SpotifyMusic_zpdnekdrzrea0
        name = name.substr(0, under);
    }
    std::wstring lowName = ToLower(name);
    if (lowName.size() > 4 && lowName.substr(lowName.size() - 4) == L".exe") {
        name.resize(name.size() - 4);
    }
    return name.empty() ? L"系统媒体" : name;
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

    try {
        manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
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

    int64_t lastRawTlPosMs = -1;
    int64_t lastValidPosMs = 0;
    int64_t lastValidSampleQpc = 0;
    bool wasPlayingForTl = false;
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
        lastRawTlPosMs = -1;
        lastValidPosMs = 0;
        lastValidSampleQpc = 0;
        wasPlayingForTl = false;
        clearCover();
    };

    std::vector<uint8_t> encodedBuf;

    while (true) {
        bool doSessions = false;
        bool doMediaProps = false;
        bool doPlayback = false;
        bool doTimeline = false;
        std::deque<MediaCommand> pendingCmds;

        {
            std::unique_lock<std::mutex> lock(m_wakeMutex);
            m_wakeCv.wait(lock, [this]() {
                return m_stop || m_dirtySessions || m_dirtyMediaProps ||
                       m_dirtyPlayback || m_dirtyTimeline || !m_commands.empty();
            });
            if (m_stop) {
                break;
            }
            doSessions = m_dirtySessions;
            doMediaProps = m_dirtyMediaProps;
            doPlayback = m_dirtyPlayback;
            doTimeline = m_dirtyTimeline;
            m_dirtySessions = false;
            m_dirtyMediaProps = false;
            m_dirtyPlayback = false;
            m_dirtyTimeline = false;
            pendingCmds.swap(m_commands);
        }

        bool sessionChanged = false;
        if (manager && doSessions) {
            try {
                auto session = manager.GetCurrentSession();
                if (!session) {
                    auto sessions = manager.GetSessions();
                    if (sessions && sessions.Size() > 0) {
                        session = sessions.GetAt(0);
                    }
                }
                if (session != currentSession) {
                    bindSession(session);
                    resetSessionCache();
                    sessionChanged = true;
                    doMediaProps = true;
                    doPlayback = true;
                    doTimeline = true;
                }
            } catch (const winrt::hresult_error& e) {
                Log::Warn(L"GSMTC get session error: 0x%08X", static_cast<unsigned>(e.code().value));
            } catch (...) {
                Log::Warn(L"GSMTC get session unknown error");
            }
        }

        bool ranTogglePlayPause = false;
        while (!pendingCmds.empty()) {
            MediaCommand cmd = pendingCmds.front();
            pendingCmds.pop_front();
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
                        ok = currentSession.TryTogglePlayPauseAsync().get();
                    }
                    if (!ok) {
                        if (playing && ctrls && ctrls.IsPauseEnabled()) {
                            ok = currentSession.TryPauseAsync().get();
                        } else if (!playing && ctrls && ctrls.IsPlayEnabled()) {
                            ok = currentSession.TryPlayAsync().get();
                        } else {
                            currentSession.TryTogglePlayPauseAsync().get();
                        }
                    }
                    break;
                }
                case MediaCommand::Next:
                    currentSession.TrySkipNextAsync().get();
                    break;
                case MediaCommand::Previous:
                    currentSession.TrySkipPreviousAsync().get();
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

        if (sessionChanged || doMediaProps || doPlayback || doTimeline) {
            bool publish = sessionChanged;
            bool sessionHealthy = true;

            if (currentSession) {
                try {
                    if (cachedAppName.empty()) {
                        cachedAppName = MapAppName(std::wstring(currentSession.SourceAppUserModelId().c_str()));
                    }

                    if (doPlayback) {
                        auto pb = currentSession.GetPlaybackInfo();
                        if (pb) {
                            const auto status = pb.PlaybackStatus();
                            if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {
                                cachedIsPlaying = true;
                            } else if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Changing) {
                                // Ignore transient buffering/track-switch status so icon never flickers
                            } else {
                                cachedIsPlaying = false;
                            }
                            if (auto ctrls = pb.Controls()) {
                                cachedCanPrev = ctrls.IsPreviousEnabled();
                                cachedCanNext = ctrls.IsNextEnabled();
                                cachedCanPlayPause = ctrls.IsPlayPauseToggleEnabled() || ctrls.IsPlayEnabled() || ctrls.IsPauseEnabled();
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

                                trackChanged = (newTitle != cachedTitle || newArtist != cachedArtist);
                                const bool definiteAlbumChange =
                                    trackChanged && !newAlbum.empty() && !cachedAlbum.empty() && (newAlbum != cachedAlbum);

                                if (trackChanged) {
                                    stalePrevAlbumCoverHash = definiteAlbumChange ? currentCoverHash : 0;
                                    cachedTitle = newTitle;
                                    cachedArtist = newArtist;
                                    cachedAlbum = newAlbum;
                                    doTimeline = true; // Refresh duration/position alongside track switch
                                } else if (newAlbum != cachedAlbum) {
                                    cachedAlbum = newAlbum;
                                }

                                if (auto thumb = props.Thumbnail()) {
                                    uint64_t streamHash = 0;
                                    if (ReadThumbnailBytes(thumb, encodedBuf, streamHash)) {
                                        if (stalePrevAlbumCoverHash != 0 && streamHash == stalePrevAlbumCoverHash) {
                                            // Player hasn't replaced DisplayUpdater.Thumbnail from the previous album yet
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
                            auto endMs = std::chrono::duration_cast<std::chrono::milliseconds>(tl.EndTime()).count();
                            auto rawPosMs = std::chrono::duration_cast<std::chrono::milliseconds>(tl.Position()).count();
                            cachedDurationMs = std::max<int64_t>(0, endMs);

                            bool hasValidTimestamp = false;
                            int64_t posMs = rawPosMs;
                            if (cachedIsPlaying) {
                                auto lastUpdated = tl.LastUpdatedTime();
                                auto now = winrt::clock::now();
                                auto deltaMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastUpdated).count();
                                if (deltaMs >= 0 && deltaMs < 3600000) {
                                    posMs += deltaMs;
                                    hasValidTimestamp = true;
                                }
                            }
                            if (cachedDurationMs > 0) {
                                posMs = std::clamp<int64_t>(posMs, 0, cachedDurationMs);
                            }
                            posMs = std::max<int64_t>(0, posMs);

                            if (!hasValidTimestamp && !trackChanged && wasPlayingForTl && cachedIsPlaying &&
                                rawPosMs == lastRawTlPosMs && lastValidSampleQpc > 0) {
                                cachedPositionMs = lastValidPosMs;
                                cachedSampleQpc = lastValidSampleQpc;
                            } else {
                                cachedPositionMs = posMs;
                                cachedSampleQpc = QueryQpcNow();
                                lastRawTlPosMs = rawPosMs;
                                lastValidPosMs = cachedPositionMs;
                                lastValidSampleQpc = cachedSampleQpc;
                            }
                            wasPlayingForTl = cachedIsPlaying;
                            publish = true;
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
                MediaSnapshot nextSnap{};
                if (currentSession && sessionHealthy) {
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
            }
        }
    }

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
