/*
 * monapp.c -- the host of waycpugraph, waymemgraph and waynetwork
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "monapp.h"
#include <WINGs/WDockApp.h>
#include "monface.h"
#include "sysmon.h"

#include <errno.h>
#include <signal.h>
#include <WINGs/WUtil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
	MonKind kind;
	SysCpu cpu;
	SysMem mem;
	SysNet net;
	SysProcs procs;
	DockWindow *window;
	unsigned height;	/* the window's, for what it shows */
	void (*middle)(WMScreen *scr);
	/* the question before a program is killed: open, the button lit, the program as it was asked */
	struct {
		int open, focus, pid, count;
		char name[32], error[48];
	} kill;
} mon;

static const struct {
	const char *app, *name, *title, *help;
} kinds[] = {
	{ "waycpugraph", "WayCPUGraph", N_("CPU"),
	  N_("The CPU in the Dock: the total use a while back, a bar for each core, the\n"
	  "total in digits (amber from 60%, red from 85%). A click opens the CPU's\n"
	  "window: its model, load, tasks, uptime and temperature, every core with its\n"
	  "use and clock, and the programs that use the most CPU.") },
	{ "waymemgraph", "WayMemGraph", N_("Memory"),
	  N_("Memory in the Dock: RAM (used, buffers, cache) and swap as bars, used of\n"
	  "all, the use in digits. A click opens the memory's window: every part of\n"
	  "it, swap, the use a while back, and the programs that hold the most.") },
	{ "waynetwork", "WayNetwork", N_("Network"),
	  N_("The network in the Dock: received (cyan) and sent (amber) on the interface\n"
	  "of the default route, their rates, its name. A click opens the network's\n"
	  "window: every interface (state, Wi-Fi network and signal, address, link\n"
	  "speed, traffic now and since boot) and the programs with connections open.\n"
	  "The middle button opens the Network Settings (Wi-Fi, wired, VPN through\n"
	  "NetworkManager's nmcli); --settings [wired|vpn] opens them alone.") },
};

static void read_all(void)
{
	double now = sys_now();
	int open = mon.window && dockwindow_visible(mon.window);

	switch (mon.kind) {
	case MON_CPU:
		sys_cpu_read(&mon.cpu, "");
		break;
	case MON_MEM:
		sys_mem_read(&mon.mem, "");
		break;
	case MON_NET:
		sys_net_read(&mon.net, "", now);
		break;
	}
	/* the programs: only while the window shows them */
	if (open) {
		sys_procs_read(&mon.procs, "", now, mon.kind == MON_NET);
		sys_procs_sort(&mon.procs, mon.kind == MON_CPU ? SYS_BY_CPU : mon.kind == MON_MEM ? SYS_BY_MEM : SYS_BY_NET);
	}
}

static void draw_tile(DockApp *app, Canvas *cv, void *data)
{
	(void)app;
	(void)data;
	switch (mon.kind) {
	case MON_CPU:
		monface_cpu_tile(cv, &mon.cpu);
		break;
	case MON_MEM:
		monface_mem_tile(cv, &mon.mem);
		break;
	case MON_NET:
		monface_net_tile(cv, &mon.net);
		break;
	}
}

static unsigned window_height(void);

/*
 * The height the scale is taken from: what the window was made for, but
 * for the network two interfaces only. Its height follows the interfaces
 * there are (lo, Wi-Fi, wired, bridges...), and a scale from it made the
 * text small whenever there were more of them than room on the screen:
 * those that do not fit are left out instead (the default route's first).
 */
static unsigned reference_height(void)
{
	return mon.kind == MON_NET ? monface_net_height(2) : window_height();
}

/* the scale of what it shows in a window of width x height, at zoom 1 */
static double fit_scale(double width, double height)
{
	double kw = width / MON_WINDOW_WIDTH, kh = height / reference_height();

	return kw < kh ? kw : kh;
}

/* the narrowest and lowest it can be laid out: the programs fewer, the network one interface */
static double min_width(void)
{
	return mon.kind == MON_NET ? MON_NET_MIN_WIDTH : MON_MIN_WIDTH;
}

static double min_height(void)
{
	switch (mon.kind) {
	case MON_CPU:
		return monface_cpu_min_height(&mon.cpu);
	case MON_MEM:
		return monface_mem_min_height();
	default:
		return monface_net_min_height(1);
	}
}

/*
 * The window can be resized and maximized: what it shows is drawn k times
 * larger (the smaller of the two ratios of the window to the size it was
 * made for), the text and the graphs sharp, and fills it as waycalendar's
 * month: the panels widen to the width, the programs take the rest of the
 * height. Ctrl + / Ctrl - / Ctrl 0 make the text larger in the same window,
 * never scrolled: up to where the layout is as narrow and as low as it can
 * be (the programs fewer, their names cut).
 */
static double max_zoom(DockWindow *w, unsigned width, unsigned height, void *data)
{
	double kw = width / min_width(), kh = height / min_height(), max = (kw < kh ? kw : kh) / fit_scale(width, height);

	(void)w;
	(void)data;
	return max > 1 ? max : 1;
}

