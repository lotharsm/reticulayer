// rl_config.h: reticulayer.ini (LoadConfig), the built-in defaults and each feature's state.
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// Filter override configuration (reticulayer.ini next to the DLL), read when the device is created.
//   smooth=<shader>:<set>.<binding>  the shader is patched (spvpatch.h): alpha-weighted bilinear colour,
//                                    nearest alpha, for cut-out sprites
struct FilterTarget {
    int frag;
    uint32_t set, binding;
};
static std::vector<FilterTarget> g_targets;
static volatile bool g_ovOn = false;
static bool g_ovAny = false;  // the override has something to switch (smooth=, edge_aa= or upscale=): Ctrl+F11 works
static std::string g_targetText = "none";
static bool g_outline[100] = {};  // outline=<shader> ...: smooth targets that also get smoother outlines
static bool g_soften[100] = {};   // soften=<shader> ...: outline plus a 1-pixel alpha ramp outside the edge
// text_redraw=: magnified text reads a twin (BuildTwin); text_redraw=1 is kRedrawFonts (glyphs redrawn from fonts),
// text_redraw=copy is kRedrawCopy (debug: the twin is a nearest copy, nothing redrawn)
enum RedrawMode { kRedrawOff = 0, kRedrawCopy = 1, kRedrawFonts = 2 };
static int g_redraw = kRedrawOff;
static float g_redrawGate = 0.15f;  // text_redraw_gate=<0..1>: how far a glyph may differ from its outline and still be redrawn
static bool g_redrawSimoleon = false;  // text_redraw_simoleon= (built in 1): the game's Simoleon ('$') from its own outline
static bool g_picRedraw = false;  // ui_redraw= (built in 1): known UI pictures drawn from shapes (picredraw.h), catalog icons (catalog.h)
static const uint32_t kRedrawMaxScale = 8;
// scales (text twins, panel twins) are fixed point: kQ per 1x. Whole scales are k * kQ; a fractional one is the
// measured scale rounded to 1/kQ (the game keeps fullscreen modes at whole scales: 1364x768 on 4K renders 4092x2304 at 3x). Twins are made from kMinScale up.
static const uint32_t kQ = 1000;
static const float kMinScale = 1.25f;
static inline float QS(uint32_t q) { return q / (float)kQ; }
static inline bool QWhole(uint32_t q) { return q % kQ == 0; }
static std::string QStr(uint32_t q) {
    char b[24];
    snprintf(b, sizeof b, "%g", q / (double)kQ);
    return b;
}
// n texels at scale q (whole scales: exactly n * k; the text twins' size, as tr::Scaled)
static uint32_t QScaled(uint32_t n, uint32_t q) { return QWhole(q) ? n * (q / kQ) : (uint32_t)lroundf(n * QS(q)); }
// a measured scale as q: whole when within 0.02 of one, else rounded to 1/kQ; 0 = below kMinScale or above the max
static uint32_t ScaleQ(float m) {
    const uint32_t k = (uint32_t)lroundf(m);
    const uint32_t q = fabsf(m - k) < 0.02f ? k * kQ : (uint32_t)lroundf(m * kQ);
    return q >= kMinScale * kQ && q <= kRedrawMaxScale * kQ ? q : 0;
}
// text_redraw=: twins of font atlases, one per UI scale (see MakeTwin, BuildTwin)
struct AtlasTwin {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkBuffer stage = VK_NULL_HANDLE;  // its upload's staging buffer
    VkDeviceMemory stageMem = VK_NULL_HANDLE;
    uint32_t w = 0, h = 0, q = 0;  // size; scale (fixed point)
    int id = -1;  // the game image's id
    VkCommandBuffer uploadCb = VK_NULL_HANDLE;  // the command buffer its upload is recorded in
    bool submitted = false;  // that command buffer has been submitted: any later recorded draw may read it
    bool withImage = false;  // uploaded right after the game's image, in its command buffer: ready whenever that image is
    uint64_t madeFrame = 0;
};
// the atlas texels as uploaded, kept for twins at scales first seen later
struct AtlasSrc {
    std::vector<uint8_t> px;  // w * h * 4, rows packed
    uint32_t w = 0, h = 0;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    int id = -1;
    uint64_t hash = 0;
    bool failed = false;  // no font matched (or another error): no twin at any scale
    const pr::Pic* pic = nullptr;  // ui_redraw=: the picture it shows (then never text)
    bool icon = false;    // ui_redraw=: an icon of the Buy or Build catalog, its drawing in g_icons
    bool font = false;    // a font was matched (text_redraw=1): its draws are text, whatever the atlas's shape
    std::set<uint32_t> tried;  // the scales a twin was attempted at
};
// redraw candidates: wider than the font-atlas rule (512+ px wide, 10:1), so that the big fonts
// (16-20 pt: message boxes, headings; atlases 5-10x as wide as high) and the 48 pt "Pause" font (487x53) are matched
// too. Glyph matching decides.
static float g_redrawAspect = 4.0f;  // text_redraw_atlas=<min aspect> (tests)
static const uint32_t kRedrawMinW = 384, kRedrawMaxH = 256;
static std::unordered_map<uint64_t, std::vector<AtlasTwin>> g_twins;  // game image -> its twins (one per scale)
static std::unordered_map<uint64_t, AtlasSrc> g_atlasSrc;             // game image -> its texels
// ui_redraw=: the drawings of catalog icons (catalog.h) by content (AtlasSrc::hash) and scale, made once for all the
// game's images of an icon; those not shown for longest go once there are more than kIconBytes (IconReady)
struct IconDrawing { std::shared_ptr<ct::Job> job; uint64_t lastUse = 0; };
static std::map<std::pair<uint64_t, uint32_t>, IconDrawing> g_icons;
static const size_t kIconBytes = 32 << 20;  // about 340 icons at 3x
static std::vector<std::pair<uint64_t, uint32_t>> g_twinWant;         // (image, scale): make at the next command buffer start
// resources of the layer's own that recorded work may still read are destroyed this many presents later (Reap)
static const uint64_t kGraveFrames = 120;
// destroys what is due in a grave list of (frame from which it may be destroyed, resources)
template <class G, class F>
static void Reap(G& grave, uint64_t frame, F&& destroy) {
    for (size_t i = 0; i < grave.size();)
        if (frame >= grave[i].first) {
            destroy(grave[i].second);
            grave[i] = grave.back();
            grave.pop_back();
        } else
            ++i;
}
// takes the value stored for key out of the map (a null value if there is none)
template <class M>
static typename M::mapped_type Take(M& m, uint64_t key) {
    auto it = m.find(key);
    if (it == m.end()) return {};
    typename M::mapped_type v = it->second;
    m.erase(it);
    return v;
}
static std::vector<std::pair<uint64_t, AtlasTwin>> g_twinGrave;  // (frame from which it may be destroyed, resources)
static std::vector<std::pair<uint64_t, Shadow>> g_shadowGrave;  // shadow sets replaced at a refill (FillShadow)
static uint64_t g_twinDraws = 0, g_twinsMade = 0, g_picDraws = 0, g_bigFontDraws = 0;  // big fonts: text draws outside the size rule
static uint64_t g_picFiltered = 0;  // ui_redraw=: magnified draws of a known picture that did not read its twin (filtered)
static uint64_t g_noFontN = 0, g_noFontMs = 0;  // candidates no font matched, and the time spent on them
static std::map<uint32_t, uint64_t> g_twinDrawsAt;       // draws through a twin, per scale
static std::map<int, uint64_t> g_textScaleDraws;          // magnified text draws per measured scale (x100), twin or not
static uint32_t g_lastScale = 0;                          // the last scale measured, q (for twins made at upload)
static std::vector<std::string> g_deferLog;               // lines built under g_st, logged at the next submit or present (FlushDeferLog)
static const uint32_t kTwinShadowKey = 0x80000000u;  // SetInfo::shadows key of the twin copy | scale
// panel_scale=1: small UI render targets (tooltips, dialogs, the clock panel: drawn at 1x, then shown magnified) are
// rendered into twins at the UI scale instead, and read from them (see MakeRtFb)
static int g_panelScale = 0;        // 0 = off, 1 = at the UI scale, 2 = at g_panelForceQ
static uint32_t g_panelForceQ = 0;  // panel_scale=<1.25..8> (tests): that scale, q
static uint32_t g_panelSkipW[16] = {}, g_panelSkipH[16] = {};  // panel_scale_skip=<W>x<H> ...: sizes left alone
static int g_panelSkipN = 0;
static uint32_t g_panelRemakeQ = 0;  // panel_remake=<1.25..8> (tests): drawn panels are remade at this scale
struct RtImg {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t q = 0, w = 0, h = 0;  // scale (fixed point); the game image's size
    VkImageAspectFlags aspect = 0;
    bool inited = false;  // its layout has been set (by a mirrored barrier or before its first pass)
    bool drawn = false;  // a pass has drawn into the twin
    bool bad = false;    // a pass drew into the game image itself (not redirected): its twin is not read from then on
    int id = -1;
        // a depth twin shared by every panel of its size (g_rtDepth, see RtDepthShareable); clearPending, clearV: the
    // game's last depth clear, done in the twin pass
    bool shared = false, clearPending = false;
    VkClearDepthStencilValue clearV{};
    uint64_t owner = 0;  // (the g_rtDepth record) the game image whose pass drew into it last
};
// shared depth twins: (format, usage, flags, w, h, q) -> the twin and how many panels' RtImg refer to it
static std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>, std::pair<RtImg, int>> g_rtDepth;
static uint64_t g_rtDepthMade = 0, g_rtDepthShared = 0, g_rtDepthNoClear = 0, g_rtDepthReads = 0;  // made; panels given one;
// passes that load it uncleared; panels whose depth a shader read (GetRtShadow)
struct RtFb {
    VkFramebuffer fb = VK_NULL_HANDLE;
    uint32_t q = 0, w = 0, h = 0;
    std::vector<uint64_t> imgs;            // the game images, per attachment
    std::vector<VkImageLayout> initLayouts;  // the render pass's initial layout, per attachment
};
static std::unordered_map<uint64_t, RtImg> g_rtImgs;  // game image -> its twin
static std::unordered_map<uint64_t, RtFb> g_rtFbs;    // game framebuffer -> its twin
// every small colour framebuffer of the game (twinned or not), so that all panel twins can be made again when the UI
// scale measured differs from the one they were made at (a guess from the screen height before text was measured, or
// none: at 1080 the guess is no whole scale, at 1066x600 on a 4K screen it is 3 while the game draws at 4)
struct FbCi {
    uint64_t rp = 0;
    uint32_t w = 0, h = 0;  // flags 0, layers 1: MakeRtFb takes no others
    std::vector<VkImageView> views;
};
static std::unordered_map<uint64_t, FbCi> g_rtFbCi;
static uint32_t g_rtCurQ = 0;  // the scale the last panel twin was made at (0 = none yet)
static bool g_rtStale = false;  // twins at more than one scale, or small framebuffers left at 1x for want of a scale
static uint32_t g_rtRescaleWait = 0, g_rtRescaleWant = 0;  // frames PanelQ() differed; the scale to remake them at
static uint64_t g_rtRescales = 0;
static std::vector<std::pair<uint64_t, RtImg>> g_rtImgGrave;
// game image -> its drawn twin from before the panels were made again at a new scale: read (at its own scale) until a
// pass draws into the new twin, so that a panel the game drew only once keeps its content
static std::unordered_map<uint64_t, RtImg> g_rtPrev;
static std::vector<std::pair<uint64_t, VkFramebuffer>> g_rtFbGrave;
static uint64_t g_rtFreed = 0;  // twins freed with their game images (vkDestroyImage)
static std::unordered_map<uint64_t, std::vector<VkImageLayout>> g_rpInit;  // render pass -> initial layout per attachment
static std::unordered_map<uint64_t, std::vector<VkImageLayout>> g_rpFinal;  // render pass -> final layout per attachment
static std::unordered_map<uint64_t, std::vector<VkAttachmentLoadOp>> g_rpLoad;  // render pass -> load op per attachment (colour or depth, not the stencil's)
// frame_stats=1 (debug): logs the frame rate once a second (frames, mean and worst frame time, draws per frame,
// override on/off), to measure what the filters cost.
static bool g_frameStats = false;
static int g_gpuTiming = 0;  // gpu_timing=N (debug): every N seconds one frame's GPU time per draw kind and layer pass
// sprite_cache=1: the patched shader (outline, FSR, marks) of objects (#26), walls (#22) and floors (#21) worked out
// once per texture (pair) instead of per pixel. A draw that passes SpDrawScale (whole scale 2-8, phase 0) reads a copy
// of the patched shader's result: the game's own shader with nearest samplers (set 0 the colour copy, set 1 the aux
// copy; floors have no set 1) plus the mark tail and the walls' depth biases (spvpatch::PatchSpriteRead). The copy is
// made by the bake variant (Rule::spBake) on a quad of the copy's size, at the start of the next primary command buffer
// once the draw's command buffer has been submitted: colour before the vertex colour (RGBA16 unorm), aux RG8 (the depth
// / mask texel at R, the alpha an opaque pixel stores; see Rule::spBake). Every other draw keeps the patched twin. When
// copies go: SpTouch, SpPresent.
static bool g_spCache = false;
// picture_cache=1: the same for pictures (upscale= shaders, #15) from kPicMin texels: the upscale twin's result per picture,
// scale and blending, RGBA8. The draw reads it with the game's own pipeline. The neighbourhood's screen is some 100 such
// pictures that never change.
static bool g_picCache = false;
// sprite_quick=1 (debug): the sprite shaders' short ways for empty and for opaque pixels (spvpatch::Rule::quick). Same
// image. No gain with AMD's Windows driver (RX 580: floors 1.86 -> 2.15 ms), which skips empty pixels by itself.
static int g_quick = 0;
static const uint32_t kPicMin = 64 * 64;
static uint64_t g_picCopyReads = 0;  // per report
// what a copy is of; pictures by how they are blended
enum SpKind : uint32_t { kSpObject, kSpWall, kSpFloor, kSpPremul, kSpStraight, kSpKinds };
static bool SpIsPicture(SpKind t) { return t >= kSpPremul; }
static int SpKindOf(int frag) { return frag == 26 ? kSpObject : frag == 22 ? kSpWall : frag == 21 ? kSpFloor : -1; }  // -1: no sprite cache
struct SpCopy {
    uint64_t col = 0, dep = 0;   // the colour and the depth / mask texture (0: a kind without one)
    uint32_t n = 2;              // images: 2, without a depth / mask texture 1
    uint32_t k = 0, w = 0, h = 0;  // scale; the copy's size
    VkImage img[2] = {};           // the colour copy, the aux copy
    VkDeviceMemory mem[2] = {};
    VkImageView view[2] = {};
    VkImageView src[2] = {};       // our views of the two textures (the bake reads them)
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkDescriptorSet bakeDs[2] = {}, rdDs[2] = {};  // the bake's sets 0 and 1; the read's copies of the game's sets 0 and 1
    VkDescriptorPool bakePool[2] = {}, rdPool[2] = {};
    bool rdFailed = false;
    VkCommandBuffer bakeCb = VK_NULL_HANDLE;  // the command buffer its bake is recorded in
    bool submitted = false;                   // that command buffer has been submitted: any later draw may read it
    uint64_t madeFrame = 0, lastUse = 0, bytes = 0;
};
typedef std::tuple<uint64_t, uint64_t, uint32_t, SpKind> SpKey;  // (colour texture, depth / mask texture or 0, k, kind)
static std::map<SpKey, SpCopy> g_spCopies;
struct SpWant {
    SpKey key;
    VkCommandBuffer cb;  // the command buffer of the draw that asked: the bake waits for its submit
    bool ready;
    uint64_t frame;
};
static std::vector<SpWant> g_spWant;
static std::set<SpKey> g_spWanted, g_spFailed;
static std::vector<std::pair<uint64_t, SpCopy>> g_spGrave;
static std::unordered_map<uint64_t, std::pair<uint64_t, uint32_t>> g_spUp;  // texture -> (frame of its last upload, uploads)
static std::unordered_map<uint64_t, VkShaderModule> g_spBakeModule, g_spReadModule;  // game sprite module -> variant
static std::unordered_set<uint64_t> g_spReadMarks;  // read modules with the mark tail (dual-source blending)
static std::unordered_map<uint64_t, VkPipeline> g_spReadPipe;  // game sprite pipeline -> its read twin
static VkPipeline g_spBakePipe[kSpKinds] = {};
static VkPipelineLayout g_spBakeLayout = VK_NULL_HANDLE;
static VkDescriptorSetLayout g_spBakeDsl = VK_NULL_HANDLE;
static VkRenderPass g_spRp[3] = {};  // SpRp: objects and walls, floors, pictures
static VkRenderPass& SpRp(SpKind t) { return g_spRp[SpIsPicture(t) ? 2 : t == kSpFloor ? 1 : 0]; }
static VkSampler g_spSampler = VK_NULL_HANDLE;
static VkBuffer g_spVb = VK_NULL_HANDLE;
static VkDeviceMemory g_spVbMem = VK_NULL_HANDLE;
static bool g_spVbReady = false;  // everything SpShared makes is there
// the phase gate (copy texels): a draw reads a copy only when its pixel centres sit this close to the copy's texel
// centres. It must stay well below the patched shader's tie bias (Rule::tieBiasX/Y, at least 5e-4 texel on each axis): the
// bias, not the draw's own offset, then decides every tie, in the twin and the bake alike
static const double kSpGate = 1e-4;
static uint32_t g_spSubPix = 8;  // the device's sub-pixel precision bits: positions snap to 1 / 2^bits pixel
// per report: draws that pass the shape, scale and phase checks, by their largest phase offset (copy texels): exactly 0,
// below 1e-6, below 1e-5, up to the gate
static uint64_t g_spOffN[4] = {};
static bool g_spBakeTried[kSpKinds] = {};
static uint64_t g_spBytes = 0;
// per report: sprite draws seen, read from a copy, and why the others kept the twin
enum { kSpShape, kSpFlip, kSpScale, kSpPhase, kSpRange, kSpNoDepth, kSpBig, kSpRt, kSpWait, kSpVolatile, kSpFailedKey, kSpNoSet, kSpView, kSpN };
static const char* const kSpWhy[kSpN] = {"shape", "flipped", "scale", "phase", "outside the texture", "no depth texture",
                                         "too big", "render target", "copy not ready", "uploaded often", "copy failed", "no read set", "view off scale (not read)"};
