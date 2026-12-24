// rl_core.h: logging, the recorded state, names and shared helpers (images, samplers, memory types, twin pipelines).
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

#ifndef RL_VERSION
#define RL_VERSION "unknown"  // build.bat passes git describe
#endif

// ---------------------------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------------------------
static std::wstring g_dllDir;  // the folder of this DLL: the game folder (reticulayer.ini)
static std::wstring g_outDir;  // %LOCALAPPDATA%\Reticulayer (logs, shader dumps; rl_outdir.h)
static std::mutex g_logMtx;
static FILE* g_log = nullptr;
static DWORD g_t0 = 0;
static bool g_active = false;          // inside this game's Sims.exe (or RETICULAYER_FORCE=1 for tests)
static bool g_testIni = false;         // the test harness: reticulayer.ini's [test] section (see Ini, rl_config.h)
static bool g_verboseLog = false;      // verbose_log=1 (and the test harness): every line, else only LogC lines and problems

static void InitPaths() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitPaths), &self);
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD n = GetModuleFileNameW(self, buf, MAX_PATH * 2);
    std::wstring p(buf, n);
    size_t s = p.find_last_of(L"\\/");
    g_dllDir = (s == std::wstring::npos) ? L"." : p.substr(0, s);
    g_outDir = g_dllDir + L"\\reticulayer";
    g_t0 = GetTickCount();

    // Active only inside the Sims.exe next to this DLL (or with RETICULAYER_FORCE=1).
    std::wstring game = g_dllDir + L"\\Sims.exe";
    wchar_t full[MAX_PATH * 2] = {}, exe[MAX_PATH * 2] = {};
    GetFullPathNameW(game.c_str(), MAX_PATH * 2, full, nullptr);
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    wchar_t force[8] = {};
    const bool inGame = _wcsicmp(full, exe) == 0;
    const bool forced = GetEnvironmentVariableW(L"RETICULAYER_FORCE", force, 8) && force[0] == L'1';
    g_active = inGame || forced;
    if (g_active) g_outDir = OutDir(g_dllDir);
    // the harness (forced, outside Sims.exe) reads [test], unless RETICULAYER_GAME_INI=1 asks for the game's reading
    wchar_t gameIni[8] = {};
    g_testIni = forced && !inGame && !(GetEnvironmentVariableW(L"RETICULAYER_GAME_INI", gameIni, 8) && gameIni[0] == L'1');
    // read here, not in LoadConfig (vkCreateDevice): lines come before that
    g_verboseLog = g_testIni || GetPrivateProfileIntW(L"filter", L"verbose_log", 0, (g_dllDir + L"\\reticulayer.ini").c_str());
}

// reticulayer.log. By default (verbose_log off) only what a report needs: LogC lines (the session's setup, its state,
// what the player toggles, debug output asked for) and Log lines that report a problem (FAILED, WARNING, NOT ...);
// the rest (every object the game makes, twins, periodic statistics) only with verbose_log=1.
static void LogAp(bool always, const char* fmt, va_list ap) {
    va_list ap2;
    va_copy(ap2, ap);
    const int n = vsnprintf(nullptr, 0, fmt, ap2);
    va_end(ap2);
    std::string line(n > 0 ? n : 0, '\0');
    if (n > 0) vsnprintf(&line[0], n + 1, fmt, ap);
    if (!always && !g_verboseLog && line.find("FAILED") == std::string::npos && line.find("WARNING") == std::string::npos &&
        line.find("NOT ") == std::string::npos)
        return;
    std::lock_guard<std::mutex> l(g_logMtx);
    if (!g_log) {
        CreateDirectoryW(g_outDir.c_str(), nullptr);
        _wfopen_s(&g_log, (g_outDir + L"\\reticulayer.log").c_str(), L"a");
        if (!g_log) return;
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(g_log, "\n==== reticulayer " RL_VERSION " session %04u-%02u-%02u %02u:%02u:%02u pid %lu, %s\n", st.wYear, st.wMonth,
                st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId(),
                g_verboseLog ? "verbose log" : "short log (verbose_log=1 in reticulayer.ini: every line)");
    }
    fprintf(g_log, "[%9.3f] %s\n", (GetTickCount() - g_t0) / 1000.0, line.c_str());
    fflush(g_log);
}

