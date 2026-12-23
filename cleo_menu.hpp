#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cleomenu {

struct Item {
    std::string label;
    int scriptIndex = -1; // >= 0 for the built-in .csi launcher, -1 for script-created menu rows
};

struct Colour {
    uint8_t r, g, b, a;
};

using DrawRect = void (*)(float left, float top, float right, float bottom, const Colour& colour);
using DrawText = void (*)(float x, float y, const char* text, float scale, const Colour& colour);

void SetBuiltinItems(const std::vector<Item>& items);
void OpenBuiltin();
void Close();
bool IsOpen();
bool IsBuiltinOpen();

void CreateCustom(const std::string& title, const std::string& closeLabel, const std::vector<std::string>& items);
void ShowOpenArrow();
void HideOpenArrow();
void Draw(float screenWidth, float screenHeight, DrawRect drawRect, DrawText drawText);

// Android touch event values used by GTA SA: UP=1, DOWN=2, HOLD=3.
void Touch(int type, int fingerId, int x, int y, float screenWidth, float screenHeight);
int TakePendingBuiltinScript();

int GetTouchedItemIndex(uint32_t maxAgeMs);
void SetActiveItemIndex(int index);
int GetActiveItemIndex();

bool PointTouched(uint32_t point);
bool PointTouchedTimed(uint32_t point, uint32_t minTimeMs);
bool PointSlideDone(uint32_t from, uint32_t to, uint32_t minTimeMs, uint32_t maxTimeMs);
void MenuButtonEvent(bool pressed);
bool MenuButtonState();
bool MenuButtonPressedTimed(uint32_t minTimeMs);

} // namespace cleomenu
