// Original CLEO Android 2.0.1 menu UI and touch semantics, ported to ARM64 AML.
// Source: cleolibrary/CLEO-ANDROID (BSD-3-Clause); see third_party/CLEO-ANDROID-LICENSE.
#include "cleo_menu.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <time.h>

namespace cleomenu {
namespace {

constexpr uint32_t kTouchExistMs = 150;
constexpr int kItemsPerPage = 8;
constexpr int kMaxTouchPointers = 2;
constexpr int kTouchNone = 0;
constexpr int kTouchUp = 1;
constexpr int kTouchDown = 2;
constexpr int kTouchHold = 3;
constexpr int kTouchMax = 4;

uint64_t NowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL +
           static_cast<uint64_t>(ts.tv_nsec / 1000000ULL);
}

struct TouchPointState { uint32_t point = 0; uint64_t time = 0; };
TouchPointState g_touchState[kMaxTouchPointers][kTouchMax]{};
uint64_t g_touchPoints[10]{};
bool g_menuButtonState = false;
uint64_t g_menuButtonEventTime = 0;

std::string g_menuName;
std::string g_menuCloseName;
std::vector<std::string> g_menuItems;
int32_t g_menuActivePage = -1;
int32_t g_menuActiveItem = -1;
int32_t g_menuPageCount = 0;
int32_t g_menuSelectedItem = -1;
uint64_t g_menuSelectedItemTime = 0;
int32_t g_menuArrowLeftHighlightFrames = 0;
int32_t g_menuArrowRightHighlightFrames = 0;
int32_t g_menuItemHighlightFrames = 0;
constexpr int32_t kHighlightFrames = 3;

float g_menuClosePoints[4]{};
float g_menuArrowLeftPoints[8]{};
float g_menuArrowRightPoints[8]{};
float g_menuItemPoints[kItemsPerPage * 4]{};
uint32_t g_menuItemPointsCurrent = 0;

uint8_t g_menuArrowColor[4] = {55, 127, 175, 100};
uint8_t g_menuArrowSelectedAlpha = 180;
uint8_t g_menuSelectedItemFontColor[4] = {40, 235, 24, 255};

uint64_t g_arrowDrawUntilTime = 0;
uint32_t g_arrowFrames = 0;
bool g_arrowShownOnce = false;
std::string g_statusMessage;
uint64_t g_statusDrawUntilTime = 0;

bool InsideRect(float x, float y, float x1, float y1, float x2, float y2) {
    return x >= x1 && y >= y1 && x <= x2 && y <= y2;
}

bool ApproxInsidePoly(float x, float y,
                      float x1, float y1, float x2, float y2,
                      float x3, float y3, float x4, float y4) {
    const float cx = (x1 + x2 + x3 + x4) / 4.0f;
    const float cy = (y1 + y2 + y3 + y4) / 4.0f;
    float radius = std::sqrt((x1 - cx) * (x1 - cx) + (y1 - cy) * (y1 - cy));
    radius += radius / 2.0f;
    const float distance = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
    return distance < radius;
}

uint32_t PointForPercent(uint32_t x, uint32_t y) {
    if (x < 33) {
        if (y < 33) return 1;
        if (y <= 66) return 2;
        return 3;
    }
    if (x <= 66) {
        if (y < 33) return 4;
        if (y <= 66) return 5;
        return 6;
    }
    if (y < 33) return 7;
    if (y <= 66) return 8;
    return 9;
}

void HandleMenuTouch(float x, float y) {
    if (g_menuActivePage == -1) return;

    for (int32_t i = 0; i < static_cast<int32_t>(g_menuItemPointsCurrent); ++i) {
        if (InsideRect(x, y,
                       g_menuItemPoints[i * 4], g_menuItemPoints[i * 4 + 1],
                       g_menuItemPoints[i * 4 + 2], g_menuItemPoints[i * 4 + 3])) {
            g_menuSelectedItem = g_menuActivePage * kItemsPerPage + i;
            g_menuSelectedItemTime = NowMs();
            g_menuItemHighlightFrames = kHighlightFrames;
            return;
        }
    }

    if (InsideRect(x, y, g_menuClosePoints[0], g_menuClosePoints[1],
                   g_menuClosePoints[2], g_menuClosePoints[3])) {
        g_menuSelectedItem = -2;
        g_menuSelectedItemTime = NowMs();
        return;
    }

    if (g_menuPageCount > 1) {
        if (ApproxInsidePoly(x, y,
                g_menuArrowLeftPoints[0], g_menuArrowLeftPoints[1],
                g_menuArrowLeftPoints[2], g_menuArrowLeftPoints[3],
                g_menuArrowLeftPoints[4], g_menuArrowLeftPoints[5],
                g_menuArrowLeftPoints[6], g_menuArrowLeftPoints[7])) {
            if (g_menuActivePage-- == 0) g_menuActivePage = g_menuPageCount - 1;
            g_menuActiveItem = g_menuActivePage * kItemsPerPage;
            g_menuArrowLeftHighlightFrames = kHighlightFrames;
            return;
        }
        if (ApproxInsidePoly(x, y,
                g_menuArrowRightPoints[0], g_menuArrowRightPoints[1],
                g_menuArrowRightPoints[2], g_menuArrowRightPoints[3],
                g_menuArrowRightPoints[4], g_menuArrowRightPoints[5],
                g_menuArrowRightPoints[6], g_menuArrowRightPoints[7])) {
            if (g_menuActivePage++ == g_menuPageCount - 1) g_menuActivePage = 0;
            g_menuActiveItem = g_menuActivePage * kItemsPerPage;
            g_menuArrowRightHighlightFrames = kHighlightFrames;
            return;
        }
    }
}

void DrawArrow(float length, DrawPoly poly, DrawText text) {
    uint8_t arrowColor[4] = {255, 10, 10, 190};
    const float width = 0.08f;
    const float top = 0.15f;
    const float left = 0.5f - width / 2.0f;
    const float h = length / 1.75f;
    const Colour red{255, 10, 10, 190};
    const Colour white{252, 250, 250, 255};
    poly(left, top, left + width, top, left, top + h, left + width, top + h, red);
    const float extent = 0.027f, arrowWidth = 0.12f;
    poly(left - extent, top + h, left + width + extent, top + h,
         0.5f, top + h + arrowWidth, 0.5f, top + h + arrowWidth, red);
    text("OPEN CLEO MENU", 0.5f, top - 0.05f, Align::Center,
         0.65f, 1.5f, white, Style::Classic);
    (void)arrowColor;
}

void DrawMenu(DrawPoly poly, DrawText text) {
    const float width = 0.3f, height = 0.8f, topStart = 0.12f;
    const float left = 0.5f - width / 2.0f;
    const Colour panel{55, 127, 175, 150};
    const Colour white{252, 250, 250, 255};

    poly(left, topStart, left + width, topStart,
         left, topStart + height, left + width, topStart + height, panel);

    text(g_menuName.c_str(), 0.5f, topStart - 0.03f, Align::Center,
         0.8f, 1.8f, white, Style::Classic);

    g_menuClosePoints[0] = 0.2f;
    g_menuClosePoints[1] = 0.87f;
    g_menuClosePoints[2] = g_menuClosePoints[0] + 0.1f;
    g_menuClosePoints[3] = g_menuClosePoints[1] + 0.1f;
    text(g_menuCloseName.c_str(), g_menuClosePoints[0], g_menuClosePoints[1],
         Align::Left, 0.6f, 1.6f, white, Style::Classic);

    if (g_menuPageCount > 1) {
        char page[32];
        std::snprintf(page, sizeof(page), "%d of %d", g_menuActivePage + 1, g_menuPageCount);
        text(page, 0.61f, topStart + 0.04f, Align::Center,
             0.4f, 0.8f, white, Style::Simple);
    }

    if (g_menuActivePage < 0 || g_menuActivePage > g_menuPageCount - 1)
        g_menuActivePage = 0;

    const int32_t first = g_menuActivePage * kItemsPerPage;
    const int32_t itemCount = static_cast<int32_t>(g_menuItems.size());
    const int32_t visible = std::max(0, std::min(kItemsPerPage, itemCount - first));
    float y = 0.2f;
    g_menuItemPointsCurrent = static_cast<uint32_t>(visible);

    for (int32_t i = 0; i < visible; ++i) {
        uint8_t fontColor[4] = {252, 250, 250, 255};
        if (g_menuSelectedItem == first + i && g_menuItemHighlightFrames > 0) {
            std::memcpy(fontColor, g_menuSelectedItemFontColor, sizeof(fontColor));
            --g_menuItemHighlightFrames;
        }
        const Colour color{fontColor[0], fontColor[1], fontColor[2], fontColor[3]};
        text(g_menuItems[static_cast<size_t>(first + i)].c_str(), 0.5f, y,
             Align::Center, 0.5f, 1.5f, color, Style::Simple);
        y += 0.01f;
        g_menuItemPoints[i * 4] = 0.5f - width / 2.5f;
        g_menuItemPoints[i * 4 + 1] = y;
        y += 0.07f;
        g_menuItemPoints[i * 4 + 2] = 0.5f + width / 2.5f;
        g_menuItemPoints[i * 4 + 3] = y;
        y += 0.01f;
    }
    for (int32_t i = visible; i < kItemsPerPage; ++i)
        std::memset(&g_menuItemPoints[i * 4], 0, sizeof(float) * 4);

    if (g_menuPageCount > 1) {
        const float arrowWidth = 0.08f, arrowHeight = 0.2f, extent = 0.015f;
        const float right = left + width;

        uint8_t leftColor[4];
        std::memcpy(leftColor, g_menuArrowColor, sizeof(leftColor));
        if (g_menuArrowLeftHighlightFrames > 0) {
            leftColor[3] = g_menuArrowSelectedAlpha;
            --g_menuArrowLeftHighlightFrames;
        }
        const Colour leftColour{leftColor[0], leftColor[1], leftColor[2], leftColor[3]};
        g_menuArrowLeftPoints[0] = left - arrowWidth - extent;
        g_menuArrowLeftPoints[1] = 0.5f;
        g_menuArrowLeftPoints[2] = left - extent;
        g_menuArrowLeftPoints[3] = 0.5f - arrowHeight / 2.0f;
        g_menuArrowLeftPoints[4] = left - extent;
        g_menuArrowLeftPoints[5] = 0.5f + arrowHeight / 2.0f;
        g_menuArrowLeftPoints[6] = left - arrowWidth - extent;
        g_menuArrowLeftPoints[7] = 0.5f;
        poly(g_menuArrowLeftPoints[0], g_menuArrowLeftPoints[1],
             g_menuArrowLeftPoints[2], g_menuArrowLeftPoints[3],
             g_menuArrowLeftPoints[6], g_menuArrowLeftPoints[7],
             g_menuArrowLeftPoints[4], g_menuArrowLeftPoints[5], leftColour);

        uint8_t rightColor[4];
        std::memcpy(rightColor, g_menuArrowColor, sizeof(rightColor));
        if (g_menuArrowRightHighlightFrames > 0) {
            rightColor[3] = g_menuArrowSelectedAlpha;
            --g_menuArrowRightHighlightFrames;
        }
        const Colour rightColour{rightColor[0], rightColor[1], rightColor[2], rightColor[3]};
        g_menuArrowRightPoints[0] = right + arrowWidth + extent;
        g_menuArrowRightPoints[1] = 0.5f;
        g_menuArrowRightPoints[2] = right + extent;
        g_menuArrowRightPoints[3] = 0.5f - arrowHeight / 2.0f;
        g_menuArrowRightPoints[4] = right + extent;
        g_menuArrowRightPoints[5] = 0.5f + arrowHeight / 2.0f;
        g_menuArrowRightPoints[6] = right + arrowWidth + extent;
        g_menuArrowRightPoints[7] = 0.5f;
        poly(g_menuArrowRightPoints[0], g_menuArrowRightPoints[1],
             g_menuArrowRightPoints[2], g_menuArrowRightPoints[3],
             g_menuArrowRightPoints[6], g_menuArrowRightPoints[7],
             g_menuArrowRightPoints[4], g_menuArrowRightPoints[5], rightColour);
    }
}

} // namespace

