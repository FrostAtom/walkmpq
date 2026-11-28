#pragma once

namespace theme
{
    constexpr ImU32 Rgb(uint32_t hex) { return IM_COL32((hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF, 255); }

    inline ImVec4 Col(uint32_t hex, float a = 1.0f)
    {
        return ImVec4(((hex >> 16) & 0xFF) / 255.0f, ((hex >> 8) & 0xFF) / 255.0f, (hex & 0xFF) / 255.0f, a);
    }

    constexpr uint32_t kWindowBg     = 0xF3F3F3;
    constexpr uint32_t kPaneBg       = 0xFFFFFF;
    constexpr uint32_t kPaneBgAlt    = 0xFAFAFA;
    constexpr uint32_t kBorder       = 0xE5E5E5;
    constexpr uint32_t kText         = 0x1B1B1B;
    constexpr uint32_t kTextMuted    = 0x616161;
    constexpr uint32_t kAccent       = 0x0067C0;
    constexpr uint32_t kAccentHover  = 0x1975C5;
    constexpr uint32_t kAccentActive = 0x005A9E;
    constexpr uint32_t kSelection    = 0xCCE4F7;
    constexpr uint32_t kSelectionHov = 0xBFDCF4;
    constexpr uint32_t kHover        = 0xEDEDED;
    constexpr uint32_t kError        = 0xC42B1C;
    constexpr uint32_t kSuccess      = 0x0F7B0F;
    constexpr uint32_t kWarning      = 0x9D5D00;
    constexpr uint32_t kPacked       = 0x7B3FA0;
    constexpr uint32_t kFolder       = 0xFFCA28;
    constexpr uint32_t kFolderDark   = 0xE6A800;
    constexpr uint32_t kFolderTab    = 0xFFB300;
    constexpr uint32_t kDbcTint      = 0xDCEFDC;

    extern ImFont* g_monoFont;

    void Apply(float dpiScale);

    void FolderIcon(float size);
    void FileIcon(float size, uint32_t tint);
    void ArchiveIcon(float size);

    bool AccentButton(const char* label, const ImVec2& size);
    bool ToolButton(const char* label, bool enabled = true);
    void MutedText(const char* fmt, ...);
    void Tooltip(const char* text);
}
