/*
 * SPDX-License-Identifier: CC0-1.0
 *
 * Written in 2026 by Janos Sonntag and dedicated to the public domain.
 *
 * Characters the baked faces lack: a dozen the program draws itself, from
 * strokes, for each text size at the window's scale, and then sets in every
 * string beside the library's own -- the titlebar's too. R takes them away
 * and gives them back.
 *
 * A program with a font would rasterise its characters here instead, with
 * the rasteriser it has, or ship them drawn: the library asks for coverage
 * and nothing of where it came from.
 *
 * Shows: fnl_glyphs_add fnl_glyphs_remove fnl_text_wrap fnl_text_width
 *        fnl_text_height fnl_scale120 fnl_overlay_text_in fnl_invalidate
 */

#include <fenestal/fenestal.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A character's strokes, each x0 y0 x1 y1 in hundredths of its em, y down. */
#define STROKES 9
typedef struct {
	uint32_t cp;
	unsigned char n, at[STROKES][4];
} Drawn;

static const Drawn DRAWN[] = {
	{ 0x4e00, 1, { { 8, 50, 92, 50 } } },                        /* one */
	{ 0x4e8c, 2, { { 20, 26, 80, 26 }, { 8, 78, 92, 78 } } },    /* two */
	{ 0x4e09, 3, { { 16, 18, 84, 18 }, { 24, 48, 76, 48 },
				   { 8, 82, 92, 82 } } },                        /* three */
	{ 0x4eba, 2, { { 50, 10, 10, 90 }, { 48, 40, 90, 90 } } },   /* person */
	{ 0x53e3, 4, { { 18, 20, 82, 20 }, { 18, 20, 18, 86 },
				   { 82, 20, 82, 86 }, { 18, 78, 82, 78 } } },   /* mouth */
	{ 0x65e5, 5, { { 24, 12, 76, 12 }, { 24, 12, 24, 90 },
				   { 76, 12, 76, 90 }, { 24, 48, 76, 48 },
				   { 24, 84, 76, 84 } } },                       /* sun */
	{ 0x672c, 5, { { 8, 30, 92, 30 }, { 50, 8, 50, 92 },
				   { 48, 32, 10, 74 }, { 52, 32, 90, 74 },
				   { 32, 72, 68, 72 } } },                       /* origin */
	{ 0x6728, 4, { { 8, 32, 92, 32 }, { 50, 8, 50, 92 },
				   { 48, 34, 10, 78 }, { 52, 34, 90, 78 } } },   /* tree */
	{ 0x4e2d, 5, { { 14, 28, 86, 28 }, { 14, 28, 14, 66 },
				   { 86, 28, 86, 66 }, { 14, 64, 86, 64 },
				   { 50, 8, 50, 94 } } },                        /* middle */
	{ 0x5c71, 4, { { 50, 10, 50, 84 }, { 14, 36, 14, 86 },
				   { 86, 36, 86, 86 }, { 14, 84, 86, 84 } } },   /* hill */
	{ 0x7530, 6, { { 16, 16, 84, 16 }, { 16, 16, 16, 88 },
				   { 84, 16, 84, 88 }, { 16, 50, 84, 50 },
				   { 50, 16, 50, 84 }, { 16, 84, 84, 84 } } },   /* field */
	{ 0x56fd, 9, { { 10, 10, 90, 10 }, { 10, 10, 10, 94 },
				   { 90, 10, 90, 94 }, { 10, 90, 90, 90 },
				   { 28, 28, 72, 28 }, { 30, 50, 70, 50 },
				   { 24, 74, 76, 74 }, { 50, 28, 50, 74 },
				   { 62, 58, 68, 66 } } },                       /* land */
	{ 0x3002, 4, { { 12, 72, 28, 72 }, { 28, 72, 28, 88 },
				   { 28, 88, 12, 88 }, { 12, 88, 12, 72 } } },   /* stop */
	{ 0x2192, 3, { { 8, 50, 92, 50 }, { 64, 24, 92, 50 },
				   { 64, 76, 92, 50 } } },                       /* arrow */
};
#define DRAWN_COUNT ((int)(sizeof DRAWN / sizeof DRAWN[0]))

/* "origin of the sun, middle land": two names, in UTF-8. */
#define JAPAN "\xe6\x97\xa5\xe6\x9c\xac"
#define CHINA "\xe4\xb8\xad\xe5\x9b\xbd"
#define ARROW "\xe2\x86\x92"
#define TITLE JAPAN " " ARROW " " CHINA

/* One character n pixels to the em: a pixel's coverage is its distance to
 * the nearest stroke. */
static void draw_character(const Drawn *d, int n, uint8_t *px)
{
	const float k = (float)n / 100.0f;
	const float half = fmaxf((float)n * 0.036f, 0.5f);
	for (int y = 0; y < n; y++)
		for (int x = 0; x < n; x++) {
			float best = 1e9f;
			for (int i = 0; i < d->n; i++) {
				const float ax = d->at[i][0] * k, ay = d->at[i][1] * k;
				const float bx = d->at[i][2] * k, by = d->at[i][3] * k;
				const float px_ = (float)x + 0.5f, py_ = (float)y + 0.5f;
				const float vx = bx - ax, vy = by - ay;
				float t = ((px_ - ax) * vx + (py_ - ay) * vy) /
						  (vx * vx + vy * vy);
				t = fminf(fmaxf(t, 0.0f), 1.0f);
				best = fminf(best, hypotf(px_ - ax - t * vx,
										  py_ - ay - t * vy));
			}
			const float c = fminf(fmaxf(half - best + 0.5f, 0.0f), 1.0f);
			px[y * n + x] = (uint8_t)(c * 255.0f + 0.5f);
		}
}

