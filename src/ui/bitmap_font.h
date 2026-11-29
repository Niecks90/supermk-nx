#ifndef SMK_BITMAP_FONT_H
#define SMK_BITMAP_FONT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ui_fill_rect(uint32_t *buf, int stride, int bufW, int bufH, int x, int y, int w, int h, uint32_t rgba);
void ui_draw_rect_border(uint32_t *buf, int stride, int bufW, int bufH, int x, int y, int w, int h, int thickness, uint32_t rgba);
void ui_draw_char(uint32_t *buf, int stride, int bufW, int bufH, int x, int y, char ch, int scale, uint32_t fg);
void ui_draw_text(uint32_t *buf, int stride, int bufW, int bufH, int x, int y, const char *text, int scale, uint32_t fg, uint32_t shadow);
int ui_measure_text(const char *text, int scale);

#ifdef __cplusplus
}
#endif

#endif /* SMK_BITMAP_FONT_H */
