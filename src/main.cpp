#include "App.h"
#include "CrashHandler.h"
#include "Log.h"
#include "LyricsService.h"
#include "Version.h"

#include <windows.h>
#include <exdisp.h>
#include <ole2.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlobj.h>
#include <winrt/base.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

struct CliResult {
    yland::LaunchOptions opts;
    bool testLyrics = false;
    bool uiaccessRelaunched = false;
    std::wstring testTitle;
    std::wstring testArtist;
    int64_t testDurationMs = 0;
};

CliResult ParseCommandLine() {
    CliResult res{};
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return res;
    }

    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if (arg == L"--verbose") {
            res.opts.verbose = true;
        } else if (arg == L"--mock-media") {
            res.opts.mockMedia = true;
        } else if (arg == L"--mock-mono") {
            res.opts.mockMedia = true;
            res.opts.mockMono = true;
        } else if (arg == L"--state" && i + 1 < argc) {
            std::wstring val = argv[++i];
            if (val == L"collapsed") {
                res.opts.forcedState = yland::NotchState::Collapsed;
            } else if (val == L"hover") {
                res.opts.forcedState = yland::NotchState::Hover;
            } else if (val == L"expanded") {
                res.opts.forcedState = yland::NotchState::Expanded;
            }
        } else if (arg == L"--page" && i + 1 < argc) {
            res.opts.initialPage = _wtoi(argv[++i]);
        } else if (arg == L"--stress" && i + 1 < argc) {
            res.opts.stressSeconds = _wtoi(argv[++i]);
        } else if (arg == L"--uiaccess-relaunched") {
            res.uiaccessRelaunched = true;
        } else if (arg == L"--test-lyrics" && i + 1 < argc) {
            res.testLyrics = true;
            res.testTitle = argv[++i];
            if (i + 1 < argc && argv[i + 1][0] != L'-') {
                res.testArtist = argv[++i];
            }
            if (i + 1 < argc && argv[i + 1][0] != L'-') {
                res.testDurationMs = _wtoi64(argv[++i]);
            }
        }
    }

    LocalFree(argv);
    return res;
}

int RunLyricsSelfTest(const CliResult& cli) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    yland::Log::Init(cli.opts.verbose);

    std::vector<yland::LyricLine> lines;
    bool hasWords = false;
    bool hasTrans = false;
    const bool ok = yland::LyricsService::FetchKugouLyricsSync(
        cli.testTitle, cli.testArtist, cli.testDurationMs, lines, hasWords, hasTrans
    );

    size_t transCount = 0;
    size_t wordCount = 0;
    for (const auto& l : lines) {
        if (!l.translation.empty()) ++transCount;
        wordCount += l.words.size();
    }

    yland::Log::Info(
        L"[TEST-LYRICS] title='%s' artist='%s' durMs=%lld -> ok=%d lines=%zu words=%zu hasWords=%d transLines=%zu",
        cli.testTitle.c_str(), cli.testArtist.c_str(),
        static_cast<long long>(cli.testDurationMs),
        ok ? 1 : 0, lines.size(), wordCount, hasWords ? 1 : 0, transCount
    );
    const size_t previewN = (lines.size() < 6) ? lines.size() : 6;
    for (size_t i = 0; i < previewN; ++i) {
        yland::Log::Info(
            L"  [%zu] t=%lldms dur=%lldms w=%zu text='%s' | trans='%s'",
            i,
            static_cast<long long>(lines[i].startMs),
            static_cast<long long>(lines[i].durationMs),
            lines[i].words.size(),
            lines[i].text.c_str(),
            lines[i].translation.c_str()
        );
    }

    yland::Log::Shutdown();
    winrt::uninit_apartment();
    return (ok && !lines.empty()) ? 0 : 2;
}

#ifdef WACOVE_UIACCESS_BUILD

bool HasCurrentProcessUiAccess() {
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

bool IsCurrentProcessElevated() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken) || !hToken) {
        return false;
    }
    TOKEN_ELEVATION elev{};
    DWORD retLen = 0;
    const BOOL ok = GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &retLen);
    CloseHandle(hToken);
    return (ok != FALSE) && (elev.TokenIsElevated != 0);
}

bool IsUacEnabled() {
    DWORD val = 1;
    DWORD size = sizeof(val);
    const LONG st = RegGetValueW(
        HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
        L"EnableLUA",
        RRF_RT_REG_DWORD,
        nullptr,
        &val,
        &size
    );
    if (st != ERROR_SUCCESS) {
        return true;
    }
    return val != 0;
}