static void Log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    LogAp(false, fmt, ap);
    va_end(ap);
}

static void LogC(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    LogAp(true, fmt, ap);
    va_end(ap);
}

// ---------------------------------------------------------------------------------------------
// Recorded state (all guarded by g_st)
// ---------------------------------------------------------------------------------------------
static std::mutex g_st;

struct SamplerInfo {
    int id;
    VkSamplerCreateInfo ci;  // the game's (pNext null)
};
struct PipeInfo {
    int id;
    int vert, frag;  // shader numbers; -1 = module not seen, -2 = no such stage
    uint32_t setCount;  // descriptor sets in the pipeline layout (8 if unknown)
    // vertex input of binding 0 and the static viewport (for the scales measured per draw: MeasureScale, SpDrawScale)
    uint32_t vStride = 0, vaN = 0;
    uint32_t vaLoc[6] = {}, vaFmt[6] = {}, vaOff[6] = {};
    bool dynViewport = false, hasViewport = false;
    bool straight = false;  // StraightBlend
    bool over = false;      // OverBlend
    VkViewport vp{};
};
struct ImageInfo {
    int id;
    uint32_t w, h;
    VkFormat fmt;
    VkImageUsageFlags usage;
    bool swapchain;
    uint32_t mips = 1, layers = 1;  // panel_scale=: only plain 2D images get twins
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkImageCreateFlags flags = 0;
    VkImageTiling tiling = VK_IMAGE_TILING_OPTIMAL;
};
struct FbInfo {
    uint32_t w, h;
    bool swapchain;
    int img = -1;  // image id of the first colour attachment (for the Ctrl+F9 sequence log)
    std::vector<uint64_t> imgs;  // panel_scale=: its attachments' images
};
struct SetEntry {
    uint64_t sampler = 0;
    uint64_t view = 0;
    VkImageLayout il = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
};
// A private copy of a game descriptor set in which some image slots read a twin instead.
struct Shadow {
    VkDescriptorSet ds = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    bool stale = true;  // the original was written since the copy was made
};
struct SetInfo {
    uint64_t layout = 0;
    std::map<uint32_t, SetEntry> b;      // (binding << 16 | arrayElement) -> contents
    std::map<uint32_t, Shadow> shadows;  // key (kTwinShadowKey | q, or kRtShadowKey) -> shadow set
};
struct LayoutBinding {
    uint32_t binding;
    VkDescriptorType type;
    uint32_t count;
    bool immutable;
};
struct LayoutInfo {
    VkDescriptorSetLayoutCreateFlags flags = 0;
    uint32_t dynCount = 0;  // dynamic buffer descriptors, consumed from pDynamicOffsets when the set is bound
    std::vector<LayoutBinding> bindings;
};

// Draw statistics, keyed by what decides the filtering of a texture read.
typedef std::tuple<int /*frag*/, int /*vert*/, uint32_t /*set*/, uint32_t /*binding key*/, int /*sampler*/,
                   uint32_t /*target w*/, uint32_t /*target h*/, bool /*target is swapchain*/>
    StatKey;
struct Stat {
    uint64_t draws = 0;
    std::unordered_set<uint64_t> images;
    uint32_t minW = UINT32_MAX, minH = UINT32_MAX, maxW = 0, maxH = 0;
    std::set<int> formats;
    bool renderTargetSource = false;
};

