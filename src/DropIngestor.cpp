#include "DropIngestor.h"
#include "Version.h"

#include <ole2.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <thread>
#include <vector>

namespace yland::DropIngestor {

namespace {

constexpr size_t kMaxRawImageBytes = 24u * 1024u * 1024u;
constexpr size_t kMaxVirtualFileBytes = 128u * 1024u * 1024u;

UINT RegisterPngFormat() {
    static UINT fmt = RegisterClipboardFormatW(L"PNG");
    return fmt;
}

UINT RegisterImagePngMimeFormat() {
    static UINT fmt = RegisterClipboardFormatW(L"image/png");
    return fmt;
}

UINT RegisterFileGroupDescWFormat() {
    static UINT fmt = RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW);
    return fmt;
}

UINT RegisterFileContentsFormat() {
    static UINT fmt = RegisterClipboardFormatW(CFSTR_FILECONTENTS);
    return fmt;
}

UINT RegisterHtmlFormat() {
    static UINT fmt = RegisterClipboardFormatW(L"HTML Format");
    return fmt;
}

std::wstring ToLowerW(std::wstring s) {
    for (wchar_t& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

std::string ToLowerA(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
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

std::wstring ExtractExtensionLower(const std::wstring& name) {
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot + 1 >= name.size()) {
        return {};
    }
    return ToLowerW(name.substr(dot));
}

bool IsPathDirectlyInDir(const std::wstring& filePath, const std::wstring& dirPath) {
    const size_t slash = filePath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return false;
    const std::wstring parent = StripTrailingSlash(filePath.substr(0, slash));
    const std::wstring dir = StripTrailingSlash(dirPath);
    return _wcsicmp(parent.c_str(), dir.c_str()) == 0;
}

bool UpdateFileTimeToNow(const std::wstring& path) {
    HANDLE hFile = CreateFileW(
        path.c_str(), FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr
    );
    if (hFile == INVALID_HANDLE_VALUE) return false;
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    const BOOL ok = SetFileTime(hFile, nullptr, nullptr, &ft);
    CloseHandle(hFile);
    return ok != FALSE;
}

std::wstring MakeUniqueDestPath(const std::wstring& dir, const std::wstring& desiredName) {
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

std::wstring MakeTimestampedName(const wchar_t* prefix, const wchar_t* ext) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[96]{};
    _snwprintf_s(buf, _TRUNCATE, L"%s_%04u%02u%02u_%02u%02u%02u%s",
                 prefix, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, ext);
    return buf;
}

std::wstring SanitizeFileNameStem(const std::wstring& raw, size_t maxLen) {
    std::wstring out;
    out.reserve(std::min(raw.size(), maxLen));
    for (wchar_t ch : raw) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') {
            if (!out.empty() && out.back() != L' ') out.push_back(L' ');
            continue;
        }
        if (ch < 0x20 || ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
            ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') {
            continue;
        }
        out.push_back(ch);
        if (out.size() >= maxLen) break;
    }
    out = TrimWs(out);
    while (!out.empty() && (out.back() == L'.' || out.back() == L' ')) {
        out.pop_back();
    }
    return out;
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

bool WriteTextFileUtf8(const std::wstring& path, const std::wstring& text) {
    if (text.empty()) return false;
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return false;
    std::vector<uint8_t> utf8(static_cast<size_t>(n) + 3u);
    utf8[0] = 0xEF; utf8[1] = 0xBB; utf8[2] = 0xBF;
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        reinterpret_cast<char*>(utf8.data() + 3), n, nullptr, nullptr);
    return WriteBytesToFile(path, utf8.data(), utf8.size());
}

std::wstring MultiByteToWideAuto(const char* data, size_t len) {
    if (!data || len == 0) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, static_cast<int>(len), nullptr, 0);
    UINT cp = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (n <= 0) {
        cp = CP_ACP;
        flags = 0;
        n = MultiByteToWideChar(cp, flags, data, static_cast<int>(len), nullptr, 0);
    }
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(cp, flags, data, static_cast<int>(len), out.data(), n);
    return out;
}

