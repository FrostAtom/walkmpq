#include "App.h"
#include "Resources.h"
#include "Theme.h"

#include <MpqCore/Strings.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
    App* g_app = nullptr;
}

int App::Run()
{
    g_app = this;

    ImGui_ImplWin32_EnableDpiAwareness();

    if (!CreateMainWindow())
        return 1;

    if (!CreateDevice())
    {
        Shutdown();
        return 1;
    }

    ShowWindow(m_hWnd, SW_SHOWDEFAULT);
    UpdateWindow(m_hWnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    SetupFonts();

    ImGui_ImplWin32_Init(m_hWnd);
    ImGui_ImplDX9_Init(m_device);

    m_browser = std::make_unique<Browser>(m_device);

    bool done = false;
    while (!done)
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT)
                done = true;
        }
        if (done)
            break;

        if (m_deviceLost)
        {
            HRESULT hr = m_device->TestCooperativeLevel();
            if (hr == D3DERR_DEVICELOST)
            {
                Sleep(10);
                continue;
            }
            if (hr == D3DERR_DEVICENOTRESET)
                ResetDevice();
            m_deviceLost = false;
        }

        if (m_resizeWidth != 0 && m_resizeHeight != 0)
        {
            m_pp.BackBufferWidth = m_resizeWidth;
            m_pp.BackBufferHeight = m_resizeHeight;
            m_resizeWidth = m_resizeHeight = 0;
            ResetDevice();
        }

        RenderFrame();
    }

    m_browser.reset();
    ImGui_ImplDX9_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    Shutdown();
    return 0;
}

bool App::CreateMainWindow()
{
    m_wc = { sizeof(m_wc), CS_CLASSDC, WndProc, 0L, 0L, GetModuleHandleW(nullptr),
             LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON1)),
             nullptr, nullptr, nullptr, L"WalkMPQUI", nullptr };
    RegisterClassExW(&m_wc);

    m_hWnd = CreateWindowW(m_wc.lpszClassName, L"WalkMPQ", WS_OVERLAPPEDWINDOW,
                           100, 100, 1280, 800, nullptr, nullptr, m_wc.hInstance, nullptr);
    return m_hWnd != nullptr;
}

bool App::CreateDevice()
{
    m_d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!m_d3d)
        return false;

    ZeroMemory(&m_pp, sizeof(m_pp));
    m_pp.Windowed = TRUE;
    m_pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    m_pp.BackBufferFormat = D3DFMT_UNKNOWN;
    m_pp.EnableAutoDepthStencil = TRUE;
    m_pp.AutoDepthStencilFormat = D3DFMT_D16;
    m_pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;

    return SUCCEEDED(m_d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, m_hWnd,
                                         D3DCREATE_HARDWARE_VERTEXPROCESSING, &m_pp, &m_device));
}

void App::ResetDevice()
{
    ImGui_ImplDX9_InvalidateDeviceObjects();
    HRESULT hr = m_device->Reset(&m_pp);
    if (hr == D3DERR_INVALIDCALL)
        IM_ASSERT(0);
    ImGui_ImplDX9_CreateDeviceObjects();
}

void App::Shutdown()
{
    if (m_device) { m_device->Release(); m_device = nullptr; }
    if (m_d3d) { m_d3d->Release(); m_d3d = nullptr; }
    if (m_hWnd) { DestroyWindow(m_hWnd); m_hWnd = nullptr; }
    UnregisterClassW(m_wc.lpszClassName, m_wc.hInstance);
}

void App::RenderFrame()
{
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    DrawUi();

    ImGui::EndFrame();

    m_device->SetRenderState(D3DRS_ZENABLE, FALSE);
    m_device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    m_device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    m_device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_RGBA(243, 243, 243, 255), 1.0f, 0);

    if (m_device->BeginScene() >= 0)
    {
        ImGui::Render();
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        m_device->EndScene();
    }

    HRESULT result = m_device->Present(nullptr, nullptr, nullptr, nullptr);
    if (result == D3DERR_DEVICELOST)
        m_deviceLost = true;
}

void App::DrawUi()
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);

    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
    m_browser->Draw();
    ImGui::End();
}

void App::SetupFonts()
{
    ImGuiIO& io = ImGui::GetIO();
    float dpi = ImGui_ImplWin32_GetDpiScaleForHwnd(m_hWnd);
    theme::Apply(dpi);

    wchar_t winDir[MAX_PATH];
    GetWindowsDirectoryW(winDir, MAX_PATH);
    auto addFont = [&](const wchar_t* file, float px) {
        std::filesystem::path path = std::filesystem::path(winDir) / L"Fonts" / file;
        ImFontConfig cfg;
        cfg.SizePixels = px * dpi;
        return std::filesystem::exists(path) ? io.Fonts->AddFontFromFileTTF(mpq::PathToUtf8(path).c_str(), 0.0f, &cfg)
                                             : io.Fonts->AddFontDefault(&cfg);
    };
    addFont(L"segoeui.ttf", 15.0f);
    theme::g_monoFont = addFont(L"consola.ttf", 14.0f);
}

LRESULT CALLBACK App::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return true;

    switch (msg)
    {
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED)
            return 0;
        if (g_app)
        {
            g_app->m_resizeWidth = LOWORD(lParam);
            g_app->m_resizeHeight = HIWORD(lParam);
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU)
            return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
