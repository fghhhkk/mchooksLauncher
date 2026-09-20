#include "App.h"
#include "Injector.h"
#include "Resource.h"

#include <dwmapi.h>
#include <objidl.h>
#include <shlwapi.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <vector>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shlwapi.lib")

using namespace Gdiplus;

// =============================================================
//  CONFIG
// =============================================================
namespace {

    constexpr wchar_t kClassName[] = L"MCHooksWindow";
    constexpr wchar_t kTitle[] = L"mchooks";
    constexpr int     kWidth = 800;
    constexpr int     kHeight = 500;

    constexpr wchar_t kProcess[] = L"Minecraft.Windows.exe";
    constexpr wchar_t kFallbackFont[] = L"Segoe UI";

    constexpr int kBtnW = 200;
    constexpr int kBtnH = 54;
    constexpr int kBtnCacheScale = 3;

    const Color kBgTop(255, 28, 20, 42);
    const Color kBgBottom(255, 6, 5, 12);

    const Color kBtnFill(200, 20, 20, 30);
    const Color kBtnHover(235, 34, 34, 48);
    const Color kCtrlColor(230, 235, 230, 245);

    constexpr COLORREF kTitleColor = RGB(245, 245, 250);
    constexpr COLORREF kBtnTextColor = RGB(255, 255, 255);

    constexpr int kFadeInMs = 200;
    constexpr int kShowMs = 2000;
    constexpr int kFadeOutMs = 280;
    constexpr int kFrameMs = 16;
    constexpr int kTimerAnim = 1;

    constexpr int   kTimerBtnAnim = 3;
    constexpr int   kBtnFrameMs = 10;
    constexpr float kBtnPressScale = 0.92f;
    constexpr float kBtnPressMs = 90.0f;
    constexpr float kBtnReleaseMs = 340.0f;

    constexpr int kTimerResetText = 4;
    constexpr int kLaunchedResetMs = 2000;

} // namespace

// =============================================================
//  LIFECYCLE
// =============================================================
App::App() {
    GdiplusStartupInput in;
    GdiplusStartup(&m_gdiToken, &in, nullptr);
}

App::~App() {
    KillTimer(m_hwnd, kTimerAnim);
    KillTimer(m_hwnd, kTimerBtnAnim);
    KillTimer(m_hwnd, kTimerResetText);

    if (m_hFontTitle)       DeleteObject(m_hFontTitle);
    if (m_hFontButton)      DeleteObject(m_hFontButton);
    if (m_hFontButtonCache) DeleteObject(m_hFontButtonCache);
    if (m_hFontToast)       DeleteObject(m_hFontToast);

    for (const auto& path : m_tempFonts) {
        RemoveFontResourceExW(path.c_str(), FR_PRIVATE, nullptr);
        DeleteFileW(path.c_str());
    }
    m_tempFonts.clear();

    DestroyCache();
    DestroyButtonCache();
    if (m_iconLarge) DestroyIcon(m_iconLarge);
    if (m_iconSmall) DestroyIcon(m_iconSmall);
    if (m_bgImage)   delete m_bgImage;
    if (m_gdiToken)  GdiplusShutdown(m_gdiToken);
}

bool App::Create() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &App::WndProcStatic;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;

    m_iconLarge = reinterpret_cast<HICON>(LoadImageW(
        wc.hInstance, MAKEINTRESOURCEW(IDI_MAIN_ICON),
        IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    m_iconSmall = reinterpret_cast<HICON>(LoadImageW(
        wc.hInstance, MAKEINTRESOURCEW(IDI_MAIN_ICON),
        IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));

    wc.hIcon = m_iconLarge;
    wc.hIconSm = m_iconSmall;

    if (!RegisterClassExW(&wc)) return false;

    const int cx = (GetSystemMetrics(SM_CXSCREEN) - kWidth) / 2;
    const int cy = (GetSystemMetrics(SM_CYSCREEN) - kHeight) / 2;

    m_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW, kClassName, kTitle,
        WS_POPUP, cx, cy, kWidth, kHeight,
        nullptr, nullptr, wc.hInstance, this);

    if (!m_hwnd) return false;

    ApplyIcon();
    ApplyDarkMode();
    ApplyRoundedCorners();

    LoadBackground();
    LoadFonts();
    BuildStaticCache();
    BuildButtonCache(false);

    return true;
}

