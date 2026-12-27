#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/ioctl.h>

#include "process_env.h"

// Supported file format extensions
const char* const SUPPORTED_EXTENSIONS[] = {
    ".jpg", ".jpeg", ".png", ".apng", ".gif", ".webp", ".bmp", ".tiff", ".tif", NULL
};

const char* const SUPPORTED_VIDEO_EXTENSIONS[] = {
    ".mp4", ".mkv", ".avi", ".mov", ".webm", ".mpeg", ".mpg", ".m4v", NULL
};

const char* const SUPPORTED_BOOK_EXTENSIONS[] = {
    ".pdf", ".epub", ".cbz", NULL
};

typedef enum {
    IMAGE_MAGIC_UNKNOWN = 0,
    IMAGE_MAGIC_JPEG,
    IMAGE_MAGIC_PNG,
    IMAGE_MAGIC_GIF,
    IMAGE_MAGIC_WEBP,
    IMAGE_MAGIC_BMP,
    IMAGE_MAGIC_TIFF
} ImageMagicType;

static guint32 read_be32(const unsigned char *buf) {
    return ((guint32)buf[0] << 24) |
           ((guint32)buf[1] << 16) |
           ((guint32)buf[2] << 8) |
           (guint32)buf[3];
}

static guint32 read_le32(const unsigned char *buf) {
    return (guint32)buf[0] |
           ((guint32)buf[1] << 8) |
           ((guint32)buf[2] << 16) |
           ((guint32)buf[3] << 24);
}

static guint16 read_be16(const unsigned char *buf) {
    return (guint16)(((guint16)buf[0] << 8) | (guint16)buf[1]);
}

static guint16 read_le16(const unsigned char *buf) {
    return (guint16)((guint16)buf[0] | ((guint16)buf[1] << 8));
}

enum { MEDIA_HEADER_SIZE = 16 };

static size_t read_media_header(const char *filepath, unsigned char header[MEDIA_HEADER_SIZE]) {
    if (!filepath) return 0;
    // Avoid stdio read-ahead for a single signature probe per file.
    int fd = open(filepath, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    size_t bytes_read = 0;
    while (bytes_read < MEDIA_HEADER_SIZE) {
        ssize_t n = read(fd, header + bytes_read, MEDIA_HEADER_SIZE - bytes_read);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        bytes_read += n;
    }
    close(fd);
    return bytes_read;
}

static ImageMagicType image_magic_from_header(const unsigned char *header, size_t bytes_read) {
    if (bytes_read < 4) {
        return IMAGE_MAGIC_UNKNOWN;
    }

    // JPEG (FF D8 FF)
    if (header[0] == 0xFF && header[1] == 0xD8 && header[2] == 0xFF) {
        return IMAGE_MAGIC_JPEG;
    }

    // PNG (89 50 4E 47)
    if (bytes_read >= 8 &&
        header[0] == 0x89 && header[1] == 0x50 &&
        header[2] == 0x4E && header[3] == 0x47) {
        return IMAGE_MAGIC_PNG;
    }

    // GIF (GIF87a or GIF89a)
    if (bytes_read >= 6 &&
        header[0] == 'G' && header[1] == 'I' && header[2] == 'F' &&
        header[3] == '8' && (header[4] == '7' || header[4] == '9') &&
        header[5] == 'a') {
        return IMAGE_MAGIC_GIF;
    }

    // WebP (RIFF....WEBP)
    if (bytes_read >= 12 &&
        header[0] == 'R' && header[1] == 'I' &&
        header[2] == 'F' && header[3] == 'F' &&
        header[8] == 'W' && header[9] == 'E' &&
        header[10] == 'B' && header[11] == 'P') {
        return IMAGE_MAGIC_WEBP;
    }

    // BMP (BM)
    if (header[0] == 'B' && header[1] == 'M') {
        return IMAGE_MAGIC_BMP;
    }

    // TIFF (II*\0 or MM\0*)
    if (bytes_read >= 4 && (
        (header[0] == 'I' && header[1] == 'I' && header[2] == '*' && header[3] == '\0') ||
        (header[0] == 'M' && header[1] == 'M' && header[2] == '\0' && header[3] == '*')
    )) {
        return IMAGE_MAGIC_TIFF;
    }

    return IMAGE_MAGIC_UNKNOWN;
}

static ImageMagicType get_image_magic_type(const char *filepath) {
    unsigned char header[MEDIA_HEADER_SIZE];
    size_t bytes_read = read_media_header(filepath, header);
    return image_magic_from_header(header, bytes_read);
}

static gboolean png_has_animation(const char *filepath) {
    static const unsigned char png_sig[8] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A
    };
    FILE *file = fopen(filepath, "rb");
    if (!file) {
        return FALSE;
    }

    unsigned char sig[8];
    if (fread(sig, 1, sizeof(sig), file) != sizeof(sig)) {
        fclose(file);
        return FALSE;
    }
    if (memcmp(sig, png_sig, sizeof(png_sig)) != 0) {
        fclose(file);
        return FALSE;
    }

    while (TRUE) {
        unsigned char len_buf[4];
        unsigned char type_buf[4];
        if (fread(len_buf, 1, sizeof(len_buf), file) != sizeof(len_buf)) {
            break;
        }
        if (fread(type_buf, 1, sizeof(type_buf), file) != sizeof(type_buf)) {
            break;
        }

        guint32 len = read_be32(len_buf);
        if (memcmp(type_buf, "acTL", 4) == 0) {
            fclose(file);
            return TRUE;
        }
        if (memcmp(type_buf, "IDAT", 4) == 0) {
            fclose(file);
            return FALSE;
        }

        if (len > (guint32)(LONG_MAX - 4)) {
            break;
        }
        if (fseek(file, (long)len + 4, SEEK_CUR) != 0) {
            break;
        }
    }

    fclose(file);
    return FALSE;
}

