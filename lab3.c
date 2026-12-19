#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define TEXT_COLOR_THRESHOLD 45
#define MARGIN_PART 20
#define ROW_DENSITY_DIVISOR 1000
#define LINE_GAP_DIVISOR 400
#define MIN_LINE_PIXELS 6

typedef struct {
    Uint8 r;
    Uint8 g;
    Uint8 b;
} Color;

typedef struct {
    int x;
    int y;
} PixelPoint;

typedef struct {
    PixelPoint *pixels;
    uint64_t count;
    int top;
    int bottom;
    int left;
    int right;
} TextLine;

static Uint8 *pixel_at(SDL_Surface *surface, int x, int y)
{
    return (Uint8 *)surface->pixels + (size_t)y * (size_t)surface->pitch + (size_t)x * 4;
}

static SDL_Surface *load_image(const char *filename)
{
    SDL_Surface *loaded = IMG_Load(filename);
    if (loaded == NULL) {
        fprintf(stderr, "Не удалось загрузить изображение: %s\n", SDL_GetError());
        return NULL;
    }

    SDL_Surface *converted = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(loaded);

    if (converted == NULL) {
        fprintf(stderr, "Не удалось преобразовать формат изображения: %s\n", SDL_GetError());
        return NULL;
    }

    return converted;
}

static Color calculate_average_margin_color(SDL_Surface *surface)
{
    Color average = {255, 255, 255};
    uint64_t sum_r = 0;
    uint64_t sum_g = 0;
    uint64_t sum_b = 0;
    uint64_t samples = 0;
    int margin_x = surface->w / MARGIN_PART;
    int margin_y = surface->h / MARGIN_PART;

    if (margin_x < 1) margin_x = 1;
    if (margin_y < 1) margin_y = 1;

    if (!SDL_LockSurface(surface)) {
        fprintf(stderr, "Не удалось заблокировать изображение: %s\n", SDL_GetError());
        return average;
    }

    for (int y = 0; y < surface->h; y++) {
        for (int x = 0; x < surface->w; x++) {
            if (x < margin_x || x >= surface->w - margin_x ||
                y < margin_y || y >= surface->h - margin_y) {
                Uint8 *pixel = pixel_at(surface, x, y);
                sum_r += pixel[0];
                sum_g += pixel[1];
                sum_b += pixel[2];
                samples++;
            }
        }
    }

    SDL_UnlockSurface(surface);

    if (samples > 0) {
        average.r = (Uint8)(sum_r / samples);
        average.g = (Uint8)(sum_g / samples);
        average.b = (Uint8)(sum_b / samples);
    }

    return average;
}

static int is_text_pixel(SDL_Surface *surface, int x, int y, Color background)
{
    Uint8 *pixel = pixel_at(surface, x, y);
    int dr = (int)pixel[0] - (int)background.r;
    int dg = (int)pixel[1] - (int)background.g;
    int db = (int)pixel[2] - (int)background.b;
    int distance_squared = dr * dr + dg * dg + db * db;

    return distance_squared > TEXT_COLOR_THRESHOLD * TEXT_COLOR_THRESHOLD;
}

static uint64_t count_text_pixels_in_band(
    SDL_Surface *surface,
    Color background,
    int top,
    int bottom,
    int *left,
    int *right)
{
    uint64_t count = 0;
    *left = surface->w;
    *right = -1;

    for (int y = top; y <= bottom; y++) {
        for (int x = 0; x < surface->w; x++) {
            if (is_text_pixel(surface, x, y, background)) {
                count++;
                if (x < *left) *left = x;
                if (x > *right) *right = x;
            }
        }
    }

    return count;
}

