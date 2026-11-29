#pragma once

#include "library/Models.hpp"
#include <imgui.h>

struct TemplatePalette {
    const char* name;
    ImVec4 bgMain;
    ImVec4 bgSidebar;
    ImVec4 bgCard;
    ImVec4 accent;
    ImVec4 accentHover;
    ImVec4 accentSecondary;
    ImVec4 textPrimary;
    ImVec4 textMuted;
    float rounding;
    bool verticalStage;
};

TemplatePalette getTemplatePalette(GuiTemplate tpl);
TemplatePalette paletteFromCustom(const CustomTheme& ct);
void applyTemplateStyle(GuiTemplate tpl, float dp = 1.0f);
void applyPaletteStyle(const TemplatePalette& p, float dp = 1.0f);
