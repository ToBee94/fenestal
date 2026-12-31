/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 Janos Sonntag
 *
 * The Win32-to-Direct3D 12 bridge: the one file of this renderer that sees the
 * window, and the sibling of src/renderer/vulkan/surface_win32.c. A flip-model
 * swapchain is made from the device's queue and the window, so it belongs
 * to the device and is made again with it.
 */

#include "core/app.h"

#include "renderer/d3d12/d3d12_internal.h"

#include "backend/win32/win32_state.h"

/* ---- the output's colour ---------------------------------------------------
 *
 * scRGB where the display is in an advanced colour mode and the swapchain
 * takes it: R16G16B16A16_FLOAT, linear light, whose own 1.0 is 80 nits. The
 * white the desktop shows SDR content at is the user's slider, read from
 * DisplayConfig, and the library's unit is SDR white -- so sdr_scale carries
 * the difference and the library's chrome keeps the brightness of every other
 * window. The peak is the output's own (DXGI_OUTPUT_DESC1::MaxLuminance).
 * Both are read here and nowhere else, before anything is built for them, by
 * way of output.c, which the Vulkan bridge asks too. */

static HMONITOR window_monitor(const App *a)
{
	return MonitorFromWindow(win32_present_hwnd(a->backend_state),
							 MONITOR_DEFAULTTOPRIMARY);
}

/* Whether the window's output is in an advanced colour mode, with the figures
 * read on the way: the SDR white scale in `*scale` and the peak in `*peak`,
 * the one in units of 80 nits and the other in units of SDR white, which
 * false leaves as they were. What the output says is published either way
 * (fnl_output_hdr()). An output whose SDR white the system will not say is
 * "no HDR": a dim picture is worse than an SDR one. */
static bool colour_probe(App *a, float *scale, float *peak)
{
	FnlOutputHdr h;
	output_look(&D3D(a)->output, window_monitor(a), &h);
	app_publish_output_hdr(a, &h);
	app_publish_hdr_offered(a, h.offered);
	if (!h.offered)
		return false;
	*scale = h.white_nits / 80.0f;
	*peak  = h.headroom > 1.0f ? h.headroom : 1.0f;
	return true;
}

/* Looked at whatever the window asked for, since fnl_output_hdr() answers in
 * SDR too: a call to user32 and one to DXGI a frame, until one of them says
 * the output is another. */
bool d3d_bridge_colour_moved(App *a)
{
	struct RendererState *g = D3D(a);
	if (!output_look_stale(&g->output, window_monitor(a)))
		return false;
	float scale = 1.0f, peak = 1.0f;
	const bool hdr = colour_probe(a, &scale, &peak);
	if (!app_color_is_hdr(a->want_color) || a->color_named)
		return false;
	if (hdr != g->hdr || scale != g->sdr_scale)
		return true;
	g->peak = peak;
	app_publish_peak(a, peak);
	return false;
}

/* The swapchain itself, in the format `g` was resolved to. Flip discard, the
 * only model Direct3D 12 presents with; the buffers' room
 * (d3d_window_buffer()); no scaling, so a resize shows the old frame's
 * pixels where they were rather than stretched; and the frame-latency
 * object, which the frame waits on before it is drawn -- one frame
 * queued, the latch as late as the swapchain allows. Tearing is allowed on
 * the swapchain where the factory offers it and vsync is off, which is what
 * lets a present without vsync tear rather than wait; with vsync on the flag
 * costs a refresh on aspire's GTX 960M, 53 ms from latch to screen against
 * 36 without it (schenker's 1050 Ti, behind the Intel panel, 53 either
 * way). DXGI fixes the flag when the swapchain is made and a resize cannot
 * move it, so a live fnl_set_vsync() makes the swapchain again
 * (d3d_swapchain_remake()). */
