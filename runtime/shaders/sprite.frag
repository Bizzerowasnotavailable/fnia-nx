#version 460

layout (binding = 0) uniform sampler2D uTex;

layout (location = 0) in vec2 vTex;
layout (location = 0) out vec4 oColor;

void main()
{
  // The pack stores RGBA pixels. Transparency is a hard cut: blending on Eden
  // blacks the whole frame, so cut instead. The game art has hard edges.
  vec4 c = texture(uTex, vTex);
  if (c.a < 0.5)
    discard;
  oColor = vec4(c.rgb, 1.0);
}
