// FXAA 3.11 Quality (PC path) - Slang port
//
// Derived from "NVIDIA FXAA 3.11 by TIMOTHY LOTTES" (Fxaa3_11.h).
// All platform paths (PS3, 360, console, GLSL/HLSL porting macros, discard)
// were removed; only the high quality PC algorithm remains. The algorithm and
// its constants are unchanged.
//
// Original notice, retained:
//
//   COPYRIGHT (C) 2010, 2011 NVIDIA CORPORATION. ALL RIGHTS RESERVED.
//
//   TO THE MAXIMUM EXTENT PERMITTED BY APPLICABLE LAW, THIS SOFTWARE IS
//   PROVIDED *AS IS* AND NVIDIA AND ITS SUPPLIERS DISCLAIM ALL WARRANTIES,
//   EITHER EXPRESS OR IMPLIED, INCLUDING, BUT NOT LIMITED TO, IMPLIED
//   WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE. IN NO
//   EVENT SHALL NVIDIA OR ITS SUPPLIERS BE LIABLE FOR ANY SPECIAL, INCIDENTAL,
//   INDIRECT, OR CONSEQUENTIAL DAMAGES WHATSOEVER (INCLUDING, WITHOUT
//   LIMITATION, DAMAGES FOR LOSS OF BUSINESS PROFITS, BUSINESS INTERRUPTION,
//   LOSS OF BUSINESS INFORMATION, OR ANY OTHER PECUNIARY LOSS) ARISING OUT OF
//   THE USE OF OR INABILITY TO USE THIS SOFTWARE, EVEN IF NVIDIA HAS BEEN
//   ADVISED OF THE POSSIBILITY OF SUCH DAMAGES.
//
// (NVIDIA's GraphicsSamples repo also ships the full BSD license text for this
// file as license.txt. Keep that alongside this file if you redistribute it.)
//
// ----------------------------------------------------------------------------
// INPUT REQUIREMENTS (from the original integration notes)
// ----------------------------------------------------------------------------
//  * Input must be LDR. Run FXAA after tonemapping, before UI.
//  * The texture must be sampled with a BILINEAR sampler.
//  * Luma must be available in a perceptual space, one of two ways:
//      GreenAsLuma = false: the pass before FXAA writes luma into alpha.
//          If its output is gamma-encoded (e.g. sqrt):  a = dot(rgb, lumaWeights)
//          If its output is linear (e.g. an _SRGB target, where fetches return
//          linear values):                               a = sqrt(dot(rgb, lumaWeights))
//          (see fxaaLumaWeights below)
//      GreenAsLuma = true: green is used as luma and RGB must be non-linear.
//          Pure red/blue content gets no AA. Consider setting
//          edgeThresholdMin to 0 in that case.
//  * The returned alpha is the center luma, as in the original. Overwrite it
//    if your target needs alpha = 1.
// ----------------------------------------------------------------------------

module fxaa;

// ----------------------------------------------------------------------------
// Tuning inputs (these were function arguments in the original)
// ----------------------------------------------------------------------------
public struct FxaaQualityParams
{
    // Amount of sub-pixel aliasing removal.
    //   1.00 upper limit (softer), 0.75 default, 0.50 sharper,
    //   0.25 almost off, 0.00 off
    public float subpix;

    // Minimum local contrast required to apply the algorithm.
    //   0.333 too little (faster), 0.250 low quality, 0.166 default,
    //   0.125 high quality, 0.063 overkill (slower)
    public float edgeThreshold;

    // Trims the algorithm from processing darks.
    //   0.0833 upper limit (default), 0.0625 high quality (faster),
    //   0.0312 visible limit (slower)
    public float edgeThresholdMin;

    public static FxaaQualityParams defaults()
    {
        FxaaQualityParams p;
        p.subpix = 0.75;
        p.edgeThreshold = 0.166;
        p.edgeThresholdMin = 0.0833;
        return p;
    }
}

// Luma weights to use when packing luma into alpha in the pass before FXAA.
public static const float3 fxaaLumaWeights = float3(0.299, 0.587, 0.114);

// ----------------------------------------------------------------------------
// Quality presets
//
//   10 to 15  default medium dither (10 fastest, 15 highest quality)
//   20 to 29  less dither, more expensive (20 fastest, 29 highest quality)
//   39        no dither, very expensive
//   12 = default, 13 = about FXAA 3.9 speed and better, 23 = closest to 3.9
//
// Each row is the list of step sizes (in pixels) for the edge-end search.
// The first value is the initial offset, the rest are the successive strides.
// ----------------------------------------------------------------------------
static const int kFxaaMaxSteps = 12;

