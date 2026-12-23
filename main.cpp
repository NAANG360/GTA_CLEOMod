#include <mod/amlmod.h>
#include <mod/logger.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <new>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <elf.h>
#include <link.h>
#include <fstream>
#include <memory>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <utility>
#include <vector>

MYMOD(net.naang360.cleomod, CLEO Mod for GTA SA 64-bit, 0.1.0, NAANG360)
NEEDGAME(com.rockstargames.gtasa)

namespace {

constexpr size_t kThreadSize = 0x130;
constexpr size_t kIpOffset = 0x20;
constexpr size_t kNameOffset = 0x10;
constexpr size_t kExternalOffset = 0x117;
constexpr size_t kCondOffset = 0x115;
constexpr size_t kTrainClassOffset = 0x738;
constexpr size_t kTrainSpeedOffset = 0x75C;
constexpr int kMaxScriptBytes = 4 * 1024 * 1024;
constexpr int kMenuRows = 8;

struct RunningScript {
    void* next;
    void* prev;
    char name[8];
    uint8_t* baseIP;
    uint8_t* currentIP;
    uint8_t* stack[8];
    uint16_t sp;
    int32_t locals[40];
    int32_t timers[2];
    uint8_t isActive;
    uint8_t condResult;
    uint8_t useMissionCleanup;
    uint8_t isExternal;
    uint8_t textBlockOverride;
    int8_t brainType;
    uint32_t wakeTime;
    uint16_t logicalOp;
    uint8_t notFlag;
    uint8_t wastedBustedCheck;
    uint8_t wastedOrBusted;
    int32_t sceneSkipIP;
    uint8_t isMission;
};
static_assert(sizeof(RunningScript) == kThreadSize, "Unexpected GTA SA 2.11.311 script thread layout");
static_assert(offsetof(RunningScript, currentIP) == 0x20, "currentIP offset mismatch");
static_assert(offsetof(RunningScript, locals) == 0x6C, "locals offset mismatch");
static_assert(offsetof(RunningScript, condResult) == kCondOffset, "condition offset mismatch");
static_assert(offsetof(RunningScript, isMission) == 0x12C, "mission flag offset mismatch");

struct ScriptFile {
    std::string name;
    std::string path;
    bool autoStart = false;
    std::unique_ptr<uint8_t[]> code;
    size_t size = 0;
    void* thread = nullptr;
};

struct Rect { float left, top, right, bottom; };
struct Colour {
    uint8_t r, g, b, a;
};

using StartScriptFn = uint8_t* (*)(uint8_t*);
using ProcessFn = void (*)(RunningScript*);
using ProcessOneCommandFn = int8_t (*)(RunningScript*);
using ShutdownScriptFn = void (*)(RunningScript*);
using UpdateCompareFlagFn = void (*)(RunningScript*, uint8_t);
using LocalVariableFn = int32_t* (*)(void*, uint32_t);
using DrawRectFn = void (*)(const Rect*, const Colour*);
using PrintStringFn = void (*)(float, float, int16_t*);
using SetColourFn = void (*)(const Colour*);
using SetScaleFn = void (*)(float);
using SetFontStyleFn = void (*)(uint8_t);
using SetEdgeFn = void (*)(int8_t);
using SetProportionalFn = void (*)(uint8_t);
using SetBackgroundFn = void (*)(uint8_t, uint8_t);
using SetWrapFn = void (*)(float);
using ScreenFn = int (*)();
using TouchFn = void (*)(int, int, int, int);
using TickFn = void (*)(float);
using VehicleFn = void* (*)(int);

void* g_gameHandle = nullptr;

struct BuildIdStatus { bool found = false; bool matches = false; };
int CheckLoadedGameBuild(struct dl_phdr_info* info, size_t, void* opaque) {
    if (!info || !info->dlpi_name || !strstr(info->dlpi_name, "libGame.so")) return 0;
    BuildIdStatus* status = static_cast<BuildIdStatus*>(opaque);
    status->found = true;
    static const uint8_t expected[20] = {0x84, 0xa3, 0xaf, 0x6e, 0x60, 0x20, 0x3e, 0xfe, 0x45, 0xdc,
                                         0x9f, 0x06, 0xb7, 0x7c, 0xe5, 0xca, 0x9e, 0x9d, 0xac, 0xc9};
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr)& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_NOTE || ph.p_memsz < sizeof(ElfW(Nhdr))) continue;
        const uint8_t* note = reinterpret_cast<const uint8_t*>(info->dlpi_addr + ph.p_vaddr);
        size_t length = static_cast<size_t>(ph.p_memsz), offset = 0;
        while (offset + sizeof(ElfW(Nhdr)) <= length) {
            const ElfW(Nhdr)* header = reinterpret_cast<const ElfW(Nhdr)*>(note + offset);
            offset += sizeof(ElfW(Nhdr));
            size_t nameBytes = (header->n_namesz + 3U) & ~size_t(3U);
            size_t descBytes = (header->n_descsz + 3U) & ~size_t(3U);
            if (offset + nameBytes + descBytes > length) break;
            const uint8_t* name = note + offset;
            offset += nameBytes;
            const uint8_t* desc = note + offset;
            offset += descBytes;
            if (header->n_type == NT_GNU_BUILD_ID && header->n_namesz == 4 && header->n_descsz == sizeof(expected) &&
                memcmp(name, "GNU\0", 4) == 0 && memcmp(desc, expected, sizeof(expected)) == 0) {
                status->matches = true;
                return 1;
            }
        }
    }
    return 1;
}

