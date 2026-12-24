// smooth_sims (test key, off by default): the Sims and the objects they carry move at the drawing rate.
//
// The game poses every Sim once per tick (about 24 a second at speed 1) but draws 60 frames a second, from the last
// tick's pose. smooth_sims keeps each animator's last two tick poses and draws the blend of both, by how far the game's
// clock is into the next tick; so what is drawn is one tick behind. The ticks themselves stay as they are: around each
// draw the blended pose is put into the skeleton, and the tick's own pose is put back after it, so the simulation never
// sees a blend. An object in a hand is placed by the game once per tick; it has an animator of its own and is blended
// the same way, so it stays in the hand.
//
// The hooks are two entries in the class tables of the game's two animator classes (SAnimator: Sims; Animator: other
// objects with a skeleton): pose (+0x50) and draw (+0x78). Everything is found by its bytes (SmoothFind).
// Included by reticulayer_proxy.cpp (it uses CodeFind and ProxyLogLater).
#pragma once
#include <math.h>
#include <unordered_map>

static const int kSmoothBones = 64;  // a Sim has about 30; a skeleton with more is not blended

struct SmoothBone {
    float pos[3], rot[4];  // relative to the parent, as in the game's bone (+0x48); rot is x, y, z, w
};
static_assert(sizeof(SmoothBone) == 0x1C, "the bone's position and rotation, 7 floats");

struct SmoothPose {
    DWORD tick;
    float root[17];  // the skeleton's place in the lot (animator+0x38): 4x4, row vectors, then its kind (0: any)
    int n;
    SmoothBone bone[kSmoothBones];
};

struct SmoothTrack {
    const BYTE* skel = nullptr;
    int have = 0, cur = 0;  // poses kept (0..2), the newer one
    SmoothPose pose[2];
};

typedef int(__thiscall* SmoothFn)(void*, UINT_PTR);  // one argument each, popped by the function

struct SmoothSites {
    const BYTE *pose[2], *draw[2], *place, *world, *clock;  // [0] SAnimator, [1] Animator
    DWORD* table[2];                                        // their class tables
};

static bool g_smoothWant = false, g_smoothLog = false;
static SmoothSites g_smooth = {};
static BYTE** g_smoothApp = nullptr;  // the game's global object; its simulation at +0x1C
static std::unordered_map<const BYTE*, SmoothTrack> g_smoothTracks;
enum { kSmoothBlended, kSmoothStill, kSmoothGap, kSmoothJump, kSmoothChanged, kSmoothKinds };
static DWORD g_smoothDraws[kSmoothKinds] = {}, g_smoothPoses = 0;
static LONGLONG g_smoothQpc = 0;

// ---- the blend ----
// A bone's rotation is stored inverted (the game computes the places at 1.10.7 VA 0x6D2F10): in the skeleton,
// rotation = parent's * conj(rot), position = parent's position + parent's rotation applied to pos.
struct SmoothXf {
    float q[4], t[3], s;  // rotation, position, scale
};

static void QMul(const float* a, const float* b, float* o) {
    const float r[4] = {a[3] * b[0] + b[3] * a[0] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] + b[3] * a[1] + a[2] * b[0] - a[0] * b[2],
                        a[3] * b[2] + b[3] * a[2] + a[0] * b[1] - a[1] * b[0], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    memcpy(o, r, sizeof r);
}

static float QDot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; }

static void QConj(const float* a, float* o) { o[0] = -a[0], o[1] = -a[1], o[2] = -a[2], o[3] = a[3]; }

static void QRotate(const float* q, const float* v, float* o) {
    const float p[4] = {v[0], v[1], v[2], 0};
    float c[4], r[4];
    QConj(q, c), QMul(q, p, r), QMul(r, c, r);
    memcpy(o, r, 12);
}

