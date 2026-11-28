/* Text windows, word wrap, paging and the report template engine (2f5e:003f/0415/1d40..1dfd).
 *
 * strings.bin: NUL separated; entry n is found by skipping n NULs (strings_bin_get 2f5e:0d2d).
 *
 * Text control bytes understood by draw_wrapped_text: any byte 0x01..0x1f except 0x13 ends the
 * line (it is drawn as its zero-width glyph); 0x01 is not swallowed at the start of the next line,
 * so 01 01 gives an empty line, while 0x0a/space are. 0x13 is a 2-px glyph.
 * Bytes 0..0x14 are template codes for expand_report_template (see text.c). */
#ifndef SU_TEXT_H
#define SU_TEXT_H
#include <stdbool.h>
#include <stddef.h>

#define TEXT_BUF_SIZE 0x578 /* report/briefing/roster template buffers */

bool strings_bin_load(void);
void strings_bin_free(void);
/* pointer into the loaded strings.bin (mutable: draw_wrapped_text NUL-terminates lines in place) */
char *strings_bin_get(int n);
/* copy of entry n in a static buffer (strings_bin_get_copy 2f5e:0d6f) */
char *strings_bin_get_copy(int n);
/* concat n consecutive entries starting at first into dst (strings_bin_concat 2f5e:14a4) */
void strings_bin_concat(char *dst, size_t cap, int n, int first);

/* text_window_set 2f5e:003f: outer rect and inner rect (inset by mx,my) + template buffer */
typedef struct {
    int x, y, w, h;     /* DS:e683.. */
    int ix, iy, iw, ih; /* DS:e68b.. */
    char *buf;          /* DS:b708 */
} text_window;
extern text_window g_textwin;
void text_window_set(int x, int y, int w, int h, int mx, int my, char *buf);

/* paging: page start table DS:e6f1, index DS:e6eb */
void text_pages_reset(char *start);
bool text_next_page(void);
bool text_prev_page(void);
bool text_has_next_page(void);
int text_page_index(void);
/* PgDn/PgUp; returns true if the page changed */
bool text_handle_pgup_pgdn(int key);

/* draw_wrapped_text 2f5e:1dfd: draws the current page into the box; fill < 0 = no background.
 * title (may be NULL) is centred in colour 4 with an underline. Records the next page start. */
void draw_wrapped_text(int fill, const char *title, int x, int y, int w, int h);

/* expand_report_template 2f5e:0415 on g_textwin.buf (mode: 1 briefing/roster, 0 debrief).
 * place_name resolves template code 5 (mission location name id) — may be NULL. */
typedef const char *(*place_name_fn)(int id);
void text_set_place_resolver(place_name_fn fn);
void expand_report_template(int mode);

#endif
