/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 Janos Sonntag
 *
 * The bare machines' matrix for `round`: bare.h says what this is. POSIX's
 * ssh and scp are how a machine is reached; a Windows round drives its own
 * window, so this is empty there.
 */
#include "bare.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)

bool bare_dest(const char *name, char *dest, size_t n)
{
	snprintf(dest, n, "%s", name);
	return false;
}

bool bare_listed(const char *name)
{
	(void)name;
	return false;
}

bool bare_status(const char *name)
{
	(void)name;
	return false;
}

bool bare_stage(const char *name, const char *variant, char *there, size_t n)
{
	(void)name;
	(void)variant;
	(void)there;
	(void)n;
	return false;
}

#else

#include <sys/stat.h>
#include <unistd.h>

#include "mcp_client.h"
#include "platform.h"

/* What differs between the two distributions a machine may run: the
 * package names, how one asks whether a package is there and its version,
 * the paths, and where --setup fetches debug info (bare_driver.py's
 * DISTROS, the part a status and a stage ask). */
typedef struct {
	const char *key;
	const char *has;
	const char *version;
	const char *versions[3]; /* xorg, weston, mesa */
	const char *packages;
	const char *debuginfod;
} Distro;

static const Distro DISTROS[] = {
	{ "debian",
	  "dpkg-query -W -f '${Status}' \"$1\" 2>/dev/null | grep -q 'ok installed'",
	  "dpkg-query -W -f '${Version}' \"$1\" 2>/dev/null",
	  { "xserver-xorg-core", "weston", "mesa-vulkan-drivers" },
	  "xserver-xorg-core xauth x11-xserver-utils libvulkan1 "
	  "mesa-vulkan-drivers vulkan-tools vulkan-validationlayers xclip weston "
	  "xkb-data python3 wine wine64 libxcomposite1 cage grim",
	  "https://debuginfod.debian.net" },
	{ "arch",
	  "pacman -Q \"$1\" >/dev/null 2>&1",
	  "pacman -Q \"$1\" 2>/dev/null | cut -d' ' -f2",
	  { "xorg-server", "weston", "mesa" },
	  "xorg-server xorg-xauth xorg-xrandr xorg-setxkbmap xorg-xkbcomp "
	  "vulkan-icd-loader vulkan-swrast vulkan-tools vulkan-validation-layers "
	  "xclip weston xkeyboard-config python wine libxcomposite cage grim",
	  "https://debuginfod.archlinux.org" },
};

/* The places a round's server and its helpers are, as bare_driver.py has
 * them. */
#define DISPLAY_NO 9
#define VT 7
#define WAYLAND_SOCKET "wayland-fenestal"
#define CAGE_UNIT "fenestal-cage"
#define GPU_DRIVER_THERE "/usr/local/sbin/fenestal-gpu-driver"
#define GPU_DRIVER_SOCKET "/run/fenestal-gpu-driver.sock"
#define GPU_DRIVER_GROUP "fenestal-gpu"
#define DRIVE_DIR "fenestal-drive"
#define WINE_PREFIX "/tmp/fenestal-wine-%s"

/* A string quoted for a shell: single quotes around it, each of its own
 * turned into the `'\''` a single-quoted string takes. */
static void shq(char *out, size_t n, const char *s)
{
	size_t at = 0;
	if (at + 1 < n)
		out[at++] = '\'';
	for (; *s && at + 1 < n; s++) {
		if (*s == '\'') {
			if (at + 4 >= n)
				break;
			memcpy(out + at, "'\\''", 4);
			at += 4;
		} else {
			out[at++] = *s;
		}
	}
	if (at + 1 < n)
		out[at++] = '\'';
	out[at] = '\0';
}

/* A command run on the machine over ssh, its standard output into `out`
 * (grown), the exit status out. False where ssh could not be run. */
static bool ssh_capture(const char *dest, const char *script, Str *out,
						int *rc)
{
	char quoted[8192];
	shq(quoted, sizeof quoted, script);
	char cmd[9000];
	snprintf(cmd, sizeof cmd,
			 "ssh -o BatchMode=yes -o ConnectTimeout=5 %.500s %s", dest,
			 quoted);
	return sh_run(cmd, out, rc);
}

