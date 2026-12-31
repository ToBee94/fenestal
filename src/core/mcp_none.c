/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 ToBee94
 *
 * In place of mcp.c in a build without the development tools
 * (-DFNL_DEV_TOOLS=OFF): no window has a port, whatever the program or its
 * environment asks for, and the API answers as mcp.c does for such a window.
 */

#include "core/app.h"

#include <ctype.h>

/* Whether `w` is one of the words for no port (want_of() in mcp.c), which
 * gets what it asks for. */
static bool says_off(const char *w)
{
	static const char *const OFF[] = { "", "0", "false", "off", "no" };
	for (size_t i = 0; i < sizeof OFF / sizeof OFF[0]; i++) {
		size_t n = 0;
		while (OFF[i][n] && tolower((unsigned char)w[n]) == OFF[i][n])
			n++;
		if (!OFF[i][n] && !w[n])
			return true;
	}
	return false;
}

/* FNL_MCP is not looked up, so nothing is said of it. A program that asks by
 * its descriptor is told why fnl_mcp_socket() is NULL, at INFO and not as a
 * warning: the one handed to its users may go on asking. */
void mcp_open(App *a, const char *asked)
{
	(void)a;
	if (asked && !says_off(asked))
		fnl_log(FNL_LOG_INFO, "FnlInitDesc::mcp_socket: the library is built "
							  "without the MCP port (FNL_DEV_TOOLS=OFF)");
}

void mcp_close(App *a)
{
	(void)a;
}

void mcp_drain(App *a)
{
	(void)a;
}

void mcp_event_line(const App *a, const char *line, size_t n)
{
	(void)a;
	(void)line;
	(void)n;
}

bool mcp_attached(const App *a)
{
	(void)a;
	return false;
}

void mcp_frame(const App *a, const void *px, int w, int h, size_t pitch,
			   bool bgra)
{
	(void)a;
	(void)px;
	(void)w;
	(void)h;
	(void)pitch;
	(void)bgra;
}

void mcp_frame_declined(const App *a)
{
	(void)a;
}

bool fnl_mcp_add_tool(FnlApp *app, const char *name, const char *description,
					  const char *input_schema, FnlMcpToolFn fn, void *user)
{
	(void)app;
	(void)name;
	(void)description;
	(void)input_schema;
	(void)fn;
	(void)user;
	return false;
}

const char *fnl_mcp_socket(const FnlApp *app)
{
	(void)app;
	return NULL;
}

/* No handler is ever called, so there is no reply to add to. */
void fnl_mcp_reply_text(FnlMcpReply *reply, const char *utf8)
{
	(void)reply;
	(void)utf8;
}

bool fnl_mcp_reply_image(FnlMcpReply *reply, const void *rgba, int width,
						 int height, size_t pitch)
{
	(void)reply;
	(void)rgba;
	(void)width;
	(void)height;
	(void)pitch;
	return false;
}
