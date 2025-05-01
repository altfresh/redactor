#ifndef RED_TABLE_LAYOUT_H
#define RED_TABLE_LAYOUT_H

#include <SDL3/SDL_rect.h>

typedef struct
{
    int columns;
    int rows;
    int *column_widths;
    int *row_heights;
} table_layout_t;

table_layout_t table_layout_new(int columns, int rows);
void table_layout_free(table_layout_t *layout);
SDL_Rect table_layout_get_cell(table_layout_t *layout, int row, int column);

#endif

