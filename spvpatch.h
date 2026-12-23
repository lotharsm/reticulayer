// spvpatch.h - the SPIR-V patcher: rewrites texture reads in the game's fragment shaders (the "twins") and builds the
// layer's compute passes. Contents:
//   struct Rule          what to patch (one field per filter; the comments there describe each filter)
//   PatchSmooth          one entry for every twin, three paths:
//                        - outline (Rule::outline / picture): the sprite twins: outline, soften, FSR / EASU, upscale,
//                          corner alpha, seam and hole marks, the sprite_cache bake
//                        - world copy (Rule::edgeAA, per read): the #15 world twin: edge_aa, edge_depth, creases,
//                          seam_blend, hole_fill, seam snap
//                        - plain: the "smooth" patch described below
//                        *extraDone reports which optional parts were applied (enum ExtraDone)
//   TileDecl / TileLoad / TileRead       pass_tiles: group-shared tiles for the compute passes
//   AddToEntryPoint      one more variable in the entry point interface (pass_tiles; PatchSpriteRead's second output)
//   PatchSpriteRead      sprite_cache: the game's shader reading a baked copy, with the twin's mark tail
//   DepthFlagsModule, EdgeProductsModule, CreaseMaskModule   the compute passes (crease_flags, edge_aa_prepass,
//                        crease_mask)
//
// Plain smooth patch: every `OpImageSampleImplicitLod %vec4 <load of the target sampler2D> <uv>` (no image operands) becomes:
//   size  = textureSize(tex, 0)
//   p     = uv * size - 0.5;  f = fract(p);  i0 = floor(p)  (clamped to the texture, like CLAMP_TO_EDGE)
//   t00..t11 = texelFetch of the four neighbours
//   w     = bilinear weight * keep, where keep = 1 if the shader would keep that texel:
//           its alpha passes the shader's alpha test (Rule::alphaMin) and, if the shader also discards
//           by a second texture (mask / depth, float or unsigned integer), that texture's texel at the
//           same position passes too
//   alpha = texelFetch(tex, clamp(floor(uv * size)), 0).a   (the nearest texel, exactly as NEAREST)
//   rgb   = sum(w * t.rgb) / sum(w * t.a) * alpha
//           (the textures are premultiplied: filtered straight colour, premultiplied by the nearest alpha;
//            discarded or transparent texels add no colour, and rgb never exceeds alpha)
// so coverage and alpha tests stay pixel-identical to the original, and only colour inside a sprite is
// smoothed. The result keeps the original instruction's id, so the rest of the shader is unchanged.
#pragma once
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>
#include <map>
#include <functional>
#include <cstdlib>

namespace spvpatch {

// What to patch. The first fields say which neighbour texels count: the ones the shader itself would keep.
struct Rule {
    float alphaMin = 0.0f;  // keep if alpha > alphaMin (alphaInclusive: alpha >= alphaMin)
    bool alphaInclusive = false;
    int maskSet = -1;       // optional second texture read at the same texel position (red channel)
    uint32_t maskBinding = 0;
    bool maskGreater = true;  // keep if mask > maskValue (false: mask < maskValue)
    float maskValue = 0.0f;
    // Integer mask (e.g. R8_UINT): keep if (mask.r % maskMod) != maskNot; maskGreater/maskValue are unused.
    bool maskUint = false;
    uint32_t maskMod = 256;
    uint32_t maskNot = 255;
    // Smoother outlines: draw a pixel when the bilinear coverage of the kept texels is >= 0.5, instead of
    // when its nearest texel is kept (see PatchSmooth).
    bool outline = false;
    // With outline: soft edges. Pixels with coverage >= 0.5 stay opaque; outside them alpha falls from 1 to 0
    // within one screen pixel: clamp((coverage - 0.5) / fwidth(coverage) + 1, 0, 1). Walls only: an object's alpha
    // test cuts the ramp, and objects cannot take a depth bias (their soft pixels hid the next tile of a
    // multi-tile object).
    bool soften = false;
    // With soften: soft edge pixels write their depth farther away, so a sprite drawn just after them at
    // nearly the same depth (a wall cap next to the wall face) still covers them. The shader's single
    // FragDepth store becomes depth + (1 - ramp) * (softBiasPx * fwidth(depth) + softBiasAbs).
    float softBiasPx = 0.0f, softBiasAbs = 0.0f;
    // The colour is only read inside the mask's area (#22 reads it at uv * maskSize / colourSize): clamp the
    // colour's corner texels to the mask's size too, so a larger colour texture adds no texels from outside.
    bool colourInMaskArea = false;
    // end_bias= : with outline, the pixel column at one end of the quad (u within |dFdx(u)| of 0 or 1) stores its
    // depth endBiasPx * fwidth(depth) + endBiasAbs farther away, at the end whose depth is nearer (the depth grows
    // towards the other end). Meant for wall corners, where the end column of one wall wins the depth test against
    // the wall that should cover it.
    float endBiasPx = 0.0f, endBiasAbs = 0.0f;
    // fsr= : with outline, the colour comes from the edge-adaptive upscaler of AMD FidelityFX Super Resolution 1
    // (EASU, MIT licence): 12 texels around the pixel through the same keep rule (excluded texels weigh 0),
    // weighted by alpha and by a Lanczos-like kernel that is stretched along the local edge, so edges stay sharp.
    // Each channel is limited to the range of the kept 2x2 corners (no halos), and where the EASU alpha sum is
    // small against the bilinear one, the bilinear colour is used. Coverage, alpha, mask and depth are unchanged.
    // fsrSharp > 0 adds a single-pass sharpen: detail = fsrSharp * (colour - mean straight colour of the kept
    // taps), scaled down uniformly (no hue shift) so that no channel leaves that range.
    bool fsr = false;
    float fsrSharp = 0.0f;
    // outlineGauss > 0 (with fsr): the cut (and with soften the ramp) uses the coverage of the 12 fsr taps with
    // Gauss weights (sigma outlineGauss texels), normalised over the 12, so complementary tiles still add up to 1.
    // The kept-corner guard, R and corner_alpha stay bilinear (an opaque pixel always has a kept corner). Where the 12
    // taps hold one isolated texel (a lone texel or a 1-texel hole) the cut stays bilinear, so those keep their size.
    float outlineGauss = 0.0f;
    // upscale= (2D pictures and UI, #15: no discard, one read): FSR 1 EASU for colour and alpha, only where the draw
    // is magnified: where a screen pixel spans less than pictureGate texels (fwidth of the texel position) on both
    // axes. Elsewhere (1:1 copies, minified fills) the game's own sample is used unchanged. Alpha is filtered too
    // (EASU, limited to the range of the 2x2 corners), with no coverage cut, since the shader has no alpha test
    // and blend-off pipelines would write the cut pixels. Magenta texels (the game's colour key, taken as r, b > 0.94
    // and g < 0.06: the art uses 255,0,255 and, in the Magic Town background under its river, 252,4,252) give no
    // colour, but keep their alpha; where no corner gives colour, the game's sample is used. pictureStraight: the
    // pipeline blends straight alpha (SRC_ALPHA): the texels are taken as straight
    // and the result is straight; otherwise premultiplied in and out. Implies outline and fsr in the patch.
    bool picture = false;
    bool pictureStraight = false;
    float pictureGate = 0.8f;
    // pictureBranch (upscale_branch=1): the magnification test runs before the filter and branches around it, so
    // draws that are not magnified (the final 1:1 copy, minified fills) skip the filter instead of computing it and
    // throwing it away; same image (the same test on the same fwidth, in the entry block). Only for a shader whose
    // function is one block and without soften, depth bias or seam marks (the #15 picture shader); else the select.
    bool pictureBranch = false;
    // upscale_soft= (with picture): after EASU and the sharpen, colour and alpha move pictureSoft (0..1) of the way to
    // plain bilinear (colour from the kept corners, alpha from all four). Equal in flat areas, so it softens edges only:
    // icon and text outlines blend into the background instead of ending in a hard 1-pixel step. 0 = off (no code).
    float pictureSoft = 0.0f;
    // fsr_coherence= : with fsr, EASU's edge length (len2) is scaled by how well the four direction estimates agree,
    // |sum w*d|^2 / (sum w*|d|)^2 (1 on a clean edge, near 0 where gradients point every way, as in foliage): noisy
    // texture gets EASU's round, soft kernel instead of a stretched one that turns noise into swirls.
    bool fsrCoherence = false;
    // fsr_alpha= : with outline and fsr, the alpha of a drawn pixel is EASU over all taps (as the upscale twins
    // filter it), limited to the range of the 2x2 corners, instead of R's (the nearest kept texel's). For
    // premultiplied sprites with anti-aliased alpha inside them (the #23 bubble icons: black ink at partial alpha
    // over the white bubble), whose half-transparent texels otherwise stay whole-texel blocks: a grey hatch along
    // shallow ink lines. The drawn pixels (the outline cut) are unchanged.
    bool fsrAlpha = false;
    // corner_alpha= : with outline (not for pictures), the alpha of a drawn pixel is the bilinear alpha of the kept
    // 2x2 corners, sum(w * keep * a) / sum(w * keep), instead of R's: translucent sprites (curtains, fountain water)
    // fade smoothly instead of in whole-texel blocks. Not kept texels never count, so piece joins and silhouettes stay
    // opaque (all kept corners opaque: exactly 1). The drawn pixels, the mask and the depth are unchanged. fsrAlpha
    // takes precedence.
    bool cornerAlpha = false;
    // edge_aa=: instead of filtering, on the 1:1 world copy (the pixel's texel by texelFetch), smoothing along long
    // straight edges only: the RGB structure tensor of Sobel gradients over the 5x5 around the pixel (tent weights,
    // 7x7 texels read) gives the edge direction and its coherence; mix = edgeAAStrength * smoothstep(c0, c1, coherence^2)
    // * smoothstep(e0, e1, tensor trace); the pixel moves by mix * (tent average of 5 bilinear samples at -2..2 texels
    // along the edge - the pixel). Across the edge nothing is averaged, so the edge stays as sharp; its 1-pixel steps
    // (the hard cut's aliasing) are averaged out. Texture detail is rarely coherent over 5x5 and stays.
    // eaEnergy (edge_aa_energy=1): the coherence and the edge direction come from a second tensor whose window samples
    // are also weighted by their own gradient energy (sxx + syy), so a strong edge outweighs the grain of a texture next
    // to it (lawn); the trace gate keeps the plain tensor.
    bool edgeAA = false, eaEnergy = false;
    float edgeAAStrength = 1.0f, eaC0 = 0.6f, eaC1 = 0.8f, eaE0 = 0.0003f, eaE1 = 0.001f;
    // edge_depth= (with edgeAA): object outlines from the world's depth, read from a second texture at descriptor set
    // edSet, binding 0 (same type as the colour texture, same size; .r = depth). Over the 7x7 depth texels around the
    // pixel: a texel is a step where its depth differs from a 4-neighbour's by more than edT; weight 1 on a step,
    // 0.5 next to one; the edge runs along the principal axis of the tent-weighted (3-|dx|)(3-|dy|) covariance of the
    // step positions in the 5x5; mix = edStrength * weight * smoothstep(edC0, edC1, (l1 - l2) / (l1 + l2)); the
    // edge_aa result moves by mix * (tent average of the raw texels at -edAlong..edAlong along the edge, bilinear,
    // weights edAlong + 1 - |k|, minus it). Tile seams and surfaces have no depth step and keep edge_aa's result.
    bool edgeDepth = false;
    uint32_t edSet = 1;
    float edStrength = 1.0f, edT = 0.002f, edC0 = 0.4f, edC1 = 0.7f;
    int edAlong = 5;
    // edge_crease= (with edgeDepth): creases between flat surfaces that meet without a depth step (a wall's top and
    // its face, a wall's foot on the floor). Walls and floors have exactly planar depth; where two meet, the depth's
    // second difference along x or y exceeds ecT while it stays within ecQ two and three texels to both sides (texels
    // read up to 6 away along x and y). Where no depth step is within 1 texel, those crease texels take edge_depth's
    // place: same weight, covariance and coherence gate, times (1 - smoothstep(ecR0, ecR1, share of the window's
    // kinks that are not flat on both sides: rough depth such as the terrain)) and smoothstep(ecC0, ecC1, the largest
    // channel difference across the line, 1.5 texels to either side); lines within ecAng (as a sine) of horizontal or
    // vertical have no steps and are left. Its tent average leaves out taps whose texel's depth differs from the
    // pixel's by more than edT (another object in front).
    bool edgeCrease = false;
    float ecStrength = 1.0f, ecT = 1e-5f, ecQ = 0.25e-5f, ecR0 = 0.2f, ecR1 = 0.4f, ecC0 = 0.04f, ecC1 = 0.10f, ecAng = 0.17f;
    // crease_flags= (with edgeDepth): the per-texel depth flags come from a flag image the layer fills once per depth copy
    // (DepthFlagsModule, a compute pass) instead of from the depth: a third texture at set edSet, binding 1 (same type as
    // the colour texture), 2 texels larger than the depth on every side and read at the pixel's texel + 2: r = step,
    // g / b = kink along x / y, a = crease texel, each 0 or 1. P reads the 3x3's flags (9 reads instead of 21 depth texels)
    // and branches on crease texels in the 3x3 directly; A and B take the 5x5's flags from it (16 more reads instead of
    // about 105 depth texels). The depth itself is still read for the crease blur's tap guard, the seam blend and the hole
    // fill. Same flags, same arithmetic after them: the same image.
    bool edFlags = false;
    // edge_aa_prepass= (with edgeAA and edgeDepth): edge_aa's Sobel products of each texel (sxx, sxy, syy, summed over R, G
    // and B, as the tensor below sums them) come from a products image the layer fills once per depth copy
    // (EdgeProductsModule, a compute pass on the world image) instead of 25 Sobels over 49 colour texels: a fourth texture
    // at set edSet, binding 2, 2 texels larger than the image on every side and read at the window texel + 2. With eaEnergy
    // it holds them weighted already, and the 5x5 window is 9 linear samples. The world image itself is at binding 4 with a
    // linear sampler: the samples along the edge are one read each, and none where the pixel stays as it is. The gates and
    // the tangent are unchanged: the same image within 2 levels.
    bool eaPre = false;
    // crease_mask= (with edgeDepth and edFlags): each texel's branch, weight and direction come from a mask image the
    // layer fills after each flag pass (CreaseMaskModule, from the same flags and arithmetic): a fifth texture at set
    // edSet, binding 3, read at the pixel's texel: r = the weight (A: depth-edge blur; B: crease blur without its colour
    // contrast), g / b = the direction (cos, sin), a = 1 (a step in the 3x3: A), 2 (no step, a crease texel in the 3x3:
    // B) or 0. A runs only where its weight is above 0, B likewise (then only the contrast and the guarded average);
    // hole_fill still branches on a step in the 3x3 (a = 1).
    bool ecMask = false;
    // seam_blend= : each tile piece of a wall or multi-tile object is its own draw and only sees its own texture, so two
    // pieces meet with a full texel step in one pixel. seamMark (sprites, with outline): a drawn, opaque pixel within
    // half a texel of its piece's right end (the texel column right of it clamped away or not kept, the left one kept)
    // writes the alpha kSeamR / 255 to the world image, at the left end kSeamL / 255 (the world image's alpha is 255
    // everywhere otherwise); right and left as on screen, also where the draw mirrors its texture. The colour still blends with the true alpha: it goes to a second output (Location 0,
    // Index 1) and the layer switches the twin pipeline's blend factors to SRC1_ALPHA (dual-source blending), so the
    // colour and the depth stay exactly as without the mark. seamBlend (world copy, with edgeDepth): where an R run
    // meets an L run in the same row (runs up to 3 pixels, the pixel above or below marked alike, depth within seamT
    // across the join), each pixel moves w = 0.5 - j / (a + b) of the way to the first pixel across the join (j: its
    // distance to the join in pixels, a, b: the run lengths, a + b = one texel), as one bilinear filter over both
    // pieces would give it. seamSnap (every #15 world twin): an output alpha of a mark becomes 1 again, so the copies
    // (which blend by alpha) never see a mark. Without a world twin (edge_skip_1x) the marks stay: at most 2/255 off.
    bool seamMark = false, seamBlend = false, seamSnap = false;
    float seamT = 0.0005f;
    // hole_fill= : where overlapping draws of one object share a texel corner, each one's outline cut can leave a pixel
    // or two that none of them draws (pinholes in foliage). holeMark (sprites, with outline, the seam marks' output): a
    // drawn, opaque pixel of a draw magnified at least holeGate times (fwidth of the texel position below 1 / holeGate on
    // both axes) and without a seam mark stores the alpha kHole / 255; a translucent pixel stores a + 3/255 (1 - a), so
    // over a mark the blend gives 255 (never a seam mark), over 255 the same 255. holeFill (world copy, with edgeDepth):
    // a pixel whose 4 neighbours are all nearer than it by more than edT, or a pair of such pixels side by side (3
    // neighbours each, the 4th the other one, whose other 3 are nearer than it), takes the mean of those neighbours
    // when at least 2 of them carry a mark (252..254: the proof that the view is magnified; translucent foliage pixels
    // over the hole's draw lose theirs). At holeGate 2.62 or more a missing texel of the art covers at least 3 pixels,
    // so only the cut's holes qualify. seamSnap also snaps kHole when holeFill is on.
    bool holeMark = false, holeFill = false;
    float holeGate = 2.62f;
    // sprite_cache= (spBake, with outline and the colour store in one block): the bake variant that makes a sprite's copy.
    // Its colour store writes the block's result (the patched sample, before the shader's vertex colour) to Location 0,
    // and a second output at Location 1 (no Index) gets vec4(the mask / depth texel at R (.r), g, 0, 1). g: of an
    // opaque pixel the alpha it would store (its seam mark, else its hole mark, else 1); else 0, with soften the ramp
    // times kSoftTop (the read's depth bias needs it). Without a mask texture there is one output, and g is its alpha
    // (not opaque: the alpha, at most kSoftTop). The shader's own discards stay (discarded pixels keep the copy's clear
    // value 0); its FragDepth store is left (the bake has no depth attachment).
    bool spBake = false;
    // sprite_cache=, corner_alpha=: an opaque pixel (the marks: seam_blend, hole_fill) is one whose alpha is at least
    // kOpaqueTol = 254.5 / 255 (it stores 255) instead of 1. The alpha of a pixel whose kept corners are all opaque
    // comes out as 1 or 1 - 1 ulp (float rounding of the weights and the division), so the plain test flips with the
    // pixel's place on screen: marks would be missing on single pixels, and the bake and the read must not see that.
    bool opaqueTol = false;
    // sprite_quick= (1, 2 or 3 = both): two short ways through the sprite block, chosen per 2x2 pixels (so the derivatives in it stay defined).
    // 1: no kept corner in any of the four: discarded right after the 4 corner reads, as the shader's own alpha test would
    // after all the work (about half of a floor tile's rectangle). 2: all 12 taps kept and opaque in all four: the same
    // arithmetic with every alpha and keep flag the constant 1, which folds away. The same image. Not for pictures.
    int quick = 0;
    // sprite_cache=: the texel position p = uv * size - 0.5 moved by (tieBiasX, tieBiasY) texels. At a whole scale some
    // pixels sit exactly on p = an integer (floor picks the 2x2 group) or on equal weights of two corners (fx + fy = 1,
    // fx = fy); there the GPU's rounding of the interpolated uv decides, which differs between the game's quad and the
    // bake's. The bias decides instead, the same way in the twin and the bake, and as an exact evaluation would: p = n
    // floors to n (both positive), later corners win equal weights (c00, c10, c01, c11: y larger than x, so c01 over c10
    // and c11 over c00).
    bool tieBias = false;
    float tieBiasX = 5e-4f, tieBiasY = 1.25e-3f;
};
static const uint32_t kSeamR = 254, kSeamL = 253;  // seam_blend: the marks, as 8-bit alpha of the world image
static const uint32_t kHole = 252;                 // hole_fill: the mark of a magnified opaque sprite pixel
static const float kSoftTop = 251.0f / 255.0f;    // sprite_cache: a copy's .g / alpha of a pixel that is not opaque ends here,
static const float kMarkMin = 251.5f / 255.0f;    // ... the marks (252..254) start above this
static const float kOpaqueTol = 254.5f / 255.0f;   // Rule::opaqueTol: the opaque test's limit (255 minus half a level)

enum : uint32_t {
    OpTypeBool = 20, OpTypePointer = 32, OpFOrdLessThan = 184, OpFOrdGreaterThan = 186,
    OpFOrdGreaterThanEqual = 190, OpLogicalAnd = 167, OpLogicalNot = 168, OpSelect = 169,
    OpExtInstImport = 11, OpExtInst = 12, OpCapability = 17, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23,
    OpCopyObject = 83, OpCompositeConstruct = 80, OpLabel = 248, OpFwidth = 209, OpStore = 62, OpAccessChain = 65, OpTypeSampledImage = 27, OpConstant = 43, OpConstantComposite = 44, OpFunction = 54, OpVariable = 59,
    OpLoad = 61, OpDecorate = 71, OpVectorShuffle = 79, OpCompositeExtract = 81, OpImageSampleImplicitLod = 87,
    OpImageSampleExplicitLod = 88, OpImageFetch = 95, OpImage = 100, OpImageQuerySizeLod = 103, OpConvertFToS = 110, OpConvertSToF = 111,
    OpShiftRightLogical = 194, OpShiftLeftLogical = 196, OpBitwiseOr = 197, OpBitwiseAnd = 199, OpBitCount = 205, OpAtomicOr = 241,
    OpTypeImage = 25, OpUMod = 137, OpINotEqual = 171, OpIAdd = 128, OpFAdd = 129, OpISub = 130, OpFSub = 131, OpFMul = 133, OpFDiv = 136, OpVectorTimesScalar = 142,
    OpMemoryModel = 14, OpEntryPoint = 15, OpExecutionMode = 16, OpTypeVoid = 19, OpTypeArray = 28, OpTypeFunction = 33,
    OpFunctionEnd = 56, OpCompositeInsert = 82, OpImageWrite = 99, OpBitcast = 124, OpIMul = 132, OpSDiv = 135, OpSMod = 139,
    OpLogicalOr = 166, OpIEqual = 170, OpSLessThan = 177, OpFOrdLessThanEqual = 188, OpControlBarrier = 224, OpPhi = 245,
    OpLoopMerge = 246, OpSelectionMerge = 247, OpBranch = 249, OpBranchConditional = 250, OpReturn = 253,
};
enum : uint32_t { CapImageQuery = 50, DecBinding = 33, DecDescriptorSet = 34, DecBuiltIn = 11, BuiltInFragDepth = 22,
                  DecLocation = 30, DecIndex = 32 };
enum : uint32_t { ImageOpLod = 0x2 };  // image operand mask bit: an explicit Lod follows
enum : uint32_t { GlslRoundEven = 2, GlslFAbs = 4, GlslFSign = 6, GlslFloor = 8, GlslExp = 27, GlslSqrt = 31, GlslInverseSqrt = 32, GlslFMin = 37,
                  GlslFMax = 40, GlslFClamp = 43, GlslSClamp = 45, GlslSmoothStep = 49 };
enum : uint32_t { OpDPdx = 207, OpDPdxFine = 210, OpDPdyFine = 211, OpKill = 252, CapDerivativeControl = 51 };

struct Insn {
    size_t pos;  // word offset
    uint32_t op, wc;
};

static inline std::vector<Insn> Parse(const std::vector<uint32_t>& w) {
    std::vector<Insn> v;
    for (size_t p = 5; p < w.size();) {
        uint32_t wc = w[p] >> 16, op = w[p] & 0xffff;
        if (!wc || p + wc > w.size()) return {};
        v.push_back(Insn{p, op, wc});
        p += wc;
    }
    return v;
}

static inline uint32_t FloatBits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

// PatchSmooth's *extraDone: one bit per part that was asked for (in the Rule) and applied. The layer (reticulayer.cpp) tests
// them to reject a twin or to log what it got. Bits 1u << 1, 2, 8 and 15 belonged to removed filters; 1u << 3, 5, 6 and
// 7 are free.
enum ExtraDone : unsigned {
    kExCoherence = 1u << 0,      // fsrCoherence (fsr_coherence=)
    kExUpSoft = 1u << 4,         // pictureSoft (upscale_soft=)
    kExEasuAlpha = 1u << 9,      // fsrAlpha (fsr_alpha=)
    kExCornerAlpha = 1u << 10,   // cornerAlpha (corner_alpha=)
    kExHoleMark = 1u << 11,      // holeMark: the sprite twin writes hole marks
    kExHoleFill = 1u << 12,      // holeFill (world copy)
    kExEdgeDepth = 1u << 13,     // edgeDepth: the branched edge_depth pass (world copy)
    kExCrease = 1u << 14,        // edgeCrease (edge_crease=)
    kExFlatSkip = 1u << 16,      // edge_depth skips flat areas (always set with kExEdgeDepth; only logged)
    kExSeamMark = 1u << 17,      // seamMark: the sprite twin writes seam marks
    kExSeamBlend = 1u << 18,     // seamBlend (world copy)
    kExSeamSnap = 1u << 19,      // seamSnap (#15 world twins; not tested by the layer)
    kExEaEnergy = 1u << 20,      // eaEnergy (edge_aa_energy=)
    kExFlagRead = 1u << 21,      // edFlags: the world copy binds and loads the flag image (crease_flags=); with
                                 // kExMaskRead the twin fetches nothing from it (the mask pass reads the flags)
    kExUpBranch = 1u << 22,      // pictureBranch (upscale_branch=)
    kExProductRead = 1u << 23,   // eaPre: the world copy reads the products image (edge_aa_prepass=)
    kExMaskRead = 1u << 24,      // ecMask: the world copy reads the mask image (crease_mask=)
    kExQuick = 1u << 26,         // quick: the short ways (sprite_quick=)
    kExSpBake = 1u << 25,        // spBake: the sprite_cache bake variant
    kExGauss = 1u << 26,         // outlineGauss (wall_gauss=)
};

// where a shader's FragDepth comes from: its single store, after instruction `after`, of a value loaded from an input
// (perhaps a member: the load can be repeated in the entry block, where derivatives are defined)
struct DepthSrc {
    bool ok = false;
    size_t store = 0;                 // index into ins of the store
    uint32_t val = 0, ptrType = 0, base = 0;
    std::vector<uint32_t> idx;        // access chain indices (empty: loaded from base itself)
};
static inline DepthSrc FindDepthSrc(const std::vector<uint32_t>& code, const std::vector<Insn>& ins, size_t after, uint32_t tFloat) {
    DepthSrc d;
    uint32_t fd = 0, ptr = 0;
    for (const Insn& i : ins)
        if (i.op == OpDecorate && i.wc == 4 && code[i.pos + 2] == DecBuiltIn && code[i.pos + 3] == BuiltInFragDepth) fd = code[i.pos + 1];
    int stores = 0;
    for (size_t k = 0; fd && k < ins.size(); ++k)
        if (ins[k].op == OpStore && code[ins[k].pos + 1] == fd) ++stores, d.store = k, d.val = code[ins[k].pos + 2];
    if (stores != 1 || d.store <= after) return d;
    for (const Insn& i : ins)
        if (i.op == OpLoad && i.wc == 4 && code[i.pos + 2] == d.val && code[i.pos + 1] == tFloat) ptr = code[i.pos + 3];
    auto isInputVar = [&](uint32_t v) {
        for (const Insn& i : ins)
            if (i.op == OpVariable && code[i.pos + 2] == v) return code[i.pos + 3] == 1 /*Input*/;
        return false;
    };
    auto isConstant = [&](uint32_t v) {
        for (const Insn& i : ins)
            if (i.op == OpConstant && code[i.pos + 2] == v) return true;
        return false;
    };
    if (!ptr) return d;
    if (isInputVar(ptr)) {
        d.base = ptr, d.ok = true;
        return d;
    }
    for (const Insn& i : ins)
        if (i.op == OpAccessChain && code[i.pos + 2] == ptr && isInputVar(code[i.pos + 3])) {
            d.ptrType = code[i.pos + 1], d.base = code[i.pos + 3], d.ok = true;
            for (uint32_t w = 4; w < i.wc; ++w) {
                d.idx.push_back(code[i.pos + w]);
                d.ok &= isConstant(code[i.pos + w]);
            }
        }
    return d;
}
template <class Id, class Emit>
static inline uint32_t EmitDepthLoad(std::vector<uint32_t>& o, Id id, Emit emit, uint32_t tFloat, const DepthSrc& d) {
    uint32_t p = d.base;
    if (!d.idx.empty()) {
        o.push_back(((uint32_t)(d.idx.size() + 4) << 16) | OpAccessChain);
        o.insert(o.end(), {d.ptrType, p = id(), d.base});
        o.insert(o.end(), d.idx.begin(), d.idx.end());
    }
    const uint32_t z = id();
    emit(o, OpLoad, {tFloat, z, p});
    return z;
}
// end_bias= (Rule::endBiasPx, endBiasAbs): this pixel's bias. 0 but on the end column whose depth is nearer (z grows
// along u: the u = 0 end)
template <class Id, class Emit>
static inline uint32_t EmitEndBias(std::vector<uint32_t>& o, Id id, Emit emit, uint32_t glsl, uint32_t tFloat, uint32_t tBool, uint32_t cF0,
                                   uint32_t cF1, uint32_t coord, const DepthSrc& d, uint32_t cPx, uint32_t cAbs) {
    const uint32_t z = EmitDepthLoad(o, id, emit, tFloat, d);
    uint32_t ex = id(), edx = id(), eadx = id(), zdx = id(), fz = id(), prod = id(), up = id(), fUp = id(), oUp = id(), isF = id(), isL = id(),
             oneM = id(), fF = id(), fL = id(), n1 = id(), n2 = id(), sel = id(), bpx = id(), bsum = id(), r = id();
    emit(o, OpCompositeExtract, {tFloat, ex, coord, 0});
    emit(o, OpDPdx, {tFloat, edx, ex});
    emit(o, OpExtInst, {tFloat, eadx, glsl, GlslFAbs, edx});
    emit(o, OpDPdx, {tFloat, zdx, z});
    emit(o, OpFwidth, {tFloat, fz, z});
    emit(o, OpFMul, {tFloat, prod, zdx, edx});
    emit(o, OpFOrdGreaterThan, {tBool, up, prod, cF0});
    emit(o, OpSelect, {tFloat, fUp, up, cF1, cF0});
    emit(o, OpFSub, {tFloat, oUp, cF1, fUp});
    emit(o, OpFOrdLessThan, {tBool, isF, ex, eadx});
    emit(o, OpFSub, {tFloat, oneM, cF1, eadx});
    emit(o, OpFOrdGreaterThan, {tBool, isL, ex, oneM});
    emit(o, OpSelect, {tFloat, fF, isF, cF1, cF0});
    emit(o, OpSelect, {tFloat, fL, isL, cF1, cF0});
    emit(o, OpFMul, {tFloat, n1, fF, fUp});
    emit(o, OpFMul, {tFloat, n2, fL, oUp});
    emit(o, OpFAdd, {tFloat, sel, n1, n2});
    emit(o, OpFMul, {tFloat, bpx, fz, cPx});
    emit(o, OpFAdd, {tFloat, bsum, bpx, cAbs});
    emit(o, OpFMul, {tFloat, r, bsum, sel});
    return r;
}

// Patches the reads of (set, binding) in `code`. Returns the number of rewritten reads (0 = unchanged).
// With rule.outline, *outlineDone says whether the outline variant could be applied (it needs exactly one
// read of each texture, the first of them in the entry block of the only function); otherwise the shader
// gets the plain smooth patch (with rule.picture: none, it returns 0).
//
// Outline variant: the four texels around the pixel, their keep flags and bilinear weights are computed once,
// at the first of the two reads (colour or mask), with integer corner positions taken from that read's
// texture, clamped to that texture (the region the shader reads) and then to each texture at its fetch.
//   coverage = sum(weight * keep);  the pixel is drawn when coverage >= 0.5
//   R        = the kept corner with the largest weight (ties to the higher corner, like floor(): inside a
//              sprite R is the nearest texel)
//   colour   = sum(w * t.rgb) / sum(w * t.a) * R.a, alpha = R.a; both 0 when coverage < 0.5, so the
//              shader's own alpha test discards the pixel
//   mask / depth read = the mask texel at R: newly covered pixels pass the shader's mask test and take
//              R's depth
// For complementary tiles (one kept exactly where the other is not) the coverages add up to 1, so the
// tiles still meet without gaps. In 1D the 0.5 contour lies on the texel boundary: only corners move.
// With rule.soften the 0/1 step becomes clamp((coverage - 0.5) / fwidth(coverage) + 1, 0, 1): what outline
// draws stays opaque (so complementary tiles still cover every pixel fully), and a ramp one screen pixel wide
// outside it fades colour and alpha together (premultiplied). The mask / depth read still comes from R.
static inline int PatchSmooth(std::vector<uint32_t>& code, uint32_t set, uint32_t binding, const Rule& rule = Rule(),
                              bool* outlineDone = nullptr, bool* depthBiasDone = nullptr,
                              bool* endBiasDoneOut = nullptr, bool* fsrDoneOut = nullptr, unsigned* extraDone = nullptr) {
    if (extraDone) *extraDone = 0;
    unsigned extra = 0;
    if (outlineDone) *outlineDone = false;
    if (endBiasDoneOut) *endBiasDoneOut = false;
    if (fsrDoneOut) *fsrDoneOut = false;
    if (depthBiasDone) *depthBiasDone = false;
    if (code.size() < 5 || code[0] != 0x07230203) return 0;
    std::vector<Insn> ins = Parse(code);
    if (ins.empty()) return 0;

    uint32_t bound = code[3];
    uint32_t glsl = 0, tFloat = 0, tInt = 0, tVec2 = 0, tIvec2 = 0, tBool = 0;
    bool hasImageQuery = false;
    size_t firstFunction = 0, lastCapability = 5;
    std::vector<uint32_t> setVars, bindVars, maskSetVars, maskBindVars;
    for (const Insn& i : ins) {
        const uint32_t* a = &code[i.pos];
        switch (i.op) {
            case OpCapability:
                if (a[1] == CapImageQuery) hasImageQuery = true;
                lastCapability = i.pos + i.wc;
                break;
            case OpExtInstImport:
                if (!strcmp(reinterpret_cast<const char*>(&a[2]), "GLSL.std.450")) glsl = a[1];
                break;
            case OpTypeFloat:
                if (a[2] == 32) tFloat = a[1];
                break;
            case OpTypeInt:
                if (a[2] == 32 && a[3] == 1) tInt = a[1];
                break;
            case OpDecorate:
                if (i.wc >= 4 && a[2] == DecDescriptorSet && a[3] == set) setVars.push_back(a[1]);
                if (i.wc >= 4 && a[2] == DecBinding && a[3] == binding) bindVars.push_back(a[1]);
                if (i.wc >= 4 && a[2] == DecDescriptorSet && (int)a[3] == rule.maskSet) maskSetVars.push_back(a[1]);
                if (i.wc >= 4 && a[2] == DecBinding && a[3] == rule.maskBinding) maskBindVars.push_back(a[1]);
                break;
            case OpTypeBool:
                tBool = a[1];
                break;
            case OpFunction:
                if (!firstFunction) firstFunction = i.pos;
                break;
        }
    }
    if (!glsl || !tFloat || !firstFunction) return 0;
    for (const Insn& i : ins) {
        const uint32_t* a = &code[i.pos];
        if (i.op == OpTypeVector && a[3] == 2 && a[2] == tFloat) tVec2 = a[1];
        if (i.op == OpTypeVector && a[3] == 2 && tInt && a[2] == tInt) tIvec2 = a[1];
    }
    uint32_t var = 0, maskVar = 0;
    for (uint32_t s : setVars)
        for (uint32_t b : bindVars)
            if (s == b) var = s;
    if (!var) return 0;
    for (uint32_t s : maskSetVars)
        for (uint32_t b : maskBindVars)
            if (s == b) maskVar = s;
    if (rule.maskSet >= 0 && !maskVar) return 0;  // the configured mask texture is not in this shader
    // The mask variable's sampled image type (pointer -> sampled image) and image type.
    uint32_t maskSampledType = 0, maskImageType = 0;
    if (maskVar) {
        uint32_t ptr = 0;
        for (const Insn& i : ins)
            if (i.op == OpVariable && code[i.pos + 2] == maskVar) ptr = code[i.pos + 1];
        for (const Insn& i : ins)
            if (i.op == OpTypePointer && code[i.pos + 1] == ptr) maskSampledType = code[i.pos + 3];
        for (const Insn& i : ins)
            if (i.op == OpTypeSampledImage && code[i.pos + 1] == maskSampledType) maskImageType = code[i.pos + 2];
        if (!maskImageType) return 0;
    }
    // The mask's component type: float for a float rule, unsigned int (plus a uvec4 of it) for maskUint.
    uint32_t tMaskComp = 0, tMaskVec4 = 0;
    if (maskVar) {
        uint32_t comp = 0;
        for (const Insn& i : ins)
            if (i.op == OpTypeImage && code[i.pos + 1] == maskImageType) comp = code[i.pos + 2];
        if (rule.maskUint) {
            bool isUint = false;
            for (const Insn& i : ins)
                if (i.op == OpTypeInt && code[i.pos + 1] == comp && code[i.pos + 2] == 32 && code[i.pos + 3] == 0)
                    isUint = true;
            if (!isUint) return 0;  // configured as integer, but the texture is not an unsigned integer one
            tMaskComp = comp;
            for (const Insn& i : ins)
                if (i.op == OpTypeVector && code[i.pos + 2] == comp && code[i.pos + 3] == 4) tMaskVec4 = code[i.pos + 1];
        } else if (comp != tFloat) {
            return 0;  // a float rule on an integer texture would not compile
        }
    }

    // Loads of the variable (sampled image values) and their types; sampled image type -> image type.
    std::vector<std::pair<uint32_t, uint32_t>> loads;  // (result id, sampled image type)
    std::vector<std::pair<uint32_t, uint32_t>> sampledTypes;
    for (const Insn& i : ins) {
        const uint32_t* a = &code[i.pos];
        if (i.op == OpLoad && a[3] == var) loads.push_back({a[2], a[1]});
        if (i.op == OpTypeSampledImage) sampledTypes.push_back({a[1], a[2]});
    }
    struct Site {
        size_t idx;  // into ins
        uint32_t resType, result, sampled, coord, imageType;
    };
    std::vector<Site> sites;
    for (size_t k = 0; k < ins.size(); ++k) {
        const Insn& i = ins[k];
        if (i.op != OpImageSampleImplicitLod || i.wc != 5) continue;
        const uint32_t* a = &code[i.pos];
        for (auto& l : loads) {
            if (l.first != a[3]) continue;
            uint32_t img = 0;
            for (auto& st : sampledTypes)
                if (st.first == l.second) img = st.second;
            if (img) sites.push_back(Site{k, a[1], a[2], a[3], a[4], img});
        }
    }
    if (sites.empty()) return 0;

    auto id = [&]() { return bound++; };
    std::vector<uint32_t> globals;
    auto emit = [](std::vector<uint32_t>& out, uint32_t op, std::initializer_list<uint32_t> ops) {
        out.push_back(((uint32_t)(ops.size() + 1) << 16) | op);
        out.insert(out.end(), ops.begin(), ops.end());
    };
    if (!tInt) emit(globals, OpTypeInt, {tInt = id(), 32, 1});
    if (!tVec2) emit(globals, OpTypeVector, {tVec2 = id(), tFloat, 2});
    if (!tIvec2) emit(globals, OpTypeVector, {tIvec2 = id(), tInt, 2});
    if (!tBool) emit(globals, OpTypeBool, {tBool = id()});
    uint32_t cF1 = id(), cHalf = id(), cEps = id(), cI0 = id(), cI1 = id(), cIv0 = id(), cIv1 = id(), cHalf2 = id();
    uint32_t cF0 = id(), cAlphaMin = id(), cMaskVal = id(), cUMod = 0, cUNot = 0;
    if (tMaskComp) {
        if (!tMaskVec4) emit(globals, OpTypeVector, {tMaskVec4 = id(), tMaskComp, 4});
        emit(globals, OpConstant, {tMaskComp, cUMod = id(), rule.maskMod});
        emit(globals, OpConstant, {tMaskComp, cUNot = id(), rule.maskNot});
    }
    emit(globals, OpConstant, {tFloat, cF0, FloatBits(0.0f)});
    emit(globals, OpConstant, {tFloat, cAlphaMin, FloatBits(rule.alphaMin)});
    emit(globals, OpConstant, {tFloat, cMaskVal, FloatBits(rule.maskValue)});
    emit(globals, OpConstant, {tFloat, cF1, FloatBits(1.0f)});
    const uint32_t cOpq = id();  // the opaque test's limit (see Rule::opaqueTol)
    emit(globals, OpConstant, {tFloat, cOpq, FloatBits(rule.opaqueTol ? kOpaqueTol : 1.0f)});
    emit(globals, OpConstant, {tFloat, cHalf, FloatBits(0.5f)});
    emit(globals, OpConstant, {tFloat, cEps, FloatBits(1e-6f)});
    emit(globals, OpConstant, {tInt, cI0, 0});
    emit(globals, OpConstant, {tInt, cI1, 1});
    emit(globals, OpConstantComposite, {tIvec2, cIv0, cI0, cI0});
    emit(globals, OpConstantComposite, {tIvec2, cIv1, cI1, cI1});
    emit(globals, OpConstantComposite, {tVec2, cHalf2, cHalf, cHalf});
    uint32_t cTieB2 = 0;  // Rule::tieBias
    if (rule.tieBias) {
        const uint32_t bx = id(), by = id();
        emit(globals, OpConstant, {tFloat, bx, FloatBits(rule.tieBiasX)});
        emit(globals, OpConstant, {tFloat, by, FloatBits(rule.tieBiasY)});
        emit(globals, OpConstantComposite, {tVec2, cTieB2 = id(), bx, by});
    }

    // edge_aa: texel offsets -3..3 on both axes, (1, 0) and (0, 1), tent weights, gates and sample positions
    uint32_t cEaOff[7][7] = {}, cEa10 = 0, cEa01 = 0, cEaW[10] = {}, cEaNorm = 0, cEaC0 = 0, cEaC1 = 0, cEaE0 = 0,
             cEaE1 = 0, cEaK = 0, cEaTiny = 0, cEaN1 = 0, cEaK2 = 0, cEaKn2 = 0, cEaNinth = 0, cEa2 = 0;
    if (rule.edgeAA) {
        uint32_t iv[7];
        for (int k = 0; k < 7; ++k) emit(globals, OpConstant, {tInt, iv[k] = id(), (uint32_t)(k - 3)});
        for (int dy = -3; dy <= 3; ++dy)
            for (int dx = -3; dx <= 3; ++dx)
                if (dx || dy) emit(globals, OpConstantComposite, {tIvec2, cEaOff[dy + 3][dx + 3] = id(), iv[dx + 3], iv[dy + 3]});
        emit(globals, OpConstantComposite, {tIvec2, cEa10 = id(), iv[4], iv[3]});
        emit(globals, OpConstantComposite, {tIvec2, cEa01 = id(), iv[3], iv[4]});
        for (int w : {2, 3, 4, 6, 9}) emit(globals, OpConstant, {tFloat, cEaW[w] = id(), FloatBits((float)w)});
        cEa2 = cEaW[2];
        emit(globals, OpConstant, {tFloat, cEaNorm = id(), FloatBits(1.0f / (64.0f * 81.0f))});
        emit(globals, OpConstant, {tFloat, cEaC0 = id(), FloatBits(rule.eaC0)});
        emit(globals, OpConstant, {tFloat, cEaC1 = id(), FloatBits(rule.eaC1)});
        emit(globals, OpConstant, {tFloat, cEaE0 = id(), FloatBits(rule.eaE0)});
        emit(globals, OpConstant, {tFloat, cEaE1 = id(), FloatBits(rule.eaE1)});
        emit(globals, OpConstant, {tFloat, cEaK = id(), FloatBits(rule.edgeAAStrength)});
        emit(globals, OpConstant, {tFloat, cEaTiny = id(), FloatBits(1e-9f)});
        emit(globals, OpConstant, {tFloat, cEaN1 = id(), FloatBits(-1.0f)});
        emit(globals, OpConstant, {tFloat, cEaK2 = id(), FloatBits(2.0f)});
        emit(globals, OpConstant, {tFloat, cEaKn2 = id(), FloatBits(-2.0f)});
        emit(globals, OpConstant, {tFloat, cEaNinth = id(), FloatBits(1.0f / 9.0f)});
    }
    // edge_depth: the depth texture's variable (the colour texture's pointer type), threshold, gate, strength, the
    // covariance weights per 5x5 offset (w, w dx, w dy, w dx^2, w dy^2, w dx dy) and the along-edge taps
    uint32_t edVar = 0, fgVar = 0, ppVar = 0, mkVar = 0, wlVar = 0, cEdMk15 = 0, edSampled = 0, cEdT = 0, cEdC0 = 0, cEdC1 = 0, cEdK = 0, cEdNorm = 0;
    // the pass runs in branches (see below): the block is split around it, so only where the module has no loop
    bool edNoLoop = true;
    for (const Insn& i : ins)
        if (i.op == OpLoopMerge) edNoLoop = false;
    uint32_t cEdCov[5][5][6] = {}, cEdTap[9] = {}, cEdTapN[9] = {}, cEdTapW[9] = {};
    const int edL = rule.edAlong < 1 ? 1 : rule.edAlong > 8 ? 8 : rule.edAlong;
    // edge_crease: thresholds, gates, strength, +-1.5 and the depth offsets of the cross outside the 7x7
    uint32_t cEcT = 0, cEcQ = 0, cEcR0 = 0, cEcR1 = 0, cEcC0 = 0, cEcC1 = 0, cEcAng = 0, cEcK = 0, cEc15 = 0, cEcN15 = 0;
    std::map<int, uint32_t> cEcOff;  // key (dy + 8) * 32 + dx + 8
    uint32_t cFgOff[5][5] = {};      // crease_flags: (dx + 2, dy + 2), the flag image's offset of the texel (dx, dy)
    uint32_t cPpAt[9] = {}, cPpNorm = 0;  // edge_aa_prepass with edge_aa_energy
    uint32_t cSb31 = 0, cSbR = 0, cSbL = 0, cSbT = 0, cSb255 = 0;  // seam_blend: the two marks (8-bit alpha), depth tolerance
    uint32_t cHfLo = 0, cHfHi = 0, cHf15 = 0, cHf25 = 0, cHf35 = 0;  // hole_fill: the marks' alpha range, 1.5, 2.5, 3.5
    if (rule.edgeAA && rule.edgeDepth) {
        uint32_t colPtr = 0;
        for (const Insn& i : ins)
            if (i.op == OpVariable && code[i.pos + 2] == var) colPtr = code[i.pos + 1];
        for (const Insn& i : ins)
            if (colPtr && i.op == OpTypePointer && code[i.pos + 1] == colPtr) edSampled = code[i.pos + 3];
        if (colPtr && edSampled) {
            std::map<uint32_t, uint32_t> kc;
            auto cf = [&](float f) -> uint32_t {
                if (f == 0.0f) return 0;
                auto it = kc.find(FloatBits(f));
                if (it != kc.end()) return it->second;
                uint32_t r = id();
                emit(globals, OpConstant, {tFloat, r, FloatBits(f)});
                kc[FloatBits(f)] = r;
                return r;
            };
            emit(globals, OpVariable, {colPtr, edVar = id(), 0 /*UniformConstant*/});
            if (rule.edFlags && edNoLoop) emit(globals, OpVariable, {colPtr, fgVar = id(), 0 /*UniformConstant*/});
            if (rule.eaPre && edNoLoop) {
                emit(globals, OpVariable, {colPtr, ppVar = id(), 0 /*UniformConstant*/});
                emit(globals, OpVariable, {colPtr, wlVar = id(), 0 /*UniformConstant*/});
            }
            if (rule.ecMask && fgVar) {
                emit(globals, OpVariable, {colPtr, mkVar = id(), 0 /*UniformConstant*/});
                emit(globals, OpConstant, {tFloat, cEdMk15 = id(), FloatBits(1.5f)});
            }
            if (fgVar || ppVar) {  // the offsets 0..4 (the flags' and the products' texel + 2)
                uint32_t iv[5];
                for (int k = 0; k < 5; ++k) emit(globals, OpConstant, {tInt, iv[k] = id(), (uint32_t)k});
                for (int dy = 0; dy < 5; ++dy)
                    for (int dx = 0; dx < 5; ++dx) emit(globals, OpConstantComposite, {tIvec2, cFgOff[dy][dx] = id(), iv[dx], iv[dy]});
            }
            if (ppVar && rule.eaEnergy) {  // the 9 places between the products' texels (their middle: texel + 2.5)
                const uint32_t at[3] = {cf(2.5f - 4 / 3.0f), cf(2.5f), cf(2.5f + 4 / 3.0f)};
                for (int k = 0; k < 9; ++k) emit(globals, OpConstantComposite, {tVec2, cPpAt[k] = id(), at[k % 3], at[k / 3]});
                cPpNorm = cf(1.0f / (64.0f * 9.0f));
            }
            cEdT = cf(rule.edT > 0 ? rule.edT : 0.002f);
            cEdC0 = cf(rule.edC0 + 1e-7f);
            cEdC1 = cf(rule.edC1 > rule.edC0 + 1e-3f ? rule.edC1 : rule.edC0 + 1e-3f);
            cEdK = cf(rule.edStrength);
            cEdNorm = cf(1.0f / (float)((edL + 1) * (edL + 1)));
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx) {
                    const float w = (float)((3 - abs(dx)) * (3 - abs(dy)));
                    const float v[6] = {w, w * dx, w * dy, w * dx * dx, w * dy * dy, w * dx * dy};
                    for (int k = 0; k < 6; ++k) cEdCov[dy + 2][dx + 2][k] = cf(v[k]);
                }
            for (int k = 1; k <= edL; ++k) {
                cEdTap[k] = cf((float)k);
                cEdTapN[k] = cf((float)-k);
                cEdTapW[k] = cf((float)(edL + 1 - k));
            }
            cEdTapW[0] = cf((float)(edL + 1));
            if (rule.edgeCrease) {
                cEcT = cf(rule.ecT);
                cEcQ = cf(rule.ecQ);
                cEcR0 = cf(rule.ecR0);
                cEcR1 = cf(rule.ecR1 > rule.ecR0 + 1e-3f ? rule.ecR1 : rule.ecR0 + 1e-3f);
                cEcC0 = cf(rule.ecC0);
                cEcC1 = cf(rule.ecC1 > rule.ecC0 + 1e-3f ? rule.ecC1 : rule.ecC0 + 1e-3f);
                cEcAng = rule.ecAng > 0 ? cf(rule.ecAng) : cF0;
                cEcK = cf(rule.ecStrength);
                cEc15 = cf(1.5f);
                cEcN15 = cf(-1.5f);
                std::map<int, uint32_t> ic;
                auto ci = [&](int v) {
                    auto it = ic.find(v);
                    if (it != ic.end()) return it->second;
                    uint32_t r = id();
                    emit(globals, OpConstant, {tInt, r, (uint32_t)v});
                    return ic[v] = r;
                };
                for (int dy = -6; dy <= 6; ++dy)
                    for (int dx = -6; dx <= 6; ++dx) {
                        const bool cross = (abs(dx) <= 6 && abs(dy) <= 2) || (abs(dx) <= 2 && abs(dy) <= 6);
                        if (!cross || (abs(dx) <= 3 && abs(dy) <= 3)) continue;
                        uint32_t r = id();
                        emit(globals, OpConstantComposite, {tIvec2, r, ci(dx), ci(dy)});
                        cEcOff[(dy + 8) * 32 + dx + 8] = r;
                    }
            }
            if (rule.seamBlend) {
                emit(globals, OpConstant, {tInt, cSb31 = id(), 31u});
                emit(globals, OpConstant, {tInt, cSbR = id(), kSeamR});
                emit(globals, OpConstant, {tInt, cSbL = id(), kSeamL});
                cSbT = cf(rule.seamT > 0 ? rule.seamT : 0.0005f);
                cSb255 = cf(255.0f);
            }
            if (rule.holeFill) {
                cHfLo = cf(251.5f / 255.0f);
                cHfHi = cf(254.5f / 255.0f);
                cHf15 = cf(1.5f);
                cHf25 = cf(2.5f);
                cHf35 = cf(3.5f);
            }
        }
    }
    // seam_blend: every #15 world twin turns an output alpha above 252.5 / 255 (251.5 with hole_fill, the default; a
    // mark, or a filter mix of one with 255) back into 1 (see Rule)
    const bool seamSnap = rule.seamSnap && rule.edgeAA;
    uint32_t cSnLo = 0;
    if (seamSnap) {
        emit(globals, OpConstant, {tFloat, cSnLo = id(), FloatBits((rule.holeFill ? 251.5f : 252.5f) / 255.0f)});
    }

