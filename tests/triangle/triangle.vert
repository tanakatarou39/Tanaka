#version 450
// Vulkan-flavoured GLSL, same binding style as Dolphin's Vulkan backend
// (set 0: binding 0 = pixel UBO, binding 1 = vertex UBO).
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 0) out vec4 v_color;
layout(set = 0, binding = 1, std140) uniform VSBlock { vec4 offset_scale; } vsu;
void main()
{
  v_color = a_color;
  gl_Position = vec4(a_pos * vsu.offset_scale.zw + vsu.offset_scale.xy, 0.0, 1.0);
}
