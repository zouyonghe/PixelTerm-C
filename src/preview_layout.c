#include "grid_render.h"

PreviewLayout preview_layout_new(gint width, gint height, gint header, gint footer, gint zoom,
                                 gint total_items) {
    if (width <= 0)
        width = 80;
    gint cols = MIN(width, MAX(2, width / MAX(4, zoom)));
    gint cell_width = width / cols;
    // Allow for the border and the roughly 2:1 aspect ratio of terminal cells.
    gint cell_height = MAX(4, cell_width / 2 + 1);
    gint available = MAX(0, height - header - footer);
    PreviewLayout layout = {
        .cols = cols,
        .rows = total_items > 0 ? 1 + (total_items - 1) / cols : 0,
        .cell_width = cell_width,
        .cell_height = cell_height,
        .header_lines = header,
        .visible_rows = MAX(1, available / cell_height),
        .total_items = total_items,
        .available_height = available,
    };
    preview_layout_scroll_to(&layout, 0);
    return layout;
}

void preview_layout_scroll_to(PreviewLayout *layout, gint start_row) {
    layout->start_row = CLAMP(start_row, 0, layout->rows);
    gint drawn = MIN(layout->rows - layout->start_row, layout->visible_rows);
    layout->end_row = layout->start_row + drawn;
    gint padding = MAX(0, layout->available_height - drawn * layout->cell_height);
    layout->top_y = layout->header_lines + 1 + padding / 2;
}

gint preview_layout_index_at(const PreviewLayout *layout, gint x, gint y) {
    if (x < 1 || y < layout->top_y || y > layout->header_lines + layout->available_height)
        return -1;
    gint col = (x - 1) / layout->cell_width;
    gint row = (y - layout->top_y) / layout->cell_height;
    if (col >= layout->cols || row >= layout->end_row - layout->start_row)
        return -1;
    gint first = (layout->start_row + row) * layout->cols;
    return col < layout->total_items - first ? first + col : -1;
}

gboolean preview_layout_cell_origin(const PreviewLayout *layout, gint index, gint *x, gint *y) {
    if (index < 0 || index >= layout->total_items)
        return FALSE;
    gint row = index / layout->cols;
    if (row < layout->start_row || row >= layout->end_row)
        return FALSE;
    *x = (index % layout->cols) * layout->cell_width + 1;
    *y = layout->top_y + (row - layout->start_row) * layout->cell_height;
    return TRUE;
}
