// GameViewport.cpp — SDL↔Sokol bridge for rendering the 3D game world inside Redactor.
//
// Strategy:
//   1. Create a hidden SDL_Window with an OpenGL context.
//   2. Initialize sokol_gfx (GLCORE backend) on that context.
//   3. Each frame: make GL context current -> render 3D to offscreen FBO ->
//      glReadPixels -> SDL_UpdateTexture on the main-window SDL_Texture.

// Include sokol BEFORE GameViewport.hpp so types are defined
#include "sokol/sokol_gfx.h"
#include "sokol/sokol_log.h"

#include "GameViewport.hpp"

#include "GameEngine/Rendering/3d/pbr.hpp"
#include "GameEngine/Rendering/3d/camera.hpp"
#include "GameEngine/Rendering/resource_spec.hpp"
#include "GameEngine/Scene/dispatcher.hpp"
#include "GameEngine/Scene/render_world.hpp"
#include "GameEngine/SgTricks.hpp"
#include "GameEngine/Resources/resources.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>

// OpenGL headers
#ifdef _WIN32
#include <windows.h>
#endif
#include <GL/gl.h>
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#endif

// ---------------------------------------------------------------------------
// Offscreen FBO helpers
// ---------------------------------------------------------------------------

struct OffscreenFBO
{
    sg_image       color;
    sg_image       depth;
    sg_attachments att;
};

static OffscreenFBO create_offscreen_fbo(int w, int h)
{
    OffscreenFBO fbo = {};

    sg_image_desc color_desc = {};
    color_desc.render_target = true;
    color_desc.width  = w;
    color_desc.height = h;
    color_desc.pixel_format = SG_PIXELFORMAT_RGBA8;
    color_desc.label = "game-viewport-color";
    fbo.color = sg_make_image(&color_desc);

    sg_image_desc depth_desc = {};
    depth_desc.render_target = true;
    depth_desc.width  = w;
    depth_desc.height = h;
    depth_desc.pixel_format = SG_PIXELFORMAT_DEPTH;
    depth_desc.label = "game-viewport-depth";
    fbo.depth = sg_make_image(&depth_desc);

    sg_attachments_desc att_desc = {};
    att_desc.colors[0].image = fbo.color;
    att_desc.depth_stencil.image = fbo.depth;
    att_desc.label = "game-viewport-attachments";
    fbo.att = sg_make_attachments(&att_desc);

    return fbo;
}

static void destroy_offscreen_fbo(OffscreenFBO &fbo)
{
    if (fbo.att.id)   sg_destroy_attachments(fbo.att);
    if (fbo.color.id) sg_destroy_image(fbo.color);
    if (fbo.depth.id) sg_destroy_image(fbo.depth);
    fbo = {};
}

// Helper to convert between uint32_t IDs and sokol handle types
static sg_image       to_sg_image(uint32_t id)       { sg_image h;       h.id = id; return h; }
static sg_attachments to_sg_att(uint32_t id)          { sg_attachments h; h.id = id; return h; }

// ---------------------------------------------------------------------------
// GameViewport implementation
// ---------------------------------------------------------------------------

