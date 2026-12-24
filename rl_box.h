// rl_box.h: ui_redraw=: the label boxes of the round menu, with round corners.
// Part of reticulayer.cpp's one translation unit, included there only.
#pragma once

// The game draws each box as nine plain rectangles of one colour in one draw (54 vertices: a middle and two one-unit
// strips along each side), which makes the corners stairs of 5, 3, 2, 1 and 1 units: no picture that could be drawn
// again. Here the draw is recognised by exactly these rectangles and replaced by one shape with the same sides, round
// corners and a soft edge one screen pixel wide, through a blending twin of the game's pipeline. Anything else that is
// drawn with 54 vertices stays the game's.
static const uint32_t kBoxGameVerts = 54;
static const float kBoxRadius = 7.5f;  // units: the circle that fits the game's stairs best
static const uint32_t kBoxSeg = 12;    // segments per corner
// per point of the outline: one triangle inside, two in the soft edge
static const uint32_t kBoxPoints = 4 * (kBoxSeg + 1), kBoxVerts = kBoxPoints * 9;
static const uint32_t kBoxSlots = 256;

struct BoxV {
    float x, y, z;
    uint32_t col;  // RGBA8
};
static_assert(sizeof(BoxV) == 16, "the game's vertex");
struct BoxKey {  // what a slot's vertices are made from (no padding: compared as bytes)
    int32_t x, y, w, h;  // units
    float z, ax, bx, ay, by;  // pixel = a * unit + b
    uint32_t col;
};
struct BoxSlot {
    BoxKey key{};
    uint64_t lastUse = 0;
    bool used = false;
};
struct BoxDraw {
    VkPipeline pipe, back;  // to bind for the draw, and after it
    VkBuffer gameVb;
    VkDeviceSize gameOff;
    uint32_t first;
};
static std::unordered_map<uint64_t, VkPipeline> g_boxPipe;  // game pipeline -> its blending twin
static VkBuffer g_boxVb = VK_NULL_HANDLE;
static VkDeviceMemory g_boxMem = VK_NULL_HANDLE;
static BoxV* g_boxPtr = nullptr;  // kBoxSlots * kBoxVerts vertices, mapped
static bool g_boxTried = false;
static BoxSlot g_boxSlots[kBoxSlots];

static VkPipeline RestorePipe(const CbState& s);  // (reticulayer.cpp)