bool VerifyTargetBuild() {
    BuildIdStatus status;
    dl_iterate_phdr(CheckLoadedGameBuild, &status);
    if (!status.found) {
        logger->Error("CLEO: libGame.so was not visible to the ELF loader; refusing an unverified build");
        return false;
    }
    if (!status.matches) {
        logger->Error("CLEO: libGame.so build ID is not the supported GTA SA 2.11.311 build; refusing hooks");
        return false;
    }
    logger->Info("CLEO: verified GTA SA 2.11.311 arm64 build ID");
    return true;
}

StartScriptFn g_startScript = nullptr;
ProcessFn g_originalProcess = nullptr;
ProcessOneCommandFn g_originalProcessOneCommand = nullptr;
ShutdownScriptFn g_shutdownScript = nullptr;
UpdateCompareFlagFn g_updateCompareFlag = nullptr;
LocalVariableFn g_localVariable = nullptr;
DrawRectFn g_drawRect = nullptr;
PrintStringFn g_printString = nullptr;
SetColourFn g_setColour = nullptr;
SetColourFn g_setDropColour = nullptr;
SetScaleFn g_setScale = nullptr;
SetFontStyleFn g_setFontStyle = nullptr;
SetEdgeFn g_setEdge = nullptr;
SetProportionalFn g_setProportional = nullptr;
SetBackgroundFn g_setBackground = nullptr;
SetWrapFn g_setWrap = nullptr;
ScreenFn g_screenWidth = nullptr;
ScreenFn g_screenHeight = nullptr;
TouchFn g_originalTouch = nullptr;
TickFn g_originalTick = nullptr;
VehicleFn g_getVehicle = nullptr;

uint8_t* g_scriptSpace = nullptr;
std::vector<ScriptFile> g_scripts;
std::vector<size_t> g_autostart;
size_t g_nextAutoStart = 0;
std::atomic<int> g_pendingStart{-1};
std::atomic<bool> g_menuOpen{false};
std::atomic<bool> g_freezeTrains{false};
std::atomic<int> g_selected{0};
std::atomic<bool> g_runtimeReady{false};

struct FingerState { int x = 0; int y = 0; int startX = 0; int startY = 0; bool pressed = false; };
FingerState g_fingers[16];
int g_pressedRow = -1;

uintptr_t GameSymbol(const char* name) {
    if (!g_gameHandle || !aml) return 0;
    return aml->GetSym(g_gameHandle, name);
}

template <typename T>
T Resolve(const char* name) {
    return reinterpret_cast<T>(GameSymbol(name));
}

bool HookSymbol(const char* name, void* hook, void** original) {
    uintptr_t address = GameSymbol(name);
    if (!address) {
        logger->Print(LogP_Warn, "CLEO: missing game symbol %s", name);
        return false;
    }
    if (!aml->Hook(reinterpret_cast<void*>(address), hook, original)) {
        logger->Print(LogP_Warn, "CLEO: could not hook %s", name);
        return false;
    }
    logger->Info("CLEO: hooked %s", name);
    return true;
}

