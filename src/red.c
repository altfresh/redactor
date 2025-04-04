#include "red.h"
#include "buffer.h"
#include <stdio.h>
#include <stdint.h>

struct red
{
    HFONT font_ui;
    HFONT font_mono;
    HFONT font_icon;
    HWND hwnd;

    struct buffer_marker marker;
    struct buffer buffer;
};

void CopyBytes(void *dst, const void *src, size_t size)
{
    for (int i = 0; i < size; i++) ((uint8_t*)dst)[i] = ((uint8_t*)src)[i];
}

int string_length(const char *str)
{
    int i = 0;
    while (str[i++]);
    return i;
}

static HFONT make_font(const char *name, int size)
{
    LOGFONTA logfont = { 0 };
    logfont.lfHeight = size;
    logfont.lfWeight = FW_NORMAL;
    logfont.lfCharSet = DEFAULT_CHARSET;
    logfont.lfOutPrecision = OUT_OUTLINE_PRECIS;
    logfont.lfQuality = CLEARTYPE_QUALITY;
    logfont.lfPitchAndFamily = VARIABLE_PITCH;
    CopyBytes(logfont.lfFaceName, name, string_length(name)+1);

    HFONT Font = CreateFontIndirectA(&logfont);

    return Font;
}

struct red GLB_red;

void red_init(HWND hwnd, int argc, char **argv)
{
    GLB_red.font_ui = make_font("Segoe UI", 24);
    GLB_red.font_mono = make_font("Lucida Console", 22);
    GLB_red.font_icon = make_font("Segoe Fluent Icons", 16);
    GLB_red.hwnd = hwnd;
    GLB_red.buffer = buffer_init();

    printf("argc: %d\n", argc);

    if (argc >= 2) {
        char *filename = argv[1];
        FILE *f = fopen(filename, "rb");
        fseek(f, 0, SEEK_END);
        int file_size = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *file_data = malloc(file_size);
        fread(file_data, 1, file_size, f);
        fclose(f);

        GLB_red.buffer = buffer_init();
        buffer_insert(&GLB_red.buffer, GLB_red.marker, file_data);
        free(file_data);
    }
}

void red_add_char(char c)
{
    if (c == '\r')
    {
        char s[2] = { '\n', 0 };
        GLB_red.marker = buffer_insert(&GLB_red.buffer, GLB_red.marker, s);
    }
    if (c == '\t')
    {
        char s[3] = { ' ', ' ', 0 };
        GLB_red.marker = buffer_insert(&GLB_red.buffer, GLB_red.marker, s);
    }
    else if (c >= 32 && c < 128)
    {
        char s[2] = { c, 0 };
        GLB_red.marker = buffer_insert(&GLB_red.buffer, GLB_red.marker, s);
    }
}

void red_keydown(WPARAM vk)
{
    if (vk == VK_BACK)
    {
        struct buffer_range range = { buffer_move_marker(&GLB_red.buffer, GLB_red.marker, -1, 0), GLB_red.marker };
        GLB_red.marker = buffer_remove(&GLB_red.buffer, range);
    }
    else if (vk == VK_UP)
    {
        GLB_red.marker = buffer_move_marker(&GLB_red.buffer, GLB_red.marker, 0, -1);
    }
    else if (vk == VK_DOWN)
    {
        GLB_red.marker = buffer_move_marker(&GLB_red.buffer, GLB_red.marker, 0, 1);
    }
    else if (vk == VK_LEFT)
    {
        GLB_red.marker = buffer_move_marker(&GLB_red.buffer, GLB_red.marker, -1, 0);
    }
    else if (vk == VK_RIGHT)
    {
        GLB_red.marker = buffer_move_marker(&GLB_red.buffer, GLB_red.marker, 1, 0);
    }
}

void red_event(UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_NCHITTEST:
        return HTCAPTION;
    case WM_PAINT:
        {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(GLB_red.hwnd, &paint);
            red_draw(dc);
            EndPaint(GLB_red.hwnd, &paint);
        }
        return 0;
    case WM_KEYDOWN:
        {
            int repeats = lparam&0xFFFF;
            for (int i = 0; i < repeats; i++)
                red_keydown(wparam&0xFF);
            
            InvalidateRect(GLB_red.hwnd, NULL, FALSE);
        }
        break;
    case WM_CHAR:
        {
            int repeats = lparam&0xFFFF;
            for (int i = 0; i < repeats; i++)
                red_add_char(wparam&0xFF);
            
            InvalidateRect(GLB_red.hwnd, NULL, FALSE);
        }
        break;
    }
}

void red_draw(HDC dc)
{
    RECT WindowRect = {0, 0, 800, 600};
    GetWindowRect(GLB_red.hwnd, &WindowRect);

    int width = WindowRect.right-WindowRect.left;
    int height = WindowRect.bottom-WindowRect.top;

    HBRUSH Brush = CreateSolidBrush(0x00484b4f);
    RECT Rect = {0, 0, width, height};
    FillRect(dc, &Rect, Brush);

    Rect = (RECT){2, 2, width-2, height-2};
    Brush = CreateSolidBrush(0x002a2c2e);
    FillRect(dc, &Rect, Brush);

    Brush = CreateSolidBrush(0x00484b4f);
    Rect = (RECT){0, 46, width, 48};
    FillRect(dc, &Rect, Brush);
    
    Rect = (RECT){70, 48, 72, height};
    FillRect(dc, &Rect, Brush);

    SelectObject(dc, GLB_red.font_ui);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, 0x00EEEEEE);
    DrawText(dc, "Text Editor", -1, &(RECT){20, 13, 100, 100}, 0);

    SelectObject(dc, GLB_red.font_icon);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, 0x00EEEEEE);
 
    DrawTextW(dc, L"\ue8bb", -1, &(RECT){width-32, 16, width-16, 32}, 0);
    DrawTextW(dc, L"\ue922", -1, &(RECT){width-75, 16, width-75+16, 32}, 0);
    DrawTextW(dc, L"\ue921", -1, &(RECT){width-120, 16, width-120+16, 32}, 0); 

    SelectObject(dc, GLB_red.font_mono);

    for (int line_no = 0; line_no < GLB_red.buffer.line_count; line_no++)
    {
        SetTextColor(dc, 0x00FFAAAA);

        char number[10];
        sprintf(number, "%d", line_no+1);

        DrawText(dc, number, -1, &(RECT){10, 90+(line_no-1)*30, width, height}, DT_SINGLELINE);
    }

    for (int line_no = 0; line_no < GLB_red.buffer.line_count; line_no++)
    {
        char *line = GLB_red.buffer.lines[line_no].data;

        SetTextColor(dc, 0x00DDDDDD);

        DrawText(dc, line, -1, &(RECT){82, 90+(line_no-1)*30, width, height}, DT_SINGLELINE);
    }

    RECT r = {82, 90+(GLB_red.marker.line-1)*30, width, height};

    struct buffer_range pretext = buffer_marker_pretext_range(&GLB_red.buffer, GLB_red.marker);
    char *pretext_str = buffer_get_range(&GLB_red.buffer, pretext);
    if (pretext_str[0] != 0) {
        DrawText(dc, pretext_str, -1, &r, DT_CALCRECT);
    } else {
        r.right = r.left;
        r.bottom = r.top+25;
    }
    free(pretext_str);

    Brush = CreateSolidBrush(0x00FFFFAA);
    Rect = (RECT){r.right, r.top, r.right+2, r.bottom};
    FillRect(dc, &Rect, Brush);
}