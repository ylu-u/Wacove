#include "DrawerService.h"
#include "DropIngestor.h"
#include "Log.h"
#include "NotchWindow.h"

#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <utility>

namespace yland {

namespace {

constexpr size_t kMaxRawPngBytes = 24u * 1024u * 1024u;
constexpr size_t kMaxHistoryClips = 32u;
constexpr size_t kMaxHistorySinglePngBytes = 8u * 1024u * 1024u;
constexpr size_t kMaxHistoryRawPngTotalBytes = 32u * 1024u * 1024u;
constexpr uint64_t kHistoryIdFlag = 0x4000000000000000ull;
constexpr UINT kMaxThumbEdgePx = 144u;
constexpr int64_t kTicksPerSec = 10000000LL;
constexpr int64_t kJustNowTicks = 15LL * 60LL * kTicksPerSec;

UINT RegisterPngFormat() {
    static UINT fmt = RegisterClipboardFormatW(L"PNG");
    return fmt;
}

UINT RegisterExcludeMonitorFormat() {
    static UINT fmt = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    return fmt;
}

UINT RegisterCanIncludeHistoryFormat() {
    static UINT fmt = RegisterClipboardFormatW(L"CanIncludeInHistory");
    return fmt;
}

bool ShouldExcludeFromClipboardHistory() {
    const UINT cfExclude = RegisterExcludeMonitorFormat();
    if (cfExclude != 0 && IsClipboardFormatAvailable(cfExclude)) {
        return true;
    }
    const UINT cfCanHist = RegisterCanIncludeHistoryFormat();
    if (cfCanHist != 0 && IsClipboardFormatAvailable(cfCanHist)) {
        if (HANDLE h = GetClipboardData(cfCanHist)) {
            if (GlobalSize(h) >= sizeof(DWORD)) {
                if (const auto* p = static_cast<const DWORD*>(GlobalLock(h))) {
                    const DWORD allow = *p;
                    GlobalUnlock(h);
                    if (allow == 0) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

bool IsSameClipContent(const ClipboardEntry& a, const ClipboardEntry& b) {
    if (a.kind == ClipContentKind::None || a.kind != b.kind) return false;
    if (a.contentKey == 0 || a.contentKey != b.contentKey) return false;
    if (a.kind == ClipContentKind::Text) return a.text == b.text;
    return true;
}

bool IsPngSignature(const uint8_t* data, size_t size) {
    static constexpr uint8_t kSig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    return data && size >= sizeof(kSig) && std::memcmp(data, kSig, sizeof(kSig)) == 0;
}

uint64_t ComputeBootUtcFileTimeTicks() {
    const uint64_t nowTicks = ([]() {
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
    })();
    const uint64_t uptimeTicks = GetTickCount64() * 10000ull;
    constexpr uint64_t kSlackTicks = 5ull * 10000000ull; // tolerate minor NTP adjustment around boot
    if (nowTicks <= uptimeTicks + kSlackTicks) return 0;
    return nowTicks - uptimeTicks - kSlackTicks;
}

std::wstring ToLowerStr(std::wstring s) {
    for (wchar_t& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

std::wstring TrimWs(const std::wstring& s) {
    size_t b = 0;
    while (b < s.size() && std::iswspace(s[b])) ++b;
    size_t e = s.size();
    while (e > b && std::iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::wstring StripTrailingSlash(std::wstring p) {
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) {
        p.pop_back();
    }
    return p;
}

uint64_t HashClipText(const std::wstring& text) {
    uint64_t h = 14695981039346656037ull;
    h ^= 0x54455854ull; // 'TEXT'
    h *= 1099511628211ull;
    for (wchar_t ch : text) {
        h ^= static_cast<uint64_t>(ch);
        h *= 1099511628211ull;
    }
    return (h == 0) ? 1ull : h;
}

uint64_t HashClipThumb(const std::vector<uint8_t>* px, uint32_t w, uint32_t hPx) {
    if (!px || px->empty() || w == 0 || hPx == 0) return 0;
    uint64_t h = 14695981039346656037ull;
    h ^= (static_cast<uint64_t>(w) << 32) | static_cast<uint64_t>(hPx);
    h *= 1099511628211ull;
    const size_t n = px->size();
    const size_t step = std::max<size_t>(1u, n / 4096u);
    const uint8_t* data = px->data();
    for (size_t i = 0; i < n; i += step) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 1099511628211ull;
    }
    return (h == 0) ? 1ull : h;
}

uint64_t FileTimeToU64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | static_cast<uint64_t>(ft.dwLowDateTime);
}

uint64_t NowFileTimeU64() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return FileTimeToU64(ft);
}

std::wstring ExtractExtensionLower(const std::wstring& name) {
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot + 1 >= name.size()) {
        return {};
    }
    return ToLowerStr(name.substr(dot));
}

bool ReadFileBytes(const std::wstring& path, size_t maxBytes, std::vector<uint8_t>& out) {
    out.clear();
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hFile, &sz) || sz.QuadPart <= 0 || static_cast<uint64_t>(sz.QuadPart) > maxBytes) {
        CloseHandle(hFile);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    DWORD totalRead = 0;
    while (totalRead < out.size()) {
        DWORD chunk = 0;
        if (!ReadFile(hFile, out.data() + totalRead, static_cast<DWORD>(out.size() - totalRead), &chunk, nullptr) || chunk == 0) {
            CloseHandle(hFile);
            out.clear();
            return false;
        }
        totalRead += chunk;
    }
    CloseHandle(hFile);
    return true;
}

bool WriteBytesToFile(const std::wstring& path, const uint8_t* data, size_t size) {
    if (!data || size == 0) return false;
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    size_t offset = 0;
    while (offset < size) {
        const DWORD toWrite = static_cast<DWORD>(std::min<size_t>(size - offset, 1024u * 1024u));
        DWORD written = 0;
        if (!WriteFile(hFile, data + offset, toWrite, &written, nullptr) || written == 0) {
            CloseHandle(hFile);
            DeleteFileW(path.c_str());
            return false;
        }
        offset += written;
    }
    CloseHandle(hFile);
    return true;
}

bool BuildBmpStreamFromDib(const void* dibData, size_t dibSize, std::vector<uint8_t>& outBmp) {
    outBmp.clear();
    if (!dibData || dibSize < sizeof(BITMAPINFOHEADER)) return false;

    const auto* bih = static_cast<const BITMAPINFOHEADER*>(dibData);
    if (bih->biSize < sizeof(BITMAPINFOHEADER) || bih->biSize > dibSize) return false;

    uint32_t paletteBytes = 0;
    if (bih->biBitCount <= 8) {
        const uint32_t colors = (bih->biClrUsed > 0) ? bih->biClrUsed : (1u << bih->biBitCount);
        paletteBytes = colors * 4u;
    } else if (bih->biCompression == BI_BITFIELDS && bih->biSize == sizeof(BITMAPINFOHEADER)) {
        paletteBytes = 12u;
    } else if (bih->biClrUsed > 0) {
        paletteBytes = bih->biClrUsed * 4u;
    }

    const size_t pixelOffset = sizeof(BITMAPFILEHEADER) + bih->biSize + paletteBytes;
    if (pixelOffset > sizeof(BITMAPFILEHEADER) + dibSize) return false;

    BITMAPFILEHEADER bfh{};
    bfh.bfType = 0x4D42; // 'BM'
    bfh.bfSize = static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + dibSize);
    bfh.bfOffBits = static_cast<DWORD>(pixelOffset);

    outBmp.resize(sizeof(BITMAPFILEHEADER) + dibSize);
    std::memcpy(outBmp.data(), &bfh, sizeof(bfh));
    std::memcpy(outBmp.data() + sizeof(bfh), dibData, dibSize);
    return true;
}

bool EncodeWicSourceToPngBytes(IWICImagingFactory* wic, IWICBitmapSource* source, std::vector<uint8_t>& outPng) {
    outPng.clear();
    if (!wic || !source) return false;

    Microsoft::WRL::ComPtr<IStream> memStream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &memStream)) || !memStream) return false;

    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || !encoder) return false;
    if (FAILED(encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache))) return false;

    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) || !frame) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;

    UINT w = 0, h = 0;
    if (FAILED(source->GetSize(&w, &h)) || w == 0 || h == 0) return false;
    frame->SetSize(w, h);
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    frame->SetPixelFormat(&pf);
    if (FAILED(frame->WriteSource(source, nullptr))) return false;
    if (FAILED(frame->Commit())) return false;
    if (FAILED(encoder->Commit())) return false;

    HGLOBAL hMem = nullptr;
    if (FAILED(GetHGlobalFromStream(memStream.Get(), &hMem)) || !hMem) return false;
    const SIZE_T sz = GlobalSize(hMem);
    if (sz == 0 || sz > kMaxRawPngBytes) return false;
    const void* ptr = GlobalLock(hMem);
    if (!ptr) return false;
    outPng.resize(sz);
    std::memcpy(outPng.data(), ptr, sz);
    GlobalUnlock(hMem);
    return true;
}