    // Outline variant: find the mask reads and check that the first read dominates the second.
    std::vector<Site> msites;
    bool outline = false;
    if (rule.outline || rule.picture) {
        std::vector<uint32_t> mloads;
        if (maskVar)
            for (const Insn& i : ins)
                if (i.op == OpLoad && code[i.pos + 3] == maskVar) mloads.push_back(code[i.pos + 2]);
        for (size_t k = 0; k < ins.size(); ++k) {
            const Insn& i = ins[k];
            if (i.op != OpImageSampleImplicitLod || i.wc != 5) continue;
            for (uint32_t l : mloads)
                if (l == code[i.pos + 3])
                    msites.push_back(Site{k, code[i.pos + 1], code[i.pos + 2], code[i.pos + 3], code[i.pos + 4], maskImageType});
        }
        size_t first = sites[0].idx;
        if (!msites.empty() && msites[0].idx < first) first = msites[0].idx;
        int funcs = 0, labelsBefore = 0;
        for (size_t k = 0; k < ins.size(); ++k) {
            if (ins[k].op == OpFunction) ++funcs;
            if (k < first && ins[k].op == OpLabel) ++labelsBefore;
        }
        outline = sites.size() == 1 && (maskVar ? msites.size() == 1 : msites.empty()) && funcs == 1 &&
                  labelsBefore == 1;
        if (outlineDone) *outlineDone = outline;
    }
    // upscale=: only as the full EASU block of the outline variant, and only for a shader without a mask
    const bool pic = outline && rule.picture && !maskVar;
    if (rule.picture && !pic) return 0;
    uint32_t cNegHalf = 0;  // only in the outline variant, so the plain patch stays byte-identical
    if (outline) emit(globals, OpConstant, {tFloat, cNegHalf = id(), FloatBits(-0.5f)});
    // upscale=: colour key limits, the magnification gate and a bvec4 type for the final select
    uint32_t cKeyHi = 0, cKeyLo = 0, cGate = 0, tBvec4 = 0;
    if (pic) {
        emit(globals, OpConstant, {tFloat, cKeyHi = id(), FloatBits(0.94f)});
        emit(globals, OpConstant, {tFloat, cKeyLo = id(), FloatBits(0.06f)});
        emit(globals, OpConstant, {tFloat, cGate = id(), FloatBits(rule.pictureGate)});
        emit(globals, OpTypeVector, {tBvec4 = id(), tBool, 4});
    }
    // fsr=: tap offsets -1..2 per axis and the range limits
    uint32_t cOff[4][4] = {}, cBig4 = 0, cQuarter = 0;
    const bool doFsr = outline && (rule.fsr || pic);
    if (doFsr) {
        uint32_t ci[4] = {id(), cI0, cI1, id()};  // -1, 0, 1, 2
        emit(globals, OpConstant, {tInt, ci[0], 0xFFFFFFFFu});
        emit(globals, OpConstant, {tInt, ci[3], 2});
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) emit(globals, OpConstantComposite, {tIvec2, cOff[y][x] = id(), ci[x], ci[y]});
        emit(globals, OpConstant, {tFloat, cQuarter = id(), FloatBits(0.25f)});
    }
    // fsr=: tap offsets as floats (-1, 0, 1, 2) and the EASU constants
    uint32_t cTapF[4] = {}, cTiny = 0, cLobK = 0, cTwoFifths = 0, c25_16 = 0, c9_16 = 0, cSharp = 0;
    if (doFsr) {
        cTapF[0] = id();
        cTapF[1] = cF0;
        cTapF[2] = cF1;
        cTapF[3] = id();
        emit(globals, OpConstant, {tFloat, cTapF[0], FloatBits(-1.0f)});
        emit(globals, OpConstant, {tFloat, cTapF[3], FloatBits(2.0f)});
        emit(globals, OpConstant, {tFloat, cTiny = id(), FloatBits(1.0f / 32768.0f)});
        emit(globals, OpConstant, {tFloat, cLobK = id(), FloatBits((1.0f / 4.0f - 0.04f) - 0.5f)});
        emit(globals, OpConstant, {tFloat, cTwoFifths = id(), FloatBits(2.0f / 5.0f)});
        emit(globals, OpConstant, {tFloat, c25_16 = id(), FloatBits(25.0f / 16.0f)});
        emit(globals, OpConstant, {tFloat, c9_16 = id(), FloatBits(25.0f / 16.0f - 1.0f)});
        emit(globals, OpConstant, {tFloat, cSharp = id(), FloatBits(rule.fsrSharp)});
    }
    // wall_gauss=: -1 / (2 sigma^2), only when used, so other shaders stay byte-identical
    const bool doGauss = doFsr && rule.outlineGauss > 0;
    uint32_t cGaussK = 0, cGaussLo = 0, cGaussHi = 0;
    if (doGauss) emit(globals, OpConstant, {tFloat, cGaussK = id(), FloatBits(-1.0f / (2 * rule.outlineGauss * rule.outlineGauss))});
    if (doGauss) {  // the kept count among the 12 taps: <= 1 or >= 11 is an isolated texel
        emit(globals, OpConstant, {tFloat, cGaussLo = id(), FloatBits(1.5f)});
        emit(globals, OpConstant, {tFloat, cGaussHi = id(), FloatBits(10.5f)});
    }

    // Depth bias for soft edges: the shader must store gl_FragDepth exactly once, after the texture reads,
    // from a float loaded from an Input variable (directly or through an access chain with constant
    // indices), so that load can be repeated in the entry block, where fwidth is well defined.
    DepthSrc depth;
    uint32_t cBiasPx = 0, cBiasAbs = 0, biasK = 0;
    bool depthBias = false;
    const bool wantBias = outline && rule.soften && (rule.softBiasPx > 0 || rule.softBiasAbs > 0);
    const bool wantEnd = outline && (rule.endBiasPx > 0 || rule.endBiasAbs > 0);
    bool depthEnd = false;
    uint32_t cEndPx = 0, cEndAbs = 0, endK = 0;  // end_bias=: constants and the bias of this pixel
    if (wantBias || wantEnd) {
        size_t lastSite = sites[0].idx;
        for (const Site& m : msites) lastSite = m.idx > lastSite ? m.idx : lastSite;
        depth = FindDepthSrc(code, ins, lastSite, tFloat);
        depthBias = depth.ok && wantBias;
        depthEnd = depth.ok && wantEnd;
        if (depthEnd) {
            emit(globals, OpConstant, {tFloat, cEndPx = id(), FloatBits(rule.endBiasPx)});
            emit(globals, OpConstant, {tFloat, cEndAbs = id(), FloatBits(rule.endBiasAbs)});
        }
        if (depthBias) {
            emit(globals, OpConstant, {tFloat, cBiasPx = id(), FloatBits(rule.softBiasPx)});
            emit(globals, OpConstant, {tFloat, cBiasAbs = id(), FloatBits(rule.softBiasAbs)});
        }
        if (depthBiasDone) *depthBiasDone = depthBias;
    }
    // seam_blend / hole_fill / sprite_cache bake: the colour output (an Output variable at Location 0, not built in, a
    // vec4 of float, no Index decoration in the module) and its stores, all in one block after the reads; the second
    // output: see Rule::seamMark / Rule::spBake.
    const bool wantSeam = outline && (rule.seamMark || rule.holeMark || rule.spBake);
    bool seamOk = false;
    size_t cStore = 0;
    uint32_t cVal = 0, cOutVar = 0, cOutPtr = 0, cOutVec = 0, seamOut1 = 0, cSmR = 0, cSmL = 0, seamCode = 0, seamHas = 0;
    uint32_t cSoftTop = 0;
    uint32_t cHoG = 0, cHoMk = 0, cHoE = 0, holeMag = 0;  // hole_fill: 1 / holeGate, kHole / 255, 3 / 255; the gate
    if (wantSeam) {
        uint32_t loc0 = 0;
        int loc0n = 0;
        bool builtin = false, hasIndex = false, vec4f = false;
        for (const Insn& i : ins)
            if (i.op == OpDecorate && i.wc == 4 && code[i.pos + 2] == DecLocation && code[i.pos + 3] == 0)
                for (const Insn& v : ins)
                    if (v.op == OpVariable && code[v.pos + 2] == code[i.pos + 1] && code[v.pos + 3] == 3 /*Output*/) {
                        loc0 = code[i.pos + 1];
                        cOutPtr = code[v.pos + 1];
                        ++loc0n;
                    }
        for (const Insn& i : ins) {
            if (i.op == OpDecorate && i.wc >= 3 && code[i.pos + 2] == DecIndex) hasIndex = true;
            if (i.op == OpDecorate && i.wc >= 3 && code[i.pos + 2] == DecBuiltIn && code[i.pos + 1] == loc0) builtin = true;
            if (i.op == OpTypePointer && code[i.pos + 1] == cOutPtr) cOutVec = code[i.pos + 3];
        }
        for (const Insn& i : ins)
            if (i.op == OpTypeVector && code[i.pos + 1] == cOutVec && code[i.pos + 2] == tFloat && code[i.pos + 3] == 4) vec4f = true;
        // stores: all in one block after the reads (some shaders store, load, change and store again): the last one wins
        int stores = 0;
        size_t firstStore = 0;
        for (size_t k = 0; loc0 && k < ins.size(); ++k)
            if (ins[k].op == OpStore && code[ins[k].pos + 1] == loc0) {
                if (!stores++) firstStore = k;
                cStore = k;
                cVal = code[ins[k].pos + 2];
            }
        bool oneBlock = stores > 0;
        for (size_t k = firstStore; oneBlock && k < cStore; ++k) oneBlock = ins[k].op != OpLabel;
        size_t lastSite = sites[0].idx;
        for (const Site& m : msites) lastSite = m.idx > lastSite ? m.idx : lastSite;
        seamOk = loc0n == 1 && !builtin && !hasIndex && vec4f && oneBlock && firstStore > lastSite;
        if (rule.spBake && cOutVec != sites[0].resType) seamOk = false;  // the bake stores the sample's own vec4
        if (seamOk) {
            cOutVar = loc0;
            if (rule.spBake) emit(globals, OpConstant, {tFloat, cSoftTop = id(), FloatBits(kSoftTop)});
            if (!rule.spBake || maskVar) emit(globals, OpVariable, {cOutPtr, seamOut1 = id(), 3 /*Output*/});
            if (rule.seamMark) {
                emit(globals, OpConstant, {tFloat, cSmR = id(), FloatBits((float)kSeamR / 255.0f)});
                emit(globals, OpConstant, {tFloat, cSmL = id(), FloatBits((float)kSeamL / 255.0f)});
            }
            if (rule.holeMark) {
                emit(globals, OpConstant, {tFloat, cHoG = id(), FloatBits(1.0f / (rule.holeGate > 1.0f ? rule.holeGate : 1.0f))});
                emit(globals, OpConstant, {tFloat, cHoMk = id(), FloatBits((float)kHole / 255.0f)});
                emit(globals, OpConstant, {tFloat, cHoE = id(), FloatBits(3.0f / 255.0f)});
            }
        }
    }

    uint32_t cHalf2x4 = 0, cEps4 = 0;  // fsr=: vec4(1e4), vec4(0.5), vec4(1e-6) of the colour type
    if (doFsr) {
        uint32_t big = id();
        emit(globals, OpConstant, {tFloat, big, FloatBits(1e4f)});
        emit(globals, OpConstantComposite, {sites[0].resType, cBig4 = id(), big, big, big, big});
        emit(globals, OpConstantComposite, {sites[0].resType, cHalf2x4 = id(), cHalf, cHalf, cHalf, cHalf});
        emit(globals, OpConstantComposite, {sites[0].resType, cEps4 = id(), cEps, cEps, cEps, cEps});
    }
    uint32_t cSoft = 0;  // upscale_soft=
    if (pic && rule.pictureSoft > 0) emit(globals, OpConstant, {tFloat, cSoft = id(), FloatBits(rule.pictureSoft)});
    std::vector<uint32_t> out;
    out.insert(out.end(), code.begin(), code.begin() + lastCapability);
    if (!hasImageQuery) emit(out, OpCapability, {CapImageQuery});
    // sprite_quick=: only where a pixel without a kept corner ends with alpha 0 (the wall gauss: with soften)
    const int quick = doFsr && !pic && !rule.spBake && (!doGauss || rule.soften) ? rule.quick : 0;
    if (quick) emit(out, OpCapability, {CapDerivativeControl});
    out.insert(out.end(), code.begin() + lastCapability, code.begin() + firstFunction);
    out.insert(out.end(), globals.begin(), globals.end());

    bool fsrDone = false;
    if (outline) {
        const Site& cs = sites[0];
        const bool maskFirst = maskVar && msites[0].idx < cs.idx;
        const uint32_t V4 = cs.resType;
        uint32_t cImg = 0, cMax = 0, mImg = 0, mMax = 0, bi = 0, colRes = 0, ramp1 = 0;  // ramp1: kp
        uint32_t bwK[4] = {};  // the 2x2 corners' bilinear weights
        // upscale_branch: the function must be one block (its label is the phi's other parent; no phi refers to it)
        uint32_t entryLab = 0, brMag = 0, brFilt = 0, brMerge = 0;
        bool picBr = false;
        if (pic && rule.pictureBranch && !rule.soften && !depthBias && !depthEnd && !seamOk) {
            int labels = 0;
            for (const Insn& i : ins)
                if (i.op == OpLabel) {
                    if (!labels++) entryLab = code[i.pos + 1];
                }
            picBr = labels == 1 && entryLab;
        }
        uint32_t qLab = 0;  // sprite_quick: the block the code after the reads is in; phis name it instead of the entry
        if (quick) {
            qLab = id();
            for (const Insn& i : ins)
                if (i.op == OpLabel && !entryLab) entryLab = code[i.pos + 1];
            for (const Insn& i : ins)
                for (uint32_t w = 4; i.op == OpPhi && w < i.wc; w += 2)
                    if (code[i.pos + w] == entryLab) code[i.pos + w] = qLab;
        }
        // The shared block, emitted in place of the first read.
        auto block = [&](std::vector<uint32_t>& o, const Site& fs) {
            // upscale=: the game's own sample, kept for the pixels the gate leaves alone
            uint32_t s0 = 0;
            if (pic) emit(o, OpImageSampleImplicitLod, {V4, s0 = id(), fs.sampled, fs.coord});
            uint32_t cLoad = id(), cSize = id();
            cImg = id();
            cMax = id();
            emit(o, OpLoad, {loads[0].second, cLoad, var});
            emit(o, OpImage, {cs.imageType, cImg, cLoad});
            emit(o, OpImageQuerySizeLod, {tIvec2, cSize, cImg, cI0});
            emit(o, OpISub, {tIvec2, cMax, cSize, cIv1});
            uint32_t gridSize = cSize, gMax = cMax;
            if (maskVar) {
                uint32_t mLoad = id(), mSize = id();
                mImg = id();
                mMax = id();
                emit(o, OpLoad, {maskSampledType, mLoad, maskVar});
                emit(o, OpImage, {maskImageType, mImg, mLoad});
                emit(o, OpImageQuerySizeLod, {tIvec2, mSize, mImg, cI0});
                emit(o, OpISub, {tIvec2, mMax, mSize, cIv1});
                if (maskFirst) {
                    gridSize = mSize;
                    gMax = mMax;
                }
            }
            uint32_t sizef = id(), uvs = id(), p = id(), fl = id(), fr = id(), i0 = id(), i1 = id();
            const uint32_t coord = fs.coord;
            if (depthEnd) {
                endK = EmitEndBias(o, id, emit, glsl, tFloat, tBool, cF0, cF1, coord, depth, cEndPx, cEndAbs);
            }
            emit(o, OpConvertSToF, {tVec2, sizef, gridSize});
            emit(o, OpFMul, {tVec2, uvs, coord, sizef});
            if (cTieB2) {
                uint32_t pr = id();
                emit(o, OpFSub, {tVec2, pr, uvs, cHalf2});
                emit(o, OpFAdd, {tVec2, p, pr, cTieB2});
            } else {
                emit(o, OpFSub, {tVec2, p, uvs, cHalf2});
            }
            if (picBr) {
                // upscale_branch: the gate's magnification test here, in the entry block; the filter only where it holds
                uint32_t fw = id(), fwx = id(), fwy = id(), m = id();
                emit(o, OpFwidth, {tVec2, fw, p});
                emit(o, OpCompositeExtract, {tFloat, fwx, fw, 0});
                emit(o, OpCompositeExtract, {tFloat, fwy, fw, 1});
                emit(o, OpExtInst, {tFloat, m, glsl, GlslFMax, fwx, fwy});
                emit(o, OpFOrdLessThan, {tBool, brMag = id(), m, cGate});
                brFilt = id();
                brMerge = id();
                emit(o, OpSelectionMerge, {brMerge, 0});
                emit(o, OpBranchConditional, {brMag, brFilt, brMerge});
                emit(o, OpLabel, {brFilt});
                extra |= kExUpBranch;
            }
            emit(o, OpExtInst, {tVec2, fl, glsl, GlslFloor, p});
            emit(o, OpFSub, {tVec2, fr, p, fl});
            emit(o, OpConvertFToS, {tIvec2, i0, fl});
            emit(o, OpIAdd, {tIvec2, i1, i0, cIv1});
            uint32_t c[4] = {i0, id(), id(), i1};
            emit(o, OpVectorShuffle, {tIvec2, c[1], i1, i0, 0, 3});  // (x1, y0)
            emit(o, OpVectorShuffle, {tIvec2, c[2], i0, i1, 0, 3});  // (x0, y1)
            uint32_t fx = id(), fy = id(), gx = id(), gy = id();
            emit(o, OpCompositeExtract, {tFloat, fx, fr, 0});
            emit(o, OpCompositeExtract, {tFloat, fy, fr, 1});
            emit(o, OpFSub, {tFloat, gx, cF1, fx});
            emit(o, OpFSub, {tFloat, gy, cF1, fy});
            const uint32_t wxs[4] = {gx, fx, gx, fx}, wys[4] = {gy, gy, fy, fy};
            // upscale=: fetch into `texel` (straight texels converted to premultiplied) and return the colour-key
            // flag (magenta in the texture as stored: r, b > 0.94, g < 0.06)
            auto fetchPic = [&](uint32_t texel, uint32_t at) {
                uint32_t raw = id(), r = id(), g = id(), b = id(), kr = id(), kg = id(), kb = id(), k1 = id(), keyed = id();
                emit(o, OpImageFetch, {V4, raw, cImg, at, ImageOpLod, cI0});
                if (rule.pictureStraight) {
                    uint32_t a = id(), pm = id();
                    emit(o, OpCompositeExtract, {tFloat, a, raw, 3});
                    emit(o, OpVectorTimesScalar, {V4, pm, raw, a});
                    emit(o, OpVectorShuffle, {V4, texel, pm, raw, 0, 1, 2, 7});
                } else {
                    emit(o, OpCopyObject, {V4, texel, raw});
                }
                emit(o, OpCompositeExtract, {tFloat, r, raw, 0});
                emit(o, OpCompositeExtract, {tFloat, g, raw, 1});
                emit(o, OpCompositeExtract, {tFloat, b, raw, 2});
                emit(o, OpFOrdGreaterThan, {tBool, kr, r, cKeyHi});
                emit(o, OpFOrdLessThan, {tBool, kg, g, cKeyLo});
                emit(o, OpFOrdGreaterThan, {tBool, kb, b, cKeyHi});
                emit(o, OpLogicalAnd, {tBool, k1, kr, kg});
                emit(o, OpLogicalAnd, {tBool, keyed, k1, kb});
                return keyed;
            };
            auto unkey = [&](uint32_t keep, uint32_t keyed) {
                uint32_t nk = id(), both = id();
                emit(o, OpLogicalNot, {tBool, nk, keyed});
                emit(o, OpLogicalAnd, {tBool, both, keep, nk});
                return both;
            };
            uint32_t t[4], w[4], sc[4], score[4], cf[4], selA[4], aK[4] = {};
            for (int k = 0; k < 4; ++k) {
                uint32_t cg = id(), cc = id(), alpha = id(), keep = id(), sel = id(), bw = id(), sp = id();
                t[k] = id();
                w[k] = id();
                sc[k] = id();
                score[k] = id();
                cf[k] = id();
                // clamp to the texture that defines the grid (the region the shader reads), then per texture
                emit(o, OpExtInst, {tIvec2, cg, glsl, GlslSClamp, c[k], cIv0, gMax});
                emit(o, OpExtInst, {tIvec2, cc, glsl, GlslSClamp, cg, cIv0, cMax});
                uint32_t keyed = 0;
                if (pic) keyed = fetchPic(t[k], cc);
                else emit(o, OpImageFetch, {V4, t[k], cImg, cc, ImageOpLod, cI0});
                emit(o, OpCompositeExtract, {tFloat, alpha, t[k], 3});
                aK[k] = alpha;
                emit(o, rule.alphaInclusive ? OpFOrdGreaterThanEqual : OpFOrdGreaterThan, {tBool, keep, alpha, cAlphaMin});
                if (keyed) keep = unkey(keep, keyed);
                if (maskVar) {
                    uint32_t mc = id(), mt = id(), mv = id(), mk = id(), both = id();
                    emit(o, OpExtInst, {tIvec2, mc, glsl, GlslSClamp, cg, cIv0, mMax});
                    if (tMaskComp) {
                        uint32_t mm = id();
                        emit(o, OpImageFetch, {tMaskVec4, mt, mImg, mc, ImageOpLod, cI0});
                        emit(o, OpCompositeExtract, {tMaskComp, mv, mt, 0});
                        emit(o, OpUMod, {tMaskComp, mm, mv, cUMod});
                        emit(o, OpINotEqual, {tBool, mk, mm, cUNot});
                    } else {
                        emit(o, OpImageFetch, {V4, mt, mImg, mc, ImageOpLod, cI0});
                        emit(o, OpCompositeExtract, {tFloat, mv, mt, 0});
                        emit(o, rule.maskGreater ? OpFOrdGreaterThan : OpFOrdLessThan, {tBool, mk, mv, cMaskVal});
                    }
                    emit(o, OpLogicalAnd, {tBool, both, keep, mk});
                    keep = both;
                }
                emit(o, OpSelect, {tFloat, sel, keep, cF1, cF0});
                selA[k] = sel;
                emit(o, OpFMul, {tFloat, bw, wxs[k], wys[k]});
                bwK[k] = bw;
                emit(o, OpFMul, {tFloat, w[k], bw, sel});
                emit(o, OpVectorTimesScalar, {V4, sc[k], t[k], w[k]});
                emit(o, OpFAdd, {tFloat, sp, w[k], sel});
                emit(o, OpFSub, {tFloat, score[k], sp, cF1});  // weight if kept, -1 if not
                emit(o, OpConvertSToF, {tVec2, cf[k], cg});
            }
            // sprite_quick: whether v (0 or more) is above 0 in any of the 2x2 pixels
            auto quadAny = [&](uint32_t v) {
                for (uint32_t op : {(uint32_t)OpDPdxFine, (uint32_t)OpDPdyFine}) {
                    const uint32_t d = id(), a = id(), s = id();
                    emit(o, op, {tFloat, d, v});
                    emit(o, OpExtInst, {tFloat, a, glsl, GlslFAbs, d});
                    emit(o, OpFAdd, {tFloat, s, v, a});
                    v = s;
                }
                const uint32_t b = id();
                emit(o, OpFOrdGreaterThan, {tBool, b, v, cF0});
                return b;
            };
            if (quick & 1) {
                const uint32_t a = id(), b = id(), c4 = id(), lGo = id(), lNo = id();
                emit(o, OpFAdd, {tFloat, a, w[0], w[1]});
                emit(o, OpFAdd, {tFloat, b, w[2], w[3]});
                emit(o, OpFAdd, {tFloat, c4, a, b});
                const uint32_t any = quadAny(c4);
                emit(o, OpSelectionMerge, {lGo, 0});
                emit(o, OpBranchConditional, {any, lGo, lNo});
                emit(o, OpLabel, {lNo});
                o.push_back((1u << 16) | OpKill);
                emit(o, OpLabel, {lGo});
            }
            if (seamOk && rule.seamMark) {
                // seam_blend: right end = the texel column right of the pixel clamped away (p.x >= size - 1) or not kept
                // while the left one is kept; left end the other way round (p.x < 0). Both are ends in the texture; a mirrored
                // draw (p.x falling along the screen's x) swaps the marks, so they name the ends on screen (the block is
                // the entry block: derivatives are defined)
                uint32_t dpx = id(), mir = id(), mLo = id(), mHi = id();
                uint32_t px = id(), sx = id(), sx1 = id(), cR = id(), cL = id(), k0 = id(), k1 = id(), kx0 = id(), kx1 = id(),
                         nk0 = id(), nk1 = id(), eR = id(), eL = id(), isR = id(), isL = id();
                emit(o, OpCompositeExtract, {tFloat, px, p, 0});
                emit(o, OpCompositeExtract, {tFloat, sx, sizef, 0});
                emit(o, OpFSub, {tFloat, sx1, sx, cF1});
                emit(o, OpFOrdGreaterThanEqual, {tBool, cR, px, sx1});
                emit(o, OpFOrdLessThan, {tBool, cL, px, cF0});
                emit(o, OpFAdd, {tFloat, k0, selA[0], selA[2]});
                emit(o, OpFAdd, {tFloat, k1, selA[1], selA[3]});
                emit(o, OpFOrdGreaterThan, {tBool, kx0, k0, cF0});
                emit(o, OpFOrdGreaterThan, {tBool, kx1, k1, cF0});
                emit(o, OpLogicalNot, {tBool, nk0, kx0});
                emit(o, OpLogicalNot, {tBool, nk1, kx1});
                emit(o, OpLogicalAnd, {tBool, eR, kx0, nk1});
                emit(o, OpLogicalAnd, {tBool, eL, nk0, kx1});
                emit(o, OpLogicalOr, {tBool, isR, cR, eR});
                emit(o, OpLogicalOr, {tBool, isL, cL, eL});
                emit(o, OpDPdx, {tFloat, dpx, px});
                emit(o, OpFOrdLessThan, {tBool, mir, dpx, cF0});
                emit(o, OpSelect, {tFloat, mLo, mir, cSmR, cSmL});
                emit(o, OpSelect, {tFloat, mHi, mir, cSmL, cSmR});
                emit(o, OpSelect, {tFloat, seamCode = id(), isL, mLo, mHi});
                emit(o, OpLogicalOr, {tBool, seamHas = id(), isR, isL});
            }
            if (seamOk && rule.holeMark) {
                // hole_fill: magnified at least holeGate times on both axes (in the entry block: derivatives are defined)
                uint32_t fw = id(), fwx = id(), fwy = id(), m = id();
                emit(o, OpFwidth, {tVec2, fw, p});
                emit(o, OpCompositeExtract, {tFloat, fwx, fw, 0});
                emit(o, OpCompositeExtract, {tFloat, fwy, fw, 1});
                emit(o, OpExtInst, {tFloat, m, glsl, GlslFMax, fwx, fwy});
                emit(o, OpFOrdLessThan, {tBool, holeMag = id(), m, cHoG});
            }
            auto F2 = [&](uint32_t op, uint32_t a, uint32_t b) {
                uint32_t r = id();
                emit(o, op, {tFloat, r, a, b});
                return r;
            };
            auto G1 = [&](uint32_t fn, uint32_t a) {
                uint32_t r = id();
                emit(o, OpExtInst, {tFloat, r, glsl, fn, a});
                return r;
            };
            auto G2 = [&](uint32_t fn, uint32_t a, uint32_t b) {
                uint32_t r = id();
                emit(o, OpExtInst, {tFloat, r, glsl, fn, a, b});
                return r;
            };
            // fsr: taps through the same clamps and keep rule as the corners: the 4x4 block without its corners.
            // tt = texel, ts = 1 if kept, else 0.
            uint32_t tt[4][4] = {}, ts[4][4] = {};
            if (doFsr) {
                auto fetchTap = [&](uint32_t off, uint32_t& texel) {
                    uint32_t cp = id(), cg = id(), cc = id(), alpha = id(), keep = id(), sel = id();
                    texel = id();
                    emit(o, OpIAdd, {tIvec2, cp, i0, off});
                    emit(o, OpExtInst, {tIvec2, cg, glsl, GlslSClamp, cp, cIv0, gMax});
                    emit(o, OpExtInst, {tIvec2, cc, glsl, GlslSClamp, cg, cIv0, cMax});
                    uint32_t keyed = 0;
                    if (pic) keyed = fetchPic(texel, cc);
                    else emit(o, OpImageFetch, {V4, texel, cImg, cc, ImageOpLod, cI0});
                    emit(o, OpCompositeExtract, {tFloat, alpha, texel, 3});
                    emit(o, rule.alphaInclusive ? OpFOrdGreaterThanEqual : OpFOrdGreaterThan, {tBool, keep, alpha, cAlphaMin});
                    if (keyed) keep = unkey(keep, keyed);
                    if (maskVar) {
                        uint32_t mc = id(), mt = id(), mv = id(), mk = id(), both = id();
                        emit(o, OpExtInst, {tIvec2, mc, glsl, GlslSClamp, cg, cIv0, mMax});
                        if (tMaskComp) {
                            uint32_t mm = id();
                            emit(o, OpImageFetch, {tMaskVec4, mt, mImg, mc, ImageOpLod, cI0});
                            emit(o, OpCompositeExtract, {tMaskComp, mv, mt, 0});
                            emit(o, OpUMod, {tMaskComp, mm, mv, cUMod});
                            emit(o, OpINotEqual, {tBool, mk, mm, cUNot});
                        } else {
                            emit(o, OpImageFetch, {V4, mt, mImg, mc, ImageOpLod, cI0});
                            emit(o, OpCompositeExtract, {tFloat, mv, mt, 0});
                            emit(o, rule.maskGreater ? OpFOrdGreaterThan : OpFOrdLessThan, {tBool, mk, mv, cMaskVal});
                        }
                        emit(o, OpLogicalAnd, {tBool, both, keep, mk});
                        keep = both;
                    }
                    emit(o, OpSelect, {tFloat, sel, keep, cF1, cF0});
                    return sel;
                };
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x) {
                        if ((x == 0 || x == 3) && (y == 0 || y == 3)) continue;
                        ts[y][x] = fetchTap(cOff[y][x], tt[y][x]);
                    }
            }
            // from here on once, or with sprite_quick twice: opq for 2x2 pixels whose 12 taps are all kept and opaque
            uint32_t alphaSum = 0;
            auto body = [&](bool opq) {
            // R: the kept corner with the largest weight; later corners win ties (c00, c10, c01, c11).
            uint32_t bs = cNegHalf, bc = cf[0], bt = t[0];
            for (int k = 0; k < 4; ++k) {
                uint32_t ge = id(), s = id(), ds = id(), dss = id(), nbs = id(), dc = id(), dcs = id(), nbc = id(),
                         dt = id(), dts = id(), nbt = id();
                emit(o, OpFOrdGreaterThanEqual, {tBool, ge, score[k], bs});
                emit(o, OpSelect, {tFloat, s, ge, cF1, cF0});
                emit(o, OpFSub, {tFloat, ds, score[k], bs});
                emit(o, OpFMul, {tFloat, dss, ds, s});
                emit(o, OpFAdd, {tFloat, nbs, bs, dss});
                emit(o, OpFSub, {tVec2, dc, cf[k], bc});
                emit(o, OpVectorTimesScalar, {tVec2, dcs, dc, s});
                emit(o, OpFAdd, {tVec2, nbc, bc, dcs});
                emit(o, OpFSub, {V4, dt, t[k], bt});
                emit(o, OpVectorTimesScalar, {V4, dts, dt, s});
                emit(o, OpFAdd, {V4, nbt, bt, dts});
                bs = nbs;
                bc = nbc;
                bt = nbt;
            }
            uint32_t w01 = id(), w23 = id(), cov = id(), ge = id(), kp = id();
            emit(o, OpFAdd, {tFloat, w01, w[0], w[1]});
            emit(o, OpFAdd, {tFloat, w23, w[2], w[3]});
            emit(o, OpFAdd, {tFloat, cov, w01, w23});
            uint32_t cut = cov;  // the coverage the cut (and with soften the ramp) uses
            if (doGauss) {
                // per axis exp(k * (tap - f)^2) for taps -1..2; cut = sum(gx * gy * keep) / sum(gx * gy) over the 12
                uint32_t gx[4], gy[4];
                for (int i = 0; i < 4; ++i) {
                    uint32_t dx = id(), dy = id(), x2 = id(), y2 = id(), ex = id(), ey = id();
                    emit(o, OpFSub, {tFloat, dx, cTapF[i], fx});
                    emit(o, OpFSub, {tFloat, dy, cTapF[i], fy});
                    emit(o, OpFMul, {tFloat, x2, dx, dx});
                    emit(o, OpFMul, {tFloat, y2, dy, dy});
                    emit(o, OpFMul, {tFloat, ex, x2, cGaussK});
                    emit(o, OpFMul, {tFloat, ey, y2, cGaussK});
                    emit(o, OpExtInst, {tFloat, gx[i] = id(), glsl, GlslExp, ex});
                    emit(o, OpExtInst, {tFloat, gy[i] = id(), glsl, GlslExp, ey});
                }
                uint32_t num = 0, den = 0;
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x) {
                        if ((x == 0 || x == 3) && (y == 0 || y == 3)) continue;
                        uint32_t g = id(), gk = id();
                        emit(o, OpFMul, {tFloat, g, gx[x], gy[y]});
                        emit(o, OpFMul, {tFloat, gk, g, ts[y][x]});
                        if (!den) {
                            den = g;
                            num = gk;
                        } else {
                            uint32_t nd = id(), nn = id();
                            emit(o, OpFAdd, {tFloat, nd, den, g});
                            emit(o, OpFAdd, {tFloat, nn, num, gk});
                            den = nd;
                            num = nn;
                        }
                    }
                emit(o, OpFDiv, {tFloat, cut = id(), num, den});
                // hole-safe: where the 12 taps hold at most one texel of either kind (a lone texel or a 1-texel hole),
                // the cut stays bilinear. The count is the same for complementary tiles, so they still add up to 1.
                {
                    uint32_t n = 0;
                    for (int y = 0; y < 4; ++y)
                        for (int x = 0; x < 4; ++x) {
                            if ((x == 0 || x == 3) && (y == 0 || y == 3)) continue;
                            if (!n) {
                                n = ts[y][x];
                            } else {
                                uint32_t s = id();
                                emit(o, OpFAdd, {tFloat, s, n, ts[y][x]});
                                n = s;
                            }
                        }
                    uint32_t lo = id(), hi = id(), iso = id();
                    const uint32_t g = cut;
                    emit(o, OpFOrdLessThan, {tBool, lo, n, cGaussLo});
                    emit(o, OpFOrdGreaterThan, {tBool, hi, n, cGaussHi});
                    emit(o, OpLogicalOr, {tBool, iso, lo, hi});
                    emit(o, OpSelect, {tFloat, cut = id(), iso, cov, g});
                }
                extra |= kExGauss;
            }
            if (opq) {
                kp = cF1;
            } else if (rule.soften) {
                // The block is in the entry block, before any discard: derivatives are well defined here.
                // With no kept corner (coverage 0) R is not a kept texel: alpha 0 there in any case.
                uint32_t fw = id(), fwm = id(), d = id(), q = id(), q1 = id(), ramp = id(), any = id();
                emit(o, OpFwidth, {tFloat, fw, cut});
                emit(o, OpExtInst, {tFloat, fwm, glsl, GlslFMax, fw, cEps});
                emit(o, OpFSub, {tFloat, d, cut, cHalf});
                emit(o, OpFDiv, {tFloat, q, d, fwm});
                emit(o, OpFAdd, {tFloat, q1, q, cF1});
                emit(o, OpExtInst, {tFloat, ramp, glsl, GlslFClamp, q1, cF0, cF1});
                emit(o, OpFOrdGreaterThan, {tBool, ge, cov, cF0});
                emit(o, OpSelect, {tFloat, any, ge, cF1, cF0});
                emit(o, OpFMul, {tFloat, kp, ramp, any});
                if (depthBias) {
                    // bias = (1 - kp) * (px * fwidth(depth) + abs): 0 inside, largest where the ramp is faintest
                    uint32_t fz = id(), bpx = id(), bsum = id(), om = id();
                    emit(o, OpFwidth, {tFloat, fz, EmitDepthLoad(o, id, emit, tFloat, depth)});
                    emit(o, OpFMul, {tFloat, bpx, fz, cBiasPx});
                    emit(o, OpFAdd, {tFloat, bsum, bpx, cBiasAbs});
                    emit(o, OpFSub, {tFloat, om, cF1, kp});
                    emit(o, OpFMul, {tFloat, biasK = id(), bsum, om});
                }
            } else {
                emit(o, OpFOrdGreaterThanEqual, {tBool, ge, cut, cHalf});
                emit(o, OpSelect, {tFloat, kp, ge, cF1, cF0});
            }
            ramp1 = kp;
            bi = id();
            emit(o, OpConvertFToS, {tIvec2, bi, bc});
            uint32_t a01 = id(), a23 = id(), acc = id(), sum = id(), den = id(), ra = id(), rak = id(), inv = id(),
                     col = id(), btk = id();
            emit(o, OpFAdd, {V4, a01, sc[0], sc[1]});
            emit(o, OpFAdd, {V4, a23, sc[2], sc[3]});
            emit(o, OpFAdd, {V4, acc, a01, a23});
            emit(o, OpCompositeExtract, {tFloat, sum, acc, 3});
            emit(o, OpExtInst, {tFloat, den, glsl, GlslFMax, sum, cEps});
            emit(o, OpCompositeExtract, {tFloat, ra, bt, 3});
            const bool cornerA = rule.cornerAlpha && !pic && !(rule.fsrAlpha && doFsr);
            if (opq) {
                rak = cF1;
            } else if (cornerA) {
                // corner_alpha=: alpha = the kept corners' alpha, bilinear (sum(w * keep * a) / sum(w * keep)), times the
                // cut; all kept corners opaque: 1, or 1 - 1 ulp where the GPU's division rounds (see opaqueTol)
                uint32_t ak = id(), cvm = id();
                emit(o, OpExtInst, {tFloat, cvm, glsl, GlslFMax, cov, cEps});
                emit(o, OpFDiv, {tFloat, ak, sum, cvm});
                emit(o, OpFMul, {tFloat, rak, ak, kp});
                extra |= kExCornerAlpha;
            } else {
                emit(o, OpFMul, {tFloat, rak, ra, kp});
            }
            emit(o, OpFDiv, {tFloat, inv, rak, den});
            emit(o, OpVectorTimesScalar, {V4, col, acc, inv});
            if (cornerA) emit(o, OpCompositeConstruct, {V4, btk, rak, rak, rak, rak});
            else emit(o, OpVectorTimesScalar, {V4, btk, bt, kp});
            if (doFsr) {
                uint32_t accC = 0;
                auto addC = [&](uint32_t texel, uint32_t weight) {  // accC += texel * weight
                    uint32_t st = id();
                    emit(o, OpVectorTimesScalar, {V4, st, texel, weight});
                    if (!accC) {
                        accC = st;
                    } else {
                        uint32_t na = id();
                        emit(o, OpFAdd, {V4, na, accC, st});
                        accC = na;
                    }
                };
                uint32_t meanS = 0;  // fsr: mean straight colour of the kept taps
                // EASU (ffx_fsr1.h, FsrEasuF), on the straight colour of the kept taps (excluded taps count as
                // black for the edge detection and weigh 0 in the sum). Luma = b/2 + r/2 + g, as in FSR.
                uint32_t L[4][4] = {}, sumS = 0, cnt = 0;
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x) {
                        if (!tt[y][x]) continue;
                        uint32_t a = id(), s = id(), r = id(), g = id(), b = id();
                        if (opq) a = cF1;
                        else emit(o, OpCompositeExtract, {tFloat, a, tt[y][x], 3});
                        uint32_t ia = F2(OpFDiv, ts[y][x], G2(GlslFMax, a, cEps));
                        emit(o, OpVectorTimesScalar, {V4, s, tt[y][x], ia});
                        emit(o, OpCompositeExtract, {tFloat, r, s, 0});
                        emit(o, OpCompositeExtract, {tFloat, g, s, 1});
                        emit(o, OpCompositeExtract, {tFloat, b, s, 2});
                        L[y][x] = F2(OpFAdd, F2(OpFMul, b, cHalf), F2(OpFAdd, F2(OpFMul, r, cHalf), g));
                        if (!sumS) {
                            sumS = s;
                            cnt = ts[y][x];
                        } else {
                            uint32_t ns = id();
                            emit(o, OpFAdd, {V4, ns, sumS, s});
                            sumS = ns;
                            cnt = F2(OpFAdd, cnt, ts[y][x]);
                        }
                    }
                // Direction and edge length, FsrEasuSetF on the 2x2 corners (bilinear weights).
                //    a          up
                //  b c d   left centre right
                //    e         down
                uint32_t dirX = cF0, dirY = cF0, len = cF0, magSum = 0;  // magSum: fsr_coherence, sum of w * |d|
                auto setF = [&](uint32_t w, uint32_t lA, uint32_t lB, uint32_t lC, uint32_t lD, uint32_t lE) {
                    uint32_t dA[2] = {};
                    for (int axis = 0; axis < 2; ++axis) {
                        const uint32_t lo = axis ? lA : lB, hi = axis ? lE : lD;
                        uint32_t m = G2(GlslFMax, G1(GlslFAbs, F2(OpFSub, hi, lC)), G1(GlslFAbs, F2(OpFSub, lC, lo)));
                        uint32_t rc = F2(OpFDiv, cF1, G2(GlslFMax, m, cTiny));
                        uint32_t d = F2(OpFSub, hi, lo);
                        dA[axis] = d;
                        uint32_t dw = F2(OpFMul, d, w);
                        if (axis) dirY = F2(OpFAdd, dirY, dw);
                        else dirX = F2(OpFAdd, dirX, dw);
                        uint32_t l = G2(GlslFMin, F2(OpFMul, G1(GlslFAbs, d), rc), cF1);
                        len = F2(OpFAdd, len, F2(OpFMul, F2(OpFMul, l, l), w));
                    }
                    if (rule.fsrCoherence) {
                        // this corner's gradient length, sqrt(dx^2 + dy^2), weighted
                        uint32_t mag = G1(GlslSqrt, F2(OpFAdd, F2(OpFMul, dA[0], dA[0]), F2(OpFMul, dA[1], dA[1])));
                        uint32_t mw = F2(OpFMul, mag, w);
                        magSum = magSum ? F2(OpFAdd, magSum, mw) : mw;
                    }
                };
                // in the 4x4 block [y][x]: b c / e f g h / i j k l / n o, f = [1][1]
                setF(F2(OpFMul, gx, gy), L[0][1], L[1][0], L[1][1], L[1][2], L[2][1]);  // f: b e f g j
                setF(F2(OpFMul, fx, gy), L[0][2], L[1][1], L[1][2], L[1][3], L[2][2]);  // g: c f g h k
                setF(F2(OpFMul, gx, fy), L[1][1], L[2][0], L[2][1], L[2][2], L[3][1]);  // j: f i j k n
                setF(F2(OpFMul, fx, fy), L[1][2], L[2][1], L[2][2], L[2][3], L[3][2]);  // k: g j k l o
                // normalise the direction (no direction: (1, 0)); shape the length
                uint32_t dirR = F2(OpFAdd, F2(OpFMul, dirX, dirX), F2(OpFMul, dirY, dirY));
                uint32_t zro = id(), rs = id(), dX = id();
                emit(o, OpFOrdLessThan, {tBool, zro, dirR, cTiny});
                uint32_t inv = G1(GlslInverseSqrt, G2(GlslFMax, dirR, cTiny));
                emit(o, OpSelect, {tFloat, rs, zro, cF1, inv});
                emit(o, OpSelect, {tFloat, dX, zro, cF1, dirX});
                uint32_t nx = F2(OpFMul, dX, rs), ny = F2(OpFMul, dirY, rs);
                uint32_t len1 = F2(OpFMul, len, cHalf);
                uint32_t len2 = F2(OpFMul, len1, len1);
                if (rule.fsrCoherence) {
                    // coherence = |sum w*d|^2 / (sum w*|d|)^2, at most 1; no gradient at all: 0 (EASU has no edge there)
                    uint32_t m2 = F2(OpFMul, magSum, magSum);
                    uint32_t coh = G2(GlslFMin, F2(OpFDiv, dirR, G2(GlslFMax, m2, cTiny)), cF1);
                    len2 = F2(OpFMul, len2, coh);
                    extra |= kExCoherence;
                }
                uint32_t stretch = F2(OpFDiv, F2(OpFAdd, F2(OpFMul, nx, nx), F2(OpFMul, ny, ny)),
                                      G2(GlslFMax, G1(GlslFAbs, nx), G1(GlslFAbs, ny)));
                uint32_t lx = F2(OpFAdd, cF1, F2(OpFMul, F2(OpFSub, stretch, cF1), len2));
                uint32_t ly = F2(OpFAdd, cF1, F2(OpFMul, cNegHalf, len2));
                uint32_t lob = F2(OpFAdd, cHalf, F2(OpFMul, cLobK, len2));
                uint32_t clp = F2(OpFDiv, cF1, lob);
                // FsrEasuTapF per tap: offset rotated into the edge direction, scaled, Lanczos-like weight
                // (upscale=: also alpha, over all taps: accA = sum(w * a), wSum = sum(w))
                uint32_t accA = 0, wSum = 0;
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x) {
                        if (!tt[y][x]) continue;
                        uint32_t ox = F2(OpFSub, cTapF[x], fx), oy = F2(OpFSub, cTapF[y], fy);
                        uint32_t vx = F2(OpFMul, F2(OpFAdd, F2(OpFMul, ox, nx), F2(OpFMul, oy, ny)), lx);
                        uint32_t vy = F2(OpFMul, F2(OpFSub, F2(OpFMul, oy, nx), F2(OpFMul, ox, ny)), ly);
                        uint32_t d2 = G2(GlslFMin, F2(OpFAdd, F2(OpFMul, vx, vx), F2(OpFMul, vy, vy)), clp);
                        uint32_t wB = F2(OpFSub, F2(OpFMul, cTwoFifths, d2), cF1);
                        uint32_t wA = F2(OpFSub, F2(OpFMul, lob, d2), cF1);
                        uint32_t wB2 = F2(OpFSub, F2(OpFMul, c25_16, F2(OpFMul, wB, wB)), c9_16);
                        uint32_t w = F2(OpFMul, wB2, F2(OpFMul, wA, wA));
                        addC(tt[y][x], F2(OpFMul, w, ts[y][x]));
                        if (pic || rule.fsrAlpha) {
                            uint32_t a = id();
                            emit(o, OpCompositeExtract, {tFloat, a, tt[y][x], 3});
                            uint32_t wa = F2(OpFMul, w, a);
                            accA = accA ? F2(OpFAdd, accA, wa) : wa;
                            wSum = wSum ? F2(OpFAdd, wSum, w) : w;
                        }
                    }
                uint32_t ic = F2(OpFDiv, cF1, G2(GlslFMax, cnt, cEps));
                meanS = id();
                emit(o, OpVectorTimesScalar, {V4, meanS, sumS, ic});
                // range of the kept corners, in straight (un-premultiplied) colour
                uint32_t mn = 0, mx = 0;
                for (int k = 0; k < 4; ++k) {
                    uint32_t ak = id(), akm = id(), ik = id(), sk = id(), ks = id(), on = id(), bg = id(), lo = id(), hi = id();
                    if (opq) ak = cF1;
                    else emit(o, OpCompositeExtract, {tFloat, ak, t[k], 3});
                    emit(o, OpExtInst, {tFloat, akm, glsl, GlslFMax, ak, cEps});
                    emit(o, OpFDiv, {tFloat, ik, cF1, akm});
                    emit(o, OpVectorTimesScalar, {V4, sk, t[k], ik});
                    emit(o, OpVectorTimesScalar, {V4, ks, sk, selA[k]});
                    emit(o, OpFSub, {tFloat, on, cF1, selA[k]});
                    emit(o, OpVectorTimesScalar, {V4, bg, cBig4, on});
                    emit(o, OpFAdd, {V4, lo, ks, bg});  // kept: s, else +big (ignored by min)
                    emit(o, OpFSub, {V4, hi, ks, bg});  // kept: s, else -big (ignored by max)
                    if (!mn) {
                        mn = lo;
                        mx = hi;
                    } else {
                        uint32_t nmn = id(), nmx = id();
                        emit(o, OpExtInst, {V4, nmn, glsl, GlslFMin, mn, lo});
                        emit(o, OpExtInst, {V4, nmx, glsl, GlslFMax, mx, hi});
                        mn = nmn;
                        mx = nmx;
                    }
                }
                uint32_t denC = id(), denCm = id(), invC = id(), sC = id(), sCl = id(), invB = id(), sB = id(), lim = id(),
                         okC = id(), fC = id(), dS = id(), dSf = id(), sF = id(), colC = id();
                emit(o, OpCompositeExtract, {tFloat, denC, accC, 3});
                emit(o, OpExtInst, {tFloat, denCm, glsl, GlslFMax, denC, cEps});
                emit(o, OpFDiv, {tFloat, invC, cF1, denCm});
                emit(o, OpVectorTimesScalar, {V4, sC, accC, invC});
                emit(o, OpExtInst, {V4, sCl, glsl, GlslFClamp, sC, mn, mx});
                // the bilinear fallback
                emit(o, OpFDiv, {tFloat, invB, cF1, den});
                emit(o, OpVectorTimesScalar, {V4, sB, acc, invB});
                // EASU only where its alpha sum is at least a quarter of the bilinear one
                emit(o, OpFMul, {tFloat, lim, sum, cQuarter});
                emit(o, OpFOrdGreaterThan, {tBool, okC, denC, lim});
                emit(o, OpSelect, {tFloat, fC, okC, cF1, cF0});
                emit(o, OpFSub, {V4, dS, sCl, sB});
                emit(o, OpVectorTimesScalar, {V4, dSf, dS, fC});
                emit(o, OpFAdd, {V4, sF, sB, dSf});
                if (rule.fsrSharp > 0) {
                    // sharpen: d = sharp * (colour - mean); the largest t <= 1 that keeps colour + t * d inside the
                    // kept corners' range in every colour channel (one factor for all: no hue shift)
                    uint32_t dv = id(), dd = id(), ad = id(), hiR = id(), loR = id(), sg = id(), sgh = id(), sgs = id(), span = id(),
                             room = id(), rp = id(), adm = id(), q = id(), sh = id(), sF2 = id();
                    emit(o, OpFSub, {V4, dv, sF, meanS});
                    emit(o, OpVectorTimesScalar, {V4, dd, dv, cSharp});
                    emit(o, OpExtInst, {V4, ad, glsl, GlslFAbs, dd});
                    emit(o, OpFSub, {V4, hiR, mx, sF});  // room upwards
                    emit(o, OpFSub, {V4, loR, sF, mn});  // room downwards
                    emit(o, OpExtInst, {V4, sg, glsl, GlslFSign, dd});
                    emit(o, OpVectorTimesScalar, {V4, sgh, sg, cHalf});
                    emit(o, OpFAdd, {V4, sgs, sgh, cHalf2x4});  // 1 where d > 0, 0 where d < 0
                    emit(o, OpFSub, {V4, span, hiR, loR});
                    emit(o, OpFMul, {V4, rp, span, sgs});
                    emit(o, OpFAdd, {V4, room, loR, rp});
                    emit(o, OpExtInst, {V4, adm, glsl, GlslFMax, ad, cEps4});
                    emit(o, OpFDiv, {V4, q, room, adm});
                    uint32_t q0 = id(), q1 = id(), q2 = id();
                    emit(o, OpCompositeExtract, {tFloat, q0, q, 0});
                    emit(o, OpCompositeExtract, {tFloat, q1, q, 1});
                    emit(o, OpCompositeExtract, {tFloat, q2, q, 2});
                    uint32_t t = G2(GlslFMax, G2(GlslFMin, G2(GlslFMin, G2(GlslFMin, q0, q1), q2), cF1), cF0);
                    emit(o, OpVectorTimesScalar, {V4, sh, dd, t});
                    emit(o, OpFAdd, {V4, sF2, sF, sh});
                    sF = sF2;
                }
                if (pic) {
                    // upscale=: alpha = EASU over all taps, limited to the range of the 2x2 corners; no coverage cut
                    uint32_t aMin = G2(GlslFMin, G2(GlslFMin, aK[0], aK[1]), G2(GlslFMin, aK[2], aK[3]));
                    uint32_t aMax = G2(GlslFMax, G2(GlslFMax, aK[0], aK[1]), G2(GlslFMax, aK[2], aK[3]));
                    uint32_t aE = F2(OpFDiv, accA, G2(GlslFMax, wSum, cEps)), pa = id(), a4 = id();
                    emit(o, OpExtInst, {tFloat, pa, glsl, GlslFClamp, aE, aMin, aMax});
                    if (cSoft) {
                        // upscale_soft=: pictureSoft of the way to bilinear, premultiplied (colour sB at the alpha of
                        // all four corners)
                        uint32_t aB = F2(OpFAdd, F2(OpFAdd, F2(OpFMul, aK[0], bwK[0]), F2(OpFMul, aK[1], bwK[1])),
                                         F2(OpFAdd, F2(OpFMul, aK[2], bwK[2]), F2(OpFMul, aK[3], bwK[3])));
                        uint32_t P = id(), Q = id(), dPQ = id(), dPQs = id(), R = id(), sF3 = id();
                        emit(o, OpVectorTimesScalar, {V4, P, sF, pa});
                        emit(o, OpVectorTimesScalar, {V4, Q, sB, aB});
                        emit(o, OpFSub, {V4, dPQ, Q, P});
                        emit(o, OpVectorTimesScalar, {V4, dPQs, dPQ, cSoft});
                        emit(o, OpFAdd, {V4, R, P, dPQs});
                        pa = F2(OpFAdd, pa, F2(OpFMul, F2(OpFSub, aB, pa), cSoft));
                        emit(o, OpVectorTimesScalar, {V4, sF3, R, F2(OpFDiv, cF1, G2(GlslFMax, pa, cEps))});
                        sF = sF3;
                        extra |= kExUpSoft;
                    }
                    if (rule.pictureStraight) emit(o, OpCopyObject, {V4, colC, sF});
                    else emit(o, OpVectorTimesScalar, {V4, colC, sF, pa});
                    emit(o, OpCompositeConstruct, {V4, a4, pa, pa, pa, pa});
                    btk = a4;
                } else if (rule.fsrAlpha) {
                    // fsr_alpha=: alpha = EASU over all taps, inside the 2x2 corners' range, times the cut
                    uint32_t aMin = G2(GlslFMin, G2(GlslFMin, aK[0], aK[1]), G2(GlslFMin, aK[2], aK[3]));
                    uint32_t aMax = G2(GlslFMax, G2(GlslFMax, aK[0], aK[1]), G2(GlslFMax, aK[2], aK[3]));
                    uint32_t aE = F2(OpFDiv, accA, G2(GlslFMax, wSum, cEps)), aC = id(), a4 = id();
                    emit(o, OpExtInst, {tFloat, aC, glsl, GlslFClamp, aE, aMin, aMax});
                    uint32_t pa = F2(OpFMul, aC, kp);
                    emit(o, OpVectorTimesScalar, {V4, colC, sF, pa});
                    emit(o, OpCompositeConstruct, {V4, a4, pa, pa, pa, pa});
                    btk = a4;
                    extra |= kExEasuAlpha;
                } else {
                    emit(o, OpVectorTimesScalar, {V4, colC, sF, rak});
                }
                col = colC;
                fsrDone = true;
            }
            colRes = id();
            emit(o, OpVectorShuffle, {V4, colRes, col, btk, 0, 1, 2, 7});
            alphaSum = sum;
            };
            if (quick & 2) {
                // the least alpha of the taps, 0 for one not kept: below 1 anywhere in the 2x2 pixels = the long way
                uint32_t m = cF1;
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x) {
                        if (!tt[y][x]) continue;
                        const uint32_t a = id();
                        emit(o, OpCompositeExtract, {tFloat, a, tt[y][x], 3});
                        m = G2(GlslFMin, m, F2(OpFMul, a, ts[y][x]));
                    }
                const uint32_t part = quadAny(F2(OpFSub, cF1, m)), lLong = id(), lShort = id();
                emit(o, OpSelectionMerge, {qLab, 0});
                emit(o, OpBranchConditional, {part, lLong, lShort});
                emit(o, OpLabel, {lLong});
                body(false);
                emit(o, OpBranch, {qLab});
                const uint32_t col1 = colRes, bi1 = bi, bias1 = biasK;
                for (int k = 0; k < 16; ++k) ts[k / 4][k % 4] = selA[k / 4] = cF1;
                emit(o, OpLabel, {lShort});
                body(true);
                emit(o, OpBranch, {qLab});
                emit(o, OpLabel, {qLab});
                auto join = [&](uint32_t type, uint32_t a, uint32_t b) {
                    const uint32_t r = id();
                    emit(o, OpPhi, {type, r, a, lLong, b, lShort});
                    return r;
                };
                colRes = join(V4, col1, colRes);
                bi = join(tIvec2, bi1, bi);
                if (bias1) biasK = join(tFloat, bias1, cF0);
            } else {
                body(false);
                if (quick) {
                    emit(o, OpBranch, {qLab});
                    emit(o, OpLabel, {qLab});
                }
            }
            if (quick) extra |= kExQuick;
            if (picBr) {
                // upscale_branch: here the draw is magnified; the filtered result where some corner gives colour, and
                // after the merge the game's own sample where the branch skipped the filter
                uint32_t any = id(), any4 = id(), sel = id(), ph = id();
                emit(o, OpFOrdGreaterThan, {tBool, any, alphaSum, cF0});
                emit(o, OpCompositeConstruct, {tBvec4, any4, any, any, any, any});
                emit(o, OpSelect, {V4, sel, any4, colRes, s0});
                emit(o, OpBranch, {brMerge});
                emit(o, OpLabel, {brMerge});
                emit(o, OpPhi, {V4, ph, sel, brFilt, s0, entryLab});
                colRes = ph;
            } else if (pic) {
                // the gate: the filtered result only where the draw is magnified (a screen pixel spans less than
                // pictureGate texels on both axes) and some corner gives colour; else the game's own sample
                uint32_t fw = id(), fwx = id(), fwy = id(), m = id(), mag = id(), any = id(), ok = id(), ok4 = id(), sel = id();
                emit(o, OpFwidth, {tVec2, fw, p});
                emit(o, OpCompositeExtract, {tFloat, fwx, fw, 0});
                emit(o, OpCompositeExtract, {tFloat, fwy, fw, 1});
                emit(o, OpExtInst, {tFloat, m, glsl, GlslFMax, fwx, fwy});
                emit(o, OpFOrdLessThan, {tBool, mag, m, cGate});
                emit(o, OpFOrdGreaterThan, {tBool, any, alphaSum, cF0});
                emit(o, OpLogicalAnd, {tBool, ok, mag, any});
                emit(o, OpCompositeConstruct, {tBvec4, ok4, ok, ok, ok, ok});
                emit(o, OpSelect, {V4, sel, ok4, colRes, s0});
                colRes = sel;
            }
        };
        std::vector<const Site*> order = {&cs};
        if (maskVar) order.insert(maskFirst ? order.begin() : order.end(), &msites[0]);
        size_t from = firstFunction;
        for (size_t n = 0; n < order.size(); ++n) {
            const Site& s = *order[n];
            size_t at = ins[s.idx].pos;
            out.insert(out.end(), code.begin() + from, code.begin() + at);
            from = at + ins[s.idx].wc;
            if (n == 0) block(out, s);
            if (&s == &cs) {
                emit(out, OpCopyObject, {V4, s.result, colRes});
            } else {
                uint32_t mc = id();
                emit(out, OpExtInst, {tIvec2, mc, glsl, GlslSClamp, bi, cIv0, mMax});
                emit(out, OpImageFetch, {s.resType, s.result, mImg, mc, ImageOpLod, cI0});
            }
        }
        // the FragDepth store (depth + bias instead) and the colour store (seam_blend: the mark in its alpha), in order
        std::vector<std::pair<size_t, int>> fixes;
        if ((depthBias && biasK) || endK) fixes.push_back({depth.store, 0});
        if (seamHas || holeMag || (rule.spBake && seamOk)) fixes.push_back({cStore, 1});
        if (fixes.size() == 2 && fixes[1].first < fixes[0].first) std::swap(fixes[0], fixes[1]);
        for (const auto& fx : fixes) {
            size_t at = ins[fx.first].pos;
            out.insert(out.end(), code.begin() + from, code.begin() + at);
            if (fx.second == 0) {
                uint32_t nd = depth.val;
                if (depthBias && biasK) {
                    uint32_t t = id();
                    emit(out, OpFAdd, {tFloat, t, nd, biasK});
                    nd = t;
                }
                if (endK) {
                    uint32_t t = id();
                    emit(out, OpFAdd, {tFloat, t, nd, endK});
                    nd = t;
                }
                emit(out, OpStore, {code[at + 1], nd});
            } else if (rule.spBake) {
                // sprite_cache: the copy (see Rule::spBake). oa: an opaque pixel's mark, or 1
                uint32_t oa = cF1, ba = id(), bop = id(), low = cF0, t = id();
                if (holeMag) {
                    const uint32_t h = id();
                    emit(out, OpSelect, {tFloat, h, holeMag, cHoMk, oa});
                    oa = h;
                }
                if (seamHas) {
                    const uint32_t h = id();
                    emit(out, OpSelect, {tFloat, h, seamHas, seamCode, oa});
                    oa = h;
                }
                emit(out, OpCompositeExtract, {tFloat, ba, cs.result, 3});
                emit(out, OpFOrdGreaterThanEqual, {tBool, bop, ba, cOpq});
                if (!maskVar) emit(out, OpExtInst, {tFloat, low = id(), glsl, GlslFMin, ba, cSoftTop});
                else if (rule.soften) emit(out, OpFMul, {tFloat, low = id(), ramp1, cSoftTop});
                emit(out, OpSelect, {tFloat, t, bop, oa, low});
                uint32_t col = cs.result;
                if (maskVar) {
                    const uint32_t dr = id(), aux = id();
                    emit(out, OpCompositeExtract, {tFloat, dr, msites[0].result, 0});
                    emit(out, OpCompositeConstruct, {cOutVec, aux, dr, t, cF0, cF1});
                    emit(out, OpStore, {seamOut1, aux});
                } else {
                    emit(out, OpCompositeInsert, {cOutVec, col = id(), t, cs.result, 3});
                }
                emit(out, OpStore, {cOutVar, col});
                extra |= kExSpBake;
            } else if (holeMag) {
                // hole_fill (and seam_blend): opaque pixels store the seam mark at a piece end, else the hole mark;
                // translucent ones a + 3/255 (1 - a) (see Rule); the true alpha goes to Index 1 for the blend
                uint32_t a = id(), op = id(), t1 = id(), t2 = id(), s = id(), hm = id(), nh = id(), na = nh, nv = id(), av = id();
                emit(out, OpCompositeExtract, {tFloat, a, cVal, 3});
                emit(out, OpFOrdGreaterThanEqual, {tBool, op, a, cOpq});
                emit(out, OpFSub, {tFloat, t1, cF1, a});
                emit(out, OpFMul, {tFloat, t2, t1, cHoE});
                emit(out, OpFAdd, {tFloat, s, a, t2});
                emit(out, OpLogicalAnd, {tBool, hm, holeMag, op});
                emit(out, OpSelect, {tFloat, nh, hm, cHoMk, s});
                if (seamHas) {
                    uint32_t m = id();
                    na = id();
                    emit(out, OpLogicalAnd, {tBool, m, seamHas, op});
                    emit(out, OpSelect, {tFloat, na, m, seamCode, nh});
                    extra |= kExSeamMark;
                }
                emit(out, OpCompositeInsert, {cOutVec, nv, na, cVal, 3});
                emit(out, OpCompositeConstruct, {cOutVec, av, a, a, a, a});
                emit(out, OpStore, {seamOut1, av});
                emit(out, OpStore, {cOutVar, nv});
                extra |= kExHoleMark;
            } else {
                // opaque pixels at a piece end store the mark as alpha; the true alpha goes to Index 1 for the blend
                uint32_t a = id(), op = id(), m = id(), na = id(), nv = id(), av = id();
                emit(out, OpCompositeExtract, {tFloat, a, cVal, 3});
                emit(out, OpFOrdGreaterThanEqual, {tBool, op, a, cOpq});
                emit(out, OpLogicalAnd, {tBool, m, seamHas, op});
                emit(out, OpSelect, {tFloat, na, m, seamCode, a});
                emit(out, OpCompositeInsert, {cOutVec, nv, na, cVal, 3});
                emit(out, OpCompositeConstruct, {cOutVec, av, a, a, a, a});
                emit(out, OpStore, {seamOut1, av});
                emit(out, OpStore, {cOutVar, nv});
                extra |= kExSeamMark;
            }
            from = at + ins[fx.first].wc;
        }
        out.insert(out.end(), code.begin() + from, code.end());
        out[3] = bound;
        if (seamOut1) {
            // seam_blend: the second output's Location 0 / Index 1 after the last annotation, and its place in the entry
            // point's interface
            std::vector<Insn> oi = Parse(out);
            size_t annEnd = 0, ep = 0;
            uint32_t epWc = 0;
            for (const Insn& i : oi) {
                if (i.op == OpDecorate || i.op == 72 || i.op == 73 || i.op == 74 || i.op == 75 || i.op == 332 || i.op == 5632 ||
                    i.op == 5633)
                    annEnd = i.pos + i.wc;
                if (i.op == OpEntryPoint && !ep) ep = i.pos, epWc = i.wc;
            }
            if (!annEnd || !ep) return 0;  // nowhere to put them: the module stays unchanged
            // sprite_cache bake: Location 1 (a second attachment) instead of Location 0 / Index 1
            const uint32_t deco[8] = {(4u << 16) | OpDecorate, seamOut1, DecLocation, rule.spBake ? 1u : 0u,
                                      (4u << 16) | OpDecorate, seamOut1, DecIndex, 1};
            const uint32_t nDeco = rule.spBake ? 4 : 8;
            out.insert(out.begin() + annEnd, deco, deco + nDeco);
            if (ep > annEnd) ep += nDeco;
            out.insert(out.begin() + ep + epWc, seamOut1);
            out[ep] += 1u << 16;
        }
        code.swap(out);
        if (endBiasDoneOut) *endBiasDoneOut = endK != 0;
        if (fsrDoneOut) *fsrDoneOut = fsrDone;
        if (extraDone) *extraDone = extra;
        return (int)order.size();
    }

    size_t from = firstFunction;
    // seamSnap: each site's filtered value gets a new id; right after it, the game's id is that value with the alpha snapped
    struct SnapId {
        uint32_t filtered, game, type;
    };
    std::vector<SnapId> snapIds;
    if (seamSnap)
        for (Site& st : sites) {
            const uint32_t f = id();
            snapIds.push_back(SnapId{f, st.result, st.resType});
            st.result = f;
        }
    size_t snapNext = 0, siteNo = 0;
    auto flushSnap = [&](size_t upto) {
        for (; snapNext < upto && snapNext < snapIds.size(); ++snapNext) {
            const SnapId& q = snapIds[snapNext];
            uint32_t a = id(), b = id(), na = id();
            emit(out, OpCompositeExtract, {tFloat, a, q.filtered, 3});
            emit(out, OpFOrdGreaterThan, {tBool, b, a, cSnLo});
            emit(out, OpSelect, {tFloat, na, b, cF1, a});
            emit(out, OpCompositeInsert, {q.type, q.game, na, q.filtered, 3});
            extra |= kExSeamSnap;
        }
    };
    for (const Site& s : sites) {
        flushSnap(siteNo++);
        size_t at = ins[s.idx].pos;
        out.insert(out.end(), code.begin() + from, code.begin() + at);
        from = at + ins[s.idx].wc;
        const uint32_t V4 = s.resType;
        if (rule.edgeAA) {
            auto F2 = [&](uint32_t op, uint32_t a, uint32_t b) {
                uint32_t r = id();
                emit(out, op, {tFloat, r, a, b});
                return r;
            };
            auto G2 = [&](uint32_t fn, uint32_t a, uint32_t b) {
                uint32_t r = id();
                emit(out, OpExtInst, {tFloat, r, glsl, fn, a, b});
                return r;
            };
            uint32_t img = id(), size = id(), sizef = id(), maxc = id(), uvs = id(), fl = id(), ni = id(), c = id();
            emit(out, OpImage, {s.imageType, img, s.sampled});
            emit(out, OpImageQuerySizeLod, {tIvec2, size, img, cI0});
            emit(out, OpISub, {tIvec2, maxc, size, cIv1});
            emit(out, OpConvertSToF, {tVec2, sizef, size});
            emit(out, OpFMul, {tVec2, uvs, s.coord, sizef});
            emit(out, OpExtInst, {tVec2, fl, glsl, GlslFloor, uvs});
            emit(out, OpConvertFToS, {tIvec2, ni, fl});
            emit(out, OpExtInst, {tIvec2, c, glsl, GlslSClamp, ni, cIv0, maxc});
            // edge_aa (see Rule): base = the texel; tensor of Sobel gradients over the 5x5
            uint32_t C = id();
            emit(out, OpImageFetch, {V4, C, img, c, ImageOpLod, cI0});
            const uint32_t base = C;
            auto G1 = [&](uint32_t fn, uint32_t a) {
                uint32_t r = id();
                emit(out, OpExtInst, {tFloat, r, glsl, fn, a});
                return r;
            };
            auto G3 = [&](uint32_t fn, uint32_t a, uint32_t b, uint32_t x) {
                uint32_t r = id();
                emit(out, OpExtInst, {tFloat, r, glsl, fn, a, b, x});
                return r;
            };
            auto fetchAt = [&](uint32_t pos) {  // texel at an ivec2 position, clamped
                uint32_t qc = id(), t = id();
                emit(out, OpExtInst, {tIvec2, qc, glsl, GlslSClamp, pos, cIv0, maxc});
                emit(out, OpImageFetch, {V4, t, img, qc, ImageOpLod, cI0});
                return t;
            };
            uint32_t ch3[7][7][3] = {};
            uint32_t wsi = 0;  // edge_aa_prepass: the world image through a linear sampler, for the samples between texels
            if (wlVar) emit(out, OpLoad, {edSampled, wsi = id(), wlVar});
            uint32_t pimg = 0, psi = 0;  // edge_aa_prepass: the products image (the 7x7 colour texels are not read)
            if (ppVar) {
                emit(out, OpLoad, {edSampled, psi = id(), ppVar});
                emit(out, OpImage, {s.imageType, pimg = id(), psi});
                extra |= kExProductRead;
            }
            for (int dy = -3; dy <= 3 && !pimg; ++dy)
                for (int dx = -3; dx <= 3; ++dx) {
                    uint32_t t = C;
                    if (dx || dy) {
                        uint32_t q = id();
                        emit(out, OpIAdd, {tIvec2, q, c, cEaOff[dy + 3][dx + 3]});
                        t = fetchAt(q);
                    }
                    for (int ch = 0; ch < 3; ++ch) emit(out, OpCompositeExtract, {tFloat, ch3[dy + 3][dx + 3][ch] = id(), t, (uint32_t)ch});
                }
            auto V = [&](int x, int y, int ch) { return ch3[y + 3][x + 3][ch]; };
            uint32_t jxx = 0, jxy = 0, jyy = 0, kxx = 0, kxy = 0, kyy = 0;  // k: eaEnergy's tensor
            auto acc = [&](uint32_t& sum, uint32_t v) { sum = sum ? F2(OpFAdd, sum, v) : v; };
            uint32_t tr = 0, atr = 0, axx = 0, axy = 0, ayy = 0;
            if (cPpNorm) {
                // the energy-weighted products and the energy: the tent over the 5x5 (1 2 3 2 1 each way) as 9 samples
                // between texels (1 2 as one, 3, 2 1 as one), all of the same weight
                const uint32_t psz = id(), pszf = id(), cp = id();
                emit(out, OpImageQuerySizeLod, {tIvec2, psz, pimg, cI0});
                emit(out, OpConvertSToF, {tVec2, pszf, psz});
                emit(out, OpConvertSToF, {tVec2, cp, c});
                uint32_t sum = 0;
                for (int k = 0; k < 9; ++k) {
                    const uint32_t pos = id(), uv = id(), t = id();
                    emit(out, OpFAdd, {tVec2, pos, cp, cPpAt[k]});
                    emit(out, OpFDiv, {tVec2, uv, pos, pszf});
                    emit(out, OpImageSampleExplicitLod, {V4, t, psi, uv, ImageOpLod, cF0});
                    const uint32_t s2 = k ? id() : t;
                    if (k) emit(out, OpFAdd, {V4, s2, sum, t});
                    sum = s2;
                }
                const uint32_t m = id();
                emit(out, OpVectorTimesScalar, {V4, m, sum, cPpNorm});
                emit(out, OpCompositeExtract, {tFloat, axx = id(), m, 0});
                emit(out, OpCompositeExtract, {tFloat, axy = id(), m, 1});
                emit(out, OpCompositeExtract, {tFloat, ayy = id(), m, 2});
                emit(out, OpCompositeExtract, {tFloat, tr = id(), m, 3});
                atr = F2(OpFAdd, axx, ayy);
                extra |= kExEaEnergy;
            }
            for (int j = -2; j <= 2 && !cPpNorm; ++j)
                for (int i = -2; i <= 2; ++i) {
                    uint32_t sxx = 0, sxy = 0, syy = 0;
                    if (pimg) {  // the window texel's products, at its position + 2
                        const uint32_t q = id(), pt = id();
                        emit(out, OpIAdd, {tIvec2, q, c, cFgOff[j + 2][i + 2]});
                        emit(out, OpImageFetch, {V4, pt, pimg, q, ImageOpLod, cI0});
                        emit(out, OpCompositeExtract, {tFloat, sxx = id(), pt, 0});
                        emit(out, OpCompositeExtract, {tFloat, sxy = id(), pt, 1});
                        emit(out, OpCompositeExtract, {tFloat, syy = id(), pt, 2});
                    }
                    for (int ch = 0; ch < 3 && !pimg; ++ch) {
                        // Sobel (x8): gx = right column - left column, gy = bottom row - top row, [1 2 1] across
                        uint32_t r = F2(OpFAdd, F2(OpFAdd, V(i + 1, j - 1, ch), V(i + 1, j + 1, ch)), F2(OpFMul, V(i + 1, j, ch), cEa2));
                        uint32_t l = F2(OpFAdd, F2(OpFAdd, V(i - 1, j - 1, ch), V(i - 1, j + 1, ch)), F2(OpFMul, V(i - 1, j, ch), cEa2));
                        uint32_t b = F2(OpFAdd, F2(OpFAdd, V(i - 1, j + 1, ch), V(i + 1, j + 1, ch)), F2(OpFMul, V(i, j + 1, ch), cEa2));
                        uint32_t t = F2(OpFAdd, F2(OpFAdd, V(i - 1, j - 1, ch), V(i + 1, j - 1, ch)), F2(OpFMul, V(i, j - 1, ch), cEa2));
                        uint32_t gx = F2(OpFSub, r, l), gy = F2(OpFSub, b, t);
                        acc(sxx, F2(OpFMul, gx, gx));
                        acc(sxy, F2(OpFMul, gx, gy));
                        acc(syy, F2(OpFMul, gy, gy));
                    }
                    const uint32_t en = rule.eaEnergy ? F2(OpFAdd, sxx, syy) : 0;  // the sample's own energy
                    const int w = (3 - (i < 0 ? -i : i)) * (3 - (j < 0 ? -j : j));
                    if (w != 1) {
                        sxx = F2(OpFMul, sxx, cEaW[w]);
                        sxy = F2(OpFMul, sxy, cEaW[w]);
                        syy = F2(OpFMul, syy, cEaW[w]);
                    }
                    acc(jxx, sxx);
                    acc(jxy, sxy);
                    acc(jyy, syy);
                    if (rule.eaEnergy) {
                        acc(kxx, F2(OpFMul, sxx, en));
                        acc(kxy, F2(OpFMul, sxy, en));
                        acc(kyy, F2(OpFMul, syy, en));
                    }
                }
            if (!cPpNorm) {
                axx = F2(OpFMul, jxx, cEaNorm);
                axy = F2(OpFMul, jxy, cEaNorm);
                ayy = F2(OpFMul, jyy, cEaNorm);
                tr = atr = F2(OpFAdd, axx, ayy);
            }
            if (rule.eaEnergy && !cPpNorm) {
                axx = F2(OpFMul, kxx, cEaNorm);
                axy = F2(OpFMul, kxy, cEaNorm);
                ayy = F2(OpFMul, kyy, cEaNorm);
                atr = F2(OpFAdd, axx, ayy);
                extra |= kExEaEnergy;
            }
            uint32_t dif = F2(OpFSub, axx, ayy), jxy2 = F2(OpFMul, axy, cEa2);
            uint32_t disc = G1(GlslSqrt, F2(OpFAdd, F2(OpFMul, dif, dif), F2(OpFMul, jxy2, jxy2)));
            uint32_t cr = F2(OpFDiv, disc, G2(GlslFMax, atr, cEaTiny));
            uint32_t coh = F2(OpFMul, cr, cr);
            uint32_t mix = F2(OpFMul, F2(OpFMul, G3(GlslSmoothStep, cEaC0, cEaC1, coh), G3(GlslSmoothStep, cEaE0, cEaE1, tr)), cEaK);
            // gradient angle t: cos 2t = dif / disc, sin 2t = 2 jxy / disc; tangent = (-sin t, cos t)
            uint32_t dsc = G2(GlslFMax, disc, cEaTiny);
            uint32_t cos2 = F2(OpFDiv, dif, dsc), sin2 = F2(OpFDiv, jxy2, dsc);
            uint32_t ct = G1(GlslSqrt, G2(GlslFMax, F2(OpFMul, F2(OpFAdd, cF1, cos2), cHalf), cF0));
            uint32_t sa = G1(GlslSqrt, G2(GlslFMax, F2(OpFMul, F2(OpFSub, cF1, cos2), cHalf), cF0));
            uint32_t neg = id(), sgn = id();
            emit(out, OpFOrdLessThan, {tBool, neg, sin2, cF0});
            emit(out, OpSelect, {tFloat, sgn, neg, cEaN1, cF1});
            uint32_t st = F2(OpFMul, sa, sgn);
            uint32_t tan = id(), cfv = id();
            emit(out, OpCompositeConstruct, {tVec2, tan, F2(OpFSub, cF0, st), ct});
            emit(out, OpConvertSToF, {tVec2, cfv, c});
            // bilinear samples at k = -2, -1, 1, 2 texels along the tangent; tent 1 2 3 2 1
            auto bil = [&](uint32_t k) {
                uint32_t kt = id(), pos = id(), fl = id(), fr = id(), i0 = id(), fx = id(), fy = id();
                emit(out, OpVectorTimesScalar, {tVec2, kt, tan, k});
                emit(out, OpFAdd, {tVec2, pos, cfv, kt});
                if (wlVar) {
                    const uint32_t mid = id(), uv = id(), t = id();
                    emit(out, OpFAdd, {tVec2, mid, pos, cHalf2});
                    emit(out, OpFDiv, {tVec2, uv, mid, sizef});
                    emit(out, OpImageSampleExplicitLod, {V4, t, wsi, uv, ImageOpLod, cF0});
                    return t;
                }
                emit(out, OpExtInst, {tVec2, fl, glsl, GlslFloor, pos});
                emit(out, OpFSub, {tVec2, fr, pos, fl});
                emit(out, OpConvertFToS, {tIvec2, i0, fl});
                emit(out, OpCompositeExtract, {tFloat, fx, fr, 0});
                emit(out, OpCompositeExtract, {tFloat, fy, fr, 1});
                uint32_t p10 = id(), p01 = id(), p11 = id();
                emit(out, OpIAdd, {tIvec2, p10, i0, cEa10});
                emit(out, OpIAdd, {tIvec2, p01, i0, cEa01});
                emit(out, OpIAdd, {tIvec2, p11, i0, cIv1});
                uint32_t a = fetchAt(i0), b = fetchAt(p10), cc = fetchAt(p01), d = fetchAt(p11);
                auto lerp = [&](uint32_t u, uint32_t v, uint32_t f) {
                    uint32_t dv = id(), sv = id(), r = id();
                    emit(out, OpFSub, {V4, dv, v, u});
                    emit(out, OpVectorTimesScalar, {V4, sv, dv, f});
                    emit(out, OpFAdd, {V4, r, u, sv});
                    return r;
                };
                return lerp(lerp(a, b, fx), lerp(cc, d, fx), fy);
            };
            // where the texel stays as it is (most of them) nothing more is read
            const uint32_t lH = id(), lDo = id(), lE = id();
            if (edVar && edNoLoop) {
                const uint32_t any = id();
                emit(out, OpFOrdGreaterThan, {tBool, any, mix, cF0});
                emit(out, OpBranch, {lH});
                emit(out, OpLabel, {lH});
                emit(out, OpSelectionMerge, {lE, 0});
                emit(out, OpBranchConditional, {any, lDo, lE});
                emit(out, OpLabel, {lDo});
            }
            uint32_t sm2 = bil(cEaKn2), sm1 = bil(cEaN1), sp1 = bil(cF1), sp2 = bil(cEaK2);
            uint32_t o1 = id(), o2 = id(), o1w = id(), cw = id(), s12 = id(), s123 = id(), avg = id(), d = id(), dm = id(), res = id();
            emit(out, OpFAdd, {V4, o1, sm1, sp1});
            emit(out, OpFAdd, {V4, o2, sm2, sp2});
            emit(out, OpVectorTimesScalar, {V4, o1w, o1, cEa2});
            emit(out, OpVectorTimesScalar, {V4, cw, C, cEaW[3]});
            emit(out, OpFAdd, {V4, s12, o1w, o2});
            emit(out, OpFAdd, {V4, s123, s12, cw});
            emit(out, OpVectorTimesScalar, {V4, avg, s123, cEaNinth});
            emit(out, OpFSub, {V4, d, avg, C});
            emit(out, OpVectorTimesScalar, {V4, dm, d, mix});
            emit(out, OpFAdd, {V4, res, base, dm});
            if (edVar && edNoLoop) {
                const uint32_t moved = res;
                emit(out, OpBranch, {lE});
                emit(out, OpLabel, {lE});
                emit(out, OpPhi, {V4, res = id(), moved, lDo, base, lH});
                // edge_depth (see Rule), in branches. P: a depth step among the 3x3's step flags (21 depth texels)?
                // A (step): the depth-edge blur; the crease part counts only where no step is within 1 texel, so
                // A leaves it out. Q (no step, with creases): a kink in the 3x3 (the same 21 texels)? R: crease texels
                // in the 3x3 (depth along the cross up to 5 texels)? B (crease): the crease blur. Every other pixel keeps edge_aa's result (weight 0).
                uint32_t dsi = id(), dimg = id();
                const uint32_t lP = id(), lA = id(), lM1 = id(), lQ = cEcT ? id() : lM1;
                emit(out, OpBranch, {lP});
                emit(out, OpLabel, {lP});
                emit(out, OpLoad, {edSampled, dsi, edVar});
                emit(out, OpImage, {s.imageType, dimg, dsi});
                uint32_t fimg = 0;
                if (fgVar) {
                    uint32_t fsi = id();
                    emit(out, OpLoad, {edSampled, fsi, fgVar});
                    emit(out, OpImage, {s.imageType, fimg = id(), fsi});
                }
                // values made in a block serve only the blocks it dominates: the memo is reset per branch
                struct Memo {
                    std::map<int, uint32_t> d, h, v, st, s2, kin, cr, fg;
                } mm;
                auto K = [](int x, int y) { return (y + 8) * 32 + x + 8; };
                auto memo = [&](std::map<int, uint32_t> Memo::*m, int key, const std::function<uint32_t()>& make) {
                    auto it = (mm.*m).find(key);
                    if (it != (mm.*m).end()) return it->second;
                    const uint32_t r = make();
                    return (mm.*m)[key] = r;
                };
                // depth at (dx, dy), clamped like the colour (same size)
                auto D = [&](int dx, int dy) {
                    return memo(&Memo::d, K(dx, dy), [&] {
                        uint32_t pos = c;
                        if (dx || dy) {
                            uint32_t q = id();
                            pos = id();
                            const uint32_t off = abs(dx) <= 3 && abs(dy) <= 3 ? cEaOff[dy + 3][dx + 3] : cEcOff.at(K(dx, dy));
                            emit(out, OpIAdd, {tIvec2, q, c, off});
                            emit(out, OpExtInst, {tIvec2, pos, glsl, GlslSClamp, q, cIv0, maxc});
                        }
                        uint32_t t = id(), r = id();
                        emit(out, OpImageFetch, {V4, t, dimg, pos, ImageOpLod, cI0});
                        emit(out, OpCompositeExtract, {tFloat, r, t, 0});
                        return r;
                    });
                };
                auto jump = [&](uint32_t a, uint32_t b) {  // 1 where |a - b| > T, else 0
                    uint32_t gt = id(), r = id();
                    emit(out, OpFOrdGreaterThan, {tBool, gt, G1(GlslFAbs, F2(OpFSub, a, b)), cEdT});
                    emit(out, OpSelect, {tFloat, r, gt, cF1, cF0});
                    return r;
                };
                // step flag of texel (x, y): a jump to a 4-neighbour (h: pair (x, x + 1), v: pair (y, y + 1))
                auto H = [&](int x, int y) { return memo(&Memo::h, K(x, y), [&] { return jump(D(x + 1, y), D(x, y)); }); };
                auto Vp = [&](int x, int y) { return memo(&Memo::v, K(x, y), [&] { return jump(D(x, y + 1), D(x, y)); }); };
                // crease_flags: the flag texel of (x, y), |x|, |y| <= 2 (the image is padded: no clamp), and one flag of it
                auto FG = [&](int x, int y) {
                    return memo(&Memo::fg, K(x, y), [&] {
                        uint32_t pos = id(), t = id();
                        emit(out, OpIAdd, {tIvec2, pos, c, cFgOff[y + 2][x + 2]});
                        emit(out, OpImageFetch, {V4, t, fimg, pos, ImageOpLod, cI0});
                        return t;
                    });
                };
                auto flag = [&](int x, int y, uint32_t ch) {
                    uint32_t r = id();
                    emit(out, OpCompositeExtract, {tFloat, r, FG(x, y), ch});
                    return r;
                };
                auto St = [&](int x, int y) {
                    return memo(&Memo::st, K(x, y), [&] {
                        if (fimg) return flag(x, y, 0);
                        const uint32_t a = G2(GlslFMax, H(x - 1, y), H(x, y));
                        return G2(GlslFMax, a, G2(GlslFMax, Vp(x, y - 1), Vp(x, y)));
                    });
                };
                auto Sel = [&](uint32_t type, uint32_t cnd, uint32_t a, uint32_t b) {
                    uint32_t r = id();
                    emit(out, OpSelect, {type, r, cnd, a, b});
                    return r;
                };
                // the result moved towards `av` by m
                auto blend = [&](uint32_t av, uint32_t m) {
                    uint32_t dv = id(), dvm = id(), r = id();
                    emit(out, OpFSub, {V4, dv, av, res});
                    emit(out, OpVectorTimesScalar, {V4, dvm, dv, m});
                    emit(out, OpFAdd, {V4, r, res, dvm});
                    return r;
                };
                // tent average of the raw texels along dirV (bil reads along `tan`); guarded (crease): a tap
                // counts only where its texel's depth is within edT of the pixel's
                auto tent = [&](uint32_t dirV, bool guarded) {
                    tan = dirV;
                    uint32_t acc = id(), sw = cEdTapW[0];
                    emit(out, OpVectorTimesScalar, {V4, acc, C, cEdTapW[0]});
                    auto guard = [&](uint32_t k) {
                        uint32_t kt = id(), pos = id(), rn = id(), ip = id(), qc = id(), t = id(), dv = id(), ok = id();
                        emit(out, OpVectorTimesScalar, {tVec2, kt, tan, k});
                        emit(out, OpFAdd, {tVec2, pos, cfv, kt});
                        emit(out, OpExtInst, {tVec2, rn, glsl, GlslRoundEven, pos});
                        emit(out, OpConvertFToS, {tIvec2, ip, rn});
                        emit(out, OpExtInst, {tIvec2, qc, glsl, GlslSClamp, ip, cIv0, maxc});
                        emit(out, OpImageFetch, {V4, t, dimg, qc, ImageOpLod, cI0});
                        emit(out, OpCompositeExtract, {tFloat, dv, t, 0});
                        emit(out, OpFOrdLessThanEqual, {tBool, ok, G1(GlslFAbs, F2(OpFSub, dv, D(0, 0))), cEdT});
                        return Sel(tFloat, ok, cF1, cF0);
                    };
                    for (int k = 1; k <= edL; ++k) {
                        uint32_t pm = id(), pw = id(), a2 = id();
                        if (guarded) {
                            const uint32_t gp = guard(cEdTap[k]), gn = guard(cEdTapN[k]);
                            uint32_t bp = id(), bn = id();
                            emit(out, OpVectorTimesScalar, {V4, bp, bil(cEdTap[k]), gp});
                            emit(out, OpVectorTimesScalar, {V4, bn, bil(cEdTapN[k]), gn});
                            emit(out, OpFAdd, {V4, pm, bp, bn});
                            sw = F2(OpFAdd, sw, F2(OpFMul, F2(OpFAdd, gp, gn), cEdTapW[k]));
                        } else
                            emit(out, OpFAdd, {V4, pm, bil(cEdTap[k]), bil(cEdTapN[k])});
                        emit(out, OpVectorTimesScalar, {V4, pw, pm, cEdTapW[k]});
                        emit(out, OpFAdd, {V4, a2, acc, pw});
                        acc = a2;
                    }
                    uint32_t av = id();
                    emit(out, OpVectorTimesScalar, {V4, av, acc, guarded ? F2(OpFDiv, cF1, sw) : cEdNorm});
                    return av;
                };
                // the major axis (cos t, sin t) of a covariance, 2t = atan2(2 cxy, cxx - cyy), and its coherence
                struct Axis {
                    uint32_t coh, ct, st;
                };
                auto axis = [&](const uint32_t (&sm)[6]) {
                    const uint32_t inv = F2(OpFDiv, cF1, G2(GlslFMax, sm[0], cEaTiny));
                    const uint32_t mx = F2(OpFMul, sm[1], inv), my = F2(OpFMul, sm[2], inv);
                    const uint32_t cxx = F2(OpFSub, F2(OpFMul, sm[3], inv), F2(OpFMul, mx, mx));
                    const uint32_t cyy = F2(OpFSub, F2(OpFMul, sm[4], inv), F2(OpFMul, my, my));
                    const uint32_t cxy = F2(OpFSub, F2(OpFMul, sm[5], inv), F2(OpFMul, mx, my));
                    const uint32_t ddf = F2(OpFSub, cxx, cyy), cxy2 = F2(OpFMul, cxy, cEa2);
                    const uint32_t dsc = G1(GlslSqrt, F2(OpFAdd, F2(OpFMul, ddf, ddf), F2(OpFMul, cxy2, cxy2)));
                    Axis a;
                    a.coh = F2(OpFDiv, dsc, G2(GlslFMax, F2(OpFAdd, cxx, cyy), cEaTiny));
                    const uint32_t dmx = G2(GlslFMax, dsc, cEaTiny);
                    const uint32_t cos2 = F2(OpFDiv, ddf, dmx), sin2 = F2(OpFDiv, cxy2, dmx);
                    a.ct = G1(GlslSqrt, G2(GlslFMax, F2(OpFMul, F2(OpFAdd, cF1, cos2), cHalf), cF0));
                    const uint32_t sa = G1(GlslSqrt, G2(GlslFMax, F2(OpFMul, F2(OpFSub, cF1, cos2), cHalf), cF0));
                    uint32_t ng = id();
                    emit(out, OpFOrdLessThan, {tBool, ng, sin2, cF0});
                    a.st = F2(OpFMul, sa, Sel(tFloat, ng, cEaN1, cF1));
                    return a;
                };
                // the tent-weighted covariance sums of flags f(x, y) over the 5x5
                auto cov = [&](const std::function<uint32_t(int, int)>& f, uint32_t (&sm)[6]) {
                    for (int y = 0; y < 5; ++y)
                        for (int x = 0; x < 5; ++x)
                            for (int k = 0; k < 6; ++k) {
                                if (!cEdCov[y][x][k]) continue;
                                const uint32_t tm = F2(OpFMul, f(x - 2, y - 2), cEdCov[y][x][k]);
                                sm[k] = sm[k] ? F2(OpFAdd, sm[k], tm) : tm;
                            }
                };
                auto max8 = [&](const std::function<uint32_t(int, int)>& f) {  // max over the 8 neighbours
                    uint32_t r = 0;
                    for (int y = -1; y <= 1; ++y)
                        for (int x = -1; x <= 1; ++x)
                            if (x || y) r = r ? G2(GlslFMax, r, f(x, y)) : f(x, y);
                    return r;
                };

                // crease: |2nd difference| of the depth along x (ax 0) or y (ax 1); a kink where it is > T
                auto S2 = [&](int ax, int x, int y) {
                    return memo(&Memo::s2, ax * 4096 + K(x, y), [&] {
                        const uint32_t a = ax ? D(x, y - 1) : D(x - 1, y), b = ax ? D(x, y + 1) : D(x + 1, y);
                        return G1(GlslFAbs, F2(OpFSub, F2(OpFAdd, a, b), F2(OpFMul, D(x, y), cEa2)));
                    });
                };
                auto over = [&](uint32_t a, uint32_t t) {  // 1 where a > t, else 0
                    uint32_t gt = id();
                    emit(out, OpFOrdGreaterThan, {tBool, gt, a, t});
                    return Sel(tFloat, gt, cF1, cF0);
                };
                auto Kin = [&](int ax, int x, int y) {
                    return memo(&Memo::kin, ax * 4096 + K(x, y), [&] { return fimg ? flag(x, y, 1 + ax) : over(S2(ax, x, y), cEcT); });
                };
                // crease_flags: the crease flag of (x, y) (without them R works it out from the depth: Cr below)
                auto CrF = [&](int x, int y) { return memo(&Memo::cr, K(x, y), [&] { return flag(x, y, 3); }); };

                // crease_mask: the mask texel (weight, direction, branch) of this pixel, worked out from the same flags
                // by CreaseMaskModule; P then needs no flag reads
                uint32_t mkBranch = 0, mkWeight = 0, mkCt = 0, mkSt = 0;
                if (mkVar) {
                    const uint32_t msi = id(), mimg = id(), mt = id();
                    emit(out, OpLoad, {edSampled, msi, mkVar});
                    emit(out, OpImage, {s.imageType, mimg, msi});
                    emit(out, OpImageFetch, {V4, mt, mimg, c, ImageOpLod, cI0});
                    emit(out, OpCompositeExtract, {tFloat, mkWeight = id(), mt, 0});
                    emit(out, OpCompositeExtract, {tFloat, mkCt = id(), mt, 1});
                    emit(out, OpCompositeExtract, {tFloat, mkSt = id(), mt, 2});
                    emit(out, OpCompositeExtract, {tFloat, mkBranch = id(), mt, 3});
                    extra |= kExMaskRead;
                }
                auto Cmp2 = [&](uint32_t op, uint32_t a, uint32_t b) {
                    const uint32_t r = id();
                    emit(out, op, {tBool, r, a, b});
                    return r;
                };
                auto And2 = [&](uint32_t a, uint32_t b) {
                    const uint32_t r = id();
                    emit(out, OpLogicalAnd, {tBool, r, a, b});
                    return r;
                };
                // P: a step flag in the 3x3? With creases also: a kink in the 3x3 (none: no crease texel there).
                // stepAny (a step in the 3x3) also decides hole_fill's branch; with the mask, A runs only where its
                // weight is above 0 (elsewhere the depth-edge blur leaves the pixel as it is)
                uint32_t stepNear = 0, stepAny = 0, mkPos = 0;
                if (mkVar) {
                    mkPos = Cmp2(OpFOrdGreaterThan, mkWeight, cF0);
                    stepAny = And2(Cmp2(OpFOrdGreaterThan, mkBranch, cHalf), Cmp2(OpFOrdLessThan, mkBranch, cEdMk15));
                    stepNear = And2(stepAny, mkPos);
                } else {
                    const uint32_t nearSt = G2(GlslFMax, St(0, 0), max8(St));
                    stepAny = stepNear = Cmp2(OpFOrdGreaterThanEqual, nearSt, cHalf);
                }
                uint32_t kinNear = 0;
                if (cEcT && mkVar) {  // crease_mask: branch B with a weight above 0
                    kinNear = And2(Cmp2(OpFOrdGreaterThan, mkBranch, cEdMk15), mkPos);
                } else if (cEcT && fimg) {  // crease_flags: a crease texel in the 3x3 (R then has its answer at once)
                    kinNear = id();
                    emit(out, OpFOrdGreaterThan, {tBool, kinNear, G2(GlslFMax, CrF(0, 0), max8(CrF)), cF0});
                } else if (cEcT) {
                    auto kin2 = [&](int x, int y) { return G2(GlslFMax, Kin(0, x, y), Kin(1, x, y)); };
                    kinNear = id();
                    emit(out, OpFOrdGreaterThan, {tBool, kinNear, G2(GlslFMax, kin2(0, 0), max8(kin2)), cF0});
                }
                const Memo mP = mm;
                emit(out, OpSelectionMerge, {lM1, 0});
                emit(out, OpBranchConditional, {stepNear, lA, lQ});

                // A: the depth-edge blur (weight 1 on a step, 0.5 next to one; along the steps' major axis)
                emit(out, OpLabel, {lA});
                uint32_t rA = 0;
                if (mkVar) {  // crease_mask: the weight and direction from the mask
                    uint32_t dir = id();
                    emit(out, OpCompositeConstruct, {tVec2, dir, mkCt, mkSt});
                    rA = blend(tent(dir, false), mkWeight);
                } else {
                    const uint32_t wgt = G2(GlslFMax, St(0, 0), F2(OpFMul, max8(St), cHalf));
                    uint32_t sm[6] = {};
                    cov(St, sm);
                    const Axis ax = axis(sm);
                    const uint32_t m = F2(OpFMul, F2(OpFMul, G3(GlslSmoothStep, cEdC0, cEdC1, ax.coh), wgt), cEdK);
                    uint32_t dir = id();
                    emit(out, OpCompositeConstruct, {tVec2, dir, ax.ct, ax.st});
                    rA = blend(tent(dir, false), m);
                }
                emit(out, OpBranch, {lM1});

                uint32_t rQ = res, lQend = lP;
                if (cEcT) {
                    // Q (no step): a kink in the 3x3? R: crease texels in the 3x3? (a kink, flat 2 and 3 texels to both sides)
                    mm = mP;
                    const uint32_t lR = id(), lM2 = id(), lM3 = id();
                    emit(out, OpLabel, {lQ});
                    emit(out, OpSelectionMerge, {lM2, 0});
                    emit(out, OpBranchConditional, {kinNear, lR, lM2});
                    emit(out, OpLabel, {lR});
                    auto Cr = [&](int x, int y) {
                        if (fimg) return CrF(x, y);
                        return memo(&Memo::cr, K(x, y), [&] {
                            uint32_t fl[2];
                            for (int ax = 0; ax < 2; ++ax) {
                                const int ux = ax ? 0 : 1, uy = ax ? 1 : 0;
                                uint32_t rough = 0;
                                for (int o = 2; o <= 3; ++o)
                                    for (int sd = -1; sd <= 1; sd += 2) {
                                        const uint32_t r = over(S2(ax, x + sd * o * ux, y + sd * o * uy), cEcQ);
                                        rough = rough ? G2(GlslFMax, rough, r) : r;
                                    }
                                fl[ax] = F2(OpFMul, Kin(ax, x, y), F2(OpFSub, cF1, rough));
                            }
                            return G2(GlslFMax, fl[0], fl[1]);
                        });
                    };
                    uint32_t cnb = 0, cand = kinNear;  // crease_mask: kinNear already is B with a weight above 0
                    if (!mkVar) {
                        cnb = max8(Cr);
                        const uint32_t crMax = G2(GlslFMax, Cr(0, 0), cnb);
                        cand = id();
                        emit(out, OpFOrdGreaterThan, {tBool, cand, crMax, cF0});
                    }
                    const uint32_t lB = id();
                    emit(out, OpSelectionMerge, {lM3, 0});
                    emit(out, OpBranchConditional, {cand, lB, lM3});

                    // B: the crease blur (as A, on the crease texels; gates for rough depth, angle and contrast)
                    emit(out, OpLabel, {lB});
                    uint32_t cdir = 0, perp = 0, mFlag = 0;  // mFlag: the weight without the contrast (crease_mask)
                    uint32_t cwgt = 0, cohB = 0, rough = 0, ang = 0;
                    if (mkVar) {
                        cdir = id(), perp = id();
                        emit(out, OpCompositeConstruct, {tVec2, cdir, mkCt, mkSt});
                        emit(out, OpCompositeConstruct, {tVec2, perp, F2(OpFSub, cF0, mkSt), mkCt});
                        mFlag = mkWeight;
                    } else {
                        cwgt = G2(GlslFMax, Cr(0, 0), F2(OpFMul, cnb, cHalf));
                        uint32_t cs[6] = {}, rs = 0;
                        cov(Cr, cs);
                        for (int y = 0; y < 5; ++y)
                            for (int x = 0; x < 5; ++x) {
                                const uint32_t kk = F2(OpFMul, G2(GlslFMax, Kin(0, x - 2, y - 2), Kin(1, x - 2, y - 2)),
                                                       F2(OpFSub, cF1, Cr(x - 2, y - 2)));
                                const uint32_t tr2 = F2(OpFMul, kk, cEdCov[y][x][0]);
                                rs = rs ? F2(OpFAdd, rs, tr2) : tr2;
                            }
                        const Axis ax = axis(cs);
                        cohB = ax.coh;
                        cdir = id(), perp = id();
                        emit(out, OpCompositeConstruct, {tVec2, cdir, ax.ct, ax.st});
                        emit(out, OpCompositeConstruct, {tVec2, perp, F2(OpFSub, cF0, ax.st), ax.ct});
                        rough = G3(GlslSmoothStep, cEcR0, cEcR1, F2(OpFDiv, rs, G2(GlslFMax, F2(OpFAdd, rs, cs[0]), cEaTiny)));
                        ang = F2(OpFSub, cF1, over(cEcAng, G2(GlslFMin, G1(GlslFAbs, ax.ct), G1(GlslFAbs, ax.st))));
                    }
                    tan = perp;  // colour contrast across the line, 1.5 texels to either side
                    const uint32_t sA = bil(cEc15), sB = bil(cEcN15);
                    uint32_t cdiff = 0;
                    for (int ch = 0; ch < 3; ++ch) {
                        uint32_t a = id(), b = id();
                        emit(out, OpCompositeExtract, {tFloat, a, sA, (uint32_t)ch});
                        emit(out, OpCompositeExtract, {tFloat, b, sB, (uint32_t)ch});
                        const uint32_t d1 = G1(GlslFAbs, F2(OpFSub, a, b));
                        cdiff = cdiff ? G2(GlslFMax, cdiff, d1) : d1;
                    }
                    const uint32_t contrast = G3(GlslSmoothStep, cEcC0, cEcC1, cdiff);
                    uint32_t mc = 0;
                    if (mkVar) {
                        mc = F2(OpFMul, mFlag, contrast);
                    } else {
                        mc = F2(OpFMul, G3(GlslSmoothStep, cEdC0, cEdC1, cohB), cwgt);
                        mc = F2(OpFMul, mc, F2(OpFSub, cF1, rough));
                        mc = F2(OpFMul, mc, F2(OpFMul, ang, contrast));
                        mc = F2(OpFMul, mc, cEcK);
                    }
                    const uint32_t rB = blend(tent(cdir, true), mc);
                    emit(out, OpBranch, {lM3});
                    emit(out, OpLabel, {lM3});
                    const uint32_t rR = id();
                    emit(out, OpPhi, {V4, rR, rB, lB, res, lR});
                    emit(out, OpBranch, {lM2});
                    emit(out, OpLabel, {lM2});
                    rQ = id();
                    emit(out, OpPhi, {V4, rQ, rR, lM3, res, lQ});
                    emit(out, OpBranch, {lM1});
                    lQend = lM2;
                    extra |= kExCrease;
                }
                emit(out, OpLabel, {lM1});
                const uint32_t ph = id();
                emit(out, OpPhi, {V4, ph, rA, lA, rQ, lQend});
                res = ph;
                extra |= kExEdgeDepth | kExFlatSkip;
                if (fimg) extra |= kExFlagRead;  // crease_flags
                uint32_t curLab = lM1;  // the block the code goes on in
                if (rule.seamBlend && cSb31) {
                    // seam_blend (see Rule): only pixels whose alpha carries a mark branch off (S)
                    mm = mP;  // P's values dominate this block; the branches' do not
                    auto markAt = [&](int dx, int dy) {  // the 8-bit alpha of the texel at (dx, dy), clamped
                        uint32_t col = C;
                        if (dx || dy) {
                            uint32_t q = id();
                            emit(out, OpIAdd, {tIvec2, q, c, cEaOff[dy + 3][dx + 3]});
                            col = fetchAt(q);
                        }
                        uint32_t a = id(), s = id(), rn = id(), r = id();
                        emit(out, OpCompositeExtract, {tFloat, a, col, 3});
                        emit(out, OpFMul, {tFloat, s, a, cSb255});
                        emit(out, OpExtInst, {tFloat, rn, glsl, GlslRoundEven, s});
                        emit(out, OpConvertFToS, {tInt, r, rn});
                        return r;
                    };
                    auto ieq = [&](uint32_t a, uint32_t b) {
                        uint32_t r = id();
                        emit(out, OpIEqual, {tBool, r, a, b});
                        return r;
                    };
                    const uint32_t m0 = markAt(0, 0), isR0 = ieq(m0, cSbR), isL0 = ieq(m0, cSbL), any0 = id();
                    emit(out, OpLogicalOr, {tBool, any0, isR0, isL0});
                    const uint32_t lS = id(), lS2 = id();
                    emit(out, OpSelectionMerge, {lS2, 0});
                    emit(out, OpBranchConditional, {any0, lS, lS2});
                    emit(out, OpLabel, {lS});
                    // 1 / 0 flags of the marks along the row (dx -3..3) and above / below
                    std::map<int, uint32_t> fR, fL;
                    auto flagR = [&](int dx, int dy) {
                        const int k = K(dx, dy);
                        if (!fR.count(k)) fR[k] = Sel(tFloat, ieq(markAt(dx, dy), cSbR), cF1, cF0);
                        return fR[k];
                    };
                    auto flagL = [&](int dx, int dy) {
                        const int k = K(dx, dy);
                        if (!fL.count(k)) fL[k] = Sel(tFloat, ieq(markAt(dx, dy), cSbL), cF1, cF0);
                        return fL[k];
                    };
                    auto colAt = [&](int dx) {
                        uint32_t q = id();
                        emit(out, OpIAdd, {tIvec2, q, c, cEaOff[3][dx + 3]});
                        return fetchAt(q);
                    };
                    auto sel3 = [&](uint32_t type, uint32_t b0, uint32_t b1, uint32_t v0, uint32_t v1, uint32_t v2) {
                        return Sel(type, b0, v0, Sel(type, b1, v1, v2));  // b0 ? v0 : b1 ? v1 : v2
                    };
                    auto Cmp = [&](uint32_t op, uint32_t a, uint32_t b) {
                        uint32_t r = id();
                        emit(out, op, {tBool, r, a, b});
                        return r;
                    };
                    auto scaled = [&](uint32_t v, uint32_t f) {
                        uint32_t r = id();
                        emit(out, OpVectorTimesScalar, {V4, r, v, f});
                        return r;
                    };
                    auto add4 = [&](uint32_t a, uint32_t b) {
                        uint32_t r = id();
                        emit(out, OpFAdd, {V4, r, a, b});
                        return r;
                    };
                    // one side: s = +1 for an R pixel (its join to the right), -1 for an L pixel; returns the
                    // weight and the colour difference to the pixel across the join
                    auto side = [&](int s, uint32_t& wOut, uint32_t& dOut) {
                        auto own = [&](int i) { return s > 0 ? flagR(i * s, 0) : flagL(i * s, 0); };
                        auto oth = [&](int i) { return s > 0 ? flagL(i * s, 0) : flagR(i * s, 0); };
                        const uint32_t r1 = own(1), r2 = F2(OpFMul, r1, own(2));
                        const uint32_t n = F2(OpFAdd, r1, r2);  // own pixels between this one and the join: 0..2
                        const uint32_t l1 = own(-1), l2 = F2(OpFMul, l1, own(-2)), l3 = F2(OpFMul, l2, own(-3));
                        const uint32_t a = F2(OpFAdd, F2(OpFAdd, cF1, n), F2(OpFAdd, F2(OpFAdd, l1, l2), l3));
                        const uint32_t n0 = Cmp(OpFOrdLessThan, r1, cHalf), n1 = Cmp(OpFOrdLessThan, r2, cHalf);
                        // across the join: the first pixel must carry the other mark; b = the other run's length
                        const uint32_t o1 = oth(1), o2 = oth(2), o3 = oth(3);
                        const uint32_t there = sel3(tFloat, n0, n1, o1, o2, o3);
                        const uint32_t o23 = F2(OpFMul, o2, o3);
                        const uint32_t b = sel3(tFloat, n0, n1, F2(OpFAdd, F2(OpFAdd, cF1, o2), o23), F2(OpFAdd, cF1, o3), cF1);
                        const uint32_t j = F2(OpFAdd, n, cHalf);
                        const uint32_t w0 = F2(OpFSub, cHalf, F2(OpFDiv, j, F2(OpFAdd, a, b)));
                        const uint32_t c1 = colAt(s), c2 = colAt(2 * s), c3 = colAt(3 * s);
                        const uint32_t d1 = D(s, 0), d2 = D(2 * s, 0), d3 = D(3 * s, 0);
                        // the pixel across the join (one-hot weights, no vector select)
                        const uint32_t e0 = Sel(tFloat, n0, cF1, cF0), e1 = Sel(tFloat, n0, cF0, Sel(tFloat, n1, cF1, cF0));
                        const uint32_t e2 = F2(OpFSub, F2(OpFSub, cF1, e0), e1);
                        const uint32_t nb = add4(add4(scaled(c1, e0), scaled(c2, e1)), scaled(c3, e2));
                        const uint32_t dn = sel3(tFloat, n0, n1, d1, d2, d3);
                        const uint32_t cont = Sel(tFloat, Cmp(OpFOrdLessThan, G1(GlslFAbs, F2(OpFSub, dn, D(0, 0))), cSbT), cF1, cF0);
                        const uint32_t vert = G2(GlslFMax, s > 0 ? flagR(0, -1) : flagL(0, -1), s > 0 ? flagR(0, 1) : flagL(0, 1));
                        const uint32_t w = F2(OpFMul, F2(OpFMul, G2(GlslFMax, w0, cF0), there), F2(OpFMul, cont, vert));
                        wOut = w;
                        dOut = id();
                        emit(out, OpFSub, {V4, dOut, nb, C});
                    };
                    uint32_t wR = 0, dR = 0, wL = 0, dL = 0;
                    side(1, wR, dR);
                    side(-1, wL, dL);
                    const uint32_t fR0 = Sel(tFloat, isR0, cF1, cF0), fL0 = F2(OpFSub, cF1, fR0);
                    const uint32_t dv = add4(scaled(dR, F2(OpFMul, wR, fR0)), scaled(dL, F2(OpFMul, wL, fL0)));
                    const uint32_t rs = add4(res, dv);
                    emit(out, OpBranch, {lS2});
                    emit(out, OpLabel, {lS2});
                    const uint32_t ps = id();
                    emit(out, OpPhi, {V4, ps, rs, lS, res, lM1});
                    res = ps;
                    curLab = lS2;
                    extra |= kExSeamBlend;
                }
                if (rule.holeFill && cHfLo) {
                    // hole_fill (see Rule): a hole has a depth step to every neighbour, so only stepAny pixels branch
                    // off (H); those with 3 or 4 neighbours in front go on (H2: the pair test and the fill)
                    mm = mP;
                    const uint32_t lH = id(), lH2 = id(), lHm = id(), lHm2 = id();
                    std::map<int, uint32_t> hCol, hMk;
                    auto colH = [&](int dx, int dy) {  // the texel at (dx, dy), clamped
                        const int k = K(dx, dy);
                        if (!dx && !dy) return C;  // (no offset constant for (0, 0))
                        if (!hCol.count(k)) {
                            uint32_t q = id();
                            emit(out, OpIAdd, {tIvec2, q, c, cEaOff[dy + 3][dx + 3]});
                            hCol[k] = fetchAt(q);
                        }
                        return hCol[k];
                    };
                    auto mkH = [&](int dx, int dy) {  // 1 where its alpha is a mark (252..254), else 0
                        const int k = K(dx, dy);
                        if (!hMk.count(k)) {
                            uint32_t a = id(), lo = id(), hi = id(), both = id();
                            emit(out, OpCompositeExtract, {tFloat, a, colH(dx, dy), 3});
                            emit(out, OpFOrdGreaterThan, {tBool, lo, a, cHfLo});
                            emit(out, OpFOrdLessThan, {tBool, hi, a, cHfHi});
                            emit(out, OpLogicalAnd, {tBool, both, lo, hi});
                            hMk[k] = Sel(tFloat, both, cF1, cF0);
                        }
                        return hMk[k];
                    };
                    // (nx, ny) is in front of (x, y): nearer by more than edT (1 / 0)
                    auto nearF = [&](int x, int y, int nx, int ny) {
                        uint32_t gt = id();
                        emit(out, OpFOrdGreaterThan, {tBool, gt, F2(OpFSub, D(x, y), D(nx, ny)), cEdT});
                        return Sel(tFloat, gt, cF1, cF0);
                    };
                    emit(out, OpSelectionMerge, {lHm, 0});
                    emit(out, OpBranchConditional, {stepAny, lH, lHm});
                    emit(out, OpLabel, {lH});
                    static const int dir[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                    // cnt: neighbours in front; tg: those of them that carry a mark (the proof of the magnification)
                    uint32_t qP[4], cnt = 0, tg = 0;
                    for (int k = 0; k < 4; ++k) {
                        qP[k] = nearF(0, 0, dir[k][0], dir[k][1]);
                        cnt = cnt ? F2(OpFAdd, cnt, qP[k]) : qP[k];
                        const uint32_t t = F2(OpFMul, qP[k], mkH(dir[k][0], dir[k][1]));
                        tg = tg ? F2(OpFAdd, tg, t) : t;
                    }
                    const uint32_t lF = id(), three = id();
                    emit(out, OpFOrdGreaterThan, {tBool, three, cnt, cHf25});
                    emit(out, OpSelectionMerge, {lHm2, 0});
                    emit(out, OpBranchConditional, {three, lF, lHm2});
                    emit(out, OpLabel, {lF});
                    // the pair: the one neighbour not in front has its other 3 neighbours in front of it
                    uint32_t pr = 0, sum = 0;
                    for (int k = 0; k < 4; ++k) {
                        const int nx = dir[k][0], ny = dir[k][1];
                        uint32_t part = 0;
                        for (int j = 0; j < 4; ++j) {
                            const int mx = nx + dir[j][0], my = ny + dir[j][1];
                            if (!mx && !my) continue;
                            const uint32_t qq = nearF(nx, ny, mx, my);
                            part = part ? F2(OpFMul, part, qq) : qq;
                        }
                        const uint32_t t = F2(OpFMul, F2(OpFSub, cF1, qP[k]), part);
                        pr = pr ? F2(OpFAdd, pr, t) : t;
                        uint32_t cw = id();
                        emit(out, OpVectorTimesScalar, {V4, cw, colH(nx, ny), qP[k]});
                        if (sum) {
                            uint32_t s2 = id();
                            emit(out, OpFAdd, {V4, s2, sum, cw});
                            sum = s2;
                        } else
                            sum = cw;
                    }
                    uint32_t four = id();
                    emit(out, OpFOrdGreaterThan, {tBool, four, cnt, cHf35});
                    uint32_t tags = id();
                    emit(out, OpFOrdGreaterThan, {tBool, tags, tg, cHf15});  // at least 2 of them marked
                    const uint32_t fill = F2(OpFMul, G2(GlslFMax, Sel(tFloat, four, cF1, cF0), G2(GlslFMin, pr, cF1)),
                                             Sel(tFloat, tags, cF1, cF0));
                    uint32_t mean = id();
                    emit(out, OpVectorTimesScalar, {V4, mean, sum, F2(OpFDiv, cF1, G2(GlslFMax, cnt, cF1))});
                    const uint32_t rF = blend(mean, fill);
                    emit(out, OpBranch, {lHm2});
                    emit(out, OpLabel, {lHm2});
                    const uint32_t r2 = id();
                    emit(out, OpPhi, {V4, r2, rF, lF, res, lH});
                    emit(out, OpBranch, {lHm});
                    emit(out, OpLabel, {lHm});
                    const uint32_t r1 = id();
                    emit(out, OpPhi, {V4, r1, r2, lHm2, res, curLab});
                    res = r1;
                    curLab = lHm;
                    extra |= kExHoleFill;
                }
            }
            emit(out, OpVectorShuffle, {V4, s.result, res, base, 0, 1, 2, 7});  // rgb smoothed, alpha the base's
            continue;
        }
        uint32_t img = id(), size = id(), sizef = id(), maxc = id(), uvs = id(), p = id(), fl = id(), fr = id();
        emit(out, OpImage, {s.imageType, img, s.sampled});
        emit(out, OpImageQuerySizeLod, {tIvec2, size, img, cI0});
        emit(out, OpConvertSToF, {tVec2, sizef, size});
        emit(out, OpISub, {tIvec2, maxc, size, cIv1});
        emit(out, OpFMul, {tVec2, uvs, s.coord, sizef});
        emit(out, OpFSub, {tVec2, p, uvs, cHalf2});
        emit(out, OpExtInst, {tVec2, fl, glsl, GlslFloor, p});
        emit(out, OpFSub, {tVec2, fr, p, fl});
        uint32_t i0 = id(), i1 = id(), c00 = id(), c11 = id(), c10 = id(), c01 = id(), nfl = id(), ni = id(), cn = id();
        emit(out, OpConvertFToS, {tIvec2, i0, fl});
        emit(out, OpIAdd, {tIvec2, i1, i0, cIv1});
        emit(out, OpExtInst, {tIvec2, c00, glsl, GlslSClamp, i0, cIv0, maxc});
        emit(out, OpExtInst, {tIvec2, c11, glsl, GlslSClamp, i1, cIv0, maxc});
        emit(out, OpVectorShuffle, {tIvec2, c10, c11, c00, 0, 3});  // (x1, y0)
        emit(out, OpVectorShuffle, {tIvec2, c01, c00, c11, 0, 3});  // (x0, y1)
        emit(out, OpExtInst, {tVec2, nfl, glsl, GlslFloor, uvs});
        emit(out, OpConvertFToS, {tIvec2, ni, nfl});
        emit(out, OpExtInst, {tIvec2, cn, glsl, GlslSClamp, ni, cIv0, maxc});
        // Second texture (mask / depth): its image and largest texel position.
        uint32_t mImg = 0, mMax = 0;
        if (maskVar) {
            uint32_t mLoad = id(), mSize = id();
            mImg = id();
            mMax = id();
            emit(out, OpLoad, {maskSampledType, mLoad, maskVar});
            emit(out, OpImage, {maskImageType, mImg, mLoad});
            emit(out, OpImageQuerySizeLod, {tIvec2, mSize, mImg, cI0});
            emit(out, OpISub, {tIvec2, mMax, mSize, cIv1});
        }
        if (maskVar && rule.colourInMaskArea) {
            uint32_t a = id(), b = id(), n = id();
            emit(out, OpExtInst, {tIvec2, a, glsl, GlslSClamp, c00, cIv0, mMax});
            emit(out, OpExtInst, {tIvec2, b, glsl, GlslSClamp, c11, cIv0, mMax});
            emit(out, OpExtInst, {tIvec2, n, glsl, GlslSClamp, cn, cIv0, mMax});
            c00 = a;
            c11 = b;
            cn = n;
            c10 = id();
            c01 = id();
            emit(out, OpVectorShuffle, {tIvec2, c10, c11, c00, 0, 3});  // (x1, y0)
            emit(out, OpVectorShuffle, {tIvec2, c01, c00, c11, 0, 3});  // (x0, y1)
        }
        const uint32_t coords[5] = {c00, c10, c01, c11, cn};
        uint32_t t[5];
        for (int k = 0; k < 5; ++k) {
            t[k] = id();
            emit(out, OpImageFetch, {V4, t[k], img, coords[k], ImageOpLod, cI0});
        }
        uint32_t fx = id(), fy = id(), gx = id(), gy = id();
        emit(out, OpCompositeExtract, {tFloat, fx, fr, 0});
        emit(out, OpCompositeExtract, {tFloat, fy, fr, 1});
        emit(out, OpFSub, {tFloat, gx, cF1, fx});
        emit(out, OpFSub, {tFloat, gy, cF1, fy});
        const uint32_t wxs[4] = {gx, fx, gx, fx}, wys[4] = {gy, gy, fy, fy};
        uint32_t w[4], sc[4];
        for (int k = 0; k < 4; ++k) {
            uint32_t alpha = id(), bw = id(), keep = id(), sel = id();
            w[k] = id();
            sc[k] = id();
            emit(out, OpCompositeExtract, {tFloat, alpha, t[k], 3});
            emit(out, rule.alphaInclusive ? OpFOrdGreaterThanEqual : OpFOrdGreaterThan, {tBool, keep, alpha, cAlphaMin});
            if (maskVar) {
                uint32_t mc = id(), mt = id(), mv = id(), mk = id(), both = id();
                emit(out, OpExtInst, {tIvec2, mc, glsl, GlslSClamp, coords[k], cIv0, mMax});
                if (tMaskComp) {
                    uint32_t mm = id();
                    emit(out, OpImageFetch, {tMaskVec4, mt, mImg, mc, ImageOpLod, cI0});
                    emit(out, OpCompositeExtract, {tMaskComp, mv, mt, 0});
                    emit(out, OpUMod, {tMaskComp, mm, mv, cUMod});
                    emit(out, OpINotEqual, {tBool, mk, mm, cUNot});
                } else {
                    emit(out, OpImageFetch, {V4, mt, mImg, mc, ImageOpLod, cI0});
                    emit(out, OpCompositeExtract, {tFloat, mv, mt, 0});
                    emit(out, rule.maskGreater ? OpFOrdGreaterThan : OpFOrdLessThan, {tBool, mk, mv, cMaskVal});
                }
                emit(out, OpLogicalAnd, {tBool, both, keep, mk});
                keep = both;
            }
            emit(out, OpSelect, {tFloat, sel, keep, cF1, cF0});
            emit(out, OpFMul, {tFloat, bw, wxs[k], wys[k]});
            emit(out, OpFMul, {tFloat, w[k], bw, sel});
            emit(out, OpVectorTimesScalar, {V4, sc[k], t[k], w[k]});
        }
        // The game's textures are premultiplied (its sprite pipelines blend with ONE, ONE_MINUS_SRC_ALPHA):
        // acc.rgb / acc.a is the filtered straight colour; times the nearest alpha it is premultiplied again.
        uint32_t a01 = id(), a23 = id(), acc = id(), sum = id(), den = id(), na = id(), inv = id(), col = id();
        emit(out, OpFAdd, {V4, a01, sc[0], sc[1]});
        emit(out, OpFAdd, {V4, a23, sc[2], sc[3]});
        emit(out, OpFAdd, {V4, acc, a01, a23});
        emit(out, OpCompositeExtract, {tFloat, sum, acc, 3});
        emit(out, OpExtInst, {tFloat, den, glsl, GlslFMax, sum, cEps});
        emit(out, OpCompositeExtract, {tFloat, na, t[4], 3});
        emit(out, OpFDiv, {tFloat, inv, na, den});
        emit(out, OpVectorTimesScalar, {V4, col, acc, inv});
        emit(out, OpVectorShuffle, {V4, s.result, col, t[4], 0, 1, 2, 7});  // rgb smoothed, alpha nearest
    }
    flushSnap(sites.size());
    out.insert(out.end(), code.begin() + from, code.end());
    out[3] = bound;
    if (edVar) {
        // edge_depth: the depth variable's DescriptorSet / Binding decorations after the last annotation, and from
        // SPIR-V 1.4 on its place in the entry point's interface (all global variables are listed there)
        std::vector<Insn> oi = Parse(out);
        size_t annEnd = 0, ep = 0;
        uint32_t epWc = 0;
        for (const Insn& i : oi) {
            if (i.op == OpDecorate || i.op == 72 || i.op == 73 || i.op == 74 || i.op == 75 || i.op == 332 || i.op == 5632 ||
                i.op == 5633)
                annEnd = i.pos + i.wc;
            if (i.op == OpEntryPoint && !ep) ep = i.pos, epWc = i.wc;
        }
        if (!annEnd || !ep) return 0;  // nowhere to put them: the module stays unchanged
        // the depth (binding 0), the flags (1), the products (2), the mask (3) and the world image, filtered (4)
        const uint32_t vars[5] = {edVar, fgVar, ppVar, mkVar, wlVar};
        std::vector<uint32_t> deco, names;
        for (uint32_t k = 0; k < 5; ++k)
            if (vars[k]) {
                const uint32_t d[8] = {(4u << 16) | OpDecorate, vars[k], DecDescriptorSet, rule.edSet, (4u << 16) | OpDecorate, vars[k], DecBinding, k};
                deco.insert(deco.end(), d, d + 8);
                names.push_back(vars[k]);
            }
        if (out[1] >= 0x00010400u) {  // (the entry point comes before the decorations)
            out[ep] += (uint32_t)names.size() << 16;
            out.insert(out.begin() + ep + epWc, names.begin(), names.end());
            annEnd += names.size();
        }
        out.insert(out.begin() + annEnd, deco.begin(), deco.end());
    }
    code.swap(out);
    if (extraDone) *extraDone = extra;
    return (int)sites.size();
}