struct CbState {
    uint64_t pipe = 0;
    uint64_t sets[8] = {};    // what the game bound
    uint64_t actual[8] = {};  // what is bound on the GPU: the game's set or its shadow
    uint64_t layouts[8] = {};  // pipeline layout the game bound each set with
    std::vector<uint32_t> dyn[8];  // the dynamic offsets of each set
    uint32_t tw = 0, th = 0;
    bool swapTarget = false;
    bool dirty = true;
    bool altBound = false;    // the bound pipeline is the "smooth" twin of the game's pipeline
    bool copy1to1 = false;    // #15 reads a render target of exactly the framebuffer's size (a 1:1 copy)
    std::vector<Stat*> cur;
    // the target's image id (Ctrl+F9 log) and the first bound texture
    int fbImg = -1, texImg = -1;
    uint64_t texHandle = 0;  // the image behind texImg
    uint64_t vb = 0, vbOff = 0;  // vertex buffer 0 and its offset
    VkViewport vp{};
    bool vpSet = false;  // vp came from vkCmdSetViewport
    float push[16] = {};  // vertex-stage push constants, bytes 0..63 (#16: the position matrix)
    bool pushSet = false;
    VkRect2D sc{};  // the game's scissor (unscaled)
    bool scSet = false;
    uint32_t rtQ = 0;  // panel_scale=: the render pass draws into a panel twin at this scale (fixed point, kQ = 1x)
    uint64_t fb = 0, rp = 0;  // the current render pass and framebuffer (as the game named them)
    uint64_t edDepth = 0;     // edge_depth=: the pass draws into a world image; its depth image is copied at the end
    // edge_defer_copy=: the world pass (depth image, render pass, framebuffer) whose copy waits in this command buffer
    // (pendDepth 0: none) and its parts still to record (1 the depth copy, flag and mask passes; 2 the products pass),
    // and whether a render pass (begun with vkCmdBeginRenderPass) is open
    uint64_t pendDepth = 0, pendRp = 0, pendFb = 0;
    int pendParts = 0;
    VkImageLayout pendDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED, pendColLayout = VK_IMAGE_LAYOUT_UNDEFINED;  // moved by barriers since (0: not)
    bool inPass = false;
    bool gameCompute = false;  // crease_flags=: the game bound compute state here (the flag pass would disturb it)
    uint32_t texW = 0, texH = 0;
    int texFmt = 0;
    bool texRT = false;
    int gtSlot = -1, gtPool = 0;  // gpu_timing=: this command buffer's range in a timed frame (-1: not timed)
    uint32_t gtLabel = 0;         // gpu_timing=: what the last draw was
    std::string seqKey;  // Ctrl+F9 log: the pending run of equal draws
    uint32_t seqCount = 0;
};

typedef std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, int /*filter*/, bool /*src swap*/, bool /*dst swap*/,
                   int /*src fmt*/, int /*dst fmt*/>
    BlitKey;
typedef std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, bool /*dst swap*/> CopyKey;

static std::unordered_map<uint64_t, SamplerInfo> g_samplers;
static constexpr int kShaders = (int)(sizeof kKnownShaders / sizeof kKnownShaders[0]);
static bool g_shaderSeen[kShaders] = {};  // known shaders created this session (the status line at the first present)
static std::unordered_map<uint64_t, int> g_modules;  // shader module -> index into kKnownShaders, or 100+n for unknown modules
static std::unordered_map<uint64_t, PipeInfo> g_pipes;
static std::unordered_map<uint64_t, ImageInfo> g_images;
static std::unordered_map<uint64_t, uint64_t> g_views;  // view -> image
static std::unordered_map<uint64_t, FbInfo> g_fbs;
static std::unordered_map<uint64_t, std::map<uint32_t, uint64_t>> g_layoutImmutable;  // layout -> binding -> sampler
static std::unordered_map<uint64_t, SetInfo> g_sets;
static std::unordered_map<uint64_t, LayoutInfo> g_layoutInfo;                    // descriptor set layout -> bindings
static std::unordered_map<uint64_t, std::unordered_set<uint64_t>> g_poolSets;    // game descriptor pool -> its sets
static std::unordered_map<uint64_t, VkShaderModule> g_smoothModule;              // game module -> patched twin
static std::unordered_map<uint64_t, VkShaderModule> g_straightModule;  // upscale=: game module -> straight-alpha twin
static std::unordered_map<uint64_t, VkPipeline> g_altPipe;                       // game pipeline -> twin with it
static std::unordered_set<VkCommandBuffer> g_secondaryCbs;
static std::unordered_map<VkCommandBuffer, CbState> g_cbs;
static std::map<StatKey, Stat> g_stats;
static std::map<BlitKey, uint64_t> g_blits;
static std::map<CopyKey, uint64_t> g_copies;
static std::unordered_map<uint64_t, VkSwapchainCreateInfoKHR> g_swapchains;

static int g_nextSampler = 0, g_nextPipe = 0, g_nextImage = 0, g_nextUnknownShader = 100, g_nextLayout = 0;
static uint64_t g_frames = 0, g_draws = 0, g_imagesCreated = 0;
static std::string g_deviceName = "?";
static std::vector<std::string> g_unknownShaders;

