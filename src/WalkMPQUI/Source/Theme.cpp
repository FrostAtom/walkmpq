#include "Theme.h"

namespace theme
{
    ImFont* g_monoFont = nullptr;

    void Apply(float dpiScale)
    {
        ImGuiStyle& s = ImGui::GetStyle();
        s = ImGuiStyle();

        s.WindowPadding = ImVec2(12, 10);
        s.FramePadding = ImVec2(10, 5);
        s.CellPadding = ImVec2(8, 3);
        s.ItemSpacing = ImVec2(8, 6);
        s.ItemInnerSpacing = ImVec2(6, 4);
        s.IndentSpacing = 18;
        s.ScrollbarSize = 12;
        s.GrabMinSize = 24;

        s.WindowBorderSize = 0;
        s.ChildBorderSize = 1;
        s.PopupBorderSize = 1;
        s.FrameBorderSize = 1;
        s.TabBorderSize = 0;

        s.WindowRounding = 0;
        s.ChildRounding = 8;
        s.FrameRounding = 4;
        s.PopupRounding = 8;
        s.ScrollbarRounding = 8;
        s.GrabRounding = 8;
        s.TabRounding = 4;

        s.SeparatorTextBorderSize = 1;
        s.WindowMenuButtonPosition = ImGuiDir_None;

        ImVec4* c = s.Colors;
        c[ImGuiCol_Text] = Col(kText);
        c[ImGuiCol_TextDisabled] = Col(kTextMuted);
        c[ImGuiCol_WindowBg] = Col(kWindowBg);
        c[ImGuiCol_ChildBg] = Col(kPaneBg, 0.0f);
        c[ImGuiCol_PopupBg] = Col(0xF9F9F9);
        c[ImGuiCol_Border] = Col(kBorder);
        c[ImGuiCol_BorderShadow] = Col(0, 0.0f);
        c[ImGuiCol_FrameBg] = Col(0xFFFFFF);
        c[ImGuiCol_FrameBgHovered] = Col(0xFBFBFB);
        c[ImGuiCol_FrameBgActive] = Col(0xFFFFFF);
        c[ImGuiCol_TitleBg] = Col(kWindowBg);
        c[ImGuiCol_TitleBgActive] = Col(kWindowBg);
        c[ImGuiCol_TitleBgCollapsed] = Col(kWindowBg);
        c[ImGuiCol_MenuBarBg] = Col(kWindowBg);
        c[ImGuiCol_ScrollbarBg] = Col(0, 0.0f);
        c[ImGuiCol_ScrollbarGrab] = Col(0xC6C6C6);
        c[ImGuiCol_ScrollbarGrabHovered] = Col(0xA8A8A8);
        c[ImGuiCol_ScrollbarGrabActive] = Col(0x8E8E8E);
        c[ImGuiCol_CheckMark] = Col(kAccent);
        c[ImGuiCol_SliderGrab] = Col(kAccent);
        c[ImGuiCol_SliderGrabActive] = Col(kAccentActive);
        c[ImGuiCol_Button] = Col(0xFDFDFD);
        c[ImGuiCol_ButtonHovered] = Col(0xF5F5F5);
        c[ImGuiCol_ButtonActive] = Col(0xEAEAEA);
        c[ImGuiCol_Header] = Col(kSelection);
        c[ImGuiCol_HeaderHovered] = Col(kHover);
        c[ImGuiCol_HeaderActive] = Col(kSelectionHov);
        c[ImGuiCol_Separator] = Col(kBorder);
        c[ImGuiCol_SeparatorHovered] = Col(kAccent);
        c[ImGuiCol_SeparatorActive] = Col(kAccentActive);
        c[ImGuiCol_ResizeGrip] = Col(0, 0.0f);
        c[ImGuiCol_ResizeGripHovered] = Col(kAccent, 0.5f);
        c[ImGuiCol_ResizeGripActive] = Col(kAccent);
        c[ImGuiCol_Tab] = Col(kWindowBg);
        c[ImGuiCol_TabHovered] = Col(kHover);
        c[ImGuiCol_TabSelected] = Col(kPaneBg);
        c[ImGuiCol_TabSelectedOverline] = Col(kAccent);
        c[ImGuiCol_TabDimmed] = Col(kWindowBg);
        c[ImGuiCol_TabDimmedSelected] = Col(kPaneBg);
        c[ImGuiCol_TabDimmedSelectedOverline] = Col(kAccent, 0.0f);
        c[ImGuiCol_TableHeaderBg] = Col(kPaneBg);
        c[ImGuiCol_TableBorderStrong] = Col(kBorder);
        c[ImGuiCol_TableBorderLight] = Col(0xEFEFEF);
        c[ImGuiCol_TableRowBg] = Col(0, 0.0f);
        c[ImGuiCol_TableRowBgAlt] = Col(0, 0.0f);
        c[ImGuiCol_TextLink] = Col(kAccent);
        c[ImGuiCol_TextSelectedBg] = Col(kSelection);
        c[ImGuiCol_DragDropTarget] = Col(kAccent);
        c[ImGuiCol_NavCursor] = Col(kAccent, 0.0f);
        c[ImGuiCol_NavWindowingHighlight] = Col(kAccent, 0.5f);
        c[ImGuiCol_NavWindowingDimBg] = Col(0, 0.2f);
        c[ImGuiCol_ModalWindowDimBg] = Col(0, 0.3f);
        c[ImGuiCol_PlotLines] = Col(kAccent);
        c[ImGuiCol_PlotHistogram] = Col(kAccent);
        c[ImGuiCol_InputTextCursor] = Col(kText);

        s.ScaleAllSizes(dpiScale);
    }

