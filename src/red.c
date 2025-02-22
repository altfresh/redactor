#include "red.h"
#include <stdio.h>
#include <stdint.h>

struct red
{
    HFONT font_ui;
    HFONT font_mono;
    HWND hwnd;
    char buf[1000];
    int i;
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

    printf("%d\n", string_length(name));

    HFONT Font = CreateFontIndirectA(&logfont);

    return Font;
}

struct red GLB_red;

void red_init(HWND hwnd)
{
    GLB_red.font_ui = make_font("Segoe UI", 24);
    GLB_red.font_mono = make_font("Lucida Console", 18);
}

void red_event(UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_CHAR:
        if (wparam == '\b')
        {
            if (GLB_red.i != 0)
            {
                GLB_red.buf[--GLB_red.i] = 0;
                InvalidateRect(GLB_red.hwnd, NULL, 0);
            }
        }
        else if (wparam == '\r')
        {
            GLB_red.buf[GLB_red.i++] = '\n';
            InvalidateRect(GLB_red.hwnd, NULL, 0);
        }
        else if (wparam < 128)
        {
            GLB_red.buf[GLB_red.i++] = wparam;
            InvalidateRect(GLB_red.hwnd, NULL, 0);
        }
        break;
    }
}

void red_draw(HDC dc)
{
    HBRUSH Brush = CreateSolidBrush(0x00484b4f);
    RECT Rect = {0, 0, 800, 600};
    FillRect(dc, &Rect, Brush);

    Rect = (RECT){2, 2, 800-2, 600-2};
    Brush = CreateSolidBrush(0x002a2c2e);
    FillRect(dc, &Rect, Brush);
    

    Brush = CreateSolidBrush(0x00484b4f);
    Rect = (RECT){0, 46, 800, 48};
    FillRect(dc, &Rect, Brush);
    
    Rect = (RECT){70, 48, 72, 600};
    FillRect(dc, &Rect, Brush);

    SelectObject(dc, GLB_red.font_ui);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, 0x00EEEEEE);
    DrawText(dc, "Redactor", -1, &(RECT){20, 14, 100, 100}, 0);

    int lineno = 0;
    for (int i = 0; 1; i++)
    {
        int end = 0;
        int drawcursor = 0;
        lineno++;
        int start = i;
        char line[1000] = { 0 };
        sprintf(line, "%4d  ", lineno);
        while (GLB_red.buf[i] != '\n' && GLB_red.buf[i] != '\0')
            i++;

        CopyBytes(line+6, GLB_red.buf+start, i-start);
        
        if (GLB_red.buf[i] == '\n')
            i++;
        else {
            end = 1;
            drawcursor = 1;
        }

        SelectObject(dc, GLB_red.font_mono);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, 0x00AAAAAA);
        DrawText(dc, line, -1, &(RECT){20, 70+(lineno-1)*22, 800, 600}, DT_SINGLELINE);

        if (drawcursor)
        {
            RECT r = {20, 70+(lineno-1)*22, 800, 600};
            DrawText(dc, line, -1, &r, DT_CALCRECT);

            Brush = CreateSolidBrush(0x00CCCCCC);
            Rect = (RECT){r.right, r.top, r.right+2, r.bottom};
            FillRect(dc, &Rect, Brush);
        }

        if (end)
            break;
    }
}