static uint64_t g_spDrawsN = 0, g_spReads = 0, g_spSkip[kSpN] = {}, g_spMade = 0, g_spMadePix = 0, g_spDropped = 0;
static uint64_t g_spReadsTotal = 0, g_spMadeTotal = 0;  // since the start (reticulayerTestSpriteCache)
static int g_spFailLogged = 0;
// reads of vertex memory: with streaming loads, with memcpy (no SSE4.1, or the mapping start not 16-byte aligned)
static uint64_t g_spReadVN[2] = {};
// the view check: in a frame whose first 8 measured sprite draws all fail on scale (and none passed), the rest of the
// frame is not read; a frame after such a frame reads only every 30th frame
static uint64_t g_spViewFrame = ~0ull;
static uint32_t g_spViewFail = 0, g_spViewOk = 0;
static bool g_spViewBad = false;
// CPU time the cache spends (ms, per report): in the draw hook, of that reading vertex memory, at command buffer starts,
// at presents, at transfers
static double g_spCpuDraw = 0, g_spCpuRead = 0, g_spCpuBegin = 0, g_spCpuPresent = 0, g_spCpuTouch = 0;
static double SpNowMs() {
    static LARGE_INTEGER f = {};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart * 1000.0 / f.QuadPart;
}
static uint64_t g_rtMade = 0, g_rtPasses = 0, g_rtReads = 0, g_rtReadsOff = 0, g_rtBarriers = 0, g_rtForeign = 0;
static uint64_t g_rtStaticVp = 0, g_rtMissed = 0, g_rtFailed = 0;  // fixed-viewport draws in twin passes; reads left on the game image
static std::map<int, uint64_t> g_rtReadScale;  // reads of twins per measured scale (x100)
static int g_rtLogged = 0, g_rtProblemLogged = 0;  // log budgets: twins made; refusals, stale twins, transfers
static uint64_t g_rtRefused = 0, g_rtBadN = 0, g_rtTransfers = 0;  // framebuffers left at 1x; twins dropped; copies etc.
static uint64_t g_rtReadBacks = 0;  // transfers that read a panel image after its twin was scaled into it (RtReadBack)
static uint64_t g_rtColClears = 0, g_rtDepthClears = 0;  // vkCmdClearColorImage / vkCmdClearDepthStencilImage repeated on twins
static float g_uiScale = 0;  // the UI scale last measured on text drawn into a full-size target (0 = none yet)
static const uint32_t kRtShadowKey = 0x40000000u;  // SetInfo::shadows key of the copy that reads panel twins
static const float g_softBiasPx = 4.0f, g_softBiasAbs = 0.002f;  // depth bias of soft pixels: pixels, absolute
// endbias=<shader> ...: outline shaders whose end pixel column stores its depth farther away (wall corners);
// end_bias=<pixels> <absolute>: the bias of the end column of the quad whose depth is nearer
static bool g_endBias[100] = {};
static float g_endBiasPx = 0.0f, g_endBiasAbs = 0.00002f;
// fsr=<shader> ...: outline shaders whose colour comes from FSR 1's edge-adaptive upscaler (EASU)
static bool g_fsr[100] = {};
// sprite_sharp: the single-pass sharpen after EASU (Rule::fsrSharp) on the fsr shaders, built in 0.25; [test]:
// the strength given
static float g_spriteSharp = 0;
// wall_gauss: the soft-edge outline of the soften shaders (walls) over the 12 fsr taps with Gauss weights, bilinear at
// isolated texels (Rule::outlineGauss); built in sigma 0.7; [test]: the sigma given
static float g_wallGauss = 0;
// The world twin: one #15 twin bound only for the 1:1 #15 copy of a full-size render target into a target that is not
// the swapchain (the game copies the finished world, one 3840x2160 target, into the frame, then draws the UI on top).
// It holds edge_aa (with edge_depth, edge_crease and seam_blend). world_any_size=1 (tests only): also targets smaller
// than 1280x720.
// edge_aa=<strength 0..1>: smoothing along long straight edges on the world copy; see spvpatch::Rule::edgeAA. The shape:
// coherence c0-c1, energy e0-e1
static float g_edgeAA = 0;
static const float kEaShape[4] = {0.6f, 0.8f, 0.0003f, 0.001f};
static bool g_eaEnergy = false;  // edge_aa_energy=1: the coherence from the energy-weighted tensor (Rule::eaEnergy)
static bool g_worldAnySize = false;
// edge_skip_1x=: where the game draws at 1x (its UI text measured at 1x on a full-size target: a 1080p screen), the world
// copy keeps the game's own pipeline: edge_aa and every filter built on it (depth edges, creases, seam_blend, hole_fill)
// and the depth copy are skipped. Tuned for the game's 2x and 3x, their reach covers too much of the 1x art (fences
// come out wide and soft). Unknown scale (no text measured yet): the filters stay.
static bool g_edgeSkip1x = false;
static uint64_t g_edSkip1xDraws = 0;
static bool EdgeSkipNow() { return g_edgeSkip1x && g_uiScale > 0 && g_uiScale < 1.25f; }  // under g_st
static uint64_t g_worldDraws = 0;
static std::unordered_map<uint64_t, VkShaderModule> g_worldModule;  // game #15 module -> world module
static std::unordered_map<uint64_t, VkPipeline> g_worldPipe;        // game #15 pipeline -> twin with the world module
// edge_depth=<strength 0..1> (with edge_aa; the shape: step, coherence c0-c1, along in px): object outlines from the world's depth, smoothed along
// the outline (spvpatch::Rule::edgeDepth). At the end of each pass into a world image (an image the world copy reads),
// its depth attachment is copied into our own image; the depth twin of the world copy reads that copy through an extra
// descriptor set after the game's (MakeDepthTwin).
// Without a copy (the first frame, an unexpected size) the world copy takes the plain world twin (edge_aa only).
static float g_edgeDepth = 0;
static const float kEdShape[4] = {0.002f, 0.4f, 0.7f, 5};
// edge_crease=<strength 0..1> [angle] (with edge_depth): creases between flat surfaces without a depth step (a wall's top and face,
// its foot on the floor), smoothed the same way (spvpatch::Rule::edgeCrease). Built in (kDefEdgeCrease).
static float g_edgeCrease = 0, g_ecAng = 0.17f;
struct WorldSrc {
    std::vector<uint32_t> code;  // the game's #15 code
    spvpatch::Rule rule;         // the world rule (edge_aa)
};
static std::unordered_map<uint64_t, WorldSrc> g_worldSrc;  // game #15 module -> its code and rule
struct PlInfo {
    std::vector<VkDescriptorSetLayout> sets;
    std::vector<VkPushConstantRange> pc;
};
static std::unordered_map<uint64_t, PlInfo> g_plInfo;  // pipeline layout -> its set layouts and push constant ranges
struct DepthTwin {
    VkPipeline pipe;
    VkPipelineLayout layout;
    uint32_t set;  // the depth set's index (the game's set count)
};
static std::unordered_map<uint64_t, DepthTwin> g_worldDepthPipe;   // game #15 pipeline -> twin that reads the depth too
static std::unordered_map<uint64_t, VkPipelineLayout> g_edLayouts;  // game pipeline layout -> it plus the depth set
static VkDescriptorSetLayout g_edDsl = VK_NULL_HANDLE;
// world copies in a row without a usable depth copy. The first frames of a lot have none yet: they keep the game's
// pipeline, as edge AA without the passes' images costs far more than with them (40 instead of 5 ms on a small GPU)
static uint32_t g_edMissed = 0;
static const uint32_t kEdMissMax = 30;
static VkSampler g_edSampler = VK_NULL_HANDLE, g_edLinear = VK_NULL_HANDLE;
// crease_flags=1 (with edge_depth): the depth flags (steps, kinks, crease texels) come from a flag image that a compute
// pass fills once per depth copy, right after it (spvpatch::DepthFlagsModule), instead of being worked out per pixel
// from the depth by the world copy (spvpatch::Rule::edFlags). Same image, less work.
static bool g_creaseFlags = false;
static VkDescriptorSetLayout g_fgDsl = VK_NULL_HANDLE;  // the flag pass: the depth copy (binding 0), the flags (binding 1)
static VkPipelineLayout g_fgLayout = VK_NULL_HANDLE;
static VkPipeline g_fgPipe = VK_NULL_HANDLE;
static uint64_t g_fgPasses = 0, g_fgSkipped = 0;
// edge_aa_prepass=1 (16-bit products), with edge_depth: edge_aa's Sobel products come from a products image
// that a compute pass fills from the world image once per depth copy (spvpatch::EdgeProductsModule), instead of 25 Sobels
// over 49 colour texels per pixel in the world copy (spvpatch::Rule::eaPre), which also reads the world image through a
// linear sampler then. The pixels stay within 2 levels.
static bool g_eaPrepass = false;
static VkDescriptorSetLayout g_ppDsl = VK_NULL_HANDLE;  // the products pass: the world image (binding 0), the products (binding 1)
static VkPipelineLayout g_ppLayout = VK_NULL_HANDLE;
static VkPipeline g_ppPipe = VK_NULL_HANDLE;
static uint64_t g_ppPasses = 0, g_ppSkipped = 0;
// crease_mask=1 (16-bit), with crease_flags: each pixel's branch (depth-edge blur or crease blur), weight
// (the crease blur's without its colour contrast) and direction come from a mask image that a compute pass fills from
// the flag image right after the flag pass (spvpatch::CreaseMaskModule), so the world copy runs a blur only where its
// weight is above 0 (spvpatch::Rule::ecMask). The pixels stay within 1 level.
static bool g_creaseMask = false;
static VkDescriptorSetLayout g_mkDsl = VK_NULL_HANDLE;  // the mask pass: the flags (binding 0), the mask (binding 1)
static VkPipelineLayout g_mkLayout = VK_NULL_HANDLE;
static VkPipeline g_mkPipe = VK_NULL_HANDLE;
static uint64_t g_mkPasses = 0;
// pass_tiles=1 (built in; with edge_depth): the flag and mask passes load the texels each 8x8
// group reads once into group-shared memory (spvpatch::TileLoad) instead of fetching every texel again for every pixel
// that reads it (17 and 9-34 fetches per pixel). The same values and operations: the same image. (The products pass keeps
// its 9 vec4 fetches: a tile made it slower.)
static bool g_passTiles = false;
// edge_off_skip=1 (built in; with edge_depth): while the override is off (Ctrl+F11, enabled=0) the depth copy and its flag,
// products and mask passes are not recorded (nothing reads them then: the world copy is the game's own). The copy is
// marked stale, so a world copy recorded after the override is turned on again draws without depth edges until its
// world pass has been copied again (the toggle comes at a present, so normally the next frame's copy is recorded
// first).
static bool g_edOffSkip = false;
static uint64_t g_edOffSkipped = 0;
static std::unordered_map<uint64_t, VkFormat> g_viewFmt;  // image -> the format of the last view made on it
struct EdCopy {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet ds = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t w = 0, h = 0;
    bool valid = false;  // a copy has been recorded
    // crease_flags=: the flag image (2 texels larger on every side, rounded up to 8) and the flag pass's set
    VkImage fimg = VK_NULL_HANDLE;
    VkDeviceMemory fmem = VK_NULL_HANDLE;
    VkImageView fview = VK_NULL_HANDLE;
    VkDescriptorSet fds = VK_NULL_HANDLE;
    VkDescriptorPool fpool = VK_NULL_HANDLE;
    uint32_t fw = 0, fh = 0;
    bool flagsOk = false;  // the last copy's flag pass was recorded
    // edge_aa_prepass=: the products image (2 texels larger on every side, rounded up to 8), the products pass's set,
    // and our view of the world image it reads (the one image this depth image is drawn with)
    VkImage pimg = VK_NULL_HANDLE;
    VkDeviceMemory pmem = VK_NULL_HANDLE;
    VkImageView pview = VK_NULL_HANDLE, cview = VK_NULL_HANDLE;
    VkDescriptorSet pds = VK_NULL_HANDLE;
    VkDescriptorPool ppool = VK_NULL_HANDLE;
    uint32_t pw = 0, ph = 0;
    uint64_t cimg = 0;
    bool ppOk = false;  // the last copy's products pass was recorded
    // crease_mask=: the mask image (the depth's size rounded up to 8) and the mask pass's set; the mask pass runs
    // whenever the flag pass does (flagsOk)
    VkImage mimg = VK_NULL_HANDLE;
    VkDeviceMemory mmem = VK_NULL_HANDLE;
    VkImageView mview = VK_NULL_HANDLE;
    VkDescriptorSet mds = VK_NULL_HANDLE;
    VkDescriptorPool mpool = VK_NULL_HANDLE;
    uint32_t mw = 0, mh = 0;
    bool bad = false;    // could not be made: never retried
};
static std::map<uint64_t, uint64_t> g_edImgs;  // world image -> the depth image of the framebuffer that draws it
static std::map<uint64_t, EdCopy> g_edCopies;  // world depth image -> our copy
static std::vector<std::pair<uint64_t, EdCopy>> g_edGrave;  // copies of destroyed depth images (Reap, kGraveFrames)
static uint64_t g_edCopyCount = 0, g_edDraws = 0, g_edFallback = 0;
// edge_defer_copy=1 (built in; with edge_depth): the depth copy and its flag, mask and
// products passes after a world pass are recorded late, at the end of the command buffer or just before something
// there could change the depth or discard the world images (a transfer into the depth, a barrier from the undefined layout, another pass that attaches
// them or has a depth attachment, secondary command buffers, the game's compute state). Layout changes by the game's
// barriers are followed (the copy reads the images in their layout then); a change of the world image's colour is
// not waited for (the products pass then reads the colour the world copy reads). When the same world pass begins
// again first, the waiting copy is dropped: that pass's own copy replaces it before anything read it. With a pie menu
// open the game draws a second pass into the world image each frame (after a colour-only pass, barriers that move the
// world depth to a shader-read layout and back, and a blit of the dimmed circle into it), and everything ran twice;
// now once.
static bool g_edDefer = false;
static uint64_t g_edDeferred = 0, g_edDropped = 0, g_edDeferMiss = 0;
static std::map<std::string, uint64_t> g_edFlushWhy;  // what made the waiting parts be recorded (for the summary)
// text draws: font atlases (wide glyph strips, not render targets: g_textMinW, g_textAspect) drawn by an upscale= shader.
// Drawn magnified they read the redrawn twin (text_redraw=) with the game's pipeline; without one (no twin at that
// scale yet, an unmatched atlas) they take the upscale twin like any other picture
static uint64_t g_textDraws = 0;
static uint64_t g_textNoTwinWait = 0, g_textNoTwinSet = 0;  // magnified text draws without a twin: not made yet, no set
// upscale_portraits=<sharpen> <soft> <WxH> [WxH ...]: images of those sizes (the family portraits: 180x135 render
// targets of the Sims' heads) take their own upscale twin pair with this sharpen and upscale_soft, before the text rule
static std::unordered_map<uint64_t, VkShaderModule> g_portModule, g_portStraightModule;
static std::unordered_map<uint64_t, VkPipeline> g_portPipe;
static uint32_t g_portW[8] = {}, g_portH[8] = {};
static int g_portN = 0;  // 0 = off
static float g_portSharp = 0, g_portSoft = 0;
static uint64_t g_portDraws = 0;
static uint32_t g_textMinW = 512;  // upscale_text_atlas=<min width> <min width:height>: what counts as a font atlas
static float g_textAspect = 10.0f;
// fsr_coherence=<shader> ...: EASU's edge stretch scaled by how well the local gradients agree (round kernel on noise)
static bool g_fsrCoherence[100] = {};
// fsr_alpha=<shader> ...: with outline and fsr, alpha from EASU over all taps instead of the nearest kept texel's
static bool g_fsrAlpha[100] = {};
// corner_alpha=<shader> ...: with outline, alpha from the kept 2x2 corners (bilinear) instead of the nearest kept
// texel's
static bool g_cornerAlpha[100] = {};
// seam_blend=<shader> ...: those sprites mark the alpha of pixels at their piece's ends (spvpatch.h, Rule::seamMark; by
// dual-source blending), and the world copy blends where two marks meet (Rule::seamBlend); needs edge_depth (its depth
// copy).
static bool g_seamMark[100] = {};
static bool g_seamAny = false;
static bool g_dualSrc = false;  // seam_blend / hole_fill: every live device was created with dualSrcBlend (DualSrcUpdate)
static std::unordered_map<uint64_t, bool> g_seamModules;  // sprite twin modules that write marks (dual-source output)
// hole_fill=<shader> ...: those sprites mark the alpha of their opaque pixels where drawn magnified 2.62x or more
// (spvpatch.h, Rule::holeMark; by dual-source blending), and the world copy fills 1- and 2-pixel holes that all their
// neighbours' marks and depth enclose (Rule::holeFill); needs edge_depth.
static bool g_holeMark[100] = {};
static bool g_holeAny = false;
// upscale=<shader> ...: 2D shaders (#15: pictures, UI, text) whose magnified draws get FSR 1 EASU for colour and
// alpha, with the magenta colour key left out of the colour; only where the texture is drawn at least kUpscaleMin
// times its size (1:1 copies and minified fills keep the game's own sample).
// Pipelines that blend straight alpha (SRC_ALPHA) get a straight-alpha variant of the module.
static bool g_upscale[100] = {};
static const float kUpscaleMin = 1.25f;
static float g_upscaleSharp = 0;  // upscale_sharp=: the single-pass sharpen after EASU (Rule::fsrSharp) in the upscale twins
static bool g_upscaleBranch = false;  // upscale_branch= (built in 1): skip the filter on draws that are not magnified (same image)
static float g_upscaleSoft = 0;     // upscale_soft=: how far the upscale twins move towards bilinear (softer edges)
static uint64_t g_smoothDraws = 0, g_shadowAllocs = 0, g_shadowRefills = 0, g_shadowFails = 0;