// pass_tiles= : the texels an 8x8 group of a compute pass reads, loaded once into group-shared memory. Entry k
// (0 <= k < tw * th) holds the texel at the group's origin + (ox, oy) + (k % tw, k / tw), clamped into the image as
// each read was before, so the values are the same; each invocation loads entries lidx, lidx + 64, ..., the group
// waits (OpControlBarrier), and then a read at tile offset o is entry base + o (base = ly * tw + lx). TileDecl goes
// before the function (types, the shared array, the LocalInvocationId variable and every integer constant 0..tw * th,
// so that none is made inside the function); TileLoad at the top of the function; TileRead per read.
struct TileIds {
    uint32_t sh = 0, tPE = 0, cU2 = 0, cSem = 0, base = 0;
};
template <class Emit, class Id, class CI>
static inline TileIds TileDecl(Emit& emit, Id& id, CI& ci, uint32_t tUint, uint32_t tPIn, uint32_t lidv, uint32_t elem, int n) {
    TileIds r;
    for (int v = 0; v <= n; ++v) ci(v);
    const uint32_t tArr = id(), tPArr = id();
    emit(OpTypeArray, {tArr, elem, ci(n)});
    emit(OpTypePointer, {tPArr, 4 /*Workgroup*/, tArr});
    emit(OpTypePointer, {r.tPE = id(), 4, elem});
    emit(OpVariable, {tPArr, r.sh = id(), 4});
    emit(OpVariable, {tPIn, lidv, 1 /*Input*/});
    emit(OpConstant, {tUint, r.cU2 = id(), 2 /*Workgroup*/});
    emit(OpConstant, {tUint, r.cSem = id(), 0x108 /*AcquireRelease | WorkgroupMemory*/});
    return r;
}
template <class Emit, class Id, class CI>
static inline void TileLoad(Emit& emit, Id& id, CI& ci, TileIds& r, uint32_t lidv, uint32_t gi, uint32_t im, uint32_t mx,
                            uint32_t ot0 /*the constant (ox, oy), or 0*/, uint32_t v0, uint32_t glsl, uint32_t tInt,
                            uint32_t tUint, uint32_t tBool, uint32_t tV2i, uint32_t tV3u, uint32_t tV4, uint32_t tFloat,
                            int tw, int th) {
    const uint32_t l = id(), lxu = id(), lyu = id(), lx = id(), ly = id(), lv = id(), org = id(), l8 = id(), lidx = id();
    emit(OpLoad, {tV3u, l, lidv});
    emit(OpCompositeExtract, {tUint, lxu, l, 0});
    emit(OpCompositeExtract, {tUint, lyu, l, 1});
    emit(OpBitcast, {tInt, lx, lxu});
    emit(OpBitcast, {tInt, ly, lyu});
    emit(OpCompositeConstruct, {tV2i, lv, lx, ly});
    emit(OpISub, {tV2i, org, gi, lv});
    uint32_t ot = org;
    if (ot0) emit(OpIAdd, {tV2i, ot = id(), org, ot0});
    emit(OpIMul, {tInt, l8, ly, ci(8)});
    emit(OpIAdd, {tInt, lidx, l8, lx});
    const int n = tw * th;
    for (int k0 = 0; k0 < n; k0 += 64) {
        uint32_t k = lidx, lM = 0;
        if (k0) emit(OpIAdd, {tInt, k = id(), lidx, ci(k0)});
        if (k0 + 64 > n) {  // the last round: only the invocations whose entry exists
            const uint32_t c = id(), lDo = id();
            lM = id();
            emit(OpSLessThan, {tBool, c, k, ci(n)});
            emit(OpSelectionMerge, {lM, 0});
            emit(OpBranchConditional, {c, lDo, lM});
            emit(OpLabel, {lDo});
        }
        const uint32_t tx = id(), ty = id(), tv = id(), pos = id(), pc = id(), t = id(), ptr = id(), val = id();
        emit(OpSMod, {tInt, tx, k, ci(tw)});
        emit(OpSDiv, {tInt, ty, k, ci(tw)});
        emit(OpCompositeConstruct, {tV2i, tv, tx, ty});
        emit(OpIAdd, {tV2i, pos, ot, tv});
        emit(OpExtInst, {tV2i, pc, glsl, GlslSClamp, pos, v0, mx});
        emit(OpImageFetch, {tV4, t, im, pc, ImageOpLod, ci(0)});
        emit(OpCompositeExtract, {tFloat, val, t, 0});
        emit(OpAccessChain, {r.tPE, ptr, r.sh, k});
        emit(OpStore, {ptr, val});
        if (lM) {
            emit(OpBranch, {lM});
            emit(OpLabel, {lM});
        }
    }
    emit(OpControlBarrier, {r.cU2, r.cU2, r.cSem});
    const uint32_t lt = id();
    emit(OpIMul, {tInt, lt, ly, ci(tw)});
    emit(OpIAdd, {tInt, r.base = id(), lt, lx});
}
template <class Emit, class Id, class CI>
static inline uint32_t TileRead(Emit& emit, Id& id, CI& ci, const TileIds& r, uint32_t tInt, uint32_t elem, int off) {
    const uint32_t idx = id(), ptr = id(), v = id();
    emit(OpIAdd, {tInt, idx, r.base, ci(off)});
    emit(OpAccessChain, {r.tPE, ptr, r.sh, idx});
    emit(OpLoad, {elem, v, ptr});
    return v;
}
// One more variable in the module's entry point interface (pass_tiles: the local invocation id input; PatchSpriteRead:
// the second fragment output)
static inline void AddToEntryPoint(std::vector<uint32_t>& m, uint32_t var) {
    for (size_t i = 5; i < m.size(); i += m[i] >> 16)
        if ((m[i] & 0xFFFF) == OpEntryPoint) {
            m.insert(m.begin() + i + (m[i] >> 16), var);
            m[i] += 1u << 16;
            return;
        }
}

