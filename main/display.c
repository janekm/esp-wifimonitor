#include "display.h"
#include "esp_log.h"
#include "esp_lcd_panel_vendor.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include <string.h>

static const char *TAG = "display";

static esp_lcd_panel_handle_t panel_handle = NULL;

// Full-screen framebuffer for double-buffering (32KB)
static uint16_t s_framebuffer[LCD_H_RES * LCD_V_RES] __attribute__((aligned(4)));

// Helper to swap bytes for RGB565 SPI transfer
static inline uint16_t swap16(uint16_t color) {
    return (color >> 8) | (color << 8);
}

// Set a pixel in the framebuffer (already swapped color)
static inline void fb_set_pixel(int x, int y, uint16_t swapped_color) {
    if (x >= 0 && x < LCD_H_RES && y >= 0 && y < LCD_V_RES) {
        s_framebuffer[y * LCD_H_RES + x] = swapped_color;
    }
}

// Simple 8x8 font (ASCII 32-127)
static const uint8_t font8x8[][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // Space
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // !
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00}, // "
    {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00}, // #
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00}, // $
    {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00}, // %
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00}, // &
    {0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00}, // '
    {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00}, // (
    {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00}, // )
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // *
    {0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00}, // +
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06}, // ,
    {0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00}, // -
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00}, // .
    {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00}, // /
    {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00}, // 0
    {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00}, // 1
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00}, // 2
    {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00}, // 3
    {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00}, // 4
    {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00}, // 5
    {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00}, // 6
    {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00}, // 7
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00}, // 8
    {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00}, // 9
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00}, // :
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06}, // ;
    {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00}, // <
    {0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00}, // =
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00}, // >
    {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00}, // ?
    {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00}, // @
    {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00}, // A
    {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00}, // B
    {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00}, // C
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00}, // D
    {0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00}, // E
    {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00}, // F
    {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00}, // G
    {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00}, // H
    {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // I
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00}, // J
    {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00}, // K
    {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00}, // L
    {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00}, // M
    {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00}, // N
    {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00}, // O
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00}, // P
    {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00}, // Q
    {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00}, // R
    {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00}, // S
    {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // T
    {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00}, // U
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00}, // V
    {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}, // W
    {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00}, // X
    {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00}, // Y
    {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00}, // Z
    {0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00}, // [
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00}, // backslash
    {0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00}, // ]
    {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00}, // ^
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, // _
    {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00}, // `
    {0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00}, // a
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00}, // b
    {0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00}, // c
    {0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00}, // d
    {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00}, // e
    {0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00}, // f
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F}, // g
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00}, // h
    {0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00}, // i
    {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E}, // j
    {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00}, // k
    {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // l
    {0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00}, // m
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00}, // n
    {0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00}, // o
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F}, // p
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78}, // q
    {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00}, // r
    {0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00}, // s
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00}, // t
    {0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00}, // u
    {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00}, // v
    {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00}, // w
    {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00}, // x
    {0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F}, // y
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00}, // z
    {0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00}, // {
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, // |
    {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00}, // }
    {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00}, // ~
};

esp_err_t display_init(void)
{
    ESP_LOGI(TAG, "Initializing display...");

    // Configure backlight GPIO
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << LCD_PIN_BL
    };
    ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));
    gpio_set_level(LCD_PIN_BL, 1);  // Turn on backlight

    // Initialize SPI bus
    spi_bus_config_t buscfg = {
        .sclk_io_num = LCD_PIN_CLK,
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_H_RES * LCD_V_RES * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));

    // Configure panel IO
    esp_lcd_panel_io_handle_t io_handle = NULL;
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_PIN_DC,
        .cs_gpio_num = LCD_PIN_CS,
        .pclk_hz = LCD_PIXEL_CLK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_config, &io_handle));

    // Initialize ST7789 panel
    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io_handle, &panel_config, &panel_handle));

    // Reset and initialize panel
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));

    // AtomS3 display requires inversion and specific orientation
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_handle, true));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel_handle, true));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel_handle, true, false));

    // Set gap offset - try (0,0) since previous (2,3) left garbage at top/left edges
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(panel_handle, 0, 0));

    // Turn on display
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, true));

    // Initialize framebuffer to black and flush to clear any garbage on screen
    for (int i = 0; i < LCD_H_RES * LCD_V_RES; i++) {
        s_framebuffer[i] = 0;  // Black in RGB565
    }
    esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, LCD_H_RES, LCD_V_RES, s_framebuffer);

    ESP_LOGI(TAG, "Display initialized successfully");
    return ESP_OK;
}