static void draw_window(DockWindow *w, Canvas *cv, void *data)
{
	double k = fit_scale(cv->width, cv->height) * canvas_zoom(cv);

	(void)w;
	(void)data;
	canvas_clear(cv, look_window());
	monface_programs_room(dockwindow_list_room(w), dockwindow_list_left(w));
	canvas_set_scale(cv, k, 0, 0);
	switch (mon.kind) {
	case MON_CPU:
		monface_cpu_window(cv, &mon.cpu, &mon.procs);
		break;
	case MON_MEM:
		monface_mem_window(cv, &mon.mem, &mon.procs);
		break;
	case MON_NET:
		monface_net_window(cv, &mon.net, &mon.procs);
		break;
	}
	if (mon.kill.open)
		monface_kill_dialog(cv, mon.kill.name, mon.kill.pid, mon.kill.count, mon.kill.focus, mon.kill.error);
	canvas_set_scale(cv, 1, 0, 0);
	{
		const MonList *l = monface_programs();

		dockwindow_set_list(w, l->x, l->y, l->width, l->height, l->first, l->visible, l->total);
	}
}

/* the programs scrolled (the scroller over their list, the wheel) */
static void list_scroll(DockWindow *w, int first, void *data)
{
	(void)data;
	monface_programs_scroll(first);
	dockwindow_redraw(w);
}

static unsigned window_height(void)
{
	switch (mon.kind) {
	case MON_CPU:
		return monface_cpu_height(&mon.cpu);
	case MON_MEM:
		return monface_mem_height();
	default:
		/* room for the interfaces there are, and one more */
		return monface_net_height(mon.net.n + 1 < 6 ? mon.net.n + 1 : 6);
	}
}

/* the row of the chosen program in the list as drawn, -1: none there */
static int chosen_row(void)
{
	const MonList *l = monface_programs();
	int i;

	for (i = 0; i < l->total && i < mon.procs.n; i++)
		if (strcmp(mon.procs.progs[i].name, monface_programs_chosen()) == 0)
			return i;
	return -1;
}

/* chooses the program of a row, the list scrolled to show it */
static void choose_row(DockWindow *w, int row)
{
	const MonList *l = monface_programs();

	if (l->total <= 0)
		return;
	row = row < 0 ? 0 : row >= l->total ? l->total - 1 : row;
	monface_programs_choose(mon.procs.progs[row].name);
	if (row < l->first)
		monface_programs_scroll(row);
	else if (row >= l->first + l->visible)
		monface_programs_scroll(row - l->visible + 1);
	dockwindow_redraw(w);
}

static void kill_ask(DockWindow *w)
{
	int row = chosen_row();
	const SysProg *g;

	if (row < 0)
		return;
	g = &mon.procs.progs[row];
	snprintf(mon.kill.name, sizeof(mon.kill.name), "%s", g->name);
	mon.kill.pid = g->pid;
	mon.kill.count = g->count;
	mon.kill.error[0] = 0;
	mon.kill.focus = 0;
	mon.kill.open = 1;
	dockwindow_redraw(w);
}

/* the answer: Yes kills every process of the program; when none could be, the dialog says why */
static void kill_answer(DockWindow *w, int yes)
{
	if (yes && sys_procs_signal("", mon.kill.name, SIGKILL) < 0 && errno != ESRCH) {
		snprintf(mon.kill.error, sizeof(mon.kill.error), "%s",
			 errno == EPERM ? _("NOT PERMITTED: ANOTHER USER OWNS IT") : strerror(errno));
		mon.kill.focus = 1;
	} else {
		mon.kill.open = 0;
	}
	dockwindow_redraw(w);
}

/*
 * Up, Down, Page Up, Page Down, Home and End choose a program of the list,
 * K asks to kill it. In the question: Left, Right and Tab move between Yes
 * and No, Return answers, Y yes, N or Escape no.
 */
static int window_key(DockWindow *w, unsigned keysym, void *data)
{
	const MonList *l = monface_programs();
	int row = chosen_row(), page = l->visible > 1 ? l->visible - 1 : 1;

	(void)data;
	if (mon.kill.open) {
		switch (keysym) {
		case WK_Left:
		case WK_Right:
		case WK_Tab:
		case WK_ISO_Left_Tab:
			mon.kill.focus = !mon.kill.focus;
			dockwindow_redraw(w);
			break;
		case WK_Return:
		case WK_KP_Enter:
			kill_answer(w, mon.kill.focus == 0);
			break;
		case 'y':
		case 'Y':
			kill_answer(w, 1);
			break;
		case 'n':
		case 'N':
		case WK_Escape:
			kill_answer(w, 0);
			break;
		}
		return 1;
	}
	switch (keysym) {
	case WK_Up:
	case WK_KP_Up:
		choose_row(w, row < 0 ? l->first : row - 1);
		return 1;
	case WK_Down:
	case WK_KP_Down:
		choose_row(w, row < 0 ? l->first : row + 1);
		return 1;
	case WK_Page_Up:
	case WK_KP_Page_Up:
		choose_row(w, (row < 0 ? l->first : row) - page);
		return 1;
	case WK_Page_Down:
	case WK_KP_Page_Down:
		choose_row(w, (row < 0 ? l->first : row) + page);
		return 1;
	case WK_Home:
	case WK_KP_Home:
		choose_row(w, 0);
		return 1;
	case WK_End:
	case WK_KP_End:
		choose_row(w, l->total - 1);
		return 1;
	case 'k':
	case 'K':
		kill_ask(w);
		return 1;
	}
	return 0;
}