// sprite_cache= : the read variant of a sprite shader whose patched twin (Rule r) marks its pixels (seam_blend /
// hole_fill). The game's own shader reads a copy that the spBake variant made, through nearest samplers: the colour
// copy in place of the colour texture, the aux copy in place of the mask / depth texture at (r.maskSet, r.maskBinding).
// g (see Rule::spBake) is the aux copy's .g; without a mask texture the colour copy's alpha, and the shader sees 1
// where that is a mark. This adds the twin's mark tail at the colour store: an opaque pixel (alpha >= kOpaqueTol, as
// the twin with Rule::opaqueTol) whose g is a mark stores it as its alpha; every other pixel stores a + 3/255 (1 - a)
// (hole: as the twin does with hole marks) or a. The true alpha goes to a second output at Location 0, Index 1
// (dual-source blending, as the twin). With a soft or end bias in r the depth store adds them as the twin does, the
// ramp from g. Needs exactly one read of the texture g comes from (a vec4), a single function, and the colour output's
// stores in one block after that read. Returns false (code unchanged) otherwise.
static inline bool PatchSpriteRead(std::vector<uint32_t>& code, const Rule& r, bool hole) {
    if (code.size() < 5 || code[0] != 0x07230203) return false;
    std::vector<Insn> ins = Parse(code);
    if (ins.empty()) return false;
    const bool masked = r.maskSet >= 0;
    const uint32_t gSet = masked ? (uint32_t)r.maskSet : 0, gBinding = masked ? r.maskBinding : 0;
    uint32_t bound = code[3], tFloat = 0, tBool = 0, glsl = 0;
    size_t firstFunction = 0;
    int funcs = 0;
    std::vector<uint32_t> setVars, bindVars;
    for (const Insn& i : ins) {
        const uint32_t* a = &code[i.pos];
        if (i.op == OpExtInstImport && !strcmp(reinterpret_cast<const char*>(&a[2]), "GLSL.std.450")) glsl = a[1];
        if (i.op == OpTypeFloat && a[2] == 32) tFloat = a[1];
        if (i.op == OpTypeBool) tBool = a[1];
        if (i.op == OpDecorate && i.wc >= 4 && a[2] == DecDescriptorSet && a[3] == gSet) setVars.push_back(a[1]);
        if (i.op == OpDecorate && i.wc >= 4 && a[2] == DecBinding && a[3] == gBinding) bindVars.push_back(a[1]);
        if (i.op == OpFunction) {
            if (!firstFunction) firstFunction = i.pos;
            ++funcs;
        }
    }
    uint32_t mvar = 0;
    for (uint32_t s : setVars)
        for (uint32_t b : bindVars)
            if (s == b) mvar = s;
    if (!tFloat || !mvar || !firstFunction || funcs != 1) return false;
    std::vector<uint32_t> mloads;
    for (const Insn& i : ins)
        if (i.op == OpLoad && i.wc == 4 && code[i.pos + 3] == mvar) mloads.push_back(code[i.pos + 2]);
    size_t msite = 0;
    int nm = 0;
    uint32_t mres = 0, mtype = 0;
    for (size_t k = 0; k < ins.size(); ++k) {
        if (ins[k].op != OpImageSampleImplicitLod) continue;
        for (uint32_t l : mloads)
            if (code[ins[k].pos + 3] == l) {
                msite = k;
                mtype = code[ins[k].pos + 1];
                mres = code[ins[k].pos + 2];
                ++nm;
            }
    }
    if (nm != 1) return false;
    bool mvec4 = false;
    for (const Insn& i : ins)
        if (i.op == OpTypeVector && code[i.pos + 1] == mtype && code[i.pos + 2] == tFloat && code[i.pos + 3] == 4) mvec4 = true;
    // the colour output, as PatchSmooth's seam marks find it
    uint32_t loc0 = 0, outPtr = 0, outVec = 0;
    int loc0n = 0;
    bool builtin = false, hasIndex = false, vec4f = false;
    for (const Insn& i : ins)
        if (i.op == OpDecorate && i.wc == 4 && code[i.pos + 2] == DecLocation && code[i.pos + 3] == 0)
            for (const Insn& v : ins)
                if (v.op == OpVariable && code[v.pos + 2] == code[i.pos + 1] && code[v.pos + 3] == 3 /*Output*/) {
                    loc0 = code[i.pos + 1];
                    outPtr = code[v.pos + 1];
                    ++loc0n;
                }
    for (const Insn& i : ins) {
        if (i.op == OpDecorate && i.wc >= 3 && code[i.pos + 2] == DecIndex) hasIndex = true;
        if (i.op == OpDecorate && i.wc >= 3 && code[i.pos + 2] == DecBuiltIn && code[i.pos + 1] == loc0) builtin = true;
        if (i.op == OpTypePointer && code[i.pos + 1] == outPtr) outVec = code[i.pos + 3];
    }
    for (const Insn& i : ins)
        if (i.op == OpTypeVector && code[i.pos + 1] == outVec && code[i.pos + 2] == tFloat && code[i.pos + 3] == 4) vec4f = true;
    int stores = 0;
    size_t firstStore = 0, cStore = 0;
    uint32_t cVal = 0;
    for (size_t k = 0; loc0 && k < ins.size(); ++k)
        if (ins[k].op == OpStore && code[ins[k].pos + 1] == loc0) {
            if (!stores++) firstStore = k;
            cStore = k;
            cVal = code[ins[k].pos + 2];
        }
    bool oneBlock = stores > 0;
    for (size_t k = firstStore; oneBlock && k < cStore; ++k) oneBlock = ins[k].op != OpLabel;
    if (loc0n != 1 || builtin || hasIndex || !vec4f || !mvec4 || !oneBlock || firstStore <= msite) return false;
    // the depth biases of the twin; their derivatives need the entry block, so the read must be in it
    const bool soft = masked && r.soften && (r.softBiasPx > 0 || r.softBiasAbs > 0), end = r.endBiasPx > 0 || r.endBiasAbs > 0;
    DepthSrc depth;
    if (soft || end) {
        int labels = 0;
        for (size_t k = 0; k < msite; ++k) labels += ins[k].op == OpLabel;
        depth = FindDepthSrc(code, ins, msite, tFloat);
        if (!glsl || !depth.ok || labels != 1) return false;
    }
    auto id = [&]() { return bound++; };
    auto emit = [](std::vector<uint32_t>& o, uint32_t op, std::initializer_list<uint32_t> ops) {
        o.push_back(((uint32_t)(ops.size() + 1) << 16) | op);
        o.insert(o.end(), ops.begin(), ops.end());
    };
    std::vector<uint32_t> g;
    if (!tBool) emit(g, OpTypeBool, {tBool = id()});
    auto constant = [&](float v) {
        const uint32_t c = id();
        emit(g, OpConstant, {tFloat, c, FloatBits(v)});
        return c;
    };
    const uint32_t c1 = constant(1.0f), c0 = constant(0.0f), cOpq = constant(kOpaqueTol), cMin = constant(kMarkMin), out1 = id();
    emit(g, OpVariable, {outPtr, out1, 3 /*Output*/});
    // code[at .. at + wc) becomes `c`, in the order of the module
    struct Edit {
        size_t at, wc;
        std::vector<uint32_t> c;
    };
    std::vector<Edit> edits;
    uint32_t gg = 0, softK = 0, endK = 0;
    {
        // the read: before it what the biases take from the depth; after it g
        Edit e{ins[msite].pos, ins[msite].wc, {}};
        if (soft) {
            const uint32_t fz = id(), px = id();
            emit(e.c, OpFwidth, {tFloat, fz, EmitDepthLoad(e.c, id, emit, tFloat, depth)});
            emit(e.c, OpFMul, {tFloat, px, fz, constant(r.softBiasPx)});
            emit(e.c, OpFAdd, {tFloat, softK = id(), px, constant(r.softBiasAbs)});
        }
        if (end)
            endK = EmitEndBias(e.c, id, emit, glsl, tFloat, tBool, c0, c1, code[ins[msite].pos + 4], depth, constant(r.endBiasPx),
                               constant(r.endBiasAbs));
        e.c.insert(e.c.end(), code.begin() + e.at, code.begin() + e.at + e.wc);
        if (masked) {
            emit(e.c, OpCompositeExtract, {tFloat, gg = id(), mres, 1});
        } else {
            const uint32_t raw = id(), lo = id(), hi = id(), mk = id(), al = id();
            e.c[e.c.size() - e.wc + 2] = raw;  // (the sample's result; the game's id is the value the shader goes on with)
            emit(e.c, OpCompositeExtract, {tFloat, gg = id(), raw, 3});
            emit(e.c, OpFOrdGreaterThan, {tBool, lo, gg, cMin});
            emit(e.c, OpFOrdLessThan, {tBool, hi, gg, cOpq});
            emit(e.c, OpLogicalAnd, {tBool, mk, lo, hi});
            emit(e.c, OpSelect, {tFloat, al, mk, c1, gg});
            emit(e.c, OpCompositeInsert, {mtype, mres, al, raw, 3});
        }
        edits.push_back(e);
    }
    {
        Edit e{ins[cStore].pos, ins[cStore].wc, {}};
        const uint32_t a = id(), op = id(), lt = id(), gt = id(), m0 = id(), m = id(), na = id(), nv = id(), av = id();
        emit(e.c, OpCompositeExtract, {tFloat, a, cVal, 3});
        emit(e.c, OpFOrdGreaterThanEqual, {tBool, op, a, cOpq});
        emit(e.c, OpFOrdLessThan, {tBool, lt, gg, cOpq});
        // g below the marks: the patched shader's alpha was below 1 there (the copy may have rounded it up): no mark
        emit(e.c, OpFOrdGreaterThan, {tBool, gt, gg, cMin});
        emit(e.c, OpLogicalAnd, {tBool, m0, op, lt});
        emit(e.c, OpLogicalAnd, {tBool, m, m0, gt});
        uint32_t tr = a;
        if (hole) {
            const uint32_t t1 = id(), t2 = id();
            tr = id();
            emit(e.c, OpFSub, {tFloat, t1, c1, a});
            emit(e.c, OpFMul, {tFloat, t2, t1, constant(3.0f / 255.0f)});
            emit(e.c, OpFAdd, {tFloat, tr, a, t2});
        }
        emit(e.c, OpSelect, {tFloat, na, m, gg, tr});
        emit(e.c, OpCompositeInsert, {outVec, nv, na, cVal, 3});
        emit(e.c, OpCompositeConstruct, {outVec, av, a, a, a, a});
        emit(e.c, OpStore, {out1, av});
        emit(e.c, OpStore, {loc0, nv});
        edits.push_back(e);
    }
    if (soft || end) {
        Edit e{ins[depth.store].pos, ins[depth.store].wc, {}};
        uint32_t nd = depth.val;
        if (soft) {  // (1 - ramp) * softK: g = ramp * kSoftTop, or 252/255 and more for an opaque pixel
            const uint32_t q = id(), d = id(), om = id(), b = id(), t = id();
            emit(e.c, OpFMul, {tFloat, q, gg, constant(1.0f / kSoftTop)});
            emit(e.c, OpFSub, {tFloat, d, c1, q});
            emit(e.c, OpExtInst, {tFloat, om, glsl, GlslFMax, d, c0});
            emit(e.c, OpFMul, {tFloat, b, softK, om});
            emit(e.c, OpFAdd, {tFloat, t, nd, b});
            nd = t;
        }
        if (end) {
            const uint32_t t = id();
            emit(e.c, OpFAdd, {tFloat, t, nd, endK});
            nd = t;
        }
        emit(e.c, OpStore, {code[e.at + 1], nd});
        edits.push_back(e);
        if (edits[2].at < edits[1].at) std::swap(edits[1], edits[2]);
    }
    std::vector<uint32_t> out(code.begin(), code.begin() + firstFunction);
    out.insert(out.end(), g.begin(), g.end());
    size_t from = firstFunction;
    for (const Edit& e : edits) {
        out.insert(out.end(), code.begin() + from, code.begin() + e.at);
        out.insert(out.end(), e.c.begin(), e.c.end());
        from = e.at + e.wc;
    }
    out.insert(out.end(), code.begin() + from, code.end());
    out[3] = bound;
    // the second output's Location 0 / Index 1 after the last annotation, and its place in the entry point's interface
    std::vector<Insn> oi = Parse(out);
    size_t annEnd = 0;
    for (const Insn& i : oi)
        if (i.op == OpDecorate || i.op == 72 || i.op == 73 || i.op == 74 || i.op == 75 || i.op == 332 || i.op == 5632 || i.op == 5633)
            annEnd = i.pos + i.wc;
    if (!annEnd) return false;
    const uint32_t deco[8] = {(4u << 16) | OpDecorate, out1, DecLocation, 0, (4u << 16) | OpDecorate, out1, DecIndex, 1};
    out.insert(out.begin() + annEnd, deco, deco + 8);
    AddToEntryPoint(out, out1);
    code.swap(out);
    return true;
}

