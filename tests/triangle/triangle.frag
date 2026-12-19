#version 450
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0, std140) uniform PSBlock { vec4 tint; } psu;
void main()
{
  o_color = v_color * psu.tint;
}
