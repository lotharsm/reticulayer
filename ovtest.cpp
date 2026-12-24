// ovtest - the test harness of Reticulayer: renders with the layer on the GPU, without the game, and checks the pixels
// against CPU models of the filters. test.bat runs it and writes out\test-layer\reticulayer.ini before each run; the models
// read the same ini. Both use its [test] section: the layer reads that one (with full values: shader lists, strengths,
// variants) only for the harness, outside Sims.exe; the game's [filter] only switches features on and off.
//
// Usage: ovtest.exe <layer folder with reticulayer.dll + VkLayer_reticulayer_test.json> <shader_16.spv> <shader_15.spv> <mode>
//                   [<#29> <#21> <#30> <#26> <#22> <#27> <#28> <#32> <#31> <#23>]   (the game's shader_NN.spv)
// test.bat passes all 10 game shaders to most modes (depthflags: #16/#15 only; the [filter] nearest run: none); the
// passes that need a game shader run only when it is given (argc checks below), and spcache fails without #30/#26.
//
// Modes (the details sit above each mode's flags and branches below):
//   nearest     no filter expected (test.bat: enabled=0, or defaults=0 alone): every row a hard step
//   smooth      smooth= on #15 and the game's sprite shaders: the target rows ramp, the unknown shader's row does not
//   outline     smooth plus outline= (smoother outlines)
//   soften      outline plus soften= (soft edges)
//   endnear     outline plus endbias=22 end_bias= (the near end column)
//   fsr         outline plus fsr= (FSR 1 EASU; fsr_coherence= / fsr_alpha= / corner_alpha= as the ini says)
//   upscale     upscale=15 alone (pass 21; text_redraw, upscale_text_atlas, upscale_portraits as the ini says); also
//               the two built-in-defaults runs
//   edgeaa      edge_aa on the world copy (pass 19)
//   edgedepth   edgeaa plus edge_depth (a world pass with a depth attachment before the copy)
//   edgecrease  edgedepth plus edge_crease=1 0
//   edgeseam    edgecrease plus seam_blend= (piece-end marks in the world image's alpha)
//   edgehole    edgeseam plus hole_fill= (1-2 pixel holes)
//   depthflags  the crease_flags compute module alone on a 61x37 depth
//   panel       panel_scale: a 16x10 panel target drawn into its twin and read back 1:1
//   spcache     sprite_cache (test.bat, built-in setup): #26 sprites drawn three times, frames B and C
//               reading the copies, compared with frame A
//   piccache    picture_cache (built-in setup): a screen of #15 pictures at 3x, likewise
//   edgebig     the world edge filters at full size (built-in setup): a world pass and its 1:1 copy, timed; the
//               filters must change the picture
//   spritebig   a screen of floors (#21) and walls (#22), timed; the last run must match the first
//
// Passes 1-3 (every mode but upscale, depthflags, panel, spcache, piccache, edgebig and spritebig, which return before them) render the game's
// own #16/#15 pair (textured quad) into a 64x3 target from a 2x1 black|white texture read through a NEAREST sampler,
// then read the rows back:
//   row 0 and row 2: pipeline with #15 (the override target when reticulayer.ini says smooth=15:0.0)
//   row 1:           the same shader with one header word changed, so Reticulayer sees an unknown shader
// "smooth" expects rows 0 and 2 to ramp and row 1 to stay a hard step; "nearest" expects hard steps only.
// Three passes: initial set, the same set rewritten with a mirrored texture, and the pool reset and the
// set allocated and written again (checks that shadow sets follow the game's descriptor updates).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>
#include "spvpatch.h"  // crease_flags: the flag pass's module (depthflags)
#include "known_shaders.h"  // extract: the game's shaders by size and hash

