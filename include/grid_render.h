#ifndef GRID_RENDER_H
#define GRID_RENDER_H

#include <glib.h>

typedef struct {
    gint cols;
    gint rows;
    gint cell_width;
    gint cell_height;
    gint header_lines;
    gint visible_rows;
    gint total_items;
    gint available_height;
    gint start_row;
    gint end_row;  // Exclusive
    gint top_y;    // One-based terminal coordinate
} PreviewLayout;

PreviewLayout preview_layout_new(gint width, gint height, gint header, gint footer, gint zoom,
                                 gint total_items);
void preview_layout_scroll_to(PreviewLayout *layout, gint start_row);
gint preview_layout_index_at(const PreviewLayout *layout, gint x, gint y);
gboolean preview_layout_cell_origin(const PreviewLayout *layout, gint index, gint *x, gint *y);
gint preview_layout_page_start(const PreviewLayout *layout, gint selected);
gint preview_layout_move(const PreviewLayout *layout, gint selected, gint delta_row,
                         gint delta_col);
gint preview_layout_page_move(const PreviewLayout *layout, gint selected, gint direction);
gboolean preview_change_zoom(gint width, gint max_cols, gint delta, gint *zoom);

typedef enum {
    GRID_RENDER_CONTINUE = 0,
    GRID_RENDER_STOP_ROW,
    GRID_RENDER_STOP_ALL
} GridRenderResult;

typedef struct {
    const PreviewLayout *layout;
    gint content_width;
    gint content_height;
    gint selected_index;
} GridRenderContext;

typedef struct {
    gint index;
    gint cell_x;
    gint cell_y;
    gint content_x;
    gint content_y;
    gboolean selected;
    gboolean use_border;
} GridRenderCell;

typedef GridRenderResult (*GridRenderCellFn)(const GridRenderContext *context,
                                             const GridRenderCell *cell,
                                             void *userdata);

void grid_render_cells(const GridRenderContext *context,
                       GridRenderCellFn callback,
                       void *userdata);

#endif