void App::Show(int cmd) {
    ShowWindow(m_hwnd, cmd);
    UpdateWindow(m_hwnd);
}

// =============================================================
//  WINDOW STYLING
// =============================================================
void App::ApplyIcon() {
    HICON hLarge = reinterpret_cast<HICON>(LoadImageW(
        GetModuleHandle(nullptr), MAKEINTRESOURCEW(IDI_MAIN_ICON),
        IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));

    HICON hSmall = reinterpret_cast<HICON>(LoadImageW(
        GetModuleHandle(nullptr), MAKEINTRESOURCEW(IDI_MAIN_ICON),
        IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));

    if (hLarge) {
        SendMessageW(m_hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hLarge));
        SetClassLongPtrW(m_hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(hLarge));
    }
    if (hSmall) {
        SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSmall));
        SetClassLongPtrW(m_hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(hSmall));
    }
}

void App::ApplyDarkMode() {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(m_hwnd, 20, &dark, sizeof(dark));
}

void App::ApplyRoundedCorners() {
    DWORD corner = 2;
    DwmSetWindowAttribute(m_hwnd, 33, &corner, sizeof(corner));

    HRGN rgn = CreateRoundRectRgn(0, 0, kWidth + 1, kHeight + 1, 18, 18);
    SetWindowRgn(m_hwnd, rgn, FALSE);
}

// =============================================================
//  RESOURCE LOADING
// =============================================================
bool App::LoadBackground() {
    void* data = nullptr;
    DWORD size = 0;
    if (!ResourceUtil::ReadBinary(IDR_BACKGROUND, data, size))
        return false;

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hMem) return false;

    void* pMem = GlobalLock(hMem);
    if (!pMem) { GlobalFree(hMem); return false; }
    memcpy(pMem, data, size);
    GlobalUnlock(hMem);

    IStream* stream = nullptr;
    if (CreateStreamOnHGlobal(hMem, TRUE, &stream) != S_OK) {
        GlobalFree(hMem);
        return false;
    }

    auto* img = Image::FromStream(stream);
    if (img && img->GetLastStatus() == Ok) {
        m_bgImage = img;
    }
    else {
        delete img;
        stream->Release();
        return false;
    }
    stream->Release();
    return true;
}

// =============================================================
//  FONTS
// =============================================================
HFONT App::CreateFontAtSize(int sizePx, int weight) {
    return CreateFontW(
        -sizePx, 0, 0, 0,
        weight,
        FALSE, FALSE, FALSE,
        DEFAULT_CHARSET,
        OUT_TT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY,      // ✅ ClearType
        DEFAULT_PITCH | FF_DONTCARE,
        m_fontFamily.c_str());
}

static bool FontFamilyExists(const wchar_t* name) {
    HDC hdc = CreateCompatibleDC(nullptr);
    if (!hdc) return false;

    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(lf.lfFaceName, name, _TRUNCATE);

    BOOL found = FALSE;
    EnumFontFamiliesExW(hdc, &lf,
        [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp) -> int {
            *reinterpret_cast<BOOL*>(lp) = TRUE;
            return 0;
        },
        reinterpret_cast<LPARAM>(&found), 0);

    DeleteDC(hdc);
    return found != FALSE;
}

