#version 450
layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 out_frag_color;

layout(binding = 0) uniform sampler2D tex_sampler;

void main() {
    // Basic textured quad shader
    // We assume the texture is pre-multiplied alpha or standard
    vec4 tex_color = texture(tex_sampler, in_uv);
    out_frag_color = in_color * tex_color;
}