bool ReadStgMediumBytes(const STGMEDIUM& stg, size_t maxBytes, std::vector<uint8_t>& out) {
    out.clear();
    if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
        const SIZE_T sz = GlobalSize(stg.hGlobal);
        if (sz == 0 || sz > maxBytes) return false;
        const void* ptr = GlobalLock(stg.hGlobal);
        if (!ptr) return false;
        out.resize(sz);
        std::memcpy(out.data(), ptr, sz);
        GlobalUnlock(stg.hGlobal);
        return true;
    }
    if (stg.tymed == TYMED_ISTREAM && stg.pstm) {
        uint8_t buf[16384]{};
        ULONG readBytes = 0;
        while (stg.pstm->Read(buf, sizeof(buf), &readBytes) == S_OK && readBytes > 0) {
            if (out.size() + readBytes > maxBytes) {
                out.clear();
                return false;
            }
            out.insert(out.end(), buf, buf + readBytes);
        }
        return !out.empty();
    }
    return false;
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
    bfh.bfType = 0x4D42;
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
    if (sz == 0 || sz > kMaxRawImageBytes) return false;
    const void* ptr = GlobalLock(hMem);
    if (!ptr) return false;
    outPng.resize(sz);
    std::memcpy(outPng.data(), ptr, sz);
    GlobalUnlock(hMem);
    return true;
}

bool SaveDibToPngFile(const void* dibData, size_t dibSize, const std::wstring& destPath) {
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

    std::vector<uint8_t> png;
    if (!EncodeWicSourceToPngBytes(wic.Get(), frame.Get(), png)) return false;
    return WriteBytesToFile(destPath, png.data(), png.size());
}

bool CopyFileOrDirToDrawer(const std::wstring& srcPath, const std::wstring& drawerDir) {
    if (drawerDir.empty() || srcPath.empty()) return false;
    if (IsPathDirectlyInDir(srcPath, drawerDir)) return false;

    const DWORD attrs = GetFileAttributesW(srcPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) return false;

    const size_t slash = srcPath.find_last_of(L"\\/");
    const std::wstring baseName = (slash == std::wstring::npos) ? srcPath : srcPath.substr(slash + 1);
    const std::wstring destPath = MakeUniqueDestPath(drawerDir, baseName);

    std::error_code ec;
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        std::filesystem::copy(srcPath, destPath, std::filesystem::copy_options::recursive, ec);
        if (ec) return false;
    } else {
        if (!CopyFileW(srcPath.c_str(), destPath.c_str(), TRUE)) {
            return false;
        }
    }
    UpdateFileTimeToNow(destPath);
    return true;
}

void ReplaceAllA(std::string& s, const char* from, const char* to) {
    const size_t fromLen = std::strlen(from);
    const size_t toLen = std::strlen(to);
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, fromLen, to);
        pos += toLen;
    }
}

