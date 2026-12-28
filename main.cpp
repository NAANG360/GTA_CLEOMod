#include <mod/amlmod.h>
#include <mod/logger.h>
#include "cleo_menu.hpp"
#include "core_menu.h"
#include "mission_skip.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <unordered_map>
#include <set>
#include <sstream>
#include <ctime>
#include <cstdlib>
#include <new>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <fstream>
#include <memory>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <utility>
#include <vector>

MYMOD(net.naang360.cleomod, CLEO Mod for GTA SA 64-bit, 0.2.0, NAANG360)
NEEDGAME(com.rockstargames.gtasa)

namespace {

constexpr size_t kThreadSize = 0x130;
constexpr size_t kIpOffset = 0x20;
constexpr size_t kNameOffset = 0x10;
constexpr size_t kExternalOffset = 0x117;
constexpr size_t kCondOffset = 0x115;
constexpr size_t kMaxScriptBytes = 4 * 1024 * 1024;
constexpr size_t kScriptSpaceSize = 1024 * 1024;
constexpr size_t kMaxGameScriptThreads = 96;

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
    bool invokable = false;
    bool everStarted = false;
    bool builtInSkipMission = false;
    int invokableId = -1;
    std::string displayName;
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
using DrawPolygonFn = void (*)(float, float, float, float, float, float, float, float, const Colour*);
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
using KeyboardFn = void (*)(bool, int32_t, int32_t, bool);
using TickFn = void (*)(float);
using ScriptsProcessFn = void (*)();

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
RunningScript** g_idleScriptsHead = nullptr;
RunningScript** g_idleScriptsHead = nullptr;
RunningScript** g_activeScriptsHead = nullptr;
uint16_t* g_onAMissionFlag = nullptr;
uint8_t* g_missionBlock = nullptr;
uint8_t* g_cutsceneRunning = nullptr;
ScriptsProcessFn g_originalScriptsProcess = nullptr;
ProcessFn g_originalProcess = nullptr;
ProcessOneCommandFn g_originalProcessOneCommand = nullptr;
ShutdownScriptFn g_shutdownScript = nullptr;
UpdateCompareFlagFn g_updateCompareFlag = nullptr;
LocalVariableFn g_localVariable = nullptr;
DrawRectFn g_drawRect = nullptr;
DrawPolygonFn g_drawPolygon = nullptr;
uint8_t* g_fontDetails = nullptr;
uint8_t* g_rsGlobal = nullptr;
uint32_t* g_windowSize = nullptr;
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
KeyboardFn g_originalKeyboard = nullptr;
TickFn g_originalTick = nullptr;

uint8_t* g_scriptSpace = nullptr;
std::vector<ScriptFile> g_scripts;
std::vector<size_t> g_autostart;
std::vector<std::string> g_fxtPaths;
size_t g_nextAutoStart = 0;
std::atomic<int> g_pendingStart{-1};
int g_menuScriptIndex = -1;
std::unordered_map<uint32_t, uint32_t> g_mutexVars;
std::atomic<bool> g_runtimeReady{false};
std::atomic<bool> g_idleExhaustionLogged{false};
std::atomic<bool> g_skipMissionRequested{false};
std::atomic<bool> g_scriptsProcessHooked{false};
uint64_t g_runtimeStartMs = 0;
std::unordered_map<std::string, std::vector<uint16_t>> g_gxtEntries;
using TextGetFn = uint16_t* (*)(void*, const char*);
TextGetFn g_originalTextGet = nullptr;
void* g_textHandle = nullptr;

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

uint64_t NowMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec / 1000000ULL);
}

std::string UpperKey(const std::string& value) {
    std::string key = value;
    for (char& c : key) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    return key;
}

std::string DecorateCsiName(const std::string& fileName) {
    std::string value = fileName;
    size_t dot = value.find_last_of('.');
    if (dot != std::string::npos) value.resize(dot);
    for (char& c : value) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    const char* prefixes[] = {"gta3", "gtavcs", "gtavc", "gtasa", "gtalcs", "csi"};
    for (const char* prefix : prefixes) {
        size_t at = 0;
        while ((at = value.find(prefix, at)) != std::string::npos) value.erase(at, strlen(prefix));
    }
    for (char& c : value) {
        if (c == '.' || c == '_' || c == '-') c = ' ';
    }
    std::string cleaned;
    bool space = false;
    for (char c : value) {
        if (c == ' ') {
            if (!space && !cleaned.empty()) cleaned.push_back(' ');
            space = true;
        } else {
            cleaned.push_back(c);
            space = false;
        }
    }
    while (!cleaned.empty() && cleaned.back() == ' ') cleaned.pop_back();
    return cleaned.empty() ? fileName : cleaned;
}

std::vector<uint16_t> Utf8ToUtf16(const std::string& input) {
    std::vector<uint16_t> out;
    for (size_t i = 0; i < input.size();) {
        uint32_t cp = static_cast<uint8_t>(input[i++]);
        if (cp >= 0xF0) {
            cp = (cp & 0x07);
            if (i + 2 >= input.size()) break;
            cp = (cp << 18) | ((static_cast<uint8_t>(input[i++]) & 0x3F) << 12) |
                 ((static_cast<uint8_t>(input[i++]) & 0x3F) << 6) | (static_cast<uint8_t>(input[i++]) & 0x3F);
        } else if (cp >= 0xE0) {
            cp &= 0x0F;
            if (i + 1 >= input.size()) break;
            cp = (cp << 12) | ((static_cast<uint8_t>(input[i++]) & 0x3F) << 6) | (static_cast<uint8_t>(input[i++]) & 0x3F);
        } else if (cp >= 0xC0) {
            cp &= 0x1F;
            if (i >= input.size()) break;
            cp = (cp << 6) | (static_cast<uint8_t>(input[i++]) & 0x3F);
        }
        if (cp <= 0xFFFF) out.push_back(static_cast<uint16_t>(cp));
        else {
            cp -= 0x10000;
            out.push_back(static_cast<uint16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<uint16_t>(0xDC00 + (cp & 0x3FF)));
        }
    }
    out.push_back(0);
    return out;
}

