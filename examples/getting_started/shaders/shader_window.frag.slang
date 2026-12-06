/*
 * shader_window.frag.slang — the part you edit.
 *
 * Everything here is ordinary Slang/WGSL-shaped shader code. The frame supplies
 * three things, all through the push block below:
 *
 *   pc.resolution — the render target's device-pixel extent
 *   pc.aspect     — resolution.x / resolution.y, so circles stay round
 *   pc.time       — seconds, advanced once per presented frame
 *   pc.pointer    — pointer position in the shader's [-1,1] square, aspect-correct
 *
 * Rebuild and rerun to see a change: `meson compile -C build`. optics-sc
 * compiles this at build time and fails the build if the push block outgrows
 * the budget, if a field has no unambiguous C layout, or if spirv-val rejects
 * the result.
 *
 * Try, in order of difficulty:
 *   1. change the colour constants in `palette`;
 *   2. replace `wave` with a different field;
 *   3. add a field to Push (and to `shader_window_push` in the .c file — the
 *      reflected offsets in the generated header will tell you exactly where).
 */

struct Push {
    float2 resolution;
    float  aspect;
    float  time;
    float2 pointer;
};

[[vk::push_constant]] Push pc;

struct FragmentInput {
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

/* A cheap, continuous field. The sum of three sines plus a radial term from the
 * pointer reads as "plasma" without a texture. */
float wave(float2 p, float2 centre, float t)
{
    float radial = length(p - centre);
    return sin(p.x * 3.0f + t)
         + sin(p.y * 3.0f + t * 1.3f)
         + sin((p.x + p.y) * 1.7f + t * 0.7f)
         + 2.0f * sin(radial * 6.0f - t * 2.0f);
}

float3 palette(float v)
{
    /* Cosine palette: three phase-shifted cosines give smooth, non-repeating
     * colour. The phases are the only magic numbers; tweak them freely. */
    return 0.5f + 0.5f * cos(float3(0.0f, 2.1f, 4.2f) + v);
}

[shader("fragment")]
float4 main(FragmentInput input) : SV_Target
{
    float2 uv = input.uv;

    /* Centred, aspect-corrected coordinates: the unit square is [-1,1] in y and
     * [-aspect, aspect] in x, so a distance is a real distance. */
    float2 p = (uv - 0.5f) * float2(pc.aspect * 2.0f, 2.0f);

    float v = wave(p, pc.pointer, pc.time);
    float3 colour = palette(v);

    /* Subtle vignette: darken toward the edges without a second pass. */
    float edge = 1.0f - smoothstep(0.55f, 1.25f, length(p));

    return float4(colour * edge, 1.0f);
}
