#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace dialogs
{
    std::optional<std::filesystem::path> PickFolder(HWND owner, const wchar_t* title);
    std::optional<std::filesystem::path> SaveFile(HWND owner, const wchar_t* title, const std::wstring& suggestedName);
}
