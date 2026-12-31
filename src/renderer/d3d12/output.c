/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 ToBee94
 *
 * What Windows says of a monitor's colour: DXGI's description of the output,
 * and DisplayConfig's of HDR and of the white SDR is shown at. Built where the
 * build has Direct3D 12 or Vulkan, whose Win32 bridges both ask it
 * (OutputLook, core/renderer.h): a Vulkan surface says none of this, and
 * the monitor is the same one.
 */

#include "core/app.h"
#include "core/renderer.h"

#include "renderer/d3d12/d3d12_internal.h"

#include <wchar.h>

/* The three DisplayConfig entry points mingw-w64 does not declare: wingdi.h
 * has the structures, and user32 exports the calls. Fetched by name so a
 * system without them answers "no" rather than failing to load. */
typedef LONG(WINAPI *GetBufferSizesFn)(UINT32, UINT32 *, UINT32 *);
typedef LONG(WINAPI *QueryConfigFn)(UINT32, UINT32 *, DISPLAYCONFIG_PATH_INFO *,
									UINT32 *, DISPLAYCONFIG_MODE_INFO *,
									DISPLAYCONFIG_TOPOLOGY_ID *);
typedef LONG(WINAPI *GetDeviceInfoFn)(DISPLAYCONFIG_DEVICE_INFO_HEADER *);

/* DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2, Windows 11 24H2's, which an SDK
 * or a mingw-w64 older than that does not have: by a name of its own here,
 * and refused by an older system. The bits are of `value`. */
#define ADVANCED_COLOR_INFO_2 15
#define HDR_SUPPORTED_BIT     (1u << 4)
typedef struct {
	DISPLAYCONFIG_DEVICE_INFO_HEADER header;
	UINT32 value;
	UINT32 color_encoding;
	UINT32 bits_per_channel;
	UINT32 active_mode;
} AdvancedColorInfo2;

/* What DisplayConfig says of the monitor a GDI output name is: the SDR white
 * in units of scRGB's 1.0 (80 nits; DISPLAYCONFIG_SDR_WHITE_LEVEL is in
 * thousandths of it), 0 where the system will not say, and whether it could
 * show HDR. The older question of the two, whether advanced colour is
 * supported, is answered yes for a monitor with a wide gamut and no HDR as
 * well, so only its no is taken. */
static void display_config(const WCHAR *gdi, float *white, FnlAnswer *capable)
{
	const HMODULE u = GetModuleHandleW(L"user32.dll");
	if (!u)
		return;
	const GetBufferSizesFn sizes = (GetBufferSizesFn)(void (*)(void))
		GetProcAddress(u, "GetDisplayConfigBufferSizes");
	const QueryConfigFn query = (QueryConfigFn)(void (*)(void))
		GetProcAddress(u, "QueryDisplayConfig");
	const GetDeviceInfoFn info = (GetDeviceInfoFn)(void (*)(void))
		GetProcAddress(u, "DisplayConfigGetDeviceInfo");
	if (!sizes || !query || !info)
		return;

	UINT32 np = 0, nm = 0;
	if (sizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != 0 || np == 0)
		return;
	DISPLAYCONFIG_PATH_INFO *paths = calloc(np, sizeof *paths);
	DISPLAYCONFIG_MODE_INFO *modes = calloc(nm ? nm : 1, sizeof *modes);
	if (paths && modes &&
		query(QDC_ONLY_ACTIVE_PATHS, &np, paths, &nm, modes, NULL) == 0) {
		for (UINT32 i = 0; i < np && !(*white > 0.0f); i++) {
			DISPLAYCONFIG_SOURCE_DEVICE_NAME src;
			memset(&src, 0, sizeof src);
			src.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
			src.header.size      = sizeof src;
			src.header.adapterId = paths[i].sourceInfo.adapterId;
			src.header.id        = paths[i].sourceInfo.id;
			if (info(&src.header) != 0 ||
				wcscmp(src.viewGdiDeviceName, gdi) != 0)
				continue;
			DISPLAYCONFIG_SDR_WHITE_LEVEL wl;
			memset(&wl, 0, sizeof wl);
			wl.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
			wl.header.size      = sizeof wl;
			wl.header.adapterId = paths[i].targetInfo.adapterId;
			wl.header.id        = paths[i].targetInfo.id;
			if (info(&wl.header) == 0 && wl.SDRWhiteLevel > 0)
				*white = (float)wl.SDRWhiteLevel / 1000.0f;

			AdvancedColorInfo2 c2;
			memset(&c2, 0, sizeof c2);
			c2.header      = wl.header;
			c2.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)
				ADVANCED_COLOR_INFO_2;
			c2.header.size = sizeof c2;
			DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO c1;
			memset(&c1, 0, sizeof c1);
			c1.header      = wl.header;
			c1.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
			c1.header.size = sizeof c1;
			if (info(&c2.header) == 0)
				*capable = c2.value & HDR_SUPPORTED_BIT ? FNL_ANSWER_YES
														: FNL_ANSWER_NO;
			else if (info(&c1.header) == 0 && !(c1.value & 1u))
				*capable = FNL_ANSWER_NO;
		}
	}
	free(paths);
	free(modes);
}