/* DISTROS' entry for a machine: Arch and what is built on it, and Debian for
 * everything else, as distro_of() reads /etc/os-release. */
static const Distro *distro_of(const char *os_release)
{
	/* ID= and ID_LIKE=, every word of them. */
	char  ids[512] = "";
	for (const char *p = os_release; *p;) {
		const bool id_like = !strncmp(p, "ID_LIKE=", 8);
		if (id_like || !strncmp(p, "ID=", 3)) {
			const char *v = p + (id_like ? 8 : 3);
			size_t      len = 0;
			if (*v == '"')
				v++, len = strcspn(v, "\"");
			else
				len = strcspn(v, "\n");
			if (strlen(ids) + len + 2 < sizeof ids) {
				strncat(ids, v, len);
				strcat(ids, " ");
			}
		}
		const char *nl = strchr(p, '\n');
		p = nl ? nl + 1 : p + strlen(p);
	}
	if (strstr(ids, "arch"))
		return &DISTROS[1];
	return &DISTROS[0];
}

/* The `wine`/`libxcomposite` a machine without wine (aarch64) is owed no
 * package for: NOT_OFFERED, applied to the package list. */
static bool wine_offered(const char *arch)
{
	return strcmp(arch, "aarch64") != 0;
}

/* The package list for the machine: DISTROS' own less what its processor's
 * distribution does not offer. */
static void packages_of(const Distro *d, const char *arch, char *out, size_t n)
{
	const bool wine = wine_offered(arch);
	size_t     at   = 0;
	const char *p   = d->packages;
	while (*p && at + 1 < n) {
		const char *e = p;
		while (*e && *e != ' ')
			e++;
		const size_t len = (size_t)(e - p);
		const bool   skip =
			!wine && (!strncmp(p, "wine", 4) || !strncmp(p, "libxcomposite", 13));
		if (!skip && len && at + len + 2 < n) {
			memcpy(out + at, p, len);
			at += len;
			out[at++] = ' ';
		}
		p = *e ? e + 1 : e;
	}
	if (at && out[at - 1] == ' ')
		at--;
	out[at] = '\0';
}

/* ---- the host file ------------------------------------------------------ */

static void hosts_path(char *out, size_t n)
{
	const char *state = getenv("XDG_STATE_HOME");
	const char *home  = getenv("HOME");
	if (state && *state)
		snprintf(out, n, "%s/fenestal/bare-hosts", state);
	else if (home && *home)
		snprintf(out, n, "%s/.local/state/fenestal/bare-hosts", home);
	else
		snprintf(out, n, "bare-hosts");
}

/* The destination a name's entry writes, in `text`, or false. */
static bool filed_dest(const char *text, const char *name, char *dest,
					   size_t n)
{
	size_t nl = strlen(name);
	for (const char *p = text; *p;) {
		const char *e = strchr(p, '\n');
		const char *line_end = e ? e : p + strlen(p);
		/* The comment and the words up to the first. */
		const char *hash = memchr(p, '#', (size_t)(line_end - p));
		const char *word_end = hash ? hash : line_end;
		if ((size_t)(word_end - p) > nl && !strncmp(p, name, nl) &&
			(p[nl] == ' ' || p[nl] == '\t')) {
			const char *q = p + nl;
			while (q < word_end && (*q == ' ' || *q == '\t'))
				q++;
			const char *w = q;
			while (q < word_end && *q != ' ' && *q != '\t')
				q++;
			if (q == w)
				break;
			snprintf(dest, n, "%.*s", (int)(q - w), w);
			return true;
		}
		p = e ? e + 1 : line_end;
	}
	return false;
}

/* The file's text, whole, or "". */
static void read_text(const char *path, char *out, size_t n)
{
	out[0] = '\0';
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	const size_t got = fread(out, 1, n - 1, f);
	out[got] = '\0';
	fclose(f);
}