// Built-in defaults: the setup confirmed in game. Each feature runs with the value here; only the test harness
// switches it or changes the value (see Ini below).
static const wchar_t kDefSmooth[] = L"21:0.0 22:0.0 23:0.0 26:0.0 27:0.0 28:0.0 31:0.0";
static const wchar_t kDefOutline[] = L"21 22 23 26 27 28 31";
static const wchar_t kDefSoften[] = L"22";
static const wchar_t kDefEndBias[] = L"22";
static const wchar_t kDefFsr[] = L"21 22 23 26 27 28 31";
static const wchar_t kDefUpscale[] = L"15";
static const wchar_t kDefUpscaleSharp[] = L"1";  // UI and catalog icons a bit sharper
static const wchar_t kDefCoherence[] = L"26 27 28 31";  // EASU coherence gate on objects and terrain
static const wchar_t kDefEdgeAA[] = L"1";       // edge_aa (smoothing along straight edges)
static const wchar_t kDefEdgeDepth[] = L"1";    // edge_depth (outlines from the world depth, with edge_aa)
static const wchar_t kDefEdgeCrease[] = L"1";   // edge_crease (creases from the world depth, with edge_depth)
// edge_aa_energy (built in): edge_aa coherence from the energy-weighted tensor
// edge_aa_prepass (built in): edge_aa's Sobel products from a compute pass, 16-bit
// edge_skip_1x (built in): world edge filters off where the game draws at 1x: 1080p fences crisp
// upscale_branch (built in): skip the upscale filter where not magnified; same image, less GPU time
// edge_defer_copy (built in): the depth copy recorded late, dropped when the world pass repeats; same image
// crease_mask (built in): blur branches and weights from a compute pass, 16-bit
// crease_flags (built in): depth flags from a compute pass; same image, less GPU time
// pass_tiles (built in): flag and mask passes read through group-shared tiles; same image
// sprite_cache (built in): #26 copies per texture, 16-bit; tie bias
// picture_cache (built in): still pictures enlarged once, 8-bit
// edge_off_skip (built in): no depth copy or passes with the override off; same image
static const wchar_t kDefSeamBlend[] = L"21 22 26 27 28";  // seam_blend on floors, walls and objects
static const wchar_t kDefTextRedraw[] = L"1";            // UI text redrawn from Comic Relief at the UI scale
static const wchar_t kDefPanelScale[] = L"1";            // small UI targets drawn at the UI scale
// text_redraw_simoleon (built in): the game's Simoleon sign from its own outline
static const wchar_t kDefFsrAlpha[] = L"23";            // bubble icons: EASU alpha, no grey hatch on the ink
static const wchar_t kDefCornerAlpha[] = L"26 27 28";    // objects: alpha from the kept corners, see-through art fades smoothly
static const wchar_t kDefHoleFill[] = L"26 27 28";       // objects: enclosed 1-2 pixel holes filled at 2.62x and more
static const wchar_t kDefUpscaleSoft[] = L"0.3";         // softer UI and icon edges
static const wchar_t kDefPortraits[] = L"0 0.4 180x135"; // family portraits: no sharpen, soft 0.4
// Fixed values (Ini::Fix: end_bias, upscale_text_atlas, text_redraw_gate, text_redraw_atlas, panel_scale_skip,
// panel_remake) and world_any_size are read only from [test].