bool App::LoadFonts() {
    wchar_t dbg[512];

    auto writeTemp = [&](int resId, const wchar_t* tag) -> bool {
        void* data = nullptr;
        DWORD size = 0;
        if (!ResourceUtil::ReadBinary(resId, data, size)) return false;

        wchar_t tempDir[MAX_PATH] = {};
        if (GetTempPathW(MAX_PATH, tempDir) == 0) return false;

        wchar_t tempFile[MAX_PATH] = {};
        swprintf_s(tempFile, L"%sMCHooks_font_%s_%lu_%llu.ttf",
            tempDir, tag,
            GetCurrentProcessId(),
            (unsigned long long)GetTickCount64());

        HANDLE hFile = CreateFileW(tempFile, GENERIC_WRITE, 0, nullptr,
            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) return false;

        DWORD written = 0;
        WriteFile(hFile, data, size, &written, nullptr);
        CloseHandle(hFile);
        if (written != size) return false;

        SetFileAttributesW(tempFile, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
        m_tempFonts.push_back(tempFile);

        int added = AddFontResourceExW(tempFile, FR_PRIVATE, nullptr);
        swprintf_s(dbg, L"[Font] %s: %lu bytes, AddFontResourceEx=%d",
            tag, size, added);
        OutputDebugStringW(dbg);
        OutputDebugStringW(L"\n");

        return added > 0;
        };

    writeTemp(IDR_FONT_REGULAR, L"Regular");
    writeTemp(IDR_FONT_BOLD, L"Bold");

    const wchar_t* candidates[] = {
        L"Inter 18pt",
        L"Inter 24pt",
        L"Inter 28pt",
        L"Inter",
        L"Inter Display",
    };

    for (const wchar_t* name : candidates) {
        bool exists = FontFamilyExists(name);
        swprintf_s(dbg, L"[Font] Check \"%s\": %s",
            name, exists ? L"FOUND" : L"no");
        OutputDebugStringW(dbg);
        OutputDebugStringW(L"\n");

        if (exists) {
            m_fontFamily = name;
            break;
        }
    }

    // ✅ 2 font cho button: native (12px) + cache (36px)
    m_hFontTitle = CreateFontAtSize(44, FW_REGULAR);
    m_hFontButton = CreateFontAtSize(12, FW_BOLD);              // native
    m_hFontButtonCache = CreateFontAtSize(12 * kBtnCacheScale, FW_BOLD); // cache 3x
    m_hFontToast = CreateFontAtSize(12, FW_REGULAR);

    swprintf_s(dbg, L"[Font] Final: \"%s\"", m_fontFamily.c_str());
    OutputDebugStringW(dbg);
    OutputDebugStringW(L"\n");

    return true;
}

// =============================================================
//  GDI TEXT HELPERS
// =============================================================
void App::DrawTextGDI(Graphics& g, HFONT font, const std::wstring& text,
    const RECT& rect, COLORREF color, UINT flags) {
    HDC hdc = g.GetHDC();

    HFONT oldFont = (HFONT)SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);

    RECT r = rect;
    DrawTextW(hdc, text.c_str(), -1, &r, flags);

    SelectObject(hdc, oldFont);
    g.ReleaseHDC(hdc);
}

SIZE App::MeasureTextGDI(HDC hdc, HFONT font, const std::wstring& text) {
    HFONT oldFont = (HFONT)SelectObject(hdc, font);
    SIZE sz = {};
    GetTextExtentPoint32W(hdc, text.c_str(), (int)text.length(), &sz);
    SelectObject(hdc, oldFont);
    return sz;
}

// =============================================================
//  STATIC CACHE
// =============================================================
void App::BuildStaticCache() {
    DestroyCache();

    HDC screen = GetDC(nullptr);
    m_cacheDC = CreateCompatibleDC(screen);
    m_cacheBitmap = CreateCompatibleBitmap(screen, kWidth, kHeight);
    SelectObject(m_cacheDC, m_cacheBitmap);
    ReleaseDC(nullptr, screen);

    Graphics g(m_cacheDC);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetCompositingQuality(CompositingQualityHighQuality);

    DrawBackgroundInto(g, kWidth, kHeight);
    DrawTitleInto(g, kWidth, kHeight);
}

void App::DestroyCache() {
    if (m_cacheDC) { DeleteDC(m_cacheDC);         m_cacheDC = nullptr; }
    if (m_cacheBitmap) { DeleteObject(m_cacheBitmap); m_cacheBitmap = nullptr; }
}

