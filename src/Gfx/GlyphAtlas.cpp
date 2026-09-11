#include "GlyphAtlas.hpp"
#include "Doctor/Doctor.hpp"
#define STB_RECT_PACK_IMPLEMENTATION
#include "../Ext/stb/stb_rect_pack.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "../Ext/stb/stb_truetype.h"
#include <fstream>
#include <memory>
#include <cstring>

static std::vector<uint8_t> ReadFile(const char* path) {
    std::ifstream file(path, std::ios::ate | std::ios::binary);
    if (!file.is_open()) return {};
    size_t size = (size_t)file.tellg();
    std::vector<uint8_t> buffer(size);
    file.seekg(0);
    file.read((char*)buffer.data(), size);
    file.close();
    return buffer;
}

GlyphAtlas* GlyphAtlas::Create(SDL_GPUDevice *device, SDL_Window *window, const char* ttf_path, float size) {
    std::vector<uint8_t> ttf_data = ReadFile(ttf_path);
    if (ttf_data.empty()) {
        Doctor::Fatal("Could not load font: %s", ttf_path);
        return nullptr;
    }

    stbtt_fontinfo font;
    if (!stbtt_InitFont(&font, ttf_data.data(), stbtt_GetFontOffsetForIndex(ttf_data.data(), 0))) {
        Doctor::Fatal("Could not init font: %s", ttf_path);
        return nullptr;
    }

    const int ATLAS_WIDTH = 1024;
    const int ATLAS_HEIGHT = 1024;
    std::vector<uint8_t> bitmap(ATLAS_WIDTH * ATLAS_HEIGHT, 0);

    stbtt_pack_context spc;
    if (!stbtt_PackBegin(&spc, bitmap.data(), ATLAS_WIDTH, ATLAS_HEIGHT, 0, 1, nullptr)) {
        Doctor::Fatal("Failed to begin stbtt_pack");
        return nullptr;
    }

    stbtt_pack_range range;
    range.font_size = size;
    range.first_unicode_codepoint_in_range = 32;
    range.array_of_unicode_codepoints = nullptr;
    range.num_chars = 96; // Basic ASCII

    std::vector<stbtt_packedchar> chardata(96);
    range.chardata_for_range = chardata.data();

    stbtt_PackSetOversampling(&spc, 2, 2);
    stbtt_PackFontRanges(&spc, ttf_data.data(), 0, &range, 1);
    stbtt_PackEnd(&spc);

    GlyphAtlas* atlas = new GlyphAtlas();
    atlas->font_size = size;

    float scale = stbtt_ScaleForPixelHeight(&font, size);
    int ascent, descent, lineGap;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &lineGap);
    atlas->ascent = ascent * scale;
    atlas->descent = descent * scale;
    atlas->line_gap = lineGap * scale;

    for (int i = 0; i < 96; i++) {
        int codepoint = 32 + i;
        stbtt_packedchar &pc = chardata[i];

        GlyphInfo info;
        info.u0 = pc.x0 / (float)ATLAS_WIDTH;
        info.v0 = pc.y0 / (float)ATLAS_HEIGHT;
        info.u1 = pc.x1 / (float)ATLAS_WIDTH;
        info.v1 = pc.y1 / (float)ATLAS_HEIGHT;
        info.x0 = pc.xoff;
        info.y0 = pc.yoff;
        info.x1 = pc.xoff2;
        info.y1 = pc.yoff2;
        info.advance = pc.xadvance;
        atlas->glyphs[codepoint] = info;
    }

    // Convert 1-channel bitmap to 4-channel RGBA because SDL_GPU might not support R8 natively on all backends, 
    // or it's just easier to use RGBA8.
    std::vector<uint32_t> rgba_bitmap(ATLAS_WIDTH * ATLAS_HEIGHT);
    for (size_t i = 0; i < bitmap.size(); i++) {
        uint8_t a = bitmap[i];
        rgba_bitmap[i] = (a << 24) | 0x00FFFFFF; // White with alpha
    }
    // Set 0,0 to pure white for untextured rectangles
    rgba_bitmap[0] = 0xFFFFFFFF;

    // Create SDL_GPUTexture
    SDL_GPUTextureCreateInfo tex_info = {};
    tex_info.type = SDL_GPU_TEXTURETYPE_2D;
    tex_info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    tex_info.width = ATLAS_WIDTH;
    tex_info.height = ATLAS_HEIGHT;
    tex_info.layer_count_or_depth = 1;
    tex_info.num_levels = 1;
    tex_info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    atlas->texture = SDL_CreateGPUTexture(device, &tex_info);

    if (!atlas->texture) {
        Doctor::Fatal("Failed to create font texture atlas: %s", SDL_GetError());
    }

    // Upload data using Transfer Buffer
    SDL_GPUTransferBufferCreateInfo tb_info = {};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = rgba_bitmap.size() * sizeof(uint32_t);
    SDL_GPUTransferBuffer *transfer_buffer = SDL_CreateGPUTransferBuffer(device, &tb_info);
    
    void *map = SDL_MapGPUTransferBuffer(device, transfer_buffer, false);
    memcpy(map, rgba_bitmap.data(), tb_info.size);
    SDL_UnmapGPUTransferBuffer(device, transfer_buffer);

    SDL_GPUCommandBuffer *cmd_buf = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd_buf);
    
    SDL_GPUTextureTransferInfo dest = {};
    dest.transfer_buffer = transfer_buffer;
    dest.offset = 0;

    SDL_GPUTextureRegion region = {};
    region.texture = atlas->texture;
    region.w = ATLAS_WIDTH;
    region.h = ATLAS_HEIGHT;
    region.d = 1;
    
    SDL_UploadToGPUTexture(copy_pass, &dest, &region, false);
    
    SDL_EndGPUCopyPass(copy_pass);
    SDL_SubmitGPUCommandBuffer(cmd_buf);

    SDL_ReleaseGPUTransferBuffer(device, transfer_buffer);

    // Create Sampler
    SDL_GPUSamplerCreateInfo samp_info = {};
    samp_info.min_filter = SDL_GPU_FILTER_LINEAR;
    samp_info.mag_filter = SDL_GPU_FILTER_LINEAR;
    samp_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    samp_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samp_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samp_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    atlas->sampler = SDL_CreateGPUSampler(device, &samp_info);

    return atlas;
}

void GlyphAtlas::Destroy(SDL_GPUDevice *device) {
    if (sampler) SDL_ReleaseGPUSampler(device, sampler);
    if (texture) SDL_ReleaseGPUTexture(device, texture);
    delete this;
}