// reticulayer.ini. In the game's [filter] section the layer reads only enabled (0: the override starts off and
// panel_scale is off), ui_redraw, verbose_log (InitPaths, rl_core.h) and the debug keys; every feature runs as built in
// above (the proxy reads its own keys, res_1080_15x, native_res and fast_sprites). The test harness
// (RETICULAYER_FORCE=1 outside Sims.exe) reads a [test] section instead, where each feature has its key with its full
// value (shader lists, strengths, debug values), defaults=0 makes missing keys off, and a missing key otherwise falls
// back to the built-in value; with RETICULAYER_GAME_INI=1 the harness reads [filter] as the game does.
struct Ini {
    std::wstring path = g_dllDir + L"\\reticulayer.ini";
    const wchar_t* sec = g_testIni ? L"test" : L"filter";
    bool defs = !g_testIni || Int(L"defaults", 1) != 0;
    int Int(const wchar_t* key, int def) const { return (int)GetPrivateProfileIntW(sec, key, def, path.c_str()); }
    // a feature's switch: [filter] always on (built in), [test] the key
    bool On(const wchar_t* key) const { return !g_testIni || Int(key, defs ? 1 : 0) != 0; }
    template <size_t N> void Str(const wchar_t* key, const wchar_t* def, wchar_t (&buf)[N]) const {
        GetPrivateProfileStringW(sec, key, def, buf, (DWORD)N, path.c_str());
    }
    // a feature's value: [filter] the built-in one, [test] the value given (`off` without it under defaults=0)
    template <size_t N> void Val(const wchar_t* key, const wchar_t* builtIn, const wchar_t* off, wchar_t (&buf)[N]) const {
        if (g_testIni) Str(key, defs ? builtIn : off, buf);
        else wcscpy_s(buf, builtIn);
    }
    // a fixed value (no game key): [test] can change it
    template <size_t N> void Fix(const wchar_t* key, const wchar_t* builtIn, wchar_t (&buf)[N]) const {
        if (g_testIni) Str(key, builtIn, buf);
        else wcscpy_s(buf, builtIn);
    }
    // a debug or test key, off unless set: [filter] gives `on` for any number but 0, [test] the number given
    int Dbg(const wchar_t* key, int on) const { return g_testIni ? Int(key, 0) : Int(key, 0) ? on : 0; }
};

