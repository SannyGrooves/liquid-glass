#version 140

// The visible pass: the last step of the Dual Kawase upsampling with a glass lens in it.
// Lens, rim light and inner shadow come from Liquid Glass for GNOME Shell (shaders/glass.frag),
// Copyright (c) 2026 Ryosuke Watanabe, MIT licence. The sampling comes from KWin's blur effect.

#include "sdf.glsl"

const int PROFILE_STEPS = 32;

uniform sampler2D texUnit;
uniform mat4 colorMatrix;
uniform float offset;
uniform vec2 halfpixel;
uniform float opacity;

uniform vec4 box; // centre and half size, in device pixels
uniform vec4 cornerRadius;
uniform bool clipToBox; // the window has rounded corners that KWin cuts out

uniform float band; // width of the lens in device pixels, 0 for flat glass
uniform float displacement; // the profile's pixels to device pixels
uniform vec2 pixelToUv;
uniform vec2 profile[PROFILE_STEPS + 1]; // slope of the surface, and how far it bends the picture
uniform vec3 lightDir;
uniform float rimWidth;
uniform float rimIntensity;
uniform float shadowIntensity;

in vec2 uv;
in vec2 vertex;

out vec4 fragColor;

vec4 backdrop(vec2 at)
{
    vec4 sum = texture(texUnit, at + vec2(-halfpixel.x * 2.0, 0.0) * offset);
    sum += texture(texUnit, at + vec2(-halfpixel.x, halfpixel.y) * offset) * 2.0;
    sum += texture(texUnit, at + vec2(0.0, halfpixel.y * 2.0) * offset);
    sum += texture(texUnit, at + vec2(halfpixel.x, halfpixel.y) * offset) * 2.0;
    sum += texture(texUnit, at + vec2(halfpixel.x * 2.0, 0.0) * offset);
    sum += texture(texUnit, at + vec2(halfpixel.x, -halfpixel.y) * offset) * 2.0;
    sum += texture(texUnit, at + vec2(0.0, -halfpixel.y * 2.0) * offset);
    sum += texture(texUnit, at + vec2(-halfpixel.x, -halfpixel.y) * offset) * 2.0;
    return sum / 12.0 * colorMatrix;
}

// Straight out of the box at p, which is relative to its centre.
vec2 outward(vec2 p)
{
    float r = p.x > 0.0
        ? (p.y < 0.0 ? cornerRadius.y : cornerRadius.w)
        : (p.y < 0.0 ? cornerRadius.x : cornerRadius.z);
    vec2 q = abs(p) - box.zw + vec2(r);
    vec2 side = vec2(p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0);
    if (min(q.x, q.y) <= 0.0) {
        return q.x > q.y ? vec2(side.x, 0.0) : vec2(0.0, side.y);
    }
    return side * normalize(q);
}

// Shallow gradients band in 8 bits. Half a step of noise hides that.
float dither(vec2 p)
{
    return (fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0;
}

void main(void)
{
    float d = sdfRoundedBox(vertex, box.xy, box.zw, cornerRadius);
    float depth = max(-d, 0.0);
    vec4 color;

    if (depth >= band) {
        color = backdrop(uv);
    } else {
        float at = depth / band * float(PROFILE_STEPS);
        int index = min(int(at), PROFILE_STEPS - 1);
        vec2 lens = mix(profile[index], profile[index + 1], at - float(index));
        vec2 dir = outward(vertex - box.xy);

        color = backdrop(uv - dir * lens.y * displacement * pixelToUv);

        vec3 normal = normalize(vec3(dir * lens.x, 1.0));
        float facing = pow(abs(dot(normal, lightDir)), 1.9);
        // A region is made of whole pixels, so some of it lies outside the round corner.
        float inside = clamp(1.0 - d, 0.0, 1.0);
        float edge = (1.0 - smoothstep(0.0, rimWidth, depth)) * inside;
        float fresnel = 1.0 - normal.z;
        float rim = mix(edge, fresnel * fresnel * fresnel, 0.55) * edge * facing * rimIntensity;
        float shade = (1.0 - smoothstep(0.0, rimWidth * 0.5, depth)) * (1.0 - facing) * shadowIntensity * inside;

        // The highlight takes some of the colour behind it, as light in real glass does.
        vec3 base = color.rgb * (1.0 - shade);
        float peak = max(max(base.r, base.g), max(base.b, 0.001));
        vec3 light = mix(vec3(1.0), base / peak, 0.35) * rim;
        color.rgb = base + light * (1.0 - clamp(base, 0.0, 1.0));
    }

    color.rgb = max(color.rgb + dither(gl_FragCoord.xy), 0.0);
    color *= opacity;
    if (clipToBox) {
        color *= 1.0 - clamp(0.5 + d / fwidth(d), 0.0, 1.0);
    }
    fragColor = color;
}