bool DecodeWicBytesToPbgraThumb(
    const uint8_t* data,
    size_t size,
    std::shared_ptr<std::vector<uint8_t>>& outPx,
    uint32_t& outW,
    uint32_t& outH
) {
    outPx.reset();
    outW = 0;
    outH = 0;
    if (!data || size == 0) return false;

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size)))) return false;

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0) return false;

    const float scale = std::min(1.0f, static_cast<float>(kMaxThumbEdgePx) / static_cast<float>(std::max(srcW, srcH)));
    const UINT dstW = std::max(1u, static_cast<UINT>(std::lround(static_cast<float>(srcW) * scale)));
    const UINT dstH = std::max(1u, static_cast<UINT>(std::lround(static_cast<float>(srcH) * scale)));

    Microsoft::WRL::ComPtr<IWICBitmapSource> src = frame;
    if (dstW != srcW || dstH != srcH) {
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeHighQualityCubic))) {
            src = scaler;
        }
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT stride = dstW * 4u;
    auto px = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(stride) * dstH);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(px->size()), px->data()))) {
        return false;
    }
    outPx = std::move(px);
    outW = dstW;
    outH = dstH;
    return true;
}

bool DecodePngBytesToDibBytes(const std::vector<uint8_t>& pngBytes, std::vector<uint8_t>& outDib) {
    outDib.clear();
    if (pngBytes.empty()) return false;

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(pngBytes.data()), static_cast<DWORD>(pngBytes.size())))) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return false;

    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) || !conv) return false;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }

    const UINT stride = w * 4u;
    std::vector<uint8_t> topDown(static_cast<size_t>(stride) * h);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(topDown.size()), topDown.data()))) {
        return false;
    }

    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = static_cast<LONG>(w);
    bih.biHeight = static_cast<LONG>(h); // positive = bottom-up DIB
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = static_cast<DWORD>(topDown.size());

    outDib.resize(sizeof(BITMAPINFOHEADER) + topDown.size());
    std::memcpy(outDib.data(), &bih, sizeof(bih));
    uint8_t* dst = outDib.data() + sizeof(BITMAPINFOHEADER);
    for (UINT y = 0; y < h; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * stride,
                    topDown.data() + static_cast<size_t>(h - 1u - y) * stride,
                    stride);
    }
    return true;
}

class TextDataObject final : public IDataObject {
public:
    explicit TextDataObject(std::wstring text) : m_text(std::move(text)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *ppv = static_cast<IDataObject*>(this);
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

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* fe, STGMEDIUM* stg) override {
        if (!fe || !stg) return E_POINTER;
        if (fe->cfFormat != CF_UNICODETEXT || !(fe->tymed & TYMED_HGLOBAL) || fe->dwAspect != DVASPECT_CONTENT) {
            return DV_E_FORMATETC;
        }
        const SIZE_T bytes = (m_text.size() + 1u) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!hMem) return E_OUTOFMEMORY;
        void* p = GlobalLock(hMem);
        if (!p) {
            GlobalFree(hMem);
            return E_OUTOFMEMORY;
        }
        std::memcpy(p, m_text.c_str(), bytes);
        GlobalUnlock(hMem);
        stg->tymed = TYMED_HGLOBAL;
        stg->hGlobal = hMem;
        stg->pUnkForRelease = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* fe) override {
        if (!fe) return E_POINTER;
        return (fe->cfFormat == CF_UNICODETEXT && (fe->tymed & TYMED_HGLOBAL) && fe->dwAspect == DVASPECT_CONTENT)
            ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (out) out->ptd = nullptr;
        return DATA_S_SAMEFORMATETC;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD dir, IEnumFORMATETC** ppEnum) override {
        if (!ppEnum) return E_POINTER;
        if (dir != DATADIR_GET) return E_NOTIMPL;
        FORMATETC fe{ CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        return SHCreateStdEnumFmtEtc(1, &fe, ppEnum);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    ~TextDataObject() = default;
    LONG m_ref = 1;
    std::wstring m_text;
};

class SimpleDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *ppv = static_cast<IDropSource*>(this);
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
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escPressed, DWORD keyState) override {
        if (escPressed) return DRAGDROP_S_CANCEL;
        if ((keyState & MK_LBUTTON) == 0) return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    ~SimpleDropSource() = default;
    LONG m_ref = 1;
};

} // namespace

class DrawerService::DropTargetImpl final : public IDropTarget {
public:
    explicit DropTargetImpl(DrawerService* owner) : m_owner(owner) {}

    void Detach() { m_owner = nullptr; }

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
        if (!m_owner || m_owner->IsSelfDragActive() || !DropIngestor::HasDroppableFormat(dataObj)) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        m_canAccept = true;
        *pdwEffect = DROPEFFECT_COPY;
        if (m_owner->m_dropCallbacks.onDragEnter) {
            m_owner->m_dropCallbacks.onDragEnter();
        }
        if (m_owner->m_dropCallbacks.onDragOver) {
            m_owner->m_dropCallbacks.onDragOver(POINT{ pt.x, pt.y });
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        if (!m_owner || !m_canAccept || m_owner->IsSelfDragActive()) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        *pdwEffect = DROPEFFECT_COPY;
        if (m_owner->m_dropCallbacks.onDragOver) {
            m_owner->m_dropCallbacks.onDragOver(POINT{ pt.x, pt.y });
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        m_canAccept = false;
        if (m_owner && m_owner->m_dropCallbacks.onDragLeave) {
            m_owner->m_dropCallbacks.onDragLeave();
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* dataObj, DWORD, POINTL, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        const bool accept = m_canAccept;
        m_canAccept = false;
        if (!m_owner || !accept || m_owner->IsSelfDragActive()) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        const int added = m_owner->IngestDataObject(dataObj);
        *pdwEffect = (added > 0) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        if (m_owner->m_dropCallbacks.onDropCompleted) {
            m_owner->m_dropCallbacks.onDropCompleted(added);
        }
        return S_OK;
    }

private:
    ~DropTargetImpl() = default;
    LONG m_ref = 1;
    DrawerService* m_owner = nullptr;
    bool m_canAccept = false;
};

DrawerService::~DrawerService() {
    Stop();
}

const wchar_t* DrawerService::TimeGroupLabel(DrawerTimeGroup g) {
    switch (g) {
    case DrawerTimeGroup::JustNow:   return L"刚刚";
    case DrawerTimeGroup::Today:     return L"今天";
    case DrawerTimeGroup::Yesterday: return L"昨天";
    case DrawerTimeGroup::Earlier:
    default:                         return L"更早";
    }
}

void DrawerService::Start(
    HWND hwnd,
    const std::wstring& drawerDir,
    const std::wstring& pinDir,
    bool clipboardSync,
    DrawerDropCallbacks dropCallbacks,
    bool registerInProcessDropTarget
) {
    Stop();
    m_hwnd = hwnd;
    m_clipboardSync = clipboardSync;
    m_dropCallbacks = std::move(dropCallbacks);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_drawerDir = StripTrailingSlash(drawerDir);
        m_pinDir = StripTrailingSlash(pinDir);
        EnsureDirectoriesExistLocked();
        ScanDrawerDirectoryLocked();
        ScanPinDirectoryLocked();
        ++m_version;
    }

    if (m_hwnd) {
        if (registerInProcessDropTarget) {
            auto* dt = new DropTargetImpl(this);
            m_dropTarget.Attach(dt);
            const HRESULT hr = RegisterDragDrop(m_hwnd, m_dropTarget.Get());
            m_dropRegistered = SUCCEEDED(hr);
            if (!m_dropRegistered) {
                Log::Warn(L"DrawerService: RegisterDragDrop failed (hr=0x%08lX); falling back to WM_DROPFILES",
                          static_cast<unsigned long>(hr));
            } else {
                Log::Info(L"DrawerService: OLE IDropTarget registered (drawer='%s', pins='%s')",
                          drawerDir.c_str(), pinDir.c_str());
            }
        } else {
            Log::Info(L"DrawerService: in-process IDropTarget skipped (using Medium-IL DropBridge; drawer='%s', pins='%s')",
                      drawerDir.c_str(), pinDir.c_str());
        }
        if (m_clipboardSync) {
            SyncSystemClipboard(m_hwnd);
            StartWinHistoryImport();
        }
    }

    RestartWatcherThread();
}

void DrawerService::Stop() {
    StopWinHistoryImport();
    StopWatcherThread();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_winHistStarted = false;
    }
    if (m_hwnd && m_dropRegistered) {
        RevokeDragDrop(m_hwnd);
        m_dropRegistered = false;
    }
    if (m_dropTarget) {
        static_cast<DropTargetImpl*>(m_dropTarget.Get())->Detach();
        m_dropTarget.Reset();
    }
    m_hwnd = nullptr;
}