bool IsPathInProgramFiles(const std::wstring& exePath) {
    auto matchesKnownFolder = [&](const KNOWNFOLDERID& id) -> bool {
        PWSTR folder = nullptr;
        if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &folder)) || !folder) {
            return false;
        }
        std::wstring prefix(folder);
        CoTaskMemFree(folder);
        if (!prefix.empty() && prefix.back() != L'\\' && prefix.back() != L'/') {
            prefix.push_back(L'\\');
        }
        return !prefix.empty() && exePath.size() > prefix.size() &&
               _wcsnicmp(exePath.c_str(), prefix.c_str(), prefix.size()) == 0;
    };
    return matchesKnownFolder(FOLDERID_ProgramFiles) || matchesKnownFolder(FOLDERID_ProgramFilesX86);
}

std::wstring BuildRelaunchArgs() {
    std::wstring result;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring arg = argv[i];
            if (arg == L"--uiaccess-relaunched") {
                continue;
            }
            if (!result.empty()) {
                result.push_back(L' ');
            }
            const bool needQuote = arg.empty() || arg.find_first_of(L" \t\"") != std::wstring::npos;
            if (!needQuote) {
                result += arg;
            } else {
                result.push_back(L'"');
                size_t backslashes = 0;
                for (wchar_t ch : arg) {
                    if (ch == L'\\') {
                        ++backslashes;
                    } else if (ch == L'"') {
                        result.append(backslashes * 2 + 1, L'\\');
                        result.push_back(L'"');
                        backslashes = 0;
                    } else {
                        result.append(backslashes, L'\\');
                        backslashes = 0;
                        result.push_back(ch);
                    }
                }
                result.append(backslashes * 2, L'\\');
                result.push_back(L'"');
            }
        }
        LocalFree(argv);
    }
    if (!result.empty()) {
        result.push_back(L' ');
    }
    result += L"--uiaccess-relaunched";
    return result;
}