GameViewport GameViewport::Init(SDL_Renderer *main_renderer, int w, int h)
{
    GameViewport vp = {};
    vp.viewport_w = w;
    vp.viewport_h = h;

    // --- Create a hidden OpenGL window ---
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);

    vp.gl_window = SDL_CreateWindow(
        "GameEngine GL (hidden)", w, h,
        SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);

    if (!vp.gl_window)
    {
        fprintf(stderr, "GameViewport: Failed to create GL window: %s\n", SDL_GetError());
        return vp;
    }

    vp.gl_context = SDL_GL_CreateContext(vp.gl_window);
    if (!vp.gl_context)
    {
        fprintf(stderr, "GameViewport: Failed to create GL context: %s\n", SDL_GetError());
        SDL_DestroyWindow(vp.gl_window);
        vp.gl_window = nullptr;
        return vp;
    }

    SDL_GL_MakeCurrent(vp.gl_window, vp.gl_context);

    // --- Initialize Sokol ---
    sg_desc desc = {};
    desc.logger.func = slog_func;
    sg_setup(&desc);

    // --- Create offscreen FBO ---
    OffscreenFBO fbo = create_offscreen_fbo(w, h);
    vp.color_target_id  = fbo.color.id;
    vp.depth_target_id  = fbo.depth.id;
    vp.offscreen_att_id = fbo.att.id;

    // --- Initialize game engine subsystems ---
    sg_tricks_init();

    vp.renderer = new Renderer();
    *vp.renderer = Renderer::init();

    vp.resources = new ResourceSpec();
    *vp.resources = load_resource_spec(nullptr);

    vp.dispatcher = new Dispatcher();
    *vp.dispatcher = Dispatcher::create();

    // Setup camera
    vp.renderer->camera = Camera::init(45);
    vp.renderer->camera.set_aspect((float)w / (float)h);
    vp.renderer->camera.rotate(0, -45);
    vp.renderer->camera.move(0, vp.cam_zoom * vp.cam_zoom, -(vp.cam_zoom * vp.cam_zoom));

    // --- Pixel readback buffer ---
    vp.pixel_buffer = (uint8_t *)malloc(w * h * 4);
    memset(vp.pixel_buffer, 0, w * h * 4);

    // --- Create SDL_Texture on main renderer for display ---
    vp.display_texture = SDL_CreateTexture(
        main_renderer, SDL_PIXELFORMAT_ABGR8888,
        SDL_TEXTUREACCESS_STREAMING, w, h);
    SDL_SetTextureBlendMode(vp.display_texture, SDL_BLENDMODE_BLEND);

    vp.initialized = true;
    vp.visible = true;

    fprintf(stderr, "GameViewport: Initialized %dx%d\n", w, h);

    return vp;
}

void GameViewport::Resize(SDL_Renderer *main_renderer, int w, int h)
{
    if (w == viewport_w && h == viewport_h)
        return;
    if (w <= 0 || h <= 0)
        return;

    // Make GL context current
    SDL_GL_MakeCurrent(gl_window, gl_context);

    // Destroy old offscreen resources
    OffscreenFBO old_fbo;
    old_fbo.color.id = color_target_id;
    old_fbo.depth.id = depth_target_id;
    old_fbo.att.id   = offscreen_att_id;
    destroy_offscreen_fbo(old_fbo);

    // Create new
    OffscreenFBO fbo = create_offscreen_fbo(w, h);
    color_target_id  = fbo.color.id;
    depth_target_id  = fbo.depth.id;
    offscreen_att_id = fbo.att.id;

    viewport_w = w;
    viewport_h = h;

    // Reallocate pixel buffer
    free(pixel_buffer);
    pixel_buffer = (uint8_t *)malloc(w * h * 4);

    // Recreate SDL texture
    if (display_texture)
        SDL_DestroyTexture(display_texture);
    display_texture = SDL_CreateTexture(
        main_renderer, SDL_PIXELFORMAT_ABGR8888,
        SDL_TEXTUREACCESS_STREAMING, w, h);
    SDL_SetTextureBlendMode(display_texture, SDL_BLENDMODE_BLEND);

    // Update camera aspect
    renderer->camera.set_aspect((float)w / (float)h);
}

