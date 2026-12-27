#pragma once

#include "Config.h"
#include "MediaService.h"
#include "Spring.h"
#include "WeatherService.h"

#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace yland {

struct SettingsContext {
    AppConfig* config = nullptr;
    const WeatherSnapshot* weather = nullptr;
    std::vector<MediaSourceItem> mediaSources;
    bool hasPingFangFont = false;
    bool isHigherBand = false;
    int activeReminderCount = 0;
    int scheduledReminderCount = 0;
    int completedHistoryCount = 0;
    int drawerFileCount = 0;
    int pinnedClipCount = 0;

    std::function<void()> onConfigChanged;
    std::function<void()> onFontInstalled;
    std::function<void()> onRequestRefreshMediaSources;
    std::function<void(const MediaSourceItem&, bool)> onToggleMediaSourceAllowed;
    std::function<void()> onUnblockAllMediaSources;
    std::function<void(const std::wstring&)> onWeatherCityChanged;
    std::function<void()> onRefreshWeather;
    std::function<void()> onClearReminderHistory;
    std::function<void()> onClearDrawerFiles;
    std::function<void()> onClearPinnedClips;
    std::function<void()> onDrawerFolderChanged;
    std::function<bool()> isAutoStartEnabled;
    std::function<bool(bool)> setAutoStartEnabled;
};

class SettingsWindow {
public:
    SettingsWindow() = default;
    ~SettingsWindow();

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    void Open(HINSTANCE hInst, SettingsContext ctx);
    void Close();

    bool IsOpen() const { return m_hwnd != nullptr; }
    bool NeedsFrame() const;
    void Frame(float dt);

    void NotifyDynamicDataChanged(bool isHigherBand, int activeReminders, int scheduledReminders, int completedHistory = 0);
    void NotifyDrawerCountsChanged(int drawerFiles, int pinnedClips);
    void NotifyMediaSourcesChanged(std::vector<MediaSourceItem> sources);
    void NotifyConfigChangedExternally() {
        if (!m_hwnd) return;
        SyncSwitchesFromConfig(false);
        m_dirty = true;
    }

private:
    enum class Category : int {
        General = 0,
        Media = 1,
        Appearance = 2,
        Weather = 3,
        Schedule = 4,
        Drawer = 5,
        About = 6,
        Count = 7
    };

    enum class ConfirmModalKind {
        None = 0,
        ClearReminderHistory,
        ClearDrawerFiles,
        ClearPinnedClips
    };

    enum class HitKind {
        None = 0,
        TrafficClose,
        TrafficMinimize,
        TrafficPin,
        NavCategory,
        SwitchAutoStart,
        SwitchHoverExpand,
        SwitchFullscreenHide,
        SwitchNotifications,
        SwitchTranslation,
        SwitchCoverGlow,
        SwitchCalendarSchedule,
        SwitchDrawerAutoOpen,
        SwitchClipboardSync,
        SwitchIdleClock,
        SegHoverDelay,
        SegCollapseDelay,
        SegMaxHideMode,
        SegEdgeSensitivity,
        SegFontFamily,
        SegFontWeight,
        ThemeCard,
        ScalePrev,
        ScaleNext,
        ScaleEditBox,
        ScaleReset,
        BtnDownloadPingFang,
        BtnCancelPingFangDownload,
        BtnInstallPingFang,
        BtnOpenPingFangGithub,
        BtnInstallBetterNcm,
        BtnCancelBetterNcmDownload,
        BtnLaunchBetterNcm,
        BtnOpenBetterNcmGithub,
        BtnOpenInfLinkGithub,
        MediaSourceToggle,
        BtnUnblockAllMedia,
        CityEditBox,
        CityClearAuto,
        BtnRefreshWeather,
        BtnOpenRemindersDir,
        BtnClearReminderHistory,
        BtnOpenDrawerDir,
        BtnChangeDrawerDir,
        BtnResetDrawerDir,
        BtnClearDrawerFiles,
        BtnOpenPinDir,
        BtnChangePinDir,
        BtnResetPinDir,
        BtnClearPinnedClips,
        ModalBackdropCancel,
        ModalCancelDelete,
        ModalConfirmDelete,
        BtnOpenConfigDir,
        BtnOpenAppDir,
        BtnOpenLogDir
    };