void DrawerService::UpdateSettings(const std::wstring& drawerDir, const std::wstring& pinDir, bool clipboardSync) {
    bool dirChanged = false;
    bool clipEnabledNow = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const std::wstring cleanDrawer = StripTrailingSlash(drawerDir);
        const std::wstring cleanPin = StripTrailingSlash(pinDir);
        if (cleanDrawer != m_drawerDir || cleanPin != m_pinDir) {
            m_drawerDir = cleanDrawer;
            m_pinDir = cleanPin;
            dirChanged = true;
            EnsureDirectoriesExistLocked();
            ScanDrawerDirectoryLocked();
            ScanPinDirectoryLocked();
            ++m_version;
        }
        clipEnabledNow = (!m_clipboardSync && clipboardSync);
        m_clipboardSync = clipboardSync;
    }
    if (dirChanged) {
        RestartWatcherThread();
    }
    if (clipEnabledNow && m_hwnd) {
        SyncSystemClipboard(m_hwnd);
        StartWinHistoryImport();
    }
}

void DrawerService::StopWinHistoryImport() {
    m_winHistStop.store(true);
    if (m_winHistThread.joinable()) {
        m_winHistThread.join();
    }
}

void DrawerService::StartWinHistoryImport() {
    bool shouldStart = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_winHistStarted && m_clipboardSync) {
            m_winHistStarted = true;
            shouldStart = true;
        }
    }
    if (!shouldStart || !m_hwnd) return;

    StopWinHistoryImport();
    m_winHistStop.store(false);
    HWND notifyHwnd = m_hwnd;

    m_winHistThread = std::thread([this, notifyHwnd]() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct ImportedItem {
            ClipboardEntry entry;
            std::vector<uint8_t> rawPng;
        };
        std::vector<ImportedItem> imported;

        try {
            using namespace winrt::Windows::ApplicationModel::DataTransfer;
            using namespace winrt::Windows::Foundation;
            using namespace winrt::Windows::Storage::Streams;

            if (!m_winHistStop.load() && Clipboard::IsHistoryEnabled()) {
                const uint64_t bootUtcTicks = ComputeBootUtcFileTimeTicks();
                auto histOp = Clipboard::GetHistoryItemsAsync();
                if (histOp.wait_for(std::chrono::milliseconds(2500)) == AsyncStatus::Completed) {
                    auto res = histOp.GetResults();
                    if (res && res.Status() == ClipboardHistoryItemsResultStatus::Success) {
                        auto items = res.Items();
                        const uint32_t cnt = items ? items.Size() : 0u;
                        for (uint32_t i = 0; i < cnt && imported.size() < kMaxHistoryClips; ++i) {
                            if (m_winHistStop.load()) break;
                            auto it = items.GetAt(i);
                            if (!it) continue;

                            const uint64_t tsTicks = FileTimeToU64(winrt::clock::to_file_time(it.Timestamp()));
                            if (bootUtcTicks > 0 && tsTicks < bootUtcTicks) {
                                continue; // ignore items persisted/roamed from previous boots
                            }

                            auto content = it.Content();
                            if (!content) continue;

                            ImportedItem out{};
                            out.entry.isPinned = false;
                            out.entry.writeTimeTicks = tsTicks;

                            bool got = false;
                            if (content.Contains(StandardDataFormats::Bitmap())) {
                                auto bmpOp = content.GetBitmapAsync();
                                if (bmpOp.wait_for(std::chrono::milliseconds(1500)) == AsyncStatus::Completed) {
                                    if (auto streamRef = bmpOp.GetResults()) {
                                        auto openOp = streamRef.OpenReadAsync();
                                        if (openOp.wait_for(std::chrono::milliseconds(1500)) == AsyncStatus::Completed) {
                                            if (auto stream = openOp.GetResults()) {
                                                const uint64_t sz64 = stream.Size();
                                                if (sz64 > 0 && sz64 <= kMaxRawPngBytes) {
                                                    const uint32_t sz = static_cast<uint32_t>(sz64);
                                                    DataReader reader(stream);
                                                    auto loadOp = reader.LoadAsync(sz);
                                                    if (loadOp.wait_for(std::chrono::milliseconds(2000)) == AsyncStatus::Completed) {
                                                        const uint32_t gotBytes = loadOp.GetResults();
                                                        if (gotBytes > 0) {
                                                            std::vector<uint8_t> raw(gotBytes);
                                                            reader.ReadBytes(raw);
                                                            std::shared_ptr<std::vector<uint8_t>> px;
                                                            uint32_t w = 0, hPx = 0;
                                                            if (DecodeMemoryImageToThumb(raw.data(), raw.size(), px, w, hPx)) {
                                                                out.entry.kind = ClipContentKind::Image;
                                                                out.entry.contentKey = HashClipThumb(px.get(), w, hPx);
                                                                out.entry.thumbPixels = std::move(px);
                                                                out.entry.thumbW = w;
                                                                out.entry.thumbH = hPx;
                                                                out.entry.imageVersion = m_nextImgVersion.fetch_add(1);
                                                                if (IsPngSignature(raw.data(), raw.size()) &&
                                                                    raw.size() <= kMaxHistorySinglePngBytes) {
                                                                    out.rawPng = std::move(raw);
                                                                } else {
                                                                    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
                                                                    Microsoft::WRL::ComPtr<IWICStream> wicStream;
                                                                    Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
                                                                    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frm;
                                                                    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic &&
                                                                        SUCCEEDED(wic->CreateStream(&wicStream)) && wicStream &&
                                                                        SUCCEEDED(wicStream->InitializeFromMemory(raw.data(), static_cast<DWORD>(raw.size()))) &&
                                                                        SUCCEEDED(wic->CreateDecoderFromStream(wicStream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &dec)) && dec &&
                                                                        SUCCEEDED(dec->GetFrame(0, &frm)) && frm) {
                                                                        std::vector<uint8_t> png;
                                                                        if (EncodeWicSourceToPngBytes(wic.Get(), frm.Get(), png) &&
                                                                            png.size() <= kMaxHistorySinglePngBytes) {
                                                                            out.rawPng = std::move(png);
                                                                        }
                                                                    }
                                                                }
                                                                got = true;
                                                            }
                                                        }
                                                    }
                                                    reader.DetachStream();
                                                }
                                            }
                                        } else {
                                            openOp.Cancel();
                                        }
                                    }
                                } else {
                                    bmpOp.Cancel();
                                }
                            }

                            if (!got && content.Contains(StandardDataFormats::Text())) {
                                auto txtOp = content.GetTextAsync();
                                if (txtOp.wait_for(std::chrono::milliseconds(1000)) == AsyncStatus::Completed) {
                                    std::wstring txt = txtOp.GetResults().c_str();
                                    if (txt.size() > 4096u) txt.resize(4096u);
                                    txt = TrimWs(txt);
                                    if (!txt.empty()) {
                                        out.entry.kind = ClipContentKind::Text;
                                        out.entry.contentKey = HashClipText(txt);
                                        out.entry.text = std::move(txt);
                                        got = true;
                                    }
                                } else {
                                    txtOp.Cancel();
                                }
                            }

                            if (got) {
                                imported.push_back(std::move(out));
                            }
                        }
                    }
                } else {
                    histOp.Cancel();
                }
            }
        } catch (...) {
            // Silently ignore if Clipboard History API is unavailable or restricted
        }

        if (!m_winHistStop.load() && !imported.empty()) {
            size_t added = 0;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                for (auto it = imported.rbegin(); it != imported.rend(); ++it) {
                    bool exists = false;
                    for (const auto& ex : m_historyClips) {
                        if (IsSameClipContent(ex, it->entry)) {
                            exists = true;
                            break;
                        }
                    }
                    if (!exists) {
                        it->entry.id = kHistoryIdFlag | (m_nextHistoryId++);
                        it->entry.isPinned = false;
                        const uint64_t assignedId = it->entry.id;
                        m_historyClips.push_back(std::move(it->entry));
                        if (!it->rawPng.empty()) {
                            StoreHistoryRawPngLocked(assignedId, std::move(it->rawPng));
                        }
                        ++added;
                    }
                }
                if (added > 0) {
                    std::stable_sort(m_historyClips.begin(), m_historyClips.end(),
                                     [](const ClipboardEntry& a, const ClipboardEntry& b) {
                                         return a.writeTimeTicks > b.writeTimeTicks;
                                     });
                    TrimHistoryClipsLocked();
                    ++m_version;
                }
            }
            if (added > 0 && notifyHwnd && IsWindow(notifyHwnd)) {
                PostMessageW(notifyHwnd, WM_APP_DRAWER_DIR, 0, 0);
            }
        }

        winrt::uninit_apartment();
    });
}

void DrawerService::EraseHistoryRawPngLocked(uint64_t id) {
    for (auto it = m_historyRawPngs.begin(); it != m_historyRawPngs.end(); ++it) {
        if (it->id == id) {
            if (m_historyRawPngBytesTotal >= it->bytes.size()) {
                m_historyRawPngBytesTotal -= it->bytes.size();
            } else {
                m_historyRawPngBytesTotal = 0;
            }
            m_historyRawPngs.erase(it);
            return;
        }
    }
}