bool bare_dest(const char *name, char *dest, size_t n)
{
	char file[512];
	hosts_path(file, sizeof file);
	char buf[8192];
	read_text(file, buf, sizeof buf);
	/* FNL_DRIVE_BARE names machines and destinations, comma between; a
	 * name without a destination takes the file's, and one the file does
	 * not have is its own. */
	const char *env = getenv("FNL_DRIVE_BARE");
	if (env && *env) {
		char tmp[8192];
		snprintf(tmp, sizeof tmp, "%s", env);
		for (char *p = tmp; *p;) {
			char *comma = strchr(p, ',');
			char *end   = comma ? comma : p + strlen(p);
			/* The entry's words: name, then maybe a destination (not a
			 * KEY=VALUE). */
			char *q = p;
			while (q < end && (*q == ' ' || *q == '\t'))
				q++;
			char *name_end = q;
			while (name_end < end && *name_end != ' ' && *name_end != '\t')
				name_end++;
			const size_t nl = (size_t)(name_end - q);
			if (nl == strlen(name) && !strncmp(q, name, nl)) {
				char *w = name_end;
				while (w < end && (*w == ' ' || *w == '\t'))
					w++;
				char *we = w;
				while (we < end && *we != ' ' && *we != '\t')
					we++;
				if (we > w && !memchr(w, '=', (size_t)(we - w))) {
					snprintf(dest, n, "%.*s", (int)(we - w), w);
					return true;
				}
				if (filed_dest(buf, name, dest, n))
					return true;
				snprintf(dest, n, "%s", name);
				return true;
			}
			p = comma ? comma + 1 : end;
		}
	}
	if (filed_dest(buf, name, dest, n))
		return true;
	snprintf(dest, n, "%s", name);
	return false;
}

bool bare_listed(const char *name)
{
	char file[512], buf[8192], dest[256];
	hosts_path(file, sizeof file);
	read_text(file, buf, sizeof buf);
	if (filed_dest(buf, name, dest, sizeof dest))
		return true;
	const char *env = getenv("FNL_DRIVE_BARE");
	return env && strstr(env, name) != NULL;
}

/* ---- the status --------------------------------------------------------- */

/* bare_driver.py's FACTS, with ver(), the distro's version command as the
 * function's body, and the three packages it asks after. */
#define FACTS \
	"ver() { %s; }\n" \
	". /etc/os-release; echo \"$PRETTY_NAME, kernel $(uname -r)\"\n" \
	"lscpu | sed -n 's/^Model name: *//p'\n" \
	"lspci | sed -n 's/^.*\\(VGA\\|3D\\|Display\\)[^:]*: //p'\n" \
	"for d in /sys/bus/pci/devices/*; do\n" \
	"    case $(cat $d/class) in 0x03*) ;; *) continue;; esac\n" \
	"    drv=$(readlink $d/driver || echo none)\n" \
	"    echo \"${d##*/}: kernel driver ${drv##*/}\"\n" \
	"done\n" \
	"awk '/^NVRM version/ { for (i = 1; i <= NF; i++) if ($i ~ /^[0-9]+\\./) {\n" \
	"    print \"nvidia \" $i; exit } }' /proc/driver/nvidia/version 2>/dev/null\n" \
	"echo \"xorg $(ver %s), weston $(ver %s), mesa $(ver %s)\"\n" \
	"if command -v vulkaninfo >/dev/null; then\n" \
	"    vulkaninfo --summary 2>/dev/null |\n" \
	"        sed -n 's/^[[:space:]]*deviceName *= */vulkan: /p'\n" \
	"fi\n" \
	"t=$(cat /sys/class/thermal/thermal_zone*/temp 2>/dev/null | sort -n | tail" \
	" -1)\n" \
	"echo \"${t:+$((t / 1000)) C, }up since $(uptime -s)\"\n"

