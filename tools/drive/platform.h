/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 Janos Sonntag
 *
 * The platform a round's tool stands on: the socket, the process it starts,
 * its own directory and the log's. Every tool here is one program on both
 * systems, and only these differ -- Windows' names (closesocket,
 * TerminateProcess, WaitForSingleObject, GetModuleFileName), POSIX's
 * (close, kill/waitpid, readlink). `mcp_client.h` carries Sock and ProcId,
 * which both systems spell their own way.
 *
 * Static inline, so each tool that includes it gets the one copy it uses and
 * nothing is exported: these are not the library's, and the tools link
 * nothing.
 */
#ifndef FNL_DRIVE_PLATFORM_H
#define FNL_DRIVE_PLATFORM_H

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <afunix.h>
#include <windows.h>
#include <direct.h>
#else
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

#include "mcp_client.h"

/* ---- a descriptor ------------------------------------------------------- */

static inline long pf_write(Sock fd, const void *p, size_t n)
{
#if defined(_WIN32)
	return (long)send(fd, (const char *)p, (int)n, 0);
#else
	return (long)write(fd, p, n);
#endif
}

static inline long pf_read(Sock fd, void *p, size_t n)
{
#if defined(_WIN32)
	return (long)recv(fd, (char *)p, (int)n, 0);
#else
	return (long)read(fd, p, n);
#endif
}

static inline void pf_close(Sock fd)
{
#if defined(_WIN32)
	closesocket(fd);
#else
	close(fd);
#endif
}

static inline bool pf_sock_bad(Sock s)
{
#if defined(_WIN32)
	return s == INVALID_SOCKET;
#else
	return s < 0;
#endif
}

/* One socket polled: a count of ready descriptors, or 0 on timeout. */
static inline int pf_poll(struct pollfd *pfd, int n, int ms)
{
#if defined(_WIN32)
	return WSAPoll(pfd, (ULONG)n, ms);
#else
	return poll(pfd, (nfds_t)n, ms);
#endif
}

/* ---- a process ---------------------------------------------------------- */

static inline void pf_proc_end(ProcId pid)
{
#if defined(_WIN32)
	HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)pid);
	if (h) {
		TerminateProcess(h, 1);
		CloseHandle(h);
	}
#else
	kill(pid, SIGTERM);
#endif
}

/* Wait for a program, and its exit status: a tool that runs one and reads
 * what it made wants the code as well as the wait. */
static inline int pf_proc_wait(ProcId pid)
{
#if defined(_WIN32)
	HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
						   FALSE, (DWORD)pid);
	if (!h)
		return -1;
	int code = -1;
	if (WaitForSingleObject(h, 120000) == WAIT_OBJECT_0) {
		DWORD c = 0;
		if (GetExitCodeProcess(h, &c))
			code = (int)c;
	}
	CloseHandle(h);
	return code;
#else
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

/* Whether a program has ended, and its status. */
static inline bool pf_proc_ended(ProcId pid, int *rc)
{
#if defined(_WIN32)
	HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
						   FALSE, (DWORD)pid);
	if (!h)
		return false;
	bool ended = false;
	if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) {
		DWORD code = 0;
		if (GetExitCodeProcess(h, &code) && rc)
			*rc = (int)code;
		ended = true;
	}
	CloseHandle(h);
	return ended;
#else
	int status = 0;
	if (waitpid(pid, &status, WNOHANG) != pid)
		return false;
	if (rc)
		*rc = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	return true;
#endif
}

/* ---- this program's own directory, and a directory it writes ------------ */

static inline bool pf_self_dir(char *out, size_t n)
{
#if defined(_WIN32)
	char self[1024];
	if (!GetModuleFileNameA(NULL, self, sizeof self))
		return false;
	char *slash = strrchr(self, '\\');
	if (!slash)
		slash = strrchr(self, '/');
	if (!slash)
		return false;
	*slash = '\0';
	snprintf(out, n, "%s", self);
	return true;
#else
	char          self[1024];
	const ssize_t sl = readlink("/proc/self/exe", self, sizeof self - 1);
	if (sl <= 0)
		return false;
	self[sl]    = '\0';
	char *slash = strrchr(self, '/');
	if (!slash)
		return false;
	*slash = '\0';
	snprintf(out, n, "%s", self);
	return true;
#endif
}

/* The separator this system joins a directory and a name with. */
#if defined(_WIN32)
#define PF_SEP '\\'
#define PF_SUFFIX ".exe"
#else
#define PF_SEP '/'
#define PF_SUFFIX ""
#endif

static inline bool pf_mkdir(const char *path)
{
#if defined(_WIN32)
	return _mkdir(path) == 0 || errno == EEXIST;
#else
	return mkdir(path, S_IRWXU) == 0 || errno == EEXIST;
#endif
}

/* Every directory on the way to `path`, as `mkdir -p` makes them: a state
 * directory's bench/ is two levels below the home, and one `mkdir` is not
 * enough. */
static inline void pf_mkdir_p(const char *path)
{
	char work[1024];
	snprintf(work, sizeof work, "%s", path);
	for (char *p = work + 1; *p; p++)
		if (*p == '/' || *p == '\\') {
			const char keep = *p;
			*p             = '\0';
			pf_mkdir(work);
			*p = keep;
		}
	pf_mkdir(work);
}

/* The directory part of a path, made: what a log's directory wants before
 * the file is written. */
static inline void pf_mkdir_of(const char *path)
{
	char  dir[1024];
	char *slash;
	snprintf(dir, sizeof dir, "%s", path);
	slash = strrchr(dir, PF_SEP);
	if (slash) {
		*slash = '\0';
		pf_mkdir_p(dir);
	}
}

#endif /* FNL_DRIVE_PLATFORM_H */