std::string ExtractImgSrcFromHtmlBytes(const std::vector<uint8_t>& raw) {
    if (raw.empty()) return {};
    size_t len = raw.size();
    while (len > 0 && raw[len - 1] == '\0') --len;
    if (len == 0) return {};

    const std::string html(reinterpret_cast<const char*>(raw.data()), len);
    const std::string lower = ToLowerA(html);

    size_t searchPos = 0;
    while (true) {
        const size_t imgPos = lower.find("<img", searchPos);
        if (imgPos == std::string::npos) return {};
        const size_t nextChIdx = imgPos + 4;
        if (nextChIdx >= lower.size()) return {};
        const unsigned char nextCh = static_cast<unsigned char>(lower[nextChIdx]);
        if (!std::isspace(nextCh) && nextCh != '>' && nextCh != '/') {
            searchPos = nextChIdx;
            continue;
        }
        const size_t tagEnd = lower.find('>', imgPos);
        if (tagEnd == std::string::npos) return {};

        size_t attrPos = nextChIdx;
        while (attrPos < tagEnd) {
            const size_t srcIdx = lower.find("src", attrPos);
            if (srcIdx == std::string::npos || srcIdx >= tagEnd) break;
            const char prev = lower[srcIdx - 1];
            if (!std::isspace(static_cast<unsigned char>(prev))) {
                attrPos = srcIdx + 3;
                continue;
            }
            size_t p = srcIdx + 3;
            while (p < tagEnd && std::isspace(static_cast<unsigned char>(lower[p]))) ++p;
            if (p >= tagEnd || lower[p] != '=') {
                attrPos = p;
                continue;
            }
            ++p;
            while (p < tagEnd && std::isspace(static_cast<unsigned char>(lower[p]))) ++p;
            if (p >= tagEnd) break;

            std::string val;
            if (html[p] == '"' || html[p] == '\'') {
                const char quote = html[p++];
                const size_t endQ = html.find(quote, p);
                if (endQ == std::string::npos || endQ > tagEnd) break;
                val = html.substr(p, endQ - p);
            } else {
                size_t endU = p;
                while (endU < tagEnd && !std::isspace(static_cast<unsigned char>(html[endU])) && html[endU] != '>') {
                    ++endU;
                }
                val = html.substr(p, endU - p);
            }
            ReplaceAllA(val, "&amp;", "&");
            ReplaceAllA(val, "&#38;", "&");
            if (!val.empty()) {
                return val;
            }
            break;
        }
        searchPos = tagEnd + 1;
    }
}

std::string ReadImgSrcFromHtmlFormat(IDataObject* dataObj) {
    if (!dataObj) return {};
    const UINT cfHtml = RegisterHtmlFormat();
    if (cfHtml == 0) return {};
    FORMATETC fe{ static_cast<CLIPFORMAT>(cfHtml), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL | TYMED_ISTREAM };
    STGMEDIUM stg{};
    if (FAILED(dataObj->GetData(&fe, &stg))) return {};
    std::vector<uint8_t> htmlBytes;
    const bool ok = ReadStgMediumBytes(stg, 2u * 1024u * 1024u, htmlBytes);
    ReleaseStgMedium(&stg);
    if (!ok) return {};
    return ExtractImgSrcFromHtmlBytes(htmlBytes);
}

bool HasHtmlImgFormat(IDataObject* dataObj) {
    if (!dataObj) return false;
    const UINT cfHtml = RegisterHtmlFormat();
    if (cfHtml == 0) return false;
    FORMATETC fe{ static_cast<CLIPFORMAT>(cfHtml), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL | TYMED_ISTREAM };
    if (dataObj->QueryGetData(&fe) != S_OK) return false;
    return !ReadImgSrcFromHtmlFormat(dataObj).empty();
}

std::wstring ExtensionFromMimeA(const std::string& mimeLower) {
    if (mimeLower.find("png") != std::string::npos) return L".png";
    if (mimeLower.find("webp") != std::string::npos) return L".webp";
    if (mimeLower.find("gif") != std::string::npos) return L".gif";
    if (mimeLower.find("bmp") != std::string::npos) return L".bmp";
    if (mimeLower.find("icon") != std::string::npos) return L".ico";
    if (mimeLower.find("tiff") != std::string::npos) return L".tif";
    if (mimeLower.find("svg") != std::string::npos) return L".svg";
    if (mimeLower.find("jpeg") != std::string::npos || mimeLower.find("jpg") != std::string::npos) return L".jpg";
    return {};
}

std::wstring ExtensionFromUrlPath(const std::wstring& urlPath) {
    const size_t q = urlPath.find_first_of(L"?#");
    const std::wstring clean = (q == std::wstring::npos) ? urlPath : urlPath.substr(0, q);
    const size_t slash = clean.find_last_of(L"/\\");
    const std::wstring file = (slash == std::wstring::npos) ? clean : clean.substr(slash + 1);
    const std::wstring ext = ExtractExtensionLower(file);
    if (IsDrawerImageExt(ext)) return ext;
    return {};
}