/* bare_driver.py's STATUS, every check it makes of what a round needs. */
#define STATUS \
	"has() { %s; }\n" \
	"for p in %s; do\n" \
	"    has \"$p\" || echo \"missing package: $p\"\n" \
	"done\n" \
	"if test -S /tmp/.X11-unix/X%d; then\n" \
	"    echo \"X server on :%d: up\"\n" \
	"else\n" \
	"    echo \"X server on :%d: down -- --up starts it, and a round does\"\n" \
	"fi\n" \
	"if test -S \"/run/user/$(id -u)/%s\"; then\n" \
	"    echo \"weston on VT %d: up\"\n" \
	"else\n" \
	"    echo \"weston: down -- --weston starts it, and a Wayland round does\"\n" \
	"fi\n" \
	"if %s; then\n" \
	"    if systemctl is-active -q %s; then\n" \
	"        echo \"cage on VT %d: up\"\n" \
	"    else\n" \
	"        echo \"cage: down -- --cage starts it, and a wine round on KMS" \
	" does\"\n" \
	"    fi\n" \
	"    if test -d %s; then\n" \
	"        echo \"wine prefix %s: made\"\n" \
	"    else\n" \
	"        echo \"wine prefix: not made this boot -- a wine round makes it\"\n" \
	"    fi\n" \
	"fi\n" \
	"if grep -qs 0x10de /sys/bus/pci/devices/*/vendor; then\n" \
	"    if ! test -x %s; then\n" \
	"        echo \"no %s, so the library's FNL_GPU_DRIVER moves\" \\\n" \
	"             \"nothing -- --setup\"\n" \
	"    elif ! test -S %s; then\n" \
	"        echo \"no %s, so the library's FNL_GPU_DRIVER moves\" \\\n" \
	"             \"through sudo, and a move cut off leaves no driver --" \
	" --setup\"\n" \
	"    elif ! id -nG | grep -qw %s; then\n" \
	"        echo \"not in group %s, so the library's FNL_GPU_DRIVER\" \\\n" \
	"             \"moves through sudo -- --setup, and a new login\"\n" \
	"    fi\n" \
	"fi\n" \
	"id -nG | grep -qw input ||\n" \
	"    echo \"not in group input, so the KMS backend reads no device --" \
	" --setup\"\n" \
	"test -e /dev/uinput ||\n" \
	"    echo \"no /dev/uinput, so a Wayland or KMS round has no hands --" \
	" --setup\"\n" \
	"command -v weston-screenshooter >/dev/null ||\n" \
	"    echo \"no weston-screenshooter, so a Wayland round takes no picture\"\n" \
	"if pgrep -x 'xfwm4|openbox|mutter|kwin_x11|i3|fluxbox|twm|xfce4-session' \\\n" \
	"        >/dev/null; then\n" \
	"    echo \"a window manager is running, which this machine is for having" \
	" none\"\n" \
	"fi\n"

/* bare_driver.py's DEBUGINFO: a build id from each Vulkan driver, layer and
 * glvnd EGL vendor, and whether its debug info is where a checker looks. */
static const char *DEBUGINFO =
	"import glob, json, os, struct, sys, urllib.request\n"
	"mode, server = sys.argv[1], sys.argv[2]\n"
	"CLOSED = (\"libGLX_nvidia.\", \"libEGL_nvidia.\")\n"
	"DIRS = (\"/usr/lib\", \"/usr/lib/x86_64-linux-gnu\","
	" \"/usr/lib/aarch64-linux-gnu\")\n"
	"def build_id(path):\n"
	"    f = open(path, \"rb\"); d = f.read(); f.close()\n"
	"    i = d.find(b\"GNU\\0\")\n"
	"    while i >= 12:\n"
	"        namesz, descsz, typ = struct.unpack(\"<III\", d[i - 12:i])\n"
	"        if typ == 3 and namesz == 4:\n"
	"            return d[i + 4:i + 4 + descsz].hex()\n"
	"        i = d.find(b\"GNU\\0\", i + 1)\n"
	"    return None\n"
	"libs = set()\n"
	"for pattern, key in ((\"/usr/share/vulkan/icd.d/*.json\", \"ICD\"),\n"
	"                     (\"/usr/share/vulkan/explicit_layer.d/*.json\","
	" \"layer\"),\n"
	"                     (\"/usr/share/glvnd/egl_vendor.d/*.json\", \"ICD\")):\n"
	"    for manifest in glob.glob(pattern):\n"
	"        try: lib = json.load(open(manifest))[key][\"library_path\"]\n"
	"        except Exception: continue\n"
	"        for d in (\"\",) + DIRS:\n"
	"            p = os.path.join(d, lib) if d else lib\n"
	"            if os.path.isabs(p) and os.path.exists(p):\n"
	"                libs.add(os.path.realpath(p)); break\n"
	"for d in DIRS:\n"
	"    libs.update(os.path.realpath(p) for p in glob.glob(os.path.join(d,"
	" \"libgallium*.so\")))\n"
	"for lib in sorted(libs):\n"
	"    if os.path.basename(lib).startswith(CLOSED):\n"
	"        if mode == \"check\":\n"
	"            print(\"%s is closed: no debug info anywhere, so a checker"
	" names no frame in it\" % os.path.basename(lib))\n"
	"        continue\n"
	"    bid = build_id(lib)\n"
	"    if not bid: continue\n"
	"    dst = \"/usr/lib/debug/.build-id/%s/%s.debug\" % (bid[:2], bid[2:])\n"
	"    if os.path.exists(dst): continue\n"
	"    if mode == \"check\":\n"
	"        print(\"no debug info for %s, so a checker names no frame in it --"
	" --setup\" % os.path.basename(lib))\n"
	"        continue\n";

