#include "grid_render.h"

static gint preview_layout_max_cols(gint width) {
    if (width <= 0) {
        width = 80;
    }
    // Keep at least two columns per cell whenever the terminal has room so
    // cell content (cell_x + 1) does not spill past the viewport edge.
    gint fit_cols = MAX(1, width / 2);
    return MIN(fit_cols, MAX(2, width / 4));
}

static gint preview_layout_cols_for_zoom(gint width, gint zoom) {
    if (width <= 0) {
        width = 80;
    }
    gint max_cols = preview_layout_max_cols(width);
    gint min_cols = MIN(2, max_cols);
    return CLAMP(width / MAX(4, zoom), min_cols, max_cols);
}

PreviewLayout preview_layout_new(gint width, gint height, gint header, gint footer, gint zoom,
                                 gint total_items) {
    if (width <= 0) {
        width = 80;
    }
    gint cols = preview_layout_cols_for_zoom(width, zoom);
    gint cell_width = width / cols;
    // Allow for the border and the roughly 2:1 aspect ratio of terminal cells.
    gint cell_height = MAX(4, cell_width / 2 + 1);
    gint available = MAX(0, height - header - footer);
    if (available > 0 && cell_height > available) {
        cell_height = available;
    }
    gint visible_rows = available > 0 ? available / cell_height : 0;
    PreviewLayout layout = {
        .cols = cols,
        .rows = total_items > 0 ? 1 + (total_items - 1) / cols : 0,
        .cell_width = cell_width,
        .cell_height = cell_height,
        .header_lines = header,
        .visible_rows = visible_rows,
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

gint preview_layout_page_start(const PreviewLayout *layout, gint selected) {
    if (!layout->total_items) {
        return 0;
    }
    gint page_rows = MAX(1, layout->visible_rows);
    gint row = CLAMP(selected, 0, layout->total_items - 1) / layout->cols;
    return row - row % page_rows;
}

static gint index_in_row(const PreviewLayout *layout, gint row, gint col) {
    gint start = row * layout->cols;
    return start + MIN(col, layout->total_items - 1 - start);
}

gint preview_layout_move(const PreviewLayout *layout, gint selected, gint delta_row,
                         gint delta_col) {
    if (!layout->total_items) {
        return -1;
    }
    gint page_rows = MAX(1, layout->visible_rows);
    selected = CLAMP(selected, 0, layout->total_items - 1);
    gint start = preview_layout_page_start(layout, selected);
    gint64 row = (gint64)(selected / layout->cols) + delta_row;
    gint64 col = (gint64)(selected % layout->cols) + delta_col;
    if (col < 0) {
        col = layout->cols - 1;
    } else if (col >= layout->cols) {
        col = 0;
    }
    if (row < 0) {
        row = layout->rows - 1;
    } else if (row >= layout->rows) {
        row = 0;
    } else if (row < start) {
        row = start - 1;
    } else if (row - start >= page_rows) {
        row = start + page_rows;
    }
    return index_in_row(layout, row, col);
}

gint preview_layout_page_move(const PreviewLayout *layout, gint selected, gint direction) {
    if (!layout->total_items) {
        return -1;
    }
    gint page_rows = MAX(1, layout->visible_rows);
    selected = CLAMP(selected, 0, layout->total_items - 1);
    gint start = preview_layout_page_start(layout, selected);
    gint last = preview_layout_page_start(layout, layout->total_items - 1);
    if ((direction < 0 && !start) || (direction >= 0 && start == last)) {
        return selected;
    }
    gint next = start + (direction < 0 ? -page_rows : page_rows);
    // Anchor the selection to the bottom of a short final page on round trips.
    gint end = MIN(page_rows, layout->rows - start) + start;
    gint next_end = MIN(page_rows, layout->rows - next) + next;
    gint from_end = end - selected / layout->cols;
    return index_in_row(layout, MAX(next, next_end - from_end), selected % layout->cols);
}

gboolean preview_change_zoom(gint width, gint max_cols, gint delta, gint *zoom) {
    if (*zoom <= 0) {
        *zoom = MAX(1, width / 4);
    }
    gint effective_max = CLAMP(max_cols, 1, preview_layout_max_cols(width));
    gint min_cols = MIN(2, effective_max);
    gint current = CLAMP(preview_layout_cols_for_zoom(width, *zoom), min_cols, effective_max);
    gint cols = CLAMP((gint64)current - delta, min_cols, effective_max);
    if (cols == current) {
        return FALSE;
    }
    gint next_zoom = MAX(4, width / cols);
    // Avoid integer-division fixed points when zooming in across unrepresentable column counts.
    if (delta > 0 && preview_layout_cols_for_zoom(width, next_zoom) >= current) {
        next_zoom = MAX(*zoom, 4) + 1;
    } else if (delta < 0 && preview_layout_cols_for_zoom(width, next_zoom) <= current) {
        next_zoom = MAX(4, *zoom - 1);
    }
    if (preview_layout_cols_for_zoom(width, next_zoom) == current) {
        return FALSE;
    }
    *zoom = next_zoom;
    return TRUE;
}