    struct HitBox {
        HitKind kind = HitKind::None;
        int payload = 0;
        D2D1_RECT_F rect{};
        D2D1_RECT_F trackRect{}; // Populated for Switch* rows to support accurate horizontal pill drag
        bool isCircle = false;
    };

    enum class EditTarget {
        None = 0,
        FontScale,
        WeatherCity
    };

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    bool EnsureDeviceResources();
    bool CreateLayeredSurface(uint32_t pxW, uint32_t pxH);
    void ReleaseLayeredSurface();
    void ReleaseAllResources();
    bool CreateFonts(bool checkForUpdates = false);
    bool HasFontFamily(const wchar_t* familyName, bool checkForUpdates = false) const;
    bool DetectPingFangInstalled(bool checkForUpdates = false) const;
    std::wstring ResolveProjectFontFamily(bool checkForUpdates = false) const;
    float MeasureTextWidth(const std::wstring& text, IDWriteTextFormat* fmt) const;
    void LoadIconBitmaps();
    Microsoft::WRL::ComPtr<ID2D1Bitmap> LoadPngResourceScaled(IWICImagingFactory* wic, UINT resId, UINT targetPx, float sharpenAmount, bool addSubtleRim);
    D2D1_RECT_F SnapSquareIconRect(float cxDip, float cyDip, UINT targetPx) const;
    ID2D1Bitmap* EnsureMediaAppBitmap(const MediaSourceItem& item);
    bool ResolveIsDarkTheme() const;
    static bool IsSystemDarkMode();

    void StartPingFangDownloadFlow();
    void CancelPingFangDownload();
    bool InstallDownloadedPingFang();
    void RefreshBetterNcmStatus();
    void StartBetterNcmDownloadFlow();
    void CancelBetterNcmDownload();
    bool LaunchBetterNcmInstaller();

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> CreateSquircleGeometry(const D2D1_RECT_F& rect, float radius) const;
    void FillSquircle(const D2D1_RECT_F& rect, float radius, D2D1_COLOR_F color);
    void DrawSquircle(const D2D1_RECT_F& rect, float radius, D2D1_COLOR_F color, float strokeWidth = 1.0f);

    void Render();
    void DrawOuterShadow(const D2D1_RECT_F& body, float darkMix);
    void DrawSidebar(const D2D1_RECT_F& body, float darkMix);
    void DrawTrafficLights(const D2D1_RECT_F& sideCard, float darkMix);
    void DrawCategoryIcon(Category cat, const D2D1_RECT_F& iconRect);
    void DrawContentPane(const D2D1_RECT_F& body, float rightLeft, float darkMix);
    void DrawDeleteConfirmSheet(const D2D1_RECT_F& body, float darkMix);

    void DrawGeneralCategory(float left, float right, float& curY, float darkMix);
    void DrawMediaCategory(float left, float right, float& curY, float darkMix);
    void DrawAppearanceCategory(float left, float right, float& curY, float darkMix);
    void DrawTypographySection(float left, float right, float& curY, float darkMix);
    void DrawWeatherCategory(float left, float right, float& curY, float darkMix);
    void DrawScheduleCategory(float left, float right, float& curY, float darkMix);
    void DrawDrawerCategory(float left, float right, float& curY, float darkMix);
    void DrawAboutCategory(float left, float right, float& curY, float darkMix);
    std::wstring PickDrawerFolderDialog(const wchar_t* title, const std::wstring& initialDir);

    // 1:1 macOS Tahoe grouped card & control primitives
    void DrawSectionHeader(float left, float right, float& curY, const wchar_t* title, float darkMix);
    void DrawCardContainer(const D2D1_RECT_F& rect, float darkMix);
    void DrawCardDivider(float left, float right, float y, float darkMix);
    void DrawSingleRowLabel(float left, float rightLimit, float rowTop, float rowH, const wchar_t* title, float darkMix);
    void DrawSwitchRow(float left, float right, float rowTop, float rowH, const wchar_t* title, HitKind kind, int slot, float darkMix);
    void DrawPillSwitch(const D2D1_RECT_F& trackRect, float pos, float press, bool hovered, float darkMix);
    void DrawSegmentedControl(const D2D1_RECT_F& rect, const wchar_t* const* labels, int count,
                              int selectedIndex, HitKind kind, float darkMix);
    void DrawFontFamilyControl(const D2D1_RECT_F& rect, float darkMix);
    void DrawActionPillButton(const D2D1_RECT_F& rect, const wchar_t* label, HitKind kind, float darkMix);
    void DrawThemePreviewThumbnail(const D2D1_RECT_F& thumbRect, int mode, bool selected, bool hovered, float darkMix);