static TextLine find_bottom_line(SDL_Surface *surface, Color background)
{
    TextLine line = {NULL, 0, -1, -1, -1, -1};
    uint32_t *row_counts = calloc((size_t)surface->h, sizeof(*row_counts));

    if (row_counts == NULL) {
        fprintf(stderr, "Недостаточно памяти для анализа строк.\n");
        return line;
    }

    if (!SDL_LockSurface(surface)) {
        fprintf(stderr, "Не удалось заблокировать изображение: %s\n", SDL_GetError());
        free(row_counts);
        return line;
    }

    for (int y = 0; y < surface->h; y++) {
        for (int x = 0; x < surface->w; x++) {
            if (is_text_pixel(surface, x, y, background)) {
                row_counts[y]++;
            }
        }
    }

    SDL_UnlockSurface(surface);

    int row_threshold = surface->w / ROW_DENSITY_DIVISOR;
    int gap_tolerance = surface->h / LINE_GAP_DIVISOR;
    int minimum_line_pixels;
    int current_top = -1;
    int last_active = -1;
    int best_top = -1;
    int best_bottom = -1;
    uint64_t best_count = 0;
    int best_left = -1;
    int best_right = -1;

    if (row_threshold < 2) row_threshold = 2;
    if (gap_tolerance < 2) gap_tolerance = 2;
    minimum_line_pixels = row_threshold * 3;
    if (minimum_line_pixels < MIN_LINE_PIXELS) minimum_line_pixels = MIN_LINE_PIXELS;

    for (int y = 0; y <= surface->h; y++) {
        int active = y < surface->h && row_counts[y] >= (uint32_t)row_threshold;

        if (active) {
            if (current_top < 0) current_top = y;
            last_active = y;
        } else if (current_top >= 0 &&
                   (y == surface->h || y - last_active - 1 > gap_tolerance)) {
            int candidate_left;
            int candidate_right;
            uint64_t candidate_count;

            if (!SDL_LockSurface(surface)) {
                fprintf(stderr, "Не удалось заблокировать изображение: %s\n", SDL_GetError());
                free(row_counts);
                return line;
            }

            candidate_count = count_text_pixels_in_band(
                surface, background, current_top, last_active,
                &candidate_left, &candidate_right);

            SDL_UnlockSurface(surface);

            if (candidate_count >= (uint64_t)minimum_line_pixels) {
                best_top = current_top;
                best_bottom = last_active;
                best_count = candidate_count;
                best_left = candidate_left;
                best_right = candidate_right;
            }

            current_top = -1;
            last_active = -1;
        }
    }

    free(row_counts);

    if (best_top < 0 || best_count == 0) {
        return line;
    }

    if (best_count > SIZE_MAX / sizeof(*line.pixels)) {
        fprintf(stderr, "Размер массива пикселей слишком велик.\n");
        return line;
    }

    line.pixels = malloc((size_t)best_count * sizeof(*line.pixels));
    if (line.pixels == NULL) {
        fprintf(stderr, "Недостаточно памяти для массива пикселей строки.\n");
        return line;
    }

    if (!SDL_LockSurface(surface)) {
        fprintf(stderr, "Не удалось заблокировать изображение: %s\n", SDL_GetError());
        free(line.pixels);
        line.pixels = NULL;
        return line;
    }

    size_t index = 0;
    for (int y = best_top; y <= best_bottom; y++) {
        for (int x = best_left; x <= best_right; x++) {
            if (is_text_pixel(surface, x, y, background)) {
                line.pixels[index].x = x;
                line.pixels[index].y = y;
                index++;
            }
        }
    }

    SDL_UnlockSurface(surface);

    line.count = (uint64_t)index;
    line.top = best_top;
    line.bottom = best_bottom;
    line.left = best_left;
    line.right = best_right;

    return line;
}

static void apply_mask(SDL_Surface *surface, const TextLine *line, Color background)
{
    if (line->count == 0 || line->pixels == NULL) return;

    if (!SDL_LockSurface(surface)) {
        fprintf(stderr, "Не удалось заблокировать изображение: %s\n", SDL_GetError());
        return;
    }

    for (uint64_t i = 0; i < line->count; i++) {
        Uint8 *pixel = pixel_at(surface, line->pixels[i].x, line->pixels[i].y);
        pixel[0] = background.r;
        pixel[1] = background.g;
        pixel[2] = background.b;
        pixel[3] = 255;
    }

    SDL_UnlockSurface(surface);
}

