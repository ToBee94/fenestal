/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 Janos Sonntag
 *
 * fenestal.h *a screenshot*: a finished frame as pixels in the caller's
 * memory. The frame that is asked copies itself into a buffer the host can
 * read, in its own submit; the turns after it ask whether the device has
 * got there, and none waits; and the caller's thread makes the bytes it
 * asked for out of the renderer's own (DESIGN *A screenshot*).
 *
 * What copies the frame is each renderer's (FnlRendererVtbl::still_poll,
 * still_free, and its draw_frame()); this file names no graphics API.
 */

#include "core/app.h"

#include <math.h>

/* The encode table's steps over [0, 1] of linear light, as core/pixels.c's
 * is: fine enough for the darkest sRGB steps. */
#define STILL_ENC_N (1 << 14)
/* A PQ frame's ceiling in nits, as shaders/encode.frag writes it. */
#define PQ_PEAK_NITS 10000.0
#define PQ_CODES     1024
/* How long a teardown sleeps between looks at a copy another thread is
 * making out of the buffer it is about to free. */
#define STILL_TAKEN_POLL 0.0005

/* ---- the frame's side ---------------------------------------------------- */

static StillPhase still_phase(const App *a)
{
	return (StillPhase)fnl_atomic_load_u32(&a->still);
}

static void still_set_phase(App *a, StillPhase p)
{
	fnl_atomic_store_u32(&a->still, (uint32_t)p);
}

bool app_still_owed(const App *a)
{
	return still_phase(a) == STILL_OWED;
}

void app_still_turn(App *a)
{
	FNL_ASSERT_THREAD(APP_THREAD_RENDER);
	if (still_phase(a) == STILL_DRAWN)
		RENDERER(a)->still_poll(a);
	/* Taken, or none came of it: some 33 MB at 4K, not kept for a next one
	 * that may never be asked for. */
	if (still_phase(a) == STILL_NONE && a->still_held) {
		RENDERER(a)->still_free(a);
		a->still_held = false;
	}
	/* Asked for in the turn's wait, it is the next turn's: a frame that has
	 * waited out most of its period has no room for the buffer.
	 * Not under a veil: a frame of a move between GPUs shows the one
	 * before it, or black. */
	if (!fnl_atomic_load_bool(&a->still_want) || a->veil_phase != VEIL_NONE)
		return;
	unsigned char *kept = NULL;
	fnl_mutex_lock(&a->lock);
	const StillPhase p = still_phase(a);
	/* One that nobody took is replaced; one being copied out is not
	 * touched, and the next turn asks again. */
	const bool take = p == STILL_NONE || p == STILL_READY;
	if (take) {
		fnl_atomic_store_bool(&a->still_want, false);
		kept          = a->still_kept;
		a->still_kept = NULL;
		a->still_px   = NULL;
		still_set_phase(a, STILL_OWED);
	}
	fnl_mutex_unlock(&a->lock);
	free(kept);
	if (!take)
		return;
	RENDERER(a)->still_prepare(a);
	a->still_held = true;
	/* A frame is owed for it at rest too, where nothing has changed. */
	a->record_gen++;
}

/* The presentable area as far as the window's image holds it, which trails
 * its content for a frame of a resize: a copy may not reach past it. */
FnlRect app_still_rect(const App *a, const FnlDrawState *ds)
{
	int x, y, w, h;
	content_px(a, ds, &x, &y, &w, &h);
	const int fw = a->extent.w, fh = a->extent.h;
	const int x0 = x < 0 ? 0 : x > fw ? fw : x;
	const int y0 = y < 0 ? 0 : y > fh ? fh : y;
	const int x1 = x + w > fw ? fw : x + w;
	const int y1 = y + h > fh ? fh : y + h;
	return (FnlRect){ x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0 };
}

void app_still_drawn(App *a, const FnlRect *r)
{
	a->still_w     = r->w;
	a->still_h     = r->h;
	a->still_scale = a->draw_color.sdr_scale;
	a->still_white = a->pq_white;
	fnl_mutex_lock(&a->lock);
	still_set_phase(a, STILL_DRAWN);
	fnl_mutex_unlock(&a->lock);
}

static void still_event(App *a, int w, int h)
{
	FnlEvent ev        = { .type = FNL_EVENT_SCREENSHOT };
	ev.screenshot.w_px = w;
	ev.screenshot.h_px = h;
	app_event_post(a, &ev);
}

void app_still_ready(App *a, const void *px, size_t pitch, FnlPixelFormat fmt)
{
	fnl_mutex_lock(&a->lock);
	a->still_px    = px;
	a->still_pitch = pitch;
	a->still_fmt   = fmt;
	still_set_phase(a, STILL_READY);
	fnl_mutex_unlock(&a->lock);
	still_event(a, a->still_w, a->still_h);
}

