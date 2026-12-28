#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace missionskip {

// GTA San Andreas CTheScripts::MissionBlock is 69,000 bytes.
constexpr size_t kMissionBlockSize = 69000;

enum class AnchorKind : uint8_t {
    None = 0,
    SetLatestMissionPassed, // 0318
    PlayMissionPassedTune,  // 0394 + M_PASS
};

struct PassBlockMatch {
    bool found = false;
    size_t entryOffset = 0;
    size_t anchorOffset = 0;
    AnchorKind anchorKind = AnchorKind::None;
    bool usedLabelTarget = false;
    std::string missionGxtKey;
};

// Scans a loaded GTA SA mission script buffer (CTheScripts::MissionBlock) for
// the mission's own legitimate :MISSION_PASSED handler so the mission can
// execute its native rewards, storyline progression globals, and cleanup.
PassBlockMatch FindMissionPassedEntry(const uint8_t* data, size_t size);

} // namespace missionskip
