#include "Dialogs.h"

#include <shobjidl.h>

namespace dialogs
{
    namespace
    {
        struct ComScope
        {
            HRESULT hr;
            ComScope() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)) {}
            ~ComScope()
            {
                if (SUCCEEDED(hr))
                    CoUninitialize();
            }
        };

        std::optional<std::filesystem::path> ResultPath(IFileDialog* dlg)
        {
            IShellItem* item = nullptr;
            if (FAILED(dlg->GetResult(&item)) || !item)
                return std::nullopt;
            PWSTR psz = nullptr;
            std::optional<std::filesystem::path> out;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz)
            {
                out = std::filesystem::path(psz);
                CoTaskMemFree(psz);
            }
            item->Release();
            return out;
        }

        void Configure(IFileDialog* dlg, const wchar_t* title, DWORD extraOptions)
        {
            DWORD opts = 0;
            dlg->GetOptions(&opts);
            dlg->SetOptions(opts | extraOptions);
            dlg->SetTitle(title);
        }

        std::optional<std::filesystem::path> ShowAndRelease(IFileDialog* dlg, HWND owner)
        {
            std::optional<std::filesystem::path> out;
            if (SUCCEEDED(dlg->Show(owner)))
                out = ResultPath(dlg);
            dlg->Release();
            return out;
        }
    }

    std::optional<std::filesystem::path> PickFolder(HWND owner, const wchar_t* title)
    {
        ComScope com;
        IFileOpenDialog* dlg = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
            return std::nullopt;

        Configure(dlg, title, FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        return ShowAndRelease(dlg, owner);
    }

    std::optional<std::filesystem::path> SaveFile(HWND owner, const wchar_t* title, const std::wstring& suggestedName)
    {
        ComScope com;
        IFileSaveDialog* dlg = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
            return std::nullopt;

        Configure(dlg, title, FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
        dlg->SetFileName(suggestedName.c_str());
        COMDLG_FILTERSPEC spec[] = { { L"All files", L"*.*" } };
        dlg->SetFileTypes(1, spec);
        return ShowAndRelease(dlg, owner);
    }
}