void app_still_decline(App *a)
{
	fnl_mutex_lock(&a->lock);
	still_set_phase(a, STILL_NONE);
	fnl_mutex_unlock(&a->lock);
	fnl_log(FNL_LOG_WARN, "screenshot: no frame can be read back here");
	still_event(a, 0, 0);
}

static size_t still_px_bytes(FnlPixelFormat fmt)
{
	return fmt == PIXELS_RGBA16F ? 8u : 4u;
}

void app_still_detach(App *a)
{
	fnl_mutex_lock(&a->lock);
	while (still_phase(a) == STILL_TAKEN) {
		fnl_mutex_unlock(&a->lock);
		fnl_sleep_seconds(STILL_TAKEN_POLL);
		fnl_mutex_lock(&a->lock);
	}
	const StillPhase p = still_phase(a);
	bool again         = p == STILL_OWED || p == STILL_DRAWN;
	if (p == STILL_READY && !a->still_kept) {
		const size_t row =
			(size_t)a->still_w * still_px_bytes(a->still_fmt);
		unsigned char *kept = malloc(row * (size_t)a->still_h);
		for (int y = 0; kept && y < a->still_h; y++)
			memcpy(kept + (size_t)y * row,
				   a->still_px + (size_t)y * a->still_pitch, row);
		a->still_kept  = kept;
		a->still_px    = kept;
		a->still_pitch = row;
		again          = !kept;
	}
	/* Of the device that is gone nothing comes: asked of the next one,
	 * once its frames are its own. */
	if (again) {
		still_set_phase(a, STILL_NONE);
		fnl_atomic_store_bool(&a->still_want, true);
	}
	a->still_held = false;
	fnl_mutex_unlock(&a->lock);
}

/* ---- the caller's side ---------------------------------------------------
 *
 * Every format becomes R, G, B, A of a byte each, sRGB. The 8-bit ones are
 * sRGB as they stand. */

static void rows_8bit(unsigned char *dst, const unsigned char *px,
					  size_t pitch, int w, int h, bool bgra)
{
	const size_t r = bgra ? 2 : 0, b = bgra ? 0 : 2;
	const size_t row = (size_t)w * 4u;
	for (int y = 0; y < h; y++, dst += row) {
		const unsigned char *src = px + (size_t)y * pitch;
		for (size_t x = 0; x < row; x += 4) {
			dst[x + 0] = src[x + r];
			dst[x + 1] = src[x + 1];
			dst[x + 2] = src[x + b];
			dst[x + 3] = 255;
		}
	}
}

/* Linear light, 1.0 SDR white, as an sRGB byte. What is above SDR white
 * clips to it, and what sRGB's primaries do not reach clips to them. */
static unsigned char srgb_byte(double c)
{
	if (!(c > 0.0))
		return 0;
	if (c >= 1.0)
		return 255;
	const double e =
		c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
	return (unsigned char)(e * 255.0 + 0.5);
}

/* ST 2084 taken back, as a multiple of SDR white, which is at `white`
 * nits. */
static float pq_decode(double e, double white)
{
	const double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
	const double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0;
	const double c3 = 2392.0 / 4096.0 * 32.0;
	const double p  = pow(e, 1.0 / m2);
	const double n  = p > c1 ? p - c1 : 0.0;
	return (float)(pow(n / (c2 - c3 * p), 1.0 / m1) * PQ_PEAK_NITS / white);
}

static unsigned char enc_at(const unsigned char *enc, float c)
{
	if (!(c > 0.0f))
		return enc[0];
	if (c >= 1.0f)
		return enc[STILL_ENC_N - 1];
	return enc[(int)(c * (STILL_ENC_N - 1) + 0.5f)];
}

static void rows_pq(unsigned char *dst, const unsigned char *px, size_t pitch,
					int w, int h, double white)
{
	unsigned char enc[STILL_ENC_N];
	float dec[PQ_CODES];
	for (int i = 0; i < STILL_ENC_N; i++)
		enc[i] = srgb_byte((double)i / (STILL_ENC_N - 1));
	for (int i = 0; i < PQ_CODES; i++)
		dec[i] = pq_decode((double)i / (PQ_CODES - 1), white);
	for (int y = 0; y < h; y++) {
		const unsigned char *src = px + (size_t)y * pitch;
		for (int x = 0; x < w; x++, dst += 4) {
			uint32_t v;
			memcpy(&v, src + (size_t)x * 4u, sizeof v);
			const float r = dec[v & 1023u];
			const float g = dec[(v >> 10) & 1023u];
			const float b = dec[(v >> 20) & 1023u];
			/* BT.2020's primaries into sRGB's, BT.2087's matrix the other
			 * way round. */
			dst[0] = enc_at(enc, 1.6605f * r - 0.5876f * g - 0.0728f * b);
			dst[1] = enc_at(enc, -0.1246f * r + 1.1329f * g - 0.0083f * b);
			dst[2] = enc_at(enc, -0.0182f * r - 0.1006f * g + 1.1187f * b);
			dst[3] = 255;
		}
	}
}

