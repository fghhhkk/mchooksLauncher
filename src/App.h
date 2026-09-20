#pragma once

#include <windows.h>
#include <windowsx.h>
#include <gdiplus.h>
#include <string>
#include <vector>
#include <chrono>

class App {
public:
    App();
    ~App();

    bool Create();
    void Show(int cmd);

private:
    HWND      m_hwnd = nullptr;
    ULONG_PTR m_gdiToken = 0;

    Gdiplus::Image* m_bgImage = nullptr;
    HICON           m_iconLarge = nullptr;
    HICON           m_iconSmall = nullptr;

    std::wstring m_fontFamily = L"Segoe UI";

    // ✅ 2 HFONT cho button: 1 native (12px) + 1 cache (36px)
    HFONT m_hFontTitle = nullptr;
    HFONT m_hFontButton = nullptr;   // 12px — vẽ trực tiếp
    HFONT m_hFontButtonCache = nullptr;   // 36px — vẽ vào cache bitmap
    HFONT m_hFontToast = nullptr;

    std::vector<std::wstring> m_tempFonts;

    HBITMAP m_cacheBitmap = nullptr;
    HDC     m_cacheDC = nullptr;

    Gdiplus::Bitmap* m_btnCache = nullptr;
    bool             m_btnCacheHover = false;
    std::wstring     m_btnText = L"Launch";

    std::vector<DWORD> m_injectedPids;

    struct { bool inject, close, min; } m_hover{};
    bool  m_dragging = false;
    POINT m_dragStart{};

    RECT m_btnInject{};
    RECT m_btnClose{};
    RECT m_btnMin{};

    enum class ToastState { Idle, FadingIn, Showing, FadingOut };
    std::wstring  m_toastText;
    ToastState    m_toastState = ToastState::Idle;
    float         m_toastAlpha = 0.0f;
    std::chrono::steady_clock::time_point m_toastPhaseStart{};

    enum class BtnPhase { Idle, Press, Release };
    BtnPhase m_btnPhase = BtnPhase::Idle;
    std::chrono::steady_clock::time_point m_btnAnimStart{};
    float    m_btnScale = 1.0f;
    float    m_btnAnimFrom = 1.0f;
    float    m_btnAnimTo = 1.0f;
    float    m_btnAnimDurationMs = 100.0f;

    static LRESULT CALLBACK WndProcStatic(HWND, UINT, WPARAM, LPARAM);
    LRESULT WndProc(UINT, WPARAM, LPARAM);

    void ApplyIcon();
    void ApplyDarkMode();
    void ApplyRoundedCorners();

    bool LoadBackground();
    bool LoadFonts();
    HFONT CreateFontAtSize(int sizePx, int weight);
    void BuildStaticCache();
    void DestroyCache();
    void BuildButtonCache(bool hover);
    void DestroyButtonCache();

    void OnPaint(HDC dc);
    void DrawBackgroundInto(Gdiplus::Graphics& g, int w, int h);
    void DrawTitleInto(Gdiplus::Graphics& g, int w, int h);
    void DrawWindowControls(Gdiplus::Graphics& g, int w, int h);
    void DrawButton(Gdiplus::Graphics& g, int w, int h);
    void DrawToast(Gdiplus::Graphics& g, int w, int h);

    void DrawTextGDI(Gdiplus::Graphics& g, HFONT font, const std::wstring& text,
        const RECT& rect, COLORREF color, UINT flags);
    SIZE MeasureTextGDI(HDC hdc, HFONT font, const std::wstring& text);

    void OnMouseMove(int x, int y);
    void OnMouseDown(int x, int y);
    void OnMouseUp();
    void OnMouseLeave();

    void ShowToast(const std::wstring& msg);
    void UpdateToastAnimation();

    void StartButtonAnim(float target);
    void UpdateButtonAnim();
    void SetButtonText(const std::wstring& text);

    bool IsAlreadyInjected(DWORD pid) const;
    void PruneDeadPids();

    void DoInject();
};