/* The output of adapter `ad` that shows monitor `mon`, held, or NULL. */
static IDXGIOutput *output_showing(IDXGIAdapter *ad, HMONITOR mon)
{
	for (UINT32 i = 0;; i++) {
		IDXGIOutput *cand = NULL;
		if (FAILED(IDXGIAdapter_EnumOutputs(ad, i, &cand)) || !cand)
			return NULL;
		DXGI_OUTPUT_DESC d = { 0 };
		if (SUCCEEDED(IDXGIOutput_GetDesc(cand, &d)) && d.Monitor == mon)
			return cand;
		IDXGIOutput_Release(cand);
	}
}

bool output_look_stale(const OutputLook *l, void *monitor)
{
	return !l->factory || l->monitor != monitor ||
		   !IDXGIFactory1_IsCurrent((IDXGIFactory1 *)l->factory);
}

/* A figure of DXGI's, whose 0 is "not given". */
static float given(float v)
{
	return v > 0.0f ? v : -1.0f;
}

static void given_xy(float out[2], const FLOAT in[2])
{
	if (in[0] > 0.0f && in[1] > 0.0f) {
		out[0] = in[0];
		out[1] = in[1];
	}
}

/* Every adapter's outputs are looked through, not the drawing one's: on a
 * hybrid laptop the panel is wired to the integrated GPU, and the discrete
 * one that draws lists no output, its frames shown through the other's. What
 * an adapter lists is as it stood when its factory was made, so a factory
 * that is no longer current is made anew. */
bool output_look(OutputLook *l, void *monitor, FnlOutputHdr *h)
{
	app_output_hdr_unknown(h);
	h->offered = false;
	l->monitor = monitor;
	if (!l->factory ||
		!IDXGIFactory1_IsCurrent((IDXGIFactory1 *)l->factory)) {
		output_look_end(l);
		l->monitor = monitor;
		if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, &l->factory))) {
			l->factory = NULL;
			return false;
		}
	}
	IDXGIOutput *o = NULL;
	for (UINT32 i = 0; !o; i++) {
		IDXGIAdapter1 *ad = NULL;
		if (FAILED(IDXGIFactory1_EnumAdapters1((IDXGIFactory1 *)l->factory, i,
											   &ad)) ||
			!ad)
			break;
		o = output_showing((IDXGIAdapter *)(void *)ad, (HMONITOR)monitor);
		IDXGIAdapter1_Release(ad);
	}
	if (!o)
		return false;

	IDXGIOutput6 *o6     = NULL;
	DXGI_OUTPUT_DESC1 d1 = { 0 };
	DXGI_OUTPUT_DESC d0  = { 0 };
	const bool described =
		SUCCEEDED(IDXGIOutput_QueryInterface(o, &IID_IDXGIOutput6,
											 (void **)&o6)) &&
		o6 && SUCCEEDED(IDXGIOutput6_GetDesc1(o6, &d1));
	const bool named = SUCCEEDED(IDXGIOutput_GetDesc(o, &d0));
	D3D_RELEASE(o6);
	IDXGIOutput_Release(o);

	float white = 0.0f;
	if (named)
		display_config(d0.DeviceName, &white, &h->capable);
	if (!described)
		return true;
	/* PQ is HDR; BT.2020 at an SDR curve is advanced colour without it. A
	 * program is given scRGB on either. */
	bool pq = false, advanced = false;
	switch (d1.ColorSpace) {
	case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
	case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
		pq = advanced = true;
		break;
	case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020:
	case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020:
		advanced = true;
		break;
	default: break;
	}
	h->enabled = pq ? FNL_ANSWER_YES : FNL_ANSWER_NO;
	if (pq)
		h->capable = FNL_ANSWER_YES;
	/* The figures of an output in SDR are not taken: Windows fills them in
	 * for a monitor it is not driving in HDR too. */
	if (!advanced) {
		h->headroom = 1.0f;
		return true;
	}
	h->peak_nits  = given(d1.MaxLuminance);
	h->frame_nits = given(d1.MaxFullFrameLuminance);
	h->black_nits = d1.MaxLuminance > 0.0f ? d1.MinLuminance : -1.0f;
	given_xy(h->red, d1.RedPrimary);
	given_xy(h->green, d1.GreenPrimary);
	given_xy(h->blue, d1.BluePrimary);
	given_xy(h->white, d1.WhitePoint);
	if (white > 0.0f) {
		h->white_nits = 80.0f * white;
		h->offered    = true;
		if (h->peak_nits > 0.0f)
			h->headroom = h->peak_nits > h->white_nits
							  ? h->peak_nits / h->white_nits
							  : 1.0f;
	}
	return true;
}

void output_look_end(OutputLook *l)
{
	D3D_RELEASE(l->factory);
	l->monitor = NULL;
}