void DrawerService::StoreHistoryRawPngLocked(uint64_t id, std::vector<uint8_t> rawPng) {
    if (id == 0 || rawPng.empty() || rawPng.size() > kMaxHistorySinglePngBytes) return;
    EraseHistoryRawPngLocked(id);
    while (!m_historyRawPngs.empty() &&
           m_historyRawPngBytesTotal + rawPng.size() > kMaxHistoryRawPngTotalBytes) {
        const size_t dropSz = m_historyRawPngs.front().bytes.size();
        m_historyRawPngBytesTotal = (m_historyRawPngBytesTotal >= dropSz) ? (m_historyRawPngBytesTotal - dropSz) : 0;
        m_historyRawPngs.erase(m_historyRawPngs.begin());
    }
    m_historyRawPngBytesTotal += rawPng.size();
    m_historyRawPngs.push_back(RawPngSlot{ id, std::move(rawPng) });
}

bool DrawerService::FindHistoryRawPngLocked(uint64_t id, std::vector<uint8_t>& outPng) const {
    outPng.clear();
    for (const auto& slot : m_historyRawPngs) {
        if (slot.id == id && !slot.bytes.empty()) {
            outPng = slot.bytes;
            return true;
        }
    }
    return false;
}

void DrawerService::TrimHistoryClipsLocked() {
    while (m_historyClips.size() > kMaxHistoryClips) {
        const uint64_t dropId = m_historyClips.back().id;
        m_historyClips.pop_back();
        EraseHistoryRawPngLocked(dropId);
    }
}

void DrawerService::UpsertHistoryClipLocked(ClipboardEntry entry, std::vector<uint8_t> rawPng, bool fromLiveEvent) {
    if (entry.kind == ClipContentKind::None || entry.contentKey == 0) return;

    for (size_t i = 0; i < m_historyClips.size(); ++i) {
        if (IsSameClipContent(m_historyClips[i], entry)) {
            if (!fromLiveEvent) {
                return;
            }
            ClipboardEntry existing = std::move(m_historyClips[i]);
            m_historyClips.erase(m_historyClips.begin() + static_cast<ptrdiff_t>(i));
            existing.writeTimeTicks = entry.writeTimeTicks;
            if (existing.kind == ClipContentKind::Image && entry.thumbPixels) {
                existing.thumbPixels = std::move(entry.thumbPixels);
                existing.thumbW = entry.thumbW;
                existing.thumbH = entry.thumbH;
                existing.imageVersion = entry.imageVersion;
            }
            if (!rawPng.empty()) {
                StoreHistoryRawPngLocked(existing.id, std::move(rawPng));
            }
            m_historyClips.insert(m_historyClips.begin(), std::move(existing));
            return;
        }
    }

    entry.id = kHistoryIdFlag | (m_nextHistoryId++);
    entry.isPinned = false;
    const uint64_t assignedId = entry.id;
    m_historyClips.insert(m_historyClips.begin(), std::move(entry));
    if (!rawPng.empty()) {
        StoreHistoryRawPngLocked(assignedId, std::move(rawPng));
    }
    TrimHistoryClipsLocked();
}

void DrawerService::EnsureDirectoriesExistLocked() {
    if (!m_drawerDir.empty()) {
        SHCreateDirectoryExW(nullptr, m_drawerDir.c_str(), nullptr);
    }
    if (!m_pinDir.empty()) {
        SHCreateDirectoryExW(nullptr, m_pinDir.c_str(), nullptr);
    }
}

void DrawerService::RestartWatcherThread() {
    StopWatcherThread();
    std::wstring drawerDir, pinDir;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        drawerDir = m_drawerDir;
        pinDir = m_pinDir;
    }
    if (!m_hwnd || (drawerDir.empty() && pinDir.empty())) {
        return;
    }
    m_watchStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_watchStopEvent) return;
    HANDLE stopEvt = m_watchStopEvent;
    m_watchThread = std::thread([this, stopEvt, drawerDir, pinDir]() {
        WatcherLoop(stopEvt, drawerDir, pinDir);
    });
}

void DrawerService::StopWatcherThread() {
    if (m_watchStopEvent) {
        SetEvent(m_watchStopEvent);
    }
    if (m_watchThread.joinable()) {
        m_watchThread.join();
    }
    if (m_watchStopEvent) {
        CloseHandle(m_watchStopEvent);
        m_watchStopEvent = nullptr;
    }
}

void DrawerService::WatcherLoop(HANDLE stopEvent, std::wstring drawerDir, std::wstring pinDir) {
    constexpr DWORD kFlags = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                             FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;
    HANDLE hDrawer = drawerDir.empty() ? INVALID_HANDLE_VALUE : FindFirstChangeNotificationW(drawerDir.c_str(), FALSE, kFlags);
    HANDLE hPin = pinDir.empty() ? INVALID_HANDLE_VALUE : FindFirstChangeNotificationW(pinDir.c_str(), FALSE, kFlags);

    HANDLE handles[3]{};
    DWORD count = 0;
    handles[count++] = stopEvent;
    const DWORD idxDrawer = (hDrawer != INVALID_HANDLE_VALUE) ? count : static_cast<DWORD>(-1);
    if (hDrawer != INVALID_HANDLE_VALUE) handles[count++] = hDrawer;
    const DWORD idxPin = (hPin != INVALID_HANDLE_VALUE) ? count : static_cast<DWORD>(-1);
    if (hPin != INVALID_HANDLE_VALUE) handles[count++] = hPin;

    if (count <= 1) {
        if (hDrawer != INVALID_HANDLE_VALUE) FindCloseChangeNotification(hDrawer);
        if (hPin != INVALID_HANDLE_VALUE) FindCloseChangeNotification(hPin);
        return;
    }

    while (true) {
        const DWORD wait = WaitForMultipleObjects(count, handles, FALSE, INFINITE);
        if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED) {
            break;
        }
        const DWORD signaled = wait - WAIT_OBJECT_0;
        if (signaled == idxDrawer) {
            FindNextChangeNotification(hDrawer);
        } else if (signaled == idxPin) {
            FindNextChangeNotification(hPin);
        }
        // Coalesce burst file writes (e.g. browser/WeChat multi-chunk download)
        if (WaitForSingleObject(stopEvent, 80) == WAIT_OBJECT_0) {
            break;
        }
        if (m_hwnd) {
            PostMessageW(m_hwnd, WM_APP_DRAWER_DIR, 0, 0);
        }
    }

    if (hDrawer != INVALID_HANDLE_VALUE) FindCloseChangeNotification(hDrawer);
    if (hPin != INVALID_HANDLE_VALUE) FindCloseChangeNotification(hPin);
}

uint64_t DrawerService::AssignStableId(const std::wstring& pathLower) {
    auto it = m_pathIds.find(pathLower);
    if (it != m_pathIds.end()) return it->second;
    const uint64_t id = m_nextStableId++;
    m_pathIds[pathLower] = id;
    return id;
}

bool DrawerService::IsImageExt(const std::wstring& extLower) {
    return DropIngestor::IsDrawerImageExt(extLower);
}

bool DrawerService::IsTextExt(const std::wstring& extLower) {
    return extLower == L".txt" || extLower == L".md" || extLower == L".json" ||
           extLower == L".csv" || extLower == L".log" || extLower == L".ini";
}

DrawerTimeGroup DrawerService::ClassifyTimeGroup(uint64_t fileTimeTicks, const SYSTEMTIME& localNow) {
    const uint64_t nowTicks = NowFileTimeU64();
    if (nowTicks >= fileTimeTicks && (nowTicks - fileTimeTicks) < static_cast<uint64_t>(kJustNowTicks)) {
        return DrawerTimeGroup::JustNow;
    }

    FILETIME ftUtc{};
    ftUtc.dwLowDateTime = static_cast<DWORD>(fileTimeTicks & 0xFFFFFFFFull);
    ftUtc.dwHighDateTime = static_cast<DWORD>((fileTimeTicks >> 32) & 0xFFFFFFFFull);
    FILETIME ftLocal{};
    SYSTEMTIME stItem{};
    if (!FileTimeToLocalFileTime(&ftUtc, &ftLocal) || !FileTimeToSystemTime(&ftLocal, &stItem)) {
        return DrawerTimeGroup::Earlier;
    }

    auto daySerial = [](const SYSTEMTIME& s) -> int64_t {
        FILETIME ft{};
        SYSTEMTIME d{};
        d.wYear = s.wYear;
        d.wMonth = s.wMonth;
        d.wDay = s.wDay;
        if (!SystemTimeToFileTime(&d, &ft)) return 0;
        return static_cast<int64_t>(FileTimeToU64(ft) / (86400LL * kTicksPerSec));
    };

    const int64_t diffDays = daySerial(localNow) - daySerial(stItem);
    if (diffDays <= 0) return DrawerTimeGroup::Today;
    if (diffDays == 1) return DrawerTimeGroup::Yesterday;
    return DrawerTimeGroup::Earlier;
}

