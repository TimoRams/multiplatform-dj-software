#version 440
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 stemEnergy;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float textureWidth;
    float nearest;
    vec4 gains;
    vec4 background;
};
layout(binding = 1) uniform sampler2D source;
// Compose before interpolating horizontally. Filtering display-encoded RGB
// directly halves the light of narrow peaks at half-pixel translations.
// Keep hardware filtering along Y for stem scaling and fractional heights.
vec4 column(float x, float ratio, vec4 bg)
{
    vec4 fullMix = texture(source, vec2(x, uv.y));
    if (ratio >= 1.0)
        return fullMix + bg * (1.0 - fullMix.a);
    float ghostAlpha = fullMix.a * (150.0 / 255.0) * clamp((1.0 - ratio) * 8.0, 0.0, 1.0);
    vec4 ghost = vec4(vec3(92.0, 95.0, 104.0) / 255.0 * ghostAlpha, ghostAlpha);
    vec4 audible = vec4(0.0);
    if (ratio > 0.0001) {
        float y = 0.5 + (uv.y - 0.5) / ratio;
        if (y >= 0.0 && y <= 1.0)
            audible = texture(source, vec2(x, y));
    }
    vec4 waveform = audible + ghost * (1.0 - audible.a);
    return waveform + bg * (1.0 - waveform.a);
}

void main()
{
    float total = dot(stemEnergy, vec4(1.0));
    float ratio = total > 0.000001
        ? clamp(sqrt(dot(stemEnergy, gains * gains) / total), 0.0, 1.0) : 1.0;
    vec4 bg = vec4(background.rgb * background.a, background.a);
    float left;
    float t;
    if (nearest > 0.5) {
        // Each texture column covers whole physical pixels: no interpolation.
        left = floor(uv.x * textureWidth) + 0.5;
        t = 0.0;
    } else {
        float pixel = uv.x * textureWidth - 0.5;
        left = floor(pixel) + 0.5;
        t = fract(pixel);
    }
    vec4 a = column(left / textureWidth, ratio, bg);
    vec4 b = column((left + 1.0) / textureWidth, ratio, bg);
    vec4 result = mix(a, b, t);
    // Gamma 2 approximation avoids pow on low-end GPUs. Preserve ordinary
    // premultiplied filtering for translucent backgrounds.
    if (bg.a == 1.0)
        result.rgb = sqrt(mix(a.rgb * a.rgb, b.rgb * b.rgb, t));
    fragColor = result * qt_Opacity;
}
