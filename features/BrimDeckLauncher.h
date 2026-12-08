#pragma once

#include <windows.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlobj.h>
#include <servprov.h>
#include <filesystem>

#include "../src/Win32Support.h"

namespace BrimDeckLauncher {

// Ask the interactive desktop shell to launch the component under its own
// user token. Do not fall back to inheriting FPSOverlay's elevated token.
inline HRESULT Open(const std::filesystem::path& executable)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(executable, error))
        return HRESULT_FROM_WIN32(error ? error.value() : ERROR_FILE_NOT_FOUND);

    fpsoverlay::win32::ScopedComApartment apartment;
    const auto init = apartment.initialize(COINIT_APARTMENTTHREADED);
    if (!init.succeeded() && init.value != RPC_E_CHANGED_MODE)
        return init.value;
    using fpsoverlay::win32::ComPtr;
    ComPtr<IShellWindows> windows;
    HRESULT result = CoCreateInstance(__uuidof(ShellWindows), nullptr,
        CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(windows.put()));
    if (FAILED(result)) return result;

    VARIANT empty;
    VariantInit(&empty);
    long handle = 0;
    ComPtr<IDispatch> desktop;
    result = windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &handle,
                                   SWFO_NEEDDISPATCH, desktop.put());
    if (FAILED(result) || !desktop) return FAILED(result) ? result : E_FAIL;
    ComPtr<IServiceProvider> services;
    result = desktop->QueryInterface(IID_PPV_ARGS(services.put()));
    if (FAILED(result)) return result;
    ComPtr<IShellBrowser> browser;
    result = services->QueryService(__uuidof(IShellBrowser),
                                    IID_PPV_ARGS(browser.put()));
    if (FAILED(result)) return result;
    ComPtr<IShellView> view;
    result = browser->QueryActiveShellView(view.put());
    if (FAILED(result)) return result;
    ComPtr<IDispatch> background;
    result = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(background.put()));
    if (FAILED(result)) return result;
    ComPtr<IShellFolderViewDual> folder;
    result = background->QueryInterface(IID_PPV_ARGS(folder.put()));
    if (FAILED(result)) return result;
    ComPtr<IDispatch> app;
    result = folder->get_Application(app.put());
    if (FAILED(result)) return result;
    ComPtr<IShellDispatch2> shell;
    result = app->QueryInterface(IID_PPV_ARGS(shell.put()));
    if (FAILED(result)) return result;

    const std::wstring path = executable.wstring();
    const std::wstring directory = executable.parent_path().wstring();
    BSTR file = SysAllocString(path.c_str());
    VARIANT args, cwd, operation, show;
    VariantInit(&args); VariantInit(&cwd); VariantInit(&operation); VariantInit(&show);
    args.vt = cwd.vt = operation.vt = VT_BSTR;
    args.bstrVal = SysAllocString(L"--fpsoverlay-companion");
    cwd.bstrVal = SysAllocString(directory.c_str());
    operation.bstrVal = SysAllocString(L"open");
    show.vt = VT_I4; show.lVal = SW_SHOWNORMAL;
    if (!file || !args.bstrVal || !cwd.bstrVal || !operation.bstrVal)
        result = E_OUTOFMEMORY;
    else
        result = shell->ShellExecute(file, args, cwd, operation, show);
    SysFreeString(file);
    VariantClear(&args); VariantClear(&cwd); VariantClear(&operation);
    return result;
}

} // namespace BrimDeckLauncher