void GameViewport::Render()
{
    if (!initialized || !visible)
        return;

    // Make GL context current for Sokol rendering
    SDL_GL_MakeCurrent(gl_window, gl_context);

    // Update camera position from editor camera state
    {
        Camera &cam = renderer->camera;
        cam.position = {cam_pos_x, 0.0f, cam_pos_z};
        cam.yaw   = cam_yaw;
        cam.pitch = cam_pitch;

        // Smooth zoom
        cam_zoom += (cam_zoom_target - cam_zoom) * 0.1f;

        // Reset and reapply zoom offset
        cam.move(0, cam_zoom * cam_zoom, -(cam_zoom * cam_zoom));
    }

    sg_attachments att = to_sg_att(offscreen_att_id);

    // --- Render to default framebuffer (hidden GL window surface) ---
    // We render directly to the hidden window's default FB, then read back.
    sg_pass_action pa = {};
    pa.colors[0].load_action  = SG_LOADACTION_CLEAR;
    pa.colors[0].store_action = SG_STOREACTION_STORE;
    pa.colors[0].clear_value  = {0.2f, 0.2f, 0.7f, 1.0f};

    // Render scene to offscreen FBO
    renderer->begin_pass_offscreen(pa, att);
    render_place(*dispatcher->world.current, *renderer, *resources);

    // Read pixels while the offscreen FBO is still bound by sokol.
    // glReadPixels implicitly synchronizes the GL pipeline.
    glReadPixels(0, 0, viewport_w, viewport_h, GL_RGBA, GL_UNSIGNED_BYTE, pixel_buffer);

    // DEBUG: Check GL errors and pixel values
    {
        static int debug_frame = 0;
        if (debug_frame < 5)
        {
            GLenum err = glGetError();
            fprintf(stderr, "GameViewport [frame %d]: glGetError=%d\n", debug_frame, (int)err);

            // Check FBO status
            GLint current_fbo = 0;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &current_fbo);
            fprintf(stderr, "GameViewport [frame %d]: current FBO=%d\n", debug_frame, current_fbo);

            // Print center pixel
            int cx = viewport_w / 2;
            int cy = viewport_h / 2;
            int idx = (cy * viewport_w + cx) * 4;
            fprintf(stderr, "GameViewport [frame %d]: center pixel RGBA=(%d,%d,%d,%d)\n",
                debug_frame, pixel_buffer[idx], pixel_buffer[idx+1],
                pixel_buffer[idx+2], pixel_buffer[idx+3]);

            // Print corner pixel
            fprintf(stderr, "GameViewport [frame %d]: origin pixel RGBA=(%d,%d,%d,%d)\n",
                debug_frame, pixel_buffer[0], pixel_buffer[1],
                pixel_buffer[2], pixel_buffer[3]);

            debug_frame++;
        }
    }

    renderer->end_pass();
    sg_commit();

    // Flip vertically (OpenGL origin is bottom-left, SDL is top-left)
    {
        int row_bytes = viewport_w * 4;
        uint8_t *temp_row = (uint8_t *)alloca(row_bytes);
        for (int y = 0; y < viewport_h / 2; y++)
        {
            uint8_t *top = pixel_buffer + y * row_bytes;
            uint8_t *bot = pixel_buffer + (viewport_h - 1 - y) * row_bytes;
            memcpy(temp_row, top, row_bytes);
            memcpy(top, bot, row_bytes);
            memcpy(bot, temp_row, row_bytes);
        }
    }

    // --- Upload to SDL_Texture ---
    SDL_UpdateTexture(display_texture, nullptr, pixel_buffer, viewport_w * 4);
}

void GameViewport::Destroy()
{
    if (!initialized)
        return;

    SDL_GL_MakeCurrent(gl_window, gl_context);

    if (renderer)
    {
        renderer->deinit();
        delete renderer;
        renderer = nullptr;
    }
    if (resources)
    {
        resources->deinit();
        delete resources;
        resources = nullptr;
    }
    if (dispatcher)
    {
        dispatcher->destroy();
        delete dispatcher;
        dispatcher = nullptr;
    }

    sg_tricks_deinit();

    OffscreenFBO fbo;
    fbo.color.id = color_target_id;
    fbo.depth.id = depth_target_id;
    fbo.att.id   = offscreen_att_id;
    destroy_offscreen_fbo(fbo);

    sg_shutdown();

    if (display_texture)
    {
        SDL_DestroyTexture(display_texture);
        display_texture = nullptr;
    }

    free(pixel_buffer);
    pixel_buffer = nullptr;

    if (gl_context)
    {
        SDL_GL_DestroyContext(gl_context);
        gl_context = nullptr;
    }
    if (gl_window)
    {
        SDL_DestroyWindow(gl_window);
        gl_window = nullptr;
    }

    initialized = false;
    visible = false;
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

void GameViewport::OnMouseMotion(float dx, float dy, bool middle_btn, bool right_btn)
{
    if (!initialized)
        return;

    if (middle_btn)
    {
        if (right_btn)
        {
            // Rotate camera
            cam_yaw += dx * 0.5f;
        }
        else
        {
            // Pan camera
            float rad = cam_yaw * (3.14159265f / 180.0f);
            float cos_y = cosf(rad);
            float sin_y = sinf(rad);
            float pan_x = -dx * 0.05f;
            float pan_z =  dy * 0.05f;
            cam_pos_x += cos_y * pan_x - sin_y * pan_z;
            cam_pos_z += sin_y * pan_x + cos_y * pan_z;
        }
    }
}

void GameViewport::OnMouseWheel(float delta)
{
    if (!initialized)
        return;

    cam_zoom_target -= delta;
    if (cam_zoom_target < 2.0f) cam_zoom_target = 2.0f;
    if (cam_zoom_target > 8.0f) cam_zoom_target = 8.0f;
}
