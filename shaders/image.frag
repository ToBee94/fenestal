/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 Janos Sonntag
 */

#version 450
/*
 * A caller's picture or a part of it, one texel fetch a pixel, times a tint.
 *
 * The format is RGBA8, not premultiplied (FNL_IMAGE_RGBA8), so the straight
 * alpha is what the pipeline blends "over" with (make_overlay_pipeline()).
 * The sampler filters and clamps; on an _SRGB surface the image's format is
 * _SRGB too, so the hardware decodes each texel to linear before the blend
 * and the framebuffer re-encodes on write, as shaders/blit.frag does.
 *
 * The vertex stage is shaders/image.vert. The fetch is held half a texel
 * inside the part, where the filter still weighs that part's texels alone:
 * what lies beside it in an atlas is another picture. For a whole image that
 * is where the sampler's own clamp holds it. The tint's white puts the
 * picture's at the desktop's SDR white, as the chrome's is.
 */

layout(set = 0, binding = 0) uniform sampler2D u_image;

layout(location = 0) in  vec2 v_uv;
layout(location = 1) flat in vec4 v_tint;
layout(location = 2) flat in vec4 v_bounds;
layout(location = 0) out vec4 out_color;

void main()
{
	/* Not clamp(), which is undefined where its bounds cross: those of a part
	 * one texel wide are one place worked out twice, and the rounding may
	 * leave them the wrong way round. */
	const vec2 uv = min(max(v_uv, v_bounds.xy), v_bounds.zw);
	out_color = texture(u_image, uv) * v_tint;
}