std::string Utf16ToUtf8(const std::vector<uint16_t>& input) {
    std::string out;
    for (size_t i = 0; i < input.size() && input[i]; ++i) {
        uint32_t cp = input[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < input.size() &&
            input[i + 1] >= 0xDC00 && input[i + 1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (input[++i] - 0xDC00);
        }
        if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

void LoadFxtFile(const std::string& path) {
    std::ifstream file(path);
    if (!file) return;
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        size_t split = line.find_first_of(" \t");
        if (split == std::string::npos || split == 0) continue;
        std::string key = UpperKey(line.substr(0, split));
        size_t valueStart = line.find_first_not_of(" \t", split);
        if (valueStart == std::string::npos) continue;
        g_gxtEntries[key] = Utf8ToUtf16(line.substr(valueStart));
    }
    logger->Info("CLEO: loaded FXT %s", path.c_str());
}

void ScanDirectory(const std::string& directory) {
    DIR* dir = opendir(directory.c_str());
    if (!dir) return;
    while (dirent* entry = readdir(dir)) {
        if (entry->d_name[0] == '.') continue;
        std::string path = JoinPath(directory, entry->d_name);
        if (HasExtension(entry->d_name, ".fxt")) {
            g_fxtPaths.push_back(path);
            continue;
        }
        bool csa = HasExtension(entry->d_name, ".csa");
        bool csi = HasExtension(entry->d_name, ".csi");
        if (!csa && !csi) continue;
        bool duplicate = false;
        for (const ScriptFile& existing : g_scripts) {
            if (existing.path == path) { duplicate = true; break; }
        }
        if (duplicate) continue;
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
        script.invokable = csi;
        script.size = static_cast<size_t>(st.st_size);
        script.code.reset(new (std::nothrow) uint8_t[script.size + 16]());
        if (!script.code) continue;
        file.read(reinterpret_cast<char*>(script.code.get()), static_cast<std::streamsize>(script.size));
        if (!file || static_cast<size_t>(file.gcount()) != script.size) {
            logger->Print(LogP_Warn, "CLEO: failed reading %s", path.c_str());
            continue;
        }
        g_scripts.emplace_back(std::move(script));
    }
    closedir(dir);
}

void ScanScripts() {
    g_scripts.clear();
    g_autostart.clear();
    g_fxtPaths.clear();
    g_gxtEntries.clear();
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

    // The original CLEO Android menu is itself a compiled .csi-style script.
    // Keep its bytecode intact so the 0DF2 menu is created by CLEO's own script,
    // rather than by a separate hard-coded launcher.
    ScriptFile menuScript;
    menuScript.name = "__cleo_menu.csa";
    menuScript.autoStart = true;
    menuScript.size = sizeof(core::sa_menu_script);
    menuScript.code.reset(new (std::nothrow) uint8_t[menuScript.size + 16]());
    if (menuScript.code) {
        memcpy(menuScript.code.get(), core::sa_menu_script, menuScript.size);
        g_scripts.emplace_back(std::move(menuScript));
    } else {
        logger->Error("CLEO: could not allocate the original CLEO menu script");
    }

    std::sort(g_scripts.begin(), g_scripts.end(), [](const ScriptFile& a, const ScriptFile& b) {
        return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    // Built-in Instant Mission Skip menu action occupies CSI_0 (top of page 1)
    // so it is always accessible without modifying the embedded menu script or swipe logic.
    ScriptFile skipEntry;
    skipEntry.name = "__builtin_skip_mission";
    skipEntry.invokable = true;
    skipEntry.builtInSkipMission = true;
    skipEntry.invokableId = 0;
    skipEntry.displayName = "SKIP MISSION";
    g_scripts.insert(g_scripts.begin(), std::move(skipEntry));
    g_gxtEntries["CSI_0"] = Utf8ToUtf16("SKIP MISSION");

    g_menuScriptIndex = -1;
    int invokableId = 1;
    for (size_t i = 0; i < g_scripts.size(); ++i) {
        ScriptFile& script = g_scripts[i];
        if (script.builtInSkipMission) continue;
        // Never put a script with a missing/empty bytecode buffer into either
        // the auto-start queue or the CSI list. StartNewScript dereferences its
        // first argument immediately on this game build.
        if (!script.code || script.size == 0 || script.size > kMaxScriptBytes) {
            logger->Print(LogP_Warn,
                          "CLEO: excluded invalid script %s (code=%p size=%zu)",
                          script.name.c_str(), script.code.get(), script.size);
            continue;
        }
        if (script.name == "__cleo_menu.csa") g_menuScriptIndex = static_cast<int>(i);
        if (script.autoStart) g_autostart.push_back(i);
        if (script.invokable) {
            script.invokableId = invokableId++;
            script.displayName = DecorateCsiName(script.name);
            char key[32];
            snprintf(key, sizeof(key), "CSI_%d", script.invokableId);
            g_gxtEntries[UpperKey(key)] = Utf8ToUtf16(script.displayName);
        }
    }
    // Load user FXT files after generating default CSI_n entries so an explicit
    // FXT definition can override user script labels, while preserving CSI_0.
    for (const std::string& path : g_fxtPaths) LoadFxtFile(path);
    g_gxtEntries["CSI_0"] = Utf8ToUtf16("SKIP MISSION");
    logger->Info("CLEO: discovered %u scripts (%d invokable, %u auto-start); %u FXT files",
                 static_cast<unsigned>(g_scripts.size()), invokableId, static_cast<unsigned>(g_autostart.size()),
                 static_cast<unsigned>(g_fxtPaths.size()));
}

size_t ReadableBytes(const void* address, size_t wanted);

size_t IdleScriptCount() {
    if (!g_idleScriptsHead || ReadableBytes(g_idleScriptsHead, sizeof(RunningScript*)) < sizeof(RunningScript*)) {
        return 0;
    }
    size_t count = 0;
    RunningScript* current = *g_idleScriptsHead;
    while (current && count < kMaxGameScriptThreads) {
        if (ReadableBytes(current, sizeof(RunningScript)) < sizeof(RunningScript)) break;
        ++count;
        current = static_cast<RunningScript*>(current->next);
    }
    return count;
}

bool HasIdleScriptSlot() {
    return IdleScriptCount() > 0;
}

bool HasActiveGameScripts() {
    if (!g_activeScriptsHead || ReadableBytes(g_activeScriptsHead, sizeof(RunningScript*)) < sizeof(RunningScript*)) {
        return false;
    }
    RunningScript* head = *g_activeScriptsHead;
    return head && ReadableBytes(head, sizeof(RunningScript)) >= sizeof(RunningScript);
}

bool StartScript(size_t index) {
    if (index >= g_scripts.size() || !g_startScript || !g_idleScriptsHead) return false;
    ScriptFile& file = g_scripts[index];
    if (file.builtInSkipMission) return false;
    // Defensive boundary: the supported game's StartNewScript crashes on a
    // null bytecode pointer instead of rejecting it. Keep this check here even
    // though ScanScripts filters invalid entries before scheduling them.
    if (!file.code || file.size == 0 || file.size > kMaxScriptBytes) {
        logger->Print(LogP_Error,
                      "CLEO: refused to start %s at index %zu: invalid bytecode (code=%p size=%zu)",
                      file.name.c_str(), index, file.code.get(), file.size);
        return false;
    }
    if (file.thread) {
        if (*reinterpret_cast<uint8_t*>(static_cast<uint8_t*>(file.thread) + 0x114) != 0) return true;
        file.thread = nullptr;
    }
    // The no-index GTA SA overload dereferences pIdleScripts without checking it.
    // The caller can exhaust the game's fixed 96-thread pool, especially when
    // several .csa files are queued for autostart. Never call it with no idle slot.
    const size_t idleCount = IdleScriptCount();
    if (idleCount == 0) {
        logger->Print(LogP_Warn, "CLEO: deferred %s: GTA SA has no idle script threads available",
                      file.name.c_str());
        return false;
    }
    uint8_t* const code = file.code.get();
    logger->Info("CLEO: starting %s (code=%p size=%zu idleThreads=%zu)",
                 file.name.c_str(), code, file.size, idleCount);
    uint8_t* thread = g_startScript(code);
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
    file.everStarted = true;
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

size_t ReadableBytes(const void* address, size_t wanted) {
    if (!address || wanted == 0) return 0;
    const uintptr_t begin = reinterpret_cast<uintptr_t>(address);
    FILE* maps = fopen("/proc/self/maps", "r");
    if (!maps) return 0;
    char line[512];
    size_t available = 0;
    while (fgets(line, sizeof(line), maps)) {
        unsigned long long low = 0, high = 0;
        char permissions[5] = {};
        if (sscanf(line, "%llx-%llx %4s", &low, &high, permissions) != 3) continue;
        if (permissions[0] == 'r' && begin >= low && begin < high) {
            available = static_cast<size_t>(std::min<uintptr_t>(wanted, static_cast<uintptr_t>(high) - begin));
            break;
        }
    }
    fclose(maps);
    return available;
}

const uint8_t* ResolveScriptDataAddress(uint32_t rawAddress) {
    if (!rawAddress) return nullptr;
    if (g_scriptSpace) {
        const uint32_t baseLow = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g_scriptSpace));
        const uint32_t offset = rawAddress - baseLow;
        if (offset < kScriptSpaceSize) return g_scriptSpace + offset;
        if (rawAddress < kScriptSpaceSize) return g_scriptSpace + rawAddress;
    }
    for (const ScriptFile& file : g_scripts) {
        const uint32_t baseLow = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(file.code.get()));
        const uint32_t offset = rawAddress - baseLow;
        if (offset < file.size) return file.code.get() + offset;
    }
    const uint8_t* candidate = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(rawAddress));
    return ReadableBytes(candidate, 1) ? candidate : nullptr;
}

bool ReadBoundedCString(const uint8_t*& cursor, std::string& output, size_t maxLength = 512) {
    output.clear();
    size_t readable = ReadableBytes(cursor, maxLength + 1);
    if (!readable) return false;
    const void* terminator = memchr(cursor, 0, readable);
    if (!terminator) return false;
    const size_t length = static_cast<const uint8_t*>(terminator) - cursor;
    output.assign(reinterpret_cast<const char*>(cursor), length);
    cursor += length + 1;
    return true;
}

uint16_t* HookTextGet(void* self, const char* key) {
    if (self) g_textHandle = self;
    if (key && *key) {
        auto it = g_gxtEntries.find(UpperKey(key));
        if (it != g_gxtEntries.end() && !it->second.empty())
            return it->second.data();
    }
    return g_originalTextGet ? g_originalTextGet(self, key) : nullptr;
}

bool ReadNextArgument(RunningScript* script, uint8_t*& cursor, int32_t& value, int32_t** variable = nullptr) {
    Argument arg = ReadArgument(script, cursor, variable != nullptr);
    if (!arg.valid) return false;
    cursor = arg.next;
    value = arg.value;
    if (variable) {
        if (!arg.variable) return false;
        *variable = arg.variable;
    }
    return true;
}

bool StopMalformedCleoOpcode(RunningScript* script, uint16_t opcode) {
    logger->Print(LogP_Warn, "CLEO: malformed opcode %04X in %.8s; stopping that script", opcode, script->name);
    if (g_shutdownScript) g_shutdownScript(script);
    return false;
}

bool HandleCleoMenuOpcode(RunningScript* script, uint16_t opcode) {
    uint8_t* cursor = script->currentIP + 2;
    int32_t first = 0, second = 0, third = 0, fourth = 0;
    int32_t* output = nullptr;

    switch (opcode) {
        case 0x0DD0: { // get_label_addr
            if (!ReadNextArgument(script, cursor, first, &output) ||
                !ReadNextArgument(script, cursor, second))
                return StopMalformedCleoOpcode(script, opcode);
            const int32_t signedOffset = second;
            const uintptr_t base = reinterpret_cast<uintptr_t>(script->baseIP);
            const uintptr_t address = signedOffset >= 0
                ? base + static_cast<uint32_t>(signedOffset)
                : base - static_cast<int64_t>(signedOffset);
            *output = static_cast<int32_t>(static_cast<uint32_t>(address));
            script->currentIP = cursor;
            return true;
        }
        case 0x0DDC: { // set_mutex_var
            if (!ReadNextArgument(script, cursor, first) ||
                !ReadNextArgument(script, cursor, second))
                return StopMalformedCleoOpcode(script, opcode);
            g_mutexVars[static_cast<uint32_t>(first)] = static_cast<uint32_t>(second);
            script->currentIP = cursor;
            return true;
        }
        case 0x0DDD: { // get_mutex_var
            if (!ReadNextArgument(script, cursor, first, &output) ||
                !ReadNextArgument(script, cursor, second))
                return StopMalformedCleoOpcode(script, opcode);
            auto it = g_mutexVars.find(static_cast<uint32_t>(second));
            *output = it == g_mutexVars.end() ? 0 : static_cast<int32_t>(it->second);
            script->currentIP = cursor;
            return true;
        }
        case 0x0DF0: // show_menu_open_arrow
                    script->currentIP = cursor;
            return true;
        case 0x0DF1: // hide_menu_open_arrow
            cleomenu::HideOpenArrow();
            script->currentIP = cursor;
            return true;
        case 0x0DF2: { // create_menu
            if (!ReadNextArgument(script, cursor, first) || !ReadNextArgument(script, cursor, second))
                return StopMalformedCleoOpcode(script, opcode);
            const uint8_t* data = ResolveScriptDataAddress(static_cast<uint32_t>(first));
            if (!data || ReadableBytes(data, 4) < 4)
                return StopMalformedCleoOpcode(script, opcode);
            const uint8_t flags = data[0];
            data += 4; // flags byte plus the three reserved bytes in CLEO's menu descriptor
            std::string title, closeLabel;
            if (!ReadBoundedCString(data, title) || !ReadBoundedCString(data, closeLabel))
                return StopMalformedCleoOpcode(script, opcode);
            std::vector<std::string> items;
            const int requested = std::max(0, std::min(second, 256));
            for (int i = 0; i < requested; ++i) {
                std::string rawLabel;
                if (!ReadBoundedCString(data, rawLabel, 1024)) break;
                std::string label = rawLabel;
                if (flags & 0x01) {
                    auto gxt = g_gxtEntries.find(UpperKey(rawLabel));
                    if (gxt != g_gxtEntries.end()) {
                        std::vector<uint16_t> wide = gxt->second;
                        if ((flags & 0x02) && wide.size() > 20) wide.resize(20);
                        label = Utf16ToUtf8(wide);
                    } else if (g_originalTextGet && g_textHandle) {
                        uint16_t* stock = g_originalTextGet(g_textHandle, rawLabel.c_str());
                        if (stock) {
                            std::vector<uint16_t> wide;
                            for (size_t n = 0; n < 512 && stock[n]; ++n) wide.push_back(stock[n]);
                            if ((flags & 0x02) && wide.size() > 20) wide.resize(20);
                            label = Utf16ToUtf8(wide);
                        }
                    }
                }
                items.push_back(label);
            }
            cleomenu::CreateCustom(title, closeLabel, items);
            script->currentIP = cursor;
            return true;
        }
        case 0x0DF3: // delete_menu
            cleomenu::Close();
            script->currentIP = cursor;
            return true;
        case 0x0DF4: // %1d% = get_menu_touched_item_index %2d%
            if (!ReadNextArgument(script, cursor, first, &output) ||
                !ReadNextArgument(script, cursor, second))
                return StopMalformedCleoOpcode(script, opcode);
            *output = cleomenu::GetTouchedItemIndex(static_cast<uint32_t>(std::max(0, second)));
            script->currentIP = cursor;
            return true;
        case 0x0DF5: // set_menu_active_item_index
            if (!ReadNextArgument(script, cursor, first))
                return StopMalformedCleoOpcode(script, opcode);
            cleomenu::SetActiveItemIndex(first);
            script->currentIP = cursor;
            return true;
        case 0x0DF6: // %1d% = get_menu_active_item_index
            if (!ReadNextArgument(script, cursor, first, &output))
                return StopMalformedCleoOpcode(script, opcode);
            *output = cleomenu::GetActiveItemIndex();
            script->currentIP = cursor;
            return true;
        case 0x0DEE: { // %1d%, %2d% = invokable_script_stats
            int32_t* pageCount = nullptr;
            if (!ReadNextArgument(script, cursor, first, &output) ||
                !ReadNextArgument(script, cursor, second, &pageCount))
                return StopMalformedCleoOpcode(script, opcode);
            int count = 0;
            for (const ScriptFile& file : g_scripts) if (file.invokable) ++count;
            *output = count;
            *pageCount = count / 12 + 1; // matches the Android CLEO script-menu contract
            script->currentIP = cursor;
            return true;
        }
        case 0x0DEF: { // %1d% = start_invokable_script %2d%
            if (!ReadNextArgument(script, cursor, first, &output) ||
                !ReadNextArgument(script, cursor, second))
                return StopMalformedCleoOpcode(script, opcode);
            ScriptFile* selected = nullptr;
            size_t selectedIndex = 0;
            for (size_t i = 0; i < g_scripts.size(); ++i) {
                if (g_scripts[i].invokable && g_scripts[i].invokableId == second) {
                    selected = &g_scripts[i];
                    selectedIndex = i;
                    break;
                }
            }
            if (!selected) *output = -1;
            else if (selected->builtInSkipMission) {
                g_skipMissionRequested.store(true);
                logger->Info("CLEO: SKIP MISSION selected from menu (id=%d)", second);
                *output = 0;
            } else {
                bool running = false;
                if (selected->thread) {
                    running = static_cast<RunningScript*>(selected->thread)->isActive != 0;
                    if (!running) selected->thread = nullptr;
                }
                if (running) *output = 2;
                else {
                    const bool restarted = selected->everStarted;
                    *output = StartScript(selectedIndex) ? (restarted ? 1 : 0) : -1;
                }
            }
            script->currentIP = cursor;
            return true;
        }
        case 0x0DE0: // get_touch_point_state
            if (!ReadNextArgument(script, cursor, first, &output) ||
                !ReadNextArgument(script, cursor, second) || !ReadNextArgument(script, cursor, third))
                return StopMalformedCleoOpcode(script, opcode);
            *output = cleomenu::PointTouchedTimed(static_cast<uint32_t>(second),
                                                   static_cast<uint32_t>(std::max(0, third))) ? 1 : 0;
            script->currentIP = cursor;
            return true;
        case 0x0DE1: // get_touch_slide_state
            if (!ReadNextArgument(script, cursor, first, &output) ||
                !ReadNextArgument(script, cursor, second) || !ReadNextArgument(script, cursor, third) ||
                !ReadNextArgument(script, cursor, fourth))
                return StopMalformedCleoOpcode(script, opcode);
            {
                int32_t fifth = 0;
                if (!ReadNextArgument(script, cursor, fifth))
                    return StopMalformedCleoOpcode(script, opcode);
                *output = cleomenu::PointSlideDone(static_cast<uint32_t>(second), static_cast<uint32_t>(third),
                    static_cast<uint32_t>(std::max(0, fourth)), static_cast<uint32_t>(std::max(0, fifth))) ? 1 : 0;
            }
            script->currentIP = cursor;
            return true;
        case 0x0DE2: // get_menu_button_state
            if (!ReadNextArgument(script, cursor, first, &output))
                return StopMalformedCleoOpcode(script, opcode);
            *output = cleomenu::MenuButtonState() ? 1 : 0;
            script->currentIP = cursor;
            return true;
        case 0x0DE3: // get_menu_button_pressed
            if (!ReadNextArgument(script, cursor, first, &output) || !ReadNextArgument(script, cursor, second))
                return StopMalformedCleoOpcode(script, opcode);
            *output = cleomenu::MenuButtonPressedTimed(static_cast<uint32_t>(std::max(0, second))) ? 1 : 0;
            script->currentIP = cursor;
            return true;
        case 0x0DE4: // PSP control input is not present on Android
            if (!ReadNextArgument(script, cursor, first, &output) || !ReadNextArgument(script, cursor, second))
                return StopMalformedCleoOpcode(script, opcode);
            *output = 0;
            script->currentIP = cursor;
            return true;
        case 0x0DE5: // PSP control pressed input is not present on Android
            if (!ReadNextArgument(script, cursor, first, &output) ||
                !ReadNextArgument(script, cursor, second) || !ReadNextArgument(script, cursor, third))
                return StopMalformedCleoOpcode(script, opcode);
            *output = 0;
            script->currentIP = cursor;
            return true;
        default:
            return false;
    }
}

bool HandleTouchKeyOpcode(RunningScript* script, uint16_t opcode) {
    // CLEO's Android menu script encodes key-touch tests as 00E1/80E1 followed by the
    // legacy 0304,04 point-parameter pattern. Keep the bytecode's six-byte layout intact.
    uint16_t parameterMarker = 0;
    memcpy(&parameterMarker, script->currentIP + 2, sizeof(parameterMarker));
    if ((opcode != 0x00E1 && opcode != 0x80E1) ||
        parameterMarker != 0x0304 || script->currentIP[4] != 0x04) return false;
    const uint32_t point = script->currentIP[5];
    script->notFlag = (opcode == 0x80E1) ? 1 : 0;
    const bool touched = cleomenu::PointTouched(point);
    if (g_updateCompareFlag) g_updateCompareFlag(script, touched ? 1 : 0);
    else script->condResult = touched ? 1 : 0;
    script->currentIP += 6;
    return true;
}

bool IsManagedScriptThread(const RunningScript* thread) {
    if (!thread || thread->isExternal == 0 || !thread->baseIP) return false;
    for (const ScriptFile& file : g_scripts) {
        if (file.thread == thread && file.code.get() == thread->baseIP) return true;
    }
    return false;
}

int8_t HookProcessOneCommand(RunningScript* script) {
    if (!script || !script->currentIP) return g_originalProcessOneCommand ? g_originalProcessOneCommand(script) : 0;
    // This hook is process-wide. CLEO extensions must never be applied to GTA's story,
    // mission, or another mod's script threads.
    if (!IsManagedScriptThread(script))
        return g_originalProcessOneCommand ? g_originalProcessOneCommand(script) : 0;
    uint16_t opcode = 0;
    memcpy(&opcode, script->currentIP, sizeof(opcode));

    if (HandleTouchKeyOpcode(script, opcode)) return 1;
    if (HandleCleoMenuOpcode(script, opcode)) return 1;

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
    if ((opcode >= 0x0A8E && opcode <= 0x0AFF) ||
        (opcode >= 0x0DD0 && opcode <= 0x0DDF) ||
        (opcode >= 0x0DE0 && opcode <= 0x0DE5) ||
        (opcode >= 0x0DEE && opcode <= 0x0DF6)) {
        logger->Print(LogP_Warn, "CLEO: opcode %04X is not implemented yet; stopping script %.8s", opcode, script->name);
        if (g_shutdownScript) g_shutdownScript(script);
        return 0;
    }
    return g_originalProcessOneCommand ? g_originalProcessOneCommand(script) : 0;
}

void ExecuteInstantMissionSkip() {
    if (!g_activeScriptsHead ||
        ReadableBytes(g_activeScriptsHead, sizeof(RunningScript*)) < sizeof(RunningScript*)) {
        logger->Print(LogP_Warn, "CLEO: SKIP MISSION unavailable (pActiveScripts unresolved)");
        cleomenu::ShowStatusMessage("SKIP UNAVAILABLE");
        return;
    }

    bool onMissionKnown = false;
    int32_t onMissionVal = 0;
    if (g_onAMissionFlag && g_scriptSpace &&
        ReadableBytes(g_onAMissionFlag, sizeof(uint16_t)) >= sizeof(uint16_t)) {
        const uint16_t flagOffset = *g_onAMissionFlag;
        if (flagOffset + sizeof(int32_t) <= kScriptSpaceSize &&
            ReadableBytes(g_scriptSpace + flagOffset, sizeof(int32_t)) >= sizeof(int32_t)) {
            memcpy(&onMissionVal, g_scriptSpace + flagOffset, sizeof(onMissionVal));
            onMissionKnown = true;
        }
    }

    RunningScript* mission = nullptr;
    RunningScript* cur = *g_activeScriptsHead;
    size_t walked = 0;
    while (cur && walked < kMaxGameScriptThreads) {
        if (ReadableBytes(cur, sizeof(RunningScript)) < sizeof(RunningScript)) break;
        if (cur->isActive != 0 && cur->isMission != 0 && !IsManagedScriptThread(cur)) {
            mission = cur;
            break;
        }
        cur = static_cast<RunningScript*>(cur->next);
        ++walked;
    }

    if (!mission || (onMissionKnown && onMissionVal == 0)) {
        logger->Info("CLEO: SKIP MISSION ignored: no active mission (thread=%p onMissionKnown=%d onMission=%d walked=%zu)",
                     mission, onMissionKnown, onMissionVal, walked);
        cleomenu::ShowStatusMessage("NO ACTIVE MISSION");
        return;
    }

    if (g_cutsceneRunning && ReadableBytes(g_cutsceneRunning, 1) >= 1 && *g_cutsceneRunning != 0) {
        logger->Info("CLEO: SKIP MISSION deferred/refused: cutscene active (mission=%.8s)", mission->name);
        cleomenu::ShowStatusMessage("WAIT FOR CUTSCENE");
        return;
    }

    if (mission->wastedOrBusted != 0) {
        logger->Info("CLEO: SKIP MISSION refused: mission %.8s is already wasted/busted", mission->name);
        cleomenu::ShowStatusMessage("MISSION FAILED - RETRY FIRST");
        return;
    }

    if (mission->sp == 0 || mission->sp > 8) {
        logger->Info("CLEO: SKIP MISSION refused: mission %.8s in transition/cleanup (sp=%u)",
                     mission->name, static_cast<unsigned>(mission->sp));
        cleomenu::ShowStatusMessage("WAIT FOR MISSION TRANSITION");
        return;
    }

    if (!mission->baseIP || !mission->currentIP || !mission->stack[0]) {
        logger->Print(LogP_Warn, "CLEO: SKIP MISSION refused: invalid pointers in %.8s (base=%p ip=%p stack0=%p)",
                      mission->name, mission->baseIP, mission->currentIP, mission->stack[0]);
        cleomenu::ShowStatusMessage("SKIP UNAVAILABLE");
        return;
    }

    const size_t readableBlock = ReadableBytes(mission->baseIP, missionskip::kMissionBlockSize);
    if (readableBlock < 32) {
        logger->Print(LogP_Warn, "CLEO: SKIP MISSION refused: unreadable mission block %p (readable=%zu)",
                      mission->baseIP, readableBlock);
        cleomenu::ShowStatusMessage("SKIP UNAVAILABLE");
        return;
    }

    if (mission->stack[0] < mission->baseIP ||
        mission->stack[0] >= mission->baseIP + readableBlock) {
        logger->Print(LogP_Warn, "CLEO: SKIP MISSION refused: stack[0] %p outside mission block [%p, +%zu)",
                      mission->stack[0], mission->baseIP, readableBlock);
        cleomenu::ShowStatusMessage("WAIT FOR MISSION TRANSITION");
        return;
    }

    const missionskip::PassBlockMatch match =
        missionskip::FindMissionPassedEntry(mission->baseIP, readableBlock);
    if (!match.found || match.entryOffset + 2 > readableBlock) {
        const ptrdiff_t curOff = mission->currentIP - mission->baseIP;
        logger->Print(LogP_Warn,
                      "CLEO: SKIP MISSION unavailable for %.8s (no verified pass block; ipOff=%td sp=%u blockSize=%zu)",
                      mission->name, curOff, static_cast<unsigned>(mission->sp), readableBlock);
        cleomenu::ShowStatusMessage("SKIP UNAVAILABLE FOR MISSION");
        return;
    }

    const ptrdiff_t oldIpOffset = mission->currentIP - mission->baseIP;
    const ptrdiff_t stack0Offset = mission->stack[0] - mission->baseIP;
    const uint16_t oldSp = mission->sp;

    mission->currentIP = mission->baseIP + match.entryOffset;
    mission->sp = 1;
    mission->wakeTime = 0;
    mission->logicalOp = 0;
    mission->notFlag = 0;
    mission->wastedOrBusted = 0;
    mission->condResult = 0;

    logger->Info("CLEO: SKIP MISSION redirected %.8s (gxt=%s anchor=%u usedLabel=%d) ip %td -> %zu, sp %u -> 1, stack0=%td",
                 mission->name,
                 match.missionGxtKey.empty() ? "<none>" : match.missionGxtKey.c_str(),
                 static_cast<unsigned>(match.anchorKind),
                 match.usedLabelTarget ? 1 : 0,
                 oldIpOffset, match.entryOffset,
                 static_cast<unsigned>(oldSp), stack0Offset);
    cleomenu::ShowStatusMessage("SKIPPING MISSION...");
}

void RunScriptVmTasks() {
    if (!g_runtimeReady.load()) return;
    static thread_local bool inVmTasks = false;
    if (inVmTasks) return;
    inVmTasks = true;

    RefreshScriptStates();

    if (g_skipMissionRequested.exchange(false)) {
        ExecuteInstantMissionSkip();
    }

    if (g_nextAutoStart < g_autostart.size() &&
        NowMs() >= g_runtimeStartMs + 3000 &&
        HasActiveGameScripts()) {
        while (g_nextAutoStart < g_autostart.size()) {
            if (!HasIdleScriptSlot()) {
                if (!g_idleExhaustionLogged.exchange(true)) {
                    logger->Print(LogP_Warn,
                                  "CLEO: autostart paused: no idle GTA script threads (%zu scripts remain)",
                                  g_autostart.size() - g_nextAutoStart);
                }
                break;
            }
            g_idleExhaustionLogged.store(false);
            StartScript(g_autostart[g_nextAutoStart++]);
        }
    }

    int pending = g_pendingStart.exchange(-1);
    if (pending >= 0) {
        if (HasActiveGameScripts() && HasIdleScriptSlot()) {
            g_idleExhaustionLogged.store(false);
            StartScript(static_cast<size_t>(pending));
        } else {
            g_pendingStart.store(pending);
        }
    }

    inVmTasks = false;
}

void HookScriptsProcess() {
    if (g_originalScriptsProcess) g_originalScriptsProcess();
    RunScriptVmTasks();
}

void HookProcess(RunningScript* script) {
    if (g_originalProcess) g_originalProcess(script);
    if (!g_scriptsProcessHooked.load()) {
        RunScriptVmTasks();
    }
}

float Width() {
    if (g_rsGlobal) {
        int32_t value = 0;
        memcpy(&value, g_rsGlobal + 4, sizeof(value));
        if (value > 0) return static_cast<float>(value);
    }
    const float value = g_screenWidth ? static_cast<float>(g_screenWidth()) : 0.0f;
    return value > 0.0f ? value : 1920.0f;
}
float Height() {
    if (g_rsGlobal) {
        int32_t value = 0;
        memcpy(&value, g_rsGlobal + 8, sizeof(value));
        if (value > 0) return static_cast<float>(value);
    }
    const float value = g_screenHeight ? static_cast<float>(g_screenHeight()) : 0.0f;
    return value > 0.0f ? value : 1080.0f;
}

// Input events use GTA's windowSize, matching CLEO Android's original
// AND_TouchEvent hook. Keep this separate from the menu renderer dimensions.
float TouchWidth() {
    return g_windowSize && g_windowSize[0] ? static_cast<float>(g_windowSize[0]) : Width();
}
float TouchHeight() {
    return g_windowSize && g_windowSize[1] ? static_cast<float>(g_windowSize[1]) : Height();
}

void MenuDrawPoly(float tlx, float tly, float trx, float try_,
                  float blx, float bly, float brx, float bry,
                  const cleomenu::Colour& colour) {
    if (!g_drawPolygon) return;
    const Colour rgba{colour.r, colour.g, colour.b, colour.a};
    g_drawPolygon(tlx * Width(), tly * Height(), trx * Width(), try_ * Height(),
                  blx * Width(), bly * Height(), brx * Width(), bry * Height(), &rgba);
}

void MenuDrawText(const char* value, float x, float y, cleomenu::Align align,
                  float scaleX, float scaleY, const cleomenu::Colour& colour,
                  cleomenu::Style style) {
    if (!g_printString || !g_setFontStyle || !g_fontDetails) return;
    std::vector<uint16_t> converted = Utf8ToUtf16(value ? value : "");
    uint8_t saved[0x40];
    memcpy(saved, g_fontDetails, sizeof(saved));

    uint8_t styleValue = 2;
    if (style == cleomenu::Style::Classic) {
        styleValue = 3;
        scaleX *= 1.9f;
        scaleY *= 1.5f;
    } else if (style == cleomenu::Style::Simple) {
        styleValue = 2;
        scaleX *= 1.4f;
        scaleY *= 1.3f;
    } else {
        styleValue = 0;
    }
    g_setFontStyle(styleValue);

    g_fontDetails[0x18] = align == cleomenu::Align::Left;
    g_fontDetails[0x19] = align == cleomenu::Align::Center;
    g_fontDetails[0x1A] = align == cleomenu::Align::Right;
    memcpy(g_fontDetails + 0x04, &scaleX, sizeof(scaleX));
    memcpy(g_fontDetails + 0x08, &scaleY, sizeof(scaleY));
    const Colour rgba{colour.r, colour.g, colour.b, colour.a};
    memcpy(g_fontDetails, &rgba, sizeof(rgba));
    g_fontDetails[0x1B] = 0; // background
    g_fontDetails[0x1D] = 1; // proportional
    g_fontDetails[0x1F] = 0; // flash
    g_fontDetails[0x36] = 1; // drop shadow
    const uint32_t dropColour = 0xFF000000;
    memcpy(g_fontDetails + 0x37, &dropColour, sizeof(dropColour));
    g_fontDetails[0x3B] = 0;
    g_fontDetails[0x3C] = 0;

    g_printString(x * Width(), y * Height(), reinterpret_cast<int16_t*>(converted.data()));
    memcpy(g_fontDetails, saved, sizeof(saved));
}

void RefreshScriptStates() {
    for (ScriptFile& script : g_scripts) {
        if (!script.thread) continue;
        RunningScript* thread = static_cast<RunningScript*>(script.thread);
        if (thread->isActive == 0) script.thread = nullptr;
    }
}

void DrawMenu() {
    if (!g_runtimeReady.load()) return;
    cleomenu::Draw(MenuDrawPoly, MenuDrawText);
}

void (*g_originalHudDraw)() = nullptr;
void (*g_originalAfterFade)() = nullptr;
void HookHudDrawImpl() {
    if (g_originalHudDraw) g_originalHudDraw();
    DrawMenu();
}
void HookAfterFadeImpl() {
    if (g_originalAfterFade) g_originalAfterFade();
    DrawMenu();
}

void HookTick(float dt) {
    if (g_originalTick) g_originalTick(dt);
    // Script startup and mission-skip transitions execute on the script VM tick
    // (CTheScripts::Process / CRunningScript::Process), never from OS_ApplicationTick,
    // to avoid racing CTheScripts initialization or touching pIdleScripts mid-load.
}

void HookTouch(int type, int id, int x, int y) {
    cleomenu::Touch(type, id, x, y, TouchWidth(), TouchHeight());
    if (g_originalTouch) g_originalTouch(type, id, x, y);
}

void HookKeyboard(bool pressed, int32_t id, int32_t value, bool isGamepad) {
    if (id == 8 && !isGamepad) cleomenu::MenuButtonEvent(pressed);
    if (g_originalKeyboard) g_originalKeyboard(pressed, id, value, isGamepad);
}

bool ResolveRuntime() {
    g_startScript = Resolve<StartScriptFn>("_ZN11CTheScripts14StartNewScriptEPh");
    g_idleScriptsHead = reinterpret_cast<RunningScript**>(
        GameSymbol("_ZN11CTheScripts12pIdleScriptsE"));
    g_activeScriptsHead = reinterpret_cast<RunningScript**>(
        GameSymbol("_ZN11CTheScripts14pActiveScriptsE"));
    g_onAMissionFlag = reinterpret_cast<uint16_t*>(
        GameSymbol("_ZN11CTheScripts13OnAMissionFlagE"));
    g_missionBlock = reinterpret_cast<uint8_t*>(
        GameSymbol("_ZN11CTheScripts12MissionBlockE"));
    g_cutsceneRunning = reinterpret_cast<uint8_t*>(
        GameSymbol("_ZN12CCutsceneMgr10ms_runningE"));
    g_localVariable = Resolve<LocalVariableFn>("_ZN14CRunningScript25GetPointerToLocalVariableEj");
    g_shutdownScript = Resolve<ShutdownScriptFn>("_ZN14CRunningScript18ShutdownThisScriptEv");
    g_updateCompareFlag = Resolve<UpdateCompareFlagFn>("_ZN14CRunningScript17UpdateCompareFlagEh");
    g_scriptSpace = reinterpret_cast<uint8_t*>(GameSymbol("_ZN11CTheScripts11ScriptSpaceE"));
    g_drawPolygon = Resolve<DrawPolygonFn>("_ZN9CSprite2d13Draw2DPolygonEffffffffRK5CRGBA");
    g_fontDetails = reinterpret_cast<uint8_t*>(GameSymbol("_ZN5CFont7DetailsE"));
    g_rsGlobal = reinterpret_cast<uint8_t*>(GameSymbol("RsGlobal"));
    g_windowSize = reinterpret_cast<uint32_t*>(GameSymbol("windowSize"));
    g_printString = Resolve<PrintStringFn>("_ZN5CFont11PrintStringEffPs");
    g_setFontStyle = Resolve<SetFontStyleFn>("_ZN5CFont12SetFontStyleEh");
    g_screenWidth = Resolve<ScreenFn>("_Z17OS_ScreenGetWidthv");
    g_screenHeight = Resolve<ScreenFn>("_Z18OS_ScreenGetHeightv");
    const bool idleListOk = g_idleScriptsHead != nullptr;
    const bool vmOk = g_startScript && g_localVariable && g_scriptSpace && idleListOk;
    const bool dimensionsOk = g_rsGlobal || (g_screenWidth && g_screenHeight);
    const bool drawOk = g_drawPolygon && g_fontDetails && g_printString && g_setFontStyle && dimensionsOk;
    logger->Info("CLEO: original menu renderer vm=%d idleList=%d activeList=%d onMission=%d missionBlock=%d cutscene=%d draw=%d polygon=%d fontDetails=%d print=%d style=%d RsGlobal=%d windowSize=%d screen=%d/%d",
                 vmOk, idleListOk, !!g_activeScriptsHead, !!g_onAMissionFlag, !!g_missionBlock,
                 !!g_cutsceneRunning, drawOk, !!g_drawPolygon, !!g_fontDetails, !!g_printString,
                 !!g_setFontStyle, !!g_rsGlobal, !!g_windowSize, !!g_screenWidth, !!g_screenHeight);
    logger->Info("CLEO: vm symbols StartNewScript=%p pIdleScripts=%p pActiveScripts=%p ScriptSpace=%p OnAMissionFlag=%p MissionBlock=%p",
                 reinterpret_cast<void*>(g_startScript),
                 reinterpret_cast<void*>(g_idleScriptsHead),
                 reinterpret_cast<void*>(g_activeScriptsHead),
                 reinterpret_cast<void*>(g_scriptSpace),
                 reinterpret_cast<void*>(g_onAMissionFlag),
                 reinterpret_cast<void*>(g_missionBlock));
    if (!idleListOk) logger->Error("CLEO: pIdleScripts symbol is missing; refusing unsafe script startup");
    if (!vmOk) logger->Error("CLEO: script VM symbol set is incomplete");
    if (!drawOk) logger->Error("CLEO: original CLEO menu drawing symbols are incomplete");
    return vmOk && drawOk;
}

}  // namespace