std::string JoinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (a.back() == '/') return a + b;
    return a + "/" + b;
}

bool HasExtension(const char* name, const char* ext) {
    size_t n = strlen(name), e = strlen(ext);
    return n >= e && strcasecmp(name + n - e, ext) == 0;
}

void ScanDirectory(const std::string& directory) {
    DIR* dir = opendir(directory.c_str());
    if (!dir) return;
    while (dirent* entry = readdir(dir)) {
        if (entry->d_name[0] == '.') continue;
        bool csa = HasExtension(entry->d_name, ".csa");
        bool csi = HasExtension(entry->d_name, ".csi");
        if (!csa && !csi) continue;
        std::string path = JoinPath(directory, entry->d_name);
        struct stat st{};
        if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > kMaxScriptBytes) {
            logger->Print(LogP_Warn, "CLEO: skipped invalid script %s", path.c_str());
            continue;
        }
        std::ifstream file(path, std::ios::binary);
        if (!file) continue;
        ScriptFile script;
        script.name = entry->d_name;
        script.path = path;
        script.autoStart = csa;
        script.size = static_cast<size_t>(st.st_size);
        script.code.reset(new (std::nothrow) uint8_t[script.size + 16]());
        if (!script.code) continue;
        file.read(reinterpret_cast<char*>(script.code.get()), static_cast<std::streamsize>(script.size));
        if (!file || static_cast<size_t>(file.gcount()) != script.size) {
            logger->Print(LogP_Warn, "CLEO: failed reading %s", path.c_str());
            continue;
        }
        size_t index = g_scripts.size();
        g_scripts.emplace_back(std::move(script));
        if (csa) g_autostart.push_back(index);
        logger->Info("CLEO: found %s (%u bytes)%s", entry->d_name,
                     static_cast<unsigned>(st.st_size), csa ? " [auto-start]" : "");
    }
    closedir(dir);
}

void ScanScripts() {
    g_scripts.clear();
    g_autostart.clear();
    g_nextAutoStart = 0;
    ScanDirectory("/sdcard/cleo/sa");
    const char* appData = aml->GetAndroidDataPath();
    if (appData && *appData) {
        std::string filesRoot(appData);
        ScanDirectory(JoinPath(filesRoot, "cleo"));
        ScanDirectory(JoinPath(filesRoot, "cleo/sa"));
        if (filesRoot.size() >= 6 && filesRoot.compare(filesRoot.size() - 6, 6, "/files") == 0) {
            std::string packageRoot = filesRoot.substr(0, filesRoot.size() - 6);
            ScanDirectory(JoinPath(packageRoot, "cleo"));
            ScanDirectory(JoinPath(packageRoot, "cleo/sa"));
        }
    }
    logger->Info("CLEO: %u scripts discovered", static_cast<unsigned>(g_scripts.size()));
}

bool StartScript(size_t index) {
    if (index >= g_scripts.size() || !g_startScript) return false;
    ScriptFile& file = g_scripts[index];
    if (file.thread) return true;
    uint8_t* thread = g_startScript(file.code.get());
    if (!thread) {
        logger->Print(LogP_Warn, "CLEO: game refused script %s", file.name.c_str());
        return false;
    }
    char shortName[9] = {};
    std::string base = file.name.substr(0, file.name.find_last_of('.'));
    for (size_t i = 0; i < std::min<size_t>(8, base.size()); ++i)
        shortName[i] = static_cast<char>(toupper(static_cast<unsigned char>(base[i])));
    memset(thread + kNameOffset, 0, 8);
    memcpy(thread + kNameOffset, shortName, strnlen(shortName, 8));
    thread[kExternalOffset] = 1;
    file.thread = thread;
    logger->Info("CLEO: started %s", file.name.c_str());
    return true;
}

struct Argument {
    uint8_t* next = nullptr;
    int32_t* variable = nullptr;
    int32_t value = 0;
    bool valid = false;
};