void display_fill(uint16_t color)
{
    uint16_t swapped = swap16(color);
    for (int i = 0; i < LCD_H_RES * LCD_V_RES; i++) {
        s_framebuffer[i] = swapped;
    }
}

static void draw_char(int x, int y, char c, uint16_t fg_color, uint16_t bg_color)
{
    if (c < 32 || c > 126) c = '?';

    const uint8_t *glyph = font8x8[c - 32];

    // Swap bytes for SPI
    uint16_t fg_swapped = swap16(fg_color);
    uint16_t bg_swapped = swap16(bg_color);

    for (int row = 0; row < 8; row++) {
        int py = y + row;
        if (py < 0 || py >= LCD_V_RES) continue;

        uint8_t line = glyph[row];
        for (int col = 0; col < 8; col++) {
            int px = x + col;
            if (px < 0 || px >= LCD_H_RES) continue;

            s_framebuffer[py * LCD_H_RES + px] = (line & (1 << col)) ? fg_swapped : bg_swapped;
        }
    }
}

void display_draw_string(int x, int y, const char *text, uint16_t fg_color, uint16_t bg_color)
{
    while (*text) {
        if (x + 8 > LCD_H_RES) {
            x = 0;
            y += 8;
        }
        if (y + 8 > LCD_V_RES) break;

        draw_char(x, y, *text, fg_color, bg_color);
        x += 8;
        text++;
    }
}

esp_lcd_panel_handle_t display_get_panel(void)
{
    return panel_handle;
}

void display_draw_pixel(int x, int y, uint16_t color)
{
    if (x < 0 || x >= LCD_H_RES || y < 0 || y >= LCD_V_RES) return;
    s_framebuffer[y * LCD_H_RES + x] = swap16(color);
}

void display_draw_hline(int x, int y, int width, uint16_t color)
{
    if (y < 0 || y >= LCD_V_RES || width <= 0) return;
    if (x < 0) { width += x; x = 0; }
    if (x + width > LCD_H_RES) width = LCD_H_RES - x;
    if (width <= 0) return;

    uint16_t swapped = swap16(color);
    uint16_t *row = &s_framebuffer[y * LCD_H_RES + x];
    for (int i = 0; i < width; i++) {
        row[i] = swapped;
    }
}

void display_draw_vline(int x, int y, int height, uint16_t color)
{
    if (x < 0 || x >= LCD_H_RES || height <= 0) return;
    if (y < 0) { height += y; y = 0; }
    if (y + height > LCD_V_RES) height = LCD_V_RES - y;
    if (height <= 0) return;

    uint16_t swapped = swap16(color);
    for (int i = 0; i < height; i++) {
        s_framebuffer[(y + i) * LCD_H_RES + x] = swapped;
    }
}

void display_fill_rect(int x, int y, int width, int height, uint16_t color)
{
    if (width <= 0 || height <= 0) return;
    if (x < 0) { width += x; x = 0; }
    if (y < 0) { height += y; y = 0; }
    if (x + width > LCD_H_RES) width = LCD_H_RES - x;
    if (y + height > LCD_V_RES) height = LCD_V_RES - y;
    if (width <= 0 || height <= 0) return;

    uint16_t swapped = swap16(color);
    for (int row = y; row < y + height; row++) {
        uint16_t *row_ptr = &s_framebuffer[row * LCD_H_RES + x];
        for (int i = 0; i < width; i++) {
            row_ptr[i] = swapped;
        }
    }
}

void graph_init(graph_t *graph, int x, int y, int width, int height,
                uint16_t line1_color, uint16_t line2_color,
                uint16_t bg_color, uint16_t grid_color)
{
    graph->x = x;
    graph->y = y;
    graph->width = width;
    graph->height = height;
    graph->line1_color = swap16(line1_color);
    graph->line2_color = swap16(line2_color);
    graph->bg_color = swap16(bg_color);
    graph->grid_color = swap16(grid_color);
    graph->last_value1 = 0;  // 0 = no data initially
    graph->last_value2 = 0;
    graph->grid_offset = 0;

    // Allocate framebuffer
    graph->framebuffer = heap_caps_malloc(width * height * sizeof(uint16_t), MALLOC_CAP_DMA);
    if (graph->framebuffer) {
        // Fill with background
        for (int i = 0; i < width * height; i++) {
            graph->framebuffer[i] = graph->bg_color;
        }
    }
}

void graph_free(graph_t *graph)
{
    if (graph->framebuffer) {
        free(graph->framebuffer);
        graph->framebuffer = NULL;
    }
}