// crease_flags= : the compute shader that fills the flag image (see Rule::edFlags), local size 8x8, straight-line. Set 0,
// binding 0: the depth copy (sampler2D, .r); binding 1: the flag image (rgba8 storage image), 2 texels larger than the
// depth on every side and rounded up to a multiple of 8 (every invocation stores in bounds). Invocation (gx, gy) is the
// depth texel p = (gx - 2, gy - 2); each depth read is clamped to the depth image on its own, as the world copy clamps
// its reads: r = a step (|depth difference| > edT to a 4-neighbour), g / b = a kink along x / y (|2nd difference| > ecT),
// a = a crease texel (a kink along an axis whose |2nd difference| is <= ecQ at 2 and 3 texels to both sides). The same
// operations as in the world copy, so the flags are exactly those it worked out itself.
// With tiles (pass_tiles=): the 16x16 depth texels the group reads (its texels' cross of radius 4) through TileLoad.
static inline std::vector<uint32_t> DepthFlagsModule(float edT, float ecT, float ecQ, bool tiles = false) {
    std::vector<uint32_t> m = {0x07230203u, 0x00010000u, 0, 0, 0};
    uint32_t next = 1;
    auto id = [&] { return next++; };
    auto emit = [&](uint32_t op, std::initializer_list<uint32_t> a) {
        m.push_back(((uint32_t)(a.size() + 1) << 16) | op);
        m.insert(m.end(), a.begin(), a.end());
    };
    auto emitStr = [&](uint32_t op, std::initializer_list<uint32_t> pre, const char* s, std::initializer_list<uint32_t> post) {
        std::vector<uint32_t> w(pre);
        const size_t n = strlen(s) + 1, at = w.size();
        w.resize(at + (n + 3) / 4, 0);
        memcpy(&w[at], s, n);
        w.insert(w.end(), post.begin(), post.end());
        m.push_back(((uint32_t)(w.size() + 1) << 16) | op);
        m.insert(m.end(), w.begin(), w.end());
    };
    const uint32_t glsl = id(), main = id(), gid = id(), dvar = id(), fvar = id();
    const uint32_t lidv = tiles ? id() : 0;  // pass_tiles: LocalInvocationId
    emit(OpCapability, {1 /*Shader*/});
    emit(OpCapability, {CapImageQuery});
    emitStr(OpExtInstImport, {glsl}, "GLSL.std.450", {});
    emit(OpMemoryModel, {0 /*Logical*/, 1 /*GLSL450*/});
    emitStr(OpEntryPoint, {5 /*GLCompute*/, main}, "main", {gid});
    emit(OpExecutionMode, {main, 17 /*LocalSize*/, 8, 8, 1});
    emit(OpDecorate, {gid, DecBuiltIn, 28 /*GlobalInvocationId*/});
    emit(OpDecorate, {dvar, DecDescriptorSet, 0});
    emit(OpDecorate, {dvar, DecBinding, 0});
    emit(OpDecorate, {fvar, DecDescriptorSet, 0});
    emit(OpDecorate, {fvar, DecBinding, 1});
    if (tiles) emit(OpDecorate, {lidv, DecBuiltIn, 27 /*LocalInvocationId*/});
    const uint32_t tVoid = id(), tFn = id(), tBool = id(), tInt = id(), tUint = id(), tFloat = id(), tV2i = id(), tV3u = id(),
                   tV4 = id(), tImg = id(), tSImg = id(), tPS = id(), tSt = id(), tPSt = id(), tPIn = id();
    emit(OpTypeVoid, {tVoid});
    emit(OpTypeFunction, {tFn, tVoid});
    emit(OpTypeBool, {tBool});
    emit(OpTypeInt, {tInt, 32, 1});
    emit(OpTypeInt, {tUint, 32, 0});
    emit(OpTypeFloat, {tFloat, 32});
    emit(OpTypeVector, {tV2i, tInt, 2});
    emit(OpTypeVector, {tV3u, tUint, 3});
    emit(OpTypeVector, {tV4, tFloat, 4});
    emit(OpTypeImage, {tImg, tFloat, 1 /*2D*/, 0, 0, 0, 1 /*sampled*/, 0 /*Unknown*/});
    emit(OpTypeSampledImage, {tSImg, tImg});
    emit(OpTypePointer, {tPS, 0 /*UniformConstant*/, tSImg});
    emit(OpTypeImage, {tSt, tFloat, 1 /*2D*/, 0, 0, 0, 2 /*storage*/, 4 /*Rgba8*/});
    emit(OpTypePointer, {tPSt, 0, tSt});
    emit(OpTypePointer, {tPIn, 1 /*Input*/, tV3u});
    emit(OpVariable, {tPS, dvar, 0});
    emit(OpVariable, {tPSt, fvar, 0});
    emit(OpVariable, {tPIn, gid, 1});
    std::map<int, uint32_t> ic;
    auto ci = [&](int v) {
        auto it = ic.find(v);
        if (it != ic.end()) return it->second;
        const uint32_t r = id();
        emit(OpConstant, {tInt, r, (uint32_t)v});
        return ic[v] = r;
    };
    std::map<int, uint32_t> vc;
    auto cv = [&](int dx, int dy) {
        const int k = (dy + 8) * 32 + dx + 8;
        auto it = vc.find(k);
        if (it != vc.end()) return it->second;
        const uint32_t a = ci(dx), b = ci(dy), r = id();
        emit(OpConstantComposite, {tV2i, r, a, b});
        return vc[k] = r;
    };
    auto cf = [&](float f) {
        const uint32_t r = id();
        emit(OpConstant, {tFloat, r, FloatBits(f)});
        return r;
    };
    const uint32_t i0 = ci(0), v0 = cv(0, 0), v1 = cv(1, 1), v2 = cv(2, 2);
    for (int k = -4; k <= 4; ++k)
        if (k) cv(k, 0), cv(0, k);
    const uint32_t f0 = cf(0.0f), f1 = cf(1.0f), f2 = cf(2.0f), cT = cf(edT), cK = cf(ecT), cQ = cf(ecQ);
    TileIds tl;
    const uint32_t cTo = tiles ? cv(-6, -6) : 0;  // the tile's origin: the group's first texel - 2 - 4
    if (tiles) tl = TileDecl(emit, id, ci, tUint, tPIn, lidv, tFloat, 16 * 16);
    emit(OpFunction, {tVoid, main, 0, tFn});
    emit(OpLabel, {id()});
    const uint32_t g = id(), gx = id(), gy = id(), ix = id(), iy = id(), gi = id(), p = id(), si = id(), im = id(), sz = id(), mx = id();
    emit(OpLoad, {tV3u, g, gid});
    emit(OpCompositeExtract, {tUint, gx, g, 0});
    emit(OpCompositeExtract, {tUint, gy, g, 1});
    emit(OpBitcast, {tInt, ix, gx});
    emit(OpBitcast, {tInt, iy, gy});
    emit(OpCompositeConstruct, {tV2i, gi, ix, iy});
    emit(OpISub, {tV2i, p, gi, v2});
    emit(OpLoad, {tSImg, si, dvar});
    emit(OpImage, {tImg, im, si});
    emit(OpImageQuerySizeLod, {tV2i, sz, im, i0});
    emit(OpISub, {tV2i, mx, sz, v1});
    if (tiles) TileLoad(emit, id, ci, tl, lidv, gi, im, mx, cTo, v0, glsl, tInt, tUint, tBool, tV2i, tV3u, tV4, tFloat, 16, 16);
    std::map<int, uint32_t> dm;
    auto D = [&](int dx, int dy) {
        const int k = (dy + 8) * 32 + dx + 8;
        auto it = dm.find(k);
        if (it != dm.end()) return it->second;
        if (tiles) return dm[k] = TileRead(emit, id, ci, tl, tInt, tFloat, (dy + 4) * 16 + dx + 4);
        uint32_t q = p, qc = id(), t = id(), r = id();
        if (dx || dy) emit(OpIAdd, {tV2i, q = id(), p, cv(dx, dy)});
        emit(OpExtInst, {tV2i, qc, glsl, GlslSClamp, q, v0, mx});
        emit(OpImageFetch, {tV4, t, im, qc, ImageOpLod, i0});
        emit(OpCompositeExtract, {tFloat, r, t, 0});
        return dm[k] = r;
    };
    auto F2 = [&](uint32_t op, uint32_t a, uint32_t b) {
        const uint32_t r = id();
        emit(op, {tFloat, r, a, b});
        return r;
    };
    auto B2 = [&](uint32_t op, uint32_t a, uint32_t b) {
        const uint32_t r = id();
        emit(op, {tBool, r, a, b});
        return r;
    };
    auto absf = [&](uint32_t a) {
        const uint32_t r = id();
        emit(OpExtInst, {tFloat, r, glsl, GlslFAbs, a});
        return r;
    };
    auto jump = [&](uint32_t a, uint32_t b) { return B2(OpFOrdGreaterThan, absf(F2(OpFSub, a, b)), cT); };
    // |2nd difference| along axis ax at o texels from p, as the world copy's S2: |(a + b) - d * 2|
    auto S2 = [&](int ax, int o) {
        const int ux = ax ? 0 : 1, uy = ax ? 1 : 0;
        const uint32_t a = D((o - 1) * ux, (o - 1) * uy), b = D((o + 1) * ux, (o + 1) * uy);
        return absf(F2(OpFSub, F2(OpFAdd, a, b), F2(OpFMul, D(o * ux, o * uy), f2)));
    };
    auto sel = [&](uint32_t b) {
        const uint32_t r = id();
        emit(OpSelect, {tFloat, r, b, f1, f0});
        return r;
    };
    const uint32_t st = B2(OpLogicalOr, B2(OpLogicalOr, jump(D(0, 0), D(-1, 0)), jump(D(1, 0), D(0, 0))),
                           B2(OpLogicalOr, jump(D(0, 0), D(0, -1)), jump(D(0, 1), D(0, 0))));
    uint32_t kin[2], cr[2];
    for (int ax = 0; ax < 2; ++ax) {
        kin[ax] = B2(OpFOrdGreaterThan, S2(ax, 0), cK);
        uint32_t rough = 0;
        for (int o : {-3, -2, 2, 3}) {
            const uint32_t r = B2(OpFOrdGreaterThan, S2(ax, o), cQ);
            rough = rough ? B2(OpLogicalOr, rough, r) : r;
        }
        const uint32_t flat = id();
        emit(OpLogicalNot, {tBool, flat, rough});
        cr[ax] = B2(OpLogicalAnd, kin[ax], flat);
    }
    const uint32_t v = id(), fi = id();
    emit(OpCompositeConstruct, {tV4, v, sel(st), sel(kin[0]), sel(kin[1]), sel(B2(OpLogicalOr, cr[0], cr[1]))});
    emit(OpLoad, {tSt, fi, fvar});
    emit(OpImageWrite, {fi, gi, v});
    if (tiles) AddToEntryPoint(m, lidv);
    emit(OpReturn, {});
    emit(OpFunctionEnd, {});
    m[3] = next;
    return m;
}