// between a and b the shorter way, of length 1
static void QBlend(const float* a, const float* b, float f, float* o) {
    const float g = QDot(a, b) < 0 ? -f : f;
    float r[4];
    for (int i = 0; i < 4; ++i) r[i] = a[i] + (g * b[i] - f * a[i]);
    const float len = sqrtf(QDot(r, r));
    for (int i = 0; i < 4; ++i) o[i] = len > 0 ? r[i] / len : b[i];
}

static void VBlend(const float* a, const float* b, float f, float* o) {
    for (int i = 0; i < 3; ++i) o[i] = a[i] + f * (b[i] - a[i]);
}

static void SmoothMatrix(const SmoothXf& x, float* m) {
    const float X = x.q[0], Y = x.q[1], Z = x.q[2], W = x.q[3], s = x.s;
    const float r[16] = {s * (1 - 2 * (Y * Y + Z * Z)), s * 2 * (X * Y + Z * W), s * 2 * (X * Z - Y * W), 0,
                         s * 2 * (X * Y - Z * W), s * (1 - 2 * (X * X + Z * Z)), s * 2 * (Y * Z + X * W), 0,
                         s * 2 * (X * Z + Y * W), s * 2 * (Y * Z - X * W), s * (1 - 2 * (X * X + Y * Y)), 0,
                         x.t[0], x.t[1], x.t[2], 1};
    memcpy(m, r, sizeof r);
}

// the matrix as rotation, scale and position, or false if it is more than that (mirrored, sheared)
static bool SmoothDecompose(const float* m, SmoothXf* x) {
    x->s = sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    if (!(x->s > 1e-4f)) return false;
    const float k = 1 / x->s, a = m[0] * k, b = m[5] * k, c = m[10] * k;
    float q[4] = {(m[6] - m[9]) * k, (m[8] - m[2]) * k, (m[1] - m[4]) * k, 1 + a + b + c};
    if (a + b + c <= 0) {  // more than 120 degrees: from the largest of x, y and z
        const float xy = (m[1] + m[4]) * k, xz = (m[2] + m[8]) * k, yz = (m[6] + m[9]) * k, wx = q[0], wy = q[1], wz = q[2];
        if (a >= b && a >= c) q[0] = 1 + a - b - c, q[1] = xy, q[2] = xz, q[3] = wx;
        else if (b >= c) q[0] = xy, q[1] = 1 - a + b - c, q[2] = yz, q[3] = wy;
        else q[0] = xz, q[1] = yz, q[2] = 1 - a - b + c, q[3] = wz;
    }
    const float len = sqrtf(QDot(q, q));
    if (!(len > 1e-4f)) return false;
    for (int i = 0; i < 4; ++i) x->q[i] = q[i] / len;
    memcpy(x->t, m + 12, 12);
    float back[16];
    SmoothMatrix(*x, back);
    for (int i = 0; i < 16; ++i)
        if (!(fabsf(back[i] - m[i]) <= 0.002f * (x->s + 1))) return false;
    return true;
}

static void SmoothChild(const SmoothXf& p, const SmoothBone& b, SmoothXf* o) {
    float c[4], v[3];
    QConj(b.rot, c), QMul(p.q, c, c), QRotate(p.q, b.pos, v);
    for (int i = 0; i < 3; ++i) o->t[i] = p.t[i] + p.s * v[i];
    memcpy(o->q, c, sizeof c);
    o->s = p.s;
}