static gboolean webp_has_animation(const char *filepath) {
    FILE *file = fopen(filepath, "rb");
    if (!file) {
        return FALSE;
    }

    unsigned char header[12];
    if (fread(header, 1, sizeof(header), file) != sizeof(header)) {
        fclose(file);
        return FALSE;
    }
    if (memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "WEBP", 4) != 0) {
        fclose(file);
        return FALSE;
    }

    while (TRUE) {
        unsigned char chunk_hdr[8];
        if (fread(chunk_hdr, 1, sizeof(chunk_hdr), file) != sizeof(chunk_hdr)) {
            break;
        }

        if (memcmp(chunk_hdr, "ANIM", 4) == 0) {
            fclose(file);
            return TRUE;
        }

        guint32 chunk_size = read_le32(chunk_hdr + 4);
        guint64 skip = (guint64)chunk_size + (guint64)(chunk_size & 1U);
        if (skip > (guint64)LONG_MAX) {
            break;
        }
        if (fseek(file, (long)skip, SEEK_CUR) != 0) {
            break;
        }
    }

    fclose(file);
    return FALSE;
}

static gboolean tiff_has_multiple_pages(const char *filepath) {
    FILE *file = fopen(filepath, "rb");
    if (!file) {
        return FALSE;
    }

    unsigned char header[8];
    if (fread(header, 1, sizeof(header), file) != sizeof(header)) {
        fclose(file);
        return FALSE;
    }

    gboolean little_endian = FALSE;
    if (header[0] == 'I' && header[1] == 'I') {
        little_endian = TRUE;
    } else if (header[0] == 'M' && header[1] == 'M') {
        little_endian = FALSE;
    } else {
        fclose(file);
        return FALSE;
    }

    guint16 magic = little_endian ? read_le16(header + 2) : read_be16(header + 2);
    if (magic != 42) {
        fclose(file);
        return FALSE;
    }

    guint32 ifd_offset = little_endian ? read_le32(header + 4) : read_be32(header + 4);
    if (ifd_offset == 0 || ifd_offset > (guint32)LONG_MAX) {
        fclose(file);
        return FALSE;
    }
    if (fseek(file, (long)ifd_offset, SEEK_SET) != 0) {
        fclose(file);
        return FALSE;
    }

    unsigned char count_buf[2];
    if (fread(count_buf, 1, sizeof(count_buf), file) != sizeof(count_buf)) {
        fclose(file);
        return FALSE;
    }
    guint16 count = little_endian ? read_le16(count_buf) : read_be16(count_buf);
    guint64 next_offset_pos = (guint64)ifd_offset + 2U + (guint64)count * 12U;
    if (next_offset_pos > (guint64)LONG_MAX - 4U) {
        fclose(file);
        return FALSE;
    }
    if (fseek(file, (long)next_offset_pos, SEEK_SET) != 0) {
        fclose(file);
        return FALSE;
    }

    unsigned char next_buf[4];
    if (fread(next_buf, 1, sizeof(next_buf), file) != sizeof(next_buf)) {
        fclose(file);
        return FALSE;
    }
    guint32 next_ifd = little_endian ? read_le32(next_buf) : read_be32(next_buf);
    fclose(file);
    return next_ifd != 0;
}