// the twin of a pipeline that draws plain coloured triangles (#05 / #04) without blending; null if `ci` is not one
static VkPipeline MakeBoxPipe(DeviceData* dd, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo& ci, const PipeInfo& pi) {
    const VkPipelineColorBlendStateCreateInfo* bs = ci.pColorBlendState;
    if (pi.vert != 5 || pi.frag != 4 || pi.vStride != sizeof(BoxV) || pi.vaN != 2 || pi.vaFmt[0] != VK_FORMAT_R32G32B32_SFLOAT ||
        pi.vaOff[0] != 0 || pi.vaFmt[1] != VK_FORMAT_R8G8B8A8_UNORM || pi.vaOff[1] != 12)
        return VK_NULL_HANDLE;
    if (!bs || bs->attachmentCount != 1 || !bs->pAttachments || bs->pAttachments[0].blendEnable || !ci.pRasterizationState ||
        !ci.pInputAssemblyState || ci.pInputAssemblyState->topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
        return VK_NULL_HANDLE;
    VkPipelineColorBlendAttachmentState at = bs->pAttachments[0];
    at.blendEnable = VK_TRUE;
    at.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    at.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    at.colorBlendOp = VK_BLEND_OP_ADD;
    // the larger alpha: an opaque target stays exactly 255 (just below it are marks in the world image: seam_blend=)
    at.srcAlphaBlendFactor = at.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    at.alphaBlendOp = VK_BLEND_OP_MAX;
    VkPipelineColorBlendStateCreateInfo cbs = *bs;
    cbs.pAttachments = &at;
    VkPipelineRasterizationStateCreateInfo rs = *ci.pRasterizationState;
    rs.cullMode = VK_CULL_MODE_NONE;
    VkGraphicsPipelineCreateInfo t = TwinCi(ci, ci.pStages);
    t.pColorBlendState = &cbs;
    t.pRasterizationState = &rs;
    VkPipeline p = VK_NULL_HANDLE;
    if (dd->CreateGraphicsPipelines(dd->device, cache, 1, &t, nullptr, &p) == VK_SUCCESS) return p;
    Log("round menu: P%d twin FAILED", pi.id);
    return VK_NULL_HANDLE;
}

// the vertex buffer of all slots, made at the first box; false if it cannot be made (tried once)
static bool BoxBuffer(DeviceData* dd) {
    if (g_boxTried) return g_boxPtr != nullptr;
    g_boxTried = true;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = (VkDeviceSize)kBoxSlots * kBoxVerts * sizeof(BoxV);
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    void* p = nullptr;
    const char* why = nullptr;
    if (dd->CreateBuffer(dd->device, &bci, nullptr, &g_boxVb) != VK_SUCCESS) {
        g_boxVb = VK_NULL_HANDLE, why = "buffer";
    } else {
        VkMemoryRequirements mr{};
        dd->GetBufferMemoryRequirements(dd->device, g_boxVb, &mr);
        const int mt = MemType(dd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = (uint32_t)mt;
        if (mt < 0 || dd->AllocateMemory(dd->device, &ai, nullptr, &g_boxMem) != VK_SUCCESS)
            g_boxMem = VK_NULL_HANDLE, why = "memory";
        else if (dd->BindBufferMemory(dd->device, g_boxVb, g_boxMem, 0) != VK_SUCCESS ||
                 dd->MapMemory(dd->device, g_boxMem, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS)
            p = nullptr, why = "memory bind / map";
    }
    if (why) LogC("round menu: corners NOT redrawn (%s)", why);
    g_boxPtr = (BoxV*)p;
    return p != nullptr;
}

// whether the 54 vertices are the game's box; then its place, size, depth and colour. The order of the rectangles is
// the game's, the order of the corners within one does not matter.
static bool IsGameBox(const BoxV* v, BoxKey* k) {
    float q[9][4];  // each rectangle: left, top, right, bottom
    for (int r = 0; r < 9; ++r) {
        const BoxV* c = v + r * 6;
        float* o = q[r];
        o[0] = o[2] = c[0].x, o[1] = o[3] = c[0].y;
        for (int i = 0; i < 6; ++i) {
            if (!std::isfinite(c[i].x) || !std::isfinite(c[i].y) || c[i].z != v[0].z || c[i].col != v[0].col) return false;
            o[0] = std::min(o[0], c[i].x), o[1] = std::min(o[1], c[i].y), o[2] = std::max(o[2], c[i].x), o[3] = std::max(o[3], c[i].y);
        }
        // two triangles over three different corners each, which leave out two opposite ones
        int seen[2] = {};
        for (int i = 0; i < 6; ++i) {
            if ((c[i].x != o[0] && c[i].x != o[2]) || (c[i].y != o[1] && c[i].y != o[3])) return false;
            seen[i / 3] |= 1 << ((c[i].x == o[2]) + 2 * (c[i].y == o[3]));
        }
        const int a = 15 ^ seen[0], b = 15 ^ seen[1];
        if (!((a == 1 && b == 8) || (a == 8 && b == 1) || (a == 2 && b == 4) || (a == 4 && b == 2))) return false;
    }
    if (v[0].col >> 24 != 0xFF || fabsf(q[0][0]) > 1e5f || fabsf(q[0][1]) > 1e5f || fabsf(q[0][2]) > 1e5f || fabsf(q[0][3]) > 1e5f) return false;
    const float L = q[0][0], T = q[0][1], R = q[0][2], B = q[0][3];
    const float want[9][4] = {{L, T, R, B},
                              {L + 1, T - 1, R - 1, T}, {L + 1, B, R - 1, B + 1}, {L - 1, T + 1, L, B - 1}, {R, T + 1, R + 1, B - 1},
                              {L + 3, T - 2, R - 3, T - 1}, {L + 3, B + 1, R - 3, B + 2}, {L - 2, T + 3, L - 1, B - 3}, {R + 1, T + 3, R + 2, B - 3}};
    for (int r = 0; r < 9; ++r)
        for (int i = 0; i < 4; ++i)
            if (fabsf(q[r][i] - want[r][i]) > 0.01f) return false;
    // the middle: 1.875 units inside a box at whole units
    k->x = lroundf(L - 1.875f), k->y = lroundf(T - 1.875f), k->w = lroundf(R + 1.875f) - k->x, k->h = lroundf(B + 1.875f) - k->y;
    if (fabsf(L - 1.875f - k->x) > 0.01f || fabsf(T - 1.875f - k->y) > 0.01f || fabsf(R + 1.875f - k->x - k->w) > 0.01f ||
        fabsf(B + 1.875f - k->y - k->h) > 0.01f || k->w < 2 * kBoxRadius || k->h < 2 * kBoxRadius)
        return false;
    k->z = v[0].z, k->col = v[0].col;
    return true;
}

// the shape's vertices, worked out in pixels: the sides on the pixels the game's rectangles cover
static void BoxShape(const BoxKey& k, BoxV* out) {
    // the first pixel whose centre is at or after an edge, the edge on the rasterizer's 1/256 grid
    auto px = [](float a, float u, float b) { return ceilf(floorf((a * u + b) * 256 + 0.5f) / 256 - 0.5f); };
    float x0 = px(k.ax, k.x - 0.125f, k.bx), x1 = px(k.ax, k.x + k.w + 0.125f, k.bx);
    float y0 = px(k.ay, k.y - 0.125f, k.by), y1 = px(k.ay, k.y + k.h + 0.125f, k.by);
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    const float r = kBoxRadius * fabsf(k.ax);
    auto at = [&](float x, float y, bool solid) {
        return BoxV{(x - k.bx) / k.ax, (y - k.by) / k.ay, k.z, solid ? k.col : k.col & 0xFFFFFF};
    };
    BoxV in[kBoxPoints], edge[kBoxPoints];  // half a pixel inside the outline (solid) and outside it (clear)
    for (uint32_t i = 0; i < kBoxPoints; ++i) {
        const uint32_t c = i / (kBoxSeg + 1);
        const float t = 1.57079633f * (c + (float)(i % (kBoxSeg + 1)) / kBoxSeg), dx = cosf(t), dy = sinf(t);
        const float mx = c == 0 || c == 3 ? x1 - r : x0 + r, my = c < 2 ? y1 - r : y0 + r;
        in[i] = at(mx + dx * (r - 0.5f), my + dy * (r - 0.5f), true);
        edge[i] = at(mx + dx * (r + 0.5f), my + dy * (r + 0.5f), false);
    }
    const BoxV mid = at((x0 + x1) / 2, (y0 + y1) / 2, true);
    for (uint32_t i = 0; i < kBoxPoints; ++i, out += 9) {
        const uint32_t n = (i + 1) % kBoxPoints;
        const BoxV q[9] = {mid, in[i], in[n], in[i], edge[i], edge[n], edge[n], in[n], in[i]};
        memcpy(out, q, sizeof q);
    }
}

// a 54-vertex draw: true if it is a magnified menu box that is to be drawn as *d says instead
static bool OnBoxDraw(DeviceData* dd, VkCommandBuffer cb, uint32_t first, BoxDraw* d) {
    std::lock_guard<std::mutex> l(g_st);
    if (!g_ovOn || g_boxPipe.empty()) return false;
    CbState& s = g_cbs[cb];
    auto tw = g_boxPipe.find(s.pipe);
    auto pit = g_pipes.find(s.pipe);
    if (tw == g_boxPipe.end() || pit == g_pipes.end() || !s.pushSet || !s.vb) return false;
    const float* m = s.push;
    if (m[1] || m[3] || m[4] || m[7] || m[8] || m[9] || m[11] || m[15] == 0) return false;  // not a flat 2D matrix
    const VkViewport vp = s.vpSet ? (s.rtQ ? ScaleViewport(s.vp, s.rtQ) : s.vp) : pit->second.vp;
    BoxKey k{};
    k.ax = m[0] / m[15] * vp.width / 2, k.bx = (m[12] / m[15] + 1) * vp.width / 2 + vp.x;
    k.ay = m[5] / m[15] * vp.height / 2, k.by = (m[13] / m[15] + 1) * vp.height / 2 + vp.y;
    // at 1x the stairs are the drawing
    if (!(fabsf(k.ax) > 1.01f) || fabsf(fabsf(k.ax) - fabsf(k.ay)) > 0.01f) return false;
    ++g_boxLeft;
    auto bi = g_bufMem.find(s.vb);
    if (bi == g_bufMem.end()) return false;
    auto mi = g_memMap.find(bi->second.mem);
    if (mi == g_memMap.end()) return false;
    BoxV v[kBoxGameVerts];
    const uint64_t at = bi->second.off + s.vbOff + (uint64_t)first * sizeof(BoxV);
    if (at < mi->second.off || (mi->second.size != VK_WHOLE_SIZE && at + sizeof v > mi->second.off + mi->second.size)) return false;
    if (!FastCopy(v, mi->second.ptr + (at - mi->second.off), sizeof v) || !IsGameBox(v, &k) || !BoxBuffer(dd)) return false;
    // the slot that holds this box already, else a free one: never one that a frame on its way may still read
    int slot = -1;
    for (uint32_t i = 0; i < kBoxSlots; ++i) {
        const BoxSlot& b = g_boxSlots[i];
        if (b.used && !memcmp(&b.key, &k, sizeof k)) {
            slot = (int)i;
            break;
        }
        if (slot < 0 && (!b.used || b.lastUse + kGraveFrames < g_frames)) slot = (int)i;
    }
    if (slot < 0) return false;
    BoxSlot& b = g_boxSlots[slot];
    if (!b.used || memcmp(&b.key, &k, sizeof k)) {
        BoxShape(k, g_boxPtr + (size_t)slot * kBoxVerts);
        b.key = k, b.used = true;
    }
    b.lastUse = g_frames;
    --g_boxLeft;
    if (!g_boxDraws++) Log("round menu: boxes drawn with round corners (%.2fx)", fabsf(k.ax));
    *d = {tw->second, RestorePipe(s), (VkBuffer)s.vb, s.vbOff, (uint32_t)slot * kBoxVerts};
    return true;
}