static void LoadConfig() {
    const Ini ini;
    g_targets.clear();
    std::string text;
    const bool useDefaults = ini.defs;
    {
        wchar_t buf[1024] = {};
        ini.Val(L"smooth", kDefSmooth, L"", buf);
        wchar_t* ctx = nullptr;
        for (wchar_t* tok = wcstok_s(buf, L" ,;\t", &ctx); tok; tok = wcstok_s(nullptr, L" ,;\t", &ctx)) {
            if (*tok == L'#') ++tok;
            int f = -1;
            unsigned s = 0, b = 0;
            if (swscanf_s(tok, L"%d:%u.%u", &f, &s, &b) == 3 && f >= 0 && f < 100 && s < 8 && b < 32) {
                g_targets.push_back(FilterTarget{f, s, b});
                char t[48];
                snprintf(t, sizeof t, "%ssmooth #%02d set %u binding %u", text.empty() ? "" : ", ", f, s, b);
                text += t;
            }
        }
    }
    // a shader-list key (outline=, soften=, fsr=, ...): shader numbers; def: the built-in list
    auto readList = [&](const wchar_t* key, bool* flags, const char* label, const wchar_t* def) {
        memset(flags, 0, 100 * sizeof(bool));
        wchar_t buf[512] = {};
        ini.Val(key, def, L"", buf);
        wchar_t* ctx = nullptr;
        std::string list;
        for (wchar_t* tok = wcstok_s(buf, L" ,;\t", &ctx); tok; tok = wcstok_s(nullptr, L" ,;\t", &ctx)) {
            if (*tok == L'#') ++tok;
            int f = _wtoi(tok);
            if (f > 0 && f < 100 && !flags[f]) {
                flags[f] = true;
                list += (list.empty() ? "#" : " #") + std::to_string(f);
            }
        }
        if (!list.empty()) text += std::string("; ") + label + " " + list;
    };
    readList(L"outline", g_outline, "outline", kDefOutline);
    readList(L"soften", g_soften, "soft edges", kDefSoften);
    {
        bool any = false;
        for (bool b : g_soften) any |= b;
        if (any) {
            char s[96];
            snprintf(s, sizeof s, " (depth bias %g px + %g)", g_softBiasPx, g_softBiasAbs);
            text += s;
        }
    }
    readList(L"endbias", g_endBias, "end bias", kDefEndBias);
    {
        wchar_t buf[128] = {};
        ini.Fix(L"end_bias", L"0 0.00002", buf);
        float px = 0.0f, ab = 0.00002f;
        int n = swscanf_s(buf, L"%f %f", &px, &ab);
        if (n >= 1) g_endBiasPx = px < 0 ? 0 : px;
        if (n >= 2) g_endBiasAbs = ab < 0 ? 0 : ab;
        bool any = false;
        for (bool b : g_endBias) any |= b;
        if (any) {
            char s[96];
            snprintf(s, sizeof s, " (%g px + %g at the near end)", g_endBiasPx, g_endBiasAbs);
            text += s;
        }
    }
    readList(L"fsr", g_fsr, "FSR 1", kDefFsr);
    {
        wchar_t buf[32] = {};
        ini.Val(L"sprite_sharp", L"0.25", L"0", buf);
        float v = 0;
        g_spriteSharp = swscanf_s(buf, L"%f", &v) == 1 && v > 0 && v <= 4 ? v : 0;
        if (g_spriteSharp > 0) {
            char s[64];
            snprintf(s, sizeof s, " (sprite sharpen %g)", g_spriteSharp);
            text += s;
        }
    }
    {
        wchar_t buf[32] = {};
        ini.Val(L"wall_gauss", L"0.7", L"0", buf);
        float v = 0;
        g_wallGauss = swscanf_s(buf, L"%f", &v) == 1 && v > 0 && v <= 4 ? v : 0;
        if (g_wallGauss > 0) {
            char s[64];
            snprintf(s, sizeof s, " (wall gauss %g)", g_wallGauss);
            text += s;
        }
    }
    readList(L"fsr_coherence", g_fsrCoherence, "EASU coherence", kDefCoherence);
    readList(L"fsr_alpha", g_fsrAlpha, "EASU alpha", kDefFsrAlpha);
    readList(L"corner_alpha", g_cornerAlpha, "corner alpha", kDefCornerAlpha);
    readList(L"seam_blend", g_seamMark, "seam marks", kDefSeamBlend);
    g_seamAny = false;
    for (bool v : g_seamMark) g_seamAny |= v;
    readList(L"hole_fill", g_holeMark, "hole marks", kDefHoleFill);
    g_holeAny = false;
    for (bool v : g_holeMark) g_holeAny |= v;
    readList(L"upscale", g_upscale, "upscale (FSR 1 where magnified)", kDefUpscale);
    {
        wchar_t buf[64] = {};
        ini.Val(L"upscale_sharp", kDefUpscaleSharp, L"0", buf);
        float sh = 0;
        g_upscaleSharp = swscanf_s(buf, L"%f", &sh) == 1 && sh >= 0 && sh <= 4 ? sh : 0;
        // upscale_soft (built in 0.3; [test]: 0..1, 0 = off)
        ini.Val(L"upscale_soft", kDefUpscaleSoft, L"0", buf);
        float so = 0;
        g_upscaleSoft = swscanf_s(buf, L"%f", &so) == 1 && so > 0 && so <= 1 ? so : 0;
        g_upscaleBranch = ini.On(L"upscale_branch");
        // upscale_text_atlas=<min width> <min width:height> ([test] only): the images that count as font atlases (512 10:
        // the game's fonts are 1005-1018 wide strips, 43-82 tall; the 804x100 needs panel and the icon sheets are not)
        ini.Fix(L"upscale_text_atlas", L"512 10", buf);
        unsigned aw = 512;
        float ar = 10.0f;
        if (swscanf_s(buf, L"%u %f", &aw, &ar) == 2 && aw >= 1 && ar > 0) g_textMinW = aw, g_textAspect = ar;
        // upscale_portraits (built in; [test]: <sharpen> <soft> <WxH> [WxH ...]: sharpen 0..4, soft 0..1, up to 8 sizes; empty = off)
        {
            wchar_t pb[256] = {};
            ini.Val(L"upscale_portraits", kDefPortraits, L"", pb);
            g_portN = 0;
            float ps = 0, pf = 0;
            int used = 0;
            if (swscanf_s(pb, L"%f %f%n", &ps, &pf, &used) == 2 && ps >= 0 && ps <= 4 && pf >= 0 && pf <= 1) {
                const wchar_t* q = pb + used;
                unsigned w = 0, h = 0;
                int n = 0;
                while (g_portN < 8 && swscanf_s(q, L" %ux%u%n", &w, &h, &n) == 2 && w && h) {
                    g_portW[g_portN] = w, g_portH[g_portN] = h, ++g_portN;
                    q += n;
                }
                g_portSharp = ps, g_portSoft = pf;
            }
        }
        bool any = false;
        for (bool v : g_upscale) any |= v;
        if (any) {
            char s[512];  // room for every option and 8 portrait sizes (k must stay below sizeof s)
            int k = snprintf(s, sizeof s, " (from %gx", kUpscaleMin);
            if (g_upscaleSharp > 0) k += snprintf(s + k, sizeof s - k, ", sharpen %g", g_upscaleSharp);
            if (g_upscaleSoft > 0) k += snprintf(s + k, sizeof s - k, ", soft %g", g_upscaleSoft);
            if (g_upscaleBranch) k += snprintf(s + k, sizeof s - k, ", branch");
            if (g_portN) {
                k += snprintf(s + k, sizeof s - k, ", portraits sharpen %g soft %g on", g_portSharp, g_portSoft);
                for (int i = 0; i < g_portN; ++i) k += snprintf(s + k, sizeof s - k, " %ux%u", g_portW[i], g_portH[i]);
            }
            snprintf(s + k, sizeof s - k, ")");
            text += s;
        }
    }
    {
        wchar_t buf[64] = {};
        ini.Val(L"edge_aa", kDefEdgeAA, L"0", buf);  // [test]: <strength>
        float ea = 0;
        g_edgeAA = swscanf_s(buf, L"%f", &ea) == 1 && ea > 0 && ea <= 1 ? ea : 0;
        ini.Val(L"edge_depth", kDefEdgeDepth, L"0", buf);  // [test]: <strength>
        float ed = 0;
        g_edgeDepth = swscanf_s(buf, L"%f", &ed) == 1 && ed > 0 && ed <= 1 && g_edgeAA > 0 ? ed : 0;
        ini.Val(L"edge_crease", kDefEdgeCrease, L"0", buf);  // [test]: <strength> [angle]
        float ec = 0, ecA = 0.17f;
        const int ecN = swscanf_s(buf, L"%f %f", &ec, &ecA);
        g_edgeCrease = ecN >= 1 && ec > 0 && ec <= 1 && g_edgeDepth > 0 ? ec : 0;
        g_ecAng = ecN >= 2 && ecA >= 0 && ecA <= 0.5f ? ecA : 0.17f;
        g_creaseFlags = g_edgeDepth > 0 && ini.On(L"crease_flags");
        g_worldAnySize = g_testIni && ini.Int(L"world_any_size", 0) != 0;  // test only
        g_edgeSkip1x = g_edgeAA > 0 && ini.On(L"edge_skip_1x");
        if (g_edgeSkip1x) LogC("edge_skip_1x: the world edge filters are skipped where the game draws at 1x");
        g_eaEnergy = g_edgeAA > 0 && ini.On(L"edge_aa_energy");
        g_eaPrepass = g_edgeDepth > 0 && ini.On(L"edge_aa_prepass");
        g_creaseMask = g_creaseFlags && ini.On(L"crease_mask");
        g_passTiles = g_edgeDepth > 0 && ini.On(L"pass_tiles");
        g_edOffSkip = g_edgeDepth > 0 && ini.On(L"edge_off_skip");
        g_edDefer = g_edgeDepth > 0 && ini.On(L"edge_defer_copy");
    }
    {
        // the world copy: edge_aa; the UI is drawn after it
        char s[192] = "";
        if (g_edgeAA > 0)
            snprintf(s, sizeof s, "; edge AA %g along straight edges (coherence %g-%g%s, energy %g-%g) on the world copy (not the UI)",
                     g_edgeAA, kEaShape[0], kEaShape[1], g_eaEnergy ? " energy-weighted" : "", kEaShape[2], kEaShape[3]);
        text += s;
        if (g_edgeDepth > 0) {
            snprintf(s, sizeof s, ", plus depth edges %g (step %g, coherence %g-%g, along %g px)", g_edgeDepth, kEdShape[0],
                     kEdShape[1], kEdShape[2], kEdShape[3]);
            text += s;
            if (g_edgeCrease > 0) {
                snprintf(s, sizeof s, ", and creases %g (angle %g)", g_edgeCrease, g_ecAng);
                text += s;
            }
            if (g_creaseFlags) text += ", depth flags from a compute pass";
            if (g_eaPrepass) text += ", edge AA products from a compute pass (16-bit)";
            if (g_creaseMask) text += ", blur weights from a compute pass (16-bit)";
            if (g_passTiles && (g_creaseFlags || g_creaseMask)) text += ", the flag and mask passes reading through group tiles";
            if (g_edDefer) text += ", the depth copy recorded late (dropped when the world pass repeats)";
            if (g_edOffSkip) text += ", the depth copy and its passes left out while the override is off";
            if (g_seamAny && g_dualSrc) text += ", and seams blended where two marked piece ends meet";
            else if (g_seamAny) text += "; seam blend NOT applied (no dual-source blending)";
            if (g_holeAny && g_dualSrc) text += ", and enclosed 1-2 pixel holes filled";
            else if (g_holeAny) text += "; hole fill NOT applied (no dual-source blending)";
        } else if (g_seamAny || g_holeAny) {
            if (g_seamAny) text += "; seam blend NOT applied (needs edge_depth)";
            if (g_holeAny) text += "; hole fill NOT applied (needs edge_depth)";
        }
        if (g_worldAnySize && g_edgeAA > 0) text += " (TEST: any size)";
    }
    {
        wchar_t rb[64] = {};
        ini.Val(L"text_redraw", kDefTextRedraw, L"0", rb);  // [test]: also copy (debug)
        g_redraw = !_wcsicmp(rb, L"copy") ? kRedrawCopy : _wtoi(rb) == 1 ? kRedrawFonts : kRedrawOff;
        wchar_t sb[64] = {};
        ini.Fix(L"text_redraw_gate", L"", sb);
        float gate = g_redrawGate;
        if (swscanf_s(sb, L"%f", &gate) == 1 && gate > 0 && gate <= 1) g_redrawGate = gate;
        wchar_t ab[32] = {};
        ini.Fix(L"text_redraw_atlas", L"", ab);
        const float asp = ab[0] ? (float)_wtof(ab) : 0;
        if (asp >= 1 && asp <= 64) g_redrawAspect = asp;
        g_redrawSimoleon = ini.On(L"text_redraw_simoleon");
        g_picRedraw = g_redraw == kRedrawFonts && ini.Int(L"ui_redraw", ini.defs ? 1 : 0) != 0;  // a player key too
        if (g_redraw)
        {
            char tb[260], sc[64];
            snprintf(sc, sizeof sc, "at the UI scale (%g-%ux, measured per draw)", kMinScale, kRedrawMaxScale);
            if (g_redraw == kRedrawFonts)
                snprintf(tb, sizeof tb, "; text redraw: Comic Relief %s (gate %g)%s", sc, g_redrawGate,
                         g_redrawSimoleon ? ", Simoleon from its own outline" : "");
            else
                snprintf(tb, sizeof tb, "; text redraw: copy (debug) %s", sc);
            text += tb;
            if (g_redrawAspect != 4.0f) {
                snprintf(tb, sizeof tb, ", atlases from %g:1 tried", g_redrawAspect);
                text += tb;
            }
            if (g_picRedraw) text += "; UI redraw: known UI pictures drawn from shapes";
        }
    }
    {
        // 1 = at the UI scale (measured, else the swapchain height / 720); [test] also 1.25..8 = at that scale, whole or
        // fractional; 0 = off. A built-in default; enabled=0 turns it off too (it changes the picture whether or not
        // Ctrl+F11 is on)
        wchar_t pb[32] = {};
        ini.Val(L"panel_scale", kDefPanelScale, L"0", pb);
        const float ps = (float)_wtof(pb);
        g_panelForceQ = ps == 1 ? 0 : ScaleQ(ps);
        g_panelScale = ps == 1 ? 1 : g_panelForceQ ? 2 : 0;
        if (!ini.Int(L"enabled", 1)) g_panelScale = 0;
        g_frameStats = ini.Dbg(L"frame_stats", 1) != 0;
        g_gpuTiming = ini.Dbg(L"gpu_timing", 3);  // every 3 s; [test]: the seconds given
        if (g_gpuTiming < 0 || g_gpuTiming > 600) g_gpuTiming = 0;
        if (g_gpuTiming) LogC("gpu timing: one frame every %d s (debug)", g_gpuTiming);
        g_spCache = ini.On(L"sprite_cache");
        if (g_spCache) LogC("sprite cache: #21 #22 #26 copies per texture (16-bit colour)");
        if (g_spCache) LogC("sprite cache: tie bias %g %g texels", spvpatch::Rule{}.tieBiasX, spvpatch::Rule{}.tieBiasY);
        g_quick = ini.Dbg(L"sprite_quick", 3) & 3;
        if (g_quick) LogC("sprite shaders: short ways for%s%s pixels (debug)", g_quick & 1 ? " empty" : "", g_quick & 2 ? " opaque" : "");
        g_picCache = ini.On(L"picture_cache");
        if (g_picCache) LogC("picture cache: #15 pictures enlarged once");
        if (g_frameStats) text += "; DEBUG frame stats (once a second)";
        wchar_t sb[256] = {};
        ini.Fix(L"panel_scale_skip", L"", sb);  // test only: <W>x<H> ... left alone
        g_panelSkipN = 0;
        for (wchar_t* p = sb; *p && g_panelSkipN < 16;) {
            unsigned w = 0, h = 0;
            int used = 0;
            if (swscanf_s(p, L" %ux%u%n", &w, &h, &used) != 2 || !used) break;
            g_panelSkipW[g_panelSkipN] = w, g_panelSkipH[g_panelSkipN++] = h;
            p += used;
        }
        wchar_t rb[32] = {};
        ini.Fix(L"panel_remake", L"0", rb);  // test only: a remake (RescalePanels) at each command buffer
        g_panelRemakeQ = ScaleQ((float)_wtof(rb));
        if (g_panelScale) {
            text += g_panelScale == 1 ? "; panel scale: small UI targets rendered at the UI scale"
                                      : "; panel scale: small UI targets rendered at " + QStr(g_panelForceQ) + "x (forced)";
            for (int i = 0; i < g_panelSkipN; ++i)
                text += (i ? " " : " (not ") + std::to_string(g_panelSkipW[i]) + "x" + std::to_string(g_panelSkipH[i]) +
                        (i + 1 == g_panelSkipN ? ")" : "");
        }
    }
    if (!useDefaults) text += text.empty() ? "(defaults=0)" : "; defaults=0";
    g_targetText = text.empty() ? "none" : text;
    bool anyUpscale = false;
    for (bool b : g_upscale) anyUpscale |= b;
    g_ovAny = !g_targets.empty() || g_edgeAA > 0 || anyUpscale;
    g_ovOn = g_ovAny && ini.Int(L"enabled", 1) != 0;
}
