#ifndef RED_WIDGET_H
#define RED_WIDGET_H

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_rect.h>
#include "gfx.hpp"
#define WIDGETS_MAX 100

struct widget
{
    const char *id;
    float scroll;
    SDL_FRect rect;
};

struct widget_info
{
    bool is_focused;
    bool is_hovered;
};

struct widget_list
{
    char id_buffer[1024];
    size_t id_buffer_len;
    struct widget widgets[WIDGETS_MAX];
    size_t count;

    bool mouse_pressed;
    bool ctrl_pressed;

    const char *id_focused;
    const char *id_hovered;
    const char *id_ctrl_clicked;
};

struct widget_list widget_list_init();
bool widget_list_handle_event(struct widget_list *list, SDL_Event *event);
void widget_list_draw_debug(struct widget_list *list, TTF_Font *font, struct gfx_state *gfx);
const char *widget_list_get_id_hovered_live(struct widget_list *list, SDL_FPoint point);
static inline struct widget_info widget_list_get_info(struct widget_list *list, const char *id)
{
    widget_info info = { };
    info.is_focused = list->id_focused && strcmp(list->id_focused, id) == 0;
    info.is_hovered = list->id_hovered && strcmp(list->id_hovered, id) == 0;
    return info;
}

static inline struct widget *widget_list_get_widget(struct widget_list *list, const char *id)
{
    for (size_t i = 0; i < list->count; i++)
    {
        if (strcmp(list->widgets[i].id, id) == 0)
            return &list->widgets[i];
    }
    return NULL;
}

bool widget_is_hovered(struct widget_list *list, const char *id);
bool widget_is_clicked(struct widget_list *list, const char *id);
void widget_list_begin(struct widget_list *list);
void widget_list_add(struct widget_list *list, const char *id, SDL_FRect rect);
void widget_list_end(struct widget_list *list);

#endif