bool RelaunchViaDesktopShell(const std::wstring& exePath, const std::wstring& args) {
    const size_t slashPos = exePath.find_last_of(L"\\/");
    const std::wstring exeDir = (slashPos != std::wstring::npos) ? exePath.substr(0, slashPos) : std::wstring();

    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool launched = false;

    if (SUCCEEDED(hrCo) || hrCo == RPC_E_CHANGED_MODE) {
        Microsoft::WRL::ComPtr<IShellWindows> shellWindows;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&shellWindows))) && shellWindows) {
            VARIANT vEmpty{};
            VariantInit(&vEmpty);
            LONG hwndLong = 0;
            Microsoft::WRL::ComPtr<IDispatch> dispWin;
            if (SUCCEEDED(shellWindows->FindWindowSW(&vEmpty, &vEmpty, SWC_DESKTOP, &hwndLong, SWFO_NEEDDISPATCH, &dispWin)) && dispWin) {
                Microsoft::WRL::ComPtr<IServiceProvider> serviceProvider;
                if (SUCCEEDED(dispWin.As(&serviceProvider)) && serviceProvider) {
                    Microsoft::WRL::ComPtr<IShellBrowser> shellBrowser;
                    if (SUCCEEDED(serviceProvider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shellBrowser))) && shellBrowser) {
                        Microsoft::WRL::ComPtr<IShellView> shellView;
                        if (SUCCEEDED(shellBrowser->QueryActiveShellView(&shellView)) && shellView) {
                            Microsoft::WRL::ComPtr<IDispatch> dispBg;
                            if (SUCCEEDED(shellView->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&dispBg))) && dispBg) {
                                Microsoft::WRL::ComPtr<IShellFolderViewDual> folderView;
                                if (SUCCEEDED(dispBg.As(&folderView)) && folderView) {
                                    Microsoft::WRL::ComPtr<IDispatch> dispApp;
                                    if (SUCCEEDED(folderView->get_Application(&dispApp)) && dispApp) {
                                        Microsoft::WRL::ComPtr<IShellDispatch2> shellDispatch;
                                        if (SUCCEEDED(dispApp.As(&shellDispatch)) && shellDispatch) {
                                            BSTR bstrFile = SysAllocString(exePath.c_str());
                                            VARIANT vArgs{};
                                            VARIANT vDir{};
                                            VARIANT vOp{};
                                            VARIANT vShow{};
                                            VariantInit(&vArgs);
                                            VariantInit(&vDir);
                                            VariantInit(&vOp);
                                            VariantInit(&vShow);
                                            vArgs.vt = VT_BSTR;
                                            vArgs.bstrVal = SysAllocString(args.c_str());
                                            vDir.vt = VT_BSTR;
                                            vDir.bstrVal = SysAllocString(exeDir.c_str());
                                            vOp.vt = VT_BSTR;
                                            vOp.bstrVal = SysAllocString(L"open");
                                            vShow.vt = VT_I4;
                                            vShow.lVal = SW_SHOWNORMAL;

                                            if (bstrFile && vArgs.bstrVal && vDir.bstrVal && vOp.bstrVal) {
                                                if (SUCCEEDED(shellDispatch->ShellExecute(bstrFile, vArgs, vDir, vOp, vShow))) {
                                                    launched = true;
                                                }
                                            }
                                            if (bstrFile) SysFreeString(bstrFile);
                                            VariantClear(&vArgs);
                                            VariantClear(&vDir);
                                            VariantClear(&vOp);
                                            VariantClear(&vShow);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            VariantClear(&vEmpty);
        }
    }

    if (!launched && !IsCurrentProcessElevated()) {
        HINSTANCE res = ShellExecuteW(
            nullptr,
            L"open",
            exePath.c_str(),
            args.c_str(),
            exeDir.empty() ? nullptr : exeDir.c_str(),
            SW_SHOWNORMAL
        );
        launched = (reinterpret_cast<INT_PTR>(res) > 32);
    }

    if (SUCCEEDED(hrCo)) {
        CoUninitialize();
    }
    return launched;
}

#endif // WACOVE_UIACCESS_BUILD

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    const CliResult cli = ParseCommandLine();
    if (cli.testLyrics) {
        return RunLyricsSelfTest(cli);
    }

    HANDLE singleInstanceMutex = CreateMutexW(nullptr, FALSE, L"Local\\Wacove.SingleInstance");
    if (singleInstanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleInstanceMutex);
        return 0;
    }

    const yland::LaunchOptions& opts = cli.opts;

#ifdef WACOVE_UIACCESS_BUILD
    if (!cli.uiaccessRelaunched && opts.stressSeconds == 0 &&
        !HasCurrentProcessUiAccess() && IsUacEnabled()) {
        wchar_t selfPathBuf[MAX_PATH]{};
        const DWORD selfLen = GetModuleFileNameW(nullptr, selfPathBuf, MAX_PATH);
        if (selfLen > 0 && selfLen < MAX_PATH) {
            const std::wstring selfPath(selfPathBuf, selfLen);
            if (IsPathInProgramFiles(selfPath)) {
                if (singleInstanceMutex) {
                    CloseHandle(singleInstanceMutex);
                    singleInstanceMutex = nullptr;
                }
                if (RelaunchViaDesktopShell(selfPath, BuildRelaunchArgs())) {
                    return 0;
                }
                // Fallback: re-acquire mutex and continue normally in Band 1
                singleInstanceMutex = CreateMutexW(nullptr, FALSE, L"Local\\Wacove.SingleInstance");
                if (singleInstanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
                    CloseHandle(singleInstanceMutex);
                    return 0;
                }
            }
        }
    }
#endif

    OleInitialize(nullptr);
    yland::Log::Init(opts.verbose);
    yland::CrashHandler::Install();
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    yland::Log::Info(L"Wacove v" WACOVE_VERSION_WSTR L" starting (exe=%s)", exePath);

    bool wantRestart = false;
    {
        yland::App app;
        if (!app.Initialize(hInst, opts)) {
            yland::Log::Error(L"App initialization failed");
            yland::Log::Shutdown();
            OleUninitialize();
            if (singleInstanceMutex) CloseHandle(singleInstanceMutex);
            return 1;
        }

        bool running = true;
        MSG msg{};

        while (running) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    running = false;
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!running) {
                break;
            }

            if (app.NeedsFrame()) {
                app.Frame();
            } else {
                MsgWaitForMultipleObjectsEx(
                    0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE
                );
            }
        }

        wantRestart = app.RestartRequested();
        app.Shutdown();
    }

    yland::Log::Info(wantRestart ? L"Wacove restarting via desktop shell" : L"Wacove exited cleanly");
    yland::Log::Shutdown();
    OleUninitialize();
    if (singleInstanceMutex) {
        CloseHandle(singleInstanceMutex);
    }
    if (wantRestart && exePath[0] != L'\0') {
        const std::wstring quotedExe = std::wstring(L"\"") + exePath + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", quotedExe.c_str(), nullptr, SW_SHOWNORMAL);
    }
    return 0;
}