/* Print `text` one indented line a line, skipping blank ones, as
 * bare_driver.py prints a script's answer. */
static void print_indented(const char *text)
{
	for (const char *p = text; *p;) {
		const char *e = strchr(p, '\n');
		const size_t len = e ? (size_t)(e - p) : strlen(p);
		if (len && !(len == 1 && p[0] == '\r'))
			printf("  %.*s\n", (int)len, p);
		p = e ? e + 1 : p + strlen(p);
	}
}

/* `text` with its trailing newlines taken off, into `out`. */
static const char *trimmed(const char *text, char *out, size_t n)
{
	size_t len = strlen(text);
	while (len && (text[len - 1] == '\n' || text[len - 1] == '\r'))
		len--;
	if (len >= n)
		len = n - 1;
	memcpy(out, text, len);
	out[len] = '\0';
	return out;
}

/* The debug-info check: the script above piped to python3 on the machine. */
static void print_debuginfo(const char *dest, const char *server)
{
	char tmp[] = "/tmp/fnl-debuginfo-XXXXXX";
	const int fd = mkstemp(tmp);
	if (fd < 0)
		return;
	FILE *f = fdopen(fd, "w");
	if (!f) {
		close(fd);
		remove(tmp);
		return;
	}
	fputs(DEBUGINFO, f);
	fclose(f);
	char cmd[1200];
	snprintf(cmd, sizeof cmd,
			 "ssh -o BatchMode=yes -o ConnectTimeout=5 %.500s "
			 "'python3 - check %.200s' < %s 2>/dev/null",
			 dest, server, tmp);
	FILE *pr = popen(cmd, "r");
	if (pr) {
		char  line[1024];
		while (fgets(line, sizeof line, pr))
			print_indented(line);
		pclose(pr);
	}
	remove(tmp);
}

bool bare_status(const char *name)
{
	char dest[256];
	const bool listed = bare_dest(name, dest, sizeof dest);
	printf("%s, as %s\n", name, dest);

	Str os = { 0 }, arch = { 0 }, uid = { 0 };
	int rc = -1;
	if (!ssh_capture(dest, "cat /etc/os-release", &os, &rc) || rc != 0) {
		fprintf(stderr, "status: %s: cannot reach it\n", name);
		str_free(&os);
		return false;
	}
	if (!ssh_capture(dest, "uname -m", &arch, &rc) || rc != 0) {
		fprintf(stderr, "status: %s: no uname -m\n", name);
		str_free(&os);
		str_free(&arch);
		return false;
	}
	if (!ssh_capture(dest, "id -u", &uid, &rc) || rc != 0) {
		fprintf(stderr, "status: %s: no id -u\n", name);
		str_free(&os);
		str_free(&arch);
		return false;
	}
	char a[64], u[64];
	trimmed(arch.p ? arch.p : "", a, sizeof a);
	trimmed(uid.p ? uid.p : "", u, sizeof u);
	str_free(&arch);
	str_free(&uid);
	const Distro *d = distro_of(os.p ? os.p : "");
	str_free(&os);

	/* FACTS. */
	{
		char script[4096];
		snprintf(script, sizeof script, FACTS, d->version, d->versions[0],
				 d->versions[1], d->versions[2]);
		Str out = { 0 };
		if (ssh_capture(dest, script, &out, &rc) && rc == 0)
			print_indented(out.p ? out.p : "");
		str_free(&out);
	}
	/* STATUS. */
	{
		char pkgs[1024], prefix[256], script[8192];
		packages_of(d, a, pkgs, sizeof pkgs);
		snprintf(prefix, sizeof prefix, WINE_PREFIX, u);
		const char *wine = wine_offered(a) ? "command -v wine" : "false";
		snprintf(script, sizeof script, STATUS, d->has, pkgs, DISPLAY_NO,
				 DISPLAY_NO, DISPLAY_NO, WAYLAND_SOCKET, VT, wine, CAGE_UNIT,
				 VT, prefix, prefix, GPU_DRIVER_THERE, GPU_DRIVER_THERE,
				 GPU_DRIVER_SOCKET, GPU_DRIVER_SOCKET, GPU_DRIVER_GROUP,
				 GPU_DRIVER_GROUP);
		Str out = { 0 };
		if (ssh_capture(dest, script, &out, &rc) && rc == 0)
			print_indented(out.p ? out.p : "");
		str_free(&out);
	}
	print_debuginfo(dest, d->debuginfod);
	printf("  a round drives it without being told: %s\n",
		   (listed || bare_listed(name))
			   ? "yes"
			   : "no -- --setup writes it into the host file");
	return true;
}

