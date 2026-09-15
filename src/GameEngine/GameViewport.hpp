#pragma once

#include <SDL3/SDL.h>
#include <cstdint>

// Forward declarations of game engine types (defined in GameEngine sources)
struct Renderer;
struct ResourceSpec;
struct Dispatcher;
struct Camera;

struct GameViewport
{
    // SDL / GL resources
    SDL_Window   *gl_window    = nullptr;  // Hidden, OpenGL-capable
    SDL_GLContext  gl_context   = nullptr;
    SDL_Texture  *display_texture = nullptr;  // On main renderer, updated each frame

    // Sokol offscreen resources (stored as raw IDs to avoid including sokol_gfx.h)
    uint32_t color_target_id  = 0;
    uint32_t depth_target_id  = 0;
    uint32_t offscreen_att_id = 0;

    // Game state (heap-allocated to avoid pulling full headers here)
    Renderer     *renderer     = nullptr;
    ResourceSpec *resources    = nullptr;
    Dispatcher   *dispatcher   = nullptr;

    // Editor camera state (simple, no Input dependency)
    float cam_yaw   = 0.0f;
    float cam_pitch = -45.0f;
    float cam_zoom  = 6.0f;
    float cam_zoom_target = 6.0f;
    float cam_pos_x = 0.0f;
    float cam_pos_z = 0.0f;

    // Pixel readback buffer
    uint8_t *pixel_buffer = nullptr;
    int viewport_w = 0;
    int viewport_h = 0;

    bool initialized = false;
    bool visible = false;

    // Lifecycle
    static GameViewport Init(SDL_Renderer *main_renderer, int w, int h);
    void Resize(SDL_Renderer *main_renderer, int w, int h);
    void Render();   // 3D render -> readback -> SDL_UpdateTexture
    void Destroy();

    // Input (call from RedactorWindow::Event)
    void OnMouseMotion(float dx, float dy, bool middle_btn, bool right_btn);
    void OnMouseWheel(float delta);
};
