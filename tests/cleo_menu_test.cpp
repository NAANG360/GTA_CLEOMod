#include "cleo_menu.hpp"

#include <cassert>
#include <cstdint>
#include <string>
#include <chrono>
#include <thread>
#include <vector>

using namespace cleomenu;

static int g_polyCalls = 0;
static int g_textCalls = 0;

static void DrawPolyStub(float, float, float, float, float, float, float, float, const Colour&) {
    ++g_polyCalls;
}
static void DrawTextStub(const char*, float, float, Align, float, float, const Colour&, Style) {
    ++g_textCalls;
}

int main() {
    // The original CLEO Android menu opens on the center-top -> center-bottom
    // 3x3 touch-grid slide used by its embedded sa_menu_script.
    Touch(2, 0, 500, 100, 1000.0f, 1000.0f); // point 4
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    Touch(1, 0, 500, 800, 1000.0f, 1000.0f); // point 6
    assert(TakeOpenRequest());
    assert(!TakeOpenRequest());

    // 0DF2 creates the script-driven menu; drawing preserves its original
    // panel geometry, labels, close target and 8-row page layout.
    CreateCustom("CLEO MENU", "CLOSE", {
        "one", "two", "three", "four", "five", "six", "seven", "eight", "nine"
    });
    Draw(DrawPolyStub, DrawTextStub);
    assert(g_polyCalls >= 1);
    assert(g_textCalls >= 11);

    // The original menu reports a touch on DOWN through 0DF4; it does not
    // require a second synthetic tap event on UP.
    Touch(2, 0, 500, 330, 1000.0f, 1000.0f); // second row
    assert(GetTouchedItemIndex(500) == 1);
    SetActiveItemIndex(8);
    assert(GetActiveItemIndex() == 8);

    // Original triangular page arrows wrap through eight-item pages.
    CreateCustom("PAGED", "CLOSE", {
        "0","1","2","3","4","5","6","7","8","9","10","11"
    });
    Draw(DrawPolyStub, DrawTextStub);
    Touch(2, 0, 705, 500, 1000.0f, 1000.0f);
    assert(GetActiveItemIndex() == 8);

    // Touch-point timing and slide helpers back 00E1/80E1 and 0DE0/0DE1.
    Close();
    Touch(2, 1, 500, 500, 1000.0f, 1000.0f); // point 5
    assert(PointTouched(5));
    assert(PointTouchedTimed(5, 0));
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    Touch(1, 1, 500, 850, 1000.0f, 1000.0f); // point 6
    assert(PointSlideDone(5, 6, 0, 1000));

    MenuButtonEvent(true);
    assert(MenuButtonState());
    assert(MenuButtonPressedTimed(0));
    MenuButtonEvent(false);
    assert(!MenuButtonState());

    return 0;
}