/* a click on a program chooses it; in the network window one on an address chooses it (Ctrl C
 * copies it), elsewhere none. With the question open, only its buttons */
static int window_button(DockWindow *w, unsigned button, int x, int y, void *data)
{
	const char *address;
	int row;

	(void)data;
	if (mon.kill.open) {
		row = button == 1 ? monface_kill_button_at(x, y) : -1;
		if (row >= 0)
			kill_answer(w, row == 0);
		return 1;
	}
	if (button != 1)
		return button < 4 || button > 7;	/* the wheel: not taken */
	row = monface_program_at(x, y);
	if (row >= 0 && row < mon.procs.n) {
		monface_programs_choose(mon.procs.progs[row].name);
		dockwindow_redraw(w);
		return 1;
	}
	address = mon.kind == MON_NET ? monface_net_address_at(x, y) : NULL;
	monface_net_choose(address);
	dockwindow_set_selection(w, address);
	dockwindow_redraw(w);
	return 1;
}

static void tile_button(DockApp *app, unsigned button, double x, double y, void *data)
{
	DockWindowSpec spec;

	(void)x;
	(void)y;
	(void)data;
	if (button == 2 && mon.middle) {
		mon.middle(dockapp_screen(app));
		return;
	}
	if (button != 1)
		return;
	if (mon.window == NULL) {
		memset(&spec, 0, sizeof(spec));
		spec.name = kinds[mon.kind].name;
		spec.title = kinds[mon.kind].title;
		spec.width = MON_WINDOW_WIDTH;
		spec.height = mon.height = window_height();
		spec.resizable = 1;
		spec.draw = draw_window;
		spec.max_zoom = max_zoom;
		spec.list_scroll = list_scroll;
		spec.button = window_button;
		spec.key = window_key;
		mon.window = dockwindow_create(app, &spec);
		if (mon.window == NULL)
			return;
	}
	if (dockwindow_visible(mon.window)) {
		dockwindow_hide(mon.window);
		return;
	}
	mon.kill.open = 0;
	dockwindow_show(mon.window);
	/* the programs now, their use from the next read on */
	read_all();
	dockwindow_redraw(mon.window);
}

static void tick(DockApp *app, void *data)
{
	(void)data;
	read_all();
	dockapp_redraw(app);
	if (mon.window && dockwindow_visible(mon.window))
		dockwindow_redraw(mon.window);
}

void monapp_set_middle_click(void (*action)(WMScreen *scr))
{
	mon.middle = action;
}

extern const WMCatalog AppsCatalogs[];

int monapp_run(int argc, char **argv, MonKind kind)
{
	DockAppSpec spec;
	double interval = 1.0;
	int i, j;

	WMAddCatalogs(AppsCatalogs);	/* the texts in the language of the session */
	mon.kind = kind;
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(_("Usage: %s [--interval SECS]\n%s\nIn the window Up and Down (or a click) choose a program, K kills it\n"
			       "(SIGKILL to all its processes, asked first).\n  --interval SECS  how often it reads (1)\n"),
			       kinds[kind].app, _(kinds[kind].help));
			return EXIT_SUCCESS;
		}
		if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) {
			interval = atof(argv[i + 1]);
			if (interval < 0.1)
				interval = 0.1;
			/* consumed: the host does not see them */
			for (j = i; j + 2 <= argc; j++)
				argv[j] = argv[j + 2];
			argc -= 2;
			i--;
			continue;
		}
	}
	/* the first read primes the counters; without them nothing can be shown */
	if ((kind == MON_CPU && !sys_cpu_read(&mon.cpu, "")) || (kind == MON_MEM && !sys_mem_read(&mon.mem, "")) ||
	    (kind == MON_NET && !sys_net_read(&mon.net, "", sys_now()))) {
		fprintf(stderr, _("%s: cannot read /proc (this system has no Linux /proc)\n"), kinds[kind].app);
		return EXIT_FAILURE;
	}
	memset(&spec, 0, sizeof(spec));
	spec.name = kinds[kind].name;
	spec.title = kinds[kind].title;
	spec.draw = draw_tile;
	spec.button = tile_button;
	spec.tick = tick;
	spec.interval_ms = (int)(interval * 1000 + 0.5);
	i = dockapp_run(&argc, argv, &spec);
	sys_procs_free(&mon.procs);
	return i;
}