// edge_aa_prepass= : the compute shader that fills the products image (see Rule::eaPre), local size 8x8, straight-line.
// Set 0, binding 0: the world image (sampler2D); binding 1: the products image (rgba16f), 2 texels
// larger than the world image on every side and rounded up to a multiple of 8 (every invocation stores in bounds).
// Invocation (gx, gy) is the world texel p = (gx - 2, gy - 2): over its 3x3 (each texel clamped into the image, as the
// world copy reads them) the Sobel gradients of R, G and B as edge_aa forms them, (sxx, sxy, syy, 0) summed over the
// three channels, in the world copy's order of operations; with energy (eaEnergy): (sxx, sxy, syy, 1) * (sxx + syy).
static inline std::vector<uint32_t> EdgeProductsModule(bool energy) {
    std::vector<uint32_t> m = {0x07230203u, 0x00010000u, 0, 0, 0};
    uint32_t next = 1;
    auto id = [&] { return next++; };
    auto emit = [&](uint32_t op, std::initializer_list<uint32_t> a) {
        m.push_back(((uint32_t)(a.size() + 1) << 16) | op);
        m.insert(m.end(), a.begin(), a.end());
    };
    auto emitStr = [&](uint32_t op, std::initializer_list<uint32_t> pre, const char* s, std::initializer_list<uint32_t> post) {
        std::vector<uint32_t> w(pre);
        const size_t n = strlen(s) + 1, at = w.size();
        w.resize(at + (n + 3) / 4, 0);
        memcpy(&w[at], s, n);
        w.insert(w.end(), post.begin(), post.end());
        m.push_back(((uint32_t)(w.size() + 1) << 16) | op);
        m.insert(m.end(), w.begin(), w.end());
    };
    const uint32_t glsl = id(), main = id(), gid = id(), cvar = id(), pvar = id();
    emit(OpCapability, {1 /*Shader*/});
    emit(OpCapability, {CapImageQuery});
    emitStr(OpExtInstImport, {glsl}, "GLSL.std.450", {});
    emit(OpMemoryModel, {0 /*Logical*/, 1 /*GLSL450*/});
    emitStr(OpEntryPoint, {5 /*GLCompute*/, main}, "main", {gid});
    emit(OpExecutionMode, {main, 17 /*LocalSize*/, 8, 8, 1});
    emit(OpDecorate, {gid, DecBuiltIn, 28 /*GlobalInvocationId*/});
    emit(OpDecorate, {cvar, DecDescriptorSet, 0});
    emit(OpDecorate, {cvar, DecBinding, 0});
    emit(OpDecorate, {pvar, DecDescriptorSet, 0});
    emit(OpDecorate, {pvar, DecBinding, 1});
    const uint32_t tVoid = id(), tFn = id(), tInt = id(), tUint = id(), tFloat = id(), tV2i = id(), tV3u = id(), tV4 = id(),
                   tImg = id(), tSImg = id(), tPS = id(), tSt = id(), tPSt = id(), tPIn = id();
    emit(OpTypeVoid, {tVoid});
    emit(OpTypeFunction, {tFn, tVoid});
    emit(OpTypeInt, {tInt, 32, 1});
    emit(OpTypeInt, {tUint, 32, 0});
    emit(OpTypeFloat, {tFloat, 32});
    emit(OpTypeVector, {tV2i, tInt, 2});
    emit(OpTypeVector, {tV3u, tUint, 3});
    emit(OpTypeVector, {tV4, tFloat, 4});
    emit(OpTypeImage, {tImg, tFloat, 1 /*2D*/, 0, 0, 0, 1 /*sampled*/, 0 /*Unknown*/});
    emit(OpTypeSampledImage, {tSImg, tImg});
    emit(OpTypePointer, {tPS, 0 /*UniformConstant*/, tSImg});
    emit(OpTypeImage, {tSt, tFloat, 1 /*2D*/, 0, 0, 0, 2 /*storage*/, 2u /*Rgba16f*/});
    emit(OpTypePointer, {tPSt, 0, tSt});
    emit(OpTypePointer, {tPIn, 1 /*Input*/, tV3u});
    emit(OpVariable, {tPS, cvar, 0});
    emit(OpVariable, {tPSt, pvar, 0});
    emit(OpVariable, {tPIn, gid, 1});
    std::map<int, uint32_t> ic;
    auto ci = [&](int v) {
        auto it = ic.find(v);
        if (it != ic.end()) return it->second;
        const uint32_t r = id();
        emit(OpConstant, {tInt, r, (uint32_t)v});
        return ic[v] = r;
    };
    std::map<int, uint32_t> vc;
    auto cv = [&](int dx, int dy) {
        const int k = (dy + 8) * 32 + dx + 8;
        auto it = vc.find(k);
        if (it != vc.end()) return it->second;
        const uint32_t a = ci(dx), b = ci(dy), r = id();
        emit(OpConstantComposite, {tV2i, r, a, b});
        return vc[k] = r;
    };
    const uint32_t i0 = ci(0), v0 = cv(0, 0), v1 = cv(1, 1), v2 = cv(2, 2);
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (dx || dy) cv(dx, dy);
    const uint32_t f0 = id(), f2 = id();
    emit(OpConstant, {tFloat, f0, FloatBits(0.0f)});
    emit(OpConstant, {tFloat, f2, FloatBits(2.0f)});
    emit(OpFunction, {tVoid, main, 0, tFn});
    emit(OpLabel, {id()});
    const uint32_t g = id(), gx = id(), gy = id(), ix = id(), iy = id(), gi = id(), p = id(), si = id(), im = id(), sz = id(), mx = id();
    emit(OpLoad, {tV3u, g, gid});
    emit(OpCompositeExtract, {tUint, gx, g, 0});
    emit(OpCompositeExtract, {tUint, gy, g, 1});
    emit(OpBitcast, {tInt, ix, gx});
    emit(OpBitcast, {tInt, iy, gy});
    emit(OpCompositeConstruct, {tV2i, gi, ix, iy});
    emit(OpISub, {tV2i, p, gi, v2});
    emit(OpLoad, {tSImg, si, cvar});
    emit(OpImage, {tImg, im, si});
    emit(OpImageQuerySizeLod, {tV2i, sz, im, i0});
    emit(OpISub, {tV2i, mx, sz, v1});
    std::map<int, uint32_t> tm;
    auto T = [&](int dx, int dy) {  // the texel at p + (dx, dy), clamped
        const int k = (dy + 8) * 32 + dx + 8;
        auto it = tm.find(k);
        if (it != tm.end()) return it->second;
        const uint32_t q = id(), qc = id(), t = id();
        emit(OpIAdd, {tV2i, q, p, cv(dx, dy)});
        emit(OpExtInst, {tV2i, qc, glsl, GlslSClamp, q, v0, mx});
        emit(OpImageFetch, {tV4, t, im, qc, ImageOpLod, i0});
        return tm[k] = t;
    };
    auto V = [&](int dx, int dy, int ch) {
        const uint32_t r = id();
        emit(OpCompositeExtract, {tFloat, r, T(dx, dy), (uint32_t)ch});
        return r;
    };
    auto F2 = [&](uint32_t op, uint32_t a, uint32_t b) {
        const uint32_t r = id();
        emit(op, {tFloat, r, a, b});
        return r;
    };
    uint32_t sxx = 0, sxy = 0, syy = 0;
    auto acc = [&](uint32_t& sum, uint32_t v) { sum = sum ? F2(OpFAdd, sum, v) : v; };
    for (int ch = 0; ch < 3; ++ch) {
        const uint32_t r = F2(OpFAdd, F2(OpFAdd, V(1, -1, ch), V(1, 1, ch)), F2(OpFMul, V(1, 0, ch), f2));
        const uint32_t l = F2(OpFAdd, F2(OpFAdd, V(-1, -1, ch), V(-1, 1, ch)), F2(OpFMul, V(-1, 0, ch), f2));
        const uint32_t b = F2(OpFAdd, F2(OpFAdd, V(-1, 1, ch), V(1, 1, ch)), F2(OpFMul, V(0, 1, ch), f2));
        const uint32_t t = F2(OpFAdd, F2(OpFAdd, V(-1, -1, ch), V(1, -1, ch)), F2(OpFMul, V(0, -1, ch), f2));
        const uint32_t ggx = F2(OpFSub, r, l), ggy = F2(OpFSub, b, t);
        acc(sxx, F2(OpFMul, ggx, ggx));
        acc(sxy, F2(OpFMul, ggx, ggy));
        acc(syy, F2(OpFMul, ggy, ggy));
    }
    const uint32_t v = id(), pi = id(), en = energy ? F2(OpFAdd, sxx, syy) : f0;
    if (energy) sxx = F2(OpFMul, sxx, en), sxy = F2(OpFMul, sxy, en), syy = F2(OpFMul, syy, en);
    emit(OpCompositeConstruct, {tV4, v, sxx, sxy, syy, en});
    emit(OpLoad, {tSt, pi, pvar});
    emit(OpImageWrite, {pi, gi, v});
    emit(OpReturn, {});
    emit(OpFunctionEnd, {});
    m[3] = next;
    return m;
}

