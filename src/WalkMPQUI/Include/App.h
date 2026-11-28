#pragma once

#include "Browser.h"

class App
{
public:
    int Run();

private:
    bool CreateMainWindow();
    bool CreateDevice();
    void ResetDevice();
    void Shutdown();

    void RenderFrame();
    void DrawUi();
    void SetupFonts();

    std::unique_ptr<Browser> m_browser;

    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hWnd = nullptr;
    WNDCLASSEXW m_wc{};

    IDirect3D9* m_d3d = nullptr;
    IDirect3DDevice9* m_device = nullptr;
    D3DPRESENT_PARAMETERS m_pp{};
    bool m_deviceLost = false;
    UINT m_resizeWidth = 0;
    UINT m_resizeHeight = 0;
};