// ---------------------------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------------------------
static const char* FilterName(int f) {
    switch (f) {
        case VK_FILTER_NEAREST: return "NEAREST";
        case VK_FILTER_LINEAR: return "LINEAR";
        case 1000015000: return "CUBIC";
        default: return "?";
    }
}
static const char* MipName(VkSamplerMipmapMode m) { return m == VK_SAMPLER_MIPMAP_MODE_LINEAR ? "LINEAR" : "NEAREST"; }
static const char* AddrName(VkSamplerAddressMode a) {
    switch (a) {
        case VK_SAMPLER_ADDRESS_MODE_REPEAT: return "REPEAT";
        case VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT: return "MIRROR";
        case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE: return "CLAMP";
        case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER: return "BORDER";
        case VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE: return "MIRROR_CLAMP";
        default: return "?";
    }
}
static const char* FormatName(int f) {
    switch (f) {
        case VK_FORMAT_R8_UNORM: return "R8";
        case VK_FORMAT_R8G8_UNORM: return "RG8";
        case VK_FORMAT_R8G8B8A8_UNORM: return "RGBA8";
        case VK_FORMAT_R8G8B8A8_SRGB: return "RGBA8_SRGB";
        case VK_FORMAT_B8G8R8A8_UNORM: return "BGRA8";
        case VK_FORMAT_B8G8R8A8_SRGB: return "BGRA8_SRGB";
        case VK_FORMAT_R5G6B5_UNORM_PACK16: return "R5G6B5";
        case VK_FORMAT_B5G6R5_UNORM_PACK16: return "B5G6R5";
        case VK_FORMAT_A1R5G5B5_UNORM_PACK16: return "A1RGB5";
        case VK_FORMAT_R16_UNORM: return "R16";
        case VK_FORMAT_R16_SFLOAT: return "R16F";
        case VK_FORMAT_R32_SFLOAT: return "R32F";
        case VK_FORMAT_R16G16B16A16_SFLOAT: return "RGBA16F";
        case VK_FORMAT_D16_UNORM: return "D16";
        case VK_FORMAT_D32_SFLOAT: return "D32F";
        case VK_FORMAT_D24_UNORM_S8_UINT: return "D24S8";
        case VK_FORMAT_D32_SFLOAT_S8_UINT: return "D32FS8";
        default: return nullptr;
    }
}
static std::string Fmt(int f) {
    const char* n = FormatName(f);
    return n ? std::string(n) : ("fmt" + std::to_string(f));
}
static std::string ShaderName(int s) {
    char b[16];
    if (s == -2) return "-";
    if (s < 0) return "??";
    snprintf(b, sizeof b, s >= 100 ? "u%02d" : "#%02d", s >= 100 ? s - 100 : s);
    return b;
}
static std::string SamplerText(const SamplerInfo& s) {
    char b[256];
    const VkSamplerCreateInfo& c = s.ci;
    snprintf(b, sizeof b, "S%d mag=%s min=%s mip=%s addr=%s/%s/%s aniso=%s unnorm=%u lod=[%g,%g] bias=%g", s.id,
             FilterName(c.magFilter), FilterName(c.minFilter), MipName(c.mipmapMode), AddrName(c.addressModeU),
             AddrName(c.addressModeV), AddrName(c.addressModeW),
             c.anisotropyEnable ? std::to_string((int)c.maxAnisotropy).c_str() : "off", c.unnormalizedCoordinates, c.minLod,
             c.maxLod, c.mipLodBias);
    return b;
}

static uint64_t Fnv1a(const void* p, size_t n) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}


static int g_vdumps = 0;  // vertex dumps in this Ctrl+F9 frame