// =============================================================
//  BUTTON CACHE (dùng cho animation)
// =============================================================
void App::BuildButtonCache(bool hover) {
    DestroyButtonCache();

    const int cw = kBtnW * kBtnCacheScale;
    const int ch = kBtnH * kBtnCacheScale;

    m_btnCache = new Bitmap(cw, ch, PixelFormat32bppARGB);

    Graphics g(m_btnCache);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetCompositingMode(CompositingModeSourceCopy);
    g.Clear(Color(0, 0, 0, 0));
    g.SetCompositingMode(CompositingModeSourceOver);

    const REAL rad = 13.0f * kBtnCacheScale;
    const REAL wF = static_cast<REAL>(cw);
    const REAL hF = static_cast<REAL>(ch);
    const REAL r2 = rad * 2.0f;

    GraphicsPath path;
    path.AddArc(0.0f, 0.0f, r2, r2, 180.0f, 90.0f);
    path.AddArc(wF - r2, 0.0f, r2, r2, 270.0f, 90.0f);
    path.AddArc(wF - r2, hF - r2, r2, r2, 0.0f, 90.0f);
    path.AddArc(0.0f, hF - r2, r2, r2, 90.0f, 90.0f);
    path.CloseFigure();

    SolidBrush fill(hover ? kBtnHover : kBtnFill);
    g.FillPath(&fill, &path);

    RECT textRect = { 0, 0, cw, ch };
    DrawTextGDI(g, m_hFontButtonCache, m_btnText, textRect,
        kBtnTextColor,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    m_btnCacheHover = hover;
}

void App::DestroyButtonCache() {
    if (m_btnCache) { delete m_btnCache; m_btnCache = nullptr; }
}

void App::SetButtonText(const std::wstring& text) {
    if (m_btnText == text) return;
    m_btnText = text;
    BuildButtonCache(m_hover.inject);

    RECT dirty = m_btnInject;
    dirty.left -= 25;
    dirty.top -= 25;
    dirty.right += 25;
    dirty.bottom += 25;
    InvalidateRect(m_hwnd, &dirty, FALSE);
}

// =============================================================
//  BUTTON BOUNCE
// =============================================================
static float EaseOutCubic(float t) {
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

static float EaseOutBack(float t) {
    const float c1 = 1.2f;
    const float c3 = c1 + 1.0f;
    const float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

void App::StartButtonAnim(float target) {
    const BtnPhase newPhase = (target < 1.0f)
        ? BtnPhase::Press
        : BtnPhase::Release;

    if (m_btnPhase == newPhase &&
        fabsf(m_btnAnimTo - target) < 0.001f &&
        m_btnPhase != BtnPhase::Idle) {
        return;
    }

    m_btnAnimFrom = m_btnScale;
    m_btnAnimTo = target;
    m_btnAnimStart = std::chrono::steady_clock::now();
    m_btnAnimDurationMs = (newPhase == BtnPhase::Press)
        ? kBtnPressMs
        : kBtnReleaseMs;
    m_btnPhase = newPhase;

    SetTimer(m_hwnd, kTimerBtnAnim, kBtnFrameMs, nullptr);
}

void App::UpdateButtonAnim() {
    if (m_btnPhase == BtnPhase::Idle) {
        KillTimer(m_hwnd, kTimerBtnAnim);
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const float elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        now - m_btnAnimStart).count() / 1000.0f;

    float t = elapsed / m_btnAnimDurationMs;
    if (t > 1.0f) t = 1.0f;

    const float eased = (m_btnPhase == BtnPhase::Press)
        ? EaseOutCubic(t)
        : EaseOutBack(t);

    m_btnScale = m_btnAnimFrom + (m_btnAnimTo - m_btnAnimFrom) * eased;

    if (t >= 1.0f) {
        m_btnScale = m_btnAnimTo;
        m_btnPhase = BtnPhase::Idle;
        KillTimer(m_hwnd, kTimerBtnAnim);
    }

    RECT dirty = m_btnInject;
    dirty.left -= 25;
    dirty.top -= 25;
    dirty.right += 25;
    dirty.bottom += 25;
    InvalidateRect(m_hwnd, &dirty, FALSE);
}

// =============================================================
//  WNDPROC
// =============================================================
LRESULT CALLBACK App::WndProcStatic(HWND h, UINT m, WPARAM w, LPARAM l) {
    App* self = nullptr;
    if (m == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
        self = static_cast<App*>(cs->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = h;
    }
    else {
        self = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    }
    return self ? self->WndProc(m, w, l) : DefWindowProcW(h, m, w, l);
}

LRESULT App::WndProc(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(m_hwnd, &ps);
        OnPaint(dc);
        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, m_hwnd, 0 };
        TrackMouseEvent(&tme);
        OnMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    }

    case WM_MOUSELEAVE: OnMouseLeave(); return 0;
    case WM_LBUTTONDOWN: OnMouseDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
    case WM_LBUTTONUP:   OnMouseUp(); return 0;

    case WM_TIMER:
        if (wp == kTimerAnim)      UpdateToastAnimation();
        if (wp == kTimerBtnAnim)   UpdateButtonAnim();
        if (wp == kTimerResetText) {
            KillTimer(m_hwnd, kTimerResetText);
            SetButtonText(L"Launch");
        }
        return 0;

    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) DestroyWindow(m_hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(m_hwnd, kTimerAnim);
        KillTimer(m_hwnd, kTimerBtnAnim);
        KillTimer(m_hwnd, kTimerResetText);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

// =============================================================
//  TOAST
// =============================================================
void App::ShowToast(const std::wstring& msg) {
    m_toastText = msg;

    if (m_toastState == ToastState::Idle) {
        m_toastState = ToastState::FadingIn;
        m_toastAlpha = 0.0f;
    }
    else {
        m_toastState = ToastState::Showing;
        m_toastAlpha = 1.0f;
    }

    m_toastPhaseStart = std::chrono::steady_clock::now();
    SetTimer(m_hwnd, kTimerAnim, kFrameMs, nullptr);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void App::UpdateToastAnimation() {
    if (m_toastState == ToastState::Idle) {
        KillTimer(m_hwnd, kTimerAnim);
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - m_toastPhaseStart).count();

    switch (m_toastState) {
    case ToastState::FadingIn:
        m_toastAlpha = static_cast<float>(elapsed) / kFadeInMs;
        if (m_toastAlpha >= 1.0f) {
            m_toastAlpha = 1.0f;
            m_toastState = ToastState::Showing;
            m_toastPhaseStart = now;
        }
        break;

    case ToastState::Showing:
        m_toastAlpha = 1.0f;
        if (elapsed >= kShowMs) {
            m_toastState = ToastState::FadingOut;
            m_toastPhaseStart = now;
        }
        break;

    case ToastState::FadingOut:
        m_toastAlpha = 1.0f - static_cast<float>(elapsed) / kFadeOutMs;
        if (m_toastAlpha <= 0.0f) {
            m_toastAlpha = 0.0f;
            m_toastState = ToastState::Idle;
            KillTimer(m_hwnd, kTimerAnim);
        }
        break;

    default: break;
    }

    RECT dirty = { kWidth - 420, kHeight - 100, kWidth, kHeight };
    InvalidateRect(m_hwnd, &dirty, FALSE);
}

// =============================================================
//  RENDERING
// =============================================================
void App::OnPaint(HDC dc) {
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, kWidth, kHeight);
    HBITMAP old = static_cast<HBITMAP>(SelectObject(mem, bmp));

    BitBlt(mem, 0, 0, kWidth, kHeight, m_cacheDC, 0, 0, SRCCOPY);

    Graphics g(mem);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetCompositingQuality(CompositingQualityHighQuality);

    DrawWindowControls(g, kWidth, kHeight);
    DrawButton(g, kWidth, kHeight);
    DrawToast(g, kWidth, kHeight);

    BitBlt(dc, 0, 0, kWidth, kHeight, mem, 0, 0, SRCCOPY);

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void App::DrawBackgroundInto(Graphics& g, int w, int h) {
    if (m_bgImage && m_bgImage->GetLastStatus() == Ok) {
        LinearGradientBrush fallback(Point(0, 0), Point(w, h),
            kBgTop, kBgBottom);
        g.FillRectangle(&fallback, 0, 0, w, h);

        const REAL imgW = static_cast<REAL>(m_bgImage->GetWidth());
        const REAL imgH = static_cast<REAL>(m_bgImage->GetHeight());
        const REAL scaleX = static_cast<REAL>(w) / imgW;
        const REAL scaleY = static_cast<REAL>(h) / imgH;
        const REAL scale = (scaleX > scaleY) ? scaleX : scaleY;
        const REAL dw = imgW * scale;
        const REAL dh = imgH * scale;
        const REAL dx = (w - dw) / 2.0f;
        const REAL dy = (h - dh) / 2.0f;

        g.DrawImage(m_bgImage, RectF(dx, dy, dw, dh));

        SolidBrush veil(Color(50, 0, 0, 0));
        g.FillRectangle(&veil, 0, 0, w, h);
    }
    else {
        LinearGradientBrush bg(Point(0, 0), Point(w, h), kBgTop, kBgBottom);
        g.FillRectangle(&bg, 0, 0, w, h);
    }

    GraphicsPath p;
    p.AddEllipse(-w * 0.20f, -h * 0.20f, w * 1.4f, h * 1.4f);
    PathGradientBrush vg(&p);
    vg.SetCenterColor(Color(0, 0, 0, 0));
    Color edge[1] = { Color(140, 0, 0, 0) };
    int cnt = 1;
    vg.SetSurroundColors(edge, &cnt);
    g.FillRectangle(&vg, 0, 0, w, h);
}

// =============================================================
//  TITLE
// =============================================================
void App::DrawTitleInto(Graphics& g, int w, int h) {
    if (!m_hFontTitle) return;

    HDC hdc = g.GetHDC();
    SIZE sz = MeasureTextGDI(hdc, m_hFontTitle, kTitle);
    g.ReleaseHDC(hdc);

    const int tx = (w - sz.cx) / 2;
    const int ty = (int)(h * 0.26f);

    RECT r = { tx, ty, tx + sz.cx + 10, ty + sz.cy + 10 };
    DrawTextGDI(g, m_hFontTitle, kTitle, r, kTitleColor,
        DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
}

void App::DrawWindowControls(Graphics& g, int w, int /*h*/) {
    const int btnSize = 32, margin = 18, top = 16;

    m_btnClose = { w - margin - btnSize, top, w - margin, top + btnSize };
    m_btnMin = { m_btnClose.left - btnSize - 6, top,
                   m_btnClose.left - 6, top + btnSize };

    {
        const REAL cx = (m_btnMin.left + m_btnMin.right) / 2.0f;
        const REAL cy = (m_btnMin.top + m_btnMin.bottom) / 2.0f;
        Pen pen(kCtrlColor, 1.4f);
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        g.DrawLine(&pen, cx - 6.5f, cy, cx + 6.5f, cy);
    }

    {
        const REAL cx = (m_btnClose.left + m_btnClose.right) / 2.0f;
        const REAL cy = (m_btnClose.top + m_btnClose.bottom) / 2.0f;
        const REAL s = 6.0f;
        Pen pen(kCtrlColor, 1.4f);
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        g.DrawLine(&pen, cx - s, cy - s, cx + s, cy + s);
        g.DrawLine(&pen, cx + s, cy - s, cx - s, cy + s);
    }
}

// =============================================================
//  ✅ BUTTON — Nét khi ở rest, cache khi animation
// =============================================================
void App::DrawButton(Graphics& g, int w, int h) {
    const int bx = (w - kBtnW) / 2;
    const int by = static_cast<int>(h * 0.56f) - kBtnH / 2;

    m_btnInject = { bx, by, bx + kBtnW, by + kBtnH };

    const bool atRest = fabsf(m_btnScale - 1.0f) < 0.005f;

    // ✅ AT REST → vẽ TRỰC TIẾP ở native size → ClearType nét
    if (atRest) {
        const REAL rad = 13.0f;

        GraphicsPath path;
        path.AddArc((REAL)bx, (REAL)by, rad * 2, rad * 2, 180.0f, 90.0f);
        path.AddArc((REAL)(bx + kBtnW) - rad * 2, (REAL)by,
            rad * 2, rad * 2, 270.0f, 90.0f);
        path.AddArc((REAL)(bx + kBtnW) - rad * 2, (REAL)(by + kBtnH) - rad * 2,
            rad * 2, rad * 2, 0.0f, 90.0f);
        path.AddArc((REAL)bx, (REAL)(by + kBtnH) - rad * 2,
            rad * 2, rad * 2, 90.0f, 90.0f);
        path.CloseFigure();

        SolidBrush fill(m_hover.inject ? kBtnHover : kBtnFill);
        g.FillPath(&fill, &path);

        // Text native size 12px → nét
        RECT textRect = { bx, by, bx + kBtnW, by + kBtnH };
        DrawTextGDI(g, m_hFontButton, m_btnText, textRect,
            kBtnTextColor,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        return;
    }

    // ✅ ANIMATING → dùng cache scaled (chỉ vài trăm ms)
    if (!m_btnCache || m_btnCacheHover != m_hover.inject) {
        BuildButtonCache(m_hover.inject);
    }

    const float s = m_btnScale;
    const int sw = static_cast<int>(kBtnW * s);
    const int sh = static_cast<int>(kBtnH * s);
    const int sx = bx + (kBtnW - sw) / 2;
    const int sy = by + (kBtnH - sh) / 2;

    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);

    const int cacheW = kBtnW * kBtnCacheScale;
    const int cacheH = kBtnH * kBtnCacheScale;

    g.DrawImage(m_btnCache,
        Rect(sx, sy, sw, sh),
        0, 0, cacheW, cacheH,
        UnitPixel);
}

void App::DrawToast(Graphics& g, int w, int h) {
    if (m_toastState == ToastState::Idle || m_toastText.empty() || m_toastAlpha <= 0.0f)
        return;

    HDC hdc = g.GetHDC();
    SIZE sz = MeasureTextGDI(hdc, m_hFontToast, m_toastText);
    g.ReleaseHDC(hdc);

    const int margin = 18;
    const int tx = w - sz.cx - margin;
    const int ty = h - sz.cy - margin;

    BYTE a = (BYTE)(m_toastAlpha * 255);
    COLORREF col = RGB(a, a, a);

    RECT r = { tx, ty, tx + sz.cx + 5, ty + sz.cy + 5 };
    DrawTextGDI(g, m_hFontToast, m_toastText, r, col,
        DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
}

// =============================================================
//  INPUT
// =============================================================
void App::OnMouseMove(int x, int y) {
    if (m_dragging) {
        POINT p{ x, y };
        ClientToScreen(m_hwnd, &p);
        SetWindowPos(m_hwnd, nullptr,
            p.x - m_dragStart.x, p.y - m_dragStart.y,
            0, 0, SWP_NOSIZE | SWP_NOZORDER);
        return;
    }

    const POINT pt{ x, y };
    const bool hInject = PtInRect(&m_btnInject, pt);

    if (hInject != m_hover.inject) {
        m_hover.inject = hInject;

        RECT dirty = { 0, 0, kWidth, kHeight };
        dirty.left = m_btnInject.left - 25;
        InvalidateRect(m_hwnd, &dirty, FALSE);
    }
}

void App::OnMouseDown(int x, int y) {
    const POINT pt{ x, y };
    if (PtInRect(&m_btnClose, pt)) { DestroyWindow(m_hwnd); return; }
    if (PtInRect(&m_btnMin, pt)) { ShowWindow(m_hwnd, SW_MINIMIZE); return; }

    if (PtInRect(&m_btnInject, pt)) {
        StartButtonAnim(kBtnPressScale);
        DoInject();
        return;
    }

    m_dragging = true;
    m_dragStart = pt;
    SetCapture(m_hwnd);
}

void App::OnMouseUp() {
    if (m_btnScale < 1.0f - 0.001f) {
        StartButtonAnim(1.0f);
    }

    if (!m_dragging) return;
    m_dragging = false;
    ReleaseCapture();
}

void App::OnMouseLeave() {
    if (!m_hover.inject) return;
    m_hover.inject = false;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// =============================================================
//  PID TRACKING
// =============================================================
bool App::IsAlreadyInjected(DWORD pid) const {
    for (DWORD p : m_injectedPids) if (p == pid) return true;
    return false;
}

void App::PruneDeadPids() {
    m_injectedPids.erase(
        std::remove_if(m_injectedPids.begin(), m_injectedPids.end(),
            [](DWORD p) {
                HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p);
                if (!h) return true;

                DWORD code = 0;
                const bool alive =
                    GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
                CloseHandle(h);
                return !alive;
            }),
        m_injectedPids.end());
}

// =============================================================
//  INJECT
// =============================================================
void App::DoInject() {
    PruneDeadPids();

    const DWORD pid = Injector::FindProcess(kProcess);
    if (pid == 0) {
        ShowToast(L"Minecraft is not running");
        return;
    }

    if (IsAlreadyInjected(pid)) {
        ShowToast(L"Already injected");
        return;
    }

    const bool ok = Injector::InjectFromResource(pid, IDR_PAYLOAD);

    if (ok) {
        m_injectedPids.push_back(pid);
        SetButtonText(L"Launched");
        KillTimer(m_hwnd, kTimerResetText);
        SetTimer(m_hwnd, kTimerResetText, kLaunchedResetMs, nullptr);
        ShowToast(L"Injected successfully");
    }
    else {
        ShowToast(L"Injection failed");
    }
}