bool DrawerService::ReadTextFileUtf8Or16(const std::wstring& path, size_t maxChars, std::wstring& outText) {
    outText.clear();
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, 512u * 1024u, bytes) || bytes.empty()) {
        return false;
    }

    if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) {
        const size_t wcharCount = (bytes.size() - 2) / 2;
        const size_t take = std::min(wcharCount, maxChars);
        outText.resize(take);
        if (take > 0) std::memcpy(outText.data(), bytes.data() + 2, take * 2);
        return true;
    }

    const uint8_t* ptr = bytes.data();
    size_t len = bytes.size();
    if (len >= 3 && ptr[0] == 0xEF && ptr[1] == 0xBB && ptr[2] == 0xBF) {
        ptr += 3;
        len -= 3;
    }
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reinterpret_cast<const char*>(ptr),
                                static_cast<int>(len), nullptr, 0);
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (n <= 0) {
        cp = CP_ACP;
        flags = 0;
        n = MultiByteToWideChar(cp, flags, reinterpret_cast<const char*>(ptr), static_cast<int>(len), nullptr, 0);
    }
    if (n <= 0) return false;
    outText.resize(static_cast<size_t>(n));
    MultiByteToWideChar(cp, flags, reinterpret_cast<const char*>(ptr), static_cast<int>(len), outText.data(), n);
    if (outText.size() > maxChars) outText.resize(maxChars);
    return true;
}

bool DrawerService::WriteTextFileUtf8(const std::wstring& path, const std::wstring& text) {
    if (text.empty()) return false;
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return false;
    std::vector<uint8_t> utf8(static_cast<size_t>(n) + 3u);
    utf8[0] = 0xEF; utf8[1] = 0xBB; utf8[2] = 0xBF;
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        reinterpret_cast<char*>(utf8.data() + 3), n, nullptr, nullptr);
    return WriteBytesToFile(path, utf8.data(), utf8.size());
}

std::wstring DrawerService::MakeUniqueDestPath(const std::wstring& dir, const std::wstring& desiredName) {
    const std::wstring cleanDir = StripTrailingSlash(dir);
    std::wstring candidate = cleanDir + L"\\" + desiredName;
    if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return candidate;
    }

    const size_t dot = desiredName.find_last_of(L'.');
    const std::wstring stem = (dot == std::wstring::npos) ? desiredName : desiredName.substr(0, dot);
    const std::wstring ext  = (dot == std::wstring::npos) ? std::wstring() : desiredName.substr(dot);

    for (int i = 2; i < 9999; ++i) {
        wchar_t buf[MAX_PATH]{};
        _snwprintf_s(buf, _TRUNCATE, L"%s\\%s (%d)%s", cleanDir.c_str(), stem.c_str(), i, ext.c_str());
        if (GetFileAttributesW(buf) == INVALID_FILE_ATTRIBUTES) {
            return buf;
        }
    }
    return cleanDir + L"\\" + stem + L"_" + std::to_wstring(GetTickCount64()) + ext;
}

bool DrawerService::IsPathDirectlyInDir(const std::wstring& filePath, const std::wstring& dirPath) const {
    const size_t slash = filePath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return false;
    const std::wstring parent = StripTrailingSlash(filePath.substr(0, slash));
    const std::wstring dir = StripTrailingSlash(dirPath);
    return _wcsicmp(parent.c_str(), dir.c_str()) == 0;
}

bool DrawerService::ExtractShellIconThumb(
    const std::wstring& path,
    bool isDir,
    std::shared_ptr<std::vector<uint8_t>>& outPx,
    uint32_t& outW,
    uint32_t& outH
) {
    outPx.reset();
    outW = 0;
    outH = 0;

    SHFILEINFOW sfi{};
    DWORD attrs = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    if (!SHGetFileInfoW(path.c_str(), attrs, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) || !sfi.hIcon) {
        return false;
    }

    constexpr int kSz = 64;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = kSz;
    bmi.bmiHeader.biHeight = -kSz;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bitsBlack = nullptr;
    void* bitsWhite = nullptr;
    HBITMAP hBlack = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bitsBlack, nullptr, 0);
    HBITMAP hWhite = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bitsWhite, nullptr, 0);
    HDC dc = CreateCompatibleDC(nullptr);

    bool ok = false;
    if (hBlack && hWhite && dc && bitsBlack && bitsWhite) {
        std::memset(bitsBlack, 0x00, static_cast<size_t>(kSz) * kSz * 4u);
        std::memset(bitsWhite, 0xFF, static_cast<size_t>(kSz) * kSz * 4u);

        HGDIOBJ old = SelectObject(dc, hBlack);
        DrawIconEx(dc, 0, 0, sfi.hIcon, kSz, kSz, 0, nullptr, DI_NORMAL);
        SelectObject(dc, hWhite);
        DrawIconEx(dc, 0, 0, sfi.hIcon, kSz, kSz, 0, nullptr, DI_NORMAL);
        SelectObject(dc, old);

        auto px = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(kSz) * kSz * 4u);
        const auto* pb = static_cast<const uint8_t*>(bitsBlack);
        const auto* pw = static_cast<const uint8_t*>(bitsWhite);
        bool anyNonZero = false;
        for (size_t i = 0; i < px->size(); i += 4u) {
            const int dB = static_cast<int>(pw[i + 0]) - static_cast<int>(pb[i + 0]);
            const int dG = static_cast<int>(pw[i + 1]) - static_cast<int>(pb[i + 1]);
            const int dR = static_cast<int>(pw[i + 2]) - static_cast<int>(pb[i + 2]);
            const int diff = std::clamp((dB + dG + dR) / 3, 0, 255);
            const uint8_t a = static_cast<uint8_t>(255 - diff);
            (*px)[i + 0] = std::min(pb[i + 0], a);
            (*px)[i + 1] = std::min(pb[i + 1], a);
            (*px)[i + 2] = std::min(pb[i + 2], a);
            (*px)[i + 3] = a;
            if (a > 0) anyNonZero = true;
        }
        if (anyNonZero) {
            outPx = std::move(px);
            outW = kSz;
            outH = kSz;
            ok = true;
        }
    }

    if (dc) DeleteDC(dc);
    if (hBlack) DeleteObject(hBlack);
    if (hWhite) DeleteObject(hWhite);
    DestroyIcon(sfi.hIcon);
    return ok;
}

void DrawerService::LoadThumbForFile(DrawerFileItem& item) {
    const std::wstring key = ToLowerStr(item.path);
    auto it = m_thumbCache.find(key);
    if (it != m_thumbCache.end() &&
        it->second.writeTimeTicks == item.writeTimeTicks &&
        it->second.fileSize == item.fileSize &&
        it->second.pixels) {
        item.thumbPixels = it->second.pixels;
        item.thumbW = it->second.w;
        item.thumbH = it->second.h;
        return;
    }

    std::shared_ptr<std::vector<uint8_t>> px;
    uint32_t w = 0, h = 0;

    if (item.kind == DrawerItemKind::Image) {
        std::vector<uint8_t> raw;
        if (ReadFileBytes(item.path, kMaxRawPngBytes, raw)) {
            DecodeWicBytesToPbgraThumb(raw.data(), raw.size(), px, w, h);
        }
    }
    if (!px) {
        ExtractShellIconThumb(item.path, item.kind == DrawerItemKind::Folder, px, w, h);
    }

    if (px) {
        item.thumbPixels = px;
        item.thumbW = w;
        item.thumbH = h;
        m_thumbCache[key] = ThumbCacheEntry{ item.writeTimeTicks, item.fileSize, px, w, h };
    }
}

void DrawerService::LoadClipThumbFromFile(ClipboardEntry& entry, const std::wstring& path) {
    const std::wstring key = L"clip:" + ToLowerStr(path);
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    uint64_t ticks = entry.writeTimeTicks;
    uint64_t sz = 0;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        ticks = FileTimeToU64(fad.ftLastWriteTime);
        sz = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    }
    auto it = m_thumbCache.find(key);
    if (it != m_thumbCache.end() && it->second.writeTimeTicks == ticks && it->second.fileSize == sz && it->second.pixels) {
        entry.thumbPixels = it->second.pixels;
        entry.thumbW = it->second.w;
        entry.thumbH = it->second.h;
        return;
    }
    std::vector<uint8_t> raw;
    if (ReadFileBytes(path, kMaxRawPngBytes, raw)) {
        std::shared_ptr<std::vector<uint8_t>> px;
        uint32_t w = 0, h = 0;
        if (DecodeWicBytesToPbgraThumb(raw.data(), raw.size(), px, w, h)) {
            entry.thumbPixels = px;
            entry.thumbW = w;
            entry.thumbH = h;
            m_thumbCache[key] = ThumbCacheEntry{ ticks, sz, px, w, h };
        }
    }
}

