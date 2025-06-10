#include "TextEngine/TextLayout.hpp"

void FindSubLines(Vec<SubLine> &sub_lines, Vec<InlineObject> &objects, F32 max_width)
{
    I32 line = 0;
    I32 sub_line_index_start = 0;
    F32 current_x = 0;
    F32 line_height = 0;
    F32 offset_y = 0;

    for (I32 i = 0; i < objects.Count(); i++)
    {
        InlineObject &object = *objects.Get(i);
        bool overflow = current_x + object.size.x > max_width;

        if (overflow)
        {
            if (line_height > 0)
            {
                sub_lines.Append(SubLine{line_height, current_x, offset_y});
                line++;
                sub_line_index_start = i;
                current_x = 0;
                offset_y += line_height;
                line_height = 0;
            }

            line_height = Math::Max(line_height, object.size.y);
            current_x += object.size.x;
            object.sub_line = line;
            object.sub_line_index = i - sub_line_index_start;
        }
        else
        {
            line_height = Math::Max(line_height, object.size.y);
            current_x += object.size.x;
            object.sub_line = line;
            object.sub_line_index = i - sub_line_index_start;
        }
    }

    sub_lines.Append(SubLine{line_height, current_x, offset_y});
}

void PositionObjects(Vec<InlineObject> &objects, Vec<SubLine> &sub_lines)
{
    I32 last_sub_line_index = 0;
    F32 current_x = 0;

    for (I32 i = 0; i < objects.Count(); i++)
    {
        InlineObject &object = *objects.Get(i);
        SubLine &sub_line = *sub_lines.Get(object.sub_line);
        if (object.sub_line != last_sub_line_index)
        {
            current_x = 0;
            last_sub_line_index = object.sub_line;
        }
        object.position.x = current_x;
        object.position.y = sub_line.offset_y + (sub_line.height - object.size.y);
        current_x += object.size.x;
    }
}

Vector2d GetBaseContainerSize(Vec<SubLine> &sub_lines)
{
    F32 width = 0;
    F32 height = 0;

    for (I32 i = 0; i < sub_lines.Count(); i++)
    {
        SubLine &sub_line = *sub_lines.Get(i);
        width = Math::Max(width, sub_line.width);
        height += sub_line.height;
    }

    return {width, height};
}

InlineLayout LineLayout(Vec<InlineObject> &objects, F32 max_width)
{
    InlineLayout result = { };

    Vec<SubLine> sub_lines = Vec<SubLine>::Create();
    FindSubLines(sub_lines, objects, max_width);
    result.size = GetBaseContainerSize(sub_lines);
    PositionObjects(objects, sub_lines);

    result.objects = objects;
    result.sub_lines = sub_lines;
    return result;
}

void InlineLayout::Destroy()
{
    objects.Destroy();
    sub_lines.Destroy();
}