int32_t* VariableAt(RunningScript* script, uint8_t* arg) {
    uint16_t offset = 0;
    memcpy(&offset, arg + 1, sizeof(offset));
    if (arg[0] == 0x02)
        return g_scriptSpace ? reinterpret_cast<int32_t*>(g_scriptSpace + offset) : nullptr;
    if (arg[0] == 0x03)
        return g_localVariable ? g_localVariable(script, offset) : nullptr;
    return nullptr;
}

Argument ReadArgument(RunningScript* script, uint8_t* arg, bool output) {
    Argument result;
    if (!arg) return result;
    uint16_t shortValue = 0;
    switch (arg[0]) {
        case 0x01: case 0x06:
            memcpy(&result.value, arg + 1, 4);
            result.next = arg + 5;
            result.valid = true;
            break;
        case 0x02: case 0x03:
            result.variable = VariableAt(script, arg);
            result.next = arg + 3;
            if (result.variable) {
                result.value = *result.variable;
                result.valid = true;
            }
            break;
        case 0x04:
            result.value = static_cast<int8_t>(arg[1]);
            result.next = arg + 2;
            result.valid = true;
            break;
        case 0x05:
            memcpy(&shortValue, arg + 1, 2);
            result.value = static_cast<int16_t>(shortValue);
            result.next = arg + 3;
            result.valid = true;
            break;
        default:
            (void)output;
            return result;
    }
    return result;
}

bool HandleArithmetic(RunningScript* script, uint16_t opcode) {
    uint8_t* ip = script->currentIP;
    if (!ip) return false;
    // SCM declaration: %3d% = %1d% operator %2d%; the first two encoded
    // parameters are inputs and the third is the destination variable.
    Argument lhs = ReadArgument(script, ip + 2, false);
    if (!lhs.valid) return false;
    Argument rhs = ReadArgument(script, lhs.next, false);
    if (!rhs.valid) return false;
    Argument out = ReadArgument(script, rhs.next, true);
    if (!out.valid || !out.variable) return false;
    uint32_t a = static_cast<uint32_t>(lhs.value);
    uint32_t b = static_cast<uint32_t>(rhs.value);
    int32_t value = 0;
    switch (opcode) {
        case 0x0A8E: value = static_cast<int32_t>(a + b); break;
        case 0x0A8F: value = static_cast<int32_t>(a - b); break;
        case 0x0A90: value = static_cast<int32_t>(a * b); break;
        case 0x0A91:
            if (rhs.value == 0) {
                *out.variable = 0;
                script->currentIP = out.next;
                return true;
            }
            value = lhs.value / rhs.value;
            break;
        default: return false;
    }
    *out.variable = value;
    script->currentIP = out.next;
    return true;
}

int8_t HookProcessOneCommand(RunningScript* script) {
    if (!script || !script->currentIP) return g_originalProcessOneCommand ? g_originalProcessOneCommand(script) : 0;
    uint16_t opcode = 0;
    memcpy(&opcode, script->currentIP, sizeof(opcode));
    if (opcode >= 0x0A8E && opcode <= 0x0A91) {
        if (HandleArithmetic(script, opcode)) return 1;
        logger->Print(LogP_Warn, "CLEO: malformed arithmetic opcode %04X in %.8s", opcode, script->name);
        if (g_shutdownScript) g_shutdownScript(script);
        return 0;
    }
    if (opcode == 0x0A93) {  // terminate_this_custom_script
        script->currentIP += 2;
        if (g_shutdownScript) g_shutdownScript(script);
        return 0;
    }
    if (opcode == 0x0AFF) {  // set_compare_flag
        Argument value = ReadArgument(script, script->currentIP + 2, false);
        if (!value.valid) {
            logger->Print(LogP_Warn, "CLEO: malformed 0AFF in %.8s", script->name);
            if (g_shutdownScript) g_shutdownScript(script);
            return 0;
        }
        if (g_updateCompareFlag) g_updateCompareFlag(script, value.value != 0);
        else script->condResult = value.value != 0;
        script->currentIP = value.next;
        return 1;
    }
    // These are CLEO-reserved ranges, not GTA's native SCM table. Stop unsupported commands cleanly rather than
    // letting the game's dispatcher interpret an unknown CLEO opcode as an out-of-range function-table access.
    if ((opcode >= 0x0A8E && opcode <= 0x0AFF) || (opcode >= 0x0DD0 && opcode <= 0x0DDF)) {
        logger->Print(LogP_Warn, "CLEO: opcode %04X is not implemented yet; stopping script %.8s", opcode, script->name);
        if (g_shutdownScript) g_shutdownScript(script);
        return 0;
    }
    return g_originalProcessOneCommand ? g_originalProcessOneCommand(script) : 0;
}

