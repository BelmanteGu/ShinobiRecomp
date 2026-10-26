// NVN device (docs/NVN.md, phases N2-N3). Values come from what the game checks and from the SDK's own NVN driver
// (recompiled in sdk; NX_NVN_REAL=1 records where each of its procs lives, see nvn_trace.cpp).
#include <map>
#include <string>

#include <nx/game.h>
#include <nx/runtime.h>

namespace nx {

namespace {

// nvnDeviceGetInteger(const NVNdevice*, NVNdeviceInfo pname, int* value).
// Read out of the SDK 16.2 driver (sdk+451090: a jump table over pname 0..0x62, constants inline or from a second
// table at sdk+440c80; see docs/nvn/API.md). 0, 1 are the API version: Wonder requires major == 55 and
// minor >= 15 (main+5a7b48). The "provisional" ones are fields the real nvnDeviceInitialize fills in its device
// struct; their values are placeholders until that init is read.
const std::map<uint32_t, int32_t> kDeviceInfo = {
    {0, 0x37},
    {1, 0xf},
    {2, 0xe},
    {3, 0x10000},
    {4, 0x100},
    {5, 0x8},
    {6, 0x10},
    {7, 0x4},
    {8, 0x10},
    {9, 0x20},
    {10, 0x10},
    {11, 0x4},
    {12, 0x4},
    {13, 0x4},
    {14, 0x10},
    {15, 0x20},
    {16, 0x20},
    {17, 0x100},
    {18, 0x100},
    {19, 0x4},
    {20, 0x8},
    {21, 0x200},
    {22, 0x100},
    {23, 0x2},  // provisional: the driver reads [dev+0xb4]
    {24, 0x1000},  // provisional: the driver reads [dev+0xb4]*[dev+0xac]
    {25, 0x1000},
    {26, 0x20000},
    {27, 0x10},
    {28, 0x600},
    {29, 0x400},
    {30, 0x40},
    {31, 0x600},
    {32, 0xffff},
    {33, 0xffff},
    {34, 0xffff},
    {35, 0x8},
    {36, 0x100000},
    {37, 0x1000},
    {38, 0x10},
    {39, 0x1000},
    {40, 0x1},
    {41, 0x1},
    {42, 0x1},
    {43, 0x40000},  // provisional: the driver reads [dev+0x20]<<10
    {44, 0xf},
    {45, 0x0},  // provisional: the driver reads [dev+0x3c]
    {46, 0x1},
    {47, 0x1},
    {48, 0x10},
    {49, 0x5},
    {50, 0x1},
    {51, 0x8},
    {52, 0x8},
    {53, 0x4},
    {54, 0x20},
    {55, 0x800},  // provisional: the driver reads [dev+0xac]
    {56, 0x0},  // provisional: the driver reads [dev+0x44]
    {57, 0x80},
    {58, 0x0},  // provisional: the driver reads [dev+0xc8]
    {59, 0x1},  // provisional: the driver reads !byte[dev+0x1b1d]
    {60, 0x4},
    {61, 0x0},  // provisional: the driver reads [dev+0x28]
    {62, 0x0},  // provisional: the driver reads [dev+0x40]
    {63, 0x0},  // provisional: the driver reads [dev+0x2c]
    {64, 0x0},  // provisional: the driver reads [dev+0x30]
    {65, 0x0},  // provisional: the driver reads [dev+0x34]
    {66, 0x1},
    {67, 0x1},
    {68, 0x1},
    {69, 0x1},
    {70, 0x5},
    {71, 0x1},
    {72, 0x1},
    {73, 0x1},
    {74, 0x1},
    {75, 0x1},
    {76, 0x1},
    {77, 0x10},
    {78, 0x400},
    {79, 0x20},
    {80, 0x1000},
    {81, 0x10000},
    {82, 0x10000},
    {83, 0x100},
    {84, 0x4000},
    {85, 0x40000},
    {86, 0x1000},
    {87, 0x1},
    {88, 0x4},
    {89, 0x2},
    {90, 0x0},
    {91, 0x1000},
    {92, 0x4000},
    {93, 0x1000},
    {94, 0x80},
    {95, 0x20},
    {96, 0xffff},
    {97, 0x1},
    {98, 0x0},  // provisional: the driver reads [dev+0xbc]
};

// nvnDeviceGetInteger for the NVN 53 generation (Odyssey, 53.13; Link's Awakening, 53.x): pname 21 onward differ from
// SDK 16's table above (reserved descriptor counts, limits, flags), 65 pnames. The values are those of the Link's
// Awakening recompilation's table (https://github.com/peiikai/LASRecomp, runtime/nvn/objects.c, MIT: Peiikai 2026),
// facts of the 53 driver that two games of that generation agree on; API version 53.207 (>= 53.13).
const std::map<uint32_t, int32_t> kDeviceInfo53 = {
    {0, 0x35}, {1, 0xcf}, {2, 0xe}, {3, 0x10000}, {4, 0x100}, {5, 8}, {6, 0x10}, {7, 4},
    {8, 0x10}, {9, 0x20}, {10, 0x10}, {11, 4}, {12, 4}, {13, 4}, {14, 0x10}, {15, 0x20},
    {16, 0x20}, {17, 0x100}, {18, 0x100}, {19, 4}, {20, 8}, {21, 0x10000}, {22, 0x1000}, {23, 0x100},
    {24, 0x100}, {25, 0x1000}, {26, 0x20000}, {27, 0x10}, {28, 0x600}, {29, 0x400}, {30, 0x40}, {31, 0x600},
    {32, 0x7fffffff}, {33, 0xffff}, {34, 0xffff}, {35, 8}, {36, 0x100000}, {37, 0x1000}, {38, 0x10}, {39, 0x10000},
    {40, 1}, {41, 1}, {42, 1}, {43, 0x40000}, {44, 0xf}, {45, 0x800}, {46, 1}, {47, 5},
    {48, 1}, {49, 0xf}, {50, 0x100}, {51, 1}, {52, 0}, {53, 0}, {54, 0}, {55, 0x100},
    {56, 1}, {57, 0x1000}, {58, 1}, {59, 1}, {60, 1}, {61, 1}, {62, 1}, {63, 1},
    {64, 1},
};

// The NVN API version each game checks right after nvnDeviceInitialize (pnames 0 and 1): the game takes a driver whose
// major is exactly this and whose minor is at least this. Wonder: 55.15 (main+5a7b48). Odyssey: 53.13 (main+731358,
// `cmp w8, #0x35` and `cmp w8, #0xd`); its other values below are still Wonder's, see nvn_device.cpp's header.
int32_t api_version(uint32_t pname) {
    static const bool odyssey = std::string(game::kInfo.id) == "odyssey";
    return odyssey ? (pname == 0 ? 53 : 13) : (pname == 0 ? 0x37 : 0xf);
}

void nvnDeviceGetInteger(CPU& c) {
    uint32_t pname = uint32_t(c.x[1]);
    if (pname <= 1) {
        if (c.x[2]) st<int32_t>(c.x[2], api_version(pname));
        return;
    }
    // The 53 table is the Odyssey generation's only. Castlevania (SDK 19, NVN 55.x) answered from it got pname 21 onward
    // wrong, among them the GPU code versions Unity checks its shader binaries against: every material fell back to the
    // magenta error shader. NVN 55 games use the SDK 16 driver's table.
    static const bool v53 = std::string(game::kInfo.id) == "odyssey";
    const auto& table = v53 ? kDeviceInfo53 : kDeviceInfo;
    auto it = table.find(pname);
    if (it == table.end()) log("nvn: nvnDeviceGetInteger(%u) unknown -> 0 (lr %s)", pname, describe(c.x[30]).c_str());
    if (c.x[2]) st<int32_t>(c.x[2], it == table.end() ? 0 : it->second);
}

}  // namespace

NX_HLE("nvnDeviceGetInteger", nvnDeviceGetInteger);

}  // namespace nx