/* All of them, for every size at one scale. A program that did this for one
 * scale alone would still have them everywhere, resampled. */
static void give(int scale120)
{
	for (int sz = 0; sz < FNL_TEXT_SIZE_COUNT; sz++) {
		/* An em of 1.4 capitals sits well beside the baked faces. */
		const int n = (fnl_text_height((FnlTextSize)sz) * scale120 * 7 + 300) /
					  600;
		uint8_t *px = malloc((size_t)n * (size_t)n);
		if (!px)
			return;
		for (int i = 0; i < DRAWN_COUNT; i++) {
			draw_character(&DRAWN[i], n, px);
			const FnlGlyph g = {
				.codepoint = DRAWN[i].cp,
				.size      = (FnlTextSize)sz,
				.scale120  = scale120,
				.format    = FNL_GLYPH_A8,
				.w         = n,
				.h         = n,
				.top       = (n * 86 + 50) / 100, /* the rest hangs below */
				.advance   = (float)n,
				.coverage  = px,
			};
			fnl_glyphs_add(&g, 1); /* copied: the buffer is the next one's */
		}
		free(px);
	}
}

typedef struct {
	int  scale120; /* the last they were drawn for */
	bool given;
} State;

static void on_overlay(void *ud, FnlApp *app, const FnlFrame *frame)
{
	(void)frame;
	State *s = ud;
	FnlEvent ev;
	while (fnl_poll_event(app, &ev))
		if (ev.type == FNL_EVENT_KEY && ev.key.pressed && !ev.key.repeat &&
			ev.key.key == FNL_KEY_R) {
			s->given = !s->given;
			if (s->given)
				give(s->scale120);
			else
				fnl_glyphs_remove(0, 0x10ffff);
			fnl_invalidate(app);
		}
	/* A window moved to a denser display is drawn a set for it, beside the
	 * one there is. */
	if (s->given && fnl_scale120(app) != s->scale120) {
		s->scale120 = fnl_scale120(app);
		give(s->scale120);
		fnl_invalidate(app);
	}

	const FnlColor ink = { 0.95f, 0.95f, 0.90f, 1.0f };
	const FnlColor dim = { 0.60f, 0.65f, 0.75f, 1.0f };
	const FnlColor box = { 0.13f, 0.14f, 0.18f, 1.0f };
	int x, y, w, h;
	fnl_content_rect_pt(app, &x, &y, &w, &h);
	x += 20;
	y += 20;

	fnl_overlay_text(app, x, y, FNL_TEXT_LARGE, ink, TITLE);
	y += fnl_text_line(FNL_TEXT_LARGE) + 6;
	fnl_overlay_text(app, x, y, FNL_TEXT_UI, ink, "Proportional: " TITLE ".");
	y += fnl_text_line(FNL_TEXT_UI) + 6;

	/* Columns line up: a wide character is two of them. */
	static const char *const ROW[] = { JAPAN " | 12 |", "Nihon| 34 |" };
	for (int i = 0; i < 2; i++) {
		fnl_overlay_text(app, x, y, FNL_TEXT_BODY, dim, ROW[i]);
		y += fnl_text_line(FNL_TEXT_BODY);
	}
	y += 6;

	/* Wrapped with no space to break at, and measured as it is drawn. */
	char lines[256];
	const int room = 150;
	const int n = fnl_text_wrap(lines, sizeof lines,
								JAPAN CHINA JAPAN CHINA "\xe3\x80\x82"
								JAPAN " and " CHINA "\xe3\x80\x82",
								room, FNL_TEXT_BODY);
	const int line = fnl_text_line(FNL_TEXT_BODY);
	fnl_overlay_rect(app, x - 6, y - 4, room + 12, n * line + 4, box);
	for (char *p = lines; *p;) {
		char *end = strchr(p, '\n');
		if (end)
			*end = '\0';
		fnl_overlay_rect(app, x, y + line - 5, fnl_text_width(p, FNL_TEXT_BODY),
						 1, dim);
		fnl_overlay_text_in(app, x, y, room, FNL_TEXT_ALIGN_LEFT,
							FNL_TEXT_BODY, ink, p);
		y += line;
		p = end ? end + 1 : p + strlen(p);
	}
	fnl_overlay_text(app, x, y + 10, FNL_TEXT_UI, dim,
					 s->given ? "R: take them away" : "R: give them back");
}

int main(void)
{
	/* Ahead of the window, so that its first frame has them. */
	State s = { .scale120 = 120, .given = true };
	give(s.scale120);

	FnlInitDesc desc;
	memset(&desc, 0, sizeof desc);
	desc.size           = sizeof desc;
	desc.header_version = FNL_VERSION;
	desc.title          = TITLE;
	desc.renderers      = FNL_RENDERERS_ANY;
	FnlApp *app;
	FnlResult rc = fnl_init(&desc, &app);
	if (rc < 0) {
		fprintf(stderr, "fnl_init: %s: %s\n", fnl_result_str(rc),
				fnl_last_error());
		return 1;
	}
	/* A still picture: the scene's clock, which runs from the first frame, is
	 * stopped, or the window would draw every frame and never rest. */
	fnl_set_scene_motion(app, false);

	FnlCallbacks cb;
	memset(&cb, 0, sizeof cb);
	cb.size       = sizeof cb;
	cb.ud         = &s;
	cb.on_overlay = on_overlay;
	rc = fnl_run(app, &cb);
	fnl_shutdown(app);
	return rc < 0;
}