void DrawerService::ScanDrawerDirectoryLocked() {
    m_files.clear();
    if (m_drawerDir.empty()) return;

    SYSTEMTIME localNow{};
    GetLocalTime(&localNow);

    const std::wstring pattern = StripTrailingSlash(m_drawerDir) + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0 &&
            (fd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) != 0) {
            continue;
        }

        DrawerFileItem item{};
        item.name = fd.cFileName;
        item.path = StripTrailingSlash(m_drawerDir) + L"\\" + item.name;
        item.id = AssignStableId(ToLowerStr(item.path));
        item.extLower = ExtractExtensionLower(item.name);
        item.writeTimeTicks = FileTimeToU64(fd.ftLastWriteTime);
        item.fileSize = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        item.timeGroup = ClassifyTimeGroup(item.writeTimeTicks, localNow);

        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            item.kind = DrawerItemKind::Folder;
        } else if (IsImageExt(item.extLower)) {
            item.kind = DrawerItemKind::Image;
        } else if (IsTextExt(item.extLower)) {
            item.kind = DrawerItemKind::Text;
            ReadTextFileUtf8Or16(item.path, 220, item.textPreview);
        } else {
            item.kind = DrawerItemKind::File;
        }

        LoadThumbForFile(item);
        m_files.push_back(std::move(item));
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);

    std::sort(m_files.begin(), m_files.end(), [](const DrawerFileItem& a, const DrawerFileItem& b) {
        if (a.writeTimeTicks != b.writeTimeTicks) return a.writeTimeTicks > b.writeTimeTicks;
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
}

void DrawerService::ScanPinDirectoryLocked() {
    m_pinnedClips.clear();
    if (m_pinDir.empty()) return;

    const std::wstring pattern = StripTrailingSlash(m_pinDir) + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;

        const std::wstring name = fd.cFileName;
        const std::wstring path = StripTrailingSlash(m_pinDir) + L"\\" + name;
        const std::wstring ext = ExtractExtensionLower(name);

        ClipboardEntry entry{};
        entry.id = AssignStableId(L"pin:" + ToLowerStr(path));
        entry.isPinned = true;
        entry.pinnedFilePath = path;
        entry.writeTimeTicks = FileTimeToU64(fd.ftLastWriteTime);

        if (IsImageExt(ext)) {
            entry.kind = ClipContentKind::Image;
            LoadClipThumbFromFile(entry, path);
            entry.imageVersion = entry.writeTimeTicks;
            if (!m_lastPinnedImgPathLower.empty() &&
                ToLowerStr(path) == m_lastPinnedImgPathLower &&
                m_lastPinnedImgContentKey != 0) {
                entry.contentKey = m_lastPinnedImgContentKey;
            } else {
                entry.contentKey = HashClipThumb(entry.thumbPixels.get(), entry.thumbW, entry.thumbH);
            }
        } else if (IsTextExt(ext)) {
            entry.kind = ClipContentKind::Text;
            ReadTextFileUtf8Or16(path, 4096, entry.text);
            entry.text = TrimWs(entry.text);
            if (entry.text.empty()) continue;
            entry.contentKey = HashClipText(entry.text);
        } else {
            continue;
        }

        m_pinnedClips.push_back(std::move(entry));
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);

    std::sort(m_pinnedClips.begin(), m_pinnedClips.end(), [](const ClipboardEntry& a, const ClipboardEntry& b) {
        return a.writeTimeTicks > b.writeTimeTicks;
    });
}

void DrawerService::RefreshDirectories() {
    std::lock_guard<std::mutex> lock(m_mutex);
    ScanDrawerDirectoryLocked();
    ScanPinDirectoryLocked();
    ++m_version;
}

bool DrawerService::DecodeMemoryImageToThumb(
    const uint8_t* data,
    size_t size,
    std::shared_ptr<std::vector<uint8_t>>& outPx,
    uint32_t& outW,
    uint32_t& outH
) {
    return DecodeWicBytesToPbgraThumb(data, size, outPx, outW, outH);
}

bool DrawerService::DecodeDibToPngBytes(const void* dibData, size_t dibSize, std::vector<uint8_t>& outPng) {
    outPng.clear();
    std::vector<uint8_t> bmpBytes;
    if (!BuildBmpStreamFromDib(dibData, dibSize, bmpBytes)) return false;

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || !stream) return false;
    if (FAILED(stream->InitializeFromMemory(bmpBytes.data(), static_cast<DWORD>(bmpBytes.size())))) return false;

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;
    return EncodeWicSourceToPngBytes(wic.Get(), frame.Get(), outPng);
}

bool DrawerService::SavePngBytesToFile(const uint8_t* data, size_t size, const std::wstring& destPath) {
    return WriteBytesToFile(destPath, data, size);
}

int DrawerService::IngestHDrop(HDROP hDrop) {
    std::wstring drawerDir;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        drawerDir = m_drawerDir;
        EnsureDirectoriesExistLocked();
    }
    const int added = DropIngestor::IngestHDrop(hDrop, drawerDir);
    if (added > 0) {
        RefreshDirectories();
    }
    return added;
}

int DrawerService::IngestDataObject(IDataObject* dataObj) {
    std::wstring drawerDir;
    HWND notifyHwnd = m_hwnd;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        drawerDir = m_drawerDir;
        EnsureDirectoriesExistLocked();
    }
    const int added = DropIngestor::IngestDataObject(
        dataObj,
        drawerDir,
        [notifyHwnd](int n) {
            if (n > 0 && notifyHwnd && IsWindow(notifyHwnd)) {
                PostMessageW(notifyHwnd, WM_APP_DRAWER_DIR, 0, 0);
            }
        }
    );
    if (added > 0) {
        RefreshDirectories();
    }
    return added;
}

bool DrawerService::SyncSystemClipboard(HWND hwnd) {
    bool syncOn = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        syncOn = m_clipboardSync;
    }
    if (!syncOn) return true;

    const DWORD seq = GetClipboardSequenceNumber();
    if (seq != 0 && (seq == m_lastSelfClipSeq.load() || seq == m_lastSyncedClipSeq.load())) {
        return true;
    }

    if (!OpenClipboard(hwnd)) {
        return false; // momentarily locked by another app; caller retries after 40ms
    }

    if (ShouldExcludeFromClipboardHistory()) {
        CloseClipboard();
        m_lastSyncedClipSeq.store(seq);
        return true;
    }

    ClipboardEntry nextLive{};
    nextLive.id = 0;
    nextLive.isPinned = false;
    nextLive.writeTimeTicks = NowFileTimeU64();
    std::vector<uint8_t> capturedPngBytes;
    bool found = false;

    // 1. Registered PNG image on clipboard
    const UINT cfPng = RegisterPngFormat();
    if (!found && cfPng != 0 && IsClipboardFormatAvailable(cfPng)) {
        if (HANDLE h = GetClipboardData(cfPng)) {
            const SIZE_T sz = GlobalSize(h);
            if (sz > 0 && sz <= kMaxRawPngBytes) {
                if (const void* p = GlobalLock(h)) {
                    capturedPngBytes.resize(sz);
                    std::memcpy(capturedPngBytes.data(), p, sz);
                    GlobalUnlock(h);
                    std::shared_ptr<std::vector<uint8_t>> px;
                    uint32_t w = 0, hPx = 0;
                    if (DecodeMemoryImageToThumb(capturedPngBytes.data(), capturedPngBytes.size(), px, w, hPx)) {
                        nextLive.kind = ClipContentKind::Image;
                        nextLive.contentKey = HashClipThumb(px.get(), w, hPx);
                        nextLive.thumbPixels = std::move(px);
                        nextLive.thumbW = w;
                        nextLive.thumbH = hPx;
                        nextLive.imageVersion = m_nextImgVersion.fetch_add(1);
                        found = true;
                    }
                }
            }
        }
    }

    // 2. CF_DIB / CF_DIBV5 image
    if (!found && (IsClipboardFormatAvailable(CF_DIBV5) || IsClipboardFormatAvailable(CF_DIB))) {
        const UINT cf = IsClipboardFormatAvailable(CF_DIBV5) ? CF_DIBV5 : CF_DIB;
        if (HANDLE h = GetClipboardData(cf)) {
            const SIZE_T sz = GlobalSize(h);
            if (sz >= sizeof(BITMAPINFOHEADER) && sz <= 64u * 1024u * 1024u) {
                if (const void* p = GlobalLock(h)) {
                    const bool ok = DecodeDibToPngBytes(p, sz, capturedPngBytes);
                    GlobalUnlock(h);
                    if (ok && !capturedPngBytes.empty()) {
                        std::shared_ptr<std::vector<uint8_t>> px;
                        uint32_t w = 0, hPx = 0;
                        if (DecodeMemoryImageToThumb(capturedPngBytes.data(), capturedPngBytes.size(), px, w, hPx)) {
                            nextLive.kind = ClipContentKind::Image;
                            nextLive.contentKey = HashClipThumb(px.get(), w, hPx);
                            nextLive.thumbPixels = std::move(px);
                            nextLive.thumbW = w;
                            nextLive.thumbH = hPx;
                            nextLive.imageVersion = m_nextImgVersion.fetch_add(1);
                            found = true;
                        }
                    }
                }
            }
        }
    }

    // 3. Single copied image file path in CF_HDROP
    if (!found && IsClipboardFormatAvailable(CF_HDROP)) {
        if (HANDLE h = GetClipboardData(CF_HDROP)) {
            if (auto hDrop = static_cast<HDROP>(GlobalLock(h))) {
                const UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                if (cnt == 1) {
                    wchar_t pBuf[MAX_PATH]{};
                    if (DragQueryFileW(hDrop, 0, pBuf, MAX_PATH) > 0) {
                        const std::wstring fp(pBuf);
                        if (IsImageExt(ExtractExtensionLower(fp))) {
                            std::vector<uint8_t> fileBytes;
                            if (ReadFileBytes(fp, kMaxRawPngBytes, fileBytes)) {
                                std::shared_ptr<std::vector<uint8_t>> px;
                                uint32_t w = 0, hPx = 0;
                                if (DecodeMemoryImageToThumb(fileBytes.data(), fileBytes.size(), px, w, hPx)) {
                                    nextLive.kind = ClipContentKind::Image;
                                    nextLive.contentKey = HashClipThumb(px.get(), w, hPx);
                                    nextLive.thumbPixels = std::move(px);
                                    nextLive.thumbW = w;
                                    nextLive.thumbH = hPx;
                                    nextLive.imageVersion = m_nextImgVersion.fetch_add(1);
                                    if (IsPngSignature(fileBytes.data(), fileBytes.size())) {
                                        capturedPngBytes = std::move(fileBytes);
                                    } else {
                                        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
                                        Microsoft::WRL::ComPtr<IWICStream> wicStream;
                                        Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
                                        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frm;
                                        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic &&
                                            SUCCEEDED(wic->CreateStream(&wicStream)) && wicStream &&
                                            SUCCEEDED(wicStream->InitializeFromMemory(fileBytes.data(), static_cast<DWORD>(fileBytes.size()))) &&
                                            SUCCEEDED(wic->CreateDecoderFromStream(wicStream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &dec)) && dec &&
                                            SUCCEEDED(dec->GetFrame(0, &frm)) && frm) {
                                            EncodeWicSourceToPngBytes(wic.Get(), frm.Get(), capturedPngBytes);
                                        }
                                    }
                                    found = true;
                                }
                            }
                        }
                    }
                }
                GlobalUnlock(h);
            }
        }
    }

    // 4. Unicode text (strictly in memory — never written to disk unless user clicks Pin)
    if (!found && IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const auto* raw = static_cast<const wchar_t*>(GlobalLock(h))) {
                const SIZE_T maxW = GlobalSize(h) / sizeof(wchar_t);
                size_t len = 0;
                while (len < maxW && len < 4096u && raw[len] != L'\0') ++len;
                std::wstring txt = TrimWs(std::wstring(raw, len));
                GlobalUnlock(h);
                if (!txt.empty()) {
                    nextLive.kind = ClipContentKind::Text;
                    nextLive.contentKey = HashClipText(txt);
                    nextLive.text = std::move(txt);
                    found = true;
                }
            }
        }
    }

    CloseClipboard();
    m_lastSyncedClipSeq.store(seq);

    if (found) {
        std::lock_guard<std::mutex> lock(m_mutex);
        UpsertHistoryClipLocked(std::move(nextLive), std::move(capturedPngBytes), true);
        ++m_version;
    }
    return true;
}