static FnlResult swapchain_create(App *a)
{
	struct RendererState *g = D3D(a);
	/* Made at the size its buffers are to be (d3d_window_buffer()) and not
	 * the window's, so the first d3d_window_images() has nothing to resize. */
	Extent win;
	const Extent buf        = d3d_window_buffer(a, &win);
	DXGI_SWAP_CHAIN_DESC1 d = {
		.Width       = (UINT)buf.w,
		.Height      = (UINT)buf.h,
		.Format      = g->back_format,
		.SampleDesc  = { 1, 0 },
		.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
		.BufferCount = D3D_BUFFERS,
		.Scaling     = DXGI_SCALING_NONE,
		.SwapEffect  = DXGI_SWAP_EFFECT_FLIP_DISCARD,
		.AlphaMode   = DXGI_ALPHA_MODE_IGNORE,
		.Flags       = g->sc_flags,
	};
	/* What presents: this device's queue. */
	IUnknown *by = (IUnknown *)g->queue;
	IDXGISwapChain1 *sc1 = NULL;
	HRESULT hr = IDXGIFactory4_CreateSwapChainForHwnd(
		g->factory, by, win32_present_hwnd(a->backend_state), &d, NULL, NULL,
		&sc1);
	if (FAILED(hr))
		return d3d_fail(FNL_ERR_SYSTEM, "CreateSwapChainForHwnd", hr);
	hr = IDXGISwapChain1_QueryInterface(sc1, &IID_IDXGISwapChain3,
										(void **)&g->swapchain);
	IDXGISwapChain1_Release(sc1);
	if (FAILED(hr))
		return d3d_fail(FNL_ERR_SYSTEM, "IDXGISwapChain3", hr);
	g->sc_fresh = true;
	g->sc_w     = buf.w;
	g->sc_h     = buf.h;
	return FNL_OK;
}

/* The flags the policy asks for now: the waitable object, and tearing where
 * the factory offers it and vsync is off. With vsync on the flag costs
 * aspire's 960M a refresh (DESIGN, measured), so it is not carried for
 * nothing -- and since DXGI refuses a resize that adds or removes it, a
 * vsync change makes the swapchain again (d3d_swapchain_remake()). */
