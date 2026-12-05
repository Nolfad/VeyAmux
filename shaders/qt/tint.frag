#version 440
// Colours VeyAmux's white line icons in the theme's icon colour (premultiplied: white * alpha -> tint * alpha).
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf { mat4 qt_Matrix; float qt_Opacity; vec4 tint; };
layout(binding = 1) uniform sampler2D source;
void main() {
    vec4 c = texture(source, qt_TexCoord0);
    fragColor = vec4(tint.rgb * c.a, c.a) * tint.a * qt_Opacity;
}
