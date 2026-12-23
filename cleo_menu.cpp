#include "cleo_menu.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <time.h>

namespace cleomenu {
namespace {

constexpr int kItemsPerPage = 8;
constexpr int kMaxFingers = 16;
constexpr uint64_t kTouchLifetimeMs = 150;

uint64_t NowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec / 1000000ULL);
}

struct Rect {
    float left = 0, top = 0, right = 0, bottom = 0;
    bool Contains(float x, float y) const {
        return x >= left && x <= right && y >= top && y <= bottom;
    }
};

struct Finger {
    bool down = false;
    float startX = 0, startY = 0;
    float x = 0, y = 0;
    uint64_t downAt = 0, upAt = 0;
    uint8_t downPoint = 0, upPoint = 0;
};

std::vector<Item> g_builtinItems;
std::vector<Item> g_menuItems;
std::string g_title = "CLEO MENU";
std::string g_closeLabel = "CLOSE";
bool g_open = false;
bool g_builtin = false;
int g_page = 0;
int g_activeItem = -1;
int g_touchedItem = -1;
uint64_t g_touchedAt = 0;
int g_pendingScript = -1;
int g_candidate = -1;
int g_candidateFinger = -1;

Rect g_itemRects[kItemsPerPage];
Rect g_leftArrowRect, g_rightArrowRect, g_closeRect;
int g_visibleRows = 0;
uint64_t g_pointTimes[10]{};
Finger g_fingers[kMaxFingers]{};
bool g_arrowEnabled = true;
bool g_arrowOneShotConsumed = false;
uint64_t g_arrowUntil = 0;
uint32_t g_arrowFrame = 0;
bool g_menuButtonDown = false;
uint64_t g_menuButtonEventAt = 0;

int PageCount() {
    const int count = static_cast<int>(g_menuItems.size());
    return std::max(1, (count + kItemsPerPage - 1) / kItemsPerPage);
}

uint8_t PointFor(float x, float y) {
    int col = (x < 1.0f / 3.0f) ? 0 : (x < 2.0f / 3.0f ? 1 : 2);
    int row = (y < 1.0f / 3.0f) ? 0 : (y < 2.0f / 3.0f ? 1 : 2);
    return static_cast<uint8_t>(row * 3 + col + 1);
}

void SetTouched(int index) {
    g_touchedItem = index;
    g_touchedAt = NowMs();
    if (index >= 0) g_activeItem = index;
}

void ChangePage(int delta) {
    const int pages = PageCount();
    if (pages <= 1) return;
    g_page = (g_page + delta + pages) % pages;
    g_activeItem = g_page * kItemsPerPage;
}

bool IsCentral(float x) {
    return x >= 0.34f && x <= 0.66f;
}

void DrawArrow(float h, DrawRect rect, DrawText text) {
    if (!rect || !text) return;
    const float top = 0.145f;
    const float width = 0.055f;
    const float grow = std::min(1.0f, static_cast<float>(g_arrowFrame) / 40.0f);
    const float bodyBottom = top + (0.075f * grow);
    const Colour red{255, 10, 10, 190};
    const Colour white{252, 250, 250, 255};
    rect(0.5f - width / 2, top, 0.5f + width / 2, bodyBottom, red);
    text(0.5f, 0.105f, "OPEN CLEO MENU", 1.1f, white);
    text(0.5f, bodyBottom + 0.005f, "v", 1.5f, red);
    (void)h;
}

} // namespace

void SetBuiltinItems(const std::vector<Item>& items) {
    g_builtinItems = items;
}

void OpenBuiltin() {
    g_menuItems = g_builtinItems;
    g_title = "CLEO MENU";
    g_closeLabel = "CLOSE";
    if (g_menuItems.empty()) g_menuItems.push_back(Item{"NO SCRIPTS FOUND", -1});
    g_builtin = true;
    g_open = true;
    g_page = 0;
    g_activeItem = 0;
    g_touchedItem = -1;
    g_touchedAt = 0;
    g_candidate = -1;
    g_candidateFinger = -1;
}

void Close() {
    g_open = false;
    g_builtin = false;
    g_page = 0;
    g_activeItem = -1;
    g_touchedItem = -1;
    g_touchedAt = 0;
    g_candidate = -1;
    g_candidateFinger = -1;
}

bool IsOpen() { return g_open; }
bool IsBuiltinOpen() { return g_open && g_builtin; }