UINT d3d_swapchain_flags(const App *a, bool vsync)
{
	const bool tear = D3D(a)->tearing && !vsync;
	return DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT |
		   (tear ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
}

/* The swapchain made again at the flags the policy asks, the old one let go:
 * DXGI refuses a ResizeBuffers that adds or removes ALLOW_TEARING ("Cannot
 * add or remove the DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING flag", E_INVALIDARG),
 * so this is the one way a live fnl_set_vsync() changes the flag. The whole
 * build runs, and not only the swapchain, so the frame-latency object and the
 * interval are the new swapchain's. The size is the buffer room's, as at any
 * build, so the resize after it has nothing to do. `recolour` is no: the
 * output's colour is not resolved again. */
FnlResult d3d_swapchain_remake(App *a, bool vsync)
{
	struct RendererState *g = D3D(a);
	/* The frame-latency object is the old swapchain's, and the bridge's
	 * call overwrites it: closed here as every teardown closes it, or a
	 * live vsync change leaks one handle a toggle. */
	if (g->frame_wait) {
		CloseHandle(g->frame_wait);
		g->frame_wait = NULL;
	}
	D3D_RELEASE(g->swapchain);
	return d3d_bridge_swapchain(a, false, vsync);
}

FnlResult d3d_bridge_swapchain(App *a, bool recolour, bool vsync)
{
	struct RendererState *g = D3D(a);
	g->sc_flags             = d3d_swapchain_flags(a, vsync);

	if (recolour) {
		/* The SDR answer until the output says otherwise. */
		g->back_format  = D3D_BACK_FORMAT;
		g->color_format = D3D_COLOR_FORMAT;
		g->hdr          = false;
		g->sdr_scale    = 1.0f;
		g->peak         = 1.0f;

		const bool asked = app_color_is_hdr(a->want_color);
		float scale = 1.0f, peak = 1.0f;
		if (colour_probe(a, &scale, &peak) && asked) {
			g->hdr       = true;
			g->sdr_scale = scale;
			g->peak      = peak;
		}
		if (asked && !g->hdr)
			fnl_log(FNL_LOG_INFO,
					"this output is not in an advanced colour mode; "
					"presenting SDR");
		if (g->hdr)
			g->back_format = g->color_format =
				DXGI_FORMAT_R16G16B16A16_FLOAT;
	}

	FNL_TRY(swapchain_create(a));
	FNL_ASSERT(g->swapchain); /* made, where the create succeeded */
	if (g->hdr) {
		UINT support = 0;
		const bool ok =
			SUCCEEDED(IDXGISwapChain3_CheckColorSpaceSupport(
				g->swapchain, DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709,
				&support)) &&
			(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) &&
			SUCCEEDED(IDXGISwapChain3_SetColorSpace1(
				g->swapchain, DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709));
		if (!ok && !recolour) {
			/* A remake (a live vsync change) builds under pipelines and
			 * targets made for the float format, which SDR's would not
			 * match: the device is built again instead, as after a loss,
			 * and that build's own probe lands on SDR below. */
			D3D_RELEASE(g->swapchain);
			return fnl_fail(FNL_ERR_DEVICE_LOST,
							"the remade swapchain will not present in scRGB");
		}
		if (!ok) {
			/* The output is in an advanced mode and the surface will still
			 * not present scRGB: SDR, and the swapchain made again in its
			 * format. Nothing has been drawn into it yet. */
			fnl_log(FNL_LOG_WARN,
					"the swapchain will not present in scRGB; SDR instead");
			D3D_RELEASE(g->swapchain);
			app_publish_hdr_offered(a, false);
			g->hdr         = false;
			g->back_format = D3D_BACK_FORMAT;
			g->color_format = D3D_COLOR_FORMAT;
			g->sdr_scale   = 1.0f;
			g->peak        = 1.0f;
			FNL_TRY(swapchain_create(a));
		}
	}

	/* A named space is taken or refused, as FNL_RENDERER's name is. */
	if (recolour && a->color_named &&
		(FnlColorSpace)(g->hdr ? FNL_COLOR_EXTENDED_LINEAR : FNL_COLOR_SRGB) !=
			a->want_color)
		return fnl_fail(FNL_ERR_UNSUPPORTED,
						"FNL_COLOR=%s was named, and this output presents %s",
						app_color_key(a->want_color),
						app_color_key(g->hdr ? FNL_COLOR_EXTENDED_LINEAR
											 : FNL_COLOR_SRGB));
	if (recolour) {
		app_publish_peak(a, g->hdr ? g->peak : 1.0f);
		app_publish_color(a,
						  g->hdr ? FNL_COLOR_EXTENDED_LINEAR : FNL_COLOR_SRGB,
						  g->sdr_scale);
	}
	if (g->hdr)
		fnl_log(FNL_LOG_INFO,
				"scRGB: sdr white %.2f x 80 nits, peak %.1f nits",
				(double)g->sdr_scale, (double)(g->peak * 80.0f * g->sdr_scale));

	/* Fullscreen is the library's (fnl_set_fullscreen()), never DXGI's
	 * exclusive mode behind Alt+Enter. The window associated with the
	 * swapchain is the one it was made for -- after a move that is the child
	 * filling the client area, not the parent (win32_present_hwnd()). */
	IDXGIFactory4_MakeWindowAssociation(g->factory,
									   win32_present_hwnd(a->backend_state),
									   DXGI_MWA_NO_ALT_ENTER);
	IDXGISwapChain3_SetMaximumFrameLatency(g->swapchain, 1);
	g->latency = 1;
	g->frame_wait = IDXGISwapChain3_GetFrameLatencyWaitableObject(
		g->swapchain);
	g->interval = -1;             /* the next rebuild sets one */
	g->frame_waited = false;
	/* A new swapchain is asked for statistics again (frame.c). */
	g->no_stats = false;
	g->stats_unseen = 0;
	g->frame_owed = 0;
	return FNL_OK;
}