// The pose between a and b (f: 0 a .. 1 b) into *o. chain: the bones from the skeleton's top one down to the first that
// branches. When a walking or turning animation ends, the game moves the Sim's place and moves the skeleton back by as
// much, in one tick; blended each on its own the two would not cancel out on the way. So these bones are blended by
// where they are in the lot, and their stored values follow from that. False: it jumped too far (more than a tile or a
// quarter turn), or its place is not a plain one: nothing to blend.
static bool SmoothBlend(const SmoothPose& a, const SmoothPose& b, const int* chain, int nc, float f, SmoothPose* o) {
    SmoothXf pa, pb, po;
    if (!SmoothDecompose(a.root, &pa) || !SmoothDecompose(b.root, &pb)) return false;
    *o = b;
    for (int i = 0; i < b.n; ++i) {
        VBlend(a.bone[i].pos, b.bone[i].pos, f, o->bone[i].pos);
        QBlend(a.bone[i].rot, b.bone[i].rot, f, o->bone[i].rot);
    }
    QBlend(pa.q, pb.q, f, po.q), VBlend(pa.t, pb.t, f, po.t);
    po.s = pa.s + f * (pb.s - pa.s);
    SmoothMatrix(po, o->root);
    o->root[16] = 0;
    for (int k = 0; k < nc; ++k) {
        const int i = chain[k];
        SmoothXf ca, cb, co;
        SmoothChild(pa, a.bone[i], &ca), SmoothChild(pb, b.bone[i], &cb);
        QBlend(ca.q, cb.q, f, co.q), VBlend(ca.t, cb.t, f, co.t);
        co.s = po.s;
        float c[4], d[3] = {(co.t[0] - po.t[0]) / po.s, (co.t[1] - po.t[1]) / po.s, (co.t[2] - po.t[2]) / po.s};
        QConj(po.q, c), QRotate(c, d, o->bone[i].pos);
        QConj(co.q, c), QMul(c, po.q, o->bone[i].rot);
        pa = ca, pb = cb, po = co;
    }
    const float d[3] = {pb.t[0] - pa.t[0], pb.t[1] - pa.t[1], pb.t[2] - pa.t[2]};
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= 9 && fabsf(QDot(pa.q, pb.q)) >= 0.7071f;  // a tile is 3 long
}

// ---- the game's data ----
static BYTE*& SmoothPtr(const BYTE* p, DWORD off) { return *reinterpret_cast<BYTE**>(const_cast<BYTE*>(p) + off); }

static BYTE* SmoothSim() {
    BYTE* app = *g_smoothApp;
    return app ? SmoothPtr(app, 0x1C) : nullptr;
}

static BYTE* SmoothSkel(const BYTE* anim) {
    BYTE* holder = SmoothPtr(anim, 8);
    return holder ? SmoothPtr(holder, 4) : nullptr;
}

// the skeleton's bones, or 0 (none, or more than kSmoothBones); an entry can be null
static int SmoothBones(const BYTE* skel, BYTE*** b) {
    *b = reinterpret_cast<BYTE**>(SmoothPtr(skel, 0x7C));
    const ptrdiff_t n = reinterpret_cast<BYTE**>(SmoothPtr(skel, 0x80)) - *b;
    return *b && n > 0 && n <= kSmoothBones ? (int)n : 0;
}

static bool SmoothRead(const BYTE* anim, const BYTE* skel, SmoothPose* p) {
    BYTE** b;
    p->n = SmoothBones(skel, &b);
    memcpy(p->root, anim + 0x38, sizeof p->root);
    for (int i = 0; i < p->n; ++i)
        if (b[i]) memcpy(&p->bone[i], b[i] + 0x48, sizeof(SmoothBone));
        else memset(&p->bone[i], 0, sizeof(SmoothBone));
    return p->n > 0;
}

// p into the skeleton and its place, and every bone's place in the skeleton computed from them
static void SmoothWrite(BYTE* anim, BYTE* skel, const SmoothPose& p) {
    BYTE** b;
    if (SmoothBones(skel, &b) == p.n)
        for (int i = 0; i < p.n; ++i)
            if (b[i]) memcpy(b[i] + 0x48, &p.bone[i], sizeof(SmoothBone));
    reinterpret_cast<SmoothFn>((UINT_PTR)g_smooth.place)(anim, reinterpret_cast<UINT_PTR>(p.root));
    reinterpret_cast<SmoothFn>((UINT_PTR)g_smooth.world)(skel, 1);
}