gboolean is_animated_image_candidate(const char *filepath) {
    if (!filepath) {
        return FALSE;
    }

    const char *ext = get_file_extension(filepath);
    if (ext) {
        if (g_ascii_strcasecmp(ext, ".gif") == 0) {
            return TRUE;
        }
        if (g_ascii_strcasecmp(ext, ".webp") == 0) {
            return webp_has_animation(filepath);
        }
        if (g_ascii_strcasecmp(ext, ".png") == 0 || g_ascii_strcasecmp(ext, ".apng") == 0) {
            return png_has_animation(filepath);
        }
        if (g_ascii_strcasecmp(ext, ".tif") == 0 || g_ascii_strcasecmp(ext, ".tiff") == 0) {
            return tiff_has_multiple_pages(filepath);
        }
        return FALSE;
    }

    ImageMagicType magic = get_image_magic_type(filepath);
    switch (magic) {
        case IMAGE_MAGIC_GIF:
            return TRUE;
        case IMAGE_MAGIC_WEBP:
            return webp_has_animation(filepath);
        case IMAGE_MAGIC_PNG:
            return png_has_animation(filepath);
        case IMAGE_MAGIC_TIFF:
            return tiff_has_multiple_pages(filepath);
        default:
            return FALSE;
    }
}

// Check if a file is an image based on its extension
gboolean is_image_file(const char *filename) {
    if (!filename) {
        return FALSE;
    }

    const char *ext = get_file_extension(filename);
    if (!ext) {
        // No extension, check by content
        return is_image_by_content(filename);
    }

    for (int i = 0; SUPPORTED_EXTENSIONS[i] != NULL; i++) {
        if (g_ascii_strcasecmp(ext, SUPPORTED_EXTENSIONS[i]) == 0) {
            return TRUE;
        }
    }

    return FALSE;
}

// Check if a file is a video based on its extension
gboolean is_video_file(const char *filename) {
    if (!filename) {
        return FALSE;
    }

    const char *ext = get_file_extension(filename);
    if (!ext) {
        return FALSE;
    }

    for (int i = 0; SUPPORTED_VIDEO_EXTENSIONS[i] != NULL; i++) {
        if (g_ascii_strcasecmp(ext, SUPPORTED_VIDEO_EXTENSIONS[i]) == 0) {
            return TRUE;
        }
    }

    return FALSE;
}