static VkImageAspectFlags AspectOf(VkFormat f) {
    switch (f) {
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D32_SFLOAT: return VK_IMAGE_ASPECT_DEPTH_BIT;
        case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
        case VK_FORMAT_D16_UNORM_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}
static int MemType(DeviceData* dd, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < dd->memProps.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (dd->memProps.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}

// a plain 2D image of the layer's own: one mip level, one layer, one sample, optimal tiling, exclusive, no layout yet
static VkImageCreateInfo Image2D(VkFormat fmt, uint32_t w, uint32_t h, VkImageUsageFlags usage) {
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fmt;
    ici.extent = {w, h, 1};
    ici.mipLevels = ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    return ici;
}

// Memory counts: every VkDeviceMemory of the game (vkAllocateMemory) and of the layer's own images, by kind. A
// "memory:" line goes to the log each time the total's peak grows by kMemStep, so a run that hangs or crashes still leaves
// its last figures (with the device's heap budget, VK_EXT_memory_budget, and the process's address space).
enum MemKind { kMemGame, kMemPanel, kMemText, kMemWorld, kMemSprites, kMemKinds };
static const char* const kMemKindName[kMemKinds] = {"game", "panel twins", "text twins", "world passes", "sprite cache"};
struct MemCount { int64_t bytes = 0, peak = 0; int n = 0, nPeak = 0; };
static const int64_t kMemStep = 64ll << 20;
static std::mutex g_memMtx;
static std::unordered_map<uint64_t, std::pair<int64_t, int>> g_memOf;  // memory -> (bytes, kind)
static MemCount g_mem[kMemKinds], g_memAll;
static int64_t g_memLogged = 0;  // the total's peak at the last memory: line
static uint32_t g_memMaxAllocs = 0;  // the device's maxMemoryAllocationCount
static VkPhysicalDevice g_memPd = VK_NULL_HANDLE;
static PFN_vkGetPhysicalDeviceMemoryProperties2 g_memProps2 = nullptr;  // set when device and instance give the budget

static std::string MemLine(const char* why) {
    char b[1600];
    int n;
    {
        std::lock_guard<std::mutex> l(g_memMtx);
        n = snprintf(b, sizeof b, "memory (%s): %lld MB in %d allocations (peak %lld MB, %d; device limit %u)", why,
                     (long long)(g_memAll.bytes >> 20), g_memAll.n, (long long)(g_memAll.peak >> 20), g_memAll.nPeak, g_memMaxAllocs);
        for (int k = 0; k < kMemKinds; ++k)
            n += snprintf(b + n, sizeof b - n, "; %s %lld MB in %d (peak %lld MB, %d)", kMemKindName[k],
                          (long long)(g_mem[k].bytes >> 20), g_mem[k].n, (long long)(g_mem[k].peak >> 20), g_mem[k].nPeak);
    }
    if (g_memProps2) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT bp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
        VkPhysicalDeviceMemoryProperties2 mp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, &bp};
        g_memProps2(g_memPd, &mp);
        n += snprintf(b + n, sizeof b - n, "; heaps used/budget (whole process):");
        for (uint32_t h = 0; h < mp.memoryProperties.memoryHeapCount && n < (int)sizeof b - 64; ++h)
            n += snprintf(b + n, sizeof b - n, " %u%s %llu/%llu MB", h,
                          mp.memoryProperties.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ? " local" : "",
                          (unsigned long long)(bp.heapUsage[h] >> 20), (unsigned long long)(bp.heapBudget[h] >> 20));
    }
    MEMORYSTATUSEX ms{sizeof ms};
    if (GlobalMemoryStatusEx(&ms) && n < (int)sizeof b - 80)
        snprintf(b + n, sizeof b - n, "; address space used %llu of %llu MB",
                 (unsigned long long)((ms.ullTotalVirtual - ms.ullAvailVirtual) >> 20), (unsigned long long)(ms.ullTotalVirtual >> 20));
    return b;
}

static void MemAdd(VkDeviceMemory m, VkDeviceSize size, MemKind k) {
    bool log = false;
    {
        std::lock_guard<std::mutex> l(g_memMtx);
        g_memOf[(uint64_t)m] = {(int64_t)size, k};
        for (MemCount* c : {&g_mem[k], &g_memAll}) {
            c->bytes += (int64_t)size, ++c->n;
            c->peak = std::max(c->peak, c->bytes), c->nPeak = std::max(c->nPeak, c->n);
        }
        if (g_memAll.peak >= g_memLogged + kMemStep) g_memLogged = g_memAll.peak, log = true;
    }
    if (log) LogC("%s", MemLine("new peak").c_str());
}

static void MemSub(VkDeviceMemory m) {
    std::lock_guard<std::mutex> l(g_memMtx);
    auto it = g_memOf.find((uint64_t)m);
    if (it == g_memOf.end()) return;
    for (MemCount* c : {&g_mem[it->second.second], &g_memAll}) c->bytes -= it->second.first, --c->n;
    g_memOf.erase(it);
}