/* A half float's value; an infinity is as good as the largest one here. */
static double half_value(uint32_t v)
{
	const int e    = (int)((v >> 10) & 31u);
	const double m = (double)(v & 1023u) / 1024.0;
	const double a = e ? ldexp(1.0 + m, e - 15) : ldexp(m, -14);
	return v & 0x8000u ? -a : a;
}

/* Linear light in half floats, `scale` SDR white in them. One table of all
 * there are of them: false where there is no memory for it. */
static bool rows_half(unsigned char *dst, const unsigned char *px,
					  size_t pitch, int w, int h, float scale)
{
	unsigned char *enc = malloc(65536);
	if (!enc)
		return false;
	const double one = scale > 0.0f ? (double)scale : 1.0;
	for (uint32_t i = 0; i < 65536u; i++)
		enc[i] = srgb_byte(half_value(i) / one);
	for (int y = 0; y < h; y++) {
		const unsigned char *src = px + (size_t)y * pitch;
		for (int x = 0; x < w; x++, dst += 4) {
			uint16_t v[4];
			memcpy(v, src + (size_t)x * 8u, sizeof v);
			dst[0] = enc[v[0]];
			dst[1] = enc[v[1]];
			dst[2] = enc[v[2]];
			dst[3] = 255;
		}
	}
	free(enc);
	return true;
}

void fnl_screenshot_request(FnlApp *app)
{
	App *a = (App *)app;
	if (!a)
		return;
	fnl_mutex_lock(&a->lock);
	/* One under way answers this one too. */
	const StillPhase p = still_phase(a);
	if (p != STILL_OWED && p != STILL_DRAWN)
		fnl_atomic_store_bool(&a->still_want, true);
	/* The rest alone is ended for it, as fnl_invalidate() ends it. */
	if (a->rest_waiting)
		fnl_cond_signal(&a->cond);
	fnl_mutex_unlock(&a->lock);
}

size_t fnl_screenshot_take(FnlApp *app, void *rgba, size_t size, int *w_px,
						   int *h_px)
{
	App *a = (App *)app;
	if (w_px)
		*w_px = 0;
	if (h_px)
		*h_px = 0;
	if (!a)
		return 0;
	fnl_mutex_lock(&a->lock);
	if (still_phase(a) != STILL_READY) {
		fnl_mutex_unlock(&a->lock);
		return 0;
	}
	const int w = a->still_w, h = a->still_h;
	const size_t need = (size_t)w * 4u * (size_t)h;
	if (w_px)
		*w_px = w;
	if (h_px)
		*h_px = h;
	if (!rgba || size < need) {
		fnl_mutex_unlock(&a->lock);
		return need;
	}
	/* The copy is made with the lock let go, which the render thread takes
	 * in every frame: STILL_TAKEN keeps the buffer where it is
	 * (app_still_detach()) and every other taker out. */
	const unsigned char *px  = a->still_px;
	const size_t pitch       = a->still_pitch;
	const FnlPixelFormat fmt = a->still_fmt;
	const float scale        = a->still_scale;
	const double white       = (double)a->still_white;
	still_set_phase(a, STILL_TAKEN);
	fnl_mutex_unlock(&a->lock);

	bool ok = true;
	switch (fmt) {
	case PIXELS_BGRA8:
	case PIXELS_RGBA8:
		rows_8bit(rgba, px, pitch, w, h, fmt == PIXELS_BGRA8);
		break;
	case PIXELS_RGB10:
		rows_pq(rgba, px, pitch, w, h, white);
		break;
	case PIXELS_RGBA16F:
		ok = rows_half(rgba, px, pitch, w, h, scale);
		break;
	}

	fnl_mutex_lock(&a->lock);
	unsigned char *kept = NULL;
	if (ok) {
		kept          = a->still_kept;
		a->still_kept = NULL;
		a->still_px   = NULL;
	}
	still_set_phase(a, ok ? STILL_NONE : STILL_READY);
	fnl_mutex_unlock(&a->lock);
	free(kept);
	return ok ? need : 0;
}