void graph_push_values(graph_t *graph, uint8_t value1, uint8_t value2)
{
    if (!graph->framebuffer) return;

    // Scroll framebuffer left by shifting each row
    for (int y = 0; y < graph->height; y++) {
        uint16_t *row = &graph->framebuffer[y * graph->width];
        memmove(row, row + 1, (graph->width - 1) * sizeof(uint16_t));
    }

    // Calculate Y positions for line 1 - only if both current and previous have data
    // Value 0 means "no data" (ping timeout)
    int y1min = -1, y1max = -1;
    if (value1 > 0 && graph->last_value1 > 0) {
        int y1_prev = graph->height - 1 - (graph->last_value1 * (graph->height - 1)) / 255;
        int y1_curr = graph->height - 1 - (value1 * (graph->height - 1)) / 255;
        y1min = (y1_prev < y1_curr) ? y1_prev : y1_curr;
        y1max = (y1_prev > y1_curr) ? y1_prev : y1_curr;
    } else if (value1 > 0) {
        // Just draw current point (no continuity from previous)
        int y1_curr = graph->height - 1 - (value1 * (graph->height - 1)) / 255;
        y1min = y1max = y1_curr;
    }

    // Calculate Y positions for line 2 - only if both current and previous have data
    int y2min = -1, y2max = -1;
    if (value2 > 0 && graph->last_value2 > 0) {
        int y2_prev = graph->height - 1 - (graph->last_value2 * (graph->height - 1)) / 255;
        int y2_curr = graph->height - 1 - (value2 * (graph->height - 1)) / 255;
        y2min = (y2_prev < y2_curr) ? y2_prev : y2_curr;
        y2max = (y2_prev > y2_curr) ? y2_prev : y2_curr;
    } else if (value2 > 0) {
        // Just draw current point (no continuity from previous)
        int y2_curr = graph->height - 1 - (value2 * (graph->height - 1)) / 255;
        y2min = y2max = y2_curr;
    }

    // Grid tracking
    graph->grid_offset = (graph->grid_offset + 1) % 20;
    int rightmost_col = graph->width - 1;

    // Draw the new rightmost column
    for (int y = 0; y < graph->height; y++) {
        uint16_t color = graph->bg_color;

        // Horizontal grid lines
        if (y == graph->height / 4 || y == graph->height / 2 || y == 3 * graph->height / 4) {
            color = graph->grid_color;
        }

        // Vertical grid line
        if (graph->grid_offset == 0) {
            color = graph->grid_color;
        }

        // Line 2 (draw first so line 1 is on top) - skip if no data
        if (y2min >= 0 && y >= y2min && y <= y2max) {
            color = graph->line2_color;
        }

        // Line 1 (draw on top) - skip if no data
        if (y1min >= 0 && y >= y1min && y <= y1max) {
            color = graph->line1_color;
        }

        graph->framebuffer[y * graph->width + rightmost_col] = color;
    }

    graph->last_value1 = value1;
    graph->last_value2 = value2;
}

void graph_draw(graph_t *graph)
{
    if (!graph->framebuffer) return;

    // Copy graph framebuffer to main display framebuffer
    for (int row = 0; row < graph->height; row++) {
        int dst_y = graph->y + row;
        if (dst_y < 0 || dst_y >= LCD_V_RES) continue;

        uint16_t *src_row = &graph->framebuffer[row * graph->width];
        uint16_t *dst_row = &s_framebuffer[dst_y * LCD_H_RES + graph->x];

        int copy_width = graph->width;
        int dst_x = graph->x;
        if (dst_x < 0) {
            src_row -= dst_x;
            copy_width += dst_x;
            dst_x = 0;
        }
        if (dst_x + copy_width > LCD_H_RES) {
            copy_width = LCD_H_RES - dst_x;
        }
        if (copy_width > 0) {
            memcpy(dst_row, src_row, copy_width * sizeof(uint16_t));
        }
    }
}

void graph_set_bg_color(graph_t *graph, uint16_t bg_color)
{
    if (!graph->framebuffer) return;

    uint16_t new_bg = swap16(bg_color);
    uint16_t old_bg = graph->bg_color;

    if (new_bg == old_bg) return;  // No change needed

    // Replace all old background pixels with new background
    int total_pixels = graph->width * graph->height;
    for (int i = 0; i < total_pixels; i++) {
        if (graph->framebuffer[i] == old_bg) {
            graph->framebuffer[i] = new_bg;
        }
    }

    // Also update grid color to be slightly lighter/darker than new bg
    graph->bg_color = new_bg;
    graph->grid_color = swap16(bg_color + 0x1082);  // Slightly lighter grid
}

void display_flush(void)
{
    // Send entire framebuffer to display in one DMA transfer
    esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, LCD_H_RES, LCD_V_RES, s_framebuffer);
}

uint16_t* display_get_framebuffer(void)
{
    return s_framebuffer;
}