void HookProcess(RunningScript* script) {
    if (g_originalProcess) g_originalProcess(script);
}

void Text(float x, float y, const char* value, float scale, const Colour& colour) {
    if (!g_printString || !g_setColour || !g_setScale || !g_setFontStyle || !g_setProportional || !g_setEdge) return;
    int16_t text[160]{};
    size_t i = 0;
    for (; value[i] && i < 158; ++i) text[i] = static_cast<uint8_t>(value[i]);
    text[i] = 0;
    Colour shadow{0, 0, 0, colour.a};
    g_setFontStyle(1);
    g_setProportional(1);
    g_setEdge(1);
    g_setScale(scale);
    if (g_setBackground) g_setBackground(0, 0);
    if (g_setWrap) g_setWrap(g_screenWidth ? static_cast<float>(g_screenWidth()) : 1920.0f);
    if (g_setDropColour) g_setDropColour(&shadow);
    g_setColour(&colour);
    g_printString(x, y, text);
}

void Box(float left, float top, float right, float bottom, const Colour& colour) {
    if (!g_drawRect) return;
    Rect rect{left, top, right, bottom};
    g_drawRect(&rect, &colour);
}

float Width() { return g_screenWidth ? static_cast<float>(g_screenWidth()) : 1920.0f; }
float Height() { return g_screenHeight ? static_cast<float>(g_screenHeight()) : 1080.0f; }

int VisibleStart() {
    int selected = g_selected.load();
    return std::max(0, std::min(selected - kMenuRows / 2,
                                std::max(0, static_cast<int>(g_scripts.size()) - kMenuRows)));
}

void RefreshScriptStates() {
    for (ScriptFile& script : g_scripts) {
        if (script.thread && *reinterpret_cast<uint8_t*>(static_cast<uint8_t*>(script.thread) + 0x114) == 0)
            script.thread = nullptr;
    }
}

void DrawMenu() {
    if (!g_menuOpen.load() || !g_runtimeReady.load()) return;
    float w = Width(), h = Height();
    float unit = h / 1080.0f;
    float left = w * 0.18f, right = w * 0.82f;
    float top = h * 0.18f, rowH = 64.0f * unit;
    Colour bg{12, 16, 24, 235}, head{28, 78, 112, 245}, white{245, 248, 252, 255};
    Colour selected{48, 116, 160, 245}, muted{175, 190, 205, 255};
    Box(left, top, right, top + rowH * (std::min<int>(kMenuRows, static_cast<int>(g_scripts.size())) + 2), bg);
    Box(left, top, right, top + rowH, head);
    Text(left + 22 * unit, top + 12 * unit, "CLEO 64 - GTA SAN ANDREAS", 0.032f * h / 27.0f, white);
    int count = static_cast<int>(std::min<size_t>(kMenuRows, g_scripts.size()));
    int selectedIndex = g_selected.load();
    int first = VisibleStart();
    for (int row = 0; row < count; ++row) {
        int index = first + row;
        float y = top + rowH * (row + 1);
        if (index == selectedIndex) Box(left + 4 * unit, y, right - 4 * unit, y + rowH, selected);
        const ScriptFile& script = g_scripts[static_cast<size_t>(index)];
        char label[192];
        snprintf(label, sizeof(label), "%s%s", script.name.c_str(), script.thread ? "  [RUNNING]" : "");
        Text(left + 22 * unit, y + 12 * unit, label, 0.029f * h / 27.0f, script.thread ? muted : white);
    }
    float footer = top + rowH * (count + 1);
    Box(left, footer, right, footer + rowH, head);
    char train[96];
    snprintf(train, sizeof(train), "FREEZE TRAINS: %s", g_freezeTrains.load() ? "ON" : "OFF");
    Text(left + 22 * unit, footer + 12 * unit, train, 0.029f * h / 27.0f,
         g_freezeTrains.load() ? Colour{130, 240, 160, 255} : white);
    Text(right - 170 * unit, footer + 12 * unit, "SWIPE UP TO CLOSE", 0.022f * h / 27.0f, muted);
}

