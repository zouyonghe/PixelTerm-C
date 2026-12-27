#include "app_book_cache_internal.h"
#include "app_preview_shared_internal.h"

#define BOOK_CACHE_BYTES (32u * 1024 * 1024)
#define BOOK_CACHE_PAGES 96

typedef struct {
    gint page;
    gsize retained;
    BookFrame frame;
} Entry;

struct BookCache {
    BookDocument *doc;
    gboolean grid;
    ImageRenderer *renderer;
    RenderProfile profile;
    gint cols, rows, cell_width, cell_height;
    gdouble aspect;
    GQueue pages;
    gsize bytes;
    GThread *worker;
    gint previous, next, count;
};

static void evict(struct BookCache *cache) {
    Entry *entry = g_queue_pop_tail(&cache->pages);
    cache->bytes -= entry->retained;
    g_bytes_unref(entry->frame.bytes);
    g_free(entry);
}

/* Transfer exclusive document, renderer and queue ownership back to the UI. */
static void finish(struct BookCache *cache) {
    if (cache->worker) {
        g_thread_join(cache->worker);
        cache->worker = NULL;
    }
}

void app_book_cache_free(struct BookCache *cache) {
    if (!cache)
        return;
    finish(cache);
    while (cache->pages.length)
        evict(cache);
    if (cache->renderer)
        renderer_destroy(cache->renderer);
    g_free(cache);
}

static gboolean same_profile(RenderProfile a, RenderProfile b) {
    return a.protocol == b.protocol && a.dither_enabled == b.dither_enabled &&
           a.work_factor == b.work_factor && a.gamma == b.gamma && a.gamma_set == b.gamma_set &&
           a.text_symbol_mode == b.text_symbol_mode && a.color_enhance == b.color_enhance &&
           a.kitty_transfer == b.kitty_transfer;
}

ErrorCode app_book_cache_prepare(PixelTermApp *app, gint cols, gint rows) {
    gboolean grid = app_is_book_preview_mode(app);
    struct BookCache *cache = app->book.cache;
    RendererConfig config = app_renderer_config_from_app(app, cols, rows);
    if (app->help_visible || (!grid && app->info_visible))
        config.profile.protocol = RENDER_PROTOCOL_TEXT;
    gint width, height;
    gdouble aspect;
    get_terminal_cell_metrics(&width, &height, &aspect);
    if (cache)
        finish(cache);
    if (!cache || cache->doc != app->book.doc || cache->grid != grid || cache->cols != cols ||
        cache->rows != rows || cache->cell_width != width || cache->cell_height != height ||
        cache->aspect != aspect || !same_profile(cache->profile, config.profile)) {
        app_book_cache_free(cache);
        app->book.cache = cache = g_new0(struct BookCache, 1);
        cache->doc = app->book.doc;
        cache->previous = -1;
        cache->cols = cols;
        cache->rows = rows;
        cache->cell_width = width;
        cache->cell_height = height;
        cache->aspect = aspect;
        cache->profile = config.profile;
        cache->grid = grid;
        ErrorCode error = ERROR_NONE;
        if (grid) {
            cache->renderer = app_create_grid_renderer(app, cols, rows, &error);
        } else {
            cache->renderer = renderer_create();
            if (cache->renderer)
                error = renderer_initialize(cache->renderer, &config);
        }
        if (!cache->renderer || error != ERROR_NONE) {
            g_clear_pointer(&app->book.cache, app_book_cache_free);
            return error != ERROR_NONE ? error : ERROR_MEMORY_ALLOC;
        }
    }
    return ERROR_NONE;
}

ErrorCode app_book_frame(struct BookCache *cache, gint page, BookFrame *frame) {
    for (GList *link = cache->pages.head; link; link = link->next) {
        Entry *entry = link->data;
        if (entry->page != page)
            continue;
        g_queue_unlink(&cache->pages, link);
        g_queue_push_head_link(&cache->pages, link);
        *frame = entry->frame;
        g_bytes_ref(frame->bytes);
        return ERROR_NONE;
    }
    BookPageImage image = {0};
    ErrorCode error = book_render_page(cache->doc, page, cache->cols, cache->rows, &image);
    if (error != ERROR_NONE)
        return error;
    GString *output = renderer_render_image_data(cache->renderer, image.pixels, image.width,
                                                 image.height, image.stride, image.channels);
    book_page_image_free(&image);
    if (!output)
        return ERROR_INVALID_IMAGE;
    renderer_get_rendered_dimensions(cache->renderer, &frame->width, &frame->height);
    frame->graphics = renderer_is_graphics_mode(cache->renderer);
    gsize size = output->len + 1;
    gsize retained = output->allocated_len;
    frame->bytes = g_bytes_new_take(g_string_free(output, FALSE), size);
    if (retained <= BOOK_CACHE_BYTES) {
        while (cache->pages.length >= BOOK_CACHE_PAGES ||
               cache->bytes + retained > BOOK_CACHE_BYTES)
            evict(cache);
        Entry *entry = g_new(Entry, 1);
        *entry = (Entry){page, retained, *frame};
        g_bytes_ref(frame->bytes);
        g_queue_push_head(&cache->pages, entry);
        cache->bytes += retained;
    }
    return ERROR_NONE;
}

static gpointer prefetch(gpointer data) {
    struct BookCache *cache = data;
    for (gint i = 0; i < cache->count; ++i) {
        BookFrame frame;
        if (app_book_frame(cache, cache->next + i, &frame) == ERROR_NONE)
            g_bytes_unref(frame.bytes);
    }
    return NULL;
}

void app_book_prefetch(BookState *book, gint step) {
    struct BookCache *cache = book->cache;
    gint previous = cache->previous;
    cache->previous = book->page;
    /* A jump gives no reliable direction; the next turn must join any work we start. */
    gint distance = previous < 0 ? step : ABS(book->page - previous);
    if (!distance || distance > step)
        return;
    if (book->page < previous) {
        if (book->page <= 0)
            return;
        cache->next = MAX(0, book->page - distance);
        cache->count = book->page - cache->next;
    } else {
        if (book->page_count - book->page <= step)
            return;
        cache->next = book->page + step;
        cache->count = MIN(distance, book->page_count - cache->next);
    }
    gint missing = cache->count;
    for (GList *link = cache->pages.head; link; link = link->next) {
        Entry *entry = link->data;
        if (entry->page >= cache->next && entry->page < cache->next + cache->count)
            missing--;
    }
    if (!missing)
        return;
    cache->worker = g_thread_try_new("book-next", prefetch, cache, NULL);
}