bool SaveDataImageUri(const std::string& uri, const std::wstring& drawerDir) {
    const std::string prefix = "data:image/";
    if (uri.size() <= prefix.size() || ToLowerA(uri.substr(0, prefix.size())) != prefix) {
        return false;
    }
    const size_t comma = uri.find(',');
    if (comma == std::string::npos) return false;
    const std::string header = ToLowerA(uri.substr(prefix.size(), comma - prefix.size()));
    if (header.find(";base64") == std::string::npos) return false;
    std::wstring ext = ExtensionFromMimeA(header);
    if (ext.empty()) ext = L".png";

    const char* b64 = uri.c_str() + comma + 1;
    const DWORD b64Len = static_cast<DWORD>(uri.size() - comma - 1);
    DWORD outLen = 0;
    if (!CryptStringToBinaryA(b64, b64Len, CRYPT_STRING_BASE64, nullptr, &outLen, nullptr, nullptr) ||
        outLen == 0 || outLen > kMaxRawImageBytes) {
        return false;
    }
    std::vector<uint8_t> decoded(outLen);
    if (!CryptStringToBinaryA(b64, b64Len, CRYPT_STRING_BASE64, decoded.data(), &outLen, nullptr, nullptr) || outLen == 0) {
        return false;
    }
    const std::wstring dest = MakeUniqueDestPath(drawerDir, MakeTimestampedName(L"图片", ext.c_str()));
    return WriteBytesToFile(dest, decoded.data(), outLen);
}

void DownloadImageUrlAsync(
    std::wstring urlW,
    std::wstring drawerDir,
    std::function<void(int)> onAsyncAdded
) {
    std::thread([urlW = std::move(urlW), drawerDir = std::move(drawerDir), onAsyncAdded = std::move(onAsyncAdded)]() {
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t host[256]{};
        wchar_t pathBuf[2048]{};
        uc.lpszHostName = host;
        uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
        uc.lpszUrlPath = pathBuf;
        uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));
        if (!WinHttpCrackUrl(urlW.c_str(), static_cast<DWORD>(urlW.size()), 0, &uc) ||
            (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS)) {
            return;
        }

        HINTERNET hSession = WinHttpOpen(
            L"Wacove/" WACOVE_VERSION_WSTR,
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0
        );
        if (!hSession) return;
        WinHttpSetTimeouts(hSession, 5000, 5000, 5000, 5000);

        HINTERNET hConn = WinHttpConnect(hSession, host, uc.nPort, 0);
        HINTERNET hReq = nullptr;
        bool saved = false;
        if (hConn) {
            const DWORD reqFlags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
            hReq = WinHttpOpenRequest(hConn, L"GET", pathBuf, nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, reqFlags);
            if (hReq && WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD statusCode = 0;
                DWORD statusSize = sizeof(statusCode);
                if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) &&
                    statusCode >= 200 && statusCode < 300) {
                    std::wstring ext;
                    wchar_t ctBuf[128]{};
                    DWORD ctSize = sizeof(ctBuf);
                    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                                            ctBuf, &ctSize, WINHTTP_NO_HEADER_INDEX)) {
                        std::string ctA;
                        for (const wchar_t* p = ctBuf; *p; ++p) {
                            ctA.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p & 0x7F))));
                        }
                        ext = ExtensionFromMimeA(ctA);
                    }
                    if (ext.empty()) {
                        ext = ExtensionFromUrlPath(pathBuf);
                    }
                    if (ext.empty()) {
                        ext = L".jpg";
                    }

                    std::vector<uint8_t> bytes;
                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                        if (bytes.size() + avail > kMaxRawImageBytes) {
                            bytes.clear();
                            break;
                        }
                        const size_t oldSz = bytes.size();
                        bytes.resize(oldSz + avail);
                        DWORD read = 0;
                        if (!WinHttpReadData(hReq, bytes.data() + oldSz, avail, &read)) {
                            bytes.clear();
                            break;
                        }
                        bytes.resize(oldSz + read);
                    }
                    if (!bytes.empty()) {
                        SHCreateDirectoryExW(nullptr, drawerDir.c_str(), nullptr);
                        const std::wstring dest = MakeUniqueDestPath(drawerDir, MakeTimestampedName(L"图片", ext.c_str()));
                        saved = WriteBytesToFile(dest, bytes.data(), bytes.size());
                    }
                }
            }
        }
        if (hReq) WinHttpCloseHandle(hReq);
        if (hConn) WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSession);

        if (saved && onAsyncAdded) {
            onAsyncAdded(1);
        }
    }).detach();
}

} // namespace