void CreateCustom(const std::string& title, const std::string& closeLabel, const std::vector<std::string>& items) {
    g_menuItems.clear();
    g_menuItems.reserve(items.size());
    for (const auto& label : items) g_menuItems.push_back(Item{label, -1});
    g_title = title;
    g_closeLabel = closeLabel;
    g_builtin = false;
    g_open = true;
    g_page = 0;
    g_activeItem = items.empty() ? -1 : 0;
    g_touchedItem = -1;
    g_touchedAt = 0;
    g_candidate = -1;
    g_candidateFinger = -1;
}

void ShowOpenArrow() {
    g_arrowEnabled = true;
    g_arrowUntil = NowMs() + 7000;
    g_arrowFrame = 0;
    g_arrowOneShotConsumed = true;
}

void HideOpenArrow() {
    g_arrowEnabled = false;
    g_arrowUntil = 0;
    g_arrowFrame = 0;
}

void Draw(float screenWidth, float screenHeight, DrawRect drawRect, DrawText drawText) {
    if (!drawRect || !drawText || screenWidth <= 0 || screenHeight <= 0) return;
    const uint64_t now = NowMs();
    if (g_arrowEnabled && (now < g_arrowUntil || g_arrowFrame > 0)) {
        DrawArrow(screenHeight, drawRect, drawText);
        if (g_arrowFrame < 60) ++g_arrowFrame;
        else g_arrowFrame = 0;
    }
    if (!g_open) return;

    const float left = 0.35f, right = 0.65f, top = 0.12f, height = 0.80f;
    const Colour panel{55, 127, 175, 150};
    const Colour white{252, 250, 250, 255};
    const Colour selected{225, 216, 161, 255};
    const Colour arrow{55, 127, 175, 180};
    const Colour black{0, 0, 0, 150};

    drawRect(left, top, right, top + height, panel);
    drawRect(left, top, right, top + 0.065f, black);
    drawText(0.5f, top - 0.028f, g_title.c_str(), 1.55f, white);
    g_closeRect = Rect{0.20f, 0.865f, 0.31f, 0.965f};
    drawText(0.205f, 0.88f, g_closeLabel.c_str(), 1.15f, white);

    const int pages = PageCount();
    if (pages > 1) {
        char pageText[32];
        std::snprintf(pageText, sizeof(pageText), "%d of %d", g_page + 1, pages);
        drawText(0.61f, top + 0.025f, pageText, 0.85f, white);
        g_leftArrowRect = Rect{0.245f, 0.40f, 0.34f, 0.60f};
        g_rightArrowRect = Rect{0.66f, 0.40f, 0.755f, 0.60f};
        drawText(0.29f, 0.465f, "<", 2.0f, arrow);
        drawText(0.71f, 0.465f, ">", 2.0f, arrow);
    } else {
        g_leftArrowRect = Rect{};
        g_rightArrowRect = Rect{};
    }

    const int first = g_page * kItemsPerPage;
    const int count = static_cast<int>(g_menuItems.size());
    g_visibleRows = std::max(0, std::min(kItemsPerPage, count - first));
    float y = 0.205f;
    for (int row = 0; row < kItemsPerPage; ++row) {
        if (row >= g_visibleRows) {
            g_itemRects[row] = Rect{};
            continue;
        }
        const int index = first + row;
        g_itemRects[row] = Rect{0.385f, y - 0.012f, 0.615f, y + 0.060f};
        if (index == g_activeItem || index == g_touchedItem) {
            drawRect(0.365f, y - 0.014f, 0.635f, y + 0.060f, black);
        }
        const std::string& label = g_menuItems[static_cast<size_t>(index)].label;
        drawText(0.5f, y, label.c_str(), 1.0f, (index == g_activeItem || index == g_touchedItem) ? selected : white);
        y += 0.082f;
    }
}

