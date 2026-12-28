#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cleomenu {

struct Colour { uint8_t r, g, b, a; };
enum class Align : uint8_t { Center, Left, Right };
enum class Style : uint8_t { Simple, Classic, Special };

using DrawPoly = void (*)(float tlx, float tly, float trx, float try_,
                          float blx, float bly, float brx, float bry,
                          const Colour& colour);
using DrawText = void (*)(const char* text, float x, float y, Align align,
                          float scaleX, float scaleY, const Colour& colour, Style style);

void CreateCustom(const std::string& title, const std::string& closeLabel,
                  const std::vector<std::string>& items);
void Close();
bool IsOpen();
void ShowOpenArrow();
void HideOpenArrow();
void ShowStatusMessage(const std::string& message, uint32_t durationMs = 2600);
void Draw(DrawPoly drawPoly, DrawText drawText);

// Android AND_TouchEvent values: NONE=0, UP=1, DOWN=2, HOLD=3.
void Touch(int type, int fingerId, int x, int y, float screenWidth, float screenHeight);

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
