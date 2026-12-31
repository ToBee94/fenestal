/*
 * SPDX-License-Identifier: CC0-1.0
 *
 * Written in 2026 by ToBee94 and dedicated to the public domain.
 *
 * HDR switched while the program runs: H asks for it and for SDR again, and
 * a ramp climbs from black through SDR white to the brightest the output
 * shows. On an SDR output the request is answered with SDR and the ramp ends
 * at white.
 *
 * Shows: fnl_request_color fnl_output_color fnl_overlay_gradient
 *        fnl_overlay_rect fnl_overlay_text
 */

#include <fenestal/fenestal.h>

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static const FnlColor WHITE = { 1.0f, 1.0f, 1.0f, 1.0f };

/* A grey of `light` times SDR white. An FnlColor is a colour picker's, in
 * sRGB's curve, which goes on above 1.0 as it is below: what is brighter
 * than white is a component above 1.0. */
static FnlColor grey(float light)
{
	const float v = light <= 0.0031308f
						? light * 12.92f
						: 1.055f * powf(light, 1.0f / 2.4f) - 0.055f;
	const FnlColor c = { v, v, v, 1.0f };
	return c;
}

static void on_overlay(void *ud, FnlApp *app, const FnlFrame *f)
{
	(void)ud;
	FnlEvent ev;
	while (fnl_poll_event(app, &ev)) {
		if (ev.type == FNL_EVENT_KEY && ev.key.pressed &&
			ev.key.key == FNL_KEY_H)
			/* Whichever HDR space the output has: naming PQ gets scRGB on
			 * Direct3D 12, and naming that gets PQ on Vulkan. */
			fnl_request_color(app, f->color.space == FNL_COLOR_SRGB
									   ? FNL_COLOR_EXTENDED_LINEAR
									   : FNL_COLOR_SRGB);
		else if (ev.type == FNL_EVENT_COLOR)
			printf("colour: %s, up to %.2f times SDR white\n",
				   ev.color.color.space == FNL_COLOR_SRGB ? "SDR" : "HDR",
				   (double)ev.color.color.peak);
	}

	const int m = 24, w = f->area_w_px - 2 * m, h = f->area_h_px / 3;
	if (w <= 0 || h <= 0)
		return;
	/* 1.0 is the desktop's white on either kind of output; the right half is
	 * what HDR adds. */
	const int half = w / 2;
	fnl_overlay_gradient(app, m, h, half, h, 0.0f, grey(0.0f), grey(1.0f));
	fnl_overlay_gradient(app, m + half, h, w - half, h, 0.0f, grey(1.0f),
						 grey(f->color.peak));

	char line[96];
	snprintf(line, sizeof line, "%s, up to %.2f times SDR white -- H switches",
			 f->color.space == FNL_COLOR_SRGB ? "SDR" : "HDR",
			 (double)f->color.peak);
	fnl_overlay_text(app, m, m, FNL_TEXT_BODY, WHITE, line);
}

int main(void)
{
	FnlInitDesc desc;
	memset(&desc, 0, sizeof desc);
	desc.size           = sizeof desc;
	desc.header_version = FNL_VERSION;
	desc.title          = "HDR";
	desc.renderers      = FNL_RENDERERS_ANY;

	FnlApp *app;
	if (fnl_init(&desc, &app) < 0) {
		fprintf(stderr, "%s\n", fnl_last_error());
		return 1;
	}
	FnlCallbacks cb;
	memset(&cb, 0, sizeof cb);
	cb.size            = sizeof cb;
	cb.on_overlay      = on_overlay;
	const FnlResult rc = fnl_run(app, &cb);
	fnl_shutdown(app);
	return rc < 0;
}
