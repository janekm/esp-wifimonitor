#pragma once

#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"

// AtomS3 LCD pins
#define LCD_HOST       SPI2_HOST
#define LCD_PIN_MOSI   21
#define LCD_PIN_CLK    17
#define LCD_PIN_CS     15
#define LCD_PIN_DC     33
#define LCD_PIN_RST    34
#define LCD_PIN_BL     16

// LCD parameters (actual visible area is slightly larger than 128x128)
#define LCD_H_RES      129
#define LCD_V_RES      130
#define LCD_PIXEL_CLK_HZ (40 * 1000 * 1000)

// Colors (RGB565)
#define COLOR_BLACK      0x0000
#define COLOR_WHITE      0xFFFF
#define COLOR_RED        0xF800
#define COLOR_GREEN      0x07E0
#define COLOR_BLUE       0x001F
#define COLOR_YELLOW     0xFFE0
#define COLOR_CYAN       0x07FF
#define COLOR_MAGENTA    0xF81F
#define COLOR_DARK_GREEN 0x0320  // Dark green for success state
#define COLOR_DARK_RED   0x3800  // Dark red for failure state

/**
 * Initialize the display
 * @return ESP_OK on success
 */
esp_err_t display_init(void);

/**
 * Fill the entire screen with a color
 * @param color RGB565 color value
 */
void display_fill(uint16_t color);

/**
 * Draw a string at the specified position
 * @param x X coordinate
 * @param y Y coordinate
 * @param text String to draw
 * @param fg_color Foreground color (RGB565)
 * @param bg_color Background color (RGB565)
 */
void display_draw_string(int x, int y, const char *text, uint16_t fg_color, uint16_t bg_color);

/**
 * Get the panel handle for advanced operations
 */
esp_lcd_panel_handle_t display_get_panel(void);

/**
 * Draw a horizontal line
 */
void display_draw_hline(int x, int y, int width, uint16_t color);

/**
 * Draw a vertical line
 */
void display_draw_vline(int x, int y, int height, uint16_t color);

/**
 * Draw a pixel
 */
void display_draw_pixel(int x, int y, uint16_t color);

/**
 * Draw a filled rectangle
 */
void display_fill_rect(int x, int y, int width, int height, uint16_t color);

/**
 * Graph structure for scrolling dual-line graph with double-buffering
 */
typedef struct {
    int x;              // Graph area x position
    int y;              // Graph area y position
    int width;          // Graph area width
    int height;         // Graph area height
    uint16_t *framebuffer; // Full framebuffer for flicker-free rendering
    uint8_t last_value1; // Last data value for line 1 continuity
    uint8_t last_value2; // Last data value for line 2 continuity
    int grid_offset;    // Grid scroll position
    uint16_t line1_color; // Line 1 color (pre-swapped)
    uint16_t line2_color; // Line 2 color (pre-swapped)
    uint16_t bg_color;  // Background color (pre-swapped)
    uint16_t grid_color;// Grid line color (pre-swapped)
} graph_t;

/**
 * Initialize a graph structure with two line colors
 */
void graph_init(graph_t *graph, int x, int y, int width, int height,
                uint16_t line1_color, uint16_t line2_color,
                uint16_t bg_color, uint16_t grid_color);

/**
 * Free graph resources
 */
void graph_free(graph_t *graph);

/**
 * Add two new data points (0-255) and scroll graph left
 * @param value1 First line value (e.g., success ratio)
 * @param value2 Second line value (e.g., latency)
 */
void graph_push_values(graph_t *graph, uint8_t value1, uint8_t value2);

/**
 * Draw the graph to the framebuffer (call display_flush after)
 */
void graph_draw(graph_t *graph);

/**
 * Update the graph's background color (for status indication)
 */
void graph_set_bg_color(graph_t *graph, uint16_t bg_color);

/**
 * Flush the framebuffer to the display via DMA
 * Call this once per frame after all drawing is complete
 */
void display_flush(void);

/**
 * Get a pointer to the framebuffer for direct pixel manipulation
 * Pixels are RGB565, byte-swapped for SPI
 */
uint16_t* display_get_framebuffer(void);