    void FolderIcon(float size)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float y = p.y + (ImGui::GetTextLineHeight() - size) * 0.5f;
        float w = size, h = size * 0.78f;
        float top = y + (size - h) * 0.5f;
        float r = size * 0.12f;
        dl->AddRectFilled(ImVec2(p.x, top), ImVec2(p.x + w * 0.45f, top + h * 0.3f), Rgb(kFolderTab), r, ImDrawFlags_RoundCornersTop);
        dl->AddRectFilled(ImVec2(p.x, top + h * 0.15f), ImVec2(p.x + w, top + h), Rgb(kFolderDark), r);
        dl->AddRectFilled(ImVec2(p.x, top + h * 0.38f), ImVec2(p.x + w, top + h), Rgb(kFolder), r, ImDrawFlags_RoundCornersBottom);
        ImGui::Dummy(ImVec2(size, ImGui::GetTextLineHeight()));
    }

    void FileIcon(float size, uint32_t tint)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float y = p.y + (ImGui::GetTextLineHeight() - size) * 0.5f;
        float w = size * 0.78f, h = size;
        float x = p.x + (size - w) * 0.5f;
        float fold = size * 0.3f;
        ImU32 fill = Rgb(tint);
        ImU32 line = Rgb(0xB0B0B0);
        ImVec2 pts[] = { ImVec2(x, y), ImVec2(x + w - fold, y), ImVec2(x + w, y + fold), ImVec2(x + w, y + h), ImVec2(x, y + h) };
        dl->AddConvexPolyFilled(pts, 5, fill);
        dl->AddPolyline(pts, 5, line, ImDrawFlags_Closed, 1.0f);
        dl->AddTriangleFilled(ImVec2(x + w - fold, y), ImVec2(x + w, y + fold), ImVec2(x + w - fold, y + fold), Rgb(0xE0E0E0));
        dl->AddLine(ImVec2(x + w - fold, y), ImVec2(x + w - fold, y + fold), line);
        dl->AddLine(ImVec2(x + w - fold, y + fold), ImVec2(x + w, y + fold), line);
        for (int i = 0; i < 3; ++i)
        {
            float ly = y + h * (0.5f + i * 0.16f);
            dl->AddLine(ImVec2(x + w * 0.2f, ly), ImVec2(x + w * 0.8f, ly), Rgb(0xC8C8C8));
        }
        ImGui::Dummy(ImVec2(size, ImGui::GetTextLineHeight()));
    }

    void ArchiveIcon(float size)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float y = p.y + (ImGui::GetTextLineHeight() - size) * 0.5f;
        float r = size * 0.12f;
        dl->AddRectFilled(ImVec2(p.x, y + size * 0.1f), ImVec2(p.x + size, y + size), Rgb(0x8D6E63), r);
        dl->AddRectFilled(ImVec2(p.x, y + size * 0.1f), ImVec2(p.x + size, y + size * 0.35f), Rgb(0xA1887F), r, ImDrawFlags_RoundCornersTop);
        dl->AddRectFilled(ImVec2(p.x + size * 0.38f, y + size * 0.45f), ImVec2(p.x + size * 0.62f, y + size * 0.7f), Rgb(0xEFEBE9), 2.0f);
        ImGui::Dummy(ImVec2(size, ImGui::GetTextLineHeight()));
    }

    bool AccentButton(const char* label, const ImVec2& size)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, Col(kAccent));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Col(kAccentHover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Col(kAccentActive));
        ImGui::PushStyleColor(ImGuiCol_Text, Col(0xFFFFFF));
        ImGui::PushStyleColor(ImGuiCol_Border, Col(kAccent));
        bool r = ImGui::Button(label, size);
        ImGui::PopStyleColor(5);
        return r;
    }

    bool ToolButton(const char* label, bool enabled)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, Col(0, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, Col(0, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Col(kHover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Col(0xE0E0E0));
        ImGui::BeginDisabled(!enabled);
        bool r = ImGui::Button(label);
        ImGui::EndDisabled();
        ImGui::PopStyleColor(4);
        return r;
    }

    void MutedText(const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        ImGui::PushStyleColor(ImGuiCol_Text, Col(kTextMuted));
        ImGui::TextV(fmt, args);
        ImGui::PopStyleColor();
        va_end(args);
    }

    void Tooltip(const char* text)
    {
        if (ImGui::BeginItemTooltip())
        {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
            ImGui::TextUnformatted(text);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
}
