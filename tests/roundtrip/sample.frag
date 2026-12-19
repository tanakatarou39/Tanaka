#version 450
// Same declarations as Dolphin's shaders: sampler array in set 1, UBO in set 0.
layout(set = 1, binding = 0) uniform sampler2DArray samp[8];
layout(std140, set = 0, binding = 0) uniform PSBlock { vec4 tint; };
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 ocol0;
void main()
{
  ocol0 = texture(samp[0], vec3(uv, 0.0)) * tint;
}