static int display_image(SDL_Surface *surface)
{
    SDL_Window *window = NULL;
    SDL_Renderer *renderer = NULL;
    SDL_Texture *texture = NULL;
    SDL_Event event;
    int running = 1;

    if (!SDL_CreateWindowAndRenderer(
            "Лабораторная работа №3", 1200, 900,
            SDL_WINDOW_RESIZABLE, &window, &renderer)) {
        fprintf(stderr, "Не удалось создать окно: %s\n", SDL_GetError());
        return 0;
    }

    texture = SDL_CreateTextureFromSurface(renderer, surface);
    if (texture == NULL) {
        fprintf(stderr, "Не удалось создать текстуру: %s\n", SDL_GetError());
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        return 0;
    }

    while (running) {
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) {
                running = 0;
            }
        }

        if (!running) break;

        int window_width = 0;
        int window_height = 0;
        SDL_GetWindowSize(window, &window_width, &window_height);

        float scale_x = (float)window_width / (float)surface->w;
        float scale_y = (float)window_height / (float)surface->h;
        float scale = scale_x < scale_y ? scale_x : scale_y;
        float output_width = (float)surface->w * scale;
        float output_height = (float)surface->h * scale;
        SDL_FRect destination = {
            ((float)window_width - output_width) / 2.0f,
            ((float)window_height - output_height) / 2.0f,
            output_width,
            output_height
        };

        SDL_SetRenderDrawColor(renderer, 35, 35, 35, 255);
        SDL_RenderClear(renderer);
        SDL_RenderTexture(renderer, texture, NULL, &destination);
        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }

    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    return 1;
}

static int parse_reference(const char *text, uint64_t *value)
{
    char *end = NULL;
    unsigned long long parsed;

    if (text == NULL || *text == '\0' || *text == '-') return 0;

    errno = 0;
    parsed = strtoull(text, &end, 10);
    if (errno == ERANGE || end == text || *end != '\0') return 0;

    *value = (uint64_t)parsed;
    return 1;
}

int main(int argc, char *argv[])
{
    char filename[1024];
    char reference_text[128];
    uint64_t reference_count = 0;

    if (argc >= 2) {
        snprintf(filename, sizeof(filename), "%s", argv[1]);
    } else {
        printf("Введите путь к JPEG-файлу: ");
        if (fgets(filename, sizeof(filename), stdin) == NULL) return 1;
        filename[strcspn(filename, "\r\n")] = '\0';
    }

    if (argc >= 3) {
        if (!parse_reference(argv[2], &reference_count)) {
            fprintf(stderr, "Эталонное значение должно быть целым неотрицательным числом.\n");
            return 1;
        }
    } else {
        printf("Введите эталонное количество текстовых пикселей: ");
        if (fgets(reference_text, sizeof(reference_text), stdin) == NULL) {
            fprintf(stderr, "Не удалось прочитать эталонное значение.\n");
            return 1;
        }
        reference_text[strcspn(reference_text, "\r\n")] = '\0';
        if (!parse_reference(reference_text, &reference_count)) {
            fprintf(stderr, "Некорректное эталонное значение.\n");
            return 1;
        }
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "Не удалось инициализировать SDL3: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Surface *image = load_image(filename);
    if (image == NULL) {
        SDL_Quit();
        return 1;
    }

    Color background = calculate_average_margin_color(image);
    TextLine bottom_line = find_bottom_line(image, background);

    if (bottom_line.count == 0) {
        fprintf(stderr, "На изображении не удалось обнаружить строку с текстом.\n");
        SDL_DestroySurface(image);
        SDL_Quit();
        return 1;
    }

    printf("Размер изображения: %d x %d\n", image->w, image->h);
    printf("Средний цвет полей RGB: (%u, %u, %u)\n",
           (unsigned)background.r, (unsigned)background.g, (unsigned)background.b);
    printf("Нижняя строка: y = %d..%d\n", bottom_line.top, bottom_line.bottom);
    printf("Количество текстовых пикселей: %llu\n",
           (unsigned long long)bottom_line.count);
    printf("Эталонное значение: %llu\n",
           (unsigned long long)reference_count);

    if (bottom_line.count > reference_count) {
        apply_mask(image, &bottom_line, background);
        printf("Количество превышает эталон: маска цвета полей применена.\n");
    } else {
        printf("Количество не превышает эталон: изображение не изменено.\n");
    }

    int display_result = display_image(image);

    free(bottom_line.pixels);
    SDL_DestroySurface(image);
    SDL_Quit();

    return display_result ? 0 : 1;
}