void (*g_originalAfterFade)() = nullptr;
void HookAfterFadeImpl() {
    if (g_originalAfterFade) g_originalAfterFade();
    DrawMenu();
}

void ApplyTrainFreeze() {
    if (!g_freezeTrains.load() || !g_getVehicle) return;
    uintptr_t poolSymbol = GameSymbol("_ZN6CPools15ms_pVehiclePoolE");
    if (!poolSymbol) return;
    uint8_t* pool = *reinterpret_cast<uint8_t**>(poolSymbol);
    if (!pool) return;
    int8_t* bytes = *reinterpret_cast<int8_t**>(pool + 0x08);
    int size = *reinterpret_cast<int32_t*>(pool + 0x10);
    if (!bytes || size <= 0 || size > 10000) return;
    for (int i = 0; i < size; ++i) {
        if (bytes[i] < 0) continue;
        int handle = (i << 8) | static_cast<uint8_t>(bytes[i]);
        void* vehicle = g_getVehicle(handle);
        if (!vehicle) continue;
        if (*reinterpret_cast<uint8_t*>(static_cast<uint8_t*>(vehicle) + kTrainClassOffset) != 6) continue;
        *reinterpret_cast<float*>(static_cast<uint8_t*>(vehicle) + kTrainSpeedOffset) = 0.0f;
    }
}

void HookTick(float dt) {
    if (g_originalTick) g_originalTick(dt);
    if (!g_runtimeReady.load()) return;
    RefreshScriptStates();
    if (g_nextAutoStart < g_autostart.size()) {
        StartScript(g_autostart[g_nextAutoStart++]);
    }
    int pending = g_pendingStart.exchange(-1);
    if (pending >= 0) StartScript(static_cast<size_t>(pending));
    ApplyTrainFreeze();
}

void HookTouch(int type, int id, int x, int y) {
    if (id >= 0 && id < 16) {
        FingerState& finger = g_fingers[id];
        if (type == 2) {
            if (!finger.pressed) {
                finger.startX = x;
                finger.startY = y;
                finger.pressed = true;
                g_pressedRow = -1;
            }
            finger.x = x;
            finger.y = y;
            float h = Height(), w = Width();
            if (!g_menuOpen.load() && finger.startY < h * 0.15f && y - finger.startY > h * 0.12f &&
                abs(x - finger.startX) < w * 0.20f) {
                g_menuOpen.store(true);
                g_selected.store(0);
            }
            if (g_menuOpen.load()) {
                float top = h * 0.18f, rowH = 64.0f * h / 1080.0f;
                int row = static_cast<int>((y - (top + rowH)) / rowH);
                int visible = static_cast<int>(std::min<size_t>(kMenuRows, g_scripts.size()));
                if (x > w * 0.18f && x < w * 0.82f && row >= 0 && row < visible) {
                    int selected = std::max(0, std::min(static_cast<int>(g_scripts.size()) - 1, VisibleStart() + row));
                    g_selected.store(selected);
                    g_pressedRow = selected;
                }
            }
        } else if (type == 1) {
            if (finger.pressed && g_menuOpen.load()) {
                float h = Height(), w = Width();
                float top = h * 0.18f, rowH = 64.0f * h / 1080.0f;
                float footer = top + rowH * (std::min<int>(kMenuRows, static_cast<int>(g_scripts.size())) + 1);
                if (x > w * 0.18f && x < w * 0.82f && y >= footer && y <= footer + rowH) {
                    g_freezeTrains.store(!g_freezeTrains.load());
                } else if (g_pressedRow >= 0 && g_pressedRow < static_cast<int>(g_scripts.size())) {
                    g_pendingStart.store(g_pressedRow);
                } else if (finger.startY - y > h * 0.10f) {
                    g_menuOpen.store(false);
                }
            }
            finger.pressed = false;
            g_pressedRow = -1;
        }
    }
    if (g_originalTouch) g_originalTouch(type, id, x, y);
}