void CreateCustom(const std::string& title, const std::string& closeLabel,
                  const std::vector<std::string>& items) {
    g_menuName = title;
    g_menuCloseName = closeLabel;
    g_menuItems = items;
    g_menuActivePage = 0;
    g_menuActiveItem = 0;
    g_menuSelectedItem = -1;
    g_menuSelectedItemTime = 0;
    g_menuArrowLeftHighlightFrames = 0;
    g_menuArrowRightHighlightFrames = 0;
    g_menuItemHighlightFrames = 0;
    g_menuPageCount = static_cast<int32_t>(g_menuItems.size() / kItemsPerPage);
    if (g_menuItems.size() % kItemsPerPage) ++g_menuPageCount;
    g_menuItemPointsCurrent = 0;
}

void Close() {
    g_menuActivePage = -1;
    g_menuActiveItem = -1;
    g_menuSelectedItem = -1;
    g_menuSelectedItemTime = 0;
    g_menuPageCount = 0;
    g_menuItemPointsCurrent = 0;
}

bool IsOpen() { return g_menuActivePage != -1; }

void ShowOpenArrow() {
    if (g_arrowShownOnce) return;
    g_arrowShownOnce = true;
    g_arrowDrawUntilTime = NowMs() + 7000;
    g_arrowFrames = 0;
}

