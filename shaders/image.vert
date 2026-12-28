/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 Janos Sonntag
 */

#version 450
/*
 * One picture, or a part of one, placed: a quad at the caller's rectangle.
 * Its corners come
 * from gl_VertexIndex and the rectangle is a push constant, so an image
 * needs neither a vertex buffer nor an instance buffer -- one draw a call.
 *
 * The corner is the place in the part, and the part's in the image, so the
 * part's row 0 is the rectangle's first row (rect.y), which is how the cover
 * and the glyph atlas read theirs.
 *
 * Two triangles rather than the covering triangle (shaders/fullscreen.vert):
 * the covering triangle's uv runs past the unit square outside the
 * rectangle, and the sampler would smear its clamped edge across whatever
 * the rectangle does not cover. A scissor would stop that but would have to
 * be saved and put back around the draw.
 *
 * `tint` is a colour as the target holds it, and a white one therefore the
 * target's unit for SDR white (FnlColor::sdr_scale): 1 but on a scRGB
 * swapchain, whose 1.0 is 80 nits. It goes to the fragment stage as a flat
 * varying rather than by the push range, which is the vertex stage's alone
 * on every renderer's layout, and the part's bounds go with it: half a texel
 * inside the part, past which a filtered fetch takes in its neighbour.
 *
 * The attribute block must match ImagePush in src/renderer/vulkan/
 * vk_internal.h, which asserts its offsets.
 */

layout(push_constant) uniform Push {
	vec4 rect;            /* x, y, w, h -- pixels */
	vec2 screen;          /* framebuffer size, pixels */
	vec2 edge;            /* half a texel, in uv */
	vec4 src;             /* the part: x, y, w, h -- uv */
	vec4 tint;            /* in the target's units, alpha straight */
} pc;

layout(location = 0) out vec2 v_uv;
layout(location = 1) flat out vec4 v_tint;
layout(location = 2) flat out vec4 v_bounds;

void main()
{
	const vec2 corner[6] = vec2[6](vec2(0.0, 0.0), vec2(1.0, 0.0),
								   vec2(0.0, 1.0), vec2(0.0, 1.0),
								   vec2(1.0, 0.0), vec2(1.0, 1.0));
	vec2 k = corner[gl_VertexIndex];

	v_uv = pc.src.xy + k * pc.src.zw;
	v_tint = pc.tint;
	v_bounds = vec4(pc.src.xy + pc.edge, pc.src.xy + pc.src.zw - pc.edge);
	vec2 px = pc.rect.xy + k * pc.rect.zw;
	gl_Position = vec4(px / pc.screen * 2.0 - 1.0, 0.0, 1.0);
}
