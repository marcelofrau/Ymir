#include "quad_defs.hlsli"

// Single-pass lightweight CRT & display filter pixel shader for Xbox / UWP (HLSL SM 6.0).
// Runs directly in the final screen-blit pass with zero extra render targets (~0.05-0.1 ms GPU cost at 1080p).

struct CrtConstants {
    float4 srcRect;          // (u0, v0, du, dv) normalized active Saturn region inside the texture
    float2 sourceRes;        // Native Saturn framebuffer size (e.g. 320x224, 352x224, 704x480)
    float2 outputRes;        // Destination display rect size in pixels
    float scanlineStrength;  // 0..1
    float curvature;         // 0..1
    float maskStrength;      // 0..1
    float maskType;          // 0 = Off, 1 = Aperture Grille, 2 = Slot Mask
    float vignetteStrength;  // 0..1
    float sharpFilter;       // 0 = direct sampler (Nearest/Bilinear), 1 = Sharp Bilinear UV snap
    float brightnessBoost;   // Automatic luminance compensation for scanlines + mask
    float pad0;
};

Texture2D g_texture : register(t0);
SamplerState g_sampler : register(s0);
ConstantBuffer<CrtConstants> g_crt : register(b1);

float4 PSMain(PSInput input) : SV_TARGET {
    // Map texture UV into [0, 1] local coordinates of the active Saturn picture.
    const float2 invSrcSize = 1.0f / max(g_crt.srcRect.zw, float2(1e-5f, 1e-5f));
    float2 localUv = (input.uv - g_crt.srcRect.xy) * invSrcSize;

    // Optional CRT barrel curvature around the center of the active Saturn picture.
    float2 dc = localUv * 2.0f - 1.0f;
    float edgeMask = 1.0f;
    if (g_crt.curvature > 0.001f) {
        const float k = g_crt.curvature * 0.11f;
        const float2 dc2 = dc * dc;
        dc *= 1.0f + k * float2(dc2.y, dc2.x);
        localUv = dc * 0.5f + 0.5f;

        if (localUv.x < 0.0f || localUv.x > 1.0f || localUv.y < 0.0f || localUv.y > 1.0f) {
            return float4(0.0f, 0.0f, 0.0f, 1.0f);
        }

        // Smooth anti-aliased rounded CRT bezel edge.
        const float2 edgeDist = min(localUv, 1.0f - localUv) * g_crt.outputRes;
        const float cornerRadius = lerp(4.0f, 22.0f, g_crt.curvature);
        const float2 q = max(float2(cornerRadius, cornerRadius) - edgeDist, 0.0f);
        const float cornerDist = cornerRadius - length(q);
        edgeMask = smoothstep(0.0f, 2.0f, cornerDist);
    }

    // Optional sharp-bilinear UV snapping (crisp pixels with anti-aliased edges at non-integer scales).
    float2 sampleLocalUv = localUv;
    if (g_crt.sharpFilter > 0.5f) {
        const float2 texel = localUv * g_crt.sourceRes;
        const float2 f = frac(texel);
        const float2 fw = max(fwidth(texel), float2(1e-4f, 1e-4f));
        sampleLocalUv = (floor(texel) + saturate((f - 0.5f) / fw + 0.5f)) / g_crt.sourceRes;
    }

    // Clamp by half a source texel so bilinear never bleeds inactive padding from the 704x512 render target.
    const float2 halfTexel = 0.5f / max(g_crt.sourceRes, float2(1.0f, 1.0f));
    const float2 clampedLocalUv = clamp(sampleLocalUv, halfTexel, 1.0f - halfTexel);
    const float2 texUv = g_crt.srcRect.xy + clampedLocalUv * g_crt.srcRect.zw;

    float3 color = g_texture.Sample(g_sampler, texUv).rgb;

    // Beam-bloom horizontal scanlines locked to Saturn vertical lines.
    // Interlaced high-res modes (>300 lines) use half line density so 1080p displays stay free of moire.
    if (g_crt.scanlineStrength > 0.001f) {
        const float scanLines = g_crt.sourceRes.y > 300.0f ? (g_crt.sourceRes.y * 0.5f) : g_crt.sourceRes.y;
        const float phase = frac(localUv.y * scanLines) - 0.5f;
        const float luma = dot(color, float3(0.299f, 0.587f, 0.114f));
        const float beamWidth = lerp(0.24f, 0.42f, luma);
        const float beam = exp(-(phase * phase) / (2.0f * beamWidth * beamWidth));
        const float darkFloor = 1.0f - g_crt.scanlineStrength * 0.78f;
        const float brightPeak = 1.0f + g_crt.scanlineStrength * 0.14f;
        color *= lerp(darkFloor, brightPeak, beam);
    }

    // Physical-pixel phosphor mask (energy-balanced to preserve neutral white balance).
    if (g_crt.maskStrength > 0.001f && g_crt.maskType > 0.5f) {
        const uint px = (uint)input.position.x;
        const uint py = (uint)input.position.y;
        const uint triad = px % 3u;
        const float m = g_crt.maskStrength * 0.42f;

        float3 mask = float3(1.0f, 1.0f, 1.0f);
        if (triad == 0u) {
            mask = float3(1.0f + m, 1.0f - m * 0.5f, 1.0f - m * 0.5f);
        } else if (triad == 1u) {
            mask = float3(1.0f - m * 0.5f, 1.0f + m, 1.0f - m * 0.5f);
        } else {
            mask = float3(1.0f - m * 0.5f, 1.0f - m * 0.5f, 1.0f + m);
        }

        // Slot mask adds staggered horizontal shadow-mask dividers between phosphor rows.
        if (g_crt.maskType > 1.5f) {
            const uint cellCol = (px / 3u) & 1u;
            const uint slotRow = (py + cellCol * 2u) % 4u;
            if (slotRow == 0u) {
                mask *= 1.0f - g_crt.maskStrength * 0.35f;
            }
        }

        color *= mask;
    }

    // Brightness compensation so CRT scanlines and phosphor mask never leave the TV looking dim.
    color *= g_crt.brightnessBoost;

    // Gentle radial CRT corner vignette.
    if (g_crt.vignetteStrength > 0.001f) {
        const float r2 = dot(dc, dc);
        const float vig = saturate(1.0f - g_crt.vignetteStrength * 0.24f * r2);
        color *= vig;
    }

    color *= edgeMask;
    return float4(saturate(color), 1.0f);
}
