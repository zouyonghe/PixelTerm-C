#include "grid_render.h"

void grid_render_cells(const GridRenderContext *context,
                       GridRenderCellFn callback,
                       void *userdata) {
    if (!context || !context->layout || !callback) {
        return;
    }

    const PreviewLayout *layout = context->layout;
    for (gint row = layout->start_row; row < layout->end_row; row++) {
        for (gint col = 0; col < layout->cols; col++) {
            gint idx = row * layout->cols + col;
            GridRenderCell cell = {.index = idx,
                                   .selected = (idx == context->selected_index),
                                   .use_border = (idx == context->selected_index) &&
                                                 layout->cell_width >= 4 &&
                                                 layout->cell_height >= 4};
            if (!preview_layout_cell_origin(layout, idx, &cell.cell_x, &cell.cell_y))
                break;
            cell.content_x = cell.cell_x + 1;
            cell.content_y = cell.cell_y + 1;

            GridRenderResult result = callback(context, &cell, userdata);
            if (result == GRID_RENDER_STOP_ALL) {
                return;
            }
            if (result == GRID_RENDER_STOP_ROW) {
                break;
            }
        }
    }
}