bool DrawerService::PinClipboardItem(uint64_t id) {
    ClipboardEntry targetCopy;
    std::vector<uint8_t> cachedPng;
    bool isTopLive = false;
    std::wstring pinDir;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (size_t i = 0; i < m_historyClips.size(); ++i) {
            if (m_historyClips[i].id == id) {
                targetCopy = m_historyClips[i];
                isTopLive = (i == 0);
                FindHistoryRawPngLocked(id, cachedPng);
                break;
            }
        }
        pinDir = m_pinDir;
        EnsureDirectoriesExistLocked();
    }
    if (pinDir.empty() || targetCopy.kind == ClipContentKind::None) {
        return false;
    }

    if (targetCopy.kind == ClipContentKind::Text && !targetCopy.text.empty()) {
        // Avoid duplicating identical already-pinned text
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& p : m_pinnedClips) {
                if (p.kind == ClipContentKind::Text && p.text == targetCopy.text) {
                    return true;
                }
            }
        }
        wchar_t fname[64]{};
        _snwprintf_s(fname, _TRUNCATE, L"pin_%llu.txt", static_cast<unsigned long long>(GetTickCount64()));
        const std::wstring dest = MakeUniqueDestPath(pinDir, fname);
        if (!WriteTextFileUtf8(dest, targetCopy.text)) return false;
        RefreshDirectories();
        return true;
    }

    if (targetCopy.kind == ClipContentKind::Image) {
        std::vector<uint8_t> pngBytes = std::move(cachedPng);
        if (pngBytes.empty() && isTopLive && m_hwnd) {
            // Re-read raw PNG/DIB bytes from live system clipboard if top item wasn't cached in RAM
            if (OpenClipboard(m_hwnd)) {
                const UINT cfPng = RegisterPngFormat();
                if (cfPng != 0 && IsClipboardFormatAvailable(cfPng)) {
                    if (HANDLE h = GetClipboardData(cfPng)) {
                        const SIZE_T sz = GlobalSize(h);
                        if (sz > 0 && sz <= kMaxRawPngBytes) {
                            if (const void* p = GlobalLock(h)) {
                                pngBytes.resize(sz);
                                std::memcpy(pngBytes.data(), p, sz);
                                GlobalUnlock(h);
                            }
                        }
                    }
                }
                if (pngBytes.empty() && (IsClipboardFormatAvailable(CF_DIBV5) || IsClipboardFormatAvailable(CF_DIB))) {
                    const UINT cf = IsClipboardFormatAvailable(CF_DIBV5) ? CF_DIBV5 : CF_DIB;
                    if (HANDLE h = GetClipboardData(cf)) {
                        const SIZE_T sz = GlobalSize(h);
                        if (sz >= sizeof(BITMAPINFOHEADER) && sz <= 64u * 1024u * 1024u) {
                            if (const void* p = GlobalLock(h)) {
                                DecodeDibToPngBytes(p, sz, pngBytes);
                                GlobalUnlock(h);
                            }
                        }
                    }
                }
                if (pngBytes.empty() && IsClipboardFormatAvailable(CF_HDROP)) {
                    if (HANDLE h = GetClipboardData(CF_HDROP)) {
                        if (auto hDrop = static_cast<HDROP>(GlobalLock(h))) {
                            wchar_t pBuf[MAX_PATH]{};
                            if (DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0) == 1 &&
                                DragQueryFileW(hDrop, 0, pBuf, MAX_PATH) > 0 &&
                                IsImageExt(ExtractExtensionLower(pBuf))) {
                                ReadFileBytes(pBuf, kMaxRawPngBytes, pngBytes);
                            }
                            GlobalUnlock(h);
                        }
                    }
                }
                CloseClipboard();
            }
        }
        if (pngBytes.empty() && targetCopy.thumbPixels && targetCopy.thumbW > 0 && targetCopy.thumbH > 0) {
            // Fallback: encode thumbnail if raw buffer was evicted under memory budget
            Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
                Microsoft::WRL::ComPtr<IWICBitmap> bmp;
                if (SUCCEEDED(wic->CreateBitmapFromMemory(
                        targetCopy.thumbW, targetCopy.thumbH, GUID_WICPixelFormat32bppPBGRA,
                        targetCopy.thumbW * 4u, static_cast<UINT>(targetCopy.thumbPixels->size()),
                        targetCopy.thumbPixels->data(), &bmp)) && bmp) {
                    EncodeWicSourceToPngBytes(wic.Get(), bmp.Get(), pngBytes);
                }
            }
        }
        if (!pngBytes.empty()) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                for (const auto& p : m_pinnedClips) {
                    if (p.kind == ClipContentKind::Image && targetCopy.contentKey != 0 && p.contentKey == targetCopy.contentKey) {
                        return true;
                    }
                }
            }
            wchar_t fname[64]{};
            _snwprintf_s(fname, _TRUNCATE, L"pin_%llu.png", static_cast<unsigned long long>(GetTickCount64()));
            const std::wstring dest = MakeUniqueDestPath(pinDir, fname);
            if (!SavePngBytesToFile(pngBytes.data(), pngBytes.size(), dest)) return false;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_lastPinnedLiveImgVer = targetCopy.imageVersion;
                m_lastPinnedImgContentKey = targetCopy.contentKey;
                m_lastPinnedImgPathLower = ToLowerStr(dest);
            }
            RefreshDirectories();
            return true;
        }
    }

    return false;
}

bool DrawerService::UnpinClipboardItem(uint64_t id) {
    std::wstring path;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& p : m_pinnedClips) {
            if (p.id == id) {
                path = p.pinnedFilePath;
                break;
            }
        }
    }
    if (path.empty()) return false;
    const bool ok = (DeleteFileW(path.c_str()) != FALSE);
    if (ok) RefreshDirectories();
    return ok;
}