void Touch(int type, int fingerId, int x, int y, float screenWidth, float screenHeight) {
    if (fingerId < 0 || fingerId >= kMaxFingers || screenWidth <= 0 || screenHeight <= 0) return;
    Finger& finger = g_fingers[fingerId];
    const float nx = std::max(0.0f, std::min(1.0f, static_cast<float>(x) / screenWidth));
    const float ny = std::max(0.0f, std::min(1.0f, static_cast<float>(y) / screenHeight));
    const uint64_t now = NowMs();
    const uint8_t point = PointFor(nx, ny);

    if (type == 2) { // DOWN
        finger.down = true;
        finger.startX = nx;
        finger.startY = ny;
        finger.x = nx;
        finger.y = ny;
        finger.downAt = now;
        finger.downPoint = point;
        finger.upAt = 0;
        g_pointTimes[point] = now;
        g_candidate = -1;
        g_candidateFinger = fingerId;

        if (!g_open) return;
        if (g_closeRect.Contains(nx, ny)) {
            SetTouched(-2);
            g_candidate = -2;
            return;
        }
        if (PageCount() > 1 && g_leftArrowRect.Contains(nx, ny)) {
            ChangePage(-1);
            return;
        }
        if (PageCount() > 1 && g_rightArrowRect.Contains(nx, ny)) {
            ChangePage(1);
            return;
        }
        for (int row = 0; row < g_visibleRows; ++row) {
            if (g_itemRects[row].Contains(nx, ny)) {
                const int index = g_page * kItemsPerPage + row;
                SetTouched(index);
                g_candidate = index;
                return;
            }
        }
        if (g_builtin) Close();
    } else if (type == 3) { // HOLD
        finger.x = nx;
        finger.y = ny;
        g_pointTimes[point] = now;
    } else if (type == 1) { // UP
        finger.x = nx;
        finger.y = ny;
        finger.upPoint = point;
        finger.upAt = now;
        finger.down = false;
        g_pointTimes[point] = now;

        const uint64_t elapsed = now >= finger.downAt ? now - finger.downAt : 0;
        if (!g_open && IsCentral(finger.startX) && IsCentral(nx) &&
            finger.startY < 0.20f && ny > 0.34f && elapsed < 1600) {
            OpenBuiltin();
        } else if (g_open && g_builtin && g_candidateFinger == fingerId && g_candidate >= 0) {
            // Start only on a completed tap; dragging across the list must not invoke scripts.
            if (g_candidate < static_cast<int>(g_menuItems.size())) {
                const int row = g_candidate - g_page * kItemsPerPage;
                if (row >= 0 && row < g_visibleRows && g_itemRects[row].Contains(nx, ny)) {
                    const int scriptIndex = g_menuItems[static_cast<size_t>(g_candidate)].scriptIndex;
                    if (scriptIndex >= 0) g_pendingScript = scriptIndex;
                    Close();
                }
            }
        } else if (g_open && g_builtin && g_candidate == -2) {
            Close();
        } else if (g_open && g_builtin && finger.startY - ny > 0.10f && elapsed < 1600) {
            Close();
        }
        g_candidate = -1;
        g_candidateFinger = -1;
    }
}

int TakePendingBuiltinScript() {
    const int result = g_pendingScript;
    g_pendingScript = -1;
    return result;
}

int GetTouchedItemIndex(uint32_t maxAgeMs) {
    if (!g_touchedAt) return -1;
    const uint64_t now = NowMs();
    if (now <= g_touchedAt + maxAgeMs) {
        const int result = g_touchedItem;
        g_touchedAt = 0;
        return result;
    }
    return -1;
}

void SetActiveItemIndex(int index) {
    if (index < 0 || index >= static_cast<int>(g_menuItems.size())) return;
    g_activeItem = index;
    g_page = index / kItemsPerPage;
}

int GetActiveItemIndex() { return g_activeItem; }

bool PointTouched(uint32_t point) {
    return point < 10 && g_pointTimes[point] != 0 && NowMs() <= g_pointTimes[point] + kTouchLifetimeMs;
}

bool PointTouchedTimed(uint32_t point, uint32_t minTimeMs) {
    if (point == 0 || point >= 10) return false;
    for (const Finger& finger : g_fingers) {
        if (finger.down && finger.downPoint == point && finger.downAt != 0 &&
            finger.downAt + minTimeMs <= NowMs()) return true;
    }
    return false;
}

bool PointSlideDone(uint32_t from, uint32_t to, uint32_t minTimeMs, uint32_t maxTimeMs) {
    if (from == 0 || from >= 10 || to == 0 || to >= 10) return false;
    const uint64_t now = NowMs();
    for (const Finger& finger : g_fingers) {
        if (finger.downAt && finger.upAt && finger.downPoint == from && finger.upPoint == to &&
            finger.upAt >= finger.downAt && finger.upAt - finger.downAt >= minTimeMs &&
            finger.upAt - finger.downAt <= maxTimeMs && now <= finger.upAt + kTouchLifetimeMs) return true;
    }
    return false;
}

void MenuButtonEvent(bool pressed) {
    g_menuButtonDown = pressed;
    g_menuButtonEventAt = NowMs();
}

bool MenuButtonState() { return g_menuButtonDown; }

bool MenuButtonPressedTimed(uint32_t minTimeMs) {
    return g_menuButtonDown && g_menuButtonEventAt != 0 && g_menuButtonEventAt + minTimeMs <= NowMs();
}

} // namespace cleomenu