static int SmoothChain(const BYTE* skel, int* chain) {
    BYTE** b;
    const int n = SmoothBones(skel, &b);
    int nc = 0;
    for (const BYTE* t = SmoothPtr(skel, 0x78); t && nc < 4; t = SmoothPtr(t, 0x40)) {
        if (nc && SmoothPtr(t, 0x38)) break;  // it has a sibling: the bone above branches
        int i = 0;
        while (i < n && b[i] != t) ++i;
        if (i == n) break;
        chain[nc++] = i;
    }
    return nc;
}

// How far the game's clock is into the next tick, 0..1: the milliseconds collected (+0xBC) of a tick's length (+0xC0).
// A second timer (+0xC4: collected, length) must be full, too, before a tick runs. It can lag behind the first by any
// part of a tick (a change of speed empties only the first), so the one further behind counts. While the game is paused they go round, but no tick is counted (+0x98): then 1, the last tick's own pose.
static float SmoothPhase(const BYTE* sim) {
    static DWORD tick = 0;
    static int ms = 0;
    static bool held = false;
    const DWORD t = *reinterpret_cast<const DWORD*>(sim + 0x98);
    const int m = *reinterpret_cast<const int*>(sim + 0xBC), len = *reinterpret_cast<const int*>(sim + 0xC0);
    if (t != tick) held = false;
    else if (m < ms) held = true;
    tick = t, ms = m;
    if (held) return 1;
    const DWORD* second = reinterpret_cast<const DWORD*>(sim + 0xC4);
    const float f = len <= 0 || m >= len ? 1 : m <= 0 ? 0.0f : (float)m / len;
    return second[0] >= second[1] ? f : fminf(f, (float)second[0] / second[1]);
}

// ---- the hooks ----
template <int K>
static int __fastcall SmoothPoseHook(BYTE* anim, void*, UINT_PTR arg) {
    const int r = reinterpret_cast<SmoothFn>((UINT_PTR)g_smooth.pose[K])(anim, arg);  // poses a carried object, too: before any use of the map
    const BYTE* sim = SmoothSim();
    const BYTE* skel = SmoothSkel(anim);
    if (!sim || !skel) {
        g_smoothTracks.erase(anim);
        return r;
    }
    const DWORD tick = *reinterpret_cast<const DWORD*>(sim + 0x98);
    if (g_smoothTracks.size() > 512)  // animators are not followed to their end: drop the ones not posed for a while
        for (auto i = g_smoothTracks.begin(); i != g_smoothTracks.end();)
            tick - i->second.pose[i->second.cur].tick > 100 ? i = g_smoothTracks.erase(i) : ++i;
    SmoothTrack& t = g_smoothTracks[anim];
    if (t.skel != skel) t.have = 0, t.skel = skel;
    if (!t.have) t.have = 1;
    else if (t.pose[t.cur].tick != tick) t.cur ^= 1, t.have = 2;  // (again in the same tick: the newer one anew)
    t.pose[t.cur].tick = tick;
    if (!SmoothRead(anim, skel, &t.pose[t.cur])) g_smoothTracks.erase(anim);
    ++g_smoothPoses;
    return r;
}