bool ResolveRuntime() {
    g_startScript = Resolve<StartScriptFn>("_ZN11CTheScripts14StartNewScriptEPh");
    g_localVariable = Resolve<LocalVariableFn>("_ZN14CRunningScript25GetPointerToLocalVariableEj");
    g_shutdownScript = Resolve<ShutdownScriptFn>("_ZN14CRunningScript18ShutdownThisScriptEv");
    g_updateCompareFlag = Resolve<UpdateCompareFlagFn>("_ZN14CRunningScript17UpdateCompareFlagEh");
    g_scriptSpace = reinterpret_cast<uint8_t*>(GameSymbol("_ZN11CTheScripts11ScriptSpaceE"));
    g_getVehicle = Resolve<VehicleFn>("_ZN6CPools10GetVehicleEi");
    g_drawRect = Resolve<DrawRectFn>("_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA");
    g_printString = Resolve<PrintStringFn>("_ZN5CFont11PrintStringEffPs");
    g_setColour = Resolve<SetColourFn>("_ZN5CFont8SetColorE5CRGBA");
    g_setDropColour = Resolve<SetColourFn>("_ZN5CFont12SetDropColorE5CRGBA");
    g_setScale = Resolve<SetScaleFn>("_ZN5CFont8SetScaleEf");
    g_setFontStyle = Resolve<SetFontStyleFn>("_ZN5CFont12SetFontStyleEh");
    g_setEdge = Resolve<SetEdgeFn>("_ZN5CFont7SetEdgeEa");
    g_setProportional = Resolve<SetProportionalFn>("_ZN5CFont15SetProportionalEh");
    g_setBackground = Resolve<SetBackgroundFn>("_ZN5CFont13SetBackgroundEhh");
    g_setWrap = Resolve<SetWrapFn>("_ZN5CFont8SetWrapxEf");
    g_screenWidth = Resolve<ScreenFn>("_Z17OS_ScreenGetWidthv");
    g_screenHeight = Resolve<ScreenFn>("_Z18OS_ScreenGetHeightv");
    bool ok = g_startScript && g_localVariable && g_scriptSpace;
    logger->Info("CLEO: runtime symbols start=%d locals=%d scriptspace=%d shutdown=%d compare=%d",
                 !!g_startScript, !!g_localVariable, !!g_scriptSpace, !!g_shutdownScript, !!g_updateCompareFlag);
    return ok;
}

}  // namespace

ON_MOD_LOAD() {
    logger->SetTag("CLEO64");
    const char* package = aml->GetCurrentGame();
    logger->Info("CLEO 64-bit runtime loading for %s", package ? package : "unknown game");

    g_gameHandle = aml->GetLibHandle("libGame.so");
    if (!g_gameHandle) g_gameHandle = aml->GetLibHandle("libGTASA.so");
    if (!g_gameHandle) {
        logger->Error("CLEO: GTA SA game library was not found; refusing to install hooks");
        return;
    }
    if (!VerifyTargetBuild()) return;

    if (!ResolveRuntime()) {
        logger->Error("CLEO: required script VM symbols are missing; refusing to load scripts");
        return;
    }

    if (!HookSymbol("_ZN14CRunningScript17ProcessOneCommandEv", (void*)HookProcessOneCommand,
                    (void**)&g_originalProcessOneCommand)) {
        logger->Error("CLEO: cannot hook ProcessOneCommand");
        return;
    }
    HookSymbol("_ZN14CRunningScript7ProcessEv", (void*)HookProcess, (void**)&g_originalProcess);
    HookSymbol("_Z18OS_ApplicationTickf", (void*)HookTick, (void**)&g_originalTick);
    HookSymbol("_ZN4CHud13DrawAfterFadeEv", (void*)HookAfterFadeImpl, (void**)&g_originalAfterFade);
    HookSymbol("_Z14AND_TouchEventiiii", (void*)HookTouch, (void**)&g_originalTouch);

    ScanScripts();
    g_runtimeReady.store(true);
    logger->Info("CLEO: ready; swipe down from the top edge to open the script menu");
}