/* ---- staging ------------------------------------------------------------ */

/* ELF's e_machine of `path`, or 0 where it is not ELF. */
static unsigned elf_machine(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	unsigned char head[20];
	const size_t  n = fread(head, 1, sizeof head, f);
	fclose(f);
	if (n < 20 || memcmp(head, "\x7f" "ELF", 4) != 0)
		return 0;
	return (unsigned)head[18] | (unsigned)head[19] << 8;
}

/* The tree a processor's Linux programs come from, and ELF's e_machine for
 * it: TREES in bare_driver.py. */
static const char *tree_for(const char *arch, unsigned *machine)
{
	if (!strcmp(arch, "aarch64")) {
		*machine = 0xB7;
		return "linux-arm64";
	}
	*machine = 0x3E;
	return "linux";
}

bool bare_stage(const char *name, const char *variant, char *there, size_t n)
{
	char dest[256];
	bare_dest(name, dest, sizeof dest);

	Str arch = { 0 }, home = { 0 };
	int rc = -1;
	if (!ssh_capture(dest, "uname -m", &arch, &rc) || rc != 0) {
		fprintf(stderr, "stage: %s: cannot reach it\n", name);
		return false;
	}
	if (!ssh_capture(dest, "echo $HOME", &home, &rc) || rc != 0) {
		fprintf(stderr, "stage: %s: no $HOME\n", name);
		str_free(&arch);
		return false;
	}
	char a[64], h[512];
	trimmed(arch.p ? arch.p : "", a, sizeof a);
	trimmed(home.p ? home.p : "", h, sizeof h);
	str_free(&arch);
	str_free(&home);

	unsigned     want = 0;
	const char  *tree = tree_for(a, &want);

	/* This program's own directory is build/<tree>/<variant>/; three
	 * levels up is the tree, and the program to send is the target tree's
	 * beside it. */
	char self[1024];
	if (!pf_self_dir(self, sizeof self)) {
		fprintf(stderr, "stage: cannot find this program's directory\n");
		return false;
	}
	char root[1024];
	snprintf(root, sizeof root, "%.1000s/../../..", self);
	char exe[1200];
	snprintf(exe, sizeof exe, "%s/build/%s/%s/fenestal-testbed", root, tree,
			 variant);
	FILE *probe = fopen(exe, "rb");
	if (!probe) {
		fprintf(stderr,
				"stage: no %s -- ./build.sh %s %s (the %s machine's tree)\n",
				exe, tree, variant, a);
		return false;
	}
	fclose(probe);
	const unsigned got = elf_machine(exe);
	if (got && got != want) {
		fprintf(stderr,
				"stage: %s is built for machine %#x and %s is %s: it takes "
				"the %s tree's\n",
				exe, got, name, a, tree);
		return false;
	}

	/* The directory there: <home>/fenestal-drive/<tree>-<variant>/, and the
	 * program under it. */
	char dst[1200];
	snprintf(dst, sizeof dst, "%s/%s/%s-%s", h, DRIVE_DIR, tree, variant);
	char mk[1400];
	snprintf(mk, sizeof mk, "mkdir -p '%s'", dst);
	Str o = { 0 };
	ssh_capture(dest, mk, &o, &rc);
	str_free(&o);
	if (rc != 0) {
		fprintf(stderr, "stage: %s: cannot make %s\n", name, dst);
		return false;
	}
	char scp[3200];
	snprintf(scp, sizeof scp,
			 "scp -q -o BatchMode=yes -o ConnectTimeout=5 '%.1200s' "
			 "'%.500s:%.1200s/'", exe, dest, dst);
	const bool sent = sh_run(scp, &o, &rc) && rc == 0;
	str_free(&o);
	if (!sent) {
		fprintf(stderr, "stage: %s: copying %s failed\n", name, exe);
		return false;
	}
	snprintf(there, n, "%s/fenestal-testbed", dst);

	/* The suppressions a checker reads, and the runtime it links, this
	 * desktop's own copy: the instrumentation and the runtime are one
	 * compiler's, and the machine's distribution ships another's. A program
	 * of another processor gets no runtime sent -- the copies beside this
	 * host's cross compiler are not the machine's either, and ldd there
	 * says when the machine has not got one (bare_driver.install()). */
	char supp[2][1200];
	int  ns = 0;
	snprintf(supp[ns++], sizeof supp[0], "%.1000s/lsan.supp", root);
	snprintf(supp[ns++], sizeof supp[0], "%.1000s/tsan.supp", root);
	char scp_supp[4400];
	snprintf(scp_supp, sizeof scp_supp,
			 "scp -q -o BatchMode=yes -o ConnectTimeout=5 "
			 "'%.1100s' '%.1100s' '%.500s:%.1100s/' 2>/dev/null",
			 supp[0], supp[1], dest, dst);
	sh_run(scp_supp, &o, &rc);
	str_free(&o);
	if (!strcmp(variant, "asan") || !strcmp(variant, "tsan")) {
		char host[64];
		const char *h_arch = "";
		{
			Str u = { 0 };
			int r = -1;
			if (sh_run("uname -m", &u, &r) && u.p) {
				trimmed(u.p, host, sizeof host);
				h_arch = host;
			}
			str_free(&u);
		}
		if (!strcmp(h_arch, a)) {
			/* The runtimes `exe` links, by soname, and this host's copy
			 * of each from its own compiler. */
			Str need = { 0 };
			int r = -1;
			char dyn[1300];
			snprintf(dyn, sizeof dyn,
					 "readelf -d '%.1100s' 2>/dev/null | "
					 "grep -oE 'lib(asan|tsan|ubsan|lsan)\\.so\\.[0-9]+' | "
					 "sort -u", exe);
			if (sh_run(dyn, &need, &r) && need.p) {
				for (char *line = need.p; *line;) {
					char *nl = strchr(line, '\n');
					if (nl)
						*nl = '\0';
					if (*line) {
						char find[256], path[1024];
						Str  where = { 0 };
						snprintf(find, sizeof find,
								 "gcc -print-file-name='%.120s' 2>/dev/null",
								 line);
						int fr = -1;
						if (sh_run(find, &where, &fr) && where.p) {
							trimmed(where.p, path, sizeof path);
							if (path[0] == '/' && access(path, R_OK) == 0) {
								char rt_scp[2600];
								snprintf(rt_scp, sizeof rt_scp,
										 "scp -q -o BatchMode=yes "
										 "'%.1000s' '%.500s:%.1100s/'",
										 path, dest, dst);
								Str ro = { 0 };
								int rr = -1;
								sh_run(rt_scp, &ro, &rr);
								str_free(&ro);
							}
						}
						str_free(&where);
					}
					line = nl ? nl + 1 : line + strlen(line);
				}
			}
			str_free(&need);
		}
	}

	/* It links there: the same ldd the program will be run under. */
	char ldd[1600];
	snprintf(ldd, sizeof ldd, "ldd '%s' 2>&1", there);
	Str out = { 0 };
	const bool asked = ssh_capture(dest, ldd, &out, &rc);
	if (asked && out.p && strstr(out.p, "not found")) {
		fprintf(stderr, "stage: %s has not got a library %s links:\n%s", name,
				exe, out.p);
		str_free(&out);
		return false;
	}
	str_free(&out);
	printf("stage: %s -> %s\n", exe, there);
	return true;
}

#endif /* !_WIN32 */