    ID2D1SolidColorBrush* Brush(D2D1_COLOR_F color);
    const HitBox* HitTest(float dipX, float dipY) const;
    void HandleClick(const HitBox& hit);
    bool GetSwitchConfigValue(int slot) const;
    void CommitSwitchValue(int slot, bool newVal);
    void SyncSwitchesFromConfig(bool snap);
    void BeginEdit(EditTarget target);
    void EndEdit(bool commit);
    void UpdateImeCaretPosition();
    void SelectCategory(Category cat);
    void ToggleWindowPinned();

    HINSTANCE m_hInst = nullptr;
    HWND m_hwnd = nullptr;
    SettingsContext m_ctx{};

    float m_dpi = 96.0f;
    float m_bodyW = 716.0f;
    float m_bodyH = 486.0f;
    float m_shadowPad = 24.0f;
    uint32_t m_pixelW = 1;
    uint32_t m_pixelH = 1;
    bool m_isActiveWindow = true;
    bool m_isPinned = false;
    bool m_trackingMouse = false;
    bool m_dirty = false;
    bool m_hasPingFangInstalled = false;
    bool m_hasBetterNcmDir = false;
    bool m_hasInfLinkPlugin = false;

    // Destructive secondary confirmation sheet (reminders / drawer / pinned clips)
    ConfirmModalKind m_confirmModal = ConfirmModalKind::None;
    Spring m_confirmDeleteSpring{};

    Category m_category = Category::General;
    bool m_autoStartCached = false;

    // Animated states: theme blend, spring-driven macOS 3-dot traffic bar + pin, scrollbar, and liquid pill switches
    float m_darkMix = 1.0f;
    float m_darkTarget = 1.0f;
    bool m_inTrafficGroup = false;
    Spring m_trafficGroupSpring{};
    std::array<Spring, 3> m_trafficDotSpring{};
    Spring m_pinStateSpring{};

    float m_scrollY = 0.0f;
    float m_scrollTarget = 0.0f;
    float m_maxScrollY = 0.0f;
    float m_scrollbarAlpha = 0.0f;
    uint64_t m_lastScrollTickMs = 0;

    // 10 liquid-stretch horizontal pill switches
    std::array<Spring, 10> m_switchPos{};
    std::array<Spring, 10> m_switchPress{};
    int m_dragSwitchSlot = -1;
    HitKind m_dragSwitchKind = HitKind::None;
    D2D1_RECT_F m_dragSwitchTrack{};
    float m_dragStartDipX = 0.0f;
    bool m_switchWasDragged = false;

    std::vector<HitBox> m_hits;
    HitKind m_hoveredKind = HitKind::None;
    int m_hoveredPayload = -1;
    HitKind m_pressedKind = HitKind::None;
    int m_pressedPayload = -1;

    // Focusable inline text editing
    EditTarget m_editTarget = EditTarget::None;
    std::wstring m_editBuf;
    std::wstring m_imeComp;
    bool m_editSelectAll = false;
    bool m_caretVisible = true;
    D2D1_RECT_F m_activeEditRect{};

    // Layered GDI + Direct2D premultiplied surface (released 100% on Close)
    HDC m_memDC = nullptr;
    HBITMAP m_dib = nullptr;
    HGDIOBJ m_oldBmp = nullptr;
    void* m_dibBits = nullptr;

    Microsoft::WRL::ComPtr<ID2D1Factory1> m_d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dwrite;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_dcRT;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_dc;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> m_roundStroke;

    // Pre-scaled crisp HiDPI category icon bitmaps + large About hero bitmap + per-app media icons
    UINT m_badgePx = 22;
    UINT m_heroPx = 56;
    std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap>, static_cast<size_t>(Category::Count)> m_catIcons;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> m_aboutHeroBmp;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap>> m_mediaAppBitmaps;

    std::wstring m_fontFamily;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtHeader;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtSection;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtNav;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtNavSelected;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtRowTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtRowValue;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtControl;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtControlBold;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtFootnote;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtHeroTitle;
};

} // namespace yland