// the layer's own memory goes back through here (MemSub, then the driver)
static void FreeMem(DeviceData* dd, VkDeviceMemory m) {
    MemSub(m);
    dd->FreeMemory(dd->device, m, nullptr);
}

// MakeImage's default failure reasons
static const char* const kMakeImageWhy[4] = {"image creation failed", "no memory", "memory bind failed", "view creation failed"};
// An image of the layer's own: made from `ici`, its memory (device-local, else any type) allocated and bound and, if
// `view` is given, a 2D view of it (format ici.format, `aspect`). Each handle is stored as soon as it is made, so the
// caller's cleanup also frees a part-made image; *bytes (if given) gets the allocation size once it is allocated.
// Returns nullptr, or the failure reason why[0..3] for the step that failed (image, memory, bind, view).
static const char* MakeImage(DeviceData* dd, MemKind kind, const VkImageCreateInfo& ici, VkImage* img, VkDeviceMemory* mem,
                             VkImageView* view = nullptr, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                             VkDeviceSize* bytes = nullptr, const char* const* why = kMakeImageWhy) {
    if (dd->CreateImage(dd->device, &ici, nullptr, img) != VK_SUCCESS) {
        *img = VK_NULL_HANDLE;
        return why[0];
    }
    VkMemoryRequirements mr{};
    dd->GetImageMemoryRequirements(dd->device, *img, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    int mt = MemType(dd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mt < 0) mt = MemType(dd, mr.memoryTypeBits, 0);
    ai.memoryTypeIndex = (uint32_t)mt;
    if (mt < 0 || dd->AllocateMemory(dd->device, &ai, nullptr, mem) != VK_SUCCESS) {
        *mem = VK_NULL_HANDLE;
        return why[1];
    }
    MemAdd(*mem, mr.size, kind);
    if (bytes) *bytes = mr.size;
    if (dd->BindImageMemory(dd->device, *img, *mem, 0) != VK_SUCCESS) return why[2];
    if (!view) return nullptr;
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = *img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = ici.format;
    vci.subresourceRange = {aspect, 0, 1, 0, 1};
    if (dd->CreateImageView(dd->device, &vci, nullptr, view) != VK_SUCCESS) {
        *view = VK_NULL_HANDLE;
        return why[3];
    }
    return nullptr;
}

// a sampler of the layer's own: nearest or linear, clamped to the edge (null if it cannot be made)
static bool ClampSampler(DeviceData* dd, VkSampler* s, VkFilter filter = VK_FILTER_NEAREST) {
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = filter;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (dd->CreateSampler(dd->device, &sci, nullptr, s) == VK_SUCCESS) return true;
    *s = VK_NULL_HANDLE;
    return false;
}

// a twin pipeline's create info: the game's, with other stages, and not derived from another pipeline
static VkGraphicsPipelineCreateInfo TwinCi(const VkGraphicsPipelineCreateInfo& ci, const VkPipelineShaderStageCreateInfo* stages) {
    VkGraphicsPipelineCreateInfo t = ci;
    t.pStages = stages;
    t.flags &= ~(VkPipelineCreateFlags)VK_PIPELINE_CREATE_DERIVATIVE_BIT;
    t.basePipelineHandle = VK_NULL_HANDLE;
    t.basePipelineIndex = -1;
    return t;
}

// a pipeline that blends straight alpha (colour factor SRC_ALPHA on its first attachment)
static bool StraightBlend(const VkGraphicsPipelineCreateInfo& ci) {
    const VkPipelineColorBlendStateCreateInfo* bs = ci.pColorBlendState;
    return bs && bs->attachmentCount > 0 && bs->pAttachments && bs->pAttachments[0].blendEnable &&
           bs->pAttachments[0].srcColorBlendFactor == VK_BLEND_FACTOR_SRC_ALPHA;
}

// ... that blends premultiplied alpha: what it draws transparent leaves the target as it is
static bool OverBlend(const VkGraphicsPipelineCreateInfo& ci) {
    const VkPipelineColorBlendStateCreateInfo* bs = ci.pColorBlendState;
    return bs && bs->attachmentCount > 0 && bs->pAttachments && bs->pAttachments[0].blendEnable &&
           bs->pAttachments[0].srcColorBlendFactor == VK_BLEND_FACTOR_ONE &&
           bs->pAttachments[0].dstColorBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
}
