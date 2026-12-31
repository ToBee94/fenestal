/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 ToBee94
 */

#version 450
/*
 * --interface's panel: what a program's own interface is hard on a scaled
 * scene with -- lines one pixel of the window wide, straight, slanted and
 * round, and text of a few pixels -- with scene.vert's covering triangle.
 *
 * Laid out in the *window's* pixels (pc.canvas, here the presentable area),
 * whatever it is drawn into: from on_record_window a fragment is one of those
 * pixels, and from on_record, in a scene rendered at half the size, four of
 * them. The coverage of each fragment is counted over 8 by 8 points of it, so
 * the panel is antialiased the same way in both and what differs is the
 * resolution alone.
 */

layout(push_constant) uniform Push {
	vec2  size;      /* the target's resolution, px */
	vec2  jitter;    /* the temporal accumulation's subpixel offset, px */
	vec2  canvas;    /* the presentable area, px: the panel's own units */
	vec2  origin;
	vec4  tint;
	float time;
	float time_bias;
	uint  srgb;      /* nonzero when the surface blends in linear light */
	uint  content;
	vec4  colour;    /* x: SDR white in the target's unit */
} pc;

layout(location = 0) in vec2 v_uv;
/* Premultiplied: the pipeline blends it over what is there. */
layout(location = 0) out vec4 out_color;

const vec2 PANEL = vec2(440.0, 200.0);
const int  GRID  = 8;

/* Five by six, a bit a dot, the top left one the highest of thirty. */
const int  GLYPHS = 21;
const uint FONT[GLYPHS] = uint[GLYPHS](
	0x1d3ae62eu, 0x08c2108eu, 0x1d11111fu, 0x3c17062eu, /* 0 1 2 3 */
	0x04657c42u, 0x3f0f062eu, 0x1d0f462eu, 0x3e111084u, /* 4 5 6 7 */
	0x1d17462eu, 0x1d18bc2eu,                           /* 8 9 */
	0x1d18fe31u, 0x3f0f421fu, 0x3f0f4210u, 0x1c42108eu, /* A E F I */
	0x2108421fu, 0x23bad631u, 0x239ad671u, 0x1f07043eu, /* L M N S */
	0x3e421084u, 0x22a21151u, 0x00000000u);             /* T X space */

/* "FINE LINES SMALL TEXT 0123456789", in the font's numbers. */
const int  CHARS = 32;
const int  TEXT[CHARS] = int[CHARS](
	12, 13, 16, 11, 20, 14, 13, 16, 11, 17, 20, 17, 15, 10, 14, 14, 20,
	18, 11, 19, 18, 20, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9);

bool text_at(vec2 p, float px)
{
	ivec2 d = ivec2(floor(p / px));
	if (d.x < 0 || d.y < 0 || d.y >= 6 || d.x >= CHARS * 6 || d.x % 6 == 5)
		return false;
	uint g = FONT[TEXT[d.x / 6]];
	return (g >> uint(29 - (d.y * 5 + d.x % 6)) & 1u) != 0u;
}

/* Whether the point `p` of the panel is on something bright. */
bool ink(vec2 p)
{
	vec2 e = min(p, PANEL - p);
	if (min(e.x, e.y) < 1.0)
		return true;                                       /* the border */
	if (text_at(p - vec2(16.0, 16.0), 1.0) ||
		text_at(p - vec2(16.0, 32.0), 2.0))
		return true;
	vec2 q = p - vec2(16.0, 60.0);
	if (q.x >= 0.0 && q.y >= 0.0 && q.x < 120.0 && q.y < 120.0)
		return mod(floor(q.x), 6.0) == 0.0 && q.y < 56.0 ||   /* upright */
			   mod(floor(q.y), 6.0) == 0.0 && q.y >= 64.0;    /* level */
	q = p - vec2(156.0, 60.0);
	if (q.x >= 0.0 && q.y >= 0.0 && q.x < 120.0 && q.y < 120.0) {
		/* A fan from the corner, seven lines a pixel wide. */
		for (int i = 0; i < 7; i++) {
			float a = radians(6.0 + 13.0 * float(i));
			if (abs(q.x * sin(a) - q.y * cos(a)) < 0.5 && length(q) < 118.0)
				return true;
		}
		return false;
	}
	float r = length(p - vec2(358.0, 120.0));
	return r < 58.0 && fract(r / 7.0) * 7.0 < 1.0;         /* rings */
}

float enc(float c)
{
	return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

void main()
{
	/* The panel in the middle of the area, on a whole pixel of it. */
	vec2 at   = floor((pc.canvas - PANEL) * 0.5);
	vec2 foot = pc.canvas / pc.size;
	vec2 p    = v_uv * pc.canvas - at - foot * 0.5;
	if (any(lessThan(p, -foot)) || any(greaterThan(p, PANEL + foot)))
		discard;

	float in_n = 0.0, ink_n = 0.0;
	for (int y = 0; y < GRID; y++)
		for (int x = 0; x < GRID; x++) {
			vec2 s = p + foot * (vec2(x, y) + 0.5) / float(GRID);
			if (any(lessThan(s, vec2(0.0))) ||
				any(greaterThanEqual(s, PANEL)))
				continue;
			in_n += 1.0;
			ink_n += ink(s) ? 1.0 : 0.0;
		}
	float cover = in_n / float(GRID * GRID);
	float lit   = in_n > 0.0 ? ink_n / in_n : 0.0;

	/* White at SDR white on a dark wash, which lets a tenth of the scene
	 * through. Encoded where nothing after this will, as scene.frag's is. */
	float c = mix(0.01, 1.0, lit) * pc.colour.x;
	if (pc.srgb == 0u)
		c = enc(c);
	float a = cover * mix(0.9, 1.0, lit);
	out_color = vec4(vec3(c) * a, a);
}
