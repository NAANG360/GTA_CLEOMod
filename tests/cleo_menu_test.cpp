#include "cleo_menu.hpp"

#include <cassert>
#include <cstdint>
#include <vector>

using namespace cleomenu;

static int g_rectCalls = 0;
static int g_textCalls = 0;

static void DrawRectStub(float, float, float, float, const Colour&) { ++g_rectCalls; }
static void DrawTextStub(float, float, const char*, float, const Colour&) { ++g_textCalls; }

int main() {
    std::vector<Item> builtin{
        {"first", 17}, {"second", 18}, {"third", 19}, {"fourth", 20},
        {"fifth", 21}, {"sixth", 22}, {"seventh", 23}, {"eighth", 24},
        {"ninth", 25}, {"tenth", 26}
    };
    SetBuiltinItems(builtin);

    // Standard CLEO gesture: start around top-center and swipe down through center.
    Touch(2, 0, 500, 80, 1000.0f, 1000.0f);
    Touch(1, 0, 500, 500, 1000.0f, 1000.0f);
    assert(IsBuiltinOpen());
    Draw(1000.0f, 1000.0f, DrawRectStub, DrawTextStub);
    assert(g_rectCalls >= 2);
    assert(g_textCalls >= 9);

    // A completed tap on a row returns the associated .csi file index.
    Touch(2, 0, 500, 220, 1000.0f, 1000.0f);
    Touch(1, 0, 500, 220, 1000.0f, 1000.0f);
    assert(TakePendingBuiltinScript() == 17);
    assert(!IsOpen());

    // Script-created menus expose the standard touched-item / active-index contract.
    CreateCustom("TEST MENU", "CLOSE", {"one", "two", "three", "four", "five", "six", "seven", "eight", "nine"});
    Draw(1000.0f, 1000.0f, DrawRectStub, DrawTextStub);
    Touch(2, 0, 500, 290, 1000.0f, 1000.0f);
    Touch(1, 0, 500, 290, 1000.0f, 1000.0f);
    assert(GetTouchedItemIndex(500) == 1);
    SetActiveItemIndex(8);
    assert(GetActiveItemIndex() == 8);

    // Page arrows wrap through the same eight-entry pages as the Android CLEO menu.
    CreateCustom("PAGED", "CLOSE", {
        "0","1","2","3","4","5","6","7","8","9","10","11"
    });
    Draw(1000.0f, 1000.0f, DrawRectStub, DrawTextStub);
    Touch(2, 0, 710, 500, 1000.0f, 1000.0f);
    Touch(1, 0, 710, 500, 1000.0f, 1000.0f);
    assert(GetActiveItemIndex() == 8);

    // Touch-point and slide helpers power CLEO's 00E1/80E1 and 0DE0/0DE1 opcodes.
    Close();
    Touch(2, 1, 500, 500, 1000.0f, 1000.0f); // point 5
    assert(PointTouched(5));
    assert(PointTouchedTimed(5, 0));
    Touch(1, 1, 850, 500, 1000.0f, 1000.0f); // point 6
    assert(PointSlideDone(5, 6, 0, 1000));

    // Android's Back/Menu key event is exposed through the standard CLEO menu-button opcodes.
    MenuButtonEvent(true);
    assert(MenuButtonState());
    assert(MenuButtonPressedTimed(0));
    MenuButtonEvent(false);
    assert(!MenuButtonState());

    return 0;
}