static const char *const KNOWN_NON_MEDIA_EXTENSIONS[] = {
    ".txt", ".md",    ".markdown", ".rst",  ".log", ".json", ".yaml", ".yml",   ".toml", ".ini",
    ".cfg", ".conf",  ".xml",      ".html", ".htm", ".css",  ".csv",  ".tsv",   ".c",    ".h",
    ".cc",  ".cpp",   ".cxx",      ".hpp",  ".m",   ".mm",   ".rs",   ".go",    ".py",   ".js",
    ".mjs", ".cjs",   ".ts",       ".tsx",  ".jsx", ".java", ".kt",   ".swift", ".sh",   ".bash",
    ".zsh", ".fish",  ".o",        ".obj",  ".d",   ".a",    ".so",   ".dylib", ".dll",  ".exe",
    ".pyc", ".class", ".zip",      ".tar",  ".gz",  ".tgz",  ".bz2",  ".xz",    ".zst",  ".7z",
    ".rar", ".lock",  ".bak",      ".tmp",  ".swp", ".mp3",  ".wav",  ".flac",  ".opus", ".m4a",
    ".aac", ".wma",   ".aiff",     ".ape",  ".m4b", ".m4r",  ".oga",  ".ogg",   ".mka",  NULL};

gboolean is_known_non_media_file(const char *filename) {
    if (!filename) {
        return FALSE;
    }
    if (is_book_file(filename)) {
        return TRUE;
    }
    const char *ext = get_file_extension(filename);
    if (!ext) {
        return FALSE;
    }
    for (int i = 0; KNOWN_NON_MEDIA_EXTENSIONS[i] != NULL; i++) {
        if (g_ascii_strcasecmp(ext, KNOWN_NON_MEDIA_EXTENSIONS[i]) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

// Check if a file is an image or video based on its extension
gboolean is_media_file(const char *filename) {
    return is_image_file(filename) || is_video_file(filename);
}

// Check if a file is a book based on its extension
gboolean is_book_file(const char *filename) {
    if (!filename) {
        return FALSE;
    }

    const char *ext = get_file_extension(filename);
    if (!ext) {
        return FALSE;
    }

    for (int i = 0; SUPPORTED_BOOK_EXTENSIONS[i] != NULL; i++) {
        if (g_ascii_strcasecmp(ext, SUPPORTED_BOOK_EXTENSIONS[i]) == 0) {
            return TRUE;
        }
    }

    return FALSE;
}

static gboolean has_video_header(const unsigned char *header, size_t bytes_read) {
    if (bytes_read < 12) {
        return FALSE;
    }

    // WebM/Matroska EBML header (1A 45 DF A3)
    if (header[0] == 0x1A && header[1] == 0x45 && header[2] == 0xDF && header[3] == 0xA3) {
        return TRUE;
    }

    // MP4/MOV/ISO BMFF: 'ftyp' at offset 4
    if (header[4] == 'f' && header[5] == 't' && header[6] == 'y' && header[7] == 'p') {
        return TRUE;
    }

    // AVI: RIFF....AVI
    if (header[0] == 'R' && header[1] == 'I' && header[2] == 'F' && header[3] == 'F' &&
        header[8] == 'A' && header[9] == 'V' && header[10] == 'I') {
        return TRUE;
    }

    return FALSE;
}

static gboolean is_nonempty_regular_file(const char *filepath) {
    struct stat st;
    return filepath && stat(filepath, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

gboolean is_valid_video_file(const char *filepath) {
    if (!is_nonempty_regular_file(filepath)) return FALSE;
    if (is_video_file(filepath)) return TRUE;

    unsigned char header[MEDIA_HEADER_SIZE];
    size_t bytes_read = read_media_header(filepath, header);
    return has_video_header(header, bytes_read);
}

gboolean is_valid_media_file(const char *filepath) {
    if (is_known_non_media_file(filepath))
        return FALSE;
    if (!is_nonempty_regular_file(filepath)) return FALSE;
    if (is_video_file(filepath)) return TRUE;

    unsigned char header[MEDIA_HEADER_SIZE];
    size_t bytes_read = read_media_header(filepath, header);
    // Only extensionless paths may match either signature. Unknown suffixes allow video only.
    if (!get_file_extension(filepath)) {
        return image_magic_from_header(header, bytes_read) != IMAGE_MAGIC_UNKNOWN ||
               has_video_header(header, bytes_read);
    }
    return is_image_file(filepath) ? image_magic_from_header(header, bytes_read) != IMAGE_MAGIC_UNKNOWN
                                   : has_video_header(header, bytes_read);
}

gboolean is_valid_book_file(const char *filepath) {
    if (!filepath) {
        return FALSE;
    }

    struct stat st;
    if (stat(filepath, &st) != 0) {
        return FALSE;
    }

    if (st.st_size == 0) {
        return FALSE;
    }

    return is_book_file(filepath);
}

// Check if a file is an image by reading its magic numbers (for files without extensions)
gboolean is_image_by_content(const char *filepath) {
    return get_image_magic_type(filepath) != IMAGE_MAGIC_UNKNOWN;
}

// Check if a file is a valid image file (checks size, content, format)
gboolean is_valid_image_file(const char *filepath) {
    return is_nonempty_regular_file(filepath) &&
           (!get_file_extension(filepath) || is_image_file(filepath)) && is_image_by_content(filepath);
}

// Get file extension
const char* get_file_extension(const char *filename) {
    if (!filename) {
        return NULL;
    }

    const char *dot = strrchr(filename, '.');
    const char *slash = strrchr(filename, '/');
    const char *backslash = strrchr(filename, '\\');
    const char *separator = slash;
    if (backslash && (!separator || backslash > separator)) {
        separator = backslash;
    }
    /* No dot, dot at the start of the basename (hidden file), or dot inside
     * a directory component: no usable extension. */
    if (!dot || dot == filename || (separator && dot <= separator + 1)) {
        return NULL;
    }

    return dot;
}

// Check if file exists
gboolean file_exists(const char *path) {
    if (!path) {
        return FALSE;
    }

    struct stat st;
    return (stat(path, &st) == 0);
}

// Get file size
gint64 get_file_size(const char *path) {
    if (!path) {
        return -1;
    }

    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }

    return st.st_size;
}

// Get file modification time
gint64 get_file_mtime(const char *path) {
    if (!path) {
        return -1;
    }

    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }

    return st.st_mtime;
}

// Cleanup string helper
void cleanup_string(gchar **str) {
    if (str && *str) {
        g_free(*str);
        *str = NULL;
    }
}

// Cleanup GString helper
void cleanup_gstring(GString **str) {
    if (str && *str) {
        g_string_free(*str, TRUE);
        *str = NULL;
    }
}

// Terminal utilities
static GMutex winsize_mutex;
static struct winsize cached_winsize;
static gint64 winsize_expires;
enum { WINSIZE_TTL_US = 100 * 1000 };

void get_terminal_size(gint *width, gint *height) {
    if (!width || !height) {
        return;
    }

    // Resize checks stay live and publish the same snapshot to pixel consumers.
    struct winsize ws = {0};
    g_mutex_lock(&winsize_mutex);
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0) {
        cached_winsize = ws;
        winsize_expires = g_get_monotonic_time() + WINSIZE_TTL_US;
    }
    g_mutex_unlock(&winsize_mutex);
    *width = ws.ws_col > 0 ? ws.ws_col : 80;
    *height = ws.ws_row > 0 ? ws.ws_row : 24;
}

static struct winsize query_winsize(void) {
    struct winsize ws = {0};
    // Try stdout, then stderr, then stdin — mirrors chafa's order
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0
        || ioctl(STDERR_FILENO, TIOCGWINSZ, &ws) == 0
        || ioctl(STDIN_FILENO, TIOCGWINSZ, &ws) == 0) {
        return ws;
    }

    // Fall back to the controlling TTY if all of the above failed (e.g. in pipes)
    char term_path[L_ctermid];
    if (ctermid(term_path)) {
        int fd = open(term_path, O_RDONLY);
        if (fd >= 0) {
            int result = ioctl(fd, TIOCGWINSZ, &ws);
            close(fd);
            if (result == 0) return ws;
        }
    }
    return (struct winsize){0};
}

void get_terminal_size_pixels(gint *width, gint *height, gint *pixel_width, gint *pixel_height) {
    if (!width || !height) return;

    g_mutex_lock(&winsize_mutex);
    gint64 now = g_get_monotonic_time();
    if (now >= winsize_expires) {
        cached_winsize = query_winsize();
        winsize_expires = now + WINSIZE_TTL_US;
    }
    struct winsize ws = cached_winsize;
    g_mutex_unlock(&winsize_mutex);

    *width = ws.ws_col > 0 ? ws.ws_col : 80;
    *height = ws.ws_row > 0 ? ws.ws_row : 24;
    const gint pixel_extent_max = 8192 * 3;
    gboolean valid = pixel_width && pixel_height &&
                     ws.ws_xpixel > 0 && ws.ws_xpixel <= pixel_extent_max &&
                     ws.ws_ypixel > 0 && ws.ws_ypixel <= pixel_extent_max;
    if (pixel_width) *pixel_width = valid ? ws.ws_xpixel : -1;
    if (pixel_height) *pixel_height = valid ? ws.ws_ypixel : -1;
}

// Derive terminal cell geometry and aspect ratio from one terminal-size query.
void get_terminal_cell_metrics(gint *cell_width, gint *cell_height, gdouble *aspect_ratio) {
    if (cell_width) *cell_width = 10;
    if (cell_height) *cell_height = 20;

    gint width = 0, height = 0, pixel_width = -1, pixel_height = -1;
    const gint cell_extent_px_max = 8192;
    const gchar *konsole_ver = pixelterm_getenv("KONSOLE_VERSION");
    const gboolean is_konsole = (konsole_ver && *konsole_ver);
    const gdouble fallback = is_konsole ? 0.55 : 0.5;
    if (aspect_ratio) *aspect_ratio = fallback;

    get_terminal_size_pixels(&width, &height, &pixel_width, &pixel_height);

    if (pixel_width > 0 && pixel_height > 0 && width > 0 && height > 0) {
        gint cw = pixel_width / width;
        gint ch = pixel_height / height;

        if (cw > 0 && ch > 0 && cw < cell_extent_px_max && ch < cell_extent_px_max) {
            if (cell_width) *cell_width = cw;
            if (cell_height) *cell_height = ch;
        }
        if (aspect_ratio) {
            gdouble cell_w = (gdouble)pixel_width / width;
            gdouble cell_h = (gdouble)pixel_height / height;
            if (cell_w > 0.0 && cell_h > 0.0 && cell_w < 64.0 && cell_h < 64.0) {
                gdouble ratio = cell_w / cell_h;
                if (ratio > 0.25 && ratio < 4.0) {
                    *aspect_ratio = is_konsole && ratio < 0.6 ? fallback : ratio;
                }
            }
        }
    }
}

void get_terminal_cell_geometry(gint *cell_width, gint *cell_height) {
    get_terminal_cell_metrics(cell_width, cell_height, NULL);
}

// Calculate terminal cell aspect ratio from pixel dimensions
gdouble get_terminal_cell_aspect_ratio(void) {
    gdouble aspect_ratio;
    get_terminal_cell_metrics(NULL, NULL, &aspect_ratio);
    return aspect_ratio;
}

// Error handling utilities
const gchar* error_code_to_string(ErrorCode error) {
    switch (error) {
        case ERROR_NONE: return "No error";
        case ERROR_FILE_NOT_FOUND: return "File not found";
        case ERROR_INVALID_IMAGE: return "Invalid image format";
        case ERROR_MEMORY_ALLOC: return "Memory allocation failed";
        case ERROR_CHAFA_INIT: return "Chafa initialization failed";
        case ERROR_THREAD_CREATE: return "Thread creation failed";
        case ERROR_TERMINAL_SIZE: return "Terminal size error";
        case ERROR_INPUT_EOF: return "Input closed";
        case ERROR_OUTPUT_IO: return "Terminal output failed";
        case ERROR_HELP_EXIT: return "Help requested";
        case ERROR_VERSION_EXIT: return "Version requested";
        case ERROR_INVALID_ARGS: return "Invalid arguments";
        default: return "Unknown error";
    }
}
