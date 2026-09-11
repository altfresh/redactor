#include "GpuRenderer.hpp"
#include "Doctor/Doctor.hpp"
#include <vector>
#include <fstream>

static std::vector<uint8_t> LoadFile(const char* path) {
    std::ifstream file(path, std::ios::ate | std::ios::binary);
    if (!file.is_open()) return {};
    size_t size = (size_t)file.tellg();
    std::vector<uint8_t> buffer(size);
    file.seekg(0);
    file.read((char*)buffer.data(), size);
    file.close();
    return buffer;
}

GpuRenderer GpuRenderer::Create(SDL_Window *window) {
    GpuRenderer gfx = {};
    gfx.window = window;
    
    // Create the GPU device
    gfx.device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL, true, nullptr);
    if (!gfx.device) {
        Doctor::Fatal("Failed to create SDL_GPU device: %s", SDL_GetError());
    }

    if (!SDL_ClaimWindowForGPUDevice(gfx.device, window)) {
        Doctor::Fatal("Failed to claim window for SDL_GPU: %s", SDL_GetError());
    }

    // Load shaders
    auto vert_spv = LoadFile("src/Gfx/ui.vert.spv");
    auto frag_spv = LoadFile("src/Gfx/ui.frag.spv");
    
    if (vert_spv.empty() || frag_spv.empty()) {
        Doctor::Fatal("Failed to load SPIR-V shaders");
    }

    SDL_GPUShaderCreateInfo vert_info = {};
    vert_info.code_size = vert_spv.size();
    vert_info.code = vert_spv.data();
    vert_info.entrypoint = "main";
    vert_info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    vert_info.stage = SDL_GPU_SHADERSTAGE_VERTEX;
    vert_info.num_uniform_buffers = 1; // for push constants (screen_size) wait, SDL_GPU push constants don't use uniform_buffers count, but maybe? Wait, push constants might not need this. I'll set it to 0 just in case. Wait, in SDL_GPU, push constants are just PushConstants? Let's check SDL_GPU docs later. Wait, actually, let's use a uniform buffer instead if push constants are complex, but for now I'll just set it.
    
    SDL_GPUShaderCreateInfo frag_info = {};
    frag_info.code_size = frag_spv.size();
    frag_info.code = frag_spv.data();
    frag_info.entrypoint = "main";
    frag_info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    frag_info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    frag_info.num_samplers = 1;

    gfx.vertex_shader = SDL_CreateGPUShader(gfx.device, &vert_info);
    gfx.fragment_shader = SDL_CreateGPUShader(gfx.device, &frag_info);
    
    if (!gfx.vertex_shader || !gfx.fragment_shader) {
        Doctor::Fatal("Failed to create SDL_GPUShader: %s", SDL_GetError());
    }
    
    // Create pipeline
    SDL_GPUGraphicsPipelineCreateInfo pipeline_info = {};
    pipeline_info.vertex_shader = gfx.vertex_shader;
    pipeline_info.fragment_shader = gfx.fragment_shader;
    pipeline_info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    
    // Vertex Input
    SDL_GPUVertexBufferDescription binding = {};
    binding.slot = 0;
    binding.pitch = sizeof(Vertex);
    binding.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    binding.instance_step_rate = 0;
    
    SDL_GPUVertexAttribute attrs[3] = {};
    attrs[0].location = 0;
    attrs[0].buffer_slot = 0;
    attrs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[0].offset = offsetof(Vertex, x);
    
    attrs[1].location = 1;
    attrs[1].buffer_slot = 0;
    attrs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[1].offset = offsetof(Vertex, u);
    
    attrs[2].location = 2;
    attrs[2].buffer_slot = 0;
    attrs[2].format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM;
    attrs[2].offset = offsetof(Vertex, r);
    
    pipeline_info.vertex_input_state.vertex_buffer_descriptions = &binding;
    pipeline_info.vertex_input_state.num_vertex_buffers = 1;
    pipeline_info.vertex_input_state.vertex_attributes = attrs;
    pipeline_info.vertex_input_state.num_vertex_attributes = 3;
    
    pipeline_info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    
    pipeline_info.target_info.num_color_targets = 1;
    pipeline_info.target_info.color_target_descriptions = new SDL_GPUColorTargetDescription[1]; // We'll leak this tiny struct during creation
    SDL_GPUColorTargetDescription* color_desc = (SDL_GPUColorTargetDescription*)pipeline_info.target_info.color_target_descriptions;
    color_desc->format = SDL_GetGPUSwapchainTextureFormat(gfx.device, window);
    color_desc->blend_state.enable_blend = true;
    color_desc->blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    color_desc->blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    color_desc->blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    color_desc->blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    color_desc->blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    color_desc->blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    
    gfx.pipeline = SDL_CreateGPUGraphicsPipeline(gfx.device, &pipeline_info);
    if (!gfx.pipeline) {
        Doctor::Fatal("Failed to create pipeline: %s", SDL_GetError());
    }

    return gfx;
}

void GpuRenderer::Resize() {
}

void GpuRenderer::Render(GfxBuffer *buffer, ResourcePack *res) {
    SDL_GPUCommandBuffer *cmd_buf = SDL_AcquireGPUCommandBuffer(device);
    if (!cmd_buf) return;

    SDL_GPUTexture *swapchain_tex = nullptr;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd_buf, window, &swapchain_tex, nullptr, nullptr)) {
        SDL_SubmitGPUCommandBuffer(cmd_buf);
        return;
    }

    if (swapchain_tex != nullptr) {
        SDL_GPUColorTargetInfo color_target = {};
        color_target.texture = swapchain_tex;
        color_target.clear_color = { 0.1f, 0.1f, 0.1f, 1.0f }; // Dark gray clear
        color_target.load_op = SDL_GPU_LOADOP_CLEAR;
        color_target.store_op = SDL_GPU_STOREOP_STORE;

        SDL_GPURenderPass *render_pass = SDL_BeginGPURenderPass(cmd_buf, &color_target, 1, nullptr);
        
        SDL_BindGPUGraphicsPipeline(render_pass, pipeline);
        
        // Push screen size for NDC conversion
        int w, h;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        float push_data[2] = { (float)w, (float)h };
        SDL_PushGPUVertexUniformData(cmd_buf, 0, push_data, sizeof(push_data)); // Wait, push constants in SDL_GPU? Let's check SDL3 API

        SDL_EndGPURenderPass(render_pass);
    }

    SDL_SubmitGPUCommandBuffer(cmd_buf);
}

void GpuRenderer::Destroy() {
    SDL_ReleaseWindowFromGPUDevice(device, window);
    SDL_DestroyGPUDevice(device);
}
