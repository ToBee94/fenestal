/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 Janos Sonntag
 *
 * The Win32-to-Vulkan bridge: the one file that sees both this window server
 * and the graphics API.
 */

#define VK_USE_PLATFORM_WIN32_KHR

#include "core/app.h"
#include "core/renderer.h"

#include "renderer/vulkan/vk_internal.h"

#include "backend/win32/win32_state.h"

#include <vulkan/vulkan_win32.h>

/* The surface's, required. */
static const char *const *instance_extensions(uint32_t *count,
											  uint32_t *required)
{
	static const char *const EXTS[] = {
		VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
	};
	*required = 1;
	*count = 1;
	return EXTS;
}

/* Built into a local and assigned only on success: Vulkan leaves the output
 * handle undefined on failure, and recover_from_loss() comes back to retry. */
static FnlResult create_surface(App *a)
{
	VkWin32SurfaceCreateInfoKHR ci = {
		.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
		.hinstance = a->backend_state->instance,
		.hwnd      = win32_present_hwnd(a->backend_state),
	};
	VkSurfaceKHR s = VK_NULL_HANDLE;
	/* Asked of the instance: vk_fns.h sees no window server's header. */
	PFN_vkCreateWin32SurfaceKHR make = (PFN_vkCreateWin32SurfaceKHR)
		vkGetInstanceProcAddr(VK(a)->instance, "vkCreateWin32SurfaceKHR");
	if (!make)
		return fnl_fail(FNL_ERR_NO_DEVICE, "the Vulkan loader has no "
						"vkCreateWin32SurfaceKHR");
	VK_TRY(make(VK(a)->instance, &ci, NULL, &s));
	VK(a)->vk_surface = s;
	return FNL_OK;
}

static bool presents(App *a, VkInstance inst, VkPhysicalDevice dev,
					 uint32_t family)
{
	(void)a;
	PFN_vkGetPhysicalDeviceWin32PresentationSupportKHR ask =
		(PFN_vkGetPhysicalDeviceWin32PresentationSupportKHR)
			vkGetInstanceProcAddr(
				inst,
				"vkGetPhysicalDeviceWin32PresentationSupportKHR");
	return ask && ask(dev, family);
}

/* What Windows says of the monitor, by way of DXGI: a Vulkan surface lists
 * the pairs it presents and says nothing of what shows them. The desktop
 * shows PQ's nits as they stand, beside SDR windows at the user's white, so
 * the frames' SDR white is put there; and a monitor with HDR off is given
 * SDR, as Direct3D 12 gives it (d3d_bridge_swapchain()), whether or not the
 * driver lists the pair for it. */
static bool output_moved(App *a)
{
	OutputLook *l = &VK(a)->output;
	void *mon     = MonitorFromWindow(win32_present_hwnd(a->backend_state),
									  MONITOR_DEFAULTTOPRIMARY);
	if (!output_look_stale(l, mon))
		return false;
	FnlOutputHdr h;
	/* A PQ swapchain refused on the monitor as it was may be had on it as it
	 * is now. Not where nothing was seen: with no factory to ask, the look
	 * is stale again at once, and the swapchain would be asked for at every
	 * frame. */
	if (output_look(l, mon, &h))
		VK(a)->pq_refused = false;
	VK(a)->output_sdr = h.enabled != FNL_ANSWER_UNKNOWN && !h.offered;
	const float white = h.white_nits > 0.0f ? h.white_nits : PQ_WHITE_NITS;
	if (white != a->pq_white) {
		a->pq_white = white;
		a->record_gen++;
	}
	app_publish_peak(a, h.headroom > 0.0f ? h.headroom : PEAK_ASSUMED);
	app_publish_output_hdr(a, &h);
	return true;
}

static void output_end(App *a)
{
	output_look_end(&VK(a)->output);
}

const VkBridge vk_bridge_win32 = {
	.backend            = BACKEND_WIN32,
	.instance_extensions = instance_extensions,
	.create_surface      = create_surface,
	.presents            = presents,
	.output_moved        = output_moved,
	.output_end          = output_end,
};