// the pose to draw now: into *mix, with the tick's own (to put back) in *own; or why not
static int SmoothMix(const BYTE* anim, const BYTE* skel, SmoothPose* own, SmoothPose* mix) {
    const BYTE* sim = SmoothSim();
    if (!sim || !skel) return kSmoothGap;
    const float f = SmoothPhase(sim);
    const auto i = g_smoothTracks.find(anim);
    if (i == g_smoothTracks.end() || i->second.have < 2 || i->second.skel != skel) return kSmoothGap;
    const SmoothTrack& t = i->second;
    const SmoothPose &a = t.pose[t.cur ^ 1], &b = t.pose[t.cur];
    // the tick is counted once all objects had their turn: b is the last tick's if the count is one more
    if (b.tick - a.tick != 1 || *reinterpret_cast<const DWORD*>(sim + 0x98) - b.tick > 1 || a.n != b.n) return kSmoothGap;
    if (f >= 1) return kSmoothStill;
    // posed again by the draw itself (other clothes: +0xD9, +0xDA), or changed since the tick
    if (anim[0xD9] || anim[0xDA] || !SmoothRead(anim, skel, own) || own->n != b.n || memcmp(own->root, b.root, 64) ||
        memcmp(own->bone, b.bone, b.n * sizeof(SmoothBone)))
        return kSmoothChanged;
    int chain[4];
    const int nc = SmoothChain(skel, chain);
    return SmoothBlend(a, b, chain, nc, f, mix) ? kSmoothBlended : kSmoothJump;
}

// smooth_sims=2: the counters of every 10 seconds (the game ends without unloading the DLL: no line at exit)
static void SmoothLog(LONGLONG now) {
    static LONGLONG next = 0;
    LARGE_INTEGER fq;
    QueryPerformanceFrequency(&fq);
    if (now < next) return;
    DWORD* d = g_smoothDraws;
    if (next)
        ProxyLogLater(L"smooth_sims: 10 s: %lu poses, %lu draws blended (%.1f us each); as posed: %lu paused or on the tick, %lu"
                      L" without two ticks in a row, %lu jumped, %lu changed since the tick", g_smoothPoses, d[kSmoothBlended],
                      d[kSmoothBlended] ? 1e6 * g_smoothQpc / fq.QuadPart / d[kSmoothBlended] : 0.0, d[kSmoothStill],
                      d[kSmoothGap], d[kSmoothJump], d[kSmoothChanged]);
    next = now + 10 * fq.QuadPart;
    memset(d, 0, sizeof g_smoothDraws), g_smoothPoses = 0, g_smoothQpc = 0;
}

template <int K>
static int __fastcall SmoothDrawHook(BYTE* anim, void*, UINT_PTR arg) {
    const SmoothFn draw = reinterpret_cast<SmoothFn>((UINT_PTR)g_smooth.draw[K]);
    LARGE_INTEGER q0, q1, q2, q3;
    QueryPerformanceCounter(&q0);
    SmoothPose own, mix;
    BYTE* skel = SmoothSkel(anim);
    const int kind = SmoothMix(anim, skel, &own, &mix);
    ++g_smoothDraws[kind];
    if (kind != kSmoothBlended) return draw(anim, arg);
    SmoothWrite(anim, skel, mix);
    QueryPerformanceCounter(&q1);
    const int r = draw(anim, arg);
    QueryPerformanceCounter(&q2);
    if (SmoothSkel(anim) == skel) SmoothWrite(anim, skel, own);
    QueryPerformanceCounter(&q3);
    g_smoothQpc += q1.QuadPart - q0.QuadPart + q3.QuadPart - q2.QuadPart;
    if (g_smoothLog) SmoothLog(q3.QuadPart);
    return r;
}

// ---- finding it ----
// Sims.exe 1.10.7 VAs: SAnimator (table 0x991960) pose 0x5D33B0, draw 0x5D09D0; Animator (table 0x9907D4) 0x57FA70,
// 0x57E060; place 0x57F2F0 (animator+0x38 and the skeleton's copy of it; slot +0xB8 of both tables), world 0x6D2B40.
static const char kSmoothPose0[] =
    "53 8B DC 83 EC 08 83 E4 F8 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 53 81 EC 00 01 00 00 "
    "A1 ?? ?? ?? ?? 33 C5 89 45 EC 56 57 50 8D 45 F4 64 A3 00 00 00 00 8B F9 89 BD 18 FF FF FF 8B 07 8B 40 34 FF D0";