bool IsDrawerImageExt(const std::wstring& extLower) {
    return extLower == L".png" || extLower == L".jpg" || extLower == L".jpeg" ||
           extLower == L".jfif" || extLower == L".webp" || extLower == L".bmp" ||
           extLower == L".gif" || extLower == L".ico" || extLower == L".tif" ||
           extLower == L".tiff";
}

bool HasDroppableFormat(IDataObject* dataObj) {
    if (!dataObj) return false;
    auto checkFmt = [&](UINT cf, LONG lindex = -1, DWORD tymed = TYMED_HGLOBAL) -> bool {
        FORMATETC fe{};
        fe.cfFormat = static_cast<CLIPFORMAT>(cf);
        fe.ptd = nullptr;
        fe.dwAspect = DVASPECT_CONTENT;
        fe.lindex = lindex;
        fe.tymed = tymed;
        return dataObj->QueryGetData(&fe) == S_OK;
    };
    if (checkFmt(CF_HDROP, -1, TYMED_HGLOBAL)) return true;
    if (checkFmt(RegisterPngFormat(), -1, TYMED_HGLOBAL | TYMED_ISTREAM)) return true;
    if (checkFmt(RegisterImagePngMimeFormat(), -1, TYMED_HGLOBAL | TYMED_ISTREAM)) return true;
    if (checkFmt(CF_DIBV5, -1, TYMED_HGLOBAL)) return true;
    if (checkFmt(CF_DIB, -1, TYMED_HGLOBAL)) return true;
    if (checkFmt(RegisterFileGroupDescWFormat(), -1, TYMED_HGLOBAL)) return true;
    if (checkFmt(CF_UNICODETEXT, -1, TYMED_HGLOBAL)) return true;
    if (checkFmt(CF_TEXT, -1, TYMED_HGLOBAL)) return true;
    if (HasHtmlImgFormat(dataObj)) return true;
    return false;
}

int IngestHDrop(HDROP hDrop, const std::wstring& drawerDir) {
    if (!hDrop || drawerDir.empty()) return 0;
    SHCreateDirectoryExW(nullptr, drawerDir.c_str(), nullptr);
    const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
    int added = 0;
    for (UINT i = 0; i < count; ++i) {
        const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
        if (len == 0) continue;
        std::wstring path(static_cast<size_t>(len), L'\0');
        if (DragQueryFileW(hDrop, i, path.data(), len + 1) > 0) {
            if (CopyFileOrDirToDrawer(path, drawerDir)) {
                ++added;
            }
        }
    }
    return added;
}

