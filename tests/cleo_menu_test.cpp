#include "cleo_menu.hpp"
#include "mission_skip.hpp"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace cleomenu;

static int g_polyCalls = 0;
static int g_textCalls = 0;
static std::string g_lastText;

static void DrawPolyStub(float, float, float, float, float, float, float, float, const Colour&) {
    ++g_polyCalls;
}
static void DrawTextStub(const char* text, float, float, Align, float, float, const Colour&, Style) {
    ++g_textCalls;
    g_lastText = text ? text : "";
}

static void AppendU16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

static void AppendI32(std::vector<uint8_t>& buf, int32_t v) {
    uint8_t bytes[4];
    std::memcpy(bytes, &v, 4);
    buf.insert(buf.end(), bytes, bytes + 4);
}

static void AppendShortStr8(std::vector<uint8_t>& buf, const char* s) {
    buf.push_back(0x09);
    uint8_t raw[8] = {};
    const size_t len = std::min<size_t>(8, std::strlen(s));
    std::memcpy(raw, s, len);
    buf.insert(buf.end(), raw, raw + 8);
}

static void TestMissionPassScanner() {
    // Build a realistic GTA SA mission bytecode layout:
    //   0050: gosub @START
    //   ...
    //   0002: jump @PASSED  (negative mission-relative offset)
    //   :FAILED
    //   00BA: PRINT_BIG 'M_FAIL' 5000 1
    //   0051: return
    //   :PASSED
    //   0008: global += 1   (storyline progression before M_PASS)
    //   01E3: PRINT_WITH_NUMBER_BIG 'M_PASS' 500 5000 1
    //   0394: PLAY_MISSION_PASSED_TUNE 1
    //   0318: SET_LATEST_MISSION_PASSED 'SMOKE_3'
    //   0051: return
    std::vector<uint8_t> mission;
    // Dummy header + jump placeholder to :PASSED
    AppendU16(mission, 0x0050);
    mission.push_back(0x01);
    AppendI32(mission, -16);
    const size_t jumpPatchPos = mission.size() + 3;
    AppendU16(mission, 0x0002);
    mission.push_back(0x01);
    AppendI32(mission, 0); // patched once :PASSED offset is known

    // :FAILED block right before :PASSED
    AppendU16(mission, 0x00BA);
    AppendShortStr8(mission, "M_FAIL");
    mission.push_back(0x05);
    AppendU16(mission, 5000);
    mission.push_back(0x04);
    mission.push_back(1);
    AppendU16(mission, 0x0051); // return

    // :PASSED label
    const size_t passedLabelOffset = mission.size();
    const int32_t relOffset = -static_cast<int32_t>(passedLabelOffset);
    std::memcpy(mission.data() + jumpPatchPos, &relOffset, sizeof(relOffset));

    // Storyline global increment at the very top of :PASSED
    AppendU16(mission, 0x0008);
    mission.push_back(0x02);
    AppendU16(mission, 0x0420);
    mission.push_back(0x04);
    mission.push_back(1);

    // 01E3: M_PASS
    AppendU16(mission, 0x01E3);
    AppendShortStr8(mission, "M_PASS");
    mission.push_back(0x05);
    AppendU16(mission, 500);
    mission.push_back(0x05);
    AppendU16(mission, 5000);
    mission.push_back(0x04);
    mission.push_back(1);

    // 0394: PLAY_MISSION_PASSED_TUNE 1
    AppendU16(mission, 0x0394);
    mission.push_back(0x04);
    mission.push_back(1);

    // 0318: SET_LATEST_MISSION_PASSED 'SMOKE_3'
    const size_t anchor0318 = mission.size();
    AppendU16(mission, 0x0318);
    AppendShortStr8(mission, "SMOKE_3");

    // 0051: return
    AppendU16(mission, 0x0051);

    const missionskip::PassBlockMatch match =
        missionskip::FindMissionPassedEntry(mission.data(), mission.size());
    assert(match.found);
    assert(match.anchorKind == missionskip::AnchorKind::SetLatestMissionPassed);
    assert(match.anchorOffset == anchor0318);
    assert(match.entryOffset == passedLabelOffset);
    assert(match.usedLabelTarget);
    assert(match.missionGxtKey == "SMOKE_3");

    // Fallback test: side mission without 0318, using 00BA 'M_PASSD' + 0394 + 0051.
    std::vector<uint8_t> sideMission;
    AppendU16(sideMission, 0x0001);
    sideMission.push_back(0x04);
    sideMission.push_back(0);
    const size_t sideEntry = sideMission.size();
    AppendU16(sideMission, 0x00BA);
    AppendShortStr8(sideMission, "M_PASSD");
    sideMission.push_back(0x05);
    AppendU16(sideMission, 5000);
    sideMission.push_back(0x04);
    sideMission.push_back(1);
    AppendU16(sideMission, 0x0394);
    sideMission.push_back(0x04);
    sideMission.push_back(2);
    AppendU16(sideMission, 0x0051);

    const missionskip::PassBlockMatch sideMatch =
        missionskip::FindMissionPassedEntry(sideMission.data(), sideMission.size());
    assert(sideMatch.found);
    assert(sideMatch.anchorKind == missionskip::AnchorKind::PlayMissionPassedTune);
    assert(sideMatch.entryOffset == sideEntry);

    // Negative test: random/non-mission buffer must be rejected safely.
    std::vector<uint8_t> garbage(512, 0xAA);
    const missionskip::PassBlockMatch none =
        missionskip::FindMissionPassedEntry(garbage.data(), garbage.size());
    assert(!none.found);
}

int main() {
    // The original CLEO Android menu opens on the center-top -> center-bottom
    // 3x3 touch-grid slide used by its embedded sa_menu_script.
    Touch(2, 0, 500, 100, 1000.0f, 1000.0f); // point 4
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    Touch(1, 0, 500, 800, 1000.0f, 1000.0f); // point 6
    assert(PointSlideDone(4, 6, 0, 1500));

    // 0DF2 creates the script-driven menu; drawing preserves its original
    // panel geometry, labels, close target and 8-row page layout.
    CreateCustom("CLEO MENU", "CLOSE", {
        "SKIP MISSION", "one", "two", "three", "four", "five", "six", "seven", "eight"
    });
    Draw(DrawPolyStub, DrawTextStub);
    assert(g_polyCalls >= 1);
    assert(g_textCalls >= 11);

    // Tapping row 0 selects SKIP MISSION immediately on DOWN.
    Touch(2, 0, 500, 240, 1000.0f, 1000.0f);
    assert(GetTouchedItemIndex(500) == 0);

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

    // Status toast renders when the menu is closed.
    Close();
    ShowStatusMessage("NO ACTIVE MISSION", 2000);
    g_lastText.clear();
    Draw(DrawPolyStub, DrawTextStub);
    assert(g_lastText == "NO ACTIVE MISSION");
    ShowStatusMessage("", 0);

    // Touch-point timing and slide helpers back 00E1/80E1 and 0DE0/0DE1.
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

    TestMissionPassScanner();
    return 0;
}