void HideOpenArrow() {
    g_arrowDrawUntilTime = 0;
    g_arrowFrames = 0;
}

void ShowStatusMessage(const std::string& message, uint32_t durationMs) {
    g_statusMessage = message;
    g_statusDrawUntilTime = message.empty() ? 0 : (NowMs() + durationMs);
}

void Draw(DrawPoly drawPoly, DrawText drawText) {
    if (!drawPoly || !drawText) return;
    const uint64_t now = NowMs();
    if (now < g_arrowDrawUntilTime || g_arrowFrames > 0) {
        const uint32_t maxFrames = 40, freezeFrames = 20;
        DrawArrow(g_arrowFrames < maxFrames
                      ? static_cast<float>(g_arrowFrames) / static_cast<float>(maxFrames)
                      : 1.0f,
                  drawPoly, drawText);
        if (g_arrowFrames++ == maxFrames + freezeFrames) g_arrowFrames = 0;
    }
    if (g_menuActivePage != -1) {
        DrawMenu(drawPoly, drawText);
    } else if (!g_statusMessage.empty() && now < g_statusDrawUntilTime) {
        const Colour bg{20, 48, 72, 185};
        const Colour fg{252, 250, 250, 255};
        drawPoly(0.24f, 0.06f, 0.76f, 0.06f, 0.24f, 0.145f, 0.76f, 0.145f, bg);
        drawText(g_statusMessage.c_str(), 0.5f, 0.082f, Align::Center,
                 0.52f, 1.35f, fg, Style::Simple);
    }
}

