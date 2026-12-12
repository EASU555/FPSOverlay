#pragma once

// Included after the real settings renderers, only in the QA build.
// This entry point does not load/save config, initialize collectors, or reconcile tasks.
static LRESULT CALLBACK UiPreviewWndProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, message, wp, lp))
        return true;
    if (message == WM_CLOSE) {
        DestroyWindow(hwnd);
        return 0;
    }
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    if (message == WM_SIZE && g_pSwapChain && wp != SIZE_MINIMIZED) {
        CleanupRenderTarget();
        if (SUCCEEDED(g_pSwapChain->ResizeBuffers(0, LOWORD(lp), HIWORD(lp),
                                                 DXGI_FORMAT_UNKNOWN, 0)))
            CreateRenderTarget();
        return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

static int RunUiPreviewQa(HINSTANCE instance)
{
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = UiPreviewWndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"FPSOverlay.UiPreview";
    if (!RegisterClassExW(&wc))
        return 230;
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"FPSOverlay UI QA Preview",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 900,
        nullptr, nullptr, instance, nullptr);
    if (!g_hwnd)
        return 231;
    if (!CreateDeviceD3D(g_hwnd)) {
        CleanupDeviceD3D();
        DestroyWindow(g_hwnd);
        return 232;
    }
    RefreshDpiScale(g_hwnd);
    ImGuiContext* context = ImGui::CreateContext();
    if (!context) {
        CleanupDeviceD3D();
        DestroyWindow(g_hwnd);
        return 233;
    }
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    g_SettingsFont = BuildUiFontAtlas(io);
    ApplyStyle();
    const bool platformReady = ImGui_ImplWin32_Init(g_hwnd);
    const bool rendererReady = platformReady &&
        ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);
    if (!rendererReady) {
        if (platformReady) ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext(context);
        CleanupDeviceD3D();
        DestroyWindow(g_hwnd);
        return 234;
    }
    g_isAdmin = false; // Production startup controls remain disabled in this preview.
    g_lhwmInitFinished.store(true);
    g_FeatureRegistry.PrepareUiPreview();
    ShowWindow(g_hwnd, SW_SHOW);
    bool running = true;
    while (running) {
        MSG message = {};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) running = false;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (!running) break;
        if (IsIconic(g_hwnd) || !g_pRenderTargetView) {
            Sleep(20);
            continue;
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        SettingsUi::PushTheme();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        if (GlassBackdrop::Settings(g_hwnd, g_Config.settingsGlass))
            ImGui::SetNextWindowBgAlpha(0.81f);
        ImGui::Begin("##cfg_dashboard", nullptr, ImGuiWindowFlags_NoTitleBar |
            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleVar();
        bool changed = false;
        DrawSettingsDashboard(false, changed);
        if (changed)
            g_ConfigDirty = true; // Preview feedback only; never persists production config.
        ImGui::End();
        SettingsUi::PopTheme();
        ImGui::Render();
        const float clear[4] = {};
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_pRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_pRenderTargetView, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (FAILED(g_pSwapChain->Present(1, 0))) break;
        g_FeatureRegistry.ConsumeGameSessionReportOpenRequest();
    }
    g_FeatureRegistry.Shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext(context);
    CleanupDeviceD3D();
    if (IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
    UnregisterClassW(wc.lpszClassName, instance);
    return 0;
}