static const int kFxaaStepCount[17] =
{
    3, 4, 5, 6, 7, 8,                       // 10..15
    3, 4, 5, 6, 7, 8, 9, 10, 11, 12,        // 20..29
    12,                                     // 39
};

static const float kFxaaSteps[17][12] =
{
    // 10
    { 1.5, 3.0, 12.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 11
    { 1.0, 1.5, 3.0, 12.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 12
    { 1.0, 1.5, 2.0, 4.0, 12.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 13
    { 1.0, 1.5, 2.0, 2.0, 4.0, 12.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 14
    { 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 12.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 15
    { 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 12.0, 0.0, 0.0, 0.0, 0.0 },
    // 20
    { 1.5, 2.0, 8.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 21
    { 1.0, 1.5, 2.0, 8.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 22
    { 1.0, 1.5, 2.0, 2.0, 8.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 23
    { 1.0, 1.5, 2.0, 2.0, 2.0, 8.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 24
    { 1.0, 1.5, 2.0, 2.0, 2.0, 3.0, 8.0, 0.0, 0.0, 0.0, 0.0, 0.0 },
    // 25
    { 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0, 0.0, 0.0, 0.0, 0.0 },
    // 26
    { 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0, 0.0, 0.0, 0.0 },
    // 27
    { 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0, 0.0, 0.0 },
    // 28
    { 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0, 0.0 },
    // 29
    { 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0 },
    // 39
    { 1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0 },
};

// Maps a preset number (10-15, 20-29, 39) to its row in the tables above.
int fxaaPresetIndex(int preset)
{
    if (preset >= 39) return 16;
    if (preset >= 20) return 6 + (preset - 20);
    return preset - 10;
}

// ----------------------------------------------------------------------------
// Luma fetch
// ----------------------------------------------------------------------------
float fxaaLuma<let GreenAsLuma : bool>(float4 rgba)
{
    return GreenAsLuma ? rgba.y : rgba.w;
}

float fxaaFetchLuma<let GreenAsLuma : bool>(Texture2D tex, SamplerState smpl, float2 uv)
{
    return fxaaLuma<GreenAsLuma>(tex.SampleLevel(smpl, uv, 0.0));
}

// Texel-offset fetch. The offset must be a compile-time constant for the
// hardware instruction, so it is passed as generic values instead of an int2.
float fxaaFetchLumaOffset<let GreenAsLuma : bool, let OffsetX : int, let OffsetY : int>(
    Texture2D tex, SamplerState smpl, float2 uv)
{
    return fxaaLuma<GreenAsLuma>(tex.SampleLevel(smpl, uv, 0.0, int2(OffsetX, OffsetY)));
}

// ----------------------------------------------------------------------------
// FXAA 3.11 Quality, PC
//
//   Preset      one of 10-15, 20-29, 39 (see above). Compile-time.
//   GreenAsLuma false = luma in alpha, true = green as luma.
//   UseGather   true = fetch the first 7 lumas with two gather4 instructions
//               (the original FXAA_GATHER4_ALPHA). Needs gather support.
//
//   pos         center of the pixel in UV space (noperspective).
//   rcpFrame    (1/width, 1/height) of the input texture.
// ----------------------------------------------------------------------------
public float4 fxaaPixelShader<let Preset : int, let GreenAsLuma : bool, let UseGather : bool>(
    Texture2D tex,
    SamplerState smpl,
    float2 pos,
    float2 rcpFrame,
    FxaaQualityParams params)
{
    const int presetIndex = fxaaPresetIndex(Preset);
    const int stepCount = kFxaaStepCount[presetIndex];

    float2 posM = pos;

    // --- Center and the 4-neighborhood -------------------------------------
    float4 rgbyM = tex.SampleLevel(smpl, posM, 0.0);
    float lumaM = fxaaLuma<GreenAsLuma>(rgbyM);

    float lumaS = 0.0;
    float lumaE = 0.0;
    float lumaN = 0.0;
    float lumaW = 0.0;
    float lumaNW = 0.0;
    float lumaSE = 0.0;

    if (UseGather)
    {
        // Gather returns (x, y, z, w) = (bottom-left, bottom-right, top-right, top-left)
        // of the 2x2 footprint. At a pixel center that is (S, SE, E, M).
        // The (-1,-1) offset footprint is (W, M, N, NW).
        float4 luma4A = GreenAsLuma ? tex.GatherGreen(smpl, posM)
                                    : tex.GatherAlpha(smpl, posM);
        float4 luma4B = GreenAsLuma ? tex.GatherGreen(smpl, posM, int2(-1, -1))
                                    : tex.GatherAlpha(smpl, posM, int2(-1, -1));
        lumaE  = luma4A.z;
        lumaS  = luma4A.x;
        lumaSE = luma4A.y;
        lumaNW = luma4B.w;
        lumaN  = luma4B.z;
        lumaW  = luma4B.x;
    }
    else
    {
        lumaS = fxaaFetchLumaOffset<GreenAsLuma,  0,  1>(tex, smpl, posM);
        lumaE = fxaaFetchLumaOffset<GreenAsLuma,  1,  0>(tex, smpl, posM);
        lumaN = fxaaFetchLumaOffset<GreenAsLuma,  0, -1>(tex, smpl, posM);
        lumaW = fxaaFetchLumaOffset<GreenAsLuma, -1,  0>(tex, smpl, posM);
    }

    // --- Early exit when local contrast is too low -------------------------
    float maxSM = max(lumaS, lumaM);
    float minSM = min(lumaS, lumaM);
    float maxESM = max(lumaE, maxSM);
    float minESM = min(lumaE, minSM);
    float maxWN = max(lumaN, lumaW);
    float minWN = min(lumaN, lumaW);
    float rangeMax = max(maxWN, maxESM);
    float rangeMin = min(minWN, minESM);
    float rangeMaxScaled = rangeMax * params.edgeThreshold;
    float range = rangeMax - rangeMin;
    float rangeMaxClamped = max(params.edgeThresholdMin, rangeMaxScaled);
    bool earlyExit = range < rangeMaxClamped;

    if (earlyExit)
        return rgbyM;

    // --- Remaining corners --------------------------------------------------
    if (!UseGather)
    {
        lumaNW = fxaaFetchLumaOffset<GreenAsLuma, -1, -1>(tex, smpl, posM);
        lumaSE = fxaaFetchLumaOffset<GreenAsLuma,  1,  1>(tex, smpl, posM);
    }
    float lumaNE = fxaaFetchLumaOffset<GreenAsLuma,  1, -1>(tex, smpl, posM);
    float lumaSW = fxaaFetchLumaOffset<GreenAsLuma, -1,  1>(tex, smpl, posM);

    // --- Edge orientation (horizontal vs vertical span) ---------------------
    float lumaNS = lumaN + lumaS;
    float lumaWE = lumaW + lumaE;
    float subpixRcpRange = 1.0 / range;
    float subpixNSWE = lumaNS + lumaWE;
    float edgeHorz1 = (-2.0 * lumaM) + lumaNS;
    float edgeVert1 = (-2.0 * lumaM) + lumaWE;

    float lumaNESE = lumaNE + lumaSE;
    float lumaNWNE = lumaNW + lumaNE;
    float edgeHorz2 = (-2.0 * lumaE) + lumaNESE;
    float edgeVert2 = (-2.0 * lumaN) + lumaNWNE;

    float lumaNWSW = lumaNW + lumaSW;
    float lumaSWSE = lumaSW + lumaSE;
    float edgeHorz4 = (abs(edgeHorz1) * 2.0) + abs(edgeHorz2);
    float edgeVert4 = (abs(edgeVert1) * 2.0) + abs(edgeVert2);
    float edgeHorz3 = (-2.0 * lumaW) + lumaNWSW;
    float edgeVert3 = (-2.0 * lumaS) + lumaSWSE;
    float edgeHorz = abs(edgeHorz3) + edgeHorz4;
    float edgeVert = abs(edgeVert3) + edgeVert4;

    float subpixNWSWNESE = lumaNWSW + lumaNESE;
    float lengthSign = rcpFrame.x;
    bool horzSpan = edgeHorz >= edgeVert;
    float subpixA = subpixNSWE * 2.0 + subpixNWSWNESE;

    // For a vertical span, "N" and "S" become the west and east neighbors.
    if (!horzSpan) lumaN = lumaW;
    if (!horzSpan) lumaS = lumaE;
    if (horzSpan) lengthSign = rcpFrame.y;
    float subpixB = (subpixA * (1.0 / 12.0)) - lumaM;

    // --- Which side of the pixel has the steeper gradient -------------------
    float gradientN = lumaN - lumaM;
    float gradientS = lumaS - lumaM;
    float lumaNN = lumaN + lumaM;
    float lumaSS = lumaS + lumaM;
    bool pairN = abs(gradientN) >= abs(gradientS);
    float gradient = max(abs(gradientN), abs(gradientS));
    if (pairN) lengthSign = -lengthSign;
    float subpixC = saturate(abs(subpixB) * subpixRcpRange);

    // --- Move to the edge between the two pixels, set up the search ---------
    float2 posB = posM;
    float2 offNP;
    offNP.x = (!horzSpan) ? 0.0 : rcpFrame.x;
    offNP.y = ( horzSpan) ? 0.0 : rcpFrame.y;
    if (!horzSpan) posB.x += lengthSign * 0.5;
    if ( horzSpan) posB.y += lengthSign * 0.5;

    float firstStep = kFxaaSteps[presetIndex][0];
    float2 posN = posB - offNP * firstStep;
    float2 posP = posB + offNP * firstStep;
    float subpixD = ((-2.0) * subpixC) + 3.0;
    float lumaEndN = fxaaFetchLuma<GreenAsLuma>(tex, smpl, posN);
    float subpixE = subpixC * subpixC;
    float lumaEndP = fxaaFetchLuma<GreenAsLuma>(tex, smpl, posP);

    if (!pairN) lumaNN = lumaSS;
    float gradientScaled = gradient * 1.0 / 4.0;
    float lumaMM = lumaM - lumaNN * 0.5;
    float subpixF = subpixD * subpixE;
    bool lumaMLTZero = lumaMM < 0.0;

    lumaEndN -= lumaNN * 0.5;
    lumaEndP -= lumaNN * 0.5;
    bool doneN = abs(lumaEndN) >= gradientScaled;
    bool doneP = abs(lumaEndP) >= gradientScaled;

    // --- Walk along the edge in both directions until its end is found ------
    // Step 1 advances using the first fetch. Steps 2.. fetch first (only on
    // sides that are not done), re-test, then advance. The last step advances
    // without a further fetch, so the end position is extrapolated.
    for (int i = 1; i < stepCount; i++)
    {
        if (i > 1)
        {
            if (doneN && doneP) break;
            if (!doneN) lumaEndN = fxaaFetchLuma<GreenAsLuma>(tex, smpl, posN) - lumaNN * 0.5;
            if (!doneP) lumaEndP = fxaaFetchLuma<GreenAsLuma>(tex, smpl, posP) - lumaNN * 0.5;
            doneN = abs(lumaEndN) >= gradientScaled;
            doneP = abs(lumaEndP) >= gradientScaled;
        }
        float stride = kFxaaSteps[presetIndex][i];
        if (!doneN) posN -= offNP * stride;
        if (!doneP) posP += offNP * stride;
    }

    // --- Distance to each end, decide which end is closer -------------------
    float dstN = posM.x - posN.x;
    float dstP = posP.x - posM.x;
    if (!horzSpan) dstN = posM.y - posN.y;
    if (!horzSpan) dstP = posP.y - posM.y;

    bool goodSpanN = (lumaEndN < 0.0) != lumaMLTZero;
    float spanLength = (dstP + dstN);
    bool goodSpanP = (lumaEndP < 0.0) != lumaMLTZero;
    float spanLengthRcp = 1.0 / spanLength;

    bool directionN = dstN < dstP;
    float dst = min(dstN, dstP);
    bool goodSpan = directionN ? goodSpanN : goodSpanP;
    float subpixG = subpixF * subpixF;
    float pixelOffset = (dst * (-spanLengthRcp)) + 0.5;
    float subpixH = subpixG * params.subpix;

    // --- Final sample, shifted perpendicular to the edge --------------------
    float pixelOffsetGood = goodSpan ? pixelOffset : 0.0;
    float pixelOffsetSubpix = max(pixelOffsetGood, subpixH);
    if (!horzSpan) posM.x += pixelOffsetSubpix * lengthSign;
    if ( horzSpan) posM.y += pixelOffsetSubpix * lengthSign;
    return float4(tex.SampleLevel(smpl, posM, 0.0).xyz, lumaM);
}
