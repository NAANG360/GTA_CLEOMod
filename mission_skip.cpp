#include "mission_skip.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace missionskip {
namespace {

uint16_t ReadU16(const uint8_t* p) {
    uint16_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

int32_t ReadI32(const uint8_t* p) {
    int32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

bool IsValidGxtChar(uint8_t c) {
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '_' || c == '-';
}

// Parses a GTA SA SCM string parameter starting at data[pos].
// Supports 0x09 (8-byte short string), 0x0E (var-len string), 0x0F (16-byte string).
bool ReadScmStringParam(const uint8_t* data, size_t size, size_t pos,
                        std::string& out, size_t& nextPos) {
    if (pos >= size) return false;
    const uint8_t type = data[pos];
    if (type == 0x09 || type == 0x0F) {
        const size_t fixedLen = (type == 0x09) ? 8 : 16;
        if (pos + 1 + fixedLen > size) return false;
        const uint8_t* raw = data + pos + 1;
        size_t len = 0;
        while (len < fixedLen && raw[len] != 0) ++len;
        if (len < 2) return false;
        for (size_t i = 0; i < len; ++i) {
            if (!IsValidGxtChar(raw[i])) return false;
        }
        for (size_t i = len; i < fixedLen; ++i) {
            if (raw[i] != 0) return false;
        }
        out.assign(reinterpret_cast<const char*>(raw), len);
        nextPos = pos + 1 + fixedLen;
        return true;
    }
    if (type == 0x0E) {
        if (pos + 2 > size) return false;
        const size_t len = data[pos + 1];
        if (len < 2 || len > 16 || pos + 2 + len > size) return false;
        const uint8_t* raw = data + pos + 2;
        for (size_t i = 0; i < len; ++i) {
            if (!IsValidGxtChar(raw[i])) return false;
        }
        out.assign(reinterpret_cast<const char*>(raw), len);
        nextPos = pos + 2 + len;
        return true;
    }
    return false;
}

bool SkipScalarParam(const uint8_t* data, size_t size, size_t pos, size_t& nextPos) {
    if (pos >= size) return false;
    switch (data[pos]) {
        case 0x01:
        case 0x06:
            if (pos + 5 > size) return false;
            nextPos = pos + 5;
            return true;
        case 0x02:
        case 0x03:
        case 0x05:
            if (pos + 3 > size) return false;
            nextPos = pos + 3;
            return true;
        case 0x04:
            if (pos + 2 > size) return false;
            nextPos = pos + 2;
            return true;
        case 0x07:
        case 0x08:
            if (pos + 7 > size) return false;
            nextPos = pos + 7;
            return true;
        default:
            return false;
    }
}

bool ReadIntLiteralParam(const uint8_t* data, size_t size, size_t pos,
                         int32_t& outValue, size_t& nextPos) {
    if (pos >= size) return false;
    switch (data[pos]) {
        case 0x04:
            if (pos + 2 > size) return false;
            outValue = static_cast<int8_t>(data[pos + 1]);
            nextPos = pos + 2;
            return true;
        case 0x05: {
            if (pos + 3 > size) return false;
            int16_t v = 0;
            std::memcpy(&v, data + pos + 1, sizeof(v));
            outValue = v;
            nextPos = pos + 3;
            return true;
        }
        case 0x01:
            if (pos + 5 > size) return false;
            outValue = ReadI32(data + pos + 1);
            nextPos = pos + 5;
            return true;
        default:
            return false;
    }
}

bool IsPlausibleScmOpcode(uint16_t rawOpcode) {
    const uint16_t op = rawOpcode & 0x7FFF;
    return op >= 0x0001 && op <= 0x0A8C;
}

bool MatchesSetLatestMissionPassed(const uint8_t* data, size_t size, size_t pos,
                                   std::string& gxtKey, size_t& nextPos) {
    if (pos + 2 > size || ReadU16(data + pos) != 0x0318) return false;
    return ReadScmStringParam(data, size, pos + 2, gxtKey, nextPos);
}

bool MatchesPlayMissionPassedTune(const uint8_t* data, size_t size, size_t pos,
                                  size_t& nextPos) {
    if (pos + 2 > size || ReadU16(data + pos) != 0x0394) return false;
    int32_t tune = 0;
    if (!ReadIntLiteralParam(data, size, pos + 2, tune, nextPos)) return false;
    return tune == 1 || tune == 2;
}

bool MatchesMissionPassedText(const uint8_t* data, size_t size, size_t pos,
                              size_t& nextPos) {
    if (pos + 2 > size) return false;
    const uint16_t op = ReadU16(data + pos);
    if (op != 0x01E3 && op != 0x00BA) return false;
    std::string gxt;
    size_t cursor = 0;
    if (!ReadScmStringParam(data, size, pos + 2, gxt, cursor)) return false;
    if (gxt.size() < 6 || gxt.compare(0, 6, "M_PASS") != 0) return false;
    const int extraArgs = (op == 0x01E3) ? 3 : 2;
    for (int i = 0; i < extraArgs; ++i) {
        if (!SkipScalarParam(data, size, cursor, cursor)) return false;
    }
    nextPos = cursor;
    return true;
}

// Conservative check for standalone 0051 (return) or 004E (end_thread) opcodes
// between [begin, end). Avoids mistaking scalar literal bytes for a terminator.
bool HasTerminatorBetween(const uint8_t* data, size_t size, size_t begin, size_t end) {
    if (begin >= end || end > size) return false;
    for (size_t i = begin; i + 1 < end; ++i) {
        const uint16_t op = ReadU16(data + i);
        if (op != 0x0051 && op != 0x004E) continue;
        if (i > 0) {
            const uint8_t prev = data[i - 1];
            const bool prevIsInt8Immediate = (i >= 2 && data[i - 2] == 0x04);
            if (!prevIsInt8Immediate &&
                (prev == 0x01 || prev == 0x02 || prev == 0x03 || prev == 0x05)) {
                continue;
            }
        }
        return true;
    }
    return false;
}

bool HasReturnSoonAfter(const uint8_t* data, size_t size, size_t start, size_t maxWindow) {
    const size_t limit = std::min(size, start + maxWindow);
    return HasTerminatorBetween(data, size, start, limit);
}

std::vector<size_t> CollectMissionLabelTargets(const uint8_t* data, size_t size) {
    std::vector<size_t> targets;
    if (size < 7) return targets;
    for (size_t i = 0; i + 7 <= size; ++i) {
        const uint16_t op = ReadU16(data + i);
        if (op != 0x0002 && op != 0x004D && op != 0x0050) continue;
        if (data[i + 2] != 0x01) continue;
        const int32_t rawOffset = ReadI32(data + i + 3);
        if (rawOffset >= 0) continue;
        const int64_t absOffset = -static_cast<int64_t>(rawOffset);
        if (absOffset <= 0 || static_cast<size_t>(absOffset) + 2 > size) continue;
        const size_t target = static_cast<size_t>(absOffset);
        const uint16_t targetOp = ReadU16(data + target);
        if (!IsPlausibleScmOpcode(targetOp) || targetOp == 0x0051 || targetOp == 0x004E) continue;
        targets.push_back(target);
    }
    std::sort(targets.begin(), targets.end());
    targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
    return targets;
}

struct PassMarker {
    size_t offset = 0;
    size_t nextOffset = 0;
};

} // namespace

PassBlockMatch FindMissionPassedEntry(const uint8_t* data, size_t size) {
    PassBlockMatch best;
    if (!data || size < 16) return best;

    const size_t scanSize = std::min(size, kMissionBlockSize);
    std::vector<size_t> labelTargets = CollectMissionLabelTargets(data, scanSize);
    std::vector<PassMarker> tuneMarkers;
    std::vector<PassMarker> textMarkers;

    for (size_t i = 0; i + 2 <= scanSize; ++i) {
        size_t next = 0;
        if (MatchesPlayMissionPassedTune(data, scanSize, i, next)) {
            tuneMarkers.push_back({i, next});
        } else if (MatchesMissionPassedText(data, scanSize, i, next)) {
            textMarkers.push_back({i, next});
        }
    }

    auto hasNearby = [](const std::vector<PassMarker>& markers, size_t anchor, size_t radius) {
        for (const PassMarker& m : markers) {
            const size_t dist = (m.offset >= anchor) ? (m.offset - anchor) : (anchor - m.offset);
            if (dist <= radius) return true;
        }
        return false;
    };

    int bestScore = -1;
    size_t bestAnchor = 0;
    AnchorKind bestKind = AnchorKind::None;
    std::string bestGxt;

    // Primary candidates: 0318 (SET_LATEST_MISSION_PASSED).
    for (size_t i = 0; i + 2 <= scanSize; ++i) {
        std::string gxt;
        size_t next = 0;
        if (!MatchesSetLatestMissionPassed(data, scanSize, i, gxt, next)) continue;

        const bool nearTune = hasNearby(tuneMarkers, i, 256);
        const bool nearText = hasNearby(textMarkers, i, 256);
        const bool hasRet = HasReturnSoonAfter(data, scanSize, next, 512);
        if (!nearTune && !nearText && !hasRet) continue;

        int score = 100;
        if (nearTune) score += 30;
        if (nearText) score += 30;
        if (hasRet) score += 10;

        if (score > bestScore) {
            bestScore = score;
            bestAnchor = i;
            bestKind = AnchorKind::SetLatestMissionPassed;
            bestGxt = gxt;
        }
    }

    // Fallback candidates for side/odd-job missions without 0318:
    // require both 0394 (PLAY_MISSION_PASSED_TUNE) and M_PASS text nearby + trailing return.
    if (bestScore < 0) {
        for (const PassMarker& tune : tuneMarkers) {
            const bool nearText = hasNearby(textMarkers, tune.offset, 256);
            const bool hasRet = HasReturnSoonAfter(data, scanSize, tune.nextOffset, 512);
            if (!nearText || !hasRet) continue;
            const int score = 70;
            if (score > bestScore) {
                bestScore = score;
                bestAnchor = tune.offset;
                bestKind = AnchorKind::PlayMissionPassedTune;
                bestGxt.clear();
            }
        }
    }

    if (bestScore < 0) return best;

    // Walk back to the earliest pass marker (M_PASS / 0394 / 0318) in the same
    // contiguous basic block (no 0051/004E terminator between it and bestAnchor).
    size_t earliestMarker = bestAnchor;
    const size_t lookbackFloor = (bestAnchor > 256) ? (bestAnchor - 256) : 0;

    auto considerEarlier = [&](size_t candidate) {
        if (candidate >= earliestMarker || candidate < lookbackFloor) return;
        if (!HasTerminatorBetween(data, scanSize, candidate, bestAnchor)) {
            earliestMarker = candidate;
        }
    };
    for (const PassMarker& m : textMarkers) considerEarlier(m.offset);
    for (const PassMarker& m : tuneMarkers) considerEarlier(m.offset);

    // Prefer the closest referenced label target at or slightly before earliestMarker
    // (within 128 bytes) that has no intervening return/end_thread. This captures
    // storyline variable updates placed right at the top of :MISSION_PASSED.
    size_t entryOffset = earliestMarker;
    bool usedLabel = false;
    const size_t labelFloor = (earliestMarker > 128) ? (earliestMarker - 128) : 0;
    for (auto it = labelTargets.rbegin(); it != labelTargets.rend(); ++it) {
        const size_t target = *it;
        if (target > earliestMarker) continue;
        if (target < labelFloor) break;
        if (!HasTerminatorBetween(data, scanSize, target, earliestMarker)) {
            entryOffset = target;
            usedLabel = true;
            break;
        }
    }

    best.found = true;
    best.entryOffset = entryOffset;
    best.anchorOffset = bestAnchor;
    best.anchorKind = bestKind;
    best.usedLabelTarget = usedLabel;
    best.missionGxtKey = bestGxt;
    return best;
}

} // namespace missionskip
