#include "widget.hpp"

struct widget_list widget_list_init()
{
    struct widget_list list = { };
    list.count = 0;
    return list;
}

const char *widget_list_get_id_hovered_live(struct widget_list *list, SDL_FPoint point)
{
    for (int i = (int)list->count - 1; i >= 0; i--)
    {
        struct widget *widget = &list->widgets[i];
        if (SDL_PointInRectFloat(&point, &widget->rect))
        {
            return widget->id;
        }
    }
    return NULL;
}

bool widget_list_handle_event(struct widget_list *list, SDL_Event *event)
{
    if (event->type == SDL_EVENT_MOUSE_MOTION)
    {
        SDL_FPoint point = {event->motion.x, event->motion.y};
        list->id_hovered = widget_list_get_id_hovered_live(list, point);
    }
    else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT)
    {
        list->id_focused = list->id_hovered;
        if (list->ctrl_pressed)
        {
            list->id_ctrl_clicked = list->id_focused;
        }
        list->mouse_pressed = true;
    }
    else if (event->type == SDL_EVENT_MOUSE_WHEEL)
    {
        // find all hovered widgets
        for (int i = 0; i < list->count; i++)
        {
            struct widget *widget = &list->widgets[i];

            SDL_FPoint point = {event->wheel.mouse_x, event->wheel.mouse_y};

            if (SDL_PointInRectFloat(&point, &widget->rect))
            {
                widget->scroll -= event->wheel.y*20.0;
                if (widget->scroll < 0)
                {
                    widget->scroll = 0;
                }
            }
        }
    }
    else if (event->type == SDL_EVENT_KEY_DOWN)
    {
        if (event->key.key == SDLK_LCTRL || event->key.key == SDLK_RCTRL)
        {
            list->ctrl_pressed = true;
        }
    }
    else if (event->type == SDL_EVENT_KEY_UP)
    {
        if (event->key.key == SDLK_LCTRL || event->key.key == SDLK_RCTRL)
        {
            list->ctrl_pressed = false;
        }
    }
        
    return false;
}

char *alloc_id(struct widget_list *list, const char *id)
{
    if (list->id_buffer_len + strlen(id) + 1 > sizeof(list->id_buffer))
    {
        return NULL;
    }

    strcpy(list->id_buffer + list->id_buffer_len, id);
    char *result = list->id_buffer + list->id_buffer_len;
    list->id_buffer_len += strlen(id) + 1;
    return result;
}

void widget_list_draw_debug(struct widget_list *list, TTF_Font *font, struct gfx_state *gfx)
{
    for (int i = 0; i < list->count; i++)
    {
        struct widget *widget = &list->widgets[i];

        SDL_FRect rect = widget->rect;

        uint32_t color = list->id_hovered && strcmp(list->id_hovered, widget->id) == 0 ? 0x00FF00FF : 0xFF0000FF;

        gfx_draw_rect(gfx, rect, color);
        // gfx_draw_text(gfx, font, widget->id, (SDL_FPoint){rect.x, rect.y}, 0xFFFFFFFF);
    }
}

bool widget_is_hovered(struct widget_list *list, const char *id)
{
    return list->id_hovered && strcmp(list->id_hovered, id) == 0;
}

bool widget_is_clicked(struct widget_list *list, const char *id)
{
    return list->mouse_pressed && list->id_focused && strcmp(list->id_focused, id) == 0;
}

void widget_list_begin(struct widget_list *list)
{
    list->count = 0;
    list->id_buffer_len = 0;
}

void widget_list_add(struct widget_list *list, const char *id, SDL_FRect rect)
{
    list->widgets[list->count].id = alloc_id(list, id);
    list->widgets[list->count].rect = rect;
    list->count++;
}

void widget_list_end(struct widget_list *list)
{
    list->mouse_pressed = false;
    list->id_ctrl_clicked = NULL;
}
