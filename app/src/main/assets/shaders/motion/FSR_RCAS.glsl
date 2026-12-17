// FidelityFX-FSR-RCAS (Robust Contrast-Adaptive Sharpening) for mpv
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

//!PARAM RCAS_SHARPNESS
//!DESC RCAS Sharpness level (0.0: mild to 1.0: high)
//!TYPE float
0.5

//!HOOK MAIN
//!BIND HOOKED
//!DESC FidelityFX-FSR-RCAS (Robust Contrast-Adaptive Sharpening)
//!WIDTH HOOKED.w
//!HEIGHT HOOKED.h
//!WHEN RCAS_SHARPNESS

#define FSR_RCAS_DENOISE 1

vec4 hook() {
    vec2 pos = HOOKED_pos;
    vec2 pt = HOOKED_pt;

    // Sample cross neighborhood: (x, y) and 4 orthogonal neighbors
    vec3 b = HOOKED_tex(pos + vec2(0.0, -pt.y)).rgb;
    vec3 d = HOOKED_tex(pos + vec2(-pt.x, 0.0)).rgb;
    vec3 e = HOOKED_tex(pos).rgb;
    vec3 f = HOOKED_tex(pos + vec2(pt.x, 0.0)).rgb;
    vec3 h = HOOKED_tex(pos + vec2(0.0, pt.y)).rgb;

    // Luma approximation for contrast adaptation (Rec.709 weights)
    float bL = dot(b, vec3(0.2126, 0.7152, 0.0722));
    float dL = dot(d, vec3(0.2126, 0.7152, 0.0722));
    float eL = dot(e, vec3(0.2126, 0.7152, 0.0722));
    float fL = dot(f, vec3(0.2126, 0.7152, 0.0722));
    float hL = dot(h, vec3(0.2126, 0.7152, 0.0722));

    // Min and Max bounds of local neighborhood
    float minL = min(min(bL, dL), min(min(fL, hL), eL));
    float maxL = max(max(bL, dL), max(max(fL, hL), eL));

    // Calculate dynamic contrast-adaptive peak lobe
    float hitMin = minL / (4.0 * max(maxL, 1e-5));
    float hitMax = (1.0 - maxL) / (4.0 * max(1.0 - minL, 1e-5));
    float lobe = max(-0.25, -min(hitMin, hitMax)) * clamp(RCAS_SHARPNESS, 0.0, 1.0);

    // Filtered output: center weight + surround lobe
    vec3 result = (b + d + f + h) * lobe + e;
    result /= (4.0 * lobe + 1.0);

    // Clamp output to prevent ringing/overshoot
    result = clamp(result, 0.0, 1.0);

    return vec4(result, 1.0);
}