ON_MOD_LOAD() {
    logger->SetTag("CLEO64");
    const char* package = aml->GetCurrentGame();
    Dl_info selfInfo{};
    if (dladdr(reinterpret_cast<void*>(&VerifyTargetBuild), &selfInfo)) {
        logger->Info("CLEO 64-bit runtime (v0.2.0-ims) loading for %s from %s (base=%p)",
                     package ? package : "unknown game",
                     selfInfo.dli_fname ? selfInfo.dli_fname : "<unknown>",
                     selfInfo.dli_fbase);
    } else {
        logger->Info("CLEO 64-bit runtime (v0.2.0-ims) loading for %s",
                     package ? package : "unknown game");
    }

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
    // Rendering and touch are hard requirements for the built-in menu. Do not
    // report a successful load if either hook failed: that was masking the
    // exact failure mode (CLEO loaded, but no menu could ever appear/respond).
    // The original CLEO Android menu draws from CHud::Draw. Prefer that exact
    // render point; retain DrawAfterFade only as a target-build fallback.
    bool hudHooked = HookSymbol("_ZN4CHud4DrawEv", (void*)HookHudDrawImpl,
                                (void**)&g_originalHudDraw);
    if (!hudHooked || !g_originalHudDraw) {
        logger->Print(LogP_Warn, "CLEO: CHud::Draw unavailable; trying DrawAfterFade fallback");
        hudHooked = HookSymbol("_ZN4CHud13DrawAfterFadeEv", (void*)HookAfterFadeImpl,
                               (void**)&g_originalAfterFade);
    }
    const bool touchHooked = HookSymbol("_Z14AND_TouchEventiiii", (void*)HookTouch,
                                        (void**)&g_originalTouch);
    const bool hudOriginal = g_originalHudDraw || g_originalAfterFade;
    if (!hudHooked || !touchHooked || !hudOriginal || !g_originalTouch) {
        logger->Error("CLEO: original menu disabled; required HUD/touch hook unavailable (hud=%d touch=%d)",
                      hudHooked, touchHooked);
        return;
    }

    // Hook CTheScripts::Process (preferred) and CRunningScript::Process (fallback)
    // so CLEO script startup and Instant Mission Skip execute synchronously on the
    // game's script VM thread when active scripts are live.
    const bool scriptsProcessHooked = HookSymbol("_ZN11CTheScripts7ProcessEv", (void*)HookScriptsProcess,
                                                 (void**)&g_originalScriptsProcess);
    g_scriptsProcessHooked.store(scriptsProcessHooked && g_originalScriptsProcess != nullptr);
    const bool processHooked = HookSymbol("_ZN14CRunningScript7ProcessEv", (void*)HookProcess,
                                          (void**)&g_originalProcess);
    const bool tickHooked = HookSymbol("_Z18OS_ApplicationTickf", (void*)HookTick,
                                       (void**)&g_originalTick);
    const bool keyboardHooked = HookSymbol("_Z17AND_KeyboardEventbiib", (void*)HookKeyboard,
                                           (void**)&g_originalKeyboard);
    logger->Info("CLEO: hooks scriptsProcess=%d scriptProcess=%d tick=%d keyboard=%d",
                 g_scriptsProcessHooked.load(), processHooked, tickHooked, keyboardHooked);
    if (!g_scriptsProcessHooked.load() && (!processHooked || !g_originalProcess)) {
        logger->Error("CLEO: cannot schedule CLEO scripts safely; neither CTheScripts::Process nor CRunningScript::Process is hooked");
        return;
    }

    ScanScripts();
    if (g_menuScriptIndex < 0) {
        logger->Error("CLEO: embedded original CLEO menu script is unavailable");
        return;
    }
    g_runtimeStartMs = NowMs();
    cleomenu::ShowOpenArrow();
    // CLEO's GXT hook supplies CSI_n labels and strings loaded from user .fxt files.
    HookSymbol("_ZN5CText3GetEPKc", reinterpret_cast<void*>(HookTextGet),
               reinterpret_cast<void**>(&g_originalTextGet));
    g_runtimeReady.store(true);
    logger->Info("CLEO: ready; HUD renderer and touch input hooks are active");
    logger->Info("CLEO: display dimensions %.0fx%.0f; swipe down from the top-centre red OPEN CLEO MENU prompt",
                 Width(), Height());
}
