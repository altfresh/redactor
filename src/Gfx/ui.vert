#version 450
layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color;

// Use binding 0 for the uniform buffer pushed via SDL_PushGPUVertexUniformData
layout(binding = 0) uniform UniformBlock {
    vec2 screen_size;
} pc;

void main() {
    out_uv = in_uv;
    out_color = in_color;
    
    // Convert from pixel space (0..w, 0..h) to Vulkan NDC space (-1..1)
    vec2 ndc = (in_pos / pc.screen_size) * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, ndc.y, 0.0, 1.0);
}