static const char kSmoothDraw0[] =
    "55 8B EC 6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 81 EC 9C 01 00 00 A1 ?? ?? ?? ?? 33 C5 89 45 F0 56 57 50 8D 45 F4 64 A3 00 00 "
    "00 00 8B F9 89 BD 5C FE FF FF 8B 8F 44 01 00 00 8B 75 08 89 B5 78 FE FF FF F6 81 38 06 00 00 01";
static const char kSmoothPose1[] =
    "55 8B EC 83 EC 18 A1 ?? ?? ?? ?? 33 C5 89 45 FC 57 8B F9 8B 07 8B 80 AC 00 00 00 FF D0 85 C0 0F 84 EA 01 00 00 8B 07 8B CF 56 8B "
    "40 34 FF D0 8B 17 8B F0 8B CF 89 75 E8 FF 52 38 8B 47 10 89 B7 B4 00 00 00";
static const char kSmoothDraw1[] =
    "53 8B DC 83 EC 08 83 E4 F8 83 C4 04 55 8B 6B 04 89 6C 24 04 8B EC 6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 53 81 EC 68 01 00 00 "
    "A1 ?? ?? ?? ?? 33 C5 89 45 EC 56 57 50 8D 45 F4 64 A3 00 00 00 00 8B F9 8B 43 08 89 85 A8 FE FF FF 8B 07 8B 80 AC 00 00 00 FF D0";
static const char kSmoothPlace[] = "55 8B EC 56 8B F1 57 8B 7D 08 8B 07 89 46 38 8B 47 04 89 46 3C 8B 47 08 89 46 40";
static const char kSmoothWorld[] =
    "55 8B EC 51 80 7D 08 00 53 56 8B F1 89 75 FC 8D 9E BC 00 00 00 75 0E 8B 86 B8 00 00 00 3B 03 0F 84 ?? ?? ?? ?? 8B 4E 78";
// the animation clock: the global object's address 10 bytes in, its simulation at +0x1C, the tick count at +0x98
static const char kSmoothClock[] =
    "80 BE A8 00 00 00 00 8B C8 A1 ?? ?? ?? ?? 8B 40 1C 66 0F 6E 90 98 00 00 00 0F 5B D2 75 26 66 0F 6E C7";
// only for the offsets relied on: the tick loop (+0xBC, +0xC0, +0xC4), a bone's rotation and position, the skeleton's bones
static const char kSmoothLoop[] =
    "8B 87 BC 00 00 00 3B 87 C0 00 00 00 0F 8C ?? ?? ?? ?? 0F 1F 40 00 8D 8F C4 00 00 00 E8 ?? ?? ?? ?? 85 C0 0F 84 ?? ?? ?? ?? "
    "8B 87 C0 00 00 00 8B CF 29 87 BC 00 00 00 E8";
static const char kSmoothTimer[] = "8B 01 8B 51 04 3B C2 72 0A 2B C2 89 01 B8 01 00 00 00 C3 33 C0 C3";  // the second timer
static const char kSmoothRot[] =
    "8B 45 C8 8D 4D E0 F3 0F 10 5D D0 F3 0F 10 4D DC 0F 28 C3 F3 0F 10 65 D4 F3 0F 10 78 60 F3 0F 10 68 54 F3 0F 10 70 58";
static const char kSmoothPos[] = "F3 0F 10 5E 48 F3 0F 11 4D B8";
static const char kSmoothList[] = "8B BE 80 00 00 00 8B 4E 7C 2B F9 C1 FF 02 85 FF 7E 51 8B 04 91 42 85 C0 74";