#define CHECK(x)                                                       \
    do {                                                               \
        VkResult r_ = (x);                                             \
        if (r_ != VK_SUCCESS) {                                        \
            printf("FAIL line %d: %s -> %d\n", __LINE__, #x, (int)r_); \
            return 1;                                                  \
        }                                                              \
    } while (0)

static std::vector<uint32_t> ReadSpv(const char* path) {
    std::vector<uint32_t> v;
    FILE* f = fopen(path, "rb");
    if (!f) return v;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    v.resize(n / 4);
    fread(v.data(), 4, v.size(), f);
    fclose(f);
    return v;
}

static PFN_vkGetInstanceProcAddr gipa;
static VkInstance inst;
static VkDevice dev;
#define IFN(name) auto name = (PFN_##name)gipa(inst, #name)
#define DFN(name) auto name = (PFN_##name)vkGetDeviceProcAddr(dev, #name)

// ovtest extract <Sims.exe> <folder>: writes the game's SPIR-V modules as <folder>\shader_NN.spv, found in the exe by the
// size and FNV-1a hash in known_shaders.h. The shaders are not in the repository; test.bat runs this once.
static int Extract(const char* exe, const char* dir) {
    std::vector<uint8_t> b;
    if (FILE* f = fopen(exe, "rb")) {
        fseek(f, 0, SEEK_END);
        b.resize((size_t)ftell(f));
        fseek(f, 0, SEEK_SET);
        if (fread(b.data(), 1, b.size(), f) != b.size()) b.clear();
        fclose(f);
    }
    if (b.empty()) return printf("extract: cannot read %s\n", exe), 1;
    const int total = (int)(sizeof kKnownShaders / sizeof kKnownShaders[0]);
    int found = 0;
    for (const KnownShader& k : kKnownShaders) {
        bool ok = false;
        for (size_t i = 0; !ok && i + k.size <= b.size(); i += 4) {
            uint32_t magic;
            memcpy(&magic, &b[i], 4);
            if (magic != 0x07230203u) continue;
            uint64_t h = 0xCBF29CE484222325ull;
            for (size_t j = i; j < i + k.size; ++j) h = (h ^ b[j]) * 0x100000001B3ull;
            if (h != k.hash) continue;
            char path[MAX_PATH];
            snprintf(path, sizeof path, "%s\\shader_%02d.spv", dir, k.index);
            FILE* o = fopen(path, "wb");
            ok = o && fwrite(&b[i], 1, k.size, o) == k.size;
            if (o) fclose(o);
            if (!ok) return printf("extract: cannot write %s\n", path), 1;
        }
        if (ok) ++found;
        else printf("extract: #%02d (%u bytes) not found in %s\n", k.index, k.size, exe);
    }
    printf("extract: %d of %d shaders from %s written to %s\n", found, total, exe, dir);
    return found == total ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc == 4 && !strcmp(argv[1], "extract")) return Extract(argv[2], argv[3]);
    if (argc < 5) {
        printf("usage: ovtest <layer dir> <shader_16.spv> <shader_15.spv> <mode> [#29 #21 #30 #26 #22 #27 #28 #32 #31 #23 .spv]\n"
               "modes: nearest smooth outline soften endnear fsr upscale edgeaa edgedepth edgecrease edgeseam edgehole\n"
               "       depthflags panel spcache piccache edgebig spritebig; roundbox <shader_05.spv> <shader_04.spv>\n"
               "   or: ovtest extract <Sims.exe> <folder>   (writes the game's shaders as shader_NN.spv)\n");
        return 2;
    }
    {  // a misspelt mode would otherwise run with every mode flag false, i.e. as nearest, without a word
        static const char* const kModes[] = {"nearest", "smooth",    "outline",    "soften",   "endnear",  "fsr",
                                             "upscale", "edgeaa",    "edgedepth",  "edgecrease", "edgeseam", "edgehole",
                                             "depthflags", "panel", "spcache", "piccache", "roundbox", "edgebig", "spritebig"};
        bool known = false;
        for (const char* m : kModes) known |= !strcmp(argv[4], m);
        if (!known) {
            printf("FAIL unknown mode %s\n", argv[4]);
            return 2;
        }
    }
    setvbuf(stdout, nullptr, _IONBF, 0);  // keep the output of a run that crashes
    // soften: test.bat adds soften=15 22 (soft edges on the #15 and #22 passes, outline on the others)
    bool softMode = !strcmp(argv[4], "soften");
    // endnear: plus endbias=22 end_bias=4 0.002 (the near end column)
    bool endMode = !strcmp(argv[4], "endnear");
    // fsr: plus fsr=<all smooth shaders>
    bool fsrMode = !strcmp(argv[4], "fsr");
    bool upscaleMode = !strcmp(argv[4], "upscale");
    bool outlineMode = !strcmp(argv[4], "outline") || softMode || endMode || fsrMode;  // smooth, plus outline= for the same shaders
    bool smoothMode = !strcmp(argv[4], "smooth") || outlineMode;
    // seam_blend with #22 listed (and edge_depth on): pass 15's drawn, opaque pixels at a piece end store the mark as
    // their alpha (spvpatch.h kSeamR 254 / kSeamL 253; the colour stays): the right end where the texel column right of
    // the pixel is clamped away or not kept while the left one is, the left end the other way round
    bool seam22 = false, seamAnyRun = false;  // seamAnyRun: any sprite listed (marks may show in every pass)
    // hole_fill with #22 listed: pass 15's drawn, opaque pixels without a seam mark store kHole 252 (the draw is magnified
    // far more than 2.62x); translucent ones a + 3/255 (1 - a); holeAnyRun: any sprite listed
    bool hole22 = false, holeAnyRun = false;
    // edge_aa_energy=1: the edge AA model takes its coherence and direction from the energy-weighted tensor
    bool eaEnergyRun = false;
    {
        char ini[MAX_PATH], b[256];
        snprintf(ini, sizeof ini, "%s\\reticulayer.ini", argv[1]);
        GetPrivateProfileStringA("test", "seam_blend", "", b, sizeof b, ini);
        for (char* tk = strtok(b, " ,;\t"); tk; tk = strtok(nullptr, " ,;\t")) {
            seam22 |= atoi(tk[0] == '#' ? tk + 1 : tk) == 22;
            seamAnyRun = true;
        }
        GetPrivateProfileStringA("test", "hole_fill", "", b, sizeof b, ini);
        for (char* tk = strtok(b, " ,;\t"); tk; tk = strtok(nullptr, " ,;\t")) {
            hole22 |= atoi(tk[0] == '#' ? tk + 1 : tk) == 22;
            holeAnyRun = true;
        }
        // built in 1, as the layer reads it: 0 with defaults=0 unless set
        eaEnergyRun = GetPrivateProfileIntA("test", "edge_aa_energy", GetPrivateProfileIntA("test", "defaults", 1, ini) != 0 ? 1 : 0, ini) != 0;
        GetPrivateProfileStringA("test", "edge_depth", "0", b, sizeof b, ini);
        seam22 = seam22 && outlineMode && atof(b) > 0;
        seamAnyRun = seamAnyRun && outlineMode && atof(b) > 0;
        hole22 = hole22 && outlineMode && atof(b) > 0;
        holeAnyRun = holeAnyRun && outlineMode && atof(b) > 0;
    }
    int holeMk = 0, holeSeen = 0;
    int seamR = 0, seamL = 0, seamBad = 0, seamSeen = 0;
    bool keepMarks = false;  // render(): pass 15 checks the marks; every other check reads them as 255 (counted)

    // edgeaa: edge_aa=1 world_any_size=1, no filter targets: pass 19 checks the edge AA (the image: see pass 19)
    // edgedepth: edgeaa plus edge_depth=1: before the copy, a world pass into the image with a D32F depth attachment
    // (a 24x2 block nearer than the rest) - the copy must add the depth-edge blur to edge_aa (once the layer has a copy)
    // edgecrease: edgedepth plus edge_crease=1: the depth is uploaded before the pass (a plane with a crease right of the
    // block; edge_crease=1 0, angle 0) - pixels at the crease must get the crease pass, all others match edgedepth's model
    // edgeseam: edgecrease plus seam_blend= : the world image carries piece-end marks as its alpha (spvpatch.h kSeamR 254 /
    // kSeamL 253; 255 elsewhere), and the copy must output alpha 255 everywhere: an R run at columns 6..7 meets an L pixel at 8 in all rows (blended: 7 and 8 move a third of the way across),
    // an R pixel at 45 meets an L run at 46..47 (45 and 46 move), a pair 19 | 20 across the block's depth step blends in
    // row 0 only, a lone R at 15 and a pair 11 | 12 in row 1 only (no mark above or below) stay as they are
    // edgehole: edgeseam plus hole_fill= : columns 58..63 are a near patch (depth 0.3, alpha kHole 252) with a far,
    // dark single hole at (59, 1) and a pair at (61, 1) | (62, 1): all three take the mean of their neighbours; the
    // block's pixels 26..34 are marked as well around a far hole at (30, 1), whose 4th neighbour (above, outside the
    // block) is far: it stays
    const bool holeMode = !strcmp(argv[4], "edgehole");
    const bool seamMode = !strcmp(argv[4], "edgeseam") || holeMode;
    const bool creaseMode = !strcmp(argv[4], "edgecrease") || seamMode;
    const bool edgedepthMode = !strcmp(argv[4], "edgedepth") || creaseMode;
    bool edgeaaMode = !strcmp(argv[4], "edgeaa") || edgedepthMode;
    // iniHas15(key): #15 is listed in [test] key= (the CPU models follow the ini)
    auto iniHas15 = [&](const char* key) {
        char ini[MAX_PATH], b[256];
        snprintf(ini, sizeof ini, "%s\\reticulayer.ini", argv[1]);
        GetPrivateProfileStringA("test", key, "", b, sizeof b, ini);
        char* ctx = nullptr;
        for (char* t = strtok_s(b, " ,;\t", &ctx); t; t = strtok_s(nullptr, " ,;\t", &ctx))
            if (atoi(*t == '#' ? t + 1 : t) == 15) return true;
        return false;
    };
    const bool coh15 = fsrMode && iniHas15("fsr_coherence");
    const bool alpha15 = fsrMode && iniHas15("fsr_alpha");
    // sprite_sharp=<strength> ([test]): the sharpen after EASU on the fsr shaders
    float spSharp = 0;
    if (fsrMode) {
        char ini[MAX_PATH], b[32];
        snprintf(ini, sizeof ini, "%s\\reticulayer.ini", argv[1]);
        // as the layer reads it: built in 0.25 unless the ini says defaults=0 (then 0) or sets it
        const bool defs = GetPrivateProfileIntA("test", "defaults", 1, ini) != 0;
        GetPrivateProfileStringA("test", "sprite_sharp", defs ? "0.25" : "0", b, sizeof b, ini);
        spSharp = (float)atof(b);
        if (!(spSharp > 0 && spSharp <= 4)) spSharp = 0;
        if (spSharp > 0) printf("(sprite_sharp=%g: the colour is sharpened after EASU)\n", spSharp);
    }
    if (alpha15) printf("(fsr_alpha=15: drawn pixels take EASU alpha over all taps)\n");
    // wall_gauss=<sigma> ([test], soften mode with fsr): the soft-edge cut and ramp use the 12 fsr taps' Gauss coverage,
    // bilinear where the 12 taps hold an isolated texel
    float gaussSig = 0;
    if (softMode && iniHas15("fsr")) {
        char ini[MAX_PATH], b[32];
        snprintf(ini, sizeof ini, "%s\\reticulayer.ini", argv[1]);
        const bool defs = GetPrivateProfileIntA("test", "defaults", 1, ini) != 0;  // as the layer: built in 0.7
        GetPrivateProfileStringA("test", "wall_gauss", defs ? "0.7" : "0", b, sizeof b, ini);
        gaussSig = (float)atof(b);
        if (!(gaussSig > 0 && gaussSig <= 4)) gaussSig = 0;
        if (gaussSig > 0) printf("(wall_gauss=%g: the cut uses the Gauss coverage of the 12 taps)\n", gaussSig);
    }
    if (coh15) printf("(fsr_coherence=15: EASU model with the coherence gate)\n");
    // corner_alpha with #15 (outline modes): drawn pixels take the kept 2x2 corners' bilinear alpha (pass 18); where the
    // kept corners are all opaque that is exactly 255, so every other pass expects what it expects without the key
    const bool cornerA15 = outlineMode && !softMode && !alpha15 && iniHas15("corner_alpha");
    if (cornerA15) printf("(corner_alpha=15: drawn pixels take the kept corners' bilinear alpha)\n");
    // Load the layer copy in <layer dir> as an explicit layer.
    SetEnvironmentVariableA("VK_ADD_LAYER_PATH", argv[1]);
    SetEnvironmentVariableA("VK_INSTANCE_LAYERS", "VK_LAYER_reticulayer_test");
    SetEnvironmentVariableA("RETICULAYER_FORCE", "1");

    HMODULE vk = LoadLibraryA("vulkan-1.dll");
    if (!vk) {
        printf("FAIL no vulkan-1.dll\n");
        return 1;
    }
    gipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(vk, "vkGetInstanceProcAddr");
    auto vkCreateInstance = (PFN_vkCreateInstance)gipa(nullptr, "vkCreateInstance");
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.pApplicationName = "ovtest";
    ai.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &ai;
    CHECK(vkCreateInstance(&ici, nullptr, &inst));
    IFN(vkEnumeratePhysicalDevices);
    IFN(vkGetPhysicalDeviceQueueFamilyProperties);
    IFN(vkGetPhysicalDeviceMemoryProperties);
    IFN(vkCreateDevice);
    IFN(vkGetDeviceProcAddr);
    IFN(vkDestroyInstance);

    uint32_t npd = 0;
    vkEnumeratePhysicalDevices(inst, &npd, nullptr);
    if (!npd) {
        printf("FAIL no physical device\n");
        return 1;
    }
    std::vector<VkPhysicalDevice> pds(npd);
    vkEnumeratePhysicalDevices(inst, &npd, pds.data());
    VkPhysicalDevice pd = pds[0];
    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq);
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qf.data());
    uint32_t qfi = 0;
    for (uint32_t i = 0; i < nq; ++i)
        if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            qfi = i;
            break;
        }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = qfi;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    CHECK(vkCreateDevice(pd, &dci, nullptr, &dev));

    DFN(vkGetDeviceQueue);
    DFN(vkCreateSampler);
    DFN(vkCreateShaderModule);
    DFN(vkCreateImage);
    DFN(vkGetImageMemoryRequirements);
    DFN(vkAllocateMemory);
    DFN(vkBindImageMemory);
    DFN(vkCreateImageView);
    DFN(vkCreateRenderPass);
    DFN(vkCreateFramebuffer);
    DFN(vkDestroyFramebuffer);
    DFN(vkDestroyImageView);
    DFN(vkDestroyImage);
    DFN(vkCreateDescriptorSetLayout);
    DFN(vkCreateDescriptorPool);
    DFN(vkResetDescriptorPool);
    DFN(vkAllocateDescriptorSets);
    DFN(vkUpdateDescriptorSets);
    DFN(vkCreatePipelineLayout);
    DFN(vkCreateGraphicsPipelines);
    DFN(vkCreateBuffer);
    DFN(vkGetBufferMemoryRequirements);
    DFN(vkBindBufferMemory);
    DFN(vkMapMemory);
    DFN(vkCreateCommandPool);
    DFN(vkAllocateCommandBuffers);
    DFN(vkBeginCommandBuffer);
    DFN(vkEndCommandBuffer);
    DFN(vkCmdPipelineBarrier);
    DFN(vkCmdCopyBufferToImage);
    DFN(vkCmdCopyImageToBuffer);
    DFN(vkCmdBeginRenderPass);
    DFN(vkCmdEndRenderPass);
    DFN(vkCmdCopyImage);
    DFN(vkCmdClearAttachments);
    DFN(vkCmdClearColorImage);
    DFN(vkCmdClearDepthStencilImage);
    DFN(vkCmdBindPipeline);
    DFN(vkCmdBindDescriptorSets);
    DFN(vkCmdBindVertexBuffers);
    DFN(vkCmdPushConstants);
    DFN(vkCmdSetViewport);
    DFN(vkCmdSetScissor);
    DFN(vkCmdDraw);
    DFN(vkQueueSubmit);
    DFN(vkDeviceWaitIdle);
    DFN(vkDestroyDevice);
    DFN(vkCreateComputePipelines);
    DFN(vkCmdDispatch);
    VkQueue queue;
    vkGetDeviceQueue(dev, qfi, 0, &queue);

    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    auto memType = [&](uint32_t bits, VkMemoryPropertyFlags want) -> uint32_t {
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
        return 0;
    };
    auto makeBuffer = [&](VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer* b, void** mapped) -> VkResult {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = size;
        bci.usage = usage;
        VkResult r = vkCreateBuffer(dev, &bci, nullptr, b);
        if (r) return r;
        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(dev, *b, &mr);
        VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ma.allocationSize = mr.size;
        ma.memoryTypeIndex =
            memType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkDeviceMemory m;
        if ((r = vkAllocateMemory(dev, &ma, nullptr, &m))) return r;
        if ((r = vkBindBufferMemory(dev, *b, m, 0))) return r;
        return vkMapMemory(dev, m, 0, size, 0, mapped);
    };
    auto makeImage = [&](uint32_t w, uint32_t h, VkImageUsageFlags usage, VkImage* img, VkImageView* view,
                         VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM) -> VkResult {
        VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ic.imageType = VK_IMAGE_TYPE_2D;
        ic.format = fmt;
        ic.extent = {w, h, 1};
        ic.mipLevels = ic.arrayLayers = 1;
        ic.samples = VK_SAMPLE_COUNT_1_BIT;
        ic.tiling = VK_IMAGE_TILING_OPTIMAL;
        ic.usage = usage;
        VkResult r = vkCreateImage(dev, &ic, nullptr, img);
        if (r) return r;
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(dev, *img, &mr);
        VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ma.allocationSize = mr.size;
        ma.memoryTypeIndex = memType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkDeviceMemory mem;
        if ((r = vkAllocateMemory(dev, &ma, nullptr, &mem))) return r;
        if ((r = vkBindImageMemory(dev, *img, mem, 0))) return r;
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = *img;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = fmt;
        vci.subresourceRange = {(VkImageAspectFlags)(fmt == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
        return vkCreateImageView(dev, &vci, nullptr, view);
    };

    // depthflags (crease_flags=): the flag pass's compute module on a 61x37 depth (kinks along x and y, a slanted crease,
    // a block with a step, and noise near both thresholds), read back and compared with a CPU model of every texel of
    // the padded image (2 texels on every side, rounded up to 8), the border texels included
    if (!strcmp(argv[4], "depthflags")) {
        const int DW = 61, DH = 37, FW = (DW + 4 + 7) / 8 * 8, FH = (DH + 4 + 7) / 8 * 8;
        std::vector<float> dep(DW * DH);
        for (int y = 0; y < DH; ++y)
            for (int x = 0; x < DW; ++x) {
                float d = 0.5f + 1e-5f * x + 7e-6f * y;
                if (x > 30) d += 2e-4f * (x - 30);
                if (y > 18) d += 1.5e-4f * (y - 18);
                if (x + y > 70) d += 1e-4f * (x + y - 70);
                const uint32_t h = (uint32_t)(x * 73856093u) ^ (uint32_t)(y * 19349663u);
                if (h % 5 == 0) d += (float)((int)((h >> 8) % 9) - 4) * 1.4e-6f;  // 2nd differences near 2.5e-6 and 1e-5
                if (x >= 10 && x < 20 && y >= 5 && y < 12) d = 0.3f;
                dep[y * DW + x] = d;
            }
        const spvpatch::Rule dr;
        const float edT = 0.002f, ecT = dr.ecT, ecQ = dr.ecQ;
        auto D = [&](int x, int y) {
            x = x < 0 ? 0 : x >= DW ? DW - 1 : x;
            y = y < 0 ? 0 : y >= DH ? DH - 1 : y;
            return dep[y * DW + x];
        };
        auto S2 = [&](int ax, int x, int y) {
            const float a = ax ? D(x, y - 1) : D(x - 1, y), b = ax ? D(x, y + 1) : D(x + 1, y);
            volatile float s = a + b, m = D(x, y) * 2.0f;
            return fabsf(s - m);
        };
        std::vector<uint8_t> want(FW * FH * 4);
        int cnt[4] = {}, nearQ = 0, nearT = 0;
        for (int gy = 0; gy < FH; ++gy)
            for (int gx = 0; gx < FW; ++gx) {
                const int x = gx - 2, y = gy - 2;
                const bool st = fabsf(D(x, y) - D(x - 1, y)) > edT || fabsf(D(x + 1, y) - D(x, y)) > edT ||
                                fabsf(D(x, y) - D(x, y - 1)) > edT || fabsf(D(x, y + 1) - D(x, y)) > edT;
                bool k[2], c[2];
                for (int ax = 0; ax < 2; ++ax) {
                    const float s = S2(ax, x, y);
                    k[ax] = s > ecT;
                    if (fabsf(s - ecT) < 3e-6f) ++nearT;
                    bool rough = false;
                    for (int o : {-3, -2, 2, 3}) {
                        const float q = S2(ax, x + (ax ? 0 : o), y + (ax ? o : 0));
                        rough |= q > ecQ;
                        if (fabsf(q - ecQ) < 1e-6f) ++nearQ;
                    }
                    c[ax] = k[ax] && !rough;
                }
                const bool f[4] = {st, k[0], k[1], c[0] || c[1]};
                for (int ch = 0; ch < 4; ++ch) {
                    want[(gy * FW + gx) * 4 + ch] = f[ch] ? 255 : 0;
                    cnt[ch] += f[ch];
                }
            }
        // the depth image, uploaded; the flag image (storage); the pipeline
        VkImage dImg, fImg;
        VkImageView dView, fView;
        VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ic.imageType = VK_IMAGE_TYPE_2D;
        ic.format = VK_FORMAT_D32_SFLOAT;
        ic.extent = {(uint32_t)DW, (uint32_t)DH, 1};
        ic.mipLevels = ic.arrayLayers = 1;
        ic.samples = VK_SAMPLE_COUNT_1_BIT;
        ic.tiling = VK_IMAGE_TILING_OPTIMAL;
        ic.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        CHECK(vkCreateImage(dev, &ic, nullptr, &dImg));
        {
            VkMemoryRequirements mr;
            vkGetImageMemoryRequirements(dev, dImg, &mr);
            VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            ma.allocationSize = mr.size;
            ma.memoryTypeIndex = memType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VkDeviceMemory m;
            CHECK(vkAllocateMemory(dev, &ma, nullptr, &m));
            CHECK(vkBindImageMemory(dev, dImg, m, 0));
            VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vci.image = dImg;
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = VK_FORMAT_D32_SFLOAT;
            vci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            CHECK(vkCreateImageView(dev, &vci, nullptr, &dView));
        }
        CHECK(makeImage(FW, FH, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &fImg, &fView));
        VkBuffer up, down;
        void *upP, *downP;
        CHECK(makeBuffer(DW * DH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &up, &upP));
        memcpy(upP, dep.data(), DW * DH * 4);
        CHECK(makeBuffer(FW * FH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &down, &downP));
        memset(downP, 0x55, FW * FH * 4);
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler smp;
        CHECK(vkCreateSampler(dev, &sci, nullptr, &smp));
        VkDescriptorSetLayoutBinding lb[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                              {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
        VkDescriptorSetLayoutCreateInfo dlci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dlci.bindingCount = 2;
        dlci.pBindings = lb;
        VkDescriptorSetLayout dsl;
        CHECK(vkCreateDescriptorSetLayout(dev, &dlci, nullptr, &dsl));
        VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
        VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpci.maxSets = 1;
        dpci.poolSizeCount = 2;
        dpci.pPoolSizes = ps;
        VkDescriptorPool pool;
        CHECK(vkCreateDescriptorPool(dev, &dpci, nullptr, &pool));
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = pool;
        dai.descriptorSetCount = 1;
        dai.pSetLayouts = &dsl;
        VkDescriptorSet ds;
        CHECK(vkAllocateDescriptorSets(dev, &dai, &ds));
        VkDescriptorImageInfo di{smp, dView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, fi{VK_NULL_HANDLE, fView, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
        w[0].dstSet = w[1].dstSet = ds;
        w[0].descriptorCount = w[1].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w[0].pImageInfo = &di;
        w[1].dstBinding = 1, w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, w[1].pImageInfo = &fi;
        vkUpdateDescriptorSets(dev, 2, w, 0, nullptr);
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &dsl;
        VkPipelineLayout pl;
        CHECK(vkCreatePipelineLayout(dev, &plci, nullptr, &pl));
        const bool tiles = getenv("OVTEST_TILES") != nullptr;  // pass_tiles=: the module with group tiles (test.bat runs both)
        printf("%-15s flag module %s\n", "depthflags", tiles ? "with group tiles" : "plain");
        const std::vector<uint32_t> code = spvpatch::DepthFlagsModule(edT, ecT, ecQ, tiles);
        VkShaderModuleCreateInfo mci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mci.codeSize = code.size() * 4;
        mci.pCode = code.data();
        VkShaderModule mod;
        CHECK(vkCreateShaderModule(dev, &mci, nullptr, &mod));
        VkComputePipelineCreateInfo cci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cci.stage = VkPipelineShaderStageCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        cci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cci.stage.module = mod;
        cci.stage.pName = "main";
        cci.layout = pl;
        cci.basePipelineIndex = -1;
        VkPipeline cp;
        CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cci, nullptr, &cp));
        VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cpci.queueFamilyIndex = qfi;
        VkCommandPool cpool;
        CHECK(vkCreateCommandPool(dev, &cpci, nullptr, &cpool));
        VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cbai.commandPool = cpool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        VkCommandBuffer c;
        CHECK(vkAllocateCommandBuffers(dev, &cbai, &c));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(c, &bi));
        VkImageMemoryBarrier b[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
        for (auto& x : b) x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b[0].image = dImg, b[0].subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        b[0].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b[0].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, b);
        VkBufferImageCopy bc{};
        bc.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        bc.imageExtent = {(uint32_t)DW, (uint32_t)DH, 1};
        vkCmdCopyBufferToImage(c, up, dImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
        b[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b[1].image = fImg, b[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b[1].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
        vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, cp);
        vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr);
        vkCmdDispatch(c, FW / 8, FH / 8, 1);
        b[1].oldLayout = VK_IMAGE_LAYOUT_GENERAL, b[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, b[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b[1]);
        bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        bc.imageExtent = {(uint32_t)FW, (uint32_t)FH, 1};
        vkCmdCopyImageToBuffer(c, fImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, down, 1, &bc);
        CHECK(vkEndCommandBuffer(c));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &c;
        CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
        CHECK(vkDeviceWaitIdle(dev));
        const uint8_t* got = (const uint8_t*)downP;
        int bad[4] = {}, shown = 0;
        for (int i = 0; i < FW * FH; ++i)
            for (int ch = 0; ch < 4; ++ch)
                if (got[i * 4 + ch] != want[i * 4 + ch]) {
                    ++bad[ch];
                    if (shown++ < 8) printf("  texel (%d, %d) flag %d: GPU %d, model %d\n", i % FW - 2, i / FW - 2, ch, got[i * 4 + ch], want[i * 4 + ch]);
                }
        const bool ok = !bad[0] && !bad[1] && !bad[2] && !bad[3] && cnt[0] && cnt[1] && cnt[2] && cnt[3] && cnt[3] < FW * FH;
        printf("%-15s %dx%d texels (depth %dx%d, padded): steps %d, kinks x %d, y %d, crease texels %d; near the thresholds %d / %d;"
               " differing from the model %d %d %d %d -> %s\n", "20 depthflags", FW, FH, DW, DH, cnt[0], cnt[1], cnt[2], cnt[3], nearT,
               nearQ, bad[0], bad[1], bad[2], bad[3], ok ? "ok" : "FAIL");
        printf(ok ? "PASS\n" : "FAIL\n");
        return ok ? 0 : 1;
    }
    const uint32_t W = 64, H = 3;
    VkImage texA, texB, texC, target;
    VkImageView viewA, viewB, viewC, viewT;
    CHECK(makeImage(2, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texA, &viewA));
    CHECK(makeImage(2, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texB, &viewB));
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texC, &viewC));
    VkImage texZ;  // R8 depth texture for #26: 0|255|0|0 (255 = discarded)
    VkImageView viewZ;
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texZ, &viewZ,
                    VK_FORMAT_R8_UNORM));
    VkImage texD, texE, texM, texF, texZ2, texG;
    VkImageView viewD, viewE, viewM, viewF, viewZ2, viewG;
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texF, &viewF));
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texZ2, &viewZ2,
                    VK_FORMAT_R8_UNORM));
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texD, &viewD));
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texE, &viewE));
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texG, &viewG));
    VkImage texP, texA4, texB4, texK, texKZ, texM2, texC44;  // 2D outline tests
    VkImageView viewP, viewA4, viewB4, viewK, viewKZ, viewM2, viewC44;
    const VkImageUsageFlags su = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    CHECK(makeImage(2, 2, su, &texP, &viewP));
    CHECK(makeImage(4, 2, su, &texA4, &viewA4));
    CHECK(makeImage(4, 2, su, &texB4, &viewB4));
    CHECK(makeImage(2, 2, su, &texK, &viewK));
    CHECK(makeImage(2, 2, su, &texKZ, &viewKZ, VK_FORMAT_R8_UNORM));
    CHECK(makeImage(2, 2, su, &texM2, &viewM2, VK_FORMAT_R8_UNORM));
    CHECK(makeImage(4, 4, su, &texC44, &viewC44));
    VkImage texQ;  // 6x5 premultiplied colours for the FSR test (pass 18)
    VkImageView viewQ;
    CHECK(makeImage(6, 5, su, &texQ, &viewQ));
    VkImage texU, texU2;  // R8_UINT textures for #31 (value % 256 == 255 = discarded)
    VkImageView viewU, viewU2;
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texU, &viewU,
                    VK_FORMAT_R8_UINT));
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texU2, &viewU2,
                    VK_FORMAT_R8_UINT));
    CHECK(makeImage(4, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &texM, &viewM,
                    VK_FORMAT_R8_UNORM));
    CHECK(makeImage(W, H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &target, &viewT));

    // Staging buffer for the test textures; readback buffer for the target.
    VkBuffer staging, readback, vbuf;
    void *stagingPtr, *readPtr, *vPtr;
    CHECK(makeBuffer(416, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &staging, &stagingPtr));
    CHECK(makeBuffer(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &readback, &readPtr));
    // texA = black|white, texB = white|black, texC = black|white|clear|clear (a cut-out sprite edge)
    const uint8_t px[32] = {0,   0,   0,   255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255,
                            0,   0,   0,   255, 255, 255, 255, 255, 0,   0,   0,   0,   0, 0, 0, 0};
    memcpy(stagingPtr, px, 32);
    const uint8_t z[4] = {0, 255, 0, 0};
    memcpy((uint8_t*)stagingPtr + 32, z, 4);
    // Fringe tests: opaque black texels that the shader discards by its second texture or its alpha test.
    const uint8_t pxD[16] = {255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255};  // #22 colour
    const uint8_t pxE[16] = {255, 255, 255, 255, 0, 0, 0, 255, 0, 0, 0, 20, 255, 255, 255, 255};        // #26 colour
    const uint8_t pxM[4] = {255, 0, 255, 255};                                                          // #22 mask
    memcpy((uint8_t*)stagingPtr + 48, pxD, 16);
    memcpy((uint8_t*)stagingPtr + 64, pxE, 16);
    memcpy((uint8_t*)stagingPtr + 80, pxM, 4);
    // #26 smoothing test: colour black|white|white|white, depth 0|0|255|0 (texel 2 discarded)
    uint8_t pxF[16] = {0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
    const uint8_t pxZ2[4] = {0, 0, 255, 0};
    memcpy((uint8_t*)stagingPtr + 84, pxF, 16);
    memcpy((uint8_t*)stagingPtr + 100, pxZ2, 4);
    // Premultiplied edge (as the game's textures are): white | white at half alpha (128,128,128,128) | clear | clear
    const uint8_t pxG[16] = {255, 255, 255, 255, 128, 128, 128, 128, 0, 0, 0, 0, 0, 0, 0, 0};
    memcpy((uint8_t*)stagingPtr + 104, pxG, 16);
    // #31 integer textures: U = 0|255|0|0 (texel 1 discarded), U2 = 0|0|255|0 (texel 2 discarded)
    const uint8_t pxU[4] = {0, 255, 0, 0}, pxU2[4] = {0, 0, 255, 0};
    memcpy((uint8_t*)stagingPtr + 120, pxU, 4);
    memcpy((uint8_t*)stagingPtr + 124, pxU2, 4);
    // 2D outline tests (rows of the textures listed top to bottom):
    // P  2x2: (255 | 200) / (128 | clear), premultiplied grey, kept where alpha > 0
    // A4 4x2: a 2:1 staircase, white where kept: 1 0 0 0 / 1 1 1 0;  B4: its complement
    // K  2x2 white, KZ 2x2 R8 depth 0 0 / 0 255 (corner discarded by depth, for #26)
    // M2 2x2 R8 mask 255 255 / 255 0 (corner masked, for #22), C44 4x4: white in the 2x2 the mask covers, black elsewhere
    {
        uint8_t* s = (uint8_t*)stagingPtr;
        const uint8_t P[16] = {255, 255, 255, 255, 200, 200, 200, 200, 128, 128, 128, 128, 0, 0, 0, 0};
        memcpy(s + 128, P, 16);
        const int stair[8] = {1, 0, 0, 0, 1, 1, 1, 0};
        for (int k = 0; k < 8; ++k) {
            memset(s + 144 + k * 4, stair[k] ? 255 : 0, 4);
            memset(s + 176 + k * 4, stair[k] ? 0 : 255, 4);
        }
        memset(s + 208, 255, 16);
        const uint8_t KZ[4] = {0, 0, 0, 255}, M2[4] = {255, 255, 255, 0};
        memcpy(s + 224, KZ, 4);
        memcpy(s + 228, M2, 4);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                uint8_t v = x < 2 && y < 2 ? 255 : 0;
                uint8_t* t = s + 232 + (y * 4 + x) * 4;
                t[0] = t[1] = t[2] = v;
                t[3] = 255;
            }
    }
    // Q 6x5 (pass 18): distinct straight colours, premultiplied; texels (0,0) and (5,2) clear (excluded); the 2x2
    // block (2..3, 1..2) and (3,3) at alpha 20 (weak kept texels inside opaque ones: there the EASU alpha sum
    // collapses and the bilinear colour is used); everything else opaque.
    uint8_t texQData[120];
    for (int i = 0; i < 30; ++i) {
        int a = i == 0 || i == 17 ? 0 : i == 8 || i == 9 || i == 14 || i == 15 || i == 21 ? 20 : 255;
        int sr = (37 * i + 11) % 256, sg = (91 * i + 53) % 256, sb = (151 * i + 7) % 256;
        texQData[i * 4 + 0] = (uint8_t)((sr * a + 127) / 255);
        texQData[i * 4 + 1] = (uint8_t)((sg * a + 127) / 255);
        texQData[i * 4 + 2] = (uint8_t)((sb * a + 127) / 255);
        texQData[i * 4 + 3] = (uint8_t)a;
    }
    memcpy((uint8_t*)stagingPtr + 296, texQData, 120);

    // Vertices for #16: vec3 position, vec4 colour, vec2 uv; a quad over the whole viewport.
    struct V {
        float pos[3], col[4], uv[2];
    };
    const V quad[6] = {{{-1, -1, 0}, {1, 1, 1, 1}, {0, 0.5f}}, {{1, -1, 0}, {1, 1, 1, 1}, {1, 0.5f}},
                       {{1, 1, 0}, {1, 1, 1, 1}, {1, 0.5f}},   {{-1, -1, 0}, {1, 1, 1, 1}, {0, 0.5f}},
                       {{1, 1, 0}, {1, 1, 1, 1}, {1, 0.5f}},   {{-1, 1, 0}, {1, 1, 1, 1}, {0, 0.5f}}};
    CHECK(makeBuffer(sizeof quad, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf, &vPtr));
    memcpy(vPtr, quad, sizeof quad);

    // The game's S4: NEAREST, clamp, lod 0..1000
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 1000.0f;
    VkSampler nearest;
    CHECK(vkCreateSampler(dev, &sci, nullptr, &nearest));

    std::vector<uint32_t> vs = ReadSpv(argv[2]), fs = ReadSpv(argv[3]);
    if (vs.empty() || fs.empty()) {
        printf("FAIL reading spv\n");
        return 1;
    }
    std::vector<uint32_t> fs2 = fs;
    fs2[2] ^= 1;  // generator word: same code, different bytes -> Reticulayer does not recognise it
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    VkShaderModule vsm, fsm, fsmOther;
    smci.codeSize = vs.size() * 4;
    smci.pCode = vs.data();
    CHECK(vkCreateShaderModule(dev, &smci, nullptr, &vsm));
    smci.codeSize = fs.size() * 4;
    smci.pCode = fs.data();
    CHECK(vkCreateShaderModule(dev, &smci, nullptr, &fsm));
    smci.pCode = fs2.data();
    CHECK(vkCreateShaderModule(dev, &smci, nullptr, &fsmOther));

    VkAttachmentDescription att{};
    att.format = VK_FORMAT_R8G8B8A8_UNORM;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency dep{0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_ACCESS_TRANSFER_READ_BIT, 0};
    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;
    VkRenderPass rp;
    CHECK(vkCreateRenderPass(dev, &rpci, nullptr, &rp));
    VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fci.renderPass = rp;
    fci.attachmentCount = 1;
    fci.pAttachments = &viewT;
    fci.width = W;
    fci.height = H;
    fci.layers = 1;
    VkFramebuffer fb;
    CHECK(vkCreateFramebuffer(dev, &fci, nullptr, &fb));

    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dlci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dlci.bindingCount = 1;
    dlci.pBindings = &b;
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(dev, &dlci, nullptr, &dsl));
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 32;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &ps;
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &dpci, nullptr, &pool));

    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT, 0, 64};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &dsl;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(dev, &plci, nullptr, &pl));

    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                             {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = vsm;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = fsm;
    st[1].pName = "main";
    VkVertexInputBindingDescription vib{0, sizeof(V), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription via[3] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
                                                {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12},
                                                {2, 0, VK_FORMAT_R32G32_SFLOAT, 28}};
    VkPipelineVertexInputStateCreateInfo vis{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vis.vertexBindingDescriptionCount = 1;
    vis.pVertexBindingDescriptions = &vib;
    vis.vertexAttributeDescriptionCount = 3;
    vis.pVertexAttributeDescriptions = via;
    VkPipelineInputAssemblyStateCreateInfo ias{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ias.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = 1;
    cbs.pAttachments = &cba;
    VkDynamicState dyns[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dys{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dys.dynamicStateCount = 2;
    dys.pDynamicStates = dyns;
    VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gpci.stageCount = 2;
    gpci.pStages = st;
    gpci.pVertexInputState = &vis;
    gpci.pInputAssemblyState = &ias;
    gpci.pViewportState = &vps;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pColorBlendState = &cbs;
    gpci.pDynamicState = &dys;
    gpci.layout = pl;
    gpci.renderPass = rp;
    VkPipeline pipeTarget, pipeOther;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeTarget));
    st[1].module = fsmOther;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeOther));

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = qfi;
    VkCommandPool cp;
    CHECK(vkCreateCommandPool(dev, &cpci, nullptr, &cp));
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = cp;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    VkCommandBuffer cb;
    CHECK(vkAllocateCommandBuffers(dev, &cbai, &cb));
    VkCommandBuffer upFirst = VK_NULL_HANDLE;  // set: upload() only records into it, the next render submits it before its own
    VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;

    // Upload the test textures from the staging buffer.
    CHECK(vkBeginCommandBuffer(cb, &cbbi));
    VkImageMemoryBarrier bar{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    bar.srcQueueFamilyIndex = bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bar.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    for (int i = 0; i < 20; ++i) {
        const VkImage imgs[20] = {texA, texB, texC, texZ, texD, texE, texM, texF, texZ2, texG, texU, texU2,
                                  texP, texA4, texB4, texK, texKZ, texM2, texC44, texQ};
        const VkDeviceSize offs[20] = {0, 8, 16, 32, 48, 64, 80, 84, 100, 104, 120, 124,
                                       128, 144, 176, 208, 224, 228, 232, 296};
        const uint32_t ew[20] = {2, 2, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 2, 4, 4, 2, 2, 2, 4, 6};
        const uint32_t eh[20] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 4, 5};
        VkImage img = imgs[i];
        bar.image = img;
        bar.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        bar.srcAccessMask = 0;
        bar.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &bar);
        VkBufferImageCopy bic{};
        bic.bufferOffset = offs[i];
        bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        bic.imageExtent = {ew[i], eh[i], 1};
        vkCmdCopyBufferToImage(cb, staging, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
        bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &bar);
    }
    CHECK(vkEndCommandBuffer(cb));
    CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
    CHECK(vkDeviceWaitIdle(dev));

    VkDescriptorSet set = VK_NULL_HANDLE;
    auto allocSet = [&]() -> VkResult {
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 1;
        dsai.pSetLayouts = &dsl;
        return vkAllocateDescriptorSets(dev, &dsai, &set);
    };
    auto writeSet = [&](VkImageView view) {
        VkDescriptorImageInfo dii{nearest, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        wr.dstSet = set;
        wr.descriptorCount = 1;
        wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr.pImageInfo = &dii;
        vkUpdateDescriptorSets(dev, 1, &wr, 0, nullptr);
    };

    // One pass: three rows (target, other, target), each a full-width quad, then read back.
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    struct Draw {
        VkPipeline target, other;
        VkPipelineLayout layout;
        const VkDescriptorSet* sets;
        uint32_t setCount;
        VkBuffer vb;
        VkShaderStageFlags pushStages;
        uint32_t pushSize;
        const float* push;
        const VkBuffer* rowVb;  // optional: one vertex buffer per row (2D tests)
    };
    Draw cur{};
    auto render = [&](std::vector<uint8_t>& out) -> VkResult {
        const VkPipeline pipeTarget = cur.target, pipeOther = cur.other;
        const VkPipelineLayout pl = cur.layout;
        const VkBuffer vbuf = cur.vb;
        VkResult r = vkBeginCommandBuffer(cb, &cbbi);
        if (r) return r;
        VkClearValue clear{};
        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = rp;
        rpbi.framebuffer = fb;
        rpbi.renderArea = {{0, 0}, {W, H}};
        rpbi.clearValueCount = 1;
        rpbi.pClearValues = &clear;
        vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &off);
        // Game order: descriptor set first, then pipelines switching under it.
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, cur.setCount, cur.sets, 0, nullptr);
        for (uint32_t row = 0; row < H; ++row) {
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, row == 1 ? pipeOther : pipeTarget);
            if (cur.rowVb) vkCmdBindVertexBuffers(cb, 0, 1, &cur.rowVb[row], &off);
            vkCmdPushConstants(cb, pl, cur.pushStages, 0, cur.pushSize, cur.push);
            VkViewport vp{0, (float)row, (float)W, 1, 0, 1};
            VkRect2D sc{{0, (int32_t)row}, {W, 1}};
            vkCmdSetViewport(cb, 0, 1, &vp);
            vkCmdSetScissor(cb, 0, 1, &sc);
            vkCmdDraw(cb, 6, 1, 0, 0);
        }
        vkCmdEndRenderPass(cb);
        VkBufferImageCopy bic{};
        bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        bic.imageExtent = {W, H, 1};
        vkCmdCopyImageToBuffer(cb, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &bic);
        if ((r = vkEndCommandBuffer(cb))) return r;
        const VkCommandBuffer both[2] = {upFirst, cb};
        VkSubmitInfo sub = si;
        if (upFirst) sub.commandBufferCount = 2, sub.pCommandBuffers = both;
        upFirst = VK_NULL_HANDLE;
        if ((r = vkQueueSubmit(queue, 1, &sub, VK_NULL_HANDLE))) return r;
        if ((r = vkDeviceWaitIdle(dev))) return r;
        out.assign((uint8_t*)readPtr, (uint8_t*)readPtr + W * H * 4);
        if (seamAnyRun && !keepMarks)
            for (size_t i = 3; i < out.size(); i += 4)
                if (out[i] == 253 || out[i] == 254) {
                    out[i] = 255;
                    ++seamSeen;
                }
        if (holeAnyRun && !keepMarks)
            for (size_t i = 3; i < out.size(); i += 4)
                if (out[i] == 252) {
                    out[i] = 255;
                    ++holeSeen;
                }
        return VK_SUCCESS;
    };

    // A row is "linear" if it has more than two distinct red values; `rising` says black is on the left.
    int failures = 0;
    auto check = [&](const char* pass, const std::vector<uint8_t>& img, bool rising) {
        for (uint32_t row = 0; row < H; ++row) {
            std::set<int> distinct;
            for (uint32_t x = 0; x < W; ++x) distinct.insert(img[(row * W + x) * 4]);
            int first = img[row * W * 4], last = img[(row * W + W - 1) * 4];
            bool isLinear = distinct.size() > 2;
            bool wantLinear = smoothMode && row != 1;
            bool dirOk = rising ? (first < 64 && last > 191) : (first > 191 && last < 64);
            std::string ramp;
            for (uint32_t x = 12; x < 52; x += 4) ramp += std::to_string(img[(row * W + x) * 4]) + " ";
            bool ok = isLinear == wantLinear && dirOk;
            failures += !ok;
            printf("%-14s row %u (%s): %2u distinct, x=12..48: %s-> %s\n", pass, row,
                   row == 1 ? "other shader " : "target shader", (unsigned)distinct.size(), ramp.c_str(),
                   ok ? "ok" : "FAIL");
        }
    };

    std::vector<uint8_t> img;
    // panel: test.bat sets panel_scale=4 panel_scale_skip=64x3. A 16x10 panel target (its own render pass, cleared,
    // then read as a texture) gets a twin at 4x. A quad whose right edge lies at 5.5 panel pixels fills it with texel
    // (1,1) of the 6x5 texture: 5 panel pixels at 1x, 22 twin pixels at 4x. The 64x3 target (skipped: no twin, so it
    // can be read back) shows the panel 1:1 at 4x, so its rows must show the twin's edge: 22 coloured pixels, not 20.
    // test.bat runs it at 4x and at 2.5x (40x25 twin: the edge at 13.75 twin pixels, 14 drawn, read back as 22 too), and
    // without panel_scale or with enabled=0, where it must fail (20 pixels).
    // Run twice (the second time the panel is drawn and read again with a fresh pass).
    // OVTEST_PANEL_DEPTH set: the panel also has a D32F depth, as the game's event inset (a small 3D view). Each run a
    // set-up pass clears both to 0 (the depth to 0.0), then vkCmdClearColorImage clears the colour to 0 and
    // vkCmdClearDepthStencilImage the depth to 1.0, and the panel pass loads both and draws the quad with depth test
    // LESS (z = 0): it shows only if the depth clear reached the image the pass draws into (the twin).
    if (!strcmp(argv[4], "panel")) {
        const uint32_t PW = 16, PH = 10;
        const bool pd = getenv("OVTEST_PANEL_DEPTH") != nullptr;
        const bool prb = getenv("OVTEST_PANEL_READBACK") != nullptr;
        // OVTEST_PANEL_ONCE: as the neighbourhood's house pictures, the panel is drawn in run 1 only and shown again in
        // run 2, after the layer remade its twins (panel_remake=); 1: its framebuffer is destroyed in between, 2: kept
        const char* once = getenv("OVTEST_PANEL_ONCE");
        // the game's panel depths have these too (usage 0x27 with the attachment bit), though it never reads them
        const VkImageUsageFlags kGameDepthUsage =
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VkImage pimg;
        VkImageView pview;
        CHECK(makeImage(PW, PH, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                    (pd ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0) | (prb ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
                        &pimg, &pview));
        VkAttachmentDescription patt = att;
        patt.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkSubpassDependency pdep{0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                 VK_ACCESS_SHADER_READ_BIT, 0};
        VkRenderPassCreateInfo prp = rpci;
        prp.pAttachments = &patt;
        prp.pDependencies = &pdep;
        VkRenderPass rpP;
        CHECK(vkCreateRenderPass(dev, &prp, nullptr, &rpP));
        VkFramebufferCreateInfo pf = fci;
        pf.renderPass = rpP;
        pf.pAttachments = &pview;
        pf.width = PW;
        pf.height = PH;
        VkFramebuffer fbP;
        CHECK(vkCreateFramebuffer(dev, &pf, nullptr, &fbP));
        VkImage dimgP = VK_NULL_HANDLE;
        VkImageView dviewP = VK_NULL_HANDLE;
        VkRenderPass rpPD = VK_NULL_HANDLE, rpPclr = VK_NULL_HANDLE;
        VkFramebuffer fbPD = VK_NULL_HANDLE, fbPB = VK_NULL_HANDLE;
        VkImage dimgB = VK_NULL_HANDLE, pimgB = VK_NULL_HANDLE;
        VkImageView dviewB = VK_NULL_HANDLE, pviewB = VK_NULL_HANDLE;
        VkPipeline pipePD = VK_NULL_HANDLE;
        if (pd) {
            CHECK(makeImage(PW, PH, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kGameDepthUsage, &dimgP,
                            &dviewP, VK_FORMAT_D32_SFLOAT));
            VkAttachmentDescription pa[2] = {patt, patt};
            pa[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            pa[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            pa[1].format = VK_FORMAT_D32_SFLOAT;
            pa[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            pa[1].initialLayout = pa[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            VkAttachmentReference pcRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                pdRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
            VkSubpassDescription psub{};
            psub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            psub.colorAttachmentCount = 1;
            psub.pColorAttachments = &pcRef;
            psub.pDepthStencilAttachment = &pdRef;
            VkRenderPassCreateInfo pr = prp;
            pr.attachmentCount = 2;
            pr.pAttachments = pa;
            pr.pSubpasses = &psub;
            CHECK(vkCreateRenderPass(dev, &pr, nullptr, &rpPD));
            VkAttachmentDescription pc[2] = {pa[0], pa[1]};
            pc[0].loadOp = pc[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            pc[0].initialLayout = pc[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            pc[0].finalLayout = pc[1].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            pr.pAttachments = pc;
            pr.dependencyCount = 0;
            pr.pDependencies = nullptr;
            CHECK(vkCreateRenderPass(dev, &pr, nullptr, &rpPclr));
            VkImageView pv2[2] = {pview, dviewP};
            VkFramebufferCreateInfo pf2 = pf;
            pf2.renderPass = rpPD;
            pf2.attachmentCount = 2;
            pf2.pAttachments = pv2;
            CHECK(vkCreateFramebuffer(dev, &pf2, nullptr, &fbPD));
            VkPipelineDepthStencilStateCreateInfo dsLess{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            dsLess.depthTestEnable = dsLess.depthWriteEnable = VK_TRUE;
            dsLess.depthCompareOp = VK_COMPARE_OP_LESS;
            VkGraphicsPipelineCreateInfo pg = gpci;
            st[1].module = fsm;
            pg.pStages = st;
            pg.renderPass = rpPD;
            pg.pDepthStencilState = &dsLess;
            CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pg, nullptr, &pipePD));
            // a second panel of the same size with a depth (B): the layer gives both one shared depth twin. Each run B's
            // depth is cleared and its quad drawn after the panel's depth clear and before its pass: the panel's quad
            // shows only if its pass starts from its own clear, not from B's depth (z = 0 under the quad).
            CHECK(makeImage(PW, PH, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kGameDepthUsage, &dimgB,
                            &dviewB, VK_FORMAT_D32_SFLOAT));
            CHECK(makeImage(PW, PH, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, &pimgB, &pviewB));
            VkImageView pvB[2] = {pviewB, dviewB};
            pf2.pAttachments = pvB;
            CHECK(vkCreateFramebuffer(dev, &pf2, nullptr, &fbPB));
        }
        const float xe = -1.0f + 2.0f * 5.5f / PW, tu = 1.5f / 6, tv = 1.5f / 5;
        const V pq[6] = {{{-1, -1, 0}, {1, 1, 1, 1}, {tu, tv}}, {{xe, -1, 0}, {1, 1, 1, 1}, {tu, tv}},
                         {{xe, 1, 0}, {1, 1, 1, 1}, {tu, tv}},  {{-1, -1, 0}, {1, 1, 1, 1}, {tu, tv}},
                         {{xe, 1, 0}, {1, 1, 1, 1}, {tu, tv}},  {{-1, 1, 0}, {1, 1, 1, 1}, {tu, tv}}};
        VkBuffer pvb;
        void* pvPtr;
        CHECK(makeBuffer(sizeof pq, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &pvb, &pvPtr));
        memcpy(pvPtr, pq, sizeof pq);
        VkDescriptorSet sets[2];
        VkDescriptorSetLayout dsls[2] = {dsl, dsl};
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 2;
        dsai.pSetLayouts = dsls;
        CHECK(vkAllocateDescriptorSets(dev, &dsai, sets));
        VkDescriptorImageInfo dii[2] = {{nearest, viewQ, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                        {nearest, pview, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet wr[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
        for (int i = 0; i < 2; ++i) {
            wr[i].dstSet = sets[i];
            wr[i].descriptorCount = 1;
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wr[i].pImageInfo = &dii[i];
        }
        vkUpdateDescriptorSets(dev, 2, wr, 0, nullptr);
        const uint8_t* want = texQData + 7 * 4;  // texel (1,1)
        for (int rep = 0; rep < 2; ++rep) {
            if (rep && once && *once == '1') vkDestroyFramebuffer(dev, fbP, nullptr), fbP = VK_NULL_HANDLE;
            CHECK(vkBeginCommandBuffer(cb, &cbbi));
            VkClearValue clear{};
            VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rpbi.renderPass = rpP;
            rpbi.framebuffer = fbP;
            rpbi.renderArea = {{0, 0}, {PW, PH}};
            rpbi.clearValueCount = 1;
            rpbi.pClearValues = &clear;
            VkRect2D psc{{0, 0}, {PW, PH}};
            vkCmdSetScissor(cb, 0, 1, &psc);  // as the game: the scissor before the pass
            if (pd) {
                VkClearValue cv[2]{};
                cv[1].depthStencil = {0.0f, 0};
                rpbi.renderPass = rpPclr;
                rpbi.framebuffer = fbPD;
                rpbi.clearValueCount = 2;
                rpbi.pClearValues = cv;
                vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
                vkCmdEndRenderPass(cb);
                VkMemoryBarrier mbar{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                mbar.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
                mbar.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mbar, 0,
                                     nullptr, 0, nullptr);
                VkClearColorValue ccv{};
                VkImageSubresourceRange crg{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, drg{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(cb, pimg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &ccv, 1, &crg);
                VkClearDepthStencilValue dcv{1.0f, 0};
                vkCmdClearDepthStencilImage(cb, dimgP, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &dcv, 1, &drg);
                // panel B between the panel's clear and its pass: B's depth cleared (1.0) and its quad drawn (z = 0
                // into the shared depth twin); the panel's pass must start from its own clear again
                VkImageMemoryBarrier bB[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
                for (int i = 0; i < 2; ++i) {
                    bB[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                    bB[i].srcQueueFamilyIndex = bB[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                }
                bB[0].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                bB[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                bB[0].image = dimgB;
                bB[0].subresourceRange = drg;
                bB[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                bB[1].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                bB[1].image = pimgB;
                bB[1].subresourceRange = crg;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                     nullptr, 2, bB);
                vkCmdClearDepthStencilImage(cb, dimgB, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &dcv, 1, &drg);
                bB[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                bB[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                bB[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                bB[0].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                     nullptr, 1, bB);
                VkRenderPassBeginInfo rB = rpbi;
                rB.renderPass = rpPD;
                rB.framebuffer = fbPB;
                rB.clearValueCount = 0;
                rB.pClearValues = nullptr;
                vkCmdBeginRenderPass(cb, &rB, VK_SUBPASS_CONTENTS_INLINE);
                VkDeviceSize offB = 0;
                vkCmdBindVertexBuffers(cb, 0, 1, &pvb, &offB);
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &sets[0], 0, nullptr);
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipePD);
                vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, identity);
                VkViewport pvpB{0, 0, (float)PW, (float)PH, 0, 1};
                vkCmdSetViewport(cb, 0, 1, &pvpB);
                vkCmdDraw(cb, 6, 1, 0, 0);
                vkCmdEndRenderPass(cb);
                VkImageMemoryBarrier ib2[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
                for (int i = 0; i < 2; ++i) {
                    ib2[i].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    ib2[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                    ib2[i].srcQueueFamilyIndex = ib2[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                }
                ib2[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                ib2[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                ib2[0].image = pimg;
                ib2[0].subresourceRange = crg;
                ib2[1].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                ib2[1].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                ib2[1].image = dimgP;
                ib2[1].subresourceRange = drg;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                         VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                     0, 0, nullptr, 0, nullptr, 2, ib2);
                rpbi.renderPass = rpPD;
                rpbi.clearValueCount = 0;
                rpbi.pClearValues = nullptr;
            }
            VkDeviceSize off = 0;
            if (!rep || !once) {
                vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
                vkCmdBindVertexBuffers(cb, 0, 1, &pvb, &off);
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &sets[0], 0, nullptr);
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pd ? pipePD : pipeTarget);
                vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, identity);
                VkViewport pvp{0, 0, (float)PW, (float)PH, 0, 1};
                vkCmdSetViewport(cb, 0, 1, &pvp);
                vkCmdDraw(cb, 6, 1, 0, 0);
                vkCmdEndRenderPass(cb);
            }
            rpbi.renderPass = rp;
            rpbi.framebuffer = fb;
            rpbi.renderArea = {{0, 0}, {W, H}};
            rpbi.clearValueCount = 1;
            rpbi.pClearValues = &clear;
            vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &off);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &sets[1], 0, nullptr);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeTarget);
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, identity);
            for (uint32_t row = 0; row < H; ++row) {
                VkViewport vp{0, (float)row, (float)W, 1, 0, 1};
                VkRect2D sc{{0, (int32_t)row}, {W, 1}};
                vkCmdSetViewport(cb, 0, 1, &vp);
                vkCmdSetScissor(cb, 0, 1, &sc);
                vkCmdDraw(cb, 6, 1, 0, 0);
            }
            vkCmdEndRenderPass(cb);
            VkBufferImageCopy bic{};
            bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            bic.imageExtent = {W, H, 1};
            vkCmdCopyImageToBuffer(cb, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &bic);
            CHECK(vkEndCommandBuffer(cb));
            CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
            CHECK(vkDeviceWaitIdle(dev));
            const uint8_t* px = (const uint8_t*)readPtr;
            for (uint32_t row = 0; row < H; ++row) {
                std::string pat;
                int bad = 0, coloured = 0;
                for (uint32_t x = 0; x < W; ++x) {
                    const uint8_t* g = px + (row * W + x) * 4;
                    const bool in = x < 22;
                    bool ok = true;
                    for (int ch = 0; ch < 4; ++ch) ok &= abs(g[ch] - (in ? want[ch] : 0)) <= 1;
                    bad += !ok;
                    coloured += g[3] != 0;
                    pat += !ok ? 'X' : g[3] ? '#' : '.';
                }
                failures += bad != 0;
                printf("%-15s run %d row %u %s (%d coloured, want 22) -> %s\n", pd ? "panel+depth" : "panel", rep + 1, row, pat.c_str(), coloured,
                       bad ? "FAIL" : "ok");
            }
        }
        // OVTEST_PANEL_READBACK set: as the game saving a lot or Sim picture, the panel is copied to a buffer (after a
        // barrier to the transfer layout). The layer first scales the twin into it (nearest), so each row must hold the
        // quad at 1x: 5 pixels of texel (1,1) (twin pixels 2, 6, ..., 18 lie inside its 22), then cleared ones.
        // Without that the copy sees the 1x image, which only got the clear (0 coloured).
        if (prb) {
            CHECK(vkBeginCommandBuffer(cb, &cbbi));
            VkImageMemoryBarrier rb{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            rb.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            rb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            rb.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            rb.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            rb.srcQueueFamilyIndex = rb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            rb.image = pimg;
            rb.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                 nullptr, 1, &rb);
            VkBufferImageCopy bic{};
            bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            bic.imageExtent = {PW, PH, 1};
            vkCmdCopyImageToBuffer(cb, pimg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &bic);
            CHECK(vkEndCommandBuffer(cb));
            CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
            CHECK(vkDeviceWaitIdle(dev));
            const uint8_t* px = (const uint8_t*)readPtr;
            for (uint32_t row = 0; row < PH; ++row) {
                std::string pat;
                int bad = 0;
                for (uint32_t x = 0; x < PW; ++x) {
                    const uint8_t* g = px + (row * PW + x) * 4;
                    bool ok = true;
                    for (int ch = 0; ch < 4; ++ch) ok &= abs(g[ch] - (x < 5 ? want[ch] : 0)) <= 1;
                    bad += !ok;
                    pat += !ok ? 'X' : g[3] ? '#' : '.';
                }
                failures += bad != 0;
                printf("%-15s row %u %s (want 5 coloured) -> %s\n", "panel readback", row, pat.c_str(), bad ? "FAIL" : "ok");
            }
        }
        // OVTEST_PANEL_CHURN set: as the game's first-launch expansion import, 100 panel targets made, drawn (one pass,
        // one submit each) and destroyed, with no present. test.bat checks in the summary that each destroyed panel's
        // twin was freed with it.
        if (getenv("OVTEST_PANEL_CHURN")) {
            for (int i = 0; i < 100; ++i) {
                VkImage ci;
                VkImageView cv;
                CHECK(makeImage(PW, PH, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, &ci, &cv));
                VkFramebufferCreateInfo cf = pf;
                cf.pAttachments = &cv;
                VkFramebuffer cfb;
                CHECK(vkCreateFramebuffer(dev, &cf, nullptr, &cfb));
                CHECK(vkBeginCommandBuffer(cb, &cbbi));
                VkClearValue clear{};
                VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
                rpbi.renderPass = rpP;
                rpbi.framebuffer = cfb;
                rpbi.renderArea = {{0, 0}, {PW, PH}};
                rpbi.clearValueCount = 1;
                rpbi.pClearValues = &clear;
                vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
                vkCmdEndRenderPass(cb);
                CHECK(vkEndCommandBuffer(cb));
                CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
                CHECK(vkDeviceWaitIdle(dev));
                vkDestroyFramebuffer(dev, cfb, nullptr);
                vkDestroyImageView(dev, cv, nullptr);
                vkDestroyImage(dev, ci, nullptr);
            }
        }
        vkDestroyFramebuffer(dev, fbP, nullptr);
        vkDestroyImageView(dev, pview, nullptr);
        vkDestroyImage(dev, pimg, nullptr);
        vkDestroyDevice(dev, nullptr);
        vkDestroyInstance(inst, nullptr);
        printf(failures ? "FAILED (%d rows)\n" : "PASS\n", failures);
        return failures ? 1 : 0;
    }
    // Fringe check, same for every mode and row: visible pixels pure white (255/255), the rest cleared (0/0).
    // soft: on the target rows a hidden pixel next to a visible one may be a soft edge pixel, which must be
    // premultiplied white (r == a): never darker than the sprite.
    // wall_gauss runs: the 1-row fixed-geometry passes (texel edges at x = 16, 32, 48, 16x magnified) may see an edge move
    // by under 4 px (the Gauss cut); such a pixel must still show no dark fringe. Passes 12-16 check the cut exactly.
    auto gaussEdgeOk = [&](uint32_t row, uint32_t x) {
        if (!(gaussSig > 0) || row == 1) return false;
        const int d = std::min({abs((int)x - 16), abs((int)x - 32), abs((int)x - 48)});
        const int r = img[(row * W + x) * 4], a = img[(row * W + x) * 4 + 3];
        return d < 4 && r >= a - 1;
    };
    auto checkFringe = [&](const char* pass, auto visible, bool soft = false) {
        for (uint32_t row = 0; row < H; ++row) {
            bool ok = true;
            int minVisible = 255;
            for (uint32_t x = 0; x < W; ++x) {
                int r = img[(row * W + x) * 4], a = img[(row * W + x) * 4 + 3];
                if (gaussEdgeOk(row, x)) continue;
                bool nextToVisible = (x > 0 && visible(x - 1)) || (x + 1 < W && visible(x + 1));
                if (visible(x)) {
                    ok &= r == 255 && a == 255;
                    minVisible = r < minVisible ? r : minVisible;
                } else if (soft && row != 1 && nextToVisible) {
                    ok &= a < 255 && r >= a - 1 && r <= a + a / 16 + 2;  // #22 tints red by 3%
                } else {
                    ok &= r == 0 && a == 0;
                }
            }
            std::string s;
            for (uint32_t x = 8; x < 56; x += 4) s += std::to_string(img[(row * W + x) * 4]) + " ";
            failures += !ok;
            printf("%-14s row %u (%s): R x=8..52: %s darkest visible %d -> %s\n", pass, row,
                   row == 1 ? "other shader " : "target shader", s.c_str(), minVisible, ok ? "ok" : "FAIL");
        }
    };
    // 2D outline checks. Every row is drawn with the same pipeline, through its own vertex buffer, so the
    // three rows sample the texture at v = 0.375, 0.625 and 0.875. The expected result comes from a CPU
    // model of the patch: nearest filtering (a pixel is drawn when its nearest texel is kept), or with
    // outlines a pixel is drawn when the bilinear coverage of the kept texels is >= 0.5 and takes the alpha
    // of R, the kept corner with the largest weight. Pixels within 1e-3 of the 0.5 threshold are skipped.
    struct T2 {
        int w, h;
        std::vector<int> keep, a;  // per texel, row-major
    };
    const float rowV[3] = {0.375f, 0.625f, 0.875f};
    // sig > 0 (wall_gauss): cov and the cut come from the 12 taps' Gauss coverage; *bil gets the bilinear one (the
    // shader's kept-corner guard)
    auto model = [&](const T2& t, float u, float v, bool outline, bool* drawn, int* ea, float* cov, float sig = 0,
                     float* bil = nullptr) {
        float px = u * t.w - 0.5f, py = v * t.h - 0.5f;
        int x0 = (int)floorf(px), y0 = (int)floorf(py);
        float fx = px - x0, fy = py - y0;
        auto cl = [](int i, int n) { return i < 0 ? 0 : i >= n ? n - 1 : i; };
        int cx[4] = {cl(x0, t.w), cl(x0 + 1, t.w), cl(x0, t.w), cl(x0 + 1, t.w)};
        int cy[4] = {cl(y0, t.h), cl(y0, t.h), cl(y0 + 1, t.h), cl(y0 + 1, t.h)};
        float wt[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
        float c = 0, bs = -0.5f, ka = 0;  // ka: corner_alpha, sum of weight * keep * alpha
        int r = 0;
        for (int k = 0; k < 4; ++k) {
            int i = cy[k] * t.w + cx[k];
            c += wt[k] * t.keep[i];
            ka += wt[k] * t.keep[i] * t.a[i];
            float score = t.keep[i] ? wt[k] : -1.0f;
            if (score >= bs) {
                bs = score;
                r = i;
            }
        }
        *cov = c;
        if (bil) *bil = c;
        if (outline && sig > 0) {
            float gx[4], gy[4], num = 0, den = 0;
            int kept = 0;  // the kept count among the 12 taps
            for (int i = 0; i < 4; ++i) {
                gx[i] = expf(-(i - 1 - fx) * (i - 1 - fx) / (2 * sig * sig));
                gy[i] = expf(-(i - 1 - fy) * (i - 1 - fy) / (2 * sig * sig));
            }
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    if ((x == 0 || x == 3) && (y == 0 || y == 3)) continue;
                    const float g = gx[x] * gy[y];
                    den += g;
                    num += g * t.keep[cl(y0 - 1 + y, t.h) * t.w + cl(x0 - 1 + x, t.w)];
                    kept += t.keep[cl(y0 - 1 + y, t.h) * t.w + cl(x0 - 1 + x, t.w)] != 0;
                }
            *cov = kept <= 1 || kept >= 11 ? c : num / den;  // an isolated texel: bilinear
        }
        if (outline) {
            *drawn = *cov >= 0.5f;
            *ea = cornerA15 ? (int)lroundf(ka / (c > 1e-6f ? c : 1e-6f)) : t.a[r];
        } else {
            int n = cl((int)floorf(v * t.h), t.h) * t.w + cl((int)floorf(u * t.w), t.w);
            *drawn = t.keep[n] != 0;
            *ea = t.a[n];
        }
    };
    auto seamCode = [&](const T2& t, float u, float v) {  // seam_blend: the mark a drawn pixel at (u, v) stores, or 0
        const float px = u * t.w - 0.5f, py = v * t.h - 0.5f;
        const int x0 = (int)floorf(px), y0 = (int)floorf(py);
        auto cl = [](int i, int n) { return i < 0 ? 0 : i >= n ? n - 1 : i; };
        auto kp = [&](int x, int y) { return t.keep[cl(y, t.h) * t.w + cl(x, t.w)] != 0; };
        const bool k0 = kp(x0, y0) || kp(x0, y0 + 1), k1 = kp(x0 + 1, y0) || kp(x0 + 1, y0 + 1);
        const bool isR = px >= t.w - 1 || (k0 && !k1), isL = px < 0 || (!k0 && k1);
        return isL ? 253 : isR ? 254 : 0;
    };
    // Checks the last render against the model; whiteRgb: drawn pixels must be pure white (soft edge
    // pixels: premultiplied white, r == a). soft: outside the outline, alpha = R.a * clamp((cov - 0.5) /
    // fwidth(cov) + 1, 0, 1). v is constant in a row, so fwidth is the coverage step within the pixel pair.
    auto check2D = [&](const char* pass, const T2& t, bool outline, bool whiteRgb, bool soft = false, bool seam = false,
                       bool hole = false) {
        for (uint32_t row = 0; row < H; ++row) {
            bool ok = true;
            std::string pat;
            for (uint32_t x = 0; x < W; ++x) {
                bool drawn, d2;
                int ea, ea2;
                float cov, cl, cr, bilC = 0;
                const float sg = soft ? gaussSig : 0;
                model(t, (x + 0.5f) / W, rowV[row], outline, &drawn, &ea, &cov, sg, &bilC);
                model(t, ((x & ~1u) + 0.5f) / W, rowV[row], outline, &d2, &ea2, &cl, sg);
                model(t, ((x | 1u) + 0.5f) / W, rowV[row], outline, &d2, &ea2, &cr, sg);
                int r = img[(row * W + x) * 4], a = img[(row * W + x) * 4 + 3];
                pat += !a ? '.' : soft && !drawn ? 's' : r > 250 ? '#' : '+';
                if (outline && fabsf(cov - 0.5f) < 1e-3f) continue;
                if (drawn && alpha15) {
                    // fsr_alpha: the cut is unchanged, alpha is filtered (checked in pass 18): drawn, premultiplied
                    ok &= a > 0 && r <= a + 1 && (!whiteRgb || r >= a - 1);
                } else if (drawn && seam && ea == 255 && seamCode(t, (x + 0.5f) / W, rowV[row])) {
                    // seam_blend: the mark as alpha, the colour as without it (dual-source blending)
                    const int want = seamCode(t, (x + 0.5f) / W, rowV[row]);
                    seamBad += a != want;
                    (want == 254 ? seamR : seamL) += 1;
                    ok &= a == want && (!whiteRgb || r == 255);
                } else if (drawn && hole && ea == 255) {
                    // hole_fill: the hole mark as alpha, the colour as without it
                    holeMk += a == 252;
                    ok &= a == 252 && (!whiteRgb || r == 255);
                } else if (drawn) {
                    ok &= abs(a - ea) <= 1 && r <= a + 1 && (!whiteRgb || r == 255);
                } else if (soft && bilC > 0) {
                    float fw = fabsf(cr - cl), k = (cov - 0.5f) / (fw > 1e-6f ? fw : 1e-6f) + 1;
                    k = k < 0 ? 0 : k > 1 ? 1 : k;
                    int want = (int)lroundf(ea * k);
                    ok &= abs(a - want) <= 2 && r <= a + a / 16 + 2 && (!whiteRgb || r >= a - 1);  // #22 tints red by 3%
                } else {
                    ok &= a == 0 && r == 0;
                }
            }
            failures += !ok;
            printf("%-15s v=%.3f %s %s -> %s\n", pass, rowV[row], soft ? "soft   " : outline ? "outline" : "nearest", pat.c_str(),
                   ok ? "ok" : "FAIL");
        }
    };
    const T2 tP{2, 2, {1, 1, 1, 0}, {255, 200, 128, 0}};
    const T2 tA4{4, 2, {1, 0, 0, 0, 1, 1, 1, 0}, {255, 0, 0, 0, 255, 255, 255, 0}};
    const T2 tB4{4, 2, {0, 1, 1, 1, 0, 0, 0, 1}, {0, 255, 255, 255, 0, 0, 0, 255}};
    const T2 tCorner{2, 2, {1, 1, 1, 0}, {255, 255, 255, 255}};  // #26 K/KZ and #22 C44/M2: the corner is
                                                                  // discarded by depth / mask, alpha stays 255
    // upload w x h texels of any format (staging buffer, layout to SHADER_READ_ONLY_OPTIMAL)
    auto upload = [&](VkImage im, const std::vector<uint8_t>& data, uint32_t w, uint32_t h) -> VkResult {
        const VkCommandBuffer to = upFirst ? upFirst : cb;
        VkBuffer sb;
        void* sp;
        VkResult r = makeBuffer(data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &sp);
        if (r) return r;
        memcpy(sp, data.data(), data.size());
        if ((r = vkBeginCommandBuffer(to, &cbbi))) return r;
        bar.image = im;
        bar.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        bar.srcAccessMask = 0;
        bar.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(to, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &bar);
        VkBufferImageCopy bic{};
        bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        bic.imageExtent = {w, h, 1};
        vkCmdCopyBufferToImage(to, sb, im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
        bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(to, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &bar);
        if ((r = vkEndCommandBuffer(to))) return r;
        if (upFirst) return VK_SUCCESS;
        if ((r = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE))) return r;
        return vkDeviceWaitIdle(dev);
    };
    // ui_redraw=1: a picture from the game's files (picture.bin, .bin2, .bin3 and the catalog icon .bin5: trtest
    // writes them, the image as the game uploads it and its drawing), drawn at 3x by pipe: the target rows must be
    // exactly the redrawn twin (made at the start of a command buffer after the first draw). gain: what the shader
    // multiplies red and blue, and green, by.
    // rowPtr (rowVbs' vertices, struct V): then twice as wide too, as the middle part of a button: the same twin.
    // Without the file: nothing.
    auto pictureCheck = [&](const char* name, const char* tag, VkPipeline pipe, VkPipeline other, VkPipelineLayout layout, VkBuffer vb,
                            const VkBuffer* rowVbs, float gainRB, float gainG, void* const* rowPtr = nullptr) -> int {
        char fn[MAX_PATH];
        snprintf(fn, sizeof fn, "%s\\%s", argv[1], name);
        FILE* f = nullptr;
        if (fopen_s(&f, fn, "rb") || !f) return 0;
        uint32_t wh[2] = {};
        bool ok = fread(wh, 4, 2, f) == 2 && wh[0] && wh[0] < 1024 && wh[1] && wh[1] < 512;
        const int w = (int)wh[0], h = (int)wh[1];
        std::vector<uint8_t> up((size_t)w * h * 4), big(up.size() * 9);
        ok = ok && fread(up.data(), 1, up.size(), f) == up.size() && fread(big.data(), 1, big.size(), f) == big.size();
        fclose(f);
        // the file is blue first, the test's images red first
        for (auto* v : {&up, &big})
            for (size_t i = 0; i < v->size(); i += 4) std::swap((*v)[i], (*v)[i + 2]);
        VkImage ip;
        VkImageView vp;
        CHECK(makeImage(w, h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &ip, &vp));
        CHECK(upload(ip, up, w, h));
        float mat[16];
        memcpy(mat, identity, sizeof mat);
        mat[0] = 3.0f * w / W;
        cur = Draw{pipe, other, layout, &set, 1, vb, VK_SHADER_STAGE_VERTEX_BIT, 64, mat, rowVbs};
        writeSet(vp);
        for (int rep = 0; rep < 3; ++rep) {
            CHECK(render(img));
            if (!rep && w == 74 && h == 37) Sleep(3000);  // a catalog icon: drawn on a thread of its own meanwhile
        }
        // each row's quad one texel and three target rows high, so that the layer can measure 3x on that axis
        auto spread = [&](float half) {
            for (int row = 0; row < 3; ++row)
                for (int k = 0; k < 6; ++k) ((V*)rowPtr[row])[k].uv[1] = rowV[row] + (quad[k].pos[1] < 0 ? -half : half);
        };
        for (int stretch = 1; stretch <= (rowPtr ? 2 : 1); ++stretch) {
            mat[0] = 3.0f * w * stretch / W;
            if (stretch > 1) {
                mat[5] = 3;
                spread(0.5f / h);
                CHECK(render(img));
                spread(0);
            }
            const float x0 = W / 2.0f - w * 1.5f * stretch;
            int bad = 0;
            for (uint32_t row = 0; row < H; row += 2)
                for (uint32_t x = 0; x < W; ++x) {
                    const int tx = (int)floorf((x + 0.5f - x0) / stretch), ty = (int)floorf(rowV[row] * h * 3);
                    for (int ch = 0; ch < 4; ++ch) {
                        const float v = tx < 0 || tx >= w * 3 ? 0 : big[((size_t)ty * w * 3 + tx) * 4 + ch] * (ch == 3 ? 1 : ch == 1 ? gainG : gainRB);
                        bad += abs(img[(row * W + x) * 4 + ch] - (int)lroundf(std::min(v, 255.0f))) > 1;
                    }
                }
            ok = ok && !bad;
            printf("%-15s %dx%d at %dx3: target rows exactly the redrawn picture (%d channels off) -> %s\n", tag, w, h, 3 * stretch, bad, bad ? "FAIL" : "ok");
        }
        cur.push = identity;
        failures += !ok;
        return 0;
    };

    // spcache: the #26 copies through the layer. Sprites are drawn with the game's #30/#26 (premultiplied blend, depth
    // test and write, a depth range per vertex) into a 3840x720 colour and D32 depth target, three times with the same
    // draws: frame A on the patched twin (no copies yet: they are asked for), frames B and C reading the copies where a
    // draw qualifies. B and C against A: see the checks below. The layer's counters must show copies made and read.
    if (!strcmp(argv[4], "spcache")) {
        if (argc < 9) {
            printf("FAIL spcache needs the #30/#26 shaders\n");
            return 1;
        }
        typedef void (*SetOv)(int);
        typedef void (*SpCnt)(uint64_t*);
        HMODULE lm = GetModuleHandleW(L"reticulayer.dll");
        SetOv setOv = lm ? (SetOv)GetProcAddress(lm, "reticulayerTestSetOverride") : nullptr;
        SpCnt spCnt = lm ? (SpCnt)GetProcAddress(lm, "reticulayerTestSpriteCache") : nullptr;
        if (!setOv || !spCnt) {
            printf("FAIL the layer's test exports not found\n");
            return 1;
        }
        setOv(1);
        const uint32_t TW = 3840, TH = 720;
        std::vector<uint32_t> v30 = ReadSpv(argv[7]), f26 = ReadSpv(argv[8]);
        if (v30.empty() || f26.empty()) {
            printf("FAIL reading #30/#26\n");
            return 1;
        }
        VkShaderModule m30, m26;
        smci.codeSize = v30.size() * 4;
        smci.pCode = v30.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m30));
        smci.codeSize = f26.size() * 4;
        smci.pCode = f26.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m26));
        // two sprites (40x32, and a smaller one with other noise): cut-out outline, a hole, a half-transparent band,
        // stripes, noise; R8 depth (255 = discarded)
        struct Spr {
            uint32_t w, h;
            VkImage col, dep;
            VkImageView vCol, vDep;
            VkDescriptorSet sets[2];
        };
        auto genSprite = [&](uint32_t SW, uint32_t SH, uint32_t seed, Spr& sp) -> VkResult {
            std::vector<uint8_t> col(SW * SH * 4, 0), dep(SW * SH, 255);
            for (uint32_t y = 0; y < SH; ++y)
                for (uint32_t x = 0; x < SW; ++x) {
                    const double ex = (x + 0.5 - SW / 2.0) / (SW / 2.0 - 1.5), ey = (y + 0.5 - SH / 2.0) / (SH / 2.0 - 1.5), e = ex * ex + ey * ey;
                    const bool hole = abs((int)x - (int)(SW * 2 / 3)) + abs((int)y - (int)(SH / 3)) <= 2;
                    if (e > 1 || hole) continue;
                    uint32_t hh = (x * 73856093u) ^ (y * 19349663u) ^ (seed * 83492791u);
                    hh = (hh ^ (hh >> 13)) * 1274126177u;
                    const int n = (int)(hh >> 24) % 41 - 20;
                    double r = 60 + 150.0 * x / (SW - 1), g = 40 + 170.0 * y / (SH - 1), b = 128 + 100 * sin(x * 0.7 + seed) * cos(y * 0.9);
                    if ((x + y + seed) % 5 == 0) r *= 0.3, g *= 0.3, b *= 0.3;
                    const int a = e > 0.72 && x > SW / 2 ? 128 : 255;
                    auto pm = [&](double v) { return (uint8_t)std::max(0, std::min(255, (int)lround(std::max(0.0, std::min(255.0, v + n)) * a / 255.0))); };
                    uint8_t* p = &col[(y * SW + x) * 4];
                    p[0] = pm(r), p[1] = pm(g), p[2] = pm(b), p[3] = (uint8_t)a;
                    dep[y * SW + x] = (uint8_t)(40 + x + y + seed * 7);
                }
            sp.w = SW, sp.h = SH;
            VkResult r = makeImage(SW, SH, su, &sp.col, &sp.vCol);
            if (!r) r = makeImage(SW, SH, su, &sp.dep, &sp.vDep, VK_FORMAT_R8_UNORM);
            if (!r) r = upload(sp.col, col, SW, SH);
            if (!r) r = upload(sp.dep, dep, SW, SH);
            return r;
        };
        Spr spr[2];
        CHECK(genSprite(40, 32, 0, spr[0]));
        CHECK(genSprite(28, 30, 3, spr[1]));
        VkImage tgt, dtg;
        VkImageView vTgt, vDtg;
        CHECK(makeImage(TW, TH, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &tgt, &vTgt));
        CHECK(makeImage(TW, TH, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &dtg, &vDtg, VK_FORMAT_D32_SFLOAT));
        VkAttachmentDescription atC[2] = {};
        for (int k = 0; k < 2; ++k) {
            atC[k].format = k ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
            atC[k].samples = VK_SAMPLE_COUNT_1_BIT;
            atC[k].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            atC[k].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            atC[k].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            atC[k].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            atC[k].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            atC[k].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        }
        VkAttachmentReference rC{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, rD{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subC{};
        subC.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subC.colorAttachmentCount = 1;
        subC.pColorAttachments = &rC;
        subC.pDepthStencilAttachment = &rD;
        VkSubpassDependency depC{0, VK_SUBPASS_EXTERNAL,
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                 VK_ACCESS_TRANSFER_READ_BIT, 0};
        VkRenderPassCreateInfo rpC{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rpC.attachmentCount = 2;
        rpC.pAttachments = atC;
        rpC.subpassCount = 1;
        rpC.pSubpasses = &subC;
        rpC.dependencyCount = 1;
        rpC.pDependencies = &depC;
        VkRenderPass rpS;
        CHECK(vkCreateRenderPass(dev, &rpC, nullptr, &rpS));
        VkImageView fbViews[2] = {vTgt, vDtg};
        VkFramebufferCreateInfo sfi = fci;
        sfi.renderPass = rpS;
        sfi.attachmentCount = 2;
        sfi.pAttachments = fbViews;
        sfi.width = TW;
        sfi.height = TH;
        VkFramebuffer fbS;
        CHECK(vkCreateFramebuffer(dev, &sfi, nullptr, &fbS));
        VkBuffer rbS, rbD;
        void *rbSPtr, *rbDPtr;
        CHECK(makeBuffer((VkDeviceSize)TW * TH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rbS, &rbSPtr));
        CHECK(makeBuffer((VkDeviceSize)TW * TH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rbD, &rbDPtr));
        VkDescriptorSetLayout two[2] = {dsl, dsl};
        VkPushConstantRange pcrS{VK_SHADER_STAGE_VERTEX_BIT, 0, 64};
        VkPipelineLayoutCreateInfo plS = plci;
        plS.setLayoutCount = 2;
        plS.pSetLayouts = two;
        plS.pushConstantRangeCount = 1;
        plS.pPushConstantRanges = &pcrS;
        VkPipelineLayout plSp;
        CHECK(vkCreatePipelineLayout(dev, &plS, nullptr, &plSp));
        struct V26 {
            float pos[3], col[4], uv[2], zr[2];
        };
        VkVertexInputBindingDescription vibS{0, sizeof(V26), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription viaS[4] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
                                                     {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12},
                                                     {2, 0, VK_FORMAT_R32G32_SFLOAT, 28},
                                                     {3, 0, VK_FORMAT_R32G32_SFLOAT, 36}};
        VkPipelineVertexInputStateCreateInfo visS = vis;
        visS.pVertexBindingDescriptions = &vibS;
        visS.vertexAttributeDescriptionCount = 4;
        visS.pVertexAttributeDescriptions = viaS;
        VkPipelineShaderStageCreateInfo stS[2] = {st[0], st[1]};
        stS[0].module = m30;
        stS[1].module = m26;
        // the game's P10: colour and alpha ONE / ONE_MINUS_SRC_ALPHA, depth test LESS_OR_EQUAL and write
        VkPipelineColorBlendAttachmentState cbaS{};
        cbaS.blendEnable = VK_TRUE;
        cbaS.srcColorBlendFactor = cbaS.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cbaS.dstColorBlendFactor = cbaS.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cbaS.colorWriteMask = 0xf;
        VkPipelineColorBlendStateCreateInfo cbsS = cbs;
        cbsS.pAttachments = &cbaS;
        VkPipelineDepthStencilStateCreateInfo dsS{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        dsS.depthTestEnable = dsS.depthWriteEnable = VK_TRUE;
        dsS.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkGraphicsPipelineCreateInfo gpS = gpci;
        gpS.pStages = stS;
        gpS.pVertexInputState = &visS;
        gpS.pColorBlendState = &cbsS;
        gpS.pDepthStencilState = &dsS;
        gpS.layout = plSp;
        gpS.renderPass = rpS;
        VkPipeline p26S;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpS, nullptr, &p26S));
        VkDescriptorPoolSize psS{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8};
        VkDescriptorPoolCreateInfo dpS{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpS.maxSets = 8;
        dpS.poolSizeCount = 1;
        dpS.pPoolSizes = &psS;
        VkDescriptorPool poolS;
        CHECK(vkCreateDescriptorPool(dev, &dpS, nullptr, &poolS));
        for (Spr& sp : spr) {
            VkDescriptorSetAllocateInfo daS{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            daS.descriptorPool = poolS;
            daS.descriptorSetCount = 2;
            daS.pSetLayouts = two;
            CHECK(vkAllocateDescriptorSets(dev, &daS, sp.sets));
            VkDescriptorImageInfo diS[2] = {{nearest, sp.vCol, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                            {nearest, sp.vDep, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
            VkWriteDescriptorSet wS[2] = {};
            for (int k = 0; k < 2; ++k) {
                wS[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                wS[k].dstSet = sp.sets[k];
                wS[k].descriptorCount = 1;
                wS[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                wS[k].pImageInfo = &diS[k];
            }
            vkUpdateDescriptorSets(dev, 2, wS, 0, nullptr);
        }
        // the draws; cls: what the copy path must do
        struct Item {
            int spr;
            double k, x0, y0;
            bool flip;
            float c[4], z0, z1;
            int cls;   // 0 read (white), 1 read (tinted), 2 read (translucent vertex alpha), 3 kept (the twin), 4 two quads
            int quads;
        };
        const char* clsName[5] = {"3x / 2x read, white", "3x read, tinted", "3x read, vertex alpha 0.6", "kept the twin", "3x read, 2 quads in a draw"};
        std::vector<Item> items;
        auto add = [&](int sp, double k, double x0, double y0, bool flip, const float* c, float z0, float z1, int cls, int quads = 1) {
            Item it{sp, k, x0, y0, flip, {c[0], c[1], c[2], c[3]}, z0, z1, cls, quads};
            items.push_back(it);
        };
        const float white[4] = {1, 1, 1, 1}, tint[4] = {0.62f, 0.81f, 0.47f, 1}, half[4] = {0.6f, 0.6f, 0.6f, 0.6f};
        for (int i = 0; i < 9; ++i) add(0, 3, 4 + 130 * i + i % 3, 4 + i / 3, false, white, 0.1f, 0.9f, 0);  // all 9 residues
        for (int i = 0; i < 3; ++i) add(1, 3, 1200 + 100 * i + i, 4, false, white, 0.2f, 0.7f, 0);
        for (int i = 0; i < 2; ++i) add(0, 2, 1520 + 90 * i, 6, false, white, 0.1f, 0.9f, 0);
        for (int i = 0; i < 3; ++i) add(0, 3, 4 + 130 * i + i, 110, false, tint, 0.1f, 0.9f, 1);
        for (int i = 0; i < 2; ++i) add(1, 3, 400 + 100 * i, 110, false, half, 0.3f, 0.8f, 2);
        for (int i = 0; i < 2; ++i) add(0, 3, 700 + 130 * i, 110, true, white, 0.1f, 0.9f, 3);   // flipped
        for (int i = 0; i < 2; ++i) add(0, 1.5, 1000 + 70 * i, 110, false, white, 0.1f, 0.9f, 3);  // 1.5x
        add(0, 3, 1200.5, 110, false, white, 0.1f, 0.9f, 3);                                   // off phase
        add(0, 3, 1400, 110, false, white, 0.1f, 0.9f, 4, 2);                                  // two quads in one draw
        // overlaps: sprite 1 over sprite 0, nearer and farther (marks and depth over other sprites)
        add(0, 3, 4, 230, false, white, 0.1f, 0.9f, 0);
        add(1, 3, 64, 250, false, white, 0.05f, 0.5f, 0);
        add(0, 3, 400, 230, false, white, 0.3f, 0.9f, 0);
        add(1, 3, 460, 250, false, white, 0.5f, 0.95f, 0);
        add(1, 3, 520, 260, false, tint, 0.0f, 0.4f, 1);
        const float pushS[16] = {2.0f / TW, 0, 0, 0, 0, 2.0f / TH, 0, 0, 0, 0, 1, 0, -1, -1, -0.0f, 1};
        std::vector<V26> vs;
        std::vector<std::pair<uint32_t, uint32_t>> drawRange;  // (first vertex, count) per item
        for (const Item& it : items) {
            drawRange.push_back({(uint32_t)vs.size(), (uint32_t)(6 * it.quads)});
            for (int q = 0; q < it.quads; ++q) {
                const Spr& sp = spr[it.spr];
                const float x0 = (float)(it.x0 + q * (sp.w * it.k + 9)), y0 = (float)it.y0, x1 = (float)(x0 + sp.w * it.k), y1 = (float)(y0 + sp.h * it.k);
                const float u0 = it.flip ? 1.0f : 0.0f, u1 = it.flip ? 0.0f : 1.0f, v0 = 0.0f, v1 = 1.0f;
                auto V = [&](float x, float y, float u, float v) { return V26{{x, y, 0}, {it.c[0], it.c[1], it.c[2], it.c[3]}, {u, v}, {it.z0, it.z1}}; };
                const V26 a = V(x0, y0, u0, v0), b = V(x1, y0, u1, v0), d = V(x1, y1, u1, v1), e = V(x0, y1, u0, v1);
                vs.insert(vs.end(), {a, b, d, d, e, a});
            }
        }
        VkBuffer vbS;
        void* vbSPtr;
        CHECK(makeBuffer(vs.size() * sizeof(V26), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbS, &vbSPtr));
        memcpy(vbSPtr, vs.data(), vs.size() * sizeof(V26));
        auto frame = [&](std::vector<uint8_t>& col, std::vector<float>& depth) -> VkResult {
            VkResult r;
            if ((r = vkBeginCommandBuffer(cb, &cbbi))) return r;
            VkClearValue clear[2];
            clear[0].color = {{40 / 255.0f, 60 / 255.0f, 80 / 255.0f, 1.0f}};
            clear[1].depthStencil = {1.0f, 0};
            VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rb.renderPass = rpS;
            rb.framebuffer = fbS;
            rb.renderArea = {{0, 0}, {TW, TH}};
            rb.clearValueCount = 2;
            rb.pClearValues = clear;
            vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cb, 0, 1, &vbS, &off);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p26S);
            vkCmdPushConstants(cb, plSp, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, pushS);
            VkViewport vpt{0, 0, (float)TW, (float)TH, 0, 1};
            VkRect2D sc{{0, 0}, {TW, TH}};
            vkCmdSetViewport(cb, 0, 1, &vpt);
            vkCmdSetScissor(cb, 0, 1, &sc);
            for (size_t i = 0; i < items.size(); ++i) {
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, plSp, 0, 2, spr[items[i].spr].sets, 0, nullptr);
                vkCmdDraw(cb, drawRange[i].second, 1, drawRange[i].first, 0);
            }
            vkCmdEndRenderPass(cb);
            VkBufferImageCopy bic{};
            bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            bic.imageExtent = {TW, TH, 1};
            vkCmdCopyImageToBuffer(cb, tgt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbS, 1, &bic);
            bic.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            vkCmdCopyImageToBuffer(cb, dtg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbD, 1, &bic);
            if ((r = vkEndCommandBuffer(cb))) return r;
            if ((r = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE))) return r;
            if ((r = vkDeviceWaitIdle(dev))) return r;
            col.assign((uint8_t*)rbSPtr, (uint8_t*)rbSPtr + (size_t)TW * TH * 4);
            depth.assign((float*)rbDPtr, (float*)rbDPtr + (size_t)TW * TH);
            return VK_SUCCESS;
        };
        std::vector<uint8_t> cA, cB, cC;
        std::vector<float> dA, dB, dC;
        uint64_t n0[4], n1[4], n2[4];
        spCnt(n0);
        CHECK(frame(cA, dA));
        spCnt(n1);
        CHECK(frame(cB, dB));
        spCnt(n2);
        CHECK(frame(cC, dC));
        uint64_t n3[4];
        spCnt(n3);
        const uint64_t readsA = n1[0] - n0[0], readsB = n2[0] - n1[0], readsC = n3[0] - n2[0], madeB = n2[1] - n1[1];
        uint64_t wantReads = 0;
        for (const Item& it : items) wantReads += it.cls != 3;
        printf("spcache counters: frame A read %llu draws from copies, frame B %llu (copies made before it %llu), frame C %llu; "
               "copies now %llu, failed %llu (draws that should read: %llu of %zu)\n",
               (unsigned long long)readsA, (unsigned long long)readsB, (unsigned long long)madeB, (unsigned long long)readsC,
               (unsigned long long)n3[2], (unsigned long long)n3[3], (unsigned long long)wantReads, items.size());
        bool ok = readsA == 0 && readsB == wantReads && readsC == wantReads && n3[3] == 0 && madeB == 3;
        failures += !ok;
        printf("%-15s copies made once (3: sprite 0 at 3x and 2x, sprite 1 at 3x) and read by every qualifying draw -> %s\n", "spcache count",
               ok ? "ok" : "FAIL");
        // the pixel each item owns (the last drawn wins where they overlap)
        std::vector<int> own((size_t)TW * TH, -1);
        for (size_t i = 0; i < items.size(); ++i) {
            const Item& it = items[i];
            const Spr& sp = spr[it.spr];
            for (int q = 0; q < it.quads; ++q) {
                const double x0 = it.x0 + q * (sp.w * it.k + 9), x1 = x0 + sp.w * it.k, y1 = it.y0 + sp.h * it.k;
                for (int y = (int)ceil(it.y0 - 0.5); y < (int)ceil(y1 - 0.5); ++y)
                    for (int x = (int)ceil(x0 - 0.5); x < (int)ceil(x1 - 0.5); ++x)
                        if (x >= 0 && y >= 0 && x < (int)TW && y < (int)TH) own[(size_t)y * TW + x] = (int)i;
            }
        }
        struct Acc {
            uint64_t pix = 0, drawn = 0, diff = 0, rgb1 = 0, rgbBig = 0, aMark = 0, aOther = 0, cov = 0, dDiff = 0;
            int maxRgb = 0, maxA = 0;
            double maxD = 0;
        };
        for (int pass = 0; pass < 2; ++pass) {
            const std::vector<uint8_t>& cX = pass ? cC : cB;
            const std::vector<float>& dX = pass ? dC : dB;
            Acc acc[6];  // per class, 5 = background
            for (size_t p = 0; p < own.size(); ++p) {
                const int o = own[p];
                Acc& a = acc[o < 0 ? 5 : items[o].cls];
                ++a.pix;
                const uint8_t *x = &cA[p * 4], *y = &cX[p * 4];
                const bool dx = dA[p] < 1.0f, dy = dX[p] < 1.0f;
                a.drawn += dx || dy;
                a.cov += dx != dy;
                if (dA[p] != dX[p]) {
                    ++a.dDiff;
                    a.maxD = std::max(a.maxD, (double)fabsf(dA[p] - dX[p]));
                }
                int dr = 0;
                for (int ch = 0; ch < 3; ++ch) dr = std::max(dr, abs((int)x[ch] - (int)y[ch]));
                const int da = abs((int)x[3] - (int)y[3]);
                if (!dr && !da) continue;
                ++a.diff;
                a.maxRgb = std::max(a.maxRgb, dr);
                a.rgb1 += dr == 1;
                a.rgbBig += dr > 1;
                if (da) {
                    if (x[3] >= 252 || y[3] >= 252) ++a.aMark;
                    else ++a.aOther, a.maxA = std::max(a.maxA, da);
                }
            }
            for (int c = 0; c < 6; ++c) {
                const Acc& a = acc[c];
                printf("spcache %s vs A, %-26s pixels %llu (drawn %llu): differ %llu; colour by 1 level %llu, more %llu (largest %d); "
                       "alpha: marks %llu, other %llu (largest %d); coverage %llu; depth differs %llu (largest %.3g)\n",
                       pass ? "C" : "B", c == 5 ? "background" : clsName[c], (unsigned long long)a.pix, (unsigned long long)a.drawn,
                       (unsigned long long)a.diff, (unsigned long long)a.rgb1, (unsigned long long)a.rgbBig, a.maxRgb,
                       (unsigned long long)a.aMark, (unsigned long long)a.aOther, a.maxA, (unsigned long long)a.cov,
                       (unsigned long long)a.dDiff, a.maxD);
            }
            // the twin's own spread: the nine 3x white draws of sprite 0 (items 0-8, the same sprite at 9 origins) against
            // item 0 in frame A, per draw: pixels whose mark or depth differ
            uint64_t selfMk = 0, selfDp = 0, worstMk = 0, worstDp = 0;
            for (int i = 1; i < 9; ++i) {
                const int ox0 = (int)items[0].x0, oy0 = (int)items[0].y0, ox = (int)items[i].x0, oy = (int)items[i].y0;
                uint64_t mk = 0, dp = 0;
                for (int y = 0; y < 96; ++y)
                    for (int x = 0; x < 120; ++x) {
                        const size_t p0 = (size_t)(oy0 + y) * TW + ox0 + x, p1 = (size_t)(oy + y) * TW + ox + x;
                        mk += cA[p0 * 4 + 3] != cA[p1 * 4 + 3];
                        dp += dA[p0] != dA[p1];
                    }
                selfMk = std::max(selfMk, mk), selfDp = std::max(selfDp, dp);
            }
            // the read draws against frame A, per draw (the pixels each owns)
            std::vector<uint64_t> mkI(items.size(), 0), dpI(items.size(), 0);
            for (size_t p = 0; p < own.size(); ++p)
                if (own[p] >= 0) {
                    mkI[own[p]] += cA[p * 4 + 3] != cX[p * 4 + 3];
                    dpI[own[p]] += dA[p] != dX[p];
                }
            for (size_t i = 0; i < items.size(); ++i)
                if (items[i].cls != 3) worstMk = std::max(worstMk, mkI[i]), worstDp = std::max(worstDp, dpI[i]);
            // the read is the twin at one place on screen: each read 3x draw of sprite 0 (items 0-8, the nine origins mod 3)
            // has marks and depth exactly as the twin's draw at one of the nine origins (colour within 1 level); the 2x
            // draws match the twin exactly in marks and depth
            int sameAs = -1;
            bool readBlocksAlike = true;
            auto blockEq = [&](int ia, const std::vector<uint8_t>& ca, const std::vector<float>& da, int ib,
                               const std::vector<uint8_t>& cb2, const std::vector<float>& db) {
                const int ax = (int)items[ia].x0, ay = (int)items[ia].y0, bx = (int)items[ib].x0, by = (int)items[ib].y0;
                for (int y = 0; y < 96; ++y)
                    for (int x = 0; x < 120; ++x) {
                        const size_t p0 = (size_t)(ay + y) * TW + ax + x, p1 = (size_t)(by + y) * TW + bx + x;
                        if (ca[p0 * 4 + 3] != cb2[p1 * 4 + 3] || da[p0] != db[p1]) return false;
                        for (int ch = 0; ch < 3; ++ch)
                            if (abs((int)ca[p0 * 4 + ch] - (int)cb2[p1 * 4 + ch]) > 1) return false;
                    }
                return true;
            };
            for (int j = 0; j < 9 && sameAs < 0; ++j)
                if (blockEq(0, cX, dX, j, cA, dA)) sameAs = j;
            for (int i = 1; i < 9; ++i) readBlocksAlike = readBlocksAlike && blockEq(0, cX, dX, i, cX, dX);
            uint64_t at2x = 0;
            for (size_t p = 0; p < own.size(); ++p) {
                const int o = own[p];
                if (o >= 0 && items[o].k == 2 && (cA[p * 4 + 3] != cX[p * 4 + 3] || dA[p] != dX[p])) ++at2x;
            }
            const bool okT = sameAs >= 0 && readBlocksAlike && at2x == 0;
            failures += !okT;
            printf("%-15s frame %s: the nine read 3x draws alike %s; equal to the twin's draw at origin %d of 9 (marks and depth "
                   "exact); 2x draws: marks or depth differ at %llu pixels -> %s\n", "spcache place", pass ? "C" : "B",
                   readBlocksAlike ? "yes" : "NO", sameAs, (unsigned long long)at2x, okT ? "ok" : "FAIL");
            // must hold: draws that keep the twin and the background exactly; read draws: colour within 1 level, coverage
            // exact, alpha only at marks, and per draw no more marks or depths differ than between the twin's own draws of
            // one sprite at other origins (ties the twin breaks by the pixel's place on screen)
            bool okK = acc[3].diff == 0 && acc[3].dDiff == 0 && acc[5].diff == 0 && acc[5].dDiff == 0;
            bool okR = worstMk <= selfMk && worstDp <= selfDp;
            for (int c : {0, 1, 2, 4}) okR &= acc[c].rgbBig == 0 && acc[c].cov == 0 && acc[c].aOther == 0;
            failures += !okK + !okR;
            printf("%-15s frame %s: per draw, marks / depths that differ: read vs the twin at most %llu / %llu; the twin between "
                   "origins at most %llu / %llu\n", "spcache spread", pass ? "C" : "B", (unsigned long long)worstMk,
                   (unsigned long long)worstDp, (unsigned long long)selfMk, (unsigned long long)selfDp);
            printf("%-15s frame %s: draws that keep the twin and the background unchanged -> %s; read draws: colour within 1 level, "
                   "coverage exact, alpha only at marks, marks and depth within the twin's own spread -> %s\n", "spcache image",
                   pass ? "C" : "B", okK ? "ok" : "FAIL", okR ? "ok" : "FAIL");
        }
        if (failures) {
            printf("%d FAILURE(S)\n", failures);
            return 1;
        }
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    // piccache: a screen like the neighbourhood's (a 1024x768 picture, two of 800x600 and 100 small ones over it, at 3x into
    // 3840x2160), through #16/#15, half of the small ones blended with straight alpha. Frame A on the upscale twin (the
    // copies are asked for), frames B and C reading them: every colour within 2 levels of A (a copy is 8-bit, and a
    // blended pixel is rounded once more). Then one picture gets the texels of another: the next frame must show those,
    // not its old copy. Also prints the GPU time of each frame.
    if (!strcmp(argv[4], "piccache")) {
        typedef void (*SetOv)(int);
        typedef void (*SpCnt)(uint64_t*);
        HMODULE lm = GetModuleHandleW(L"reticulayer.dll");
        SetOv setOv = lm ? (SetOv)GetProcAddress(lm, "reticulayerTestSetOverride") : nullptr;
        SpCnt spCnt = lm ? (SpCnt)GetProcAddress(lm, "reticulayerTestSpriteCache") : nullptr;
        if (!setOv || !spCnt) return printf("FAIL the layer's test exports not found\n"), 1;
        setOv(1);
        DFN(vkCreateQueryPool);
        DFN(vkCmdResetQueryPool);
        DFN(vkCmdWriteTimestamp);
        DFN(vkGetQueryPoolResults);
        IFN(vkGetPhysicalDeviceProperties);
        VkPhysicalDeviceProperties pp;
        vkGetPhysicalDeviceProperties(pd, &pp);
        const uint32_t TW = 3840, TH = 2160, K = 3;
        struct Pic {
            uint32_t w, h, x, y;
            bool straight;
            VkImage img;
            VkImageView view;
            VkDescriptorSet set;
            std::vector<uint8_t> px;
        };
        std::vector<Pic> pics;
        auto addPic = [&](uint32_t w, uint32_t h, uint32_t x, uint32_t y, bool straight) {
            Pic p{w, h, x, y, straight, {}, {}, {}, std::vector<uint8_t>((size_t)w * h * 4)};
            const uint32_t seed = (uint32_t)pics.size() + 1;
            for (uint32_t v = 0; v < h; ++v)
                for (uint32_t u = 0; u < w; ++u) {
                    const double ex = (u + 0.5 - w / 2.0) / (w / 2.0), ey = (v + 0.5 - h / 2.0) / (h / 2.0);
                    const uint32_t hh = (((u * 73856093u) ^ (v * 19349663u) ^ (seed * 83492791u)) * 1274126177u) >> 24;
                    // the large ones opaque, the small ones cut out with a half-transparent rim
                    const int a = w > 700 || ex * ex + ey * ey < 0.8 ? 255 : ex * ex + ey * ey < 1 ? 128 : 0;
                    uint8_t* o = &p.px[((size_t)v * w + u) * 4];
                    for (int c = 0; c < 3; ++c) {
                        int q = (int)(128 + 90 * sin(u * 0.13 * (c + 1) + seed) * cos(v * 0.21) + (int)(hh % 31) - 15);
                        if ((u / 7 + v / 5 + seed) % 6 == 0) q /= 3;
                        o[c] = (uint8_t)(straight ? q : q * a / 255);
                    }
                    o[3] = (uint8_t)a;
                }
            pics.push_back(p);
        };
        addPic(1024, 768, 0, 0, false);
        addPic(800, 600, 0, 100, false);
        addPic(800, 600, 480, 120, false);
        for (uint32_t i = 0; i < 100; ++i) addPic(113 + i % 2 * 8, 61, 5 + i % 10 * 126, 40 + i / 10 * 66, i % 2 != 0);
        VkDescriptorPoolSize psP{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 128};
        VkDescriptorPoolCreateInfo dpP = dpci;
        dpP.maxSets = 128, dpP.pPoolSizes = &psP;
        VkDescriptorPool poolP;
        CHECK(vkCreateDescriptorPool(dev, &dpP, nullptr, &poolP));
        for (Pic& p : pics) {
            CHECK(makeImage(p.w, p.h, su, &p.img, &p.view));
            CHECK(upload(p.img, p.px, p.w, p.h));
            VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            da.descriptorPool = poolP, da.descriptorSetCount = 1, da.pSetLayouts = &dsl;
            CHECK(vkAllocateDescriptorSets(dev, &da, &set));
            writeSet(p.view);
            p.set = set;
        }
        VkImage tgt;
        VkImageView vTgt;
        CHECK(makeImage(TW, TH, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &tgt, &vTgt));
        VkFramebufferCreateInfo fP = fci;
        fP.pAttachments = &vTgt, fP.width = TW, fP.height = TH;
        VkFramebuffer fbP;
        CHECK(vkCreateFramebuffer(dev, &fP, nullptr, &fbP));
        VkBuffer rbP, vbP;
        void *rbPtr, *vbPtr;
        CHECK(makeBuffer((VkDeviceSize)TW * TH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rbP, &rbPtr));
        CHECK(makeBuffer(pics.size() * 6 * sizeof(V), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbP, &vbPtr));
        for (size_t i = 0; i < pics.size(); ++i) {
            const Pic& p = pics[i];
            const float x0 = (float)p.x, y0 = (float)p.y, x1 = x0 + p.w, y1 = y0 + p.h;
            auto vx = [&](float x, float y, float u, float v) { return V{{x, y, 0}, {1, 1, 1, 1}, {u, v}}; };
            const V q[6] = {vx(x0, y0, 0, 0), vx(x1, y0, 1, 0), vx(x1, y1, 1, 1), vx(x1, y1, 1, 1), vx(x0, y1, 0, 1), vx(x0, y0, 0, 0)};
            memcpy((V*)vbPtr + i * 6, q, sizeof q);
        }
        VkPipelineColorBlendAttachmentState at{};
        at.blendEnable = VK_TRUE;
        at.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        at.dstColorBlendFactor = at.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        at.colorWriteMask = 0xf;
        VkPipelineColorBlendStateCreateInfo cbP = cbs;
        cbP.pAttachments = &at;
        st[1].module = fsm;
        VkGraphicsPipelineCreateInfo gpP = gpci;
        gpP.pColorBlendState = &cbP;
        VkPipeline pipeP[2];  // premultiplied, straight
        for (int k = 0; k < 2; ++k) {
            at.srcColorBlendFactor = k ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
            CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpP, nullptr, &pipeP[k]));
        }
        VkQueryPoolCreateInfo qp{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qp.queryType = VK_QUERY_TYPE_TIMESTAMP, qp.queryCount = 2;
        VkQueryPool qpool;
        CHECK(vkCreateQueryPool(dev, &qp, nullptr, &qpool));
        const float push[16] = {2.0f / 1280, 0, 0, 0, 0, 2.0f / 720, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
        double ms = 0;
        auto frame = [&](std::vector<uint8_t>& out) -> VkResult {
            VkResult r;
            if ((r = vkBeginCommandBuffer(cb, &cbbi))) return r;
            vkCmdResetQueryPool(cb, qpool, 0, 2);
            VkClearValue clear{};
            VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rb.renderPass = rp, rb.framebuffer = fbP, rb.renderArea = {{0, 0}, {TW, TH}};
            rb.clearValueCount = 1, rb.pClearValues = &clear;
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 0);
            vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cb, 0, 1, &vbP, &off);
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, push);
            VkViewport vpt{0, 0, (float)TW, (float)TH, 0, 1};
            VkRect2D sc{{0, 0}, {TW, TH}};
            vkCmdSetViewport(cb, 0, 1, &vpt);
            vkCmdSetScissor(cb, 0, 1, &sc);
            for (size_t i = 0; i < pics.size(); ++i) {
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeP[pics[i].straight]);
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &pics[i].set, 0, nullptr);
                vkCmdDraw(cb, 6, 1, (uint32_t)i * 6, 0);
            }
            vkCmdEndRenderPass(cb);
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 1);
            VkBufferImageCopy bic{};
            bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            bic.imageExtent = {TW, TH, 1};
            vkCmdCopyImageToBuffer(cb, tgt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbP, 1, &bic);
            if ((r = vkEndCommandBuffer(cb))) return r;
            if ((r = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE))) return r;
            if ((r = vkDeviceWaitIdle(dev))) return r;
            uint64_t t[2] = {};
            if ((r = vkGetQueryPoolResults(dev, qpool, 0, 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT))) return r;
            ms = (t[1] - t[0]) * pp.limits.timestampPeriod / 1e6;
            out.assign((uint8_t*)rbPtr, (uint8_t*)rbPtr + (size_t)TW * TH * 4);
            return VK_SUCCESS;
        };
        // frames A-D: the images, the layer's counters before each and after the last, the GPU times
        std::vector<uint8_t> f[4];
        uint64_t n[5][4];
        double t[4];
        spCnt(n[0]);
        for (int k = 0; k < 4; ++k) {
            if (k == 3) CHECK(upload(pics.back().img, pics[pics.size() - 3].px, pics.back().w, pics.back().h));
            CHECK(frame(f[k]));
            t[k] = ms;
            spCnt(n[k + 1]);
        }
        const uint64_t all = pics.size(), rd[4] = {n[1][0] - n[0][0], n[2][0] - n[1][0], n[3][0] - n[2][0], n[4][0] - n[3][0]};
        const bool okN = rd[0] == 0 && rd[1] == all && rd[2] == all && rd[3] == all - 1 && n[4][3] == 0 && n[4][1] - n[0][1] == all;
        failures += !okN;
        printf("piccache count  pictures read from copies in frames A-D: %llu %llu %llu %llu of %llu, copies made %llu, failed %llu -> %s\n",
               (unsigned long long)rd[0], (unsigned long long)rd[1], (unsigned long long)rd[2], (unsigned long long)rd[3],
               (unsigned long long)all, (unsigned long long)(n[4][1] - n[0][1]), (unsigned long long)n[4][3], okN ? "ok" : "FAIL");
        for (int k = 1; k < 3; ++k) {
            uint64_t diff = 0;
            int big = 0;
            for (size_t i = 0; i < f[0].size(); ++i) {
                const int d = abs((int)f[0][i] - (int)f[k][i]);
                diff += d != 0, big = std::max(big, d);
            }
            failures += big > 2;
            printf("piccache image  frame %c against A: %llu of %llu values differ, by at most %d -> %s\n", 'A' + k, (unsigned long long)diff,
                   (unsigned long long)f[0].size(), big, big > 2 ? "FAIL" : "ok");
        }
        const Pic &pa = pics[pics.size() - 3], &pb = pics.back();  // (their middles: opaque)
        int off = 0;
        for (uint32_t y = pa.h; y < pa.h * 2; ++y)
            for (uint32_t x = pa.w; x < pa.w * 2; ++x)
                for (int c = 0; c < 3; ++c)
                    off = std::max(off, abs((int)f[3][(((size_t)pa.y * K + y) * TW + pa.x * K + x) * 4 + c] -
                                            (int)f[3][(((size_t)pb.y * K + y) * TW + pb.x * K + x) * 4 + c]));
        failures += off > 2;
        printf("piccache upload the picture uploaded again shows its new texels (off by at most %d) -> %s\n", off, off > 2 ? "FAIL" : "ok");
        printf("piccache time   GPU ms: frame A %.2f, B %.2f, C %.2f\n", t[0], t[1], t[2]);
        if (failures) return printf("%d FAILURE(S)\n", failures), 1;
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    // roundbox (ui_redraw=1): the round menu's boxes, as the game draws them (nine rectangles, 54 vertices, #05 / #04,
    // no blending), at 3x, 1.5x and 1x, with the override off (the game's own drawing) and on. On: the corners are the
    // circle (model: its area in each pixel), everything else is exactly the game's: the sides, the alpha (255), draws
    // of 54 vertices that are no box, the plain draw right after a box (no new vertex buffer or pipeline), all of 1x.
    if (!strcmp(argv[4], "roundbox")) {
        typedef void (*SetOv)(int);
        HMODULE lm = GetModuleHandleW(L"reticulayer.dll");
        SetOv setOv = lm ? (SetOv)GetProcAddress(lm, "reticulayerTestSetOverride") : nullptr;
        if (!setOv || argc < 7) return printf("FAIL roundbox: test export or shaders missing\n"), 1;
        struct BV {
            float p[3];
            uint32_t c;
        };
        struct Box {
            int x, y, w, h;
            uint32_t col;
            int spoil;  // 0: a box; 1: one rectangle a unit off; 2: two colours; 3: half transparent; 4: a triangle
                        // twice; 5: too narrow
        };
        const uint32_t blue = 0xFF882800, red = 0xFF2010C0;
        const Box boxes[] = {{20, 20, 66, 29, blue, 0},  {101, 33, 49, 29, red, 0},  {200, 21, 152, 30, blue, 0}, {21, 81, 15, 15, blue, 0},
                             {60, 80, 66, 29, blue, 1},  {140, 80, 66, 29, blue, 2}, {220, 80, 66, 29, 0x80882800, 3}, {300, 80, 66, 29, blue, 4},
                             {20, 130, 14, 29, blue, 5}};
        const int nb = (int)(sizeof boxes / sizeof boxes[0]);
        std::vector<BV> verts;
        auto rect = [&](float x0, float y0, float x1, float y1, uint32_t c) {  // (the game's order)
            const BV q[6] = {{{x0, y0, 0}, c}, {{x1, y0, 0}, c}, {{x1, y1, 0}, c}, {{x1, y1, 0}, c}, {{x0, y1, 0}, c}, {{x0, y0, 0}, c}};
            verts.insert(verts.end(), q, q + 6);
        };
        for (const Box& b : boxes) {
            const size_t at = verts.size();
            const float L = b.x + 1.875f, T = b.y + 1.875f, R = b.x + b.w - 1.875f, B = b.y + b.h - 1.875f;
            rect(L, T, R, B, b.col);
            for (int i = 1; i < 3; ++i) {
                const float in = i == 1 ? 1.0f : 3.0f, k = (float)i;
                rect(L + in, T - k, R - in, T - k + 1, b.col);
                rect(L + in, B + k - 1, R - in, B + k, b.col);
                rect(L - k, T + in, L - k + 1, B - in, b.col);
                rect(R + k - 1, T + in, R + k, B - in, b.col);
            }
            if (b.spoil == 1) for (int i = 48; i < 54; ++i) verts[at + i].p[0] += 1;
            if (b.spoil == 2) for (int i = 6; i < 12; ++i) verts[at + i].c = red;
            if (b.spoil == 4) for (int i = 3; i < 6; ++i) verts[at + i] = verts[at + i - 3];
            rect(b.x + 4.0f, b.y + b.h + 5.0f, b.x + 12.0f, b.y + b.h + 9.0f, 0x40302010);  // the plain draw after it
        }
        VkBuffer vb;
        void* p;
        CHECK(makeBuffer(verts.size() * sizeof(BV) + 64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb, &p));
        memcpy((uint8_t*)p + 64, verts.data(), verts.size() * sizeof(BV));
        VkPipelineShaderStageCreateInfo stB[2] = {st[0], st[1]};
        for (int k = 0; k < 2; ++k) {
            const std::vector<uint32_t> code = ReadSpv(argv[5 + k]);
            smci.codeSize = code.size() * 4, smci.pCode = code.data();
            if (code.empty()) return printf("FAIL reading %s\n", argv[5 + k]), 1;
            CHECK(vkCreateShaderModule(dev, &smci, nullptr, &stB[k].module));
        }
        VkVertexInputBindingDescription bB{0, sizeof(BV), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription aB[2] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12}};
        VkPipelineVertexInputStateCreateInfo vB = vis;
        vB.pVertexBindingDescriptions = &bB, vB.vertexAttributeDescriptionCount = 2, vB.pVertexAttributeDescriptions = aB;
        VkGraphicsPipelineCreateInfo gB = gpci;
        gB.pStages = stB, gB.pVertexInputState = &vB;
        VkPipeline pipeB;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gB, nullptr, &pipeB));
        const uint32_t TW = 1200, TH = 540;
        VkImage tgt;
        VkImageView vTgt;
        CHECK(makeImage(TW, TH, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &tgt, &vTgt));
        VkFramebufferCreateInfo fB = fci;
        fB.pAttachments = &vTgt, fB.width = TW, fB.height = TH;
        VkFramebuffer fbB;
        CHECK(vkCreateFramebuffer(dev, &fB, nullptr, &fbB));
        VkBuffer rbB;
        void* rbPtr;
        CHECK(makeBuffer((VkDeviceSize)TW * TH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rbB, &rbPtr));
        struct Setup {
            float scale, dx;  // dx: the viewport's place
            bool flip;        // upside down (the matrix), from the target's lower edge
            int alpha;        // the target's before
        };
        auto frame = [&](const Setup& u, std::vector<uint8_t>& out) -> VkResult {
            const float scale = u.scale;
            const int bg[4] = {51, 102, 153, u.alpha};
            VkResult r;
            if ((r = vkBeginCommandBuffer(cb, &cbbi))) return r;
            VkClearValue clear{};
            for (int c = 0; c < 4; ++c) clear.color.float32[c] = bg[c] / 255.0f;
            VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rb.renderPass = rp, rb.framebuffer = fbB, rb.renderArea = {{0, 0}, {TW, TH}};
            rb.clearValueCount = 1, rb.pClearValues = &clear;
            vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
            const VkDeviceSize off = 64;
            const float sy = u.flip ? -1.0f : 1.0f, push[16] = {2.0f / 1280, 0, 0, 0, 0, sy * 2 / 720, 0, 0, 0, 0, 1, 0, -1, -sy, 0, 1};
            const VkViewport vpt{u.dx, u.flip ? TH - 720 * scale : 0, 1280 * scale, 720 * scale, 0, 1};
            const VkRect2D sc{{0, 0}, {TW, TH}};
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeB);
            vkCmdBindVertexBuffers(cb, 0, 1, &vb, &off);
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, push);
            vkCmdSetViewport(cb, 0, 1, &vpt);
            vkCmdSetScissor(cb, 0, 1, &sc);
            for (int i = 0; i < nb; ++i) {
                vkCmdDraw(cb, 54, 1, i * 60, 0);
                vkCmdDraw(cb, 6, 1, i * 60 + 54, 0);
            }
            vkCmdEndRenderPass(cb);
            VkBufferImageCopy bic{};
            bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            bic.imageExtent = {TW, TH, 1};
            vkCmdCopyImageToBuffer(cb, tgt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbB, 1, &bic);
            if ((r = vkEndCommandBuffer(cb))) return r;
            if ((r = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE))) return r;
            if ((r = vkDeviceWaitIdle(dev))) return r;
            out.assign((uint8_t*)rbPtr, (uint8_t*)rbPtr + (size_t)TW * TH * 4);
            return VK_SUCCESS;
        };
        for (const Setup& u : {Setup{3, 0, false, 255}, Setup{1.5f, 0, false, 255}, Setup{1, 0, false, 255}, Setup{3, 7.25f, true, 0}}) {
            const float scale = u.scale;
            const int bg[4] = {51, 102, 153, u.alpha};
            std::vector<uint8_t> f[3];
            for (int k = 0; k < 3; ++k) {  // the game's own, round, round again (the vertices of the frame before)
                setOv(k != 0);
                CHECK(frame(u, f[k]));
            }
            std::vector<uint8_t> want = f[0];
            std::vector<uint8_t> corner((size_t)TW * TH);
            int changed = 0;
            for (const Box& b : boxes) {
                if (b.spoil || scale == 1) continue;
                // the box's pixels, as the game covers them
                auto px = [&](float x) { return (int)ceilf(x * scale + u.dx - 0.5f); };
                auto py = [&](float y) { return (int)ceilf((u.flip ? TH - y * scale : y * scale) - 0.5f); };
                const int x0 = px(b.x - 0.125f), x1 = px(b.x + b.w + 0.125f);
                const int ya = py(b.y - 0.125f), yb = py(b.y + b.h + 0.125f), y0 = std::min(ya, yb), y1 = std::max(ya, yb);
                const float r = 7.5f * scale;
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) {
                        const float mx = x < x0 + r ? x0 + r : x1 - r, my = y < y0 + r ? y0 + r : y1 - r;
                        if ((x >= x0 + r && x + 1 <= x1 - r) || (y >= y0 + r && y + 1 <= y1 - r)) continue;
                        int in = 0;
                        for (int s = 0; s < 256; ++s) {
                            const float sx = x + (s % 16 + 0.5f) / 16, sy = y + (s / 16 + 0.5f) / 16;
                            const bool out = (sx < x0 + r || sx > x1 - r) && (sy < y0 + r || sy > y1 - r);
                            in += !out || (sx - mx) * (sx - mx) + (sy - my) * (sy - my) <= r * r;
                        }
                        const size_t at = (size_t)y * TW + x;
                        corner[at] = in > 0 && in < 256 ? 2 : 1;
                        for (int c = 0; c < 4; ++c)
                            want[at * 4 + c] = (uint8_t)lroundf(bg[c] + ((int)(b.col >> 8 * c & 255) - bg[c]) * in / 256.0f);
                        changed += corner[at] == 2;
                    }
            }
            int bad = 0, soft = 0, again = 0;
            for (size_t i = 0; i < want.size(); ++i) {
                const int d = abs((int)f[1][i] - (int)want[i]);
                if (corner[i / 4] == 2 && (i % 4 != 3 || u.alpha != 255)) soft = std::max(soft, d);
                else bad += d > (corner[i / 4] == 1 && i % 4 != 3 ? 1 : 0);  // an opaque target's alpha: always exact
                again += f[1][i] != f[2][i];
            }
            // the edge ramp against the true area of the pixel: at most a tenth of the largest distance
            const bool same = f[0] == f[1], ok = !bad && soft <= 25 && !again && (scale == 1 ? same : !same && changed > 100);
            failures += !ok;
            printf("roundbox %.1fx%s  %d pixels on a round edge, off by at most %d; %d other values wrong, "
                   "%d differ in the next frame -> %s\n",
                   scale, u.flip ? " upside down, on a clear target" : "", changed, soft, bad, again, ok ? "ok" : "FAIL");
        }
        // the layer's 256 places (12 taken above) filled by the same four boxes at 61 more places on the target: then new
        // boxes are the game's own, and those with a place stay round
        std::vector<uint8_t> full, own, last, again;
        setOv(1);
        for (int n = 1; n <= 61; ++n) CHECK(frame(Setup{3, (float)n, false, 255}, last));
        CHECK(frame(Setup{3, 62, false, 255}, full));
        CHECK(frame(Setup{3, 61, false, 255}, again));
        setOv(0);
        CHECK(frame(Setup{3, 62, false, 255}, own));
        const bool okFull = full == own && again == last;
        failures += !okFull;
        printf("roundbox places  all taken: new boxes the game's own, the others still round -> %s\n", okFull ? "ok" : "FAIL");
        vkDestroyDevice(dev, nullptr);  // (the layer frees its boxes and writes its summary)
        if (failures) return printf("%d FAILURE(S)\n", failures), 1;
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    // edgebig: the world edge filters at full size (3840x2160, or OVTEST_SIZE=<w>x<h>): a world pass with an uploaded depth
    // (a sloped ground with rough patches, 260 turned boxes standing on it with a crease down the front, some of them
    // marked as piece ends) and the 1:1 copy, OVTEST_RUNS times (6; the layer learns the depth in the first). The last
    // copy goes to OVTEST_DUMP. OVTEST_PIC=<file> (raw RGBA, the same size) replaces the drawn picture. Prints the GPU
    // time of the passes after the world pass and of the world copy, the best of the runs after the first.
    if (!strcmp(argv[4], "edgebig")) {
        DFN(vkCreateQueryPool);
        DFN(vkCmdResetQueryPool);
        DFN(vkCmdWriteTimestamp);
        DFN(vkGetQueryPoolResults);
        IFN(vkGetPhysicalDeviceProperties);
        VkPhysicalDeviceProperties pp;
        vkGetPhysicalDeviceProperties(pd, &pp);
        uint32_t BW = 3840, BH = 2160;
        if (const char* z = getenv("OVTEST_SIZE")) sscanf(z, "%ux%u", &BW, &BH);
        std::vector<uint8_t> col((size_t)BW * BH * 4);
        std::vector<float> dep((size_t)BW * BH);
        auto hash = [](uint32_t a, uint32_t b) { return ((a * 73856093u) ^ (b * 19349663u)) * 1274126177u >> 16; };
        for (uint32_t y = 0; y < BH; ++y)
            for (uint32_t x = 0; x < BW; ++x) {
                const size_t i = (size_t)y * BW + x;
                const uint32_t h = hash(x / 3, y / 3);  // (the game's art: texels of 3 pixels)
                const bool lawn = (x / 700 + y / 500) % 2 == 0;
                dep[i] = 0.9f - 8e-5f * y + 1e-5f * x + (lawn ? (h & 255) * 1e-7f : 0.0f);
                for (int c = 0; c < 3; ++c) col[i * 4 + c] = (uint8_t)(lawn ? 60 + 40 * (c == 1) + h % 48 : 150 + 10 * c + ((x / 96 + y / 96) % 2) * 20);
                col[i * 4 + 3] = 255;
            }
        for (uint32_t b = 0; b < 260; ++b) {
            const float cx = (float)(hash(b, 1) % BW), cy = (float)(hash(b, 2) % BH), a = (hash(b, 3) % 628) * 0.005f;
            const float w = 20.0f + hash(b, 4) % 160, h = 20.0f + hash(b, 5) % 160, ca = cosf(a), sa = sinf(a);
            const float d0 = 0.9f - 8e-5f * cy + 1e-5f * cx - 0.02f - (hash(b, 6) % 100) * 1e-4f;
            const int r = (int)(w + h) + 1;
            for (int y = (int)cy - r; y <= (int)cy + r; ++y)
                for (int x = (int)cx - r; x <= (int)cx + r; ++x) {
                    if (x < 0 || y < 0 || x >= (int)BW || y >= (int)BH) continue;
                    const float u = (x - cx) * ca + (y - cy) * sa, v = (y - cy) * ca - (x - cx) * sa;
                    if (fabsf(u) > w || fabsf(v) > h) continue;
                    const size_t i = (size_t)y * BW + x;
                    const float d = d0 + (u > 0 ? 3e-5f * u : -1e-5f * u);
                    if (d >= dep[i]) continue;
                    dep[i] = d;
                    for (int c = 0; c < 3; ++c) col[i * 4 + c] = (uint8_t)(hash(b, 7 + c) % 170 + (u > 0 ? 70 : 10) + (((int)(v + 1000) / 24) & 1) * 12);
                    col[i * 4 + 3] = b % 3 ? 255 : fabsf(u) > w - 2 ? (u > 0 ? 254 : 253) : 252;
                }
        }
        if (const char* pf = getenv("OVTEST_PIC")) {
            FILE* f = fopen(pf, "rb");
            if (!f || fread(col.data(), 1, col.size(), f) != col.size()) return printf("FAIL OVTEST_PIC\n"), 1;
            fclose(f);
        }
        VkImage cI, dI, tI;
        VkImageView cV, dV, tV;
        CHECK(makeImage(BW, BH, su | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &cI, &cV));
        CHECK(makeImage(BW, BH, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                        &dI, &dV, VK_FORMAT_D32_SFLOAT));
        CHECK(makeImage(BW, BH, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &tI, &tV));
        CHECK(upload(cI, col, BW, BH));
        VkAttachmentDescription wa[2] = {};
        wa[0].format = VK_FORMAT_R8G8B8A8_UNORM, wa[0].samples = VK_SAMPLE_COUNT_1_BIT;
        wa[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, wa[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        wa[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, wa[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        wa[0].initialLayout = wa[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        wa[1] = wa[0];
        wa[1].format = VK_FORMAT_D32_SFLOAT;
        wa[1].initialLayout = wa[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference cr{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, dr{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription ws{};
        ws.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        ws.colorAttachmentCount = 1, ws.pColorAttachments = &cr, ws.pDepthStencilAttachment = &dr;
        VkRenderPassCreateInfo wci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        wci.attachmentCount = 2, wci.pAttachments = wa, wci.subpassCount = 1, wci.pSubpasses = &ws;
        VkRenderPass rpB;
        CHECK(vkCreateRenderPass(dev, &wci, nullptr, &rpB));
        VkImageView wv[2] = {cV, dV};
        VkFramebufferCreateInfo wfi = fci;
        wfi.renderPass = rpB, wfi.attachmentCount = 2, wfi.pAttachments = wv, wfi.width = BW, wfi.height = BH;
        VkFramebuffer fbB, fbT;
        CHECK(vkCreateFramebuffer(dev, &wfi, nullptr, &fbB));
        wfi.renderPass = rp, wfi.attachmentCount = 1, wfi.pAttachments = &tV;
        CHECK(vkCreateFramebuffer(dev, &wfi, nullptr, &fbT));
        st[1].module = fsm;
        VkPipeline pipeB;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeB));
        VkBuffer dB, rbB, vbB;
        void *dP, *rbQ, *vbQ;
        CHECK(makeBuffer(dep.size() * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &dB, &dP));
        CHECK(makeBuffer(col.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rbB, &rbQ));
        CHECK(makeBuffer(6 * sizeof(V), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbB, &vbQ));
        memcpy(dP, dep.data(), dep.size() * 4);
        auto vx = [](float x, float y) { return V{{x * 2 - 1, y * 2 - 1, 0}, {1, 1, 1, 1}, {x, y}}; };
        const V q[6] = {vx(0, 0), vx(1, 0), vx(1, 1), vx(1, 1), vx(0, 1), vx(0, 0)};
        memcpy(vbQ, q, sizeof q);
        VkQueryPoolCreateInfo qp{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qp.queryType = VK_QUERY_TYPE_TIMESTAMP, qp.queryCount = 3;
        VkQueryPool qpool;
        CHECK(vkCreateQueryPool(dev, &qp, nullptr, &qpool));
        CHECK(allocSet());
        writeSet(cV);
        const float push[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        const int runs = getenv("OVTEST_RUNS") ? atoi(getenv("OVTEST_RUNS")) : 6;  // (100 or more for the time: the GPU clocks up)
        double best[2] = {1e9, 1e9};
        for (int run = 0; run < runs; ++run) {
            CHECK(vkBeginCommandBuffer(cb, &cbbi));
            vkCmdResetQueryPool(cb, qpool, 0, 3);
            VkImageMemoryBarrier db{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            db.srcQueueFamilyIndex = db.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            db.image = dI, db.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            db.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, db.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &db);
            VkBufferImageCopy bic{};
            bic.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
            bic.imageExtent = {BW, BH, 1};
            vkCmdCopyBufferToImage(cb, dB, dI, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
            db.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, db.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            db.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            db.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0, nullptr, 1, &db);
            VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rb.renderPass = rpB, rb.framebuffer = fbB, rb.renderArea = {{0, 0}, {BW, BH}};
            vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdEndRenderPass(cb);
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 0);
            CHECK(vkEndCommandBuffer(cb));  // (edge_defer_copy=: the layer's passes are recorded here)
            CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
            CHECK(vkDeviceWaitIdle(dev));
            CHECK(vkBeginCommandBuffer(cb, &cbbi));
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 1);
            VkClearValue clear{};
            rb.renderPass = rp, rb.framebuffer = fbT, rb.clearValueCount = 1, rb.pClearValues = &clear;
            vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cb, 0, 1, &vbB, &off);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, nullptr);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeB);
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, push);
            VkViewport vpt{0, 0, (float)BW, (float)BH, 0, 1};
            VkRect2D sc{{0, 0}, {BW, BH}};
            vkCmdSetViewport(cb, 0, 1, &vpt);
            vkCmdSetScissor(cb, 0, 1, &sc);
            vkCmdDraw(cb, 6, 1, 0, 0);
            vkCmdEndRenderPass(cb);
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 2);
            bic.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            vkCmdCopyImageToBuffer(cb, tI, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbB, 1, &bic);
            CHECK(vkEndCommandBuffer(cb));
            CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
            CHECK(vkDeviceWaitIdle(dev));
            uint64_t t[3] = {};
            CHECK(vkGetQueryPoolResults(dev, qpool, 0, 3, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
            for (int k = 0; k < 2 && run; ++k) best[k] = std::min(best[k], (t[k + 1] - t[k]) * pp.limits.timestampPeriod / 1e6);
        }
        size_t moved = 0;
        for (size_t i = 0; i < col.size(); ++i) moved += i % 4 != 3 && col[i] != ((uint8_t*)rbQ)[i];
        if (const char* dump = getenv("OVTEST_DUMP")) {
            FILE* f = fopen(dump, "wb");
            if (!f || fwrite(rbQ, 1, col.size(), f) != col.size()) return printf("FAIL OVTEST_DUMP\n"), 1;
            fclose(f);
        }
        printf("edgebig %ux%u  GPU ms: passes %.3f, world copy %.3f; %zu values moved by the filters -> %s\n", BW, BH, best[0], best[1],
               moved, moved ? "ok" : "FAIL");
        if (!moved) return 1;
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    // spritebig: floors and walls as on a lot (3840x2160, or OVTEST_SIZE=<w>x<h>), at 2x with the game's #29/#21 and #29/#22: the
    // screen full of 128x64 floor diamonds in four textures, 90 slanted 64x200 wall pieces with a window hole over them.
    // The last run must match the first (sprite_cache=: read from copies). Colour and depth of the last run go to
    // OVTEST_DUMP; OVTEST_K=<scale>. Prints the GPU time of the floors and of the walls, the best
    // of OVTEST_RUNS (6).
    if (!strcmp(argv[4], "spritebig")) {
        if (argc < 10) return printf("FAIL spritebig needs the #29/#21/#22 shaders\n"), 1;
        DFN(vkCreateQueryPool);
        DFN(vkCmdResetQueryPool);
        DFN(vkCmdWriteTimestamp);
        DFN(vkGetQueryPoolResults);
        IFN(vkGetPhysicalDeviceProperties);
        VkPhysicalDeviceProperties pp;
        vkGetPhysicalDeviceProperties(pd, &pp);
        uint32_t BW = 3840, BH = 2160;
        if (const char* z = getenv("OVTEST_SIZE")) sscanf(z, "%ux%u", &BW, &BH);
        const float K = getenv("OVTEST_K") ? (float)atof(getenv("OVTEST_K")) : 2;
        VkShaderModule m29, m2[2];
        const int from[3] = {5, 6, 9};
        for (int k = 0; k < 3; ++k) {
            std::vector<uint32_t> c = ReadSpv(argv[from[k]]);
            smci.codeSize = c.size() * 4, smci.pCode = c.data();
            CHECK(vkCreateShaderModule(dev, &smci, nullptr, k ? &m2[k - 1] : &m29));
        }
        auto hash = [](uint32_t a, uint32_t b) { return ((a * 73856093u) ^ (b * 19349663u)) * 1274126177u >> 16; };
        // textures: 0-3 floors, 4 the wall, 5 its mask (the shade in red, 0 = no wall there)
        VkImage im[6];
        VkImageView iv[6];
        for (int t = 0; t < 6; ++t) {
            const int w = t < 4 ? 128 : 64, h = t < 4 ? 64 : 200;
            std::vector<uint8_t> px((size_t)w * h * (t == 5 ? 1 : 4));
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const uint32_t n = hash(x + t * 131, y);
                    const int top = x / 2;  // the wall's upper edge falls to the right, its lower one with it
                    const bool in = t < 4 ? abs(2 * x - w + 1) + 2 * abs(2 * y - h + 1) <= w
                                          : y >= top && y < top + 168 && !(x > 20 && x < 44 && y > top + 40 && y < top + 100);
                    if (!in) continue;
                    if (t == 5) { px[(size_t)y * w + x] = (uint8_t)(y % 24 < 16 ? 255 : 150 + n % 100); continue; }
                    uint8_t* o = &px[((size_t)y * w + x) * 4];
                    o[3] = t == 3 && x / 6 % 3 == 0 ? 128 : 255;
                    for (int c = 0; c < 3; ++c) o[c] = (uint8_t)((60 + t * 25 + c * 15 + n % 40 + ((x / 8 + y / 8) % 2) * 40) * o[3] / 255);
                }
            CHECK(makeImage(w, h, su, &im[t], &iv[t], t == 5 ? VK_FORMAT_R8_UNORM : VK_FORMAT_R8G8B8A8_UNORM));
            CHECK(upload(im[t], px, w, h));
        }
        struct V22 {
            float pos[3], wpos[3], amb[4], uv[2], z[2], l1[4], l2[4];
        };
        std::vector<V22> vb[5];
        auto rect = [&](int t, float x, float y, float w, float h, float z, float slope = 0) {  // slope: depth from left to right
            const float at[6][2] = {{0, 0}, {1, 0}, {1, 1}, {1, 1}, {0, 1}, {0, 0}};
            for (auto& q : at)
                vb[t].push_back(V22{{(x + q[0] * w) * K * 2 / BW - 1, (y + q[1] * h) * K * 2 / BH - 1, 0}, {0, 0, 0}, {.9f, .9f - q[0] * .3f, .9f, 1},
                                    {q[0], q[1]}, {z + q[0] * slope, z}, {0, 0, 0, 0}, {0, 0, 0, 0}});
        };
        const int nx = (int)(BW / K) / 128 + 2, ny = (int)(BH / K) / 32 + 2;
        for (int j = -1; j < ny; ++j)
            for (int i = -1; i < nx; ++i) rect((int)(hash(i + 9, j + 9) % 4), i * 128.0f + (j & 1) * 64, j * 32.0f, 128, 64, 0.9f - j * 1e-3f);
        for (int i = 0; i < 90; ++i) {
            const int j = i / 15;
            rect(4, (float)(i % 15 * 64 + 100), (float)(i % 15 * 32 + j * 110 - 200), 64, 200, 0.8f - j * 1e-3f, i % 2 ? 4e-4f : -4e-4f);
        }
        VkImage tI, dI;
        VkImageView tV, dV;
        CHECK(makeImage(BW, BH, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &tI, &tV));
        CHECK(makeImage(BW, BH, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &dI, &dV, VK_FORMAT_D32_SFLOAT));
        VkAttachmentDescription wa[2] = {};
        wa[0].format = VK_FORMAT_R8G8B8A8_UNORM, wa[0].samples = VK_SAMPLE_COUNT_1_BIT;
        wa[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, wa[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        wa[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, wa[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        wa[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        wa[1] = wa[0];
        wa[1].format = VK_FORMAT_D32_SFLOAT;
        VkAttachmentReference cr{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, dr{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription ws{};
        ws.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        ws.colorAttachmentCount = 1, ws.pColorAttachments = &cr, ws.pDepthStencilAttachment = &dr;
        VkSubpassDependency dep{0, VK_SUBPASS_EXTERNAL,
                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
        VkRenderPassCreateInfo wci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        wci.attachmentCount = 2, wci.pAttachments = wa, wci.subpassCount = 1, wci.pSubpasses = &ws;
        wci.dependencyCount = 1, wci.pDependencies = &dep;
        VkRenderPass rpB;
        CHECK(vkCreateRenderPass(dev, &wci, nullptr, &rpB));
        VkImageView wv[2] = {tV, dV};
        VkFramebufferCreateInfo wfi = fci;
        wfi.renderPass = rpB, wfi.attachmentCount = 2, wfi.pAttachments = wv, wfi.width = BW, wfi.height = BH;
        VkFramebuffer fbB;
        CHECK(vkCreateFramebuffer(dev, &wfi, nullptr, &fbB));
        VkDescriptorSetLayout two[2] = {dsl, dsl};
        VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 80};
        VkPipelineLayoutCreateInfo plB = plci;
        plB.setLayoutCount = 2, plB.pSetLayouts = two, plB.pushConstantRangeCount = 1, plB.pPushConstantRanges = &pcr;
        VkPipelineLayout pl2;
        CHECK(vkCreatePipelineLayout(dev, &plB, nullptr, &pl2));
        VkVertexInputBindingDescription vib{0, sizeof(V22), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription via[7] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},     {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 24}, {3, 0, VK_FORMAT_R32G32_SFLOAT, 40},
            {4, 0, VK_FORMAT_R32G32_SFLOAT, 48},       {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 56},
            {6, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 72}};
        VkPipelineVertexInputStateCreateInfo visB = vis;
        visB.pVertexBindingDescriptions = &vib, visB.vertexAttributeDescriptionCount = 7, visB.pVertexAttributeDescriptions = via;
        VkPipelineColorBlendAttachmentState at{};
        at.blendEnable = VK_TRUE, at.colorWriteMask = 0xf;
        at.srcColorBlendFactor = at.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        at.dstColorBlendFactor = at.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        VkPipelineColorBlendStateCreateInfo cbB = cbs;
        cbB.pAttachments = &at;
        VkPipelineDepthStencilStateCreateInfo dsB{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        dsB.depthTestEnable = dsB.depthWriteEnable = VK_TRUE, dsB.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineShaderStageCreateInfo stB[2] = {st[0], st[1]};
        stB[0].module = m29;
        VkGraphicsPipelineCreateInfo gpB = gpci;
        gpB.pStages = stB, gpB.pVertexInputState = &visB, gpB.pColorBlendState = &cbB, gpB.pDepthStencilState = &dsB;
        gpB.layout = pl2, gpB.renderPass = rpB;
        VkPipeline pipe[2];
        for (int k = 0; k < 2; ++k) {
            stB[1].module = m2[k];
            CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpB, nullptr, &pipe[k]));
        }
        VkDescriptorPoolSize psB{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6};
        VkDescriptorPoolCreateInfo dpB{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpB.maxSets = 6, dpB.poolSizeCount = 1, dpB.pPoolSizes = &psB;
        VkDescriptorPool poolB;
        CHECK(vkCreateDescriptorPool(dev, &dpB, nullptr, &poolB));
        VkDescriptorSet sets[6];
        VkBuffer vbB[5], rbB[2];
        void *vP, *rbQ[2];
        for (int t = 0; t < 6; ++t) {
            VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            da.descriptorPool = poolB, da.descriptorSetCount = 1, da.pSetLayouts = &dsl;
            CHECK(vkAllocateDescriptorSets(dev, &da, &sets[t]));
            VkDescriptorImageInfo di{nearest, iv[t], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = sets[t], w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w.pImageInfo = &di;
            vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
            if (t == 5) break;
            CHECK(makeBuffer(vb[t].size() * sizeof(V22), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbB[t], &vP));
            memcpy(vP, vb[t].data(), vb[t].size() * sizeof(V22));
        }
        for (int k = 0; k < 2; ++k) CHECK(makeBuffer((VkDeviceSize)BW * BH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rbB[k], &rbQ[k]));
        VkQueryPoolCreateInfo qp{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qp.queryType = VK_QUERY_TYPE_TIMESTAMP, qp.queryCount = 3;
        VkQueryPool qpool;
        CHECK(vkCreateQueryPool(dev, &qp, nullptr, &qpool));
        const float push[20] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 1, 0};
        const int runs = getenv("OVTEST_RUNS") ? atoi(getenv("OVTEST_RUNS")) : 6;
        double best[2] = {1e9, 1e9};
        std::vector<uint8_t> first[2];  // run 0's colour and depth: no copies yet
        for (int run = 0; run < runs; ++run) {
            CHECK(vkBeginCommandBuffer(cb, &cbbi));
            vkCmdResetQueryPool(cb, qpool, 0, 3);
            VkClearValue clear[2] = {};
            clear[1].depthStencil.depth = 1;
            VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rb.renderPass = rpB, rb.framebuffer = fbB, rb.renderArea = {{0, 0}, {BW, BH}}, rb.clearValueCount = 2, rb.pClearValues = clear;
            vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
            VkViewport vpt{0, 0, (float)BW, (float)BH, 0, 1};
            VkRect2D sc{{0, 0}, {BW, BH}};
            vkCmdSetViewport(cb, 0, 1, &vpt);
            vkCmdSetScissor(cb, 0, 1, &sc);
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 0);
            for (int t = 0; t < 5; ++t) {
                VkDeviceSize off = 0;
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe[t == 4]);
                vkCmdPushConstants(cb, pl2, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 80, push);
                const VkDescriptorSet both[2] = {sets[t], sets[5]};
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl2, 0, 2, both, 0, nullptr);
                vkCmdBindVertexBuffers(cb, 0, 1, &vbB[t], &off);
                vkCmdDraw(cb, (uint32_t)vb[t].size(), 1, 0, 0);
                if (t >= 3) vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, t - 2);
            }
            vkCmdEndRenderPass(cb);
            for (int k = 0; k < 2 && (!run || run == runs - 1); ++k) {
                VkBufferImageCopy bic{};
                bic.imageSubresource = {(VkImageAspectFlags)(k ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 0, 1};
                bic.imageExtent = {BW, BH, 1};
                vkCmdCopyImageToBuffer(cb, k ? dI : tI, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbB[k], 1, &bic);
            }
            CHECK(vkEndCommandBuffer(cb));
            CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
            CHECK(vkDeviceWaitIdle(dev));
            uint64_t t[3] = {};
            CHECK(vkGetQueryPoolResults(dev, qpool, 0, 3, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
            for (int k = 0; k < 2; ++k) best[k] = std::min(best[k], (t[k + 1] - t[k]) * pp.limits.timestampPeriod / 1e6);
            for (int k = 0; k < 2 && !run; ++k) first[k].assign((uint8_t*)rbQ[k], (uint8_t*)rbQ[k] + (size_t)BW * BH * 4);
        }
        size_t holes = 0;  // (inside the floor every pixel is drawn)
        for (size_t i = 0; i < (size_t)BW * BH; ++i) holes += ((uint8_t*)rbQ[0])[i * 4] == 0;
        // sprite_cache=: the last run (read from copies) against run 0 (worked out): colours within 2 levels (two
        // blended layers, each within 1), marks (alpha 252..254) alike, depth within the soft edges' 8-bit ramp
        size_t rgbD = 0, alphaD = 0, depthD = 0, marks = 0;
        for (size_t i = 0; i < (size_t)BW * BH; ++i) {
            const uint8_t *a = &first[0][i * 4], *b = (uint8_t*)rbQ[0] + i * 4;
            const bool ma = a[3] >= 252 && a[3] < 255, mb = b[3] >= 252 && b[3] < 255;
            rgbD += abs(a[0] - b[0]) > 2 || abs(a[1] - b[1]) > 2 || abs(a[2] - b[2]) > 2;
            alphaD += (ma || mb) ? a[3] != b[3] : abs(a[3] - b[3]) > 1;
            depthD += fabsf(((float*)first[1].data())[i] - ((float*)rbQ[1])[i]) > 1e-5f;
            marks += ma;
        }
        if (const char* dump = getenv("OVTEST_DUMP")) {
            FILE* f = fopen(dump, "wb");
            for (int k = 0; k < 2; ++k)
                if (!f || fwrite(rbQ[k], 4, (size_t)BW * BH, f) != (size_t)BW * BH) return printf("FAIL OVTEST_DUMP\n"), 1;
            fclose(f);
        }
        uint64_t cnt[4] = {};
        if (auto spCnt = (void (*)(uint64_t*))GetProcAddress(GetModuleHandleW(L"reticulayer.dll"), "reticulayerTestSpriteCache")) spCnt(cnt);
        const char* need = getenv("OVTEST_COPIES");  // the copies that must be there and read by every later run (0: none)
        const bool same = !rgbD && !alphaD && !depthD && marks &&
                          (!need || (cnt[1] == (uint64_t)atoi(need) && !cnt[3] && cnt[0] == cnt[1] * (runs - 1)));
        printf("spritebig: %llu draws read copies, %llu copies made, %llu could not be made; last run against the first: colour %zu, "
               "marks %zu (of %zu), depth %zu pixels differ -> %s\n", (unsigned long long)cnt[0], (unsigned long long)cnt[1], (unsigned long long)cnt[3],
               rgbD, alphaD, marks, depthD, same ? "ok" : "FAIL");
        printf("spritebig %ux%u  GPU ms: floors %.3f, walls %.3f; %zu pixels not drawn -> %s\n", BW, BH, best[0], best[1], holes,
               holes ? "FAIL" : "ok");
        if (holes || !same) return 1;
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    // Pass 21 (upscale mode, ini upscale=15): FSR 1 EASU on magnified #15 draws, colour and alpha, with the magenta
    // colour key left out of the colour. An 8x5 texture drawn across 64 pixels (8x) at three heights: the target
    // rows must match a CPU model of the patch, row 1 (unpatched) nearest filtering; once through a blend-off
    // pipeline (premultiplied variant) and once through a straight-alpha one (SRC_ALPHA: straight variant). A 64x1
    // texture (1:1) and a 128x1 one (minified) must come out exactly as the unpatched row.
    if (upscaleMode) {
        // straight-alpha pipelines (the game's P3: colour SRC_ALPHA / ONE_MINUS_SRC_ALPHA, alpha ONE / ONE_MINUS_SRC_ALPHA)
        VkPipeline pipeTargetS, pipeOtherS;
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.colorBlendOp = VK_BLEND_OP_ADD;
        cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.alphaBlendOp = VK_BLEND_OP_ADD;
        st[1].module = fsm;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeTargetS));
        st[1].module = fsmOther;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeOtherS));
        VkPipeline pipeTargetP;  // premultiplied (the game's P2)
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        st[1].module = fsm;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeTargetP));
        cba = VkPipelineColorBlendAttachmentState{};
        cba.colorWriteMask = 0xf;

        // 8x5: pseudo-random opaque colours; (2,1) clear; (5,2) and (1,3) half transparent; (4,3) a lone key texel;
        // (6..7, 3..4) a 2x2 key block (the key colour of the Magic Town background, under its river)
        const int QW = 8, QH = 5;
        std::vector<uint8_t> q(QW * QH * 4);
        auto isKey = [&](int x, int y) { return (x == 4 && y == 3) || (x >= 6 && y >= 3); };
        for (int y = 0; y < QH; ++y)
            for (int x = 0; x < QW; ++x) {
                uint8_t* t = &q[(y * QW + x) * 4];
                const int i = y * QW + x;
                int a = (x == 2 && y == 1) ? 0 : (x == 5 && y == 2) || (x == 1 && y == 3) ? 128 : 255;
                int c[3] = {(37 * i + 11) % 256, (91 * i + 53) % 256, (151 * i + 7) % 256};
                // the lone texel pure magenta, the block (252,4,252)
                if (isKey(x, y)) c[0] = x == 4 ? 255 : 252, c[1] = x == 4 ? 0 : 4, c[2] = c[0], a = 255;
                // stored premultiplied (rgb <= a); the straight pipeline reads the same bytes as straight colour
                for (int ch = 0; ch < 3; ++ch) t[ch] = (uint8_t)(isKey(x, y) ? c[ch] : (c[ch] * a + 127) / 255);
                t[3] = (uint8_t)a;
            }
        VkImage tq, t64, t128;
        VkImageView vq, v64, v128;
        const VkImageUsageFlags su2 = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        CHECK(makeImage(QW, QH, su2, &tq, &vq));
        CHECK(upload(tq, q, QW, QH));
        std::vector<uint8_t> l64(64 * 4), l128(128 * 4);
        for (int i = 0; i < 64 * 4; ++i) l64[i] = (uint8_t)((i * 73 + 19) % 256);
        for (int i = 0; i < 128 * 4; ++i) l128[i] = (uint8_t)((i * 53 + 7) % 256);
        for (int i = 3; i < 64 * 4; i += 4) l64[i] = i % 3 ? 255 : 100;
        for (int i = 3; i < 128 * 4; i += 4) l128[i] = i % 3 ? 255 : 100;
        for (int i = 0; i < 64 * 4; ++i) l64[i] = i % 4 == 3 ? l64[i] : (l64[i] < l64[i / 4 * 4 + 3] ? l64[i] : l64[i / 4 * 4 + 3]);
        for (int i = 0; i < 128 * 4; ++i) l128[i] = i % 4 == 3 ? l128[i] : (l128[i] < l128[i / 4 * 4 + 3] ? l128[i] : l128[i / 4 * 4 + 3]);
        CHECK(makeImage(64, 1, su2, &t64, &v64));
        CHECK(upload(t64, l64, 64, 1));
        CHECK(makeImage(128, 1, su2, &t128, &v128));
        CHECK(upload(t128, l128, 128, 1));
        VkBuffer rowVbU[3];
        void* rowVbUPtr[3];
        for (int row = 0; row < 3; ++row) {
            V qv[6];
            for (int k = 0; k < 6; ++k) qv[k] = V{{quad[k].pos[0], quad[k].pos[1], 0}, {1, 1, 1, 1}, {quad[k].uv[0], rowV[row]}};
            CHECK(makeBuffer(sizeof qv, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &rowVbU[row], &rowVbUPtr[row]));
            memcpy(rowVbUPtr[row], qv, sizeof qv);
        }
        CHECK(vkResetDescriptorPool(dev, pool, 0));
        CHECK(allocSet());

        // CPU model: the texel as the patch sees it (premultiplied; straight bytes are multiplied by their alpha)
        auto tex = [&](bool straight, int x, int y, int ch) {
            x = x < 0 ? 0 : x >= QW ? QW - 1 : x;
            y = y < 0 ? 0 : y >= QH ? QH - 1 : y;
            const uint8_t* t = &q[(y * QW + x) * 4];
            float a = t[3] / 255.0f;
            return ch == 3 ? a : straight ? t[ch] / 255.0f * a : t[ch] / 255.0f;
        };
        auto keyQ = [&](int x, int y) {
            x = x < 0 ? 0 : x >= QW ? QW - 1 : x;
            y = y < 0 ? 0 : y >= QH ? QH - 1 : y;
            const uint8_t* t = &q[(y * QW + x) * 4];
            return t[0] / 255.0f > 0.94f && t[1] / 255.0f < 0.06f && t[2] / 255.0f > 0.94f;
        };
        int keyPix = 0, fallbackS0 = 0, sharpPixU = 0;
        // upscale_sharp as the layer reads it: built in 1 unless the ini says defaults=0 (then 0) or sets it
        float upSharp = 0, upSoft = 0;
        int softMoved = 0;  // upscale_soft: pixels the move towards bilinear changes (> 1/255)
        bool fontAtlas = false;  // the test texture counts as a font atlas (upscale_text_atlas=): text, the plain upscale twin
        // text_redraw=copy (debug): font atlases are read through nearest copies at the scale measured per draw (1.25-8x)
        // with the game's pipeline, so every row must come out as the unpatched (nearest) row
        bool redrawCopy = false;
        {
            char ini[MAX_PATH], b[64];
            snprintf(ini, sizeof ini, "%s\\reticulayer.ini", argv[1]);
            GetPrivateProfileStringA("test", "text_redraw", "0", b, sizeof b, ini);
            redrawCopy = !_stricmp(b, "copy");
            if (redrawCopy) printf("%-15s text_redraw=copy: magnified font-atlas rows must match nearest\n", "21 redraw");
        }
        {
            char ini[MAX_PATH], b[64];
            snprintf(ini, sizeof ini, "%s\\reticulayer.ini", argv[1]);
            bool defs = GetPrivateProfileIntA("test", "defaults", 1, ini) != 0;
            GetPrivateProfileStringA("test", "upscale_sharp", defs ? "1" : "0", b, sizeof b, ini);
            upSharp = (float)atof(b);
            GetPrivateProfileStringA("test", "upscale_soft", defs ? "0.3" : "0", b, sizeof b, ini);
            upSoft = (float)atof(b);
            if (!(upSoft > 0 && upSoft <= 1)) upSoft = 0;
            // what counts as a font atlas: upscale_text_atlas=<min width> <min width:height>
            char ab[64] = {};
            GetPrivateProfileStringA("test", "upscale_text_atlas", "512 10", ab, sizeof ab, ini);
            unsigned aw = 512;
            float ar = 10.0f;
            if (sscanf_s(ab, "%u %f", &aw, &ar) != 2 || aw < 1 || ar <= 0) aw = 512, ar = 10.0f;
            fontAtlas = QW >= (int)aw && QW >= ar * QH;
            // upscale_portraits=<sharpen> <soft> <WxH>: that size takes the portrait twin (before the text rule):
            // the plain upscale with its own sharpen and soft
            char pb[256] = {};
            GetPrivateProfileStringA("test", "upscale_portraits", defs ? "0 0.4 180x135" : "", pb, sizeof pb, ini);
            float ps = 0, pf = 0;
            unsigned w = 0, h = 0;
            if (sscanf_s(pb, "%f %f %ux%u", &ps, &pf, &w, &h) == 4 && ps >= 0 && ps <= 4 && pf >= 0 && pf <= 1) {
                const bool hit = (int)w == QW && (int)h == QH;
                if (hit) {
                    upSharp = ps, upSoft = pf;
                    fontAtlas = false;
                }
                printf("%-15s upscale_portraits: the %dx%d textures %s\n", "21 portrait", QW, QH,
                       hit ? "take the portrait twin" : "have another size: the other twins");
            }
        }
        if (fontAtlas)
            printf("%-15s the %dx%d textures count as a font atlas: without a twin, the plain upscale twin\n", "21 text", QW, QH);
        // out: framebuffer value after the pipeline's blend over the cleared (0) target, both variants rgb = S * A
        auto modelPix = [&](bool straight, float u, float v, float* out, bool count) {
            auto T = [&](int x, int y, int ch) { return tex(straight, x, y, ch); };
            float px = u * QW - 0.5f, py = v * QH - 0.5f;
            int x0 = (int)floorf(px), y0 = (int)floorf(py);
            float fx = px - x0, fy = py - y0;
            const int cx[4] = {x0, x0 + 1, x0, x0 + 1}, cy[4] = {y0, y0, y0 + 1, y0 + 1};
            const float bw[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
            float acc[4] = {}, aMin = 1, aMax = 0, mn[3] = {1e4f, 1e4f, 1e4f}, mx[3] = {-1e4f, -1e4f, -1e4f};
            bool anyKey = false;
            for (int k = 0; k < 4; ++k) {
                float a = T(cx[k], cy[k], 3);
                aMin = fminf(aMin, a);
                aMax = fmaxf(aMax, a);
                anyKey |= keyQ(cx[k], cy[k]);
                bool kept = a > 0 && !keyQ(cx[k], cy[k]);
                if (!kept) continue;
                for (int ch = 0; ch < 4; ++ch) acc[ch] += bw[k] * T(cx[k], cy[k], ch);
                for (int ch = 0; ch < 3; ++ch) {
                    float s = T(cx[k], cy[k], ch) / a;
                    mn[ch] = fminf(mn[ch], s);
                    mx[ch] = fmaxf(mx[ch], s);
                }
            }
            float sum = acc[3];
            if (!(sum > 0)) {
                // the game's own (nearest) sample, through the pipeline's blend
                int nx = (int)floorf(u * QW), ny = (int)floorf(v * QH);
                for (int ch = 0; ch < 3; ++ch) out[ch] = tex(straight, nx, ny, ch);
                out[3] = tex(straight, nx, ny, 3);
                fallbackS0 += count;
                return;
            }
            keyPix += count && anyKey;
            static const int TX[12] = {0, 1, -1, 0, 1, 2, -1, 0, 1, 2, 0, 1};
            static const int TY[12] = {-1, -1, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2};
            float tc[12][4], sl[12], L[12], sumS[3] = {}, cnt = 0;
            for (int n = 0; n < 12; ++n) {
                for (int ch = 0; ch < 4; ++ch) tc[n][ch] = T(x0 + TX[n], y0 + TY[n], ch);
                sl[n] = tc[n][3] > 0 && !keyQ(x0 + TX[n], y0 + TY[n]) ? 1.0f : 0.0f;
                float ia = sl[n] / fmaxf(tc[n][3], 1e-6f), s[3];
                for (int ch = 0; ch < 3; ++ch) s[ch] = tc[n][ch] * ia;
                for (int ch = 0; ch < 3; ++ch) sumS[ch] += s[ch];
                cnt += sl[n];
                L[n] = s[2] * 0.5f + (s[0] * 0.5f + s[1]);
            }
            auto Lat = [&](int i, int j) {
                for (int n = 0; n < 12; ++n)
                    if (TX[n] == i && TY[n] == j) return L[n];
                return 0.0f;
            };
            float dX = 0, dY = 0, len = 0;
            auto setF = [&](float w, float lA, float lB, float lC, float lD, float lE) {
                for (int axis = 0; axis < 2; ++axis) {
                    float lo = axis ? lA : lB, hi = axis ? lE : lD;
                    float m = fmaxf(fabsf(hi - lC), fabsf(lC - lo));
                    float rc = 1.0f / fmaxf(m, 1.0f / 32768.0f), d = hi - lo;
                    (axis ? dY : dX) += d * w;
                    float l = fminf(fabsf(d) * rc, 1.0f);
                    len += l * l * w;
                }
            };
            setF((1 - fx) * (1 - fy), Lat(0, -1), Lat(-1, 0), Lat(0, 0), Lat(1, 0), Lat(0, 1));
            setF(fx * (1 - fy), Lat(1, -1), Lat(0, 0), Lat(1, 0), Lat(2, 0), Lat(1, 1));
            setF((1 - fx) * fy, Lat(0, 0), Lat(-1, 1), Lat(0, 1), Lat(1, 1), Lat(0, 2));
            setF(fx * fy, Lat(1, 0), Lat(0, 1), Lat(1, 1), Lat(2, 1), Lat(1, 2));
            float dirR = dX * dX + dY * dY;
            bool zro = dirR < 1.0f / 32768.0f;
            float rs = zro ? 1.0f : 1.0f / sqrtf(fmaxf(dirR, 1.0f / 32768.0f));
            float nx = (zro ? 1.0f : dX) * rs, ny = dY * rs;
            float len2 = (len * 0.5f) * (len * 0.5f);
            float stretch = (nx * nx + ny * ny) / fmaxf(fabsf(nx), fabsf(ny));
            float lx = 1 + (stretch - 1) * len2, ly = 1 - 0.5f * len2;
            float lob = 0.5f + ((1.0f / 4.0f - 0.04f) - 0.5f) * len2, clp = 1.0f / lob;
            float accF[4] = {}, accA = 0, wS = 0;
            for (int n = 0; n < 12; ++n) {
                float ox = TX[n] - fx, oy = TY[n] - fy;
                float vx = (ox * nx + oy * ny) * lx, vy = (oy * nx - ox * ny) * ly;
                float d2 = fminf(vx * vx + vy * vy, clp);
                float wB = 2.0f / 5.0f * d2 - 1, wA = lob * d2 - 1;
                float w = (25.0f / 16.0f * wB * wB - (25.0f / 16.0f - 1)) * (wA * wA);
                for (int ch = 0; ch < 4; ++ch) accF[ch] += w * sl[n] * tc[n][ch];
                accA += w * tc[n][3];
                wS += w;
            }
            float S[3];
            for (int ch = 0; ch < 3; ++ch) S[ch] = acc[ch] / fmaxf(sum, 1e-6f);
            if (accF[3] > 0.25f * sum)
                for (int ch = 0; ch < 3; ++ch) S[ch] = fminf(fmaxf(accF[ch] / fmaxf(accF[3], 1e-6f), mn[ch]), mx[ch]);
            if (upSharp > 0) {
                // upscale_sharp: d = sharp * (S - mean of the kept taps), one factor for all channels, inside [mn, mx]
                float ic = 1.0f / fmaxf(cnt, 1e-6f), d[3], t = 1.0f;
                for (int ch = 0; ch < 3; ++ch) {
                    d[ch] = upSharp * (S[ch] - sumS[ch] * ic);
                    float room = d[ch] > 0 ? mx[ch] - S[ch] : d[ch] < 0 ? S[ch] - mn[ch] : 0.5f * (mx[ch] - mn[ch]);
                    t = fminf(t, room / fmaxf(fabsf(d[ch]), 1e-6f));
                }
                t = fmaxf(t, 0.0f);
                for (int ch = 0; ch < 3; ++ch) {
                    sharpPixU += count && ch == 0 && fabsf(t * d[ch]) * 255 > 3;
                    S[ch] += t * d[ch];
                }
            }
            float A = fminf(fmaxf(accA / fmaxf(wS, 1e-6f), aMin), aMax);
            if (upSoft > 0) {
                // upscale_soft: upSoft of the way to bilinear, premultiplied (colour of the kept corners at the alpha
                // of all four)
                float aB = 0, moved = 0;
                for (int k = 0; k < 4; ++k) aB += bw[k] * T(cx[k], cy[k], 3);
                float nA = A + (aB - A) * upSoft, P[3];
                for (int ch = 0; ch < 3; ++ch) {
                    float p = S[ch] * A, q = acc[ch] / fmaxf(sum, 1e-6f) * aB;
                    P[ch] = p + (q - p) * upSoft;
                    moved = fmaxf(moved, fabsf(P[ch] - p));
                }
                moved = fmaxf(moved, fabsf(nA - A));
                A = nA;
                for (int ch = 0; ch < 3; ++ch) S[ch] = P[ch] / fmaxf(A, 1e-6f);
                softMoved += count && moved * 255 > 1;
            }
            for (int ch = 0; ch < 3; ++ch) out[ch] = S[ch] * A;
            out[3] = A;
        };
        auto checkMag = [&](bool straight) {
            const char* name = straight ? "21 up straight" : "21 up premult";
            int smoothPix = 0;  // target pixels the model puts away from nearest: the filter must be visible
            for (uint32_t row = 0; row < H; ++row) {
                bool ok = true;
                std::string pat;
                for (uint32_t x = 0; x < W; ++x) {
                    float u = (x + 0.5f) / W, m[4];
                    if (row == 1 || redrawCopy) {  // unpatched (or the copy twin): nearest, through the blend
                        int nx = (int)floorf(u * QW), ny = (int)floorf(rowV[row] * QH);
                        for (int ch = 0; ch < 4; ++ch) m[ch] = tex(straight, nx, ny, ch);
                    } else {
                        modelPix(straight, u, rowV[row], m, true);
                        int nx = (int)floorf(u * QW), ny = (int)floorf(rowV[row] * QH);
                        for (int ch = 0; ch < 3; ++ch) smoothPix += ch == 0 && fabsf(m[ch] - tex(straight, nx, ny, ch)) * 255 > 8;
                    }
                    const uint8_t* g = &img[(row * W + x) * 4];
                    bool pixOk = true;
                    for (int ch = 0; ch < 4; ++ch) pixOk &= abs(g[ch] - (int)lroundf(fminf(fmaxf(m[ch], 0.0f), 1.0f) * 255)) <= 2;
                    ok &= pixOk;
                    pat += !pixOk ? 'X' : g[3] == 0 ? '.' : g[3] < 255 ? '+' : '#';
                }
                failures += !ok;
                printf("%-15s v=%.3f %s %s -> %s\n", name, rowV[row], row == 1 ? "unpatched" : "upscale  ", pat.c_str(),
                       ok ? "ok" : "FAIL");
            }
            const bool ok = redrawCopy ? smoothPix == 0 : smoothPix > 40;
            failures += !ok;
            printf("%-15s %d target pixels away from nearest -> %s\n", straight ? "21 used strai." : "21 used premult", smoothPix, ok ? "ok" : "FAIL");
        };
        // text_redraw=copy with the scale measured per draw: a twin is made at the first magnified draw (at the start of
        // the next command buffer), so one warm-up render first; then the 8x5 atlas drawn at 1x, 2x, 3x and 2.5x (the
        // position matrix narrows the quad to 8 * scale pixels, centred): from 1.25x the draw reads the twin at that scale,
        // whole or fractional (counted in the summary, test.bat); the target rows must be exactly the nearest texels
        // either way (the copy twin, 20x13 at 2.5x: one twin texel per pixel; at 1x the upscale gate keeps nearest)
        if (redrawCopy) {
            cur = Draw{pipeTarget, pipeOther, pl, &set, 1, vbuf, VK_SHADER_STAGE_VERTEX_BIT, 64, identity, rowVbU};
            writeSet(vq);
            CHECK(render(img));
            static const float scales[4] = {1, 2, 3, 2.5f};
            for (float sc : scales) {
                float mat[16];
                memcpy(mat, identity, sizeof mat);
                mat[0] = sc * QW / W;
                cur.push = mat;
                if (sc == 2) {  // the 2x twin's upload recorded, then the recording begun again unsubmitted: made again
                    CHECK(render(img));
                    CHECK(vkBeginCommandBuffer(cb, &cbbi));
                    CHECK(vkEndCommandBuffer(cb));
                }
                for (int rep = 0; rep < 2; ++rep) CHECK(render(img));
                cur.push = identity;
                const float x0 = W / 2.0f - QW * sc / 2;
                int bad = 0;
                for (uint32_t row = 0; row < H; row += 2)
                    for (uint32_t x = 0; x < W; ++x) {
                        const float px = x + 0.5f - x0;
                        const int tx = (int)floorf(px / sc), ty = (int)floorf(rowV[row] * QH);
                        for (int ch = 0; ch < 4; ++ch) {
                            const int want = px < 0 || tx >= QW ? 0 : q[(ty * QW + tx) * 4 + ch];
                            bad += abs(img[(row * W + x) * 4 + ch] - want) > 1;
                        }
                    }
                failures += bad != 0;
                printf("%-15s %gx: target rows exactly the nearest texels (%d channels off) -> %s\n", "21 redraw scale", sc, bad,
                       bad ? "FAIL" : "ok");
            }
        }
        for (const char* name : {"picture.bin", "picture.bin2", "picture.bin5"})
            if (pictureCheck(name, "21 picture", pipeTarget, pipeOther, pl, vbuf, rowVbU, 1, 1, rowVbUPtr)) return 1;
        // picture.bin4: only parts of it are redrawn (Create-a-Sim's bars, 800x600 at 3x; the target shows it around texel
        // 232, 64 pixels wide): row 0 through the tops of the bars, row 2 above them. The drawing where it is opaque, else
        // the picture itself (one flat colour there)
        char bin4[MAX_PATH];
        snprintf(bin4, sizeof bin4, "%s\\picture.bin4", argv[1]);
        FILE* f4 = nullptr;
        if (!fopen_s(&f4, bin4, "rb") && f4) {
            uint32_t wh[2] = {};
            bool ok = fread(wh, 4, 2, f4) == 2 && wh[0] == 800 && wh[1] == 600;
            std::vector<uint8_t> up(800 * 600 * 4), big(up.size() * 9);
            ok = ok && fread(up.data(), 1, up.size(), f4) == up.size() && fread(big.data(), 1, big.size(), f4) == big.size();
            fclose(f4);
            for (auto* v : {&up, &big})
                for (size_t i = 0; i < v->size(); i += 4) std::swap((*v)[i], (*v)[i + 2]);
            VkImage ip;
            VkImageView vp;
            CHECK(makeImage(800, 600, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &ip, &vp));
            CHECK(upload(ip, up, 800, 600));
            const int ys[3] = {131 * 3 + 1, 131 * 3 + 1, 126 * 3 + 1};  // of the drawing
            for (int row = 0; row < 3; ++row)
                for (int k = 0; k < 6; ++k) ((V*)rowVbUPtr[row])[k].uv[1] = (ys[row] + 0.5f) / 1800;
            float mat[16];
            memcpy(mat, identity, sizeof mat);
            mat[0] = 2400.0f / W, mat[12] = (400 - 232) * 3 * 2.0f / W;
            cur = Draw{pipeTargetP, pipeOther, pl, &set, 1, vbuf, VK_SHADER_STAGE_VERTEX_BIT, 64, mat, rowVbU};
            writeSet(vp);
            for (int rep = 0; rep < 3; ++rep) CHECK(render(img));
            for (int row = 0; row < 3; ++row)
                for (int k = 0; k < 6; ++k) ((V*)rowVbUPtr[row])[k].uv[1] = rowV[row];
            cur.push = identity;
            int bad = 0, drawn = 0, bare = 0;
            for (uint32_t row = 0; row < H; row += 2)
                for (uint32_t x = 0; x < W; ++x) {
                    const int tx = 232 * 3 - (int)W / 2 + (int)x;
                    const uint8_t* q = &big[((size_t)ys[row] * 2400 + tx) * 4];
                    q[3] ? ++drawn : ++bare;
                    if (!q[3]) q = &up[((size_t)(ys[row] / 3) * 800 + tx / 3) * 4];
                    for (int ch = 0; ch < 4; ++ch) bad += abs(img[(row * W + x) * 4 + ch] - q[ch]) > 1;
                }
            ok = ok && !bad && drawn > 40 && bare > 64;
            failures += !ok;
            printf("%-15s 800x600 at 3x: %d pixels of the parts, %d of the filtered picture (%d channels off) -> %s\n", "21 parts", drawn, bare, bad,
                   ok ? "ok" : "FAIL");
        }
        for (int s = 0; s < 2; ++s) {
            const bool straight = s == 1;
            const VkPipeline tgt = straight ? pipeTargetS : pipeTarget, oth = straight ? pipeOtherS : pipeOther;
            keyPix = fallbackS0 = sharpPixU = softMoved = 0;
            cur = Draw{tgt, oth, pl, &set, 1, vbuf, VK_SHADER_STAGE_VERTEX_BIT, 64, identity, rowVbU};
            writeSet(vq);
            CHECK(render(img));
            checkMag(straight);
            if (!redrawCopy) {  // the filter's own checks (the copy twin has none of it)
            if (upSharp > 0) {
                bool ok = sharpPixU > 4;
                failures += !ok;
                printf("%-15s upscale_sharp %g: %d pixels sharpened (> 4) -> %s\n", straight ? "21 sharp strai." : "21 sharp premul",
                       upSharp, sharpPixU, ok ? "ok" : "FAIL");
            }
            if (upSoft > 0) {
                bool ok = softMoved > 4;
                failures += !ok;
                printf("%-15s upscale_soft %g: %d pixels moved towards bilinear (> 4) -> %s\n", straight ? "21 soft strai." : "21 soft premul",
                       upSoft, softMoved, ok ? "ok" : "FAIL");
            }
            {
                bool ok = keyPix > 4 && fallbackS0 > 0;
                failures += !ok;
                printf("%-15s %d pixels next to a key texel, %d with no colour (the game's sample) -> %s\n",
                       straight ? "21 key straight" : "21 key premult", keyPix, fallbackS0, ok ? "ok" : "FAIL");
            }
            }
            // 1:1 and minified: exactly the unpatched row
            for (int k = 0; k < 2; ++k) {
                writeSet(k ? v128 : v64);
                CHECK(render(img));
                bool ok = true;
                for (uint32_t row = 0; row < H; row += 2)
                    for (uint32_t i = 0; i < W * 4; ++i) ok &= img[row * W * 4 + i] == img[W * 4 + i];
                failures += !ok;
                printf("%-15s %s %s: target rows identical to the unpatched row -> %s\n", "21 up gate",
                       straight ? "straight" : "premult ", k ? "128x1 (minified)" : "64x1 (1:1)     ", ok ? "ok" : "FAIL");
            }
        }

        // a font atlas without a twin: an anti-aliased glyph, light ink on an opaque dark blue panel (coverage steps
        // between the two colours), with one red texel, must come out as the plain upscale twin's model; with
        // text_redraw=copy the new image must get its copy twin at upload and come out nearest
        if (fontAtlas) {
            static const float cov[5][8] = {{0, 0, 1, 1, 0, 0, 1, 0},
                                            {0, 0.5f, 1, 0.75f, 0, 0.25f, 1, 0},
                                            {0, 1, 0.25f, 1, 0, 0, 1, 0.5f},
                                            {0, 1, 0, 0.5f, 1, 1, 0.75f, 0},
                                            {0, 0.75f, 0, 0, 1, 0.25f, 0, 0}};
            static const float bg[3] = {20, 20, 110}, ink[3] = {200, 205, 210};
            std::vector<uint8_t> gl(QW * QH * 4);
            for (int y = 0; y < QH; ++y)
                for (int x = 0; x < QW; ++x) {
                    uint8_t* tx = &gl[(y * QW + x) * 4];
                    for (int ch = 0; ch < 3; ++ch) tx[ch] = (uint8_t)lroundf(bg[ch] + cov[y][x] * (ink[ch] - bg[ch]));
                    if (x == 7 && y == 4) tx[0] = 200, tx[1] = 30, tx[2] = 30;
                    tx[3] = 255;
                }
            VkImage tg;
            VkImageView vg;
            CHECK(makeImage(QW, QH, su2, &tg, &vg));
            // (the game may upload an atlas anew every frame, in a command buffer submitted along with the draw's)
            if (redrawCopy) CHECK(vkAllocateCommandBuffers(dev, &cbai, &upFirst));
            CHECK(upload(tg, gl, QW, QH));
            std::swap(q, gl);  // the model reads q
            for (int s = 0; s < 2; ++s) {
                const bool straight = s == 1;
                const VkPipeline tgt = straight ? pipeTargetS : pipeTarget, oth = straight ? pipeOtherS : pipeOther;
                cur = Draw{tgt, oth, pl, &set, 1, vbuf, VK_SHADER_STAGE_VERTEX_BIT, 64, identity, rowVbU};
                writeSet(vg);
                CHECK(render(img));
                checkMag(straight);  // the rows against the plain upscale model (text_redraw=copy: nearest, through its twin)
                printf("%-15s glyph: %s, rows checked against the model above\n", straight ? "21 text strai." : "21 text premult",
                       redrawCopy ? "a new font atlas read through its copy twin (made at upload)"
                                  : "font atlas without a twin, plain upscale twin");
            }
            std::swap(q, gl);
        }
        vkDestroyDevice(dev, nullptr);
        vkDestroyInstance(inst, nullptr);
        printf(failures ? "FAILED (%d rows)\n" : "PASS\n", failures);
        return failures ? 1 : 0;
    }

    cur = Draw{pipeTarget, pipeOther, pl, &set, 1, vbuf, VK_SHADER_STAGE_VERTEX_BIT, 64, identity};
    CHECK(allocSet());
    writeSet(viewA);
    CHECK(render(img));
    check("1 first write", img, true);
    writeSet(viewB);  // rewrite the same set: the shadow must follow
    CHECK(render(img));
    check("2 rewritten", img, false);
    CHECK(vkResetDescriptorPool(dev, pool, 0));  // the set handle is typically reused
    CHECK(allocSet());
    writeSet(viewA);
    CHECK(render(img));
    check("3 pool reset", img, true);

    // Pass 4: a sprite edge (black|white|clear|clear). Nearest rows: R 0/255/0/0, A 255 for x < 32 and 0 after.
    // Smooth rows: same A per pixel, R ramps inside the sprite and stays 255 next to the transparent texels.
    writeSet(viewC);
    CHECK(render(img));
    for (uint32_t row = 0; row < H; ++row) {
        bool smoothRow = smoothMode && row != 1;
        bool ok = true;
        std::set<int> inside;
        for (uint32_t x = 0; x < W; ++x) {
            int r = img[(row * W + x) * 4], a = img[(row * W + x) * 4 + 3];
            int nearA = x < 32 ? 255 : 0, nearR = (x >= 16 && x < 32) ? 255 : 0;
            if (x < 32) inside.insert(r);
            if (!smoothMode) ok &= r == nearR && a == nearA;
            if (smoothMode && row == 1) ok &= r == nearR && a == nearA;
            if (smoothRow && softMode && x == 32) {
                ok &= a > 0 && a < 255 && r >= a - 1 && r <= a + a / 16 + 2;  // soft edge pixel: premultiplied white
            } else if (smoothRow && alpha15) {
                ok &= nearA ? a > 0 : a == 0;              // coverage unchanged, alpha filtered (fsr_alpha)
                if (x >= 24 && x < 32) ok &= r >= a - 1;  // premultiplied white: no darkening
                if (x < 8) ok &= r == 0;
            } else if (smoothRow) {
                ok &= a == nearA;                      // coverage unchanged
                if (x >= 24 && x < 32) ok &= r == 255;  // no darkening at the edge
                if (x < 8) ok &= r == 0;
            }
        }
        if (smoothRow) ok &= inside.size() > 2;
        std::string s;
        for (uint32_t x = 4; x < 40; x += 4)
            s += std::to_string(img[(row * W + x) * 4]) + "/" + std::to_string(img[(row * W + x) * 4 + 3]) + " ";
        failures += !ok;
        printf("%-14s row %u (%s): R/A x=4..36: %s-> %s\n", "4 sprite edge", row,
               row == 1 ? "other shader " : "target shader", s.c_str(), ok ? "ok" : "FAIL");
    }

    // Passes 12 and 13: 2D outline tests with #15 (kept where alpha > 0), drawn once with the target
    // pipeline (outline in outline mode, nearest coverage otherwise) and once with the unpatched copy.
    // 12: a corner with three different alphas: newly covered pixels take R's alpha, rgb never above alpha.
    // 13: a 2:1 staircase and its complement: every pixel drawn by exactly one of the two (no gaps, no
    //     overlap).
    {
        VkBuffer rowVb15[3];
        for (int row = 0; row < 3; ++row) {
            V q[6];
            for (int k = 0; k < 6; ++k) q[k] = V{{quad[k].pos[0], quad[k].pos[1], 0}, {1, 1, 1, 1}, {quad[k].uv[0], rowV[row]}};
            void* ptr;
            CHECK(makeBuffer(sizeof q, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &rowVb15[row], &ptr));
            memcpy(ptr, q, sizeof q);
        }
        const VkPipeline both[2] = {pipeTarget, pipeOther};
        for (int k = 0; k < 2; ++k) {
            bool ol = outlineMode && k == 0, sf = softMode && k == 0;
            const char* tag = k == 0 ? "target" : "unpatched";
            cur = Draw{both[k], both[k], pl, &set, 1, vbuf, VK_SHADER_STAGE_VERTEX_BIT, 64, identity, rowVb15};
            writeSet(viewP);
            CHECK(render(img));
            check2D(k == 0 ? "12 corner tgt" : "12 corner unp", tP, ol, false, sf);
            writeSet(viewA4);
            CHECK(render(img));
            std::vector<uint8_t> imgA = img;
            check2D(k == 0 ? "13 stair tgt" : "13 stair unp", tA4, ol, true, sf);
            writeSet(viewB4);
            CHECK(render(img));
            check2D(k == 0 ? "13 compl tgt" : "13 compl unp", tB4, ol, true, sf);
            for (uint32_t row = 0; row < H; ++row) {
                bool ok = true;
                for (uint32_t x = 0; x < W; ++x) {
                    // soft: count fully opaque pixels (edge ramps may overlap the other tile)
                    int aA = imgA[(row * W + x) * 4 + 3], aB = img[(row * W + x) * 4 + 3];
                    bool dA = sf ? aA == 255 : aA != 0, dB = sf ? aB == 255 : aB != 0;
                    bool drawn;
                    int ea;
                    float cov;
                    model(tA4, (x + 0.5f) / W, rowV[row], ol, &drawn, &ea, &cov);
                    if (ol && fabsf(cov - 0.5f) < 1e-3f) continue;
                    ok &= dA != dB;
                }
                failures += !ok;
                printf(sf ? "%-15s v=%.3f %s: every pixel opaque in exactly one tile -> %s\n" : "%-15s v=%.3f %s: every pixel drawn by exactly one tile -> %s\n", "13 no gaps", rowV[row], tag,
                       ok ? "ok" : "FAIL");
            }
        }
        // Pass 18: the colour of the outline patch, per pixel against a CPU model of the exact rule (#15: kept
        // where alpha > 0). Bilinear: sum of the kept 2x2 corners weighted by alpha. FSR (fsr mode): EASU over 12
        // taps, each channel limited to the range of the kept corners, bilinear where the EASU alpha sum is <= a
        // quarter of the bilinear one. Times R's alpha. Outline modes without soft edges only.
        if (outlineMode && !softMode) {
            const int QW = 6, QH = 5;
            auto texel = [&](int x, int y, int ch) {
                x = x < 0 ? 0 : x >= QW ? QW - 1 : x;
                y = y < 0 ? 0 : y >= QH ? QH - 1 : y;
                return texQData[(y * QW + x) * 4 + ch] / 255.0f;
            };
            cur = Draw{pipeTarget, pipeOther, pl, &set, 1, vbuf, VK_SHADER_STAGE_VERTEX_BIT, 64, identity, rowVb15};
            writeSet(viewQ);
            CHECK(render(img));
            int easuPix = 0, fallbackPix = 0, differ = 0, edgePix = 0, incoherent = 0, alphaMoved = 0, sharpPix = 0;
            for (uint32_t row = 0; row < H; ++row) {
                if (row == 1) continue;  // the unpatched copy
                bool ok = true;
                std::string pat;
                for (uint32_t x = 0; x < W; ++x) {
                    float px = (x + 0.5f) / W * QW - 0.5f, py = rowV[row] * QH - 0.5f;
                    int x0 = (int)floorf(px), y0 = (int)floorf(py);
                    float fx = px - x0, fy = py - y0;
                    const int cx[4] = {x0, x0 + 1, x0, x0 + 1}, cy[4] = {y0, y0, y0 + 1, y0 + 1};
                    const float bw[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
                    float acc[4] = {}, cov = 0, bs = -0.5f, ra = 0, mn[3] = {1e4f, 1e4f, 1e4f}, mx[3] = {-1e4f, -1e4f, -1e4f};
                    for (int k = 0; k < 4; ++k) {
                        float a = texel(cx[k], cy[k], 3);
                        bool kept = a > 0;
                        float w = kept ? bw[k] : 0;
                        cov += w;
                        for (int ch = 0; ch < 4; ++ch) acc[ch] += w * texel(cx[k], cy[k], ch);
                        float score = kept ? w : -1;
                        if (score >= bs) {
                            bs = score;
                            ra = a;
                        }
                        if (kept)
                            for (int ch = 0; ch < 3; ++ch) {
                                float s = texel(cx[k], cy[k], ch) / a;
                                mn[ch] = s < mn[ch] ? s : mn[ch];
                                mx[ch] = s > mx[ch] ? s : mx[ch];
                            }
                    }
                    float sum = acc[3], den = sum > 1e-6f ? sum : 1e-6f, S[3], aOut = -1;
                    if (cornerA15) aOut = acc[3] / (cov > 1e-6f ? cov : 1e-6f);  // corner_alpha: kept corners, bilinear
                    for (int ch = 0; ch < 3; ++ch) S[ch] = acc[ch] / den;
                    float B[3] = {S[0], S[1], S[2]};
                    if (fsrMode) {
                        // FSR 1 EASU over the 12 taps (b c / e f g h / i j k l / n o), straight colour of kept taps
                        static const int TX[12] = {0, 1, -1, 0, 1, 2, -1, 0, 1, 2, 0, 1};
                        static const int TY[12] = {-1, -1, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2};
                        float tc[12][4], sl[12], L[12];
                        for (int n = 0; n < 12; ++n) {
                            for (int ch = 0; ch < 4; ++ch) tc[n][ch] = texel(x0 + TX[n], y0 + TY[n], ch);
                            sl[n] = tc[n][3] > 0 ? 1.0f : 0.0f;
                            float ia = sl[n] / (tc[n][3] > 1e-6f ? tc[n][3] : 1e-6f), s[3];
                            for (int ch = 0; ch < 3; ++ch) s[ch] = tc[n][ch] * ia;
                            L[n] = s[2] * 0.5f + (s[0] * 0.5f + s[1]);
                        }
                        auto Lat = [&](int i, int j) {
                            for (int n = 0; n < 12; ++n)
                                if (TX[n] == i && TY[n] == j) return L[n];
                            return 0.0f;
                        };
                        float dX = 0, dY = 0, len = 0, magSum = 0;
                        auto setF = [&](float w, float lA, float lB, float lC, float lD, float lE) {
                            float dA[2];
                            for (int axis = 0; axis < 2; ++axis) {
                                float lo = axis ? lA : lB, hi = axis ? lE : lD;
                                float m = fmaxf(fabsf(hi - lC), fabsf(lC - lo));
                                float rc = 1.0f / fmaxf(m, 1.0f / 32768.0f), d = hi - lo;
                                dA[axis] = d;
                                (axis ? dY : dX) += d * w;
                                float l = fminf(fabsf(d) * rc, 1.0f);
                                len += l * l * w;
                            }
                            magSum += sqrtf(dA[0] * dA[0] + dA[1] * dA[1]) * w;
                        };
                        setF((1 - fx) * (1 - fy), Lat(0, -1), Lat(-1, 0), Lat(0, 0), Lat(1, 0), Lat(0, 1));
                        setF(fx * (1 - fy), Lat(1, -1), Lat(0, 0), Lat(1, 0), Lat(2, 0), Lat(1, 1));
                        setF((1 - fx) * fy, Lat(0, 0), Lat(-1, 1), Lat(0, 1), Lat(1, 1), Lat(0, 2));
                        setF(fx * fy, Lat(1, 0), Lat(0, 1), Lat(1, 1), Lat(2, 1), Lat(1, 2));
                        float dirR = dX * dX + dY * dY;
                        bool zro = dirR < 1.0f / 32768.0f;
                        float rs = zro ? 1.0f : 1.0f / sqrtf(fmaxf(dirR, 1.0f / 32768.0f));
                        float nx = (zro ? 1.0f : dX) * rs, ny = dY * rs;
                        float len2 = (len * 0.5f) * (len * 0.5f);
                        if (coh15) {
                            float coh = fminf(dirR / fmaxf(magSum * magSum, 1.0f / 32768.0f), 1.0f);
                            if (coh < 0.9f && len2 > 0.05f) ++incoherent;
                            len2 *= coh;
                        }
                        if (len2 > 0.1f) ++edgePix;
                        float stretch = (nx * nx + ny * ny) / fmaxf(fabsf(nx), fabsf(ny));
                        float lx = 1 + (stretch - 1) * len2, ly = 1 - 0.5f * len2;
                        float lob = 0.5f + ((1.0f / 4.0f - 0.04f) - 0.5f) * len2, clp = 1.0f / lob;
                        float accF[4] = {}, accA = 0, wSum = 0;
                        for (int n = 0; n < 12; ++n) {
                            float ox = TX[n] - fx, oy = TY[n] - fy;
                            float vx = (ox * nx + oy * ny) * lx, vy = (oy * nx - ox * ny) * ly;
                            float d2 = fminf(vx * vx + vy * vy, clp);
                            float wB = 2.0f / 5.0f * d2 - 1, wA = lob * d2 - 1;
                            float w = (25.0f / 16.0f * wB * wB - (25.0f / 16.0f - 1)) * (wA * wA) * sl[n];
                            for (int ch = 0; ch < 4; ++ch) accF[ch] += w * tc[n][ch];
                            float wAll = (25.0f / 16.0f * wB * wB - (25.0f / 16.0f - 1)) * (wA * wA);  // fsr_alpha: all taps
                            accA += wAll * tc[n][3];
                            wSum += wAll;
                        }
                        if (alpha15) {
                            // fsr_alpha: EASU alpha over all taps, inside the range of the 2x2 corners' alpha
                            float aMin = 1, aMax = 0;
                            for (int k = 0; k < 4; ++k) {
                                float a = texel(cx[k], cy[k], 3);
                                aMin = fminf(aMin, a);
                                aMax = fmaxf(aMax, a);
                            }
                            float aE = accA / fmaxf(wSum, 1e-6f);
                            aOut = aE < aMin ? aMin : aE > aMax ? aMax : aE;
                        }
                        if (accF[3] > 0.25f * sum) {
                            ++easuPix;
                            float denF = accF[3] > 1e-6f ? accF[3] : 1e-6f;
                            for (int ch = 0; ch < 3; ++ch) {
                                float s = accF[ch] / denF;
                                S[ch] = s < mn[ch] ? mn[ch] : s > mx[ch] ? mx[ch] : s;
                            }
                        } else {
                            ++fallbackPix;
                        }
                        if (spSharp > 0) {
                            // sprite_sharp: d = sharp * (S - mean straight colour of the kept taps), one factor for
                            // all channels, inside the kept corners' range (as upscale_sharp)
                            float mean[3] = {}, cnt = 0, d[3], t = 1.0f;
                            for (int n = 0; n < 12; ++n)
                                if (sl[n] > 0) {
                                    cnt += 1;
                                    for (int ch = 0; ch < 3; ++ch) mean[ch] += tc[n][ch] / tc[n][3];
                                }
                            for (int ch = 0; ch < 3; ++ch) {
                                d[ch] = spSharp * (S[ch] - mean[ch] / fmaxf(cnt, 1e-6f));
                                float room = d[ch] > 0 ? mx[ch] - S[ch] : d[ch] < 0 ? S[ch] - mn[ch] : 0.5f * (mx[ch] - mn[ch]);
                                t = fminf(t, room / fmaxf(fabsf(d[ch]), 1e-6f));
                            }
                            t = fmaxf(t, 0.0f);
                            sharpPix += fabsf(t * d[0]) * 255 > 3;
                            for (int ch = 0; ch < 3; ++ch) S[ch] += t * d[ch];
                        }
                    }
                    const uint8_t* g = &img[(row * W + x) * 4];
                    bool drawn = cov >= 0.5f;
                    if (fabsf(cov - 0.5f) < 1e-3f) {
                        pat += '?';
                        continue;
                    }
                    bool pixOk = true;
                    if (drawn) {
                        const float aW = aOut >= 0 ? aOut : ra;
                        if (aOut >= 0 && fabsf(aOut - ra) * 255 > 3) ++alphaMoved;
                        for (int ch = 0; ch < 3; ++ch) {
                            int want = (int)lroundf(S[ch] * aW * 255), bil = (int)lroundf(B[ch] * aW * 255);
                            pixOk &= abs(g[ch] - want) <= 2;
                            if (abs(want - bil) > 3) ++differ;
                        }
                        pixOk &= abs(g[3] - (int)lroundf(aW * 255)) <= 1;
                    } else {
                        pixOk = g[3] == 0;
                    }
                    ok &= pixOk;
                    pat += !drawn ? '.' : pixOk ? '#' : 'X';
                }
                failures += !ok;
                printf("%-15s v=%.3f %s %s -> %s\n", "18 colour", rowV[row], fsrMode ? "fsr    " : "bilin. ", pat.c_str(), ok ? "ok" : "FAIL");
            }
            if (cornerA15) {
                // the corner alpha must differ from R's somewhere (around the weak alpha-20 texels)
                bool ok = alphaMoved > 0;
                failures += !ok;
                printf("%-15s %d drawn pixels whose corner alpha differs from R's -> %s\n", "18 corner a", alphaMoved,
                       ok ? "ok" : "FAIL");
            }
            if (fsrMode) {
                // EASU must run (most pixels), take the directional path somewhere and fall back somewhere
                bool ok = easuPix > 0 && fallbackPix > 0 && differ > 10 && edgePix > 0;
                failures += !ok;
                printf("%-15s %d EASU, %d fallback, %d edge pixels, %d channels differ from bilinear -> %s\n",
                       "18 fsr used", easuPix, fallbackPix, edgePix, differ, ok ? "ok" : "FAIL");
                if (spSharp > 0) {
                    // the model must actually move some pixels (the pixel check above then holds the shader to it)
                    bool ok = sharpPix > 0;
                    failures += !ok;
                    printf("%-15s sprite_sharp %g: %d pixels sharpened (> 3) -> %s\n", "18 fsr sharp", spSharp, sharpPix,
                           ok ? "ok" : "FAIL");
                }
                if (alpha15) {
                    // the filtered alpha must differ from R's somewhere (next to the clear texels)
                    bool ok = alphaMoved > 0;
                    failures += !ok;
                    printf("%-15s %d drawn pixels whose EASU alpha differs from R's -> %s\n", "18 fsr alpha", alphaMoved,
                           ok ? "ok" : "FAIL");
                }
                if (coh15) {
                    // the gate must actually cut the stretch somewhere (gradients that disagree)
                    ok = incoherent > 0;
                    failures += !ok;
                    printf("%-15s %d pixels with a strong but incoherent edge estimate -> %s\n", "18 coherence", incoherent,
                           ok ? "ok" : "FAIL");
                }
            }
        }
    }

    // Pass 19 (edgeaa modes): a WxH image drawn 1:1 over the WxH target with #15, as the game copies its finished
    // world into the frame. When the image is a render target (COLOR_ATTACHMENT) the layer binds the world twin: every
    // pixel must match a CPU model of edge_aa (and edge_depth / edge_crease / seam_blend / hole_fill); the same image
    // without that usage must come out unchanged.
    if (edgeaaMode) {
        VkImage texR, texN;
        VkImageView viewR, viewN;
        const VkImageUsageFlags base = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        CHECK(makeImage(W, H, base | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &texR, &viewR));
        CHECK(makeImage(W, H, base | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &texN, &viewN));  // (TRANSFER_SRC: OVTEST_EXTRA_PASS=3)
        // columns 0..15: 4-wide dark/light stripes (hard edges); 16..47: a horizontal edge with a one-row step;
        // 48..55: soft edges up and down; 56..63: flat grey
        // edgeseam: the piece-end mark of a texel: +1 right end (R), -1 left end (L), 0 none (clamped like the image)
        auto markAt = [&](int x, int y) {
            x = x < 0 ? 0 : x >= (int)W ? (int)W - 1 : x;
            y = y < 0 ? 0 : y >= (int)H ? (int)H - 1 : y;
            if (!seamMode) return 0;
            if (x == 6 || x == 7 || x == 15 || (x == 11 && y == 1) || x == 19 || x == 45) return 1;
            if (x == 8 || (x == 12 && y == 1) || x == 20 || x == 46 || x == 47) return -1;
            return 0;
        };
        // edgehole: 1 = a marked (near) pixel, 2 = a hole (far, dark), 3 = a near pixel without the mark (above and below
        // 59 and 61: 59 keeps 2 marked neighbours, 61 only 1)
        auto holeKind = [&](int x, int y) {
            if (!holeMode) return 0;
            if ((x == 59 || x == 61 || x == 62 || x == 30) && y == 1) return 2;
            if ((x == 59 || x == 61) && y != 1) return 3;
            if (x >= 58 || (x >= 26 && x <= 34 && y >= 1)) return 1;
            return 0;
        };
        std::vector<uint8_t> R(W * H * 4);
        static const unsigned softEdge[8] = {60, 90, 160, 190, 190, 160, 90, 60};
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                uint8_t* t = &R[(y * W + x) * 4];
                for (int ch = 0; ch < 3; ++ch) {
                    static const unsigned eaDark[3] = {40, 60, 30}, eaLight[3] = {210, 180, 120};
                    unsigned v = x < 16 ? ((x / 4) % 2 ? 230 : 25)
                                 : x < 48 ? (y >= (x < 32 ? 2u : 1u) ? eaDark[ch] : eaLight[ch])
                                 : x < 56 ? softEdge[x - 48]
                                          : 128;
                    // edge_aa_energy: columns 56..63 are a horizontal edge over a grainy area (a lawn against a road)
                    if (eaEnergyRun && x >= 56) v = y == 0 ? 120 : 60 + ((x + y) % 2 ? 24 : 0) + (x % 3 == 0 ? 12 : 0);
                    t[ch] = (uint8_t)v;
                    if (holeKind((int)x, (int)y) == 2) t[ch] = 20;
                    else if ((holeKind((int)x, (int)y) & 1) && x >= 58) t[ch] = (uint8_t)(ch == 0 ? 100 + 10 * (x - 58) : ch == 1 ? 150 : 90 + 20 * y);
                }
                const int mk = markAt((int)x, (int)y);
                t[3] = mk > 0 ? 254 : mk < 0 ? 253 : holeKind((int)x, (int)y) == 1 ? 252 : 255;
            }
        VkBuffer stR, vbR;
        void *stRPtr, *vbRPtr;
        CHECK(makeBuffer(R.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &stR, &stRPtr));
        memcpy(stRPtr, R.data(), R.size());
        const V full[6] = {{{-1, -1, 0}, {1, 1, 1, 1}, {0, 0}}, {{1, -1, 0}, {1, 1, 1, 1}, {1, 0}},
                           {{1, 1, 0}, {1, 1, 1, 1}, {1, 1}},   {{-1, -1, 0}, {1, 1, 1, 1}, {0, 0}},
                           {{1, 1, 0}, {1, 1, 1, 1}, {1, 1}},   {{-1, 1, 0}, {1, 1, 1, 1}, {0, 1}}};
        CHECK(makeBuffer(sizeof full, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbR, &vbRPtr));
        memcpy(vbRPtr, full, sizeof full);
        CHECK(vkBeginCommandBuffer(cb, &cbbi));
        for (VkImage im : {texR, texN}) {
            bar.image = im;
            bar.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            bar.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            bar.srcAccessMask = 0;
            bar.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                 nullptr, 1, &bar);
            VkBufferImageCopy bic{};
            bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            bic.imageExtent = {W, H, 1};
            vkCmdCopyBufferToImage(cb, stR, im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
            bar.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            bar.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                                 0, nullptr, 1, &bar);
        }
        CHECK(vkEndCommandBuffer(cb));
        CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
        CHECK(vkDeviceWaitIdle(dev));
        auto drawFull = [&](VkImageView view, std::vector<uint8_t>& out) -> VkResult {
            VkResult r = vkResetDescriptorPool(dev, pool, 0);
            if (r || (r = allocSet())) return r;
            writeSet(view);
            if ((r = vkBeginCommandBuffer(cb, &cbbi))) return r;
            VkClearValue clear{};
            VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rpbi.renderPass = rp;
            rpbi.framebuffer = fb;
            rpbi.renderArea = {{0, 0}, {W, H}};
            rpbi.clearValueCount = 1;
            rpbi.pClearValues = &clear;
            vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cb, 0, 1, &vbR, &off);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, nullptr);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeTarget);
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, identity);
            VkViewport vp{0, 0, (float)W, (float)H, 0, 1};
            VkRect2D sc{{0, 0}, {W, H}};
            vkCmdSetViewport(cb, 0, 1, &vp);
            vkCmdSetScissor(cb, 0, 1, &sc);
            vkCmdDraw(cb, 6, 1, 0, 0);
            vkCmdEndRenderPass(cb);
            VkBufferImageCopy bic{};
            bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            bic.imageExtent = {W, H, 1};
            vkCmdCopyImageToBuffer(cb, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &bic);
            if ((r = vkEndCommandBuffer(cb))) return r;
            if ((r = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE))) return r;
            if ((r = vkDeviceWaitIdle(dev))) return r;
            out.assign((uint8_t*)readPtr, (uint8_t*)readPtr + W * H * 4);
            return VK_SUCCESS;
        };
        auto T = [&](int x, int y, int ch) {
            x = x < 0 ? 0 : x >= (int)W ? (int)W - 1 : x;
            y = y < 0 ? 0 : y >= (int)H ? (int)H - 1 : y;
            return R[(y * W + x) * 4 + ch] / 255.0f;
        };
        // edge AA model (spvpatch.h, rule.edgeAA, strength 1, default shape): Sobel RGB tensor over the 5x5,
        // tent weights, mix = smoothstep(0.6, 0.8, coherence) * smoothstep(0.0003, 0.001, trace), tent average of 5
        // bilinear samples along the edge tangent
        // (edge_aa_energy: the coherence and the direction from the tensor whose samples are also weighted by their own
        // gradient energy sxx + syy; the trace gate from the plain one)
        auto edgePixV = [&](int x, int y, float* o, bool energy) {
            float jxx = 0, jxy = 0, jyy = 0, kxx = 0, kxy = 0, kyy = 0;
            for (int j = -2; j <= 2; ++j)
                for (int i = -2; i <= 2; ++i) {
                    float w = (float)((3 - abs(i)) * (3 - abs(j))), sxx = 0, sxy = 0, syy = 0;
                    for (int ch = 0; ch < 3; ++ch) {
                        int X = x + i, Y = y + j;
                        float r = T(X + 1, Y - 1, ch) + T(X + 1, Y + 1, ch) + T(X + 1, Y, ch) * 2;
                        float l = T(X - 1, Y - 1, ch) + T(X - 1, Y + 1, ch) + T(X - 1, Y, ch) * 2;
                        float b = T(X - 1, Y + 1, ch) + T(X + 1, Y + 1, ch) + T(X, Y + 1, ch) * 2;
                        float t = T(X - 1, Y - 1, ch) + T(X + 1, Y - 1, ch) + T(X, Y - 1, ch) * 2;
                        float gx = r - l, gy = b - t;
                        sxx += gx * gx; sxy += gx * gy; syy += gy * gy;
                    }
                    const float en = sxx + syy;
                    jxx += sxx * w; jxy += sxy * w; jyy += syy * w;
                    kxx += sxx * w * en; kxy += sxy * w * en; kyy += syy * w * en;
                }
            const float norm = 1.0f / (64.0f * 81.0f);
            jxx *= norm; jxy *= norm; jyy *= norm;
            const float axx = energy ? kxx * norm : jxx, axy = energy ? kxy * norm : jxy, ayy = energy ? kyy * norm : jyy;
            float tr = jxx + jyy, dif = axx - ayy, jxy2 = axy * 2;
            float disc = sqrtf(dif * dif + jxy2 * jxy2), cr = disc / fmaxf(energy ? axx + ayy : tr, 1e-9f), coh = cr * cr;
            auto ss = [](float a, float b, float v) { float q = fminf(fmaxf((v - a) / (b - a), 0.0f), 1.0f); return q * q * (3 - 2 * q); };
            float mix = ss(0.6f, 0.8f, coh) * ss(0.0003f, 0.001f, tr);
            float dsc = fmaxf(disc, 1e-9f), cos2 = dif / dsc, sin2 = jxy2 / dsc;
            float ct = sqrtf(fmaxf((1 + cos2) * 0.5f, 0.0f)), st = sqrtf(fmaxf((1 - cos2) * 0.5f, 0.0f)) * (sin2 < 0 ? -1.0f : 1.0f);
            float tx = -st, ty = ct;
            float avg[3] = {};
            const int ks[5] = {-2, -1, 0, 1, 2};
            const float kw[5] = {1, 2, 3, 2, 1};
            for (int s = 0; s < 5; ++s) {
                if (!ks[s]) {
                    for (int ch = 0; ch < 3; ++ch) avg[ch] += 3 * T(x, y, ch);
                    continue;
                }
                float px = x + ks[s] * tx, py = y + ks[s] * ty, fx0 = floorf(px), fy0 = floorf(py), fx = px - fx0, fy = py - fy0;
                int ix = (int)fx0, iy = (int)fy0;
                for (int ch = 0; ch < 3; ++ch) {
                    float a = T(ix, iy, ch), b = T(ix + 1, iy, ch), c = T(ix, iy + 1, ch), d = T(ix + 1, iy + 1, ch);
                    float top = a + (b - a) * fx, bot = c + (d - c) * fx;
                    avg[ch] += kw[s] * (top + (bot - top) * fy);
                }
            }
            for (int ch = 0; ch < 3; ++ch) o[ch] = T(x, y, ch) + (avg[ch] / 9.0f - T(x, y, ch)) * mix;
        };
        auto edgePix = [&](int x, int y, float* o) { edgePixV(x, y, o, eaEnergyRun); };
        if (eaEnergyRun) {
            // the test image must tell the two tensors apart, or the run proves nothing
            int differ = 0;
            for (uint32_t i = 0; i < W * H; ++i) {
                float a[3], b[3];
                edgePixV((int)(i % W), (int)(i / W), a, false);
                edgePixV((int)(i % W), (int)(i / W), b, true);
                bool d = false;
                for (int ch = 0; ch < 3; ++ch) d |= abs((int)lroundf(a[ch] * 255) - (int)lroundf(b[ch] * 255)) > 2;  // beyond the row check's tolerance
                differ += d;
            }
            failures += differ < 4;
            printf("%-15s %d pixels where the energy-weighted tensor gives another result (>= 4) -> %s\n", "19 edgeaa energy",
                   differ, differ >= 4 ? "ok" : "FAIL");
        }
        // edgedepth: the world pass (no draws: the depth is cleared to 0.5, then the block x 20..43, rows 1..2, to 0.3)
        auto depthAt = [&](int x, int y) {
            x = x < 0 ? 0 : x >= (int)W ? (int)W - 1 : x;
            y = y < 0 ? 0 : y >= (int)H ? (int)H - 1 : y;
            if (holeMode && (holeKind(x, y) & 1)) return 0.3f;
            if (x >= 20 && x < 44 && y >= 1 && !(holeMode && holeKind(x, y) == 2)) return 0.3f;
            if (!creaseMode) return 0.5f;
            // the crease: a kink of 2e-4 per texel right of column 52 (vertical: the 3 rows hold no slanted crease, so
            // the test runs with angle 0)
            return 0.5f + 1e-5f * (float)x + (x > 52 ? 2e-4f * (float)(x - 52) : 0.0f);
        };
        VkImage dImgW = VK_NULL_HANDLE;
        VkBuffer dBuf = VK_NULL_HANDLE;
        VkRenderPass rpW = VK_NULL_HANDLE;
        VkPipeline pipeWNoDepth = VK_NULL_HANDLE, pipeWDepth = VK_NULL_HANDLE;
        VkFramebuffer fbW = VK_NULL_HANDLE, fbW2 = VK_NULL_HANDLE;  // (fbW2: the same attachments, OVTEST_EXTRA_PASS=7)
        if (edgedepthMode) {
            VkImage dImg;
            VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ic.imageType = VK_IMAGE_TYPE_2D;
            ic.format = VK_FORMAT_D32_SFLOAT;
            ic.extent = {W, H, 1};
            ic.mipLevels = ic.arrayLayers = 1;
            ic.samples = VK_SAMPLE_COUNT_1_BIT;
            ic.tiling = VK_IMAGE_TILING_OPTIMAL;
            ic.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            if (creaseMode) ic.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            CHECK(vkCreateImage(dev, &ic, nullptr, &dImg));
            VkMemoryRequirements mr;
            vkGetImageMemoryRequirements(dev, dImg, &mr);
            VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            ma.allocationSize = mr.size;
            ma.memoryTypeIndex = memType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VkDeviceMemory dMem;
            CHECK(vkAllocateMemory(dev, &ma, nullptr, &dMem));
            CHECK(vkBindImageMemory(dev, dImg, dMem, 0));
            dImgW = dImg;
            if (creaseMode) {  // the depth uploaded before each world pass
                void* dp;
                CHECK(makeBuffer(W * H * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &dBuf, &dp));
                for (uint32_t i = 0; i < W * H; ++i) {
                    const float d = depthAt((int)(i % W), (int)(i / W));
                    memcpy((float*)dp + i, &d, 4);
                }
            }
            VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vci.image = dImg;
            vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vci.format = VK_FORMAT_D32_SFLOAT;
            vci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            VkImageView dView;
            CHECK(vkCreateImageView(dev, &vci, nullptr, &dView));
            VkAttachmentDescription wa[2] = {};
            wa[0].format = VK_FORMAT_R8G8B8A8_UNORM;
            wa[0].samples = VK_SAMPLE_COUNT_1_BIT;
            wa[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            wa[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            wa[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            wa[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            wa[0].initialLayout = wa[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            wa[1] = wa[0];
            wa[1].format = VK_FORMAT_D32_SFLOAT;
            wa[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            wa[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            wa[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;  // as the game leaves its world depth
            if (creaseMode) {
                wa[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
                wa[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            }
            VkAttachmentReference cr{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, dr{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
            VkSubpassDescription ws{};
            ws.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            ws.colorAttachmentCount = 1;
            ws.pColorAttachments = &cr;
            ws.pDepthStencilAttachment = &dr;
            VkRenderPassCreateInfo wci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
            wci.attachmentCount = 2;
            wci.pAttachments = wa;
            wci.subpassCount = 1;
            wci.pSubpasses = &ws;
            CHECK(vkCreateRenderPass(dev, &wci, nullptr, &rpW));
            VkImageView wv[2] = {viewR, dView};
            VkFramebufferCreateInfo wfi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            wfi.renderPass = rpW;
            wfi.attachmentCount = 2;
            wfi.pAttachments = wv;
            wfi.width = W;
            wfi.height = H;
            wfi.layers = 1;
            CHECK(vkCreateFramebuffer(dev, &wfi, nullptr, &fbW));
            CHECK(vkCreateFramebuffer(dev, &wfi, nullptr, &fbW2));
            // edge_defer_copy= test (OVTEST_EXTRA_PASS=4/5): pipelines for rpW with colour writes off, one without
            // depth test and write (its draw writes no depth), one with depth write on but compare NEVER (it can write
            // depth, so it counts as writing it); drawn with no vertices: the pixels stay as they are
            VkPipelineColorBlendAttachmentState nocol{};
            VkPipelineColorBlendStateCreateInfo nocs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            nocs.attachmentCount = 1;
            nocs.pAttachments = &nocol;
            VkPipelineDepthStencilStateCreateInfo dsOff{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            VkPipelineDepthStencilStateCreateInfo dsWr = dsOff;
            dsWr.depthTestEnable = dsWr.depthWriteEnable = VK_TRUE;
            dsWr.depthCompareOp = VK_COMPARE_OP_NEVER;
            VkGraphicsPipelineCreateInfo wgp = gpci;
            wgp.renderPass = rpW;
            wgp.pColorBlendState = &nocs;
            wgp.pDepthStencilState = &dsOff;
            st[1].module = fsm;
            wgp.pStages = st;
            CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &wgp, nullptr, &pipeWNoDepth));
            wgp.pDepthStencilState = &dsWr;
            CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &wgp, nullptr, &pipeWDepth));
        }
        auto worldPass = [&]() -> VkResult {
            VkResult r = vkBeginCommandBuffer(cb, &cbbi);
            if (r) return r;
            if (creaseMode) {
                VkImageMemoryBarrier db{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                db.srcQueueFamilyIndex = db.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                db.image = dImgW;
                db.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
                db.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                db.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                db.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                db.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &db);
                VkBufferImageCopy bic{};
                bic.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
                bic.imageExtent = {W, H, 1};
                vkCmdCopyBufferToImage(cb, dBuf, dImgW, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
                db.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                db.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                db.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                db.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0, nullptr, 1, &db);
            }
            VkClearValue cv[2] = {};
            cv[1].depthStencil = {0.5f, 0};
            VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rpbi.renderPass = rpW;
            rpbi.framebuffer = fbW;
            rpbi.renderArea = {{0, 0}, {W, H}};
            rpbi.clearValueCount = 2;
            rpbi.pClearValues = cv;
            vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            VkClearAttachment ca{VK_IMAGE_ASPECT_DEPTH_BIT, 0, {}};
            ca.clearValue.depthStencil = {0.3f, 0};
            VkClearRect rect{{{20, 1}, {24, H - 1}}, 0, 1};
            if (!holeMode) vkCmdClearAttachments(cb, 1, &ca, 1, &rect);  // (edgehole: the uploaded depth has the block)
            vkCmdEndRenderPass(cb);
            // edge_defer_copy= test (crease modes, whose pass loads both attachments): a second pass on the same framebuffer
            // in the same command buffer (the first pass's waiting copy is dropped, that pass's own copy replaces it):
            // OVTEST_EXTRA_PASS=1 drawing nothing, =2 repeating the depth clear, =3 after the same picture is copied into the
            // world image (its barriers' layout changes are followed, the colour change waits), =4 a draw whose pipeline writes no
            // depth, =5 a draw whose pipeline can write depth (both draw no vertices); =6 no second pass, but the depth
            // moved to DEPTH_STENCIL_READ_ONLY (the late copy reads it there and leaves it there); =7 an empty second
            // pass on another framebuffer with the same attachments (the waiting copy is recorded before it, not dropped)
            const char* extra = getenv("OVTEST_EXTRA_PASS");
            if (creaseMode && extra && *extra == '6') {
                VkImageMemoryBarrier db{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                db.srcQueueFamilyIndex = db.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                db.image = dImgW;
                db.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
                db.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                db.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
                db.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                db.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0,
                                     nullptr, 0, nullptr, 1, &db);
            }
            if (creaseMode && extra && *extra == '3') {
                VkImageMemoryBarrier cbar[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
                for (int k = 0; k < 2; ++k) {
                    cbar[k].srcQueueFamilyIndex = cbar[k].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    cbar[k].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                    cbar[k].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    cbar[k].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                }
                cbar[0].image = texN, cbar[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cbar[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                cbar[1].image = texR, cbar[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, cbar[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, cbar);
                VkImageCopy icp{};
                icp.srcSubresource = icp.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                icp.extent = {W, H, 1};
                vkCmdCopyImage(cb, texN, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, texR, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &icp);
                for (int k = 0; k < 2; ++k) {
                    cbar[k].oldLayout = cbar[k].newLayout, cbar[k].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    cbar[k].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, cbar[k].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
                }
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2, cbar);
            }
            if (creaseMode && extra && ((*extra >= '1' && *extra <= '5') || *extra == '7')) {
                if (*extra == '7') rpbi.framebuffer = fbW2;
                vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
                if (*extra == '2' && !holeMode) vkCmdClearAttachments(cb, 1, &ca, 1, &rect);
                if (*extra == '4' || *extra == '5') {
                    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, *extra == '4' ? pipeWNoDepth : pipeWDepth);
                    VkViewport wvp{0, 0, (float)W, (float)H, 0, 1};
                    VkRect2D wsc{{0, 0}, {W, H}};
                    vkCmdSetViewport(cb, 0, 1, &wvp);
                    vkCmdSetScissor(cb, 0, 1, &wsc);
                    vkCmdDraw(cb, 0, 1, 0, 0);
                }
                vkCmdEndRenderPass(cb);
            }
            if ((r = vkEndCommandBuffer(cb))) return r;
            if ((r = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE))) return r;
            return vkDeviceWaitIdle(dev);
        };
        // the crease model (spvpatch.h, rule.edgeCrease, strength 1, default shape), where no depth step is within 1
        // texel: crease texels (|2nd difference| > 1e-5 along x or y, <= 0.25e-5 at 2 and 3 texels to both sides),
        // weight, covariance and coherence as edge_depth, gates for rough depth, angle and contrast, guarded tent
        int creaseMoved = 0;
        auto creasePix = [&](int x, int y, float* o) {
            const float ecT = 1e-5f, ecQ = 0.25e-5f;
            auto S2 = [&](int ax, int px, int py) {
                const float a = ax ? depthAt(px, py - 1) : depthAt(px - 1, py), b = ax ? depthAt(px, py + 1) : depthAt(px + 1, py);
                return fabsf((a + b) - depthAt(px, py) * 2);
            };
            float cr[5][5], kk[5][5];
            for (int b = -2; b <= 2; ++b)
                for (int a = -2; a <= 2; ++a) {
                    bool kin[2], fl[2];
                    for (int ax = 0; ax < 2; ++ax) {
                        const int ux = ax ? 0 : 1, uy = ax ? 1 : 0;
                        kin[ax] = S2(ax, x + a, y + b) > ecT;
                        bool rough = false;
                        for (int q = 2; q <= 3; ++q)
                            for (int sd = -1; sd <= 1; sd += 2) rough |= S2(ax, x + a + sd * q * ux, y + b + sd * q * uy) > ecQ;
                        fl[ax] = kin[ax] && !rough;
                    }
                    cr[b + 2][a + 2] = fl[0] || fl[1] ? 1.0f : 0.0f;
                    kk[b + 2][a + 2] = (kin[0] || kin[1]) && !(fl[0] || fl[1]) ? 1.0f : 0.0f;
                }
            float cnb = 0;
            for (int b = -1; b <= 1; ++b)
                for (int a = -1; a <= 1; ++a)
                    if (a || b) cnb = fmaxf(cnb, cr[b + 2][a + 2]);
            const float cwgt = fmaxf(cr[2][2], cnb * 0.5f);
            float s0 = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, rs = 0;
            for (int b = -2; b <= 2; ++b)
                for (int a = -2; a <= 2; ++a) {
                    const float w = (float)((3 - abs(a)) * (3 - abs(b))), c = cr[b + 2][a + 2];
                    s0 += w * c, sx += w * a * c, sy += w * b * c, sxx += w * a * a * c, syy += w * b * b * c, sxy += w * a * b * c;
                    rs += w * kk[b + 2][a + 2];
                }
            float inv = 1.0f / fmaxf(s0, 1e-9f), mx = sx * inv, my = sy * inv;
            float cxx = sxx * inv - mx * mx, cyy = syy * inv - my * my, cxy = sxy * inv - mx * my;
            float ddf = cxx - cyy, cxy2 = cxy * 2, dsc = sqrtf(ddf * ddf + cxy2 * cxy2);
            float coh = dsc / fmaxf(cxx + cyy, 1e-9f);
            auto ss = [](float e0, float e1, float v) { float q = fminf(fmaxf((v - e0) / (e1 - e0), 0.0f), 1.0f); return q * q * (3 - 2 * q); };
            float dmx = fmaxf(dsc, 1e-9f), cos2 = ddf / dmx, sin2 = cxy2 / dmx;
            float tx = sqrtf(fmaxf((1 + cos2) * 0.5f, 0.0f)), ty = sqrtf(fmaxf((1 - cos2) * 0.5f, 0.0f)) * (sin2 < 0 ? -1.0f : 1.0f);
            const float rough = ss(0.2f, 0.4f, rs / fmaxf(rs + s0, 1e-9f));
            const float ecAng = 0.0f;  // test.bat runs edge_crease=1 0 (angle 0): the gate never closes
            const float ang = fminf(fabsf(tx), fabsf(ty)) < ecAng ? 0.0f : 1.0f;
            auto bil = [&](float px, float py, float* v) {
                float fx0 = floorf(px), fy0 = floorf(py), fx = px - fx0, fy = py - fy0;
                int ix = (int)fx0, iy = (int)fy0;
                for (int ch = 0; ch < 3; ++ch) {
                    float a = T(ix, iy, ch), b = T(ix + 1, iy, ch), c = T(ix, iy + 1, ch), d = T(ix + 1, iy + 1, ch);
                    float top = a + (b - a) * fx, bot = c + (d - c) * fx;
                    v[ch] = top + (bot - top) * fy;
                }
            };
            float sa[3], sb[3], cd = 0;
            bil(x + 1.5f * -ty, y + 1.5f * tx, sa);
            bil(x - 1.5f * -ty, y - 1.5f * tx, sb);
            for (int ch = 0; ch < 3; ++ch) cd = fmaxf(cd, fabsf(sa[ch] - sb[ch]));
            const float m = ss(0.4f, 0.7f, coh) * cwgt * (1 - rough) * (ang * ss(0.04f, 0.10f, cd));
            float acc[3] = {}, sw = 6;
            for (int ch = 0; ch < 3; ++ch) acc[ch] = 6 * T(x, y, ch);
            const float d0 = depthAt(x, y);
            for (int k = 1; k <= 5; ++k)
                for (int sd = -1; sd <= 1; sd += 2) {
                    const float px = x + sd * k * tx, py = y + sd * k * ty;
                    const bool ok = fabsf(depthAt((int)nearbyintf(px), (int)nearbyintf(py)) - d0) <= 0.002f;
                    if (!ok) continue;
                    float v[3];
                    bil(px, py, v);
                    sw += 6 - k;
                    for (int ch = 0; ch < 3; ++ch) acc[ch] += (6 - k) * v[ch];
                }
            for (int ch = 0; ch < 3; ++ch) o[ch] += (acc[ch] / sw - o[ch]) * m;
            creaseMoved += m > 0.01f;
            return m;
        };
        // the seam model (spvpatch.h, rule.seamBlend): a marked pixel moves w = 0.5 - j / (a + b) towards the first pixel
        // across the join (see Rule), if that pixel carries the other mark, the depth is continuous and the pixel above
        // or below carries the same mark
        int seamMoved = 0;
        auto seamPix = [&](int x, int y, float* o) {
            const int m0 = markAt(x, y);
            if (!m0) return;
            const int s = m0;
            auto own = [&](int i) { return markAt(x + i * s, y) == m0 ? 1 : 0; };
            auto oth = [&](int i) { return markAt(x + i * s, y) == -m0 ? 1 : 0; };
            const int r1 = own(1), r2 = r1 * own(2), n = r1 + r2;
            const int l1 = own(-1), l2 = l1 * own(-2), l3 = l2 * own(-3);
            const float a = (float)(1 + n + l1 + l2 + l3);
            const int there = oth(n + 1);
            const float b = (float)(n == 0 ? 1 + oth(2) + oth(2) * oth(3) : n == 1 ? 1 + oth(3) : 1);
            const float w0 = 0.5f - ((float)n + 0.5f) / (a + b);
            const int nx = x + (n + 1) * s;
            const bool cont = fabsf(depthAt(nx, y) - depthAt(x, y)) < 0.0005f;
            const bool vert = markAt(x, y - 1) == m0 || markAt(x, y + 1) == m0;
            const float w = fmaxf(w0, 0.0f) * (float)there * (cont && vert ? 1.0f : 0.0f);
            for (int ch = 0; ch < 3; ++ch) o[ch] += (T(nx, y, ch) - T(x, y, ch)) * w;
            seamMoved += w > 0.01f;
        };
        // the depth-edge model (spvpatch.h, rule.edgeDepth, strength 1, default shape): step texels in the 7x7 of
        // clamped depth texels, weight 1 / 0.5, tent-weighted covariance of the step positions in the 5x5, coherence
        // gate, tent average of 11 bilinear raw texels along the major axis, mixed into the edge AA result
        auto depthPixInner = [&](int x, int y, float* o) {
            edgePix(x, y, o);
            const float thr = 0.002f;
            auto st = [&](int a, int b) {
                float d = depthAt(x + a, y + b);
                return fabsf(depthAt(x + a + 1, y + b) - d) > thr || fabsf(depthAt(x + a - 1, y + b) - d) > thr ||
                       fabsf(depthAt(x + a, y + b + 1) - d) > thr || fabsf(depthAt(x + a, y + b - 1) - d) > thr;
            };
            float wgt = st(0, 0) ? 1.0f : 0.0f;
            for (int b = -1; b <= 1 && wgt == 0; ++b)
                for (int a = -1; a <= 1; ++a)
                    if ((a || b) && st(a, b)) wgt = 0.5f;
            if (wgt == 0) {
                if (creaseMode) creasePix(x, y, o);  // the crease writes o and counts itself; the weight is depth edges only
                return 0.0f;
            }
            float s0 = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
            for (int b = -2; b <= 2; ++b)
                for (int a = -2; a <= 2; ++a) {
                    if (!st(a, b)) continue;
                    float w = (float)((3 - abs(a)) * (3 - abs(b)));
                    s0 += w, sx += w * a, sy += w * b, sxx += w * a * a, syy += w * b * b, sxy += w * a * b;
                }
            float inv = 1.0f / fmaxf(s0, 1e-9f), mx = sx * inv, my = sy * inv;
            float cxx = sxx * inv - mx * mx, cyy = syy * inv - my * my, cxy = sxy * inv - mx * my;
            float ddf = cxx - cyy, cxy2 = cxy * 2, dsc = sqrtf(ddf * ddf + cxy2 * cxy2);
            float coh = dsc / fmaxf(cxx + cyy, 1e-9f);
            float q = fminf(fmaxf((coh - 0.4f) / 0.3f, 0.0f), 1.0f);
            float m = q * q * (3 - 2 * q) * wgt;
            float dmx = fmaxf(dsc, 1e-9f), cos2 = ddf / dmx, sin2 = cxy2 / dmx;
            float tx = sqrtf(fmaxf((1 + cos2) * 0.5f, 0.0f)), ty = sqrtf(fmaxf((1 - cos2) * 0.5f, 0.0f)) * (sin2 < 0 ? -1.0f : 1.0f);
            float avg[3] = {};
            for (int k = -5; k <= 5; ++k) {
                float px = x + k * tx, py = y + k * ty, fx0 = floorf(px), fy0 = floorf(py), fx = px - fx0, fy = py - fy0;
                int ix = (int)fx0, iy = (int)fy0;
                for (int ch = 0; ch < 3; ++ch) {
                    float a = T(ix, iy, ch), b = T(ix + 1, iy, ch), c = T(ix, iy + 1, ch), d = T(ix + 1, iy + 1, ch);
                    float top = a + (b - a) * fx, bot = c + (d - c) * fx;
                    avg[ch] += (6 - abs(k)) * (top + (bot - top) * fy);
                }
            }
            for (int ch = 0; ch < 3; ++ch) o[ch] += (avg[ch] / 36.0f - o[ch]) * m;
            return m;
        };
        // the hole model (spvpatch.h, rule.holeFill): next to a depth step, a pixel whose 4 neighbours are nearer by more
        // than 0.002 - or 3 of them, the 4th having its other 3 neighbours nearer than it - with at least 2 of the
        // nearer ones marked (alpha 252..254), takes the mean of the nearer neighbours' texels
        int holeFilled = 0;
        auto holePix = [&](int x, int y, float* o) {
            if (!holeMode) return;
            auto alphaAt = [&](int px, int py) {
                px = px < 0 ? 0 : px >= (int)W ? (int)W - 1 : px;
                py = py < 0 ? 0 : py >= (int)H ? (int)H - 1 : py;
                return (int)R[(py * W + px) * 4 + 3];
            };
            auto qual = [&](int px, int py, int nx, int ny) { return depthAt(px, py) - depthAt(nx, ny) > 0.002f; };
            auto marked = [&](int px, int py) {
                const int a = alphaAt(px, py);
                return a >= 252 && a <= 254;
            };
            auto st = [&](int a, int b) {
                const float d = depthAt(x + a, y + b), thr = 0.002f;
                return fabsf(depthAt(x + a + 1, y + b) - d) > thr || fabsf(depthAt(x + a - 1, y + b) - d) > thr ||
                       fabsf(depthAt(x + a, y + b + 1) - d) > thr || fabsf(depthAt(x + a, y + b - 1) - d) > thr;
            };
            bool atStep = false;
            for (int b = -1; b <= 1; ++b)
                for (int a = -1; a <= 1; ++a) atStep |= st(a, b);
            if (!atStep) return;
            static const int dir[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            bool q[4];
            int cnt = 0;
            for (int k = 0; k < 4; ++k) cnt += q[k] = qual(x, y, x + dir[k][0], y + dir[k][1]);
            if (cnt < 3) return;
            bool pair = false;
            for (int k = 0; k < 4 && cnt == 3; ++k) {
                if (q[k]) continue;
                const int nx = x + dir[k][0], ny = y + dir[k][1];
                bool all = true;
                for (int j = 0; j < 4; ++j) {
                    const int mx = nx + dir[j][0], my = ny + dir[j][1];
                    if (mx == x && my == y) continue;
                    all &= qual(nx, ny, mx, my);
                }
                pair = all;
            }
            if (cnt < 4 && !pair) return;
            int tg = 0;
            for (int k = 0; k < 4; ++k) tg += q[k] && marked(x + dir[k][0], y + dir[k][1]);
            if (tg < 2) return;
            for (int ch = 0; ch < 3; ++ch) {
                float s = 0;
                for (int k = 0; k < 4; ++k)
                    if (q[k]) s += T(x + dir[k][0], y + dir[k][1], ch);
                o[ch] = s / cnt;
            }
            ++holeFilled;
        };
        auto depthPix = [&](int x, int y, float* o) {
            const float r = depthPixInner(x, y, o);
            seamPix(x, y, o);
            holePix(x, y, o);
            return r;
        };
        if (edgedepthMode) {
            // first copies: the layer learns which depth goes with the image and has no copy yet: the game's own pixels
            // for 30 copies (kEdMissMax), then edge_aa alone
            CHECK(worldPass());
            bool ok = true;
            for (int k = 0; k < 30; ++k) {
                CHECK(drawFull(viewR, img));
                for (uint32_t i = 0; i < W * H * 4; ++i) ok &= i % 4 == 3 || abs(img[i] - R[i]) <= 1;
            }
            failures += !ok;
            printf("%-15s first 30 copies (no depth copy yet) are the game's own -> %s\n", "19 edgedepth", ok ? "ok" : "FAIL");
            CHECK(drawFull(viewR, img));
            ok = true;
            for (uint32_t i = 0; i < W * H; ++i) {
                float m[3];
                edgePix((int)(i % W), (int)(i / W), m);
                for (int ch = 0; ch < 3; ++ch) ok &= abs(img[i * 4 + ch] - (int)lroundf(fminf(fmaxf(m[ch], 0.0f), 1.0f) * 255)) <= 2;
            }
            failures += !ok;
            printf("%-15s next copy (still no depth copy) is edge_aa alone -> %s\n", "19 edgedepth", ok ? "ok" : "FAIL");
            CHECK(worldPass());  // now copied at the end of the pass
        }
        // edge_off_skip=: OVTEST_OFF=key (the key on) or plain (off): the override turned off (as by Ctrl+F11), a world pass
        // and a world copy (the game's own pixels, dumped to OVTEST_DUMP.off), the override on again and a world copy
        // before the next world pass: with the key the copy is stale, so edge_aa alone (checked); then a world pass again
        const char* offMode = getenv("OVTEST_OFF");
        if (edgedepthMode && offMode) {
            typedef void (*SetOv)(int);
            HMODULE lm = GetModuleHandleW(L"reticulayer.dll");
            SetOv setOv = lm ? (SetOv)GetProcAddress(lm, "reticulayerTestSetOverride") : nullptr;
            printf("%-15s override switch for tests %s\n", "19 off", setOv ? "found" : "NOT found -> FAIL");
            failures += !setOv;
            if (setOv) {
                setOv(0);
                CHECK(worldPass());
                CHECK(drawFull(viewR, img));
                if (const char* dump = getenv("OVTEST_DUMP")) {
                    FILE* f = fopen((std::string(dump) + ".off").c_str(), "wb");
                    if (f) fwrite(img.data(), 1, img.size(), f), fclose(f);
                    failures += !f;
                }
                setOv(1);
                CHECK(drawFull(viewR, img));
                bool ok = true;
                for (uint32_t i = 0; i < W * H; ++i) {
                    float m[3];
                    edgePix((int)(i % W), (int)(i / W), m);
                    for (int ch = 0; ch < 3; ++ch) ok &= abs(img[i * 4 + ch] - (int)lroundf(fminf(fmaxf(m[ch], 0.0f), 1.0f) * 255)) <= 2;
                }
                const bool key = !strcmp(offMode, "key");
                if (key) failures += !ok;
                printf("%-15s override on again, before a world pass: edge_aa alone %s -> %s\n", "19 off", ok ? "yes" : "no",
                       !key ? "ok (not checked without the key)" : ok ? "ok" : "FAIL");
                CHECK(worldPass());
            }
        }
        CHECK(drawFull(viewR, img));
        if (const char* dump = getenv("OVTEST_DUMP")) {  // the world copy's pixels, for byte-for-byte A/B runs (test.bat)
            FILE* f = fopen(dump, "wb");
            if (f) fwrite(img.data(), 1, img.size(), f), fclose(f);
            printf("%-15s pixels written to %s -> %s\n", "19 dump", dump, f ? "ok" : "FAIL");
            failures += !f;
        }
        int sharpened = 0, depthMoved = 0, depthGated = 0;
        for (uint32_t row = 0; row < H; ++row) {
            bool ok = true;
            std::string pat;
            for (uint32_t x = 0; x < W; ++x) {
                float m[3];
                if (edgedepthMode) {
                    float e[3];
                    edgePix((int)x, (int)row, e);
                    const float dm = depthPix((int)x, (int)row, m);
                    depthGated += dm > 0.01f;
                    depthMoved += fabsf(m[0] - e[0]) + fabsf(m[1] - e[1]) + fabsf(m[2] - e[2]) > 3.0f / 255;
                } else edgePix((int)x, (int)row, m);
                const uint8_t* g = &img[(row * W + x) * 4];
                bool pixOk = g[3] == 255, moved = false;
                for (int ch = 0; ch < 3; ++ch) {
                    int want = (int)lroundf(fminf(fmaxf(m[ch], 0.0f), 1.0f) * 255);
                    pixOk &= abs(g[ch] - want) <= 2;
                    moved |= abs(want - R[(row * W + x) * 4 + ch]) > 3;
                }
                sharpened += moved;
                ok &= pixOk;
                pat += !pixOk ? 'X' : moved ? '#' : '.';
            }
            failures += !ok;
            printf("%-15s row %u RT 1:1  %s -> %s\n", edgedepthMode ? "19 edgedepth" : "19 edgeaa", row, pat.c_str(),
                   ok ? "ok" : "FAIL");
        }
        if (edgedepthMode) {
            // the depth steps gate pixels (the block outline), and some of them move beyond edge_aa's result
            bool ok = depthGated >= 10 && depthMoved >= 4;
            failures += !ok;
            printf("%-15s %d pixels on depth edges, %d moved by the depth blur (>= 10, >= 4) -> %s\n", "19 edgedepth used", depthGated,
                   depthMoved, ok ? "ok" : "FAIL");
            if (holeMode) {
                ok = holeFilled == 2;
                failures += !ok;
                printf("%-15s %d enclosed hole pixels filled (2: 59 with 2 marked neighbours, 62 of the pair; 61 has 1, 30 is open) -> %s\n", "19 edgehole",
                       holeFilled, ok ? "ok" : "FAIL");
            }
            if (seamMode) {
                ok = seamMoved == 14;
                failures += !ok;
                printf("%-15s %d pixels blended across the marked joins (14: 7, 8, 45, 46 in 3 rows, 19 and 20 in row 0) -> %s\n", "19 edgeseam", seamMoved, ok ? "ok" : "FAIL");
            }
            if (creaseMode) {
                ok = creaseMoved >= 2;
                failures += !ok;
                printf("%-15s %d pixels smoothed along the crease (>= 2) -> %s\n", "19 edgecrease", creaseMoved, ok ? "ok" : "FAIL");
            }
        } else {
            // the step of the edge is smoothed (pixels moved), the stripes' vertical edges and flat areas are not
            bool ok = sharpened >= 2 && sharpened <= 24;
            failures += !ok;
            printf("%-15s %d pixels moved at the edge's step (2..24) -> %s\n", "19 edgeaa used", sharpened, ok ? "ok" : "FAIL");
        }
        CHECK(drawFull(viewN, img));
        {
            bool ok = true;
            for (uint32_t i = 0; i < W * H * 4; ++i) ok &= img[i] == R[i];
            failures += !ok;
            printf("%-15s not a render target: copied unchanged -> %s\n", "19 edgeaa skip",
                   ok ? "ok" : "FAIL");
        }
    }

    // Optional: compile the game's #29/#21 pair (with the patched #21 when smooth=21:0.0 is configured).
    if (argc > 6) {
        std::vector<uint32_t> v29 = ReadSpv(argv[5]), f21 = ReadSpv(argv[6]);
        if (v29.empty() || f21.empty()) {
            printf("FAIL reading #29/#21\n");
            return 1;
        }
        VkShaderModule m29, m21;
        smci.codeSize = v29.size() * 4;
        smci.pCode = v29.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m29));
        smci.codeSize = f21.size() * 4;
        smci.pCode = f21.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m21));
        VkPushConstantRange pcr2{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 80};
        plci.pPushConstantRanges = &pcr2;
        VkPipelineLayout pl2;
        CHECK(vkCreatePipelineLayout(dev, &plci, nullptr, &pl2));
        VkVertexInputAttributeDescription via2[7];
        for (uint32_t k = 0; k < 7; ++k) via2[k] = {k, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
        VkVertexInputBindingDescription vib2{0, 16, VK_VERTEX_INPUT_RATE_VERTEX};
        vis.pVertexBindingDescriptions = &vib2;
        vis.vertexAttributeDescriptionCount = 7;
        vis.pVertexAttributeDescriptions = via2;
        st[0].module = m29;
        st[1].module = m21;
        gpci.layout = pl2;
        VkPipeline p21;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p21));
        printf("game pipeline #29/#21 created\n");

        // #29/#22: two sets (colour + R8 mask). Compile only.
        if (argc > 9) {
            std::vector<uint32_t> f22 = ReadSpv(argv[9]);
            if (f22.empty()) {
                printf("FAIL reading #22\n");
                return 1;
            }
            VkShaderModule m22;
            smci.codeSize = f22.size() * 4;
            smci.pCode = f22.data();
            CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m22));
            VkDescriptorSetLayout two[2] = {dsl, dsl};
            plci.setLayoutCount = 2;
            plci.pSetLayouts = two;
            VkPipelineLayout pl22;
            CHECK(vkCreatePipelineLayout(dev, &plci, nullptr, &pl22));
            st[1].module = m22;
            gpci.layout = pl22;
            VkPipeline p22;
            CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p22));
            printf("game pipeline #29/#22 created\n");
            plci.setLayoutCount = 1;
            plci.pSetLayouts = &dsl;
        }
    }

    // Pass 5: the game's #30/#26 (colour in set 0, R8 depth in set 1; texels with depth 255 are discarded).
    // Colour black|white|white|white, depth 0|0|255|0. Nearest: black, white, discarded (0/0), white.
    // Smooth #26: same coverage (depth must stay nearest: exactly x = 32..47 discarded), colour ramps over
    // x = 8..23, and the white next to the discarded texel stays white (the discarded texel adds no colour).
    if (argc > 8) {
        std::vector<uint32_t> v30 = ReadSpv(argv[7]), f26 = ReadSpv(argv[8]);
        if (v30.empty() || f26.empty()) {
            printf("FAIL reading #30/#26\n");
            return 1;
        }
        std::vector<uint32_t> f26b = f26;
        f26b[2] ^= 1;  // unrecognised copy for row 1
        VkShaderModule m30, m26, m26b;
        smci.codeSize = v30.size() * 4;
        smci.pCode = v30.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m30));
        smci.codeSize = f26.size() * 4;
        smci.pCode = f26.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m26));
        smci.pCode = f26b.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m26b));
        VkDescriptorSetLayout two[2] = {dsl, dsl};
        VkPushConstantRange pcr3{VK_SHADER_STAGE_VERTEX_BIT, 0, 64};
        plci.setLayoutCount = 2;
        plci.pSetLayouts = two;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr3;
        VkPipelineLayout pl26;
        CHECK(vkCreatePipelineLayout(dev, &plci, nullptr, &pl26));
        // #30 inputs: vec3 position, vec4 colour, vec2 uv, vec2 depth range
        struct V26 {
            float pos[3], col[4], uv[2], zr[2];
        };
        V26 q[6];
        for (int k = 0; k < 6; ++k) {
            q[k] = V26{{quad[k].pos[0], quad[k].pos[1], 0}, {1, 1, 1, 1}, {quad[k].uv[0], 0.5f}, {0, 0}};
        }
        VkBuffer vb26;
        void* vb26Ptr;
        CHECK(makeBuffer(sizeof q, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb26, &vb26Ptr));
        memcpy(vb26Ptr, q, sizeof q);
        VkVertexInputBindingDescription vib3{0, sizeof(V26), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription via3[4] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
                                                     {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12},
                                                     {2, 0, VK_FORMAT_R32G32_SFLOAT, 28},
                                                     {3, 0, VK_FORMAT_R32G32_SFLOAT, 36}};
        vis.pVertexBindingDescriptions = &vib3;
        vis.vertexAttributeDescriptionCount = 4;
        vis.pVertexAttributeDescriptions = via3;
        st[0].module = m30;
        st[1].module = m26;
        gpci.layout = pl26;
        VkPipeline p26, p26b;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p26));
        st[1].module = m26b;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p26b));

        VkDescriptorSet s26[2];
        VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 2;
        dsai.pSetLayouts = two;
        CHECK(vkAllocateDescriptorSets(dev, &dsai, s26));
        VkDescriptorImageInfo dii[2] = {{nearest, viewF, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                        {nearest, viewZ2, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet wr[2] = {};
        for (int k = 0; k < 2; ++k) {
            wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[k].dstSet = s26[k];
            wr[k].descriptorCount = 1;
            wr[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wr[k].pImageInfo = &dii[k];
        }
        vkUpdateDescriptorSets(dev, 2, wr, 0, nullptr);
        cur = Draw{p26, p26b, pl26, s26, 2, vb26, VK_SHADER_STAGE_VERTEX_BIT, 64, identity};
        CHECK(render(img));
        bool smooth26 = smoothMode;  // test.bat configures smooth=...26:0.0 in smooth mode
        for (uint32_t row = 0; row < H; ++row) {
            bool smoothRow = smooth26 && row != 1;
            bool ok = true;
            std::set<int> ramp;
            for (uint32_t x = 0; x < W; ++x) {
                int r = img[(row * W + x) * 4], a = img[(row * W + x) * 4 + 3];
                if (gaussEdgeOk(row, x)) continue;
                bool discarded = x >= 32 && x < 48;  // texel 2: depth 255
                ok &= a == (discarded ? 0 : 255);    // coverage decided exactly as with NEAREST
                int nearR = discarded || x < 16 ? 0 : 255;
                if (!smoothRow) ok &= r == nearR;
                else if (x < 8) ok &= r == 0;
                else if (x < 24) ramp.insert(r);
                else ok &= r == nearR;  // next to the discarded texel: stays white, no fringe
            }
            if (smoothRow) ok &= ramp.size() > 2;
            std::string s;
            for (uint32_t x = 0; x < 64; x += 4) s += std::to_string(img[(row * W + x) * 4]) + " ";
            failures += !ok;
            printf("%-14s row %u (%s): R x=0..60: %s A(x=31)=%d A(x=32)=%d A(x=48)=%d -> %s\n", "5 #26 object", row,
                   row == 1 ? "other shader " : "target shader", s.c_str(), img[(row * W + 31) * 4 + 3],
                   img[(row * W + 32) * 4 + 3], img[(row * W + 48) * 4 + 3], ok ? "ok" : "FAIL");
        }

        // Pass 6: fringe test for #26. Colour white|black|black(a=20)|white, depth 0|255|0|0: texel 1 is
        // discarded by depth, texel 2 by the alpha test. Every visible pixel must stay pure white.
        VkDescriptorSet s26f[2];
        CHECK(vkAllocateDescriptorSets(dev, &dsai, s26f));
        dii[0].imageView = viewE;
        dii[1].imageView = viewZ;
        wr[0].dstSet = s26f[0];
        wr[1].dstSet = s26f[1];
        vkUpdateDescriptorSets(dev, 2, wr, 0, nullptr);
        cur.sets = s26f;
        CHECK(render(img));
        checkFringe("6 #26 fringe", [](uint32_t x) { return x < 16 || x >= 48; });

        // Pass 8: premultiplied edge with #26. Colour white | (128,128,128,128) | clear | clear, depth 0|0|255|0.
        // Alpha / coverage in every row: 255 for x < 16, 128 for x = 16..31, discarded (0) after. Colour: the
        // smoothed rows must match the nearest row 1 (#26 multiplies by a tint of ~1.031, so white at half
        // alpha is 132, not 128). Averaging the premultiplied colours as if they were
        // straight would give up to 215 here: a rim brighter than the sprite.
        VkDescriptorSet s26g[2];
        CHECK(vkAllocateDescriptorSets(dev, &dsai, s26g));
        dii[0].imageView = viewG;
        dii[1].imageView = viewZ2;
        wr[0].dstSet = s26g[0];
        wr[1].dstSet = s26g[1];
        vkUpdateDescriptorSets(dev, 2, wr, 0, nullptr);
        cur.sets = s26g;
        CHECK(render(img));
        // corner_alpha with #26: the drawn pixels' alpha is the kept corners' bilinear alpha (255 to 128 between the
        // first two texel centres, x = 8..23), the colour the same tinted white at that alpha
        const bool cornerA26 = outlineMode && !softMode && [&] {
            char ini[MAX_PATH], b[256];
            snprintf(ini, sizeof ini, "%s\\reticulayer.ini", argv[1]);
            GetPrivateProfileStringA("test", "corner_alpha", "", b, sizeof b, ini);
            char* ctx = nullptr;
            for (char* t = strtok_s(b, " ,;\t", &ctx); t; t = strtok_s(nullptr, " ,;\t", &ctx))
                if (atoi(*t == '#' ? t + 1 : t) == 26) return true;
            return false;
        }();
        // hole_fill with #26: a translucent pixel stores a + 3/255 (1 - a) as alpha, the colour stays (spvpatch.h
        // Rule::holeMark)
        const bool hole26 = holeAnyRun && [&] {
            char ini[MAX_PATH], b[256];
            snprintf(ini, sizeof ini, "%s\\reticulayer.ini", argv[1]);
            GetPrivateProfileStringA("test", "hole_fill", "", b, sizeof b, ini);
            char* ctx = nullptr;
            for (char* t = strtok_s(b, " ,;\t", &ctx); t; t = strtok_s(nullptr, " ,;\t", &ctx))
                if (atoi(*t == '#' ? t + 1 : t) == 26) return true;
            return false;
        }();
        auto guardA = [&](float a255) { return hole26 && a255 < 254.5f ? a255 + 3.0f * (255.0f - a255) / 255.0f : a255; };
        for (uint32_t row = 0; row < H; ++row) {
            bool ok = true;
            int maxOver = 0;
            for (uint32_t x = 0; x < W; ++x) {
                int r = img[(row * W + x) * 4], a = img[(row * W + x) * 4 + 3];
                if (gaussEdgeOk(row, x)) continue;
                int wantA = x < 16 ? 255 : x < 32 ? 128 : 0;
                if (row != 1 && wantA > 0) wantA = (int)lroundf(guardA((float)wantA));
                int nearR = img[(1 * W + x) * 4];
                if (cornerA26 && row != 1 && x < 32) {
                    float px = (x + 0.5f) / W * 4 - 0.5f, f = px < 0 ? 0 : px > 1 ? 1 : px;
                    int cA = (int)lroundf(255 * (1 - f) + 128 * f), cR = (int)lroundf(fminf(255.0f, cA * 132.0f / 128.0f));
                    cA = (int)lroundf(guardA(255 * (1 - f) + 128 * f));
                    ok &= abs(a - cA) <= 1 && abs(r - cR) <= 2;
                    maxOver = r - cR > maxOver ? r - cR : maxOver;
                    continue;
                }
                ok &= a == wantA && abs(r - nearR) <= 1 && (x < 32 || r == 0);
                maxOver = r - a > maxOver ? r - a : maxOver;
            }
            std::string s;
            for (uint32_t x = 8; x < 40; x += 4)
                s += std::to_string(img[(row * W + x) * 4]) + "/" + std::to_string(img[(row * W + x) * 4 + 3]) + " ";
            failures += !ok;
            printf("%-14s row %u (%s): R/A x=8..36: %s R above A by %d -> %s\n", "8 premultiplied", row,
                   row == 1 ? "other shader " : "target shader", s.c_str(), maxOver, ok ? "ok" : "FAIL");
        }

        // Shader-independent checks against row 1 (the unrecognised, never patched copy), for shaders whose
        // exact output colour is not known (#27 lights its colour). Alpha must always match row 1.
        // checkSame: every pixel matches row 1 (fringe tests: all visible texels are the same colour).
        // checkRamp: smooth rows ramp over x = 8..23 (between texels 0 and 1) and match row 1 elsewhere,
        //            i.e. the texel discarded at x = 32..47 adds no colour next to it; other modes match row 1.
        auto rowLine = [&](uint32_t row) {
            std::string s;
            for (uint32_t x = 0; x < 64; x += 4) s += std::to_string(img[(row * W + x) * 4]) + " ";
            return s;
        };
        auto px = [&](uint32_t row, uint32_t x, int c) { return (int)img[(row * W + x) * 4 + c]; };
        auto checkSame = [&](const char* pass) {
            for (uint32_t row = 0; row < H; row += 2) {
                bool ok = true;
                for (uint32_t x = 0; x < W; ++x)
                    ok &= px(row, x, 3) == px(1, x, 3) && abs(px(row, x, 0) - px(1, x, 0)) <= 1;
                failures += !ok;
                printf("%-14s row %u: R x=0..60: %s (row 1: %s) -> %s\n", pass, row, rowLine(row).c_str(),
                       rowLine(1).c_str(), ok ? "ok" : "FAIL");
            }
        };
        auto checkRamp = [&](const char* pass, bool smooth) {
            for (uint32_t row = 0; row < H; row += 2) {
                bool ok = true;
                std::set<int> ramp;
                for (uint32_t x = 0; x < W; ++x) {
                    if (gaussEdgeOk(row, x)) continue;
                    ok &= px(row, x, 3) == px(1, x, 3);
                    ok &= (x >= 32 && x < 48) == (px(1, x, 3) == 0);  // texel 2 discarded, the rest drawn
                    if (smooth && x >= 8 && x < 24) ramp.insert(px(row, x, 0));
                    else ok &= abs(px(row, x, 0) - px(1, x, 0)) <= 1;
                }
                if (smooth) ok &= ramp.size() > 2;
                failures += !ok;
                printf("%-14s row %u: R x=0..60: %s (row 1: %s) -> %s\n", pass, row, rowLine(row).c_str(),
                       rowLine(1).c_str(), ok ? "ok" : "FAIL");
            }
        };
        auto setPair = [&](VkDescriptorSet* s2, VkImageView colour, VkImageView second) -> VkResult {
            VkResult r = vkAllocateDescriptorSets(dev, &dsai, s2);
            if (r) return r;
            dii[0].imageView = colour;
            dii[1].imageView = second;
            wr[0].dstSet = s2[0];
            wr[1].dstSet = s2[1];
            vkUpdateDescriptorSets(dev, 2, wr, 0, nullptr);
            return VK_SUCCESS;
        };

        // Passes 9 and 10: #27 and #28 (object variants, same discard tests as #26) with #30.
        // Fringe (colour white|black|black a=20|white, depth 0|255|0|0) and ramp (colour black|white|white|white,
        // depth 0|0|255|0). test.bat smooths them in smooth mode.
        if (argc > 13) {
            VkDescriptorSet sFr[2], sRa[2], sFr31[2], sRa31[2];
            CHECK(setPair(sFr, viewE, viewZ));
            CHECK(setPair(sRa, viewF, viewZ2));
            for (int k = 0; k < 2; ++k) {
                std::vector<uint32_t> f = ReadSpv(argv[10 + k]);
                if (f.empty()) {
                    printf("FAIL reading %s\n", argv[10 + k]);
                    return 1;
                }
                std::vector<uint32_t> fb2 = f;
                fb2[2] ^= 1;
                VkShaderModule mA, mB;
                smci.codeSize = f.size() * 4;
                smci.pCode = f.data();
                CHECK(vkCreateShaderModule(dev, &smci, nullptr, &mA));
                smci.pCode = fb2.data();
                CHECK(vkCreateShaderModule(dev, &smci, nullptr, &mB));
                st[0].module = m30;
                st[1].module = mA;
                VkPipeline pA, pB;
                CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pA));
                st[1].module = mB;
                CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pB));
                cur = Draw{pA, pB, pl26, sFr, 2, vb26, VK_SHADER_STAGE_VERTEX_BIT, 64, identity};
                CHECK(render(img));
                checkSame(k == 0 ? "9 #27 fringe" : "10 #28 fringe");
                cur.sets = sRa;
                CHECK(render(img));
                checkRamp(k == 0 ? "9 #27 ramp" : "10 #28 ramp", smoothMode);
            }

            // The game's #30/#23 (speech bubbles and their icons: one texture, discard if alpha <= 0, #21's keep
            // rule). Compile only: test.bat checks that it is patched and twinned.
            if (argc > 14) {
                std::vector<uint32_t> f23 = ReadSpv(argv[14]);
                if (f23.empty()) {
                    printf("FAIL reading #23\n");
                    return 1;
                }
                VkShaderModule m23;
                smci.codeSize = f23.size() * 4;
                smci.pCode = f23.data();
                CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m23));
                st[0].module = m30;
                st[1].module = m23;
                VkPipeline p23;
                CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p23));
                printf("game pipeline #30/#23 created\n");
                if (fsrMode) {  // a redrawn speech bubble instead of its filter
                    VkBuffer rows[3];
                    for (int row = 0; row < 3; ++row) {
                        for (int k = 0; k < 6; ++k) q[k].uv[1] = rowV[row] + 0.001f;  // (at a row boundary of the drawing otherwise)
                        void* ptr;
                        CHECK(makeBuffer(sizeof q, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &rows[row], &ptr));
                        memcpy(ptr, q, sizeof q);
                    }
                    if (pictureCheck("picture.bin3", "23 bubble", p23, p23, pl26, vb26, rows, 263 / 255.0f, 259 / 255.0f)) return 1;  // (as #23 does)
                }
            }

            // Pass 11: the game's #32/#31 (terrain). Colour in set 0, R8_UINT in set 1: a texel is discarded
            // when its value % 256 == 255. Fringe: colour white|black|white|white with 0|255|0|0 (texel 1
            // discarded): visible pixels pure white. Ramp: colour black|white|white|white with 0|0|255|0.
            std::vector<uint32_t> v32 = ReadSpv(argv[12]), f31 = ReadSpv(argv[13]);
            if (v32.empty() || f31.empty()) {
                printf("FAIL reading #32/#31\n");
                return 1;
            }
            std::vector<uint32_t> f31b = f31;
            f31b[2] ^= 1;
            VkShaderModule m32, m31, m31b;
            smci.codeSize = v32.size() * 4;
            smci.pCode = v32.data();
            CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m32));
            smci.codeSize = f31.size() * 4;
            smci.pCode = f31.data();
            CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m31));
            smci.pCode = f31b.data();
            CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m31b));
            // #32 inputs: vec3 position, vec4 colour, vec2 uv, vec4 + vec4 depth levels
            struct V31 {
                float pos[3], col[4], uv[2], za[4], zb[4];
            };
            V31 q31[6];
            for (int k = 0; k < 6; ++k)
                q31[k] = V31{{quad[k].pos[0], quad[k].pos[1], 0}, {1, 1, 1, 1}, {quad[k].uv[0], 0.5f}, {0, 0, 0, 0},
                             {0, 0, 0, 0}};
            VkBuffer vb31;
            void* vb31Ptr;
            CHECK(makeBuffer(sizeof q31, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb31, &vb31Ptr));
            memcpy(vb31Ptr, q31, sizeof q31);
            VkVertexInputBindingDescription vib5{0, sizeof(V31), VK_VERTEX_INPUT_RATE_VERTEX};
            VkVertexInputAttributeDescription via5[5] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
                                                         {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12},
                                                         {2, 0, VK_FORMAT_R32G32_SFLOAT, 28},
                                                         {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 36},
                                                         {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 52}};
            vis.pVertexBindingDescriptions = &vib5;
            vis.vertexAttributeDescriptionCount = 5;
            vis.pVertexAttributeDescriptions = via5;
            st[0].module = m32;
            st[1].module = m31;
            VkPipeline p31, p31b;
            CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p31));
            st[1].module = m31b;
            CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p31b));
            CHECK(setPair(sFr31, viewD, viewU));
            CHECK(setPair(sRa31, viewF, viewU2));
            cur = Draw{p31, p31b, pl26, sFr31, 2, vb31, VK_SHADER_STAGE_VERTEX_BIT, 64, identity};
            CHECK(render(img));
            checkFringe("11 #31 fringe", [](uint32_t x) { return x < 16 || x >= 32; });
            cur.sets = sRa31;
            CHECK(render(img));
            checkRamp("11 #31 ramp", smoothMode);
        }

        // Pass 14: 2D outline test for #26: white colour, the corner texel discarded by depth (255).
        // Newly covered pixels must pass #26's own depth test (the patched depth read takes R's texel)
        // and stay pure white.
        {
            VkBuffer rowVb26[3];
            for (int row = 0; row < 3; ++row) {
                V26 q[6];
                for (int k = 0; k < 6; ++k)
                    q[k] = V26{{quad[k].pos[0], quad[k].pos[1], 0}, {1, 1, 1, 1}, {quad[k].uv[0], rowV[row]}, {0, 0}};
                void* ptr;
                CHECK(makeBuffer(sizeof q, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &rowVb26[row], &ptr));
                memcpy(ptr, q, sizeof q);
            }
            VkDescriptorSet sK[2];
            CHECK(setPair(sK, viewK, viewKZ));
            const VkPipeline both[2] = {p26, p26b};
            for (int k = 0; k < 2; ++k) {
                cur = Draw{both[k], both[k], pl26, sK, 2, vb26, VK_SHADER_STAGE_VERTEX_BIT, 64, identity, rowVb26};
                CHECK(render(img));
                check2D(k == 0 ? "14 #26 tgt" : "14 #26 unp", tCorner, outlineMode && k == 0, true);
            }
        }
    }

    // Pass 7: fringe test for the game's #29/#22 (walls). Colour white|black|white|white (all opaque),
    // mask 255|0|255|255: texel 1 is discarded by the mask. Every visible pixel must stay pure white.
    if (argc > 9) {
        std::vector<uint32_t> v29 = ReadSpv(argv[5]), f22 = ReadSpv(argv[9]);
        std::vector<uint32_t> f22b = f22;
        f22b[2] ^= 1;
        VkShaderModule m29, m22, m22b;
        smci.codeSize = v29.size() * 4;
        smci.pCode = v29.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m29));
        smci.codeSize = f22.size() * 4;
        smci.pCode = f22.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m22));
        smci.pCode = f22b.data();
        CHECK(vkCreateShaderModule(dev, &smci, nullptr, &m22b));
        VkDescriptorSetLayout two[2] = {dsl, dsl};
        VkPushConstantRange pcr4{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 80};
        plci.setLayoutCount = 2;
        plci.pSetLayouts = two;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr4;
        VkPipelineLayout pl22;
        CHECK(vkCreatePipelineLayout(dev, &plci, nullptr, &pl22));
        // #29 inputs: vec3 position, vec3 world position, vec4 ambient, vec2 uv, vec2 depth, vec4 light 1, vec4 light 2
        struct V22 {
            float pos[3], wpos[3], amb[4], uv[2], z[2], l1[4], l2[4];
        };
        V22 q[6];
        for (int k = 0; k < 6; ++k)
            q[k] = V22{{quad[k].pos[0], quad[k].pos[1], 0}, {0, 0, 0}, {1, 1, 1, 1}, {quad[k].uv[0], 0.5f}, {0, 0},
                       {0, 0, 0, 0}, {0, 0, 0, 0}};
        VkBuffer vb22;
        void* vb22Ptr;
        CHECK(makeBuffer(sizeof q, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb22, &vb22Ptr));
        memcpy(vb22Ptr, q, sizeof q);
        VkVertexInputBindingDescription vib4{0, sizeof(V22), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription via4[7] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},     {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12},
            {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 24}, {3, 0, VK_FORMAT_R32G32_SFLOAT, 40},
            {4, 0, VK_FORMAT_R32G32_SFLOAT, 48},       {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 56},
            {6, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 72}};
        vis.pVertexBindingDescriptions = &vib4;
        vis.vertexAttributeDescriptionCount = 7;
        vis.pVertexAttributeDescriptions = via4;
        st[0].module = m29;
        st[1].module = m22;
        gpci.layout = pl22;
        VkPipeline p22, p22b;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p22));
        st[1].module = m22b;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &p22b));

        VkDescriptorSet s22[2];
        VkDescriptorSetAllocateInfo dsai2{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dsai2.descriptorPool = pool;
        dsai2.descriptorSetCount = 2;
        dsai2.pSetLayouts = two;
        CHECK(vkAllocateDescriptorSets(dev, &dsai2, s22));
        VkDescriptorImageInfo dii2[2] = {{nearest, viewD, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                         {nearest, viewM, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet wr2[2] = {};
        for (int k = 0; k < 2; ++k) {
            wr2[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr2[k].dstSet = s22[k];
            wr2[k].descriptorCount = 1;
            wr2[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wr2[k].pImageInfo = &dii2[k];
        }
        vkUpdateDescriptorSets(dev, 2, wr2, 0, nullptr);
        // Push constants: identity matrix, then (near, far, exponent) of the light falloff = (0, 1, 1).
        static const float push22[20] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 1, 0};
        cur = Draw{p22, p22b, pl22, s22, 2, vb22, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 80, push22};
        CHECK(render(img));
        checkFringe("7 #22 fringe", [](uint32_t x) { return x < 16 || x >= 32; }, softMode);

        // Pass 15: 2D outline test for #22 with a 4x4 colour texture over a 2x2 mask (the shader reads the
        // colour at uv * maskSize / colourSize, i.e. its top-left 2x2, which is white; the rest is black).
        // The masked corner must be cut like the model says, and no black may come in at the edges.
        {
            VkBuffer rowVb22[3];
            for (int row = 0; row < 3; ++row) {
                V22 q2[6];
                for (int k = 0; k < 6; ++k)
                    q2[k] = V22{{quad[k].pos[0], quad[k].pos[1], 0}, {0, 0, 0}, {1, 1, 1, 1}, {quad[k].uv[0], rowV[row]},
                                {0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
                void* ptr;
                CHECK(makeBuffer(sizeof q2, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &rowVb22[row], &ptr));
                memcpy(ptr, q2, sizeof q2);
            }
            VkDescriptorSet sC[2];
            CHECK(vkAllocateDescriptorSets(dev, &dsai2, sC));
            dii2[0].imageView = viewC44;
            dii2[1].imageView = viewM2;
            wr2[0].dstSet = sC[0];
            wr2[1].dstSet = sC[1];
            vkUpdateDescriptorSets(dev, 2, wr2, 0, nullptr);
            const VkPipeline both[2] = {p22, p22b};
            for (int k = 0; k < 2; ++k) {
                cur = Draw{both[k], both[k], pl22, sC, 2, vb22, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           80, push22, rowVb22};
                keepMarks = (seam22 || hole22) && k == 0;
                CHECK(render(img));
                keepMarks = false;
                check2D(k == 0 ? "15 #22 tgt" : "15 #22 unp", tCorner, outlineMode && k == 0, true, softMode && k == 0, seam22 && k == 0,
                        hole22 && k == 0);
            }
            if (hole22) {
                failures += holeMk == 0;
                printf("%-15s %d opaque magnified pixels carry the hole mark 252 (> 0) -> %s\n", "15 #22 hole", holeMk,
                       holeMk ? "ok" : "FAIL");
            }
            if (holeAnyRun) {
                failures += holeSeen == 0;
                printf("%-15s %d hole-marked pixels read as alpha 255 in the other passes (> 0) -> %s\n", "hole marks", holeSeen,
                       holeSeen ? "ok" : "FAIL");
            }
            if (seam22) {
                const bool ok = seamR > 0 && seamL > 0 && seamBad == 0;
                failures += !ok;
                printf("%-15s %d right-end and %d left-end pixels marked in the alpha, %d with a wrong mark (> 0, > 0, 0) -> %s\n", "15 #22 seam",
                       seamR, seamL, seamBad, ok ? "ok" : "FAIL");
                // the same draw with its texture mirrored: the same picture mirrored, and its marks name the ends on
                // screen, so right (254) and left (253) change places
                std::vector<uint8_t> plain, mirrored;
                VkBuffer mirVb22[3];
                for (int row = 0; row < 3; ++row) {
                    V22 q2[6];
                    for (int k = 0; k < 6; ++k)
                        q2[k] = V22{{quad[k].pos[0], quad[k].pos[1], 0}, {0, 0, 0}, {1, 1, 1, 1}, {1 - quad[k].uv[0], rowV[row]},
                                    {0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
                    void* ptr;
                    CHECK(makeBuffer(sizeof q2, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &mirVb22[row], &ptr));
                    memcpy(ptr, q2, sizeof q2);
                }
                keepMarks = true;
                cur = Draw{p22, p22, pl22, sC, 2, vb22, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 80, push22, rowVb22};
                CHECK(render(plain));
                cur.rowVb = mirVb22;
                CHECK(render(mirrored));
                keepMarks = false;
                int mirN = 0, mirBad = 0;
                for (uint32_t y = 0; y < H; ++y)
                    for (uint32_t x = 0; x < W; ++x) {
                        const int a = plain[(y * W + x) * 4 + 3], m = mirrored[(y * W + W - 1 - x) * 4 + 3];
                        const bool mark = a == 253 || a == 254;
                        mirN += mark;
                        mirBad += mark ? m != 253 + 254 - a : m == 253 || m == 254;
                    }
                const bool mirOk = mirN > 0 && mirBad == 0;
                failures += !mirOk;
                printf("%-15s %d marked pixels, %d wrong when the draw is mirrored (> 0, 0) -> %s\n", "15 #22 mirror", mirN, mirBad,
                       mirOk ? "ok" : "FAIL");
            }
            if (seamAnyRun) {
                failures += seamSeen == 0;
                printf("%-15s %d marked pixels read as alpha 255 in the other passes (> 0) -> %s\n", "seam marks", seamSeen,
                       seamSeen ? "ok" : "FAIL");
            }

            // Pass 16: #22 depth. Pass 15's draw into a colour + D32F target (depth test and write,
            // LESS_OR_EQUAL, cleared to 1), with depth z = 0.25 + 0.25 * u along each row. Drawn pixels must
            // write z; with soften, soft edge pixels z + (1 - ramp) * (4 * fwidth(z) + 0.002) (the built-in
            // depth bias); every other pixel stays 1.
            {
                VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
                ic.imageType = VK_IMAGE_TYPE_2D;
                ic.format = VK_FORMAT_D32_SFLOAT;
                ic.extent = {W, H, 1};
                ic.mipLevels = ic.arrayLayers = 1;
                ic.samples = VK_SAMPLE_COUNT_1_BIT;
                ic.tiling = VK_IMAGE_TILING_OPTIMAL;
                ic.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                VkImage dimg;
                CHECK(vkCreateImage(dev, &ic, nullptr, &dimg));
                VkMemoryRequirements mr;
                vkGetImageMemoryRequirements(dev, dimg, &mr);
                VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
                ma.allocationSize = mr.size;
                ma.memoryTypeIndex = memType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
                VkDeviceMemory dmem;
                CHECK(vkAllocateMemory(dev, &ma, nullptr, &dmem));
                CHECK(vkBindImageMemory(dev, dimg, dmem, 0));
                VkImageViewCreateInfo dvci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                dvci.image = dimg;
                dvci.viewType = VK_IMAGE_VIEW_TYPE_2D;
                dvci.format = VK_FORMAT_D32_SFLOAT;
                dvci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
                VkImageView dview;
                CHECK(vkCreateImageView(dev, &dvci, nullptr, &dview));

                VkAttachmentDescription atts[2] = {att, att};
                atts[1].format = VK_FORMAT_D32_SFLOAT;
                VkAttachmentReference dref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
                VkSubpassDescription sub2 = sub;
                sub2.pDepthStencilAttachment = &dref;
                VkSubpassDependency dep2{0, VK_SUBPASS_EXTERNAL,
                                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                         VK_ACCESS_TRANSFER_READ_BIT, 0};
                VkRenderPassCreateInfo rpci2 = rpci;
                rpci2.attachmentCount = 2;
                rpci2.pAttachments = atts;
                rpci2.pSubpasses = &sub2;
                rpci2.pDependencies = &dep2;
                VkRenderPass rp2;
                CHECK(vkCreateRenderPass(dev, &rpci2, nullptr, &rp2));
                VkImageView fbv[2] = {viewT, dview};
                VkFramebufferCreateInfo fci2 = fci;
                fci2.renderPass = rp2;
                fci2.attachmentCount = 2;
                fci2.pAttachments = fbv;
                VkFramebuffer fb2;
                CHECK(vkCreateFramebuffer(dev, &fci2, nullptr, &fb2));
                VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
                dss.depthTestEnable = dss.depthWriteEnable = VK_TRUE;
                dss.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
                VkGraphicsPipelineCreateInfo g2 = gpci;
                st[1].module = m22;
                g2.pStages = st;
                g2.renderPass = rp2;
                g2.pDepthStencilState = &dss;
                VkPipeline p22d;
                CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &g2, nullptr, &p22d));

                VkBuffer rowZ[3];
                for (int row = 0; row < 3; ++row) {
                    V22 q3[6];
                    for (int k = 0; k < 6; ++k)
                        q3[k] = V22{{quad[k].pos[0], quad[k].pos[1], 0}, {0, 0, 0}, {1, 1, 1, 1}, {quad[k].uv[0], rowV[row]},
                                    {0.25f + 0.25f * quad[k].uv[0], 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
                    void* ptr;
                    CHECK(makeBuffer(sizeof q3, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &rowZ[row], &ptr));
                    memcpy(ptr, q3, sizeof q3);
                }
                CHECK(vkBeginCommandBuffer(cb, &cbbi));
                VkClearValue cv[2] = {};
                cv[1].depthStencil = {1.0f, 0};
                VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
                rpbi.renderPass = rp2;
                rpbi.framebuffer = fb2;
                rpbi.renderArea = {{0, 0}, {W, H}};
                rpbi.clearValueCount = 2;
                rpbi.pClearValues = cv;
                vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl22, 0, 2, sC, 0, nullptr);
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p22d);
                vkCmdPushConstants(cb, pl22, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 80, push22);
                for (uint32_t row = 0; row < H; ++row) {
                    VkDeviceSize off = 0;
                    vkCmdBindVertexBuffers(cb, 0, 1, &rowZ[row], &off);
                    VkViewport vp{0, (float)row, (float)W, 1, 0, 1};
                    VkRect2D sc{{0, (int32_t)row}, {W, 1}};
                    vkCmdSetViewport(cb, 0, 1, &vp);
                    vkCmdSetScissor(cb, 0, 1, &sc);
                    vkCmdDraw(cb, 6, 1, 0, 0);
                }
                vkCmdEndRenderPass(cb);
                VkBufferImageCopy dbic{};
                dbic.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
                dbic.imageExtent = {W, H, 1};
                vkCmdCopyImageToBuffer(cb, dimg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &dbic);
                CHECK(vkEndCommandBuffer(cb));
                CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
                CHECK(vkDeviceWaitIdle(dev));
                const float* dz = (const float*)readPtr;
                const float biasPx = 4.0f, biasAbs = 0.002f, fwz = 0.25f / W;
                for (uint32_t row = 0; row < H; ++row) {
                    bool ok = true;
                    std::string pat;
                    for (uint32_t x = 0; x < W; ++x) {
                        bool drawn, d2;
                        int ea, ea2;
                        float cov, cl, cr, u = (x + 0.5f) / W, z = 0.25f + 0.25f * u, d = dz[row * W + x];
                        float bilC = 0;
                        const float sg = softMode ? gaussSig : 0;
                        model(tCorner, u, rowV[row], outlineMode, &drawn, &ea, &cov, sg, &bilC);
                        model(tCorner, ((x & ~1u) + 0.5f) / W, rowV[row], outlineMode, &d2, &ea2, &cl, sg);
                        model(tCorner, ((x | 1u) + 0.5f) / W, rowV[row], outlineMode, &d2, &ea2, &cr, sg);
                        pat += d >= 1.0f ? '.' : fabsf(d - z) < 1e-5f ? 'z' : d > z ? 'b' : '!';
                        if (outlineMode && fabsf(cov - 0.5f) < 1e-3f) continue;
                        if (drawn) {
                            // end_bias: z grows with u, so the near end is the first column, the far end the last
                            bool endCol = endMode && x == 0;
                            float e = endCol ? biasPx * fwz + biasAbs : 0.0f;
                            ok &= fabsf(d - (z + e)) < 1e-5f + 0.02f * e;
                        } else if (softMode && bilC > 0) {
                            float fw = fabsf(cr - cl), k = (cov - 0.5f) / (fw > 1e-6f ? fw : 1e-6f) + 1;
                            k = k < 0 ? 0 : k > 1 ? 1 : k;
                            float want = z + (1 - k) * (biasPx * fwz + biasAbs);
                            if (k > 0.01f) ok &= fabsf(d - want) < 1e-5f + 0.02f * (want - z);
                            else if (k == 0) ok &= d == 1.0f;
                        } else {
                            ok &= d == 1.0f;
                        }
                    }
                    failures += !ok;
                    printf("%-15s v=%.3f %s %s -> %s\n", "16 #22 depth", rowV[row],
                           softMode ? "soft   " : outlineMode ? "outline" : "nearest", pat.c_str(), ok ? "ok" : "FAIL");
                }
            }
        }
    }

    vkDestroyDevice(dev, nullptr);
    vkDestroyInstance(inst, nullptr);
    printf(failures ? "FAILED (%d rows)\n" : "PASS\n", failures);
    return failures ? 1 : 0;
}