int IngestDataObject(
    IDataObject* dataObj,
    const std::wstring& drawerDir,
    std::function<void(int addedCount)> onAsyncAdded
) {
    if (!dataObj || drawerDir.empty()) return 0;
    SHCreateDirectoryExW(nullptr, drawerDir.c_str(), nullptr);

    // 1. Standard Explorer / shell file drop (CF_HDROP)
    {
        FORMATETC fe{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM stg{};
        if (SUCCEEDED(dataObj->GetData(&fe, &stg))) {
            int added = 0;
            if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
                added = IngestHDrop(static_cast<HDROP>(GlobalLock(stg.hGlobal)), drawerDir);
                GlobalUnlock(stg.hGlobal);
            }
            ReleaseStgMedium(&stg);
            if (added > 0) return added;
        }
    }

    // 2. Direct PNG / image bytes from browser or WeChat
    const UINT pngFmts[2] = { RegisterPngFormat(), RegisterImagePngMimeFormat() };
    for (UINT cf : pngFmts) {
        FORMATETC fe{ static_cast<CLIPFORMAT>(cf), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL | TYMED_ISTREAM };
        STGMEDIUM stg{};
        if (SUCCEEDED(dataObj->GetData(&fe, &stg))) {
            std::vector<uint8_t> bytes;
            const bool ok = ReadStgMediumBytes(stg, kMaxRawImageBytes, bytes);
            ReleaseStgMedium(&stg);
            if (ok) {
                const std::wstring dest = MakeUniqueDestPath(drawerDir, MakeTimestampedName(L"图片", L".png"));
                if (WriteBytesToFile(dest, bytes.data(), bytes.size())) {
                    return 1;
                }
            }
        }
    }

    // 3. DIB / DIBV5 bitmap image drop
    const UINT dibFmts[2] = { CF_DIBV5, CF_DIB };
    for (UINT cf : dibFmts) {
        FORMATETC fe{ static_cast<CLIPFORMAT>(cf), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM stg{};
        if (SUCCEEDED(dataObj->GetData(&fe, &stg))) {
            std::vector<uint8_t> dib;
            const bool ok = ReadStgMediumBytes(stg, 64u * 1024u * 1024u, dib);
            ReleaseStgMedium(&stg);
            if (ok) {
                const std::wstring dest = MakeUniqueDestPath(drawerDir, MakeTimestampedName(L"图片", L".png"));
                if (SaveDibToPngFile(dib.data(), dib.size(), dest)) {
                    return 1;
                }
            }
        }
    }

    // 4. Parse HTML Format for <img src="..."> (used when dragging browser images wrapped in links)
    const std::string imgSrc = ReadImgSrcFromHtmlFormat(dataObj);

    // 5. Virtual files (CFSTR_FILEDESCRIPTORW + CFSTR_FILECONTENTS)
    {
        const UINT cfDesc = RegisterFileGroupDescWFormat();
        const UINT cfCont = RegisterFileContentsFormat();
        FORMATETC feDesc{ static_cast<CLIPFORMAT>(cfDesc), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM stgDesc{};
        if (SUCCEEDED(dataObj->GetData(&feDesc, &stgDesc))) {
            std::vector<uint8_t> descBytes;
            const bool okDesc = ReadStgMediumBytes(stgDesc, 1024u * 1024u, descBytes);
            ReleaseStgMedium(&stgDesc);
            if (okDesc && descBytes.size() >= sizeof(UINT)) {
                const auto* fgd = reinterpret_cast<const FILEGROUPDESCRIPTORW*>(descBytes.data());
                const UINT maxPossible = static_cast<UINT>(
                    (descBytes.size() - sizeof(UINT)) / sizeof(FILEDESCRIPTORW)
                );
                const UINT itemCount = std::min(fgd->cItems, maxPossible);
                bool allUrlShortcuts = (itemCount > 0);
                for (UINT i = 0; i < itemCount; ++i) {
                    const std::wstring ext = ExtractExtensionLower(fgd->fgd[i].cFileName);
                    if (ext != L".url") {
                        allUrlShortcuts = false;
                        break;
                    }
                }
                if (!(allUrlShortcuts && !imgSrc.empty())) {
                    int added = 0;
                    for (UINT i = 0; i < itemCount; ++i) {
                        const auto& fd = fgd->fgd[i];
                        if ((fd.dwFlags & FD_ATTRIBUTES) != 0 && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                            continue;
                        }
                        FORMATETC feCont{ static_cast<CLIPFORMAT>(cfCont), nullptr, DVASPECT_CONTENT,
                                          static_cast<LONG>(i), TYMED_ISTREAM | TYMED_HGLOBAL };
                        STGMEDIUM stgCont{};
                        HRESULT hrCont = dataObj->GetData(&feCont, &stgCont);
                        if (FAILED(hrCont) && itemCount == 1) {
                            feCont.lindex = -1;
                            hrCont = dataObj->GetData(&feCont, &stgCont);
                        }
                        if (SUCCEEDED(hrCont)) {
                            std::vector<uint8_t> payload;
                            const bool okCont = ReadStgMediumBytes(stgCont, kMaxVirtualFileBytes, payload);
                            ReleaseStgMedium(&stgCont);
                            if (okCont) {
                                std::wstring fname = SanitizeFileNameStem(fd.cFileName, 120);
                                if (fname.empty()) fname = MakeTimestampedName(L"文件", L".bin");
                                const std::wstring dest = MakeUniqueDestPath(drawerDir, fname);
                                if (WriteBytesToFile(dest, payload.data(), payload.size())) {
                                    ++added;
                                }
                            }
                        }
                    }
                    if (added > 0) return added;
                }
            }
        }
    }

    // 6. Browser <img src="..."> fallback (data URI or HTTP(S) async download)
    if (!imgSrc.empty()) {
        const std::string lowerSrc = ToLowerA(imgSrc);
        if (lowerSrc.rfind("data:image/", 0) == 0) {
            if (SaveDataImageUri(imgSrc, drawerDir)) {
                return 1;
            }
        } else if (lowerSrc.rfind("http://", 0) == 0 || lowerSrc.rfind("https://", 0) == 0) {
            std::wstring urlW = MultiByteToWideAuto(imgSrc.data(), imgSrc.size());
            if (!urlW.empty()) {
                DownloadImageUrlAsync(std::move(urlW), drawerDir, std::move(onAsyncAdded));
                return 1;
            }
        }
    }

    // 7. Dragged selected text (CF_UNICODETEXT -> UTF-8 .txt file)
    {
        FORMATETC fe{ CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM stg{};
        if (SUCCEEDED(dataObj->GetData(&fe, &stg))) {
            std::wstring text;
            if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
                const auto* raw = static_cast<const wchar_t*>(GlobalLock(stg.hGlobal));
                if (raw) {
                    const SIZE_T maxWchars = GlobalSize(stg.hGlobal) / sizeof(wchar_t);
                    size_t n = 0;
                    while (n < maxWchars && raw[n] != L'\0') ++n;
                    text.assign(raw, n);
                    GlobalUnlock(stg.hGlobal);
                }
            }
            ReleaseStgMedium(&stg);
            text = TrimWs(text);
            if (!text.empty()) {
                std::wstring stem = SanitizeFileNameStem(text, 14);
                if (stem.empty()) stem = MakeTimestampedName(L"文本", L"");
                const std::wstring dest = MakeUniqueDestPath(drawerDir, stem + L".txt");
                if (WriteTextFileUtf8(dest, text)) {
                    return 1;
                }
            }
        }
    }

    // 8. ANSI/UTF-8 CF_TEXT fallback
    {
        FORMATETC fe{ CF_TEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM stg{};
        if (SUCCEEDED(dataObj->GetData(&fe, &stg))) {
            std::wstring text;
            if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
                const auto* raw = static_cast<const char*>(GlobalLock(stg.hGlobal));
                if (raw) {
                    const SIZE_T maxChars = GlobalSize(stg.hGlobal);
                    size_t n = 0;
                    while (n < maxChars && raw[n] != '\0') ++n;
                    text = MultiByteToWideAuto(raw, n);
                    GlobalUnlock(stg.hGlobal);
                }
            }
            ReleaseStgMedium(&stg);
            text = TrimWs(text);
            if (!text.empty()) {
                std::wstring stem = SanitizeFileNameStem(text, 14);
                if (stem.empty()) stem = MakeTimestampedName(L"文本", L"");
                const std::wstring dest = MakeUniqueDestPath(drawerDir, stem + L".txt");
                if (WriteTextFileUtf8(dest, text)) {
                    return 1;
                }
            }
        }
    }

    return 0;
}

} // namespace yland::DropIngestor
