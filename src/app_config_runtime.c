#include "app_config_runtime.h"

RendererConfig app_renderer_config_from_app(const PixelTermApp *app, gint max_width, gint max_height) {
    if (!app) {
        g_warning("app_renderer_config_from_app called with NULL app; using safe renderer defaults");
    }

    RendererConfig config = {.max_width = max_width,
                             .max_height = max_height,
                             .preserve_aspect_ratio = TRUE,
                             .profile = app ? app->render_profile : render_profile_default(),
                             .color_space = CHAFA_COLOR_SPACE_RGB,
                             .color_extractor = CHAFA_COLOR_EXTRACTOR_AVERAGE,
                             .optimizations = CHAFA_OPTIMIZATION_REUSE_ATTRIBUTES};
    if (!app) {
        config.profile.protocol = RENDER_PROTOCOL_TEXT;
        config.profile.work_factor = 4;
    }
    return config;
}

void app_config_apply_runtime(PixelTermApp *app, const AppConfig *config) {
    if (!app || !config) {
        return;
    }

    app->preload_enabled = config->preload_enabled;
    app->clear_workaround_enabled = config->clear_workaround_enabled;
    app->render_profile = config->render_profile;
}