// crease_mask= : the compute shader that fills the mask image (see Rule::ecMask), local size 8x8, branching like the world
// copy's P / A / B (only the branch a pixel takes is worked out). Set 0,
// binding 0: the flag image (sampler2D, the flag pass's output: r step, g / b kink along x / y, a crease texel; texel
// (x + 2, y + 2) holds the flags of depth texel (x, y)); binding 1: the mask image (rgba16f), the
// depth's size rounded up to a multiple of 8. Invocation (gx, gy) is the pixel p = (gx, gy); it reads the flags of the
// 5x5 around p (each read clamped into the flag image) and works out what the world copy's branches P, A, Q / R and B
// work out from them, with the same operations in the same order: a step in the 3x3: (A's weight, A's direction, 1);
// else (with edgeCrease) a crease texel in the 3x3: (B's weight without the colour contrast, B's direction, 2);
// else (0, 0, 0, 0). The constants come from the same Rule fields as the world copy's.
// With tiles (pass_tiles=): the 12x12 flag texels the group reads are packed into group-shared rows of bits (rows 0..11:
// step in bits 0..11, crease in bits 16..27; rows 12..23: a kink that is no crease texel), and the sums over the 5x5
// are bit counts. The flags are 0 or 1 and the sums small whole numbers, so they come out exactly as added one by one.
static inline std::vector<uint32_t> CreaseMaskModule(const Rule& rule, bool tiles = false) {
    std::vector<uint32_t> m = {0x07230203u, 0x00010000u, 0, 0, 0};
    uint32_t next = 1;
    auto id = [&] { return next++; };
    auto emit = [&](uint32_t op, std::initializer_list<uint32_t> a) {
        m.push_back(((uint32_t)(a.size() + 1) << 16) | op);
        m.insert(m.end(), a.begin(), a.end());
    };
    auto emitStr = [&](uint32_t op, std::initializer_list<uint32_t> pre, const char* s, std::initializer_list<uint32_t> post) {
        std::vector<uint32_t> w(pre);
        const size_t n = strlen(s) + 1, at = w.size();
        w.resize(at + (n + 3) / 4, 0);
        memcpy(&w[at], s, n);
        w.insert(w.end(), post.begin(), post.end());
        m.push_back(((uint32_t)(w.size() + 1) << 16) | op);
        m.insert(m.end(), w.begin(), w.end());
    };
    const uint32_t glsl = id(), main = id(), gid = id(), fvar = id(), mvar = id();
    const uint32_t lidv = tiles ? id() : 0;  // pass_tiles: LocalInvocationId
    emit(OpCapability, {1 /*Shader*/});
    emit(OpCapability, {CapImageQuery});
    emitStr(OpExtInstImport, {glsl}, "GLSL.std.450", {});
    emit(OpMemoryModel, {0 /*Logical*/, 1 /*GLSL450*/});
    emitStr(OpEntryPoint, {5 /*GLCompute*/, main}, "main", {gid});
    emit(OpExecutionMode, {main, 17 /*LocalSize*/, 8, 8, 1});
    emit(OpDecorate, {gid, DecBuiltIn, 28 /*GlobalInvocationId*/});
    emit(OpDecorate, {fvar, DecDescriptorSet, 0});
    emit(OpDecorate, {fvar, DecBinding, 0});
    emit(OpDecorate, {mvar, DecDescriptorSet, 0});
    emit(OpDecorate, {mvar, DecBinding, 1});
    if (tiles) emit(OpDecorate, {lidv, DecBuiltIn, 27 /*LocalInvocationId*/});
    const uint32_t tVoid = id(), tFn = id(), tBool = id(), tInt = id(), tUint = id(), tFloat = id(), tV2i = id(), tV3u = id(),
                   tV4 = id(), tImg = id(), tSImg = id(), tPS = id(), tSt = id(), tPSt = id(), tPIn = id();
    emit(OpTypeVoid, {tVoid});
    emit(OpTypeFunction, {tFn, tVoid});
    emit(OpTypeBool, {tBool});
    emit(OpTypeInt, {tInt, 32, 1});
    emit(OpTypeInt, {tUint, 32, 0});
    emit(OpTypeFloat, {tFloat, 32});
    emit(OpTypeVector, {tV2i, tInt, 2});
    emit(OpTypeVector, {tV3u, tUint, 3});
    emit(OpTypeVector, {tV4, tFloat, 4});
    emit(OpTypeImage, {tImg, tFloat, 1 /*2D*/, 0, 0, 0, 1 /*sampled*/, 0 /*Unknown*/});
    emit(OpTypeSampledImage, {tSImg, tImg});
    emit(OpTypePointer, {tPS, 0 /*UniformConstant*/, tSImg});
    emit(OpTypeImage, {tSt, tFloat, 1 /*2D*/, 0, 0, 0, 2 /*storage*/, 2u /*Rgba16f*/});
    emit(OpTypePointer, {tPSt, 0, tSt});
    emit(OpTypePointer, {tPIn, 1 /*Input*/, tV3u});
    emit(OpVariable, {tPS, fvar, 0});
    emit(OpVariable, {tPSt, mvar, 0});
    emit(OpVariable, {tPIn, gid, 1});
    std::map<int, uint32_t> ic;
    auto ci = [&](int v) {
        auto it = ic.find(v);
        if (it != ic.end()) return it->second;
        const uint32_t r = id();
        emit(OpConstant, {tInt, r, (uint32_t)v});
        return ic[v] = r;
    };
    std::map<int, uint32_t> vc;
    auto cv = [&](int dx, int dy) {
        const int k = (dy + 8) * 32 + dx + 8;
        auto it = vc.find(k);
        if (it != vc.end()) return it->second;
        const uint32_t a = ci(dx), b = ci(dy), r = id();
        emit(OpConstantComposite, {tV2i, r, a, b});
        return vc[k] = r;
    };
    std::map<uint32_t, uint32_t> fc;
    auto cf = [&](float f) {
        auto it = fc.find(FloatBits(f));
        if (it != fc.end()) return it->second;
        const uint32_t r = id();
        emit(OpConstant, {tFloat, r, FloatBits(f)});
        return fc[FloatBits(f)] = r;
    };
    const bool crease = rule.edgeCrease;
    const uint32_t i0 = ci(0), v0 = cv(0, 0), v1 = cv(1, 1);
    for (int dy = 0; dy < 5; ++dy)
        for (int dx = 0; dx < 5; ++dx) cv(dx, dy);
    const uint32_t f0 = cf(0.0f), f1 = cf(1.0f), f2 = cf(2.0f), fh = cf(0.5f), fn1 = cf(-1.0f), tiny = cf(1e-9f);
    const uint32_t a1 = f1, a2 = f2;  // the branch marks
    const uint32_t cC0 = cf(rule.edC0 + 1e-7f), cC1 = cf(rule.edC1 > rule.edC0 + 1e-3f ? rule.edC1 : rule.edC0 + 1e-3f);
    const uint32_t cK = cf(rule.edStrength);
    const uint32_t cR0 = cf(rule.ecR0), cR1 = cf(rule.ecR1 > rule.ecR0 + 1e-3f ? rule.ecR1 : rule.ecR0 + 1e-3f);
    const uint32_t cAng = rule.ecAng > 0 ? cf(rule.ecAng) : f0, cKc = cf(rule.ecStrength);
    uint32_t cov[5][5][6] = {};  // the tent-weighted covariance weights; 0: none (the term is left out, as in the world copy)
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx) {
            const float w = (float)((3 - abs(dx)) * (3 - abs(dy)));
            const float v[6] = {w, w * dx, w * dy, w * dx * dx, w * dy * dy, w * dx * dy};
            for (int k = 0; k < 6; ++k) cov[dy + 2][dx + 2][k] = v[k] != 0.0f ? cf(v[k]) : 0;
        }
    std::map<uint32_t, uint32_t> uc;
    auto cu = [&](uint32_t v) {
        auto it = uc.find(v);
        if (it != uc.end()) return it->second;
        const uint32_t r = id();
        emit(OpConstant, {tUint, r, v});
        return uc[v] = r;
    };
    // tiles: each covariance weight as bit masks over the 5x5 (texel (x, y): bit y * 5 + x), one per sign and binary digit
    struct Plane {
        uint32_t mask, digit;
        bool neg;
    };
    std::vector<Plane> planes[6];
    TileIds tl;
    if (tiles) {
        for (int k = 0; k < 6; ++k)
            for (int neg = 0; neg < 2; ++neg)
                for (uint32_t d = 0; d < 4; ++d) {
                    uint32_t mask = 0;
                    for (int dy = -2; dy <= 2; ++dy)
                        for (int dx = -2; dx <= 2; ++dx) {
                            const int w = (3 - abs(dx)) * (3 - abs(dy)), v[6] = {w, w * dx, w * dy, w * dx * dx, w * dy * dy, w * dx * dy};
                            if ((neg ? -v[k] : v[k]) > 0 && (abs(v[k]) >> d & 1)) mask |= 1u << ((dy + 2) * 5 + dx + 2);
                        }
                    if (mask) planes[k].push_back(Plane{cu(mask), cu(d), neg != 0});
                }
        for (uint32_t v : {0u, 1u, 5u, 10u, 12u, 15u, 16u, 20u, 31u, 1u << 12, crease ? 0x000E000Eu : 0xEu, 0xEu, 0x00010000u}) cu(v);
        tl = TileDecl(emit, id, ci, tUint, tPIn, lidv, tUint, 24);
        for (int v : {64, 128, 144}) ci(v);
        cu(0x108);
    }
    emit(OpFunction, {tVoid, main, 0, tFn});
    emit(OpLabel, {id()});
    const uint32_t g = id(), gx = id(), gy = id(), ix = id(), iy = id(), p = id(), si = id(), im = id(), sz = id(), mx = id();
    emit(OpLoad, {tV3u, g, gid});
    emit(OpCompositeExtract, {tUint, gx, g, 0});
    emit(OpCompositeExtract, {tUint, gy, g, 1});
    emit(OpBitcast, {tInt, ix, gx});
    emit(OpBitcast, {tInt, iy, gy});
    emit(OpCompositeConstruct, {tV2i, p, ix, iy});
    emit(OpLoad, {tSImg, si, fvar});
    emit(OpImage, {tImg, im, si});
    emit(OpImageQuerySizeLod, {tV2i, sz, im, i0});
    emit(OpISub, {tV2i, mx, sz, v1});
    auto U2 = [&](uint32_t op, uint32_t a, uint32_t b) {
        const uint32_t r = id();
        emit(op, {tUint, r, a, b});
        return r;
    };
    auto I2 = [&](uint32_t op, uint32_t a, uint32_t b) {
        const uint32_t r = id();
        emit(op, {tInt, r, a, b});
        return r;
    };
    auto when = [&](uint32_t cond, const std::function<void()>& body) {
        const uint32_t lDo = id(), lEnd = id();
        emit(OpSelectionMerge, {lEnd, 0});
        emit(OpBranchConditional, {cond, lDo, lEnd});
        emit(OpLabel, {lDo});
        body();
        emit(OpBranch, {lEnd});
        emit(OpLabel, {lEnd});
    };
    uint32_t lxu = 0, ly = 0;  // tiles: the pixel's place in the group
    if (tiles) {
        // (the tile's origin is the group's first pixel: its flag texel is (x, y) + 2, the tile's (0, 0) for x = y = -2)
        const uint32_t l = id(), lyu = id(), lx = id(), lv = id(), org = id();
        emit(OpLoad, {tV3u, l, lidv});
        emit(OpCompositeExtract, {tUint, lxu = id(), l, 0});
        emit(OpCompositeExtract, {tUint, lyu, l, 1});
        emit(OpBitcast, {tInt, lx, lxu});
        emit(OpBitcast, {tInt, ly = id(), lyu});
        emit(OpCompositeConstruct, {tV2i, lv, lx, ly});
        emit(OpISub, {tV2i, org, p, lv});
        const uint32_t lidx = I2(OpIAdd, I2(OpIMul, ly, ci(8)), lx);
        auto less = [&](uint32_t a, int n) {
            const uint32_t c = id();
            emit(OpSLessThan, {tBool, c, a, ci(n)});
            return c;
        };
        when(less(lidx, 24), [&] {
            const uint32_t ptr = id();
            emit(OpAccessChain, {tl.tPE, ptr, tl.sh, lidx});
            emit(OpStore, {ptr, cu(0)});
        });
        emit(OpControlBarrier, {tl.cU2, tl.cU2, tl.cSem});
        for (int k0 = 0; k0 < 144; k0 += 64) {
            const uint32_t k = k0 ? I2(OpIAdd, lidx, ci(k0)) : lidx;
            auto load = [&] {
                const uint32_t tx = I2(OpSMod, k, ci(12)), ty = I2(OpSDiv, k, ci(12)), tv = id(), pos = id(), pc = id(), t = id(), txu = id();
                emit(OpCompositeConstruct, {tV2i, tv, tx, ty});
                emit(OpIAdd, {tV2i, pos, org, tv});
                emit(OpExtInst, {tV2i, pc, glsl, GlslSClamp, pos, v0, mx});
                emit(OpImageFetch, {tV4, t, im, pc, ImageOpLod, i0});
                emit(OpBitcast, {tUint, txu, tx});
                auto on = [&](uint32_t ch) {
                    const uint32_t v = id(), c = id();
                    emit(OpCompositeExtract, {tFloat, v, t, ch});
                    emit(OpFOrdGreaterThan, {tBool, c, v, fh});
                    return c;
                };
                auto bit = [&](uint32_t c, uint32_t one) {
                    const uint32_t v = id();
                    emit(OpSelect, {tUint, v, c, one, cu(0)});
                    return U2(OpShiftLeftLogical, v, txu);
                };
                auto put = [&](uint32_t row, uint32_t bits) {  // most texels have no flag: nothing to do
                    const uint32_t c = id();
                    emit(OpINotEqual, {tBool, c, bits, cu(0)});
                    when(c, [&] {
                        const uint32_t ptr = id(), old = id();
                        emit(OpAccessChain, {tl.tPE, ptr, tl.sh, row});
                        emit(OpAtomicOr, {tUint, old, ptr, tl.cU2, cu(0), bits});
                    });
                };
                uint32_t bits = bit(on(0), cu(1));
                if (crease) {
                    const uint32_t cr = on(3), kin = id(), ncr = id(), kn = id();
                    bits = U2(OpBitwiseOr, bits, bit(cr, cu(0x00010000u)));
                    put(ty, bits);
                    emit(OpLogicalOr, {tBool, kin, on(1), on(2)});
                    emit(OpLogicalNot, {tBool, ncr, cr});
                    emit(OpLogicalAnd, {tBool, kn, kin, ncr});
                    put(I2(OpIAdd, ty, ci(12)), bit(kn, cu(1)));
                } else
                    put(ty, bits);
            };
            if (k0 + 64 > 144) when(less(k, 144), load);
            else load();
        }
        emit(OpControlBarrier, {tl.cU2, tl.cU2, tl.cSem});
    }
    // tiles: row j (0..4) of the 5x5 in its lowest 5 bits (crease: from bit 16 on), from the rows at `first`
    auto row = [&](int j, int first) {
        const uint32_t ptr = id(), v = id();
        emit(OpAccessChain, {tl.tPE, ptr, tl.sh, I2(OpIAdd, ly, ci(first + j))});
        emit(OpLoad, {tUint, v, ptr});
        return U2(OpShiftRightLogical, v, lxu);
    };
    // tiles: the 5x5's 25 bits from the rows' 5 bits at `from`
    auto field = [&](const uint32_t (&rows)[5], uint32_t from) {
        uint32_t r = 0;
        for (uint32_t j = 0; j < 5; ++j) {
            uint32_t v = from ? U2(OpShiftRightLogical, rows[j], cu(from)) : rows[j];
            v = U2(OpBitwiseAnd, v, cu(31));
            if (j) v = U2(OpShiftLeftLogical, v, cu(j * 5));
            r = r ? U2(OpBitwiseOr, r, v) : v;
        }
        return r;
    };
    // tiles: covariance sum k of the flags in `bits`
    auto moment = [&](uint32_t bits, int k) {
        uint32_t sum[2] = {};
        for (const Plane& pl : planes[k]) {
            const uint32_t n = id();
            emit(OpBitCount, {tUint, n, U2(OpBitwiseAnd, bits, pl.mask)});
            const uint32_t v = U2(OpShiftLeftLogical, n, pl.digit);
            uint32_t& s = sum[pl.neg];
            s = s ? U2(OpIAdd, s, v) : v;
        }
        if (sum[1]) sum[0] = U2(OpISub, sum[0], sum[1]);
        const uint32_t i = id(), r = id();
        emit(OpBitcast, {tInt, i, sum[0]});
        emit(OpConvertSToF, {tFloat, r, i});
        return r;
    };
    // tiles: 1 where the pixel's own flag is set, else 0.5 (one next to it is, where this is used)
    auto weight = [&](uint32_t bits) {
        const uint32_t c = id(), r = id();
        emit(OpINotEqual, {tBool, c, U2(OpBitwiseAnd, bits, cu(1u << 12)), cu(0)});
        emit(OpSelect, {tFloat, r, c, f1, fh});
        return r;
    };
    std::map<int, uint32_t> tm;  // the flag texel of (x, y), |x|, |y| <= 2
    auto T = [&](int x, int y) {
        const int k = (y + 8) * 32 + x + 8;
        auto it = tm.find(k);
        if (it != tm.end()) return it->second;
        const uint32_t q = id(), qc = id(), t = id();
        emit(OpIAdd, {tV2i, q, p, cv(x + 2, y + 2)});
        emit(OpExtInst, {tV2i, qc, glsl, GlslSClamp, q, v0, mx});
        emit(OpImageFetch, {tV4, t, im, qc, ImageOpLod, i0});
        return tm[k] = t;
    };
    std::map<int, uint32_t> fm;
    auto flag = [&](int x, int y, uint32_t ch) {
        const int k = ((y + 8) * 32 + x + 8) * 4 + (int)ch;
        auto it = fm.find(k);
        if (it != fm.end()) return it->second;
        const uint32_t r = id();
        emit(OpCompositeExtract, {tFloat, r, T(x, y), ch});
        return fm[k] = r;
    };
    auto F2 = [&](uint32_t op, uint32_t a, uint32_t b) {
        const uint32_t r = id();
        emit(op, {tFloat, r, a, b});
        return r;
    };
    auto G1 = [&](uint32_t fn, uint32_t a) {
        const uint32_t r = id();
        emit(OpExtInst, {tFloat, r, glsl, fn, a});
        return r;
    };
    auto G2 = [&](uint32_t fn, uint32_t a, uint32_t b) {
        const uint32_t r = id();
        emit(OpExtInst, {tFloat, r, glsl, fn, a, b});
        return r;
    };
    auto G3 = [&](uint32_t fn, uint32_t a, uint32_t b, uint32_t c) {
        const uint32_t r = id();
        emit(OpExtInst, {tFloat, r, glsl, fn, a, b, c});
        return r;
    };
    auto B2 = [&](uint32_t op, uint32_t a, uint32_t b) {
        const uint32_t r = id();
        emit(op, {tBool, r, a, b});
        return r;
    };
    auto Sel = [&](uint32_t c, uint32_t a, uint32_t b) {
        const uint32_t r = id();
        emit(OpSelect, {tFloat, r, c, a, b});
        return r;
    };
    auto St = [&](int x, int y) { return flag(x, y, 0); };
    auto Kin = [&](int ax, int x, int y) { return flag(x, y, 1 + ax); };
    auto Cr = [&](int x, int y) { return flag(x, y, 3); };
    auto max8 = [&](const std::function<uint32_t(int, int)>& f) {
        uint32_t r = 0;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
                if (x || y) r = r ? G2(GlslFMax, r, f(x, y)) : f(x, y);
        return r;
    };
    auto covs = [&](const std::function<uint32_t(int, int)>& f, uint32_t (&sm)[6]) {
        for (int y = 0; y < 5; ++y)
            for (int x = 0; x < 5; ++x)
                for (int k = 0; k < 6; ++k) {
                    if (!cov[y][x][k]) continue;
                    const uint32_t t = F2(OpFMul, f(x - 2, y - 2), cov[y][x][k]);
                    sm[k] = sm[k] ? F2(OpFAdd, sm[k], t) : t;
                }
    };
    struct Axis {
        uint32_t coh, ct, st;
    };
    auto axis = [&](const uint32_t (&sm)[6]) {  // as the world copy's axis()
        const uint32_t inv = F2(OpFDiv, f1, G2(GlslFMax, sm[0], tiny));
        const uint32_t mxv = F2(OpFMul, sm[1], inv), myv = F2(OpFMul, sm[2], inv);
        const uint32_t cxx = F2(OpFSub, F2(OpFMul, sm[3], inv), F2(OpFMul, mxv, mxv));
        const uint32_t cyy = F2(OpFSub, F2(OpFMul, sm[4], inv), F2(OpFMul, myv, myv));
        const uint32_t cxy = F2(OpFSub, F2(OpFMul, sm[5], inv), F2(OpFMul, mxv, myv));
        const uint32_t ddf = F2(OpFSub, cxx, cyy), cxy2 = F2(OpFMul, cxy, f2);
        const uint32_t dsc = G1(GlslSqrt, F2(OpFAdd, F2(OpFMul, ddf, ddf), F2(OpFMul, cxy2, cxy2)));
        Axis a;
        a.coh = F2(OpFDiv, dsc, G2(GlslFMax, F2(OpFAdd, cxx, cyy), tiny));
        const uint32_t dmx = G2(GlslFMax, dsc, tiny);
        const uint32_t cos2 = F2(OpFDiv, ddf, dmx), sin2 = F2(OpFDiv, cxy2, dmx);
        a.ct = G1(GlslSqrt, G2(GlslFMax, F2(OpFMul, F2(OpFAdd, f1, cos2), fh), f0));
        const uint32_t sa = G1(GlslSqrt, G2(GlslFMax, F2(OpFMul, F2(OpFSub, f1, cos2), fh), f0));
        a.st = F2(OpFMul, sa, Sel(B2(OpFOrdLessThan, sin2, f0), fn1, f1));
        return a;
    };
    // P: a step in the 3x3? (and, with creases, a crease texel in the 3x3): the 9 flag texels around p. Then, as in the
    // world copy, only the branch the pixel takes is worked out (A or B, from the 5x5); every other pixel stores zeros.
    // Values made in a branch serve only that branch: the memos are reset to P's before each.
    uint32_t stepNear = 0, kinNear = 0, cnb = 0, rows[5] = {};
    if (tiles) {
        for (int j = 0; j < 5; ++j) rows[j] = row(j, 0);
        const uint32_t near3 = U2(OpBitwiseOr, U2(OpBitwiseOr, rows[1], rows[2]), rows[3]);
        stepNear = B2(OpINotEqual, U2(OpBitwiseAnd, near3, cu(0xE)), cu(0));
        if (crease) kinNear = B2(OpINotEqual, U2(OpBitwiseAnd, near3, cu(0x000E000E)), cu(0));  // (read where no step is)
    } else {
        stepNear = B2(OpFOrdGreaterThanEqual, G2(GlslFMax, St(0, 0), max8(St)), fh);
    }
    if (crease && !tiles) {
        cnb = max8(Cr);
        kinNear = B2(OpFOrdGreaterThan, G2(GlslFMax, Cr(0, 0), cnb), f0);
    }
    const auto tmP = tm;
    const auto fmP = fm;
    const uint32_t lA = id(), lN = id(), lM = id();
    emit(OpSelectionMerge, {lM, 0});
    emit(OpBranchConditional, {stepNear, lA, lN});
    // A: weight 1 on a step, 0.5 next to one, along the steps' major axis
    emit(OpLabel, {lA});
    uint32_t smA[6] = {}, wgt = 0;
    if (tiles) {
        const uint32_t b = field(rows, 0);
        for (int k = 0; k < 6; ++k) smA[k] = moment(b, k);
        wgt = weight(b);
    } else {
        covs(St, smA);
        wgt = G2(GlslFMax, St(0, 0), F2(OpFMul, max8(St), fh));
    }
    const Axis axA = axis(smA);
    const uint32_t mA = F2(OpFMul, F2(OpFMul, G3(GlslSmoothStep, cC0, cC1, axA.coh), wgt), cK);
    emit(OpBranch, {lM});
    // not A: B where a crease texel is in the 3x3, else zeros
    emit(OpLabel, {lN});
    tm = tmP, fm = fmP;
    uint32_t rN = f0, gN = f0, bN = f0, aN = f0, lNend = lN;
    if (crease) {
        const uint32_t lB = id(), lM2 = id();
        emit(OpSelectionMerge, {lM2, 0});
        emit(OpBranchConditional, {kinNear, lB, lM2});
        emit(OpLabel, {lB});
        // B: the crease blur's weight without its colour contrast
        uint32_t cs[6] = {}, rs = 0, cwgt = 0;
        if (tiles) {
            const uint32_t b = field(rows, 16);
            for (int k = 0; k < 6; ++k) cs[k] = moment(b, k);
            cwgt = weight(b);
            uint32_t kin[5];
            for (int j = 0; j < 5; ++j) kin[j] = row(j, 12);
            rs = moment(field(kin, 0), 0);
        } else {
            cwgt = G2(GlslFMax, Cr(0, 0), F2(OpFMul, cnb, fh));
            covs(Cr, cs);
        }
        for (int y = 0; y < 5 && !tiles; ++y)
            for (int x = 0; x < 5; ++x) {
                const uint32_t kk = F2(OpFMul, G2(GlslFMax, Kin(0, x - 2, y - 2), Kin(1, x - 2, y - 2)), F2(OpFSub, f1, Cr(x - 2, y - 2)));
                const uint32_t t = F2(OpFMul, kk, cov[y][x][0]);
                rs = rs ? F2(OpFAdd, rs, t) : t;
            }
        const Axis axB = axis(cs);
        const uint32_t rough = G3(GlslSmoothStep, cR0, cR1, F2(OpFDiv, rs, G2(GlslFMax, F2(OpFAdd, rs, cs[0]), tiny)));
        const uint32_t ang = F2(OpFSub, f1, Sel(B2(OpFOrdGreaterThan, cAng, G2(GlslFMin, G1(GlslFAbs, axB.ct), G1(GlslFAbs, axB.st))), f1, f0));
        uint32_t mB = F2(OpFMul, G3(GlslSmoothStep, cC0, cC1, axB.coh), cwgt);
        mB = F2(OpFMul, mB, F2(OpFSub, f1, rough));
        mB = F2(OpFMul, mB, ang);
        mB = F2(OpFMul, mB, cKc);
        emit(OpBranch, {lM2});
        emit(OpLabel, {lM2});
        auto phi2 = [&](uint32_t vb) {
            const uint32_t r = id();
            emit(OpPhi, {tFloat, r, vb, lB, f0, lN});
            return r;
        };
        rN = phi2(mB), gN = phi2(axB.ct), bN = phi2(axB.st), aN = phi2(a2);
        lNend = lM2;
    }
    emit(OpBranch, {lM});
    emit(OpLabel, {lM});
    auto phi = [&](uint32_t va, uint32_t vn) {
        const uint32_t r = id();
        emit(OpPhi, {tFloat, r, va, lA, vn, lNend});
        return r;
    };
    const uint32_t r = phi(mA, rN), gc = phi(axA.ct, gN), bc = phi(axA.st, bN), ac = phi(a1, aN);
    const uint32_t v = id(), mi = id();
    emit(OpCompositeConstruct, {tV4, v, r, gc, bc, ac});
    emit(OpLoad, {tSt, mi, mvar});
    emit(OpImageWrite, {mi, p, v});
    if (tiles) AddToEntryPoint(m, lidv);
    emit(OpReturn, {});
    emit(OpFunctionEnd, {});
    m[3] = next;
    return m;
}

}  // namespace spvpatch