// All of it in the tn bytes of code at t, each exactly once, and the two class tables in the rn bytes of constants at
// r: the one place each that holds the class's pose, draw and place functions at their slots. nullptr, or why not.
static const char* SmoothFind(const BYTE* t, DWORD tn, const BYTE* r, DWORD rn, SmoothSites* s) {
    static char why[96];
    const BYTE* unused;
    const struct {
        const char* pat;
        const BYTE** to;
        const char* what;
    } find[] = {{kSmoothPose0, &s->pose[0], "the Sims' pose function"}, {kSmoothDraw0, &s->draw[0], "the Sims' draw function"},
                {kSmoothPose1, &s->pose[1], "the objects' pose function"}, {kSmoothDraw1, &s->draw[1], "the objects' draw function"},
                {kSmoothPlace, &s->place, "the place function"}, {kSmoothWorld, &s->world, "the skeleton function"},
                {kSmoothClock, &s->clock, "the animation clock"}, {kSmoothLoop, &unused, "the tick loop"},
                {kSmoothRot, &unused, "the bones' rotation"}, {kSmoothPos, &unused, "the bones' position"},
                {kSmoothList, &unused, "the skeleton's bones"}, {kSmoothTimer, &unused, "the second timer"}};
    for (const auto& w : find) {
        const BYTE* at[2];
        const int c = CodeFind(t, tn, w.pat, at);
        if (c != 1) {
            snprintf(why, sizeof why, "%s found %d times, not once (another game version?)", w.what, c);
            return why;
        }
        *w.to = at[0];
    }
    for (int k = 0; k < 2; ++k) {
        int c = 0;
        for (DWORD i = 0; i + 0xBC <= rn; i += 4) {
            const DWORD* v = reinterpret_cast<const DWORD*>(r + i);
            if (v[0x50 / 4] != (DWORD)(UINT_PTR)s->pose[k] || v[0x78 / 4] != (DWORD)(UINT_PTR)s->draw[k] || v[0xB8 / 4] != (DWORD)(UINT_PTR)s->place) continue;
            s->table[k] = const_cast<DWORD*>(v), ++c;
        }
        if (c != 1) {
            snprintf(why, sizeof why, "class table %d found %d times, not once (another game version?)", k + 1, c);
            return why;
        }
    }
    return nullptr;
}

static void SmoothApply() {
    if (!g_smoothWant) return;
    BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const BYTE *text = nullptr, *rdata = nullptr;
    DWORD tn = 0, rn = 0;
    SmoothSites s{};
    const char* why = !CodeSection(base, &text, &tn) || !CodeSection(base, &rdata, &rn, ".rdata")
                          ? "Sims.exe has no .text or no .rdata section" : SmoothFind(text, tn, rdata, rn, &s);
    if (!why) {
        g_smooth = s;  // before a hook can run
        g_smoothApp = *reinterpret_cast<BYTE** const*>(s.clock + 10);
        const DWORD hook[4] = {(DWORD)(UINT_PTR)&SmoothPoseHook<0>, (DWORD)(UINT_PTR)&SmoothDrawHook<0>,
                               (DWORD)(UINT_PTR)&SmoothPoseHook<1>, (DWORD)(UINT_PTR)&SmoothDrawHook<1>};
        BYTE* at[4];
        const BYTE* bytes[4];
        const DWORD lens[4] = {4, 4, 4, 4};
        for (int i = 0; i < 4; ++i)
            at[i] = reinterpret_cast<BYTE*>(s.table[i / 2] + (i % 2 ? 0x78 : 0x50) / 4), bytes[i] = reinterpret_cast<const BYTE*>(&hook[i]);
        bool notRestored = false;
        why = CodeWrite(4, at, bytes, lens, &notRestored);
        if (notRestored) ProxyLogLater(L"smooth_sims: a page's protection could not be restored (it stays writable)");
    }
    if (why) {
        g_smoothApp = nullptr;
        ProxyLogLater(L"smooth_sims: NOT applied: %hs", why);
    } else
        ProxyLogLater(L"smooth_sims: applied (class tables at +0x%X and +0x%X): Sims and carried objects drawn between their last two ticks",
                      (DWORD)((BYTE*)s.table[0] - base), (DWORD)((BYTE*)s.table[1] - base));
}
