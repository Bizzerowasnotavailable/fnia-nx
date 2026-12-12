#version 460

layout (location = 0) in vec2 aPos;
layout (location = 1) in vec2 aTex;
layout (location = 2) in float aAlpha;

layout (location = 0) out vec2 vTex;
layout (location = 1) out float vAlpha;

void main()
{
  vTex = aTex;
  vAlpha = aAlpha;
  gl_Position = vec4(aPos, 0.0, 1.0);
}