void Touch(int type, int fingerId, int x, int y, float screenWidth, float screenHeight) {
    if (screenWidth <= 0.0f || screenHeight <= 0.0f) return;
    const uint32_t px = static_cast<uint32_t>(std::max(0.0f, std::min(100.0f, x / screenWidth * 100.0f)));
    const uint32_t py = static_cast<uint32_t>(std::max(0.0f, std::min(100.0f, y / screenHeight * 100.0f)));
    const uint32_t point = PointForPercent(px, py);
    const uint64_t now = NowMs();
    g_touchPoints[point] = now;

    if (fingerId >= 0 && fingerId < kMaxTouchPointers && type >= kTouchNone && type < kTouchMax) {
        g_touchState[fingerId][type].point = point;
        g_touchState[fingerId][type].time = now;
    }

    if (type == kTouchDown) HandleMenuTouch(px / 100.0f, py / 100.0f);

}

int GetTouchedItemIndex(uint32_t maxAgeMs) {
    if (g_menuSelectedItemTime != 0 && NowMs() < g_menuSelectedItemTime + maxAgeMs) {
        g_menuSelectedItemTime = 0;
        return g_menuSelectedItem;
    }
    return -1;
}

void SetActiveItemIndex(int index) {
    if (index >= 0 && index < static_cast<int>(g_menuItems.size())) {
        g_menuActiveItem = index;
        g_menuActivePage = g_menuActiveItem / kItemsPerPage;
    }
}

int GetActiveItemIndex() { return g_menuActiveItem; }

bool PointTouched(uint32_t point) {
    return point < 10 && g_touchPoints[point] + kTouchExistMs > NowMs();
}

bool PointTouchedTimed(uint32_t point, uint32_t minTimeMs) {
    if (point >= 10) return false;
    const uint64_t now = NowMs();
    for (int32_t i = 0; i < kMaxTouchPointers; ++i) {
        const TouchPointState& down = g_touchState[i][kTouchDown];
        const TouchPointState& up = g_touchState[i][kTouchUp];
        if (down.point == point && up.time < down.time && down.time + minTimeMs <= now)
            return true;
    }
    return false;
}

bool PointSlideDone(uint32_t from, uint32_t to, uint32_t minTimeMs, uint32_t maxTimeMs) {
    if (from >= 10 || to >= 10) return false;
    const uint64_t now = NowMs();
    for (int32_t i = 0; i < kMaxTouchPointers; ++i) {
        const TouchPointState& down = g_touchState[i][kTouchDown];
        const TouchPointState& up = g_touchState[i][kTouchUp];
        if (down.point == from && up.point == to && up.time > down.time &&
            up.time + kTouchExistMs > now) {
            const uint64_t duration = up.time - down.time;
            if (duration >= minTimeMs && duration <= maxTimeMs) return true;
        }
    }
    return false;
}

void MenuButtonEvent(bool pressed) {
    g_menuButtonEventTime = NowMs();
    g_menuButtonState = pressed;
}

bool MenuButtonState() { return g_menuButtonState; }

bool MenuButtonPressedTimed(uint32_t minTimeMs) {
    return g_menuButtonState && g_menuButtonEventTime + minTimeMs <= NowMs();
}

} // namespace cleomenu