bool DrawerService::RemoveDrawerFile(uint64_t id) {
    std::wstring path;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& f : m_files) {
            if (f.id == id) {
                path = f.path;
                break;
            }
        }
    }
    if (path.empty()) return false;
    std::error_code ec;
    const uintmax_t removed = std::filesystem::remove_all(path, ec);
    if (!ec && removed > 0) {
        RefreshDirectories();
        return true;
    }
    return false;
}

int DrawerService::ClearAllDrawerFiles() {
    std::vector<std::wstring> paths;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& f : m_files) paths.push_back(f.path);
    }
    int count = 0;
    for (const auto& p : paths) {
        std::error_code ec;
        if (std::filesystem::remove_all(p, ec) > 0 && !ec) ++count;
    }
    RefreshDirectories();
    return count;
}

int DrawerService::ClearAllPinnedClips() {
    std::vector<std::wstring> paths;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& c : m_pinnedClips) {
            if (!c.pinnedFilePath.empty()) paths.push_back(c.pinnedFilePath);
        }
    }
    int count = 0;
    for (const auto& p : paths) {
        if (DeleteFileW(p.c_str())) ++count;
    }
    RefreshDirectories();
    return count;
}

int DrawerService::ClearAllClipboard() {
    // Only clear unpinned in-memory history; pinned items persist until manually unpinned
    int histRemoved = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        histRemoved = static_cast<int>(m_historyClips.size());
        m_historyClips.clear();
        m_historyRawPngs.clear();
        m_historyRawPngBytesTotal = 0;
        // Prevent the item currently on the OS clipboard from re-appearing until user copies again
        m_lastSyncedClipSeq.store(GetClipboardSequenceNumber());
        ++m_version;
    }
    return histRemoved;
}

bool DrawerService::CopyClipboardItemToSystem(HWND hwnd, uint64_t id) {
    ClipboardEntry target;
    std::vector<uint8_t> cachedPng;
    bool found = false;
    bool isTopHistory = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (size_t i = 0; i < m_historyClips.size(); ++i) {
            if (m_historyClips[i].id == id) {
                target = m_historyClips[i];
                isTopHistory = (i == 0);
                FindHistoryRawPngLocked(id, cachedPng);
                found = true;
                break;
            }
        }
        if (!found) {
            for (const auto& p : m_pinnedClips) {
                if (p.id == id) {
                    target = p;
                    found = true;
                    break;
                }
            }
        }
    }
    if (!found) return false;
    if (isTopHistory && !target.isPinned &&
        GetClipboardSequenceNumber() == m_lastSyncedClipSeq.load()) {
        return true; // top history item is already on the system clipboard
    }

    if (!OpenClipboard(hwnd)) return false;
    EmptyClipboard();

    bool ok = false;
    if (target.kind == ClipContentKind::Text && !target.text.empty()) {
        const SIZE_T bytes = (target.text.size() + 1u) * sizeof(wchar_t);
        if (HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
            if (void* p = GlobalLock(hMem)) {
                std::memcpy(p, target.text.c_str(), bytes);
                GlobalUnlock(hMem);
                ok = (SetClipboardData(CF_UNICODETEXT, hMem) != nullptr);
            }
            if (!ok) GlobalFree(hMem);
        }
    } else if (target.kind == ClipContentKind::Image) {
        std::vector<uint8_t> png = std::move(cachedPng);
        if (png.empty() && !target.pinnedFilePath.empty()) {
            ReadFileBytes(target.pinnedFilePath, kMaxRawPngBytes, png);
        }
        if (png.empty() && target.thumbPixels && target.thumbW > 0 && target.thumbH > 0) {
            Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
                Microsoft::WRL::ComPtr<IWICBitmap> bmp;
                if (SUCCEEDED(wic->CreateBitmapFromMemory(
                        target.thumbW, target.thumbH, GUID_WICPixelFormat32bppPBGRA,
                        target.thumbW * 4u, static_cast<UINT>(target.thumbPixels->size()),
                        target.thumbPixels->data(), &bmp)) && bmp) {
                    EncodeWicSourceToPngBytes(wic.Get(), bmp.Get(), png);
                }
            }
        }
        if (!png.empty()) {
            const UINT cfPng = RegisterPngFormat();
            if (cfPng != 0) {
                if (HGLOBAL hPng = GlobalAlloc(GMEM_MOVEABLE, png.size())) {
                    if (void* p = GlobalLock(hPng)) {
                        std::memcpy(p, png.data(), png.size());
                        GlobalUnlock(hPng);
                        if (SetClipboardData(cfPng, hPng)) {
                            ok = true;
                        } else {
                            GlobalFree(hPng);
                        }
                    } else {
                        GlobalFree(hPng);
                    }
                }
            }
            std::vector<uint8_t> dib;
            if (DecodePngBytesToDibBytes(png, dib)) {
                if (HGLOBAL hDib = GlobalAlloc(GMEM_MOVEABLE, dib.size())) {
                    if (void* p = GlobalLock(hDib)) {
                        std::memcpy(p, dib.data(), dib.size());
                        GlobalUnlock(hDib);
                        if (SetClipboardData(CF_DIB, hDib)) {
                            ok = true;
                        } else {
                            GlobalFree(hDib);
                        }
                    } else {
                        GlobalFree(hDib);
                    }
                }
            }
        }
    }

    CloseClipboard();
    if (ok) {
        const DWORD newSeq = GetClipboardSequenceNumber();
        m_lastSelfClipSeq.store(newSeq);
        m_lastSyncedClipSeq.store(newSeq);
        std::lock_guard<std::mutex> lock(m_mutex);
        target.writeTimeTicks = NowFileTimeU64();
        target.isPinned = false;
        UpsertHistoryClipLocked(std::move(target), {}, true);
        ++m_version;
    }
    return ok;
}

bool DrawerService::StartFileDragOut(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return false;

    std::vector<PIDLIST_ABSOLUTE> pidls;
    std::vector<LPCITEMIDLIST> constPidls;
    pidls.reserve(paths.size());
    constPidls.reserve(paths.size());
    for (const auto& p : paths) {
        if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(p.c_str())) {
            pidls.push_back(pidl);
            constPidls.push_back(pidl);
        }
    }
    if (pidls.empty()) return false;

    Microsoft::WRL::ComPtr<IShellItemArray> arr;
    Microsoft::WRL::ComPtr<IDataObject> dataObj;
    const HRESULT hrArr = SHCreateShellItemArrayFromIDLists(
        static_cast<UINT>(constPidls.size()),
        constPidls.data(),
        &arr
    );
    bool dropped = false;
    if (SUCCEEDED(hrArr) && arr && SUCCEEDED(arr->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&dataObj))) && dataObj) {
        Microsoft::WRL::ComPtr<IDropSource> dropSrc;
        dropSrc.Attach(new SimpleDropSource());
        DWORD effect = DROPEFFECT_NONE;
        m_selfDragActive.store(true);
        const HRESULT hrDrop = DoDragDrop(dataObj.Get(), dropSrc.Get(), DROPEFFECT_COPY, &effect);
        m_selfDragActive.store(false);
        dropped = (hrDrop == DRAGDROP_S_DROP);
    }

    for (auto pidl : pidls) ILFree(pidl);
    return dropped;
}

bool DrawerService::StartClipDragOut(uint64_t id) {
    ClipboardEntry target;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& h : m_historyClips) {
            if (h.id == id) {
                target = h;
                found = true;
                break;
            }
        }
        if (!found) {
            for (const auto& p : m_pinnedClips) {
                if (p.id == id) {
                    target = p;
                    found = true;
                    break;
                }
            }
        }
    }
    if (!found) return false;
    if (target.kind == ClipContentKind::Image && !target.pinnedFilePath.empty()) {
        return StartFileDragOut({ target.pinnedFilePath });
    }
    if (target.kind == ClipContentKind::Text && !target.text.empty()) {
        Microsoft::WRL::ComPtr<IDataObject> dataObj;
        dataObj.Attach(new TextDataObject(target.text));
        Microsoft::WRL::ComPtr<IDropSource> dropSrc;
        dropSrc.Attach(new SimpleDropSource());
        DWORD effect = DROPEFFECT_NONE;
        m_selfDragActive.store(true);
        const HRESULT hrDrop = DoDragDrop(dataObj.Get(), dropSrc.Get(), DROPEFFECT_COPY, &effect);
        m_selfDragActive.store(false);
        return (hrDrop == DRAGDROP_S_DROP);
    }
    return false;
}

DrawerSnapshot DrawerService::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    DrawerSnapshot snap{};
    snap.version = m_version;
    snap.drawerDir = m_drawerDir;
    snap.pinDir = m_pinDir;
    snap.files = m_files;
    snap.historyClips = m_historyClips;
    snap.pinnedClips = m_pinnedClips;
    return snap;
}

} // namespace yland
