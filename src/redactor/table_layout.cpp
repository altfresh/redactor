#include "table_layout.hpp"

table_layout_t table_layout_new(int columns, int rows)
{
    table_layout_t layout = {0};
    layout.columns = columns;
    layout.rows = rows;
    layout.column_widths = (int *)malloc(columns * sizeof(int));
    layout.row_heights = (int *)malloc(rows * sizeof(int));
    return layout;
}

void table_layout_free(table_layout_t *layout)
{
    free(layout->column_widths);
    free(layout->row_heights);
}

SDL_Rect table_layout_get_cell(table_layout_t *layout, int row, int column)
{
    SDL_Rect cell = {0};
    for (int i = 0; i < column; i++)
    {
        cell.x += layout->column_widths[i];
    }
    for (int i = 0; i < row; i++)
    {
        cell.y += layout->row_heights[i];
    }
    cell.w = layout->column_widths[column];
    cell.h = layout->row_heights[row];
    return cell;
}
