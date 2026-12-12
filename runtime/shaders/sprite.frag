#version 460

layout (binding = 0) uniform sampler2D uTex;

layout (location = 0) in vec2 vTex;
layout (location = 1) in float vAlpha;
layout (location = 0) out vec4 oColor;

void main()
{
  // Straight alpha, the same as GameMaker sprites. The vertex alpha carries
  // draw_set_alpha and image_alpha; the texture alpha carries the art edges.
  vec4 c = texture(uTex, vTex);
  float a = c.a * vAlpha;
  if (a < 0.004)
    discard;
  oColor = vec4(c.rgb, a);
}
