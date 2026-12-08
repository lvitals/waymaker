/*
 * audio.c -- the sound of the system through pactl (WAudio.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* posix_openpt, grantpt, unlockpt, ptsname: pactl subscribe on a terminal */
#include "WINGs/WAudio.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

/* --- JSON, as much as pactl writes ----------------------------------------- */

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct JNode {
	JType type;
	double num;
	char *str;	/* J_STR */
	char *key;	/* a member of an object */
	struct JNode *child, *next;
} JNode;

typedef struct {
	const char *s;
	int depth;
} JParser;

static void j_free(JNode *n)
{
	while (n) {
		JNode *next = n->next;

		j_free(n->child);
		free(n->str);
		free(n->key);
		free(n);
		n = next;
	}
}

static void skip_space(JParser *p)
{
	while (*p->s && isspace((unsigned char)*p->s))
		p->s++;
}

static void put_utf8(char **o, unsigned c)
{
	if (c < 0x80) {
		*(*o)++ = (char)c;
	} else if (c < 0x800) {
		*(*o)++ = (char)(0xc0 | c >> 6);
		*(*o)++ = (char)(0x80 | (c & 0x3f));
	} else {
		*(*o)++ = (char)(0xe0 | c >> 12);
		*(*o)++ = (char)(0x80 | (c >> 6 & 0x3f));
		*(*o)++ = (char)(0x80 | (c & 0x3f));
	}
}

static char *j_string(JParser *p)
{
	const char *s = p->s + 1, *end = s;
	char *out, *o;

	/* to the closing quote: decoded, the string is never longer than written */
	while (*end && *end != '"')
		end += end[0] == '\\' && end[1] ? 2 : 1;
	out = o = malloc((size_t)(end - s) + 1);
	if (out == NULL)
		return NULL;
	while (*s && *s != '"') {
		if (*s != '\\') {
			*o++ = *s++;
			continue;
		}
		s++;
		switch (*s) {
		case 'n': *o++ = '\n'; break;
		case 't': *o++ = '\t'; break;
		case 'r': *o++ = '\r'; break;
		case 'b': *o++ = '\b'; break;
		case 'f': *o++ = '\f'; break;
		case 'u': {
			unsigned c = 0;
			int i;

			for (i = 1; i <= 4 && isxdigit((unsigned char)s[i]); i++)
				c = c * 16 + (unsigned)(isdigit((unsigned char)s[i]) ? s[i] - '0' : (tolower((unsigned char)s[i]) - 'a' + 10));
			put_utf8(&o, c);
			s += i - 1;
			break;
		}
		case 0:
			s--;
			break;
		default: *o++ = *s; break;
		}
		s++;
	}
	*o = 0;
	p->s = *s == '"' ? s + 1 : s;
	return out;
}

static JNode *j_value(JParser *p)
{
	JNode *n;

	skip_space(p);
	if (*p->s == 0 || ++p->depth > 64)
		return NULL;
	n = calloc(1, sizeof(*n));
	if (n == NULL)
		return NULL;
	if (*p->s == '{' || *p->s == '[') {
		char close = *p->s == '{' ? '}' : ']';
		JNode **tail = &n->child;

		n->type = close == '}' ? J_OBJ : J_ARR;
		p->s++;
		for (;;) {
			char *key = NULL;
			JNode *v;

			skip_space(p);
			if (*p->s == close) {
				p->s++;
				break;
			}
			if (*p->s == 0)
				break;
			if (n->type == J_OBJ) {
				if (*p->s != '"')
					break;
				key = j_string(p);
				skip_space(p);
				if (*p->s == ':')
					p->s++;
			}
			v = j_value(p);
			if (v == NULL) {
				free(key);
				break;
			}
			v->key = key;
			*tail = v;
			tail = &v->next;
			skip_space(p);
			if (*p->s == ',')
				p->s++;
		}
	} else if (*p->s == '"') {
		n->type = J_STR;
		n->str = j_string(p);
	} else if (strncmp(p->s, "true", 4) == 0 || strncmp(p->s, "false", 5) == 0) {
		n->type = J_BOOL;
		n->num = *p->s == 't';
		p->s += *p->s == 't' ? 4 : 5;
	} else if (strncmp(p->s, "null", 4) == 0) {
		p->s += 4;
	} else {
		char *end;

		n->type = J_NUM;
		n->num = strtod(p->s, &end);
		if (end == p->s) {
			free(n);
			p->depth--;
			return NULL;
		}
		p->s = end;
	}
	p->depth--;
	return n;
}

static JNode *j_parse(const char *text)
{
	JParser p;

	if (text == NULL)
		return NULL;
	p.s = text;
	p.depth = 0;
	return j_value(&p);
}

static const JNode *j_get(const JNode *obj, const char *key)
{
	const JNode *c;

	if (obj == NULL || obj->type != J_OBJ)
		return NULL;
	for (c = obj->child; c; c = c->next)
		if (c->key && strcmp(c->key, key) == 0)
			return c;
	return NULL;
}

static const char *j_str(const JNode *obj, const char *key, const char *fallback)
{
	const JNode *v = j_get(obj, key);

	return v && v->type == J_STR && v->str ? v->str : fallback;
}

static double j_num(const JNode *obj, const char *key, double fallback)
{
	const JNode *v = j_get(obj, key);

	if (v && v->type == J_NUM)
		return v->num;
	if (v && v->type == J_STR && v->str)
		return atof(v->str);
	return fallback;
}

static int j_bool(const JNode *obj, const char *key)
{
	const JNode *v = j_get(obj, key);

	return v && ((v->type == J_BOOL && v->num != 0) || (v->type == J_STR && v->str && strcmp(v->str, "yes") == 0));
}

/* --- the model ------------------------------------------------------------ */

void audio_ascii(char *out, size_t size, const char *in)
{
	/* Latin-1 letters 0xC0-0xFF by their base letter */
	static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
	const unsigned char *s = (const unsigned char *)in;
	size_t n = 0;

	if (size == 0)
		return;
	while (*s && n + 1 < size) {
		if (*s < 0x80) {
			out[n++] = (char)*s++;
		} else if (*s == 0xc3 && s[1] >= 0x80 && s[1] <= 0xbf) {
			out[n++] = latin[s[1] - 0x80];
			s += 2;
		} else {
			/* another character: one '?' for all its bytes */
			out[n++] = '?';
			for (s++; (*s & 0xc0) == 0x80; s++)
				;
		}
	}
	out[n] = 0;
}

/* the loudest channel, in % */
static int volume_of(const JNode *obj)
{
	const JNode *vol = j_get(obj, "volume"), *c;
	double max = 0;

	if (vol == NULL)
		return 0;
	for (c = vol->child; c; c = c->next)
		if (j_num(c, "value", 0) > max)
			max = j_num(c, "value", 0);
	return (int)(max * 100.0 / 65536.0 + 0.5);
}

static int monitor(const char *name)
{
	size_t n = strlen(name);

	return n > 8 && strcmp(name + n - 8, ".monitor") == 0;
}

static int devices(const char *json, AudioDevice *out, int max, const char *defName, int skipMonitors)
{
	JNode *root = j_parse(json);
	const JNode *d;
	int n = 0;

	if (root == NULL)
		return 0;
	for (d = root->type == J_ARR ? root->child : NULL; d && n < max; d = d->next) {
		const char *name = j_str(d, "name", "");

		if (*name == 0 || (skipMonitors && monitor(name)))
			continue;
		memset(&out[n], 0, sizeof(out[n]));
		out[n].index = (int)j_num(d, "index", -1);
		snprintf(out[n].name, sizeof(out[n].name), "%s", name);
		snprintf(out[n].desc, sizeof(out[n].desc), "%s", j_str(d, "description", name));
		out[n].volume = volume_of(d);
		out[n].mute = j_bool(d, "mute");
		out[n].isDefault = defName && strcmp(name, defName) == 0;
		{
			double b = j_num(d, "balance", 0);

			out[n].balance = (int)(b * 100 + (b < 0 ? -0.5 : 0.5));
		}
		snprintf(out[n].channelMap, sizeof(out[n].channelMap), "%s", j_str(d, "channel_map", ""));
		out[n].card = (int)j_num(j_get(d, "properties"), "device.id", -1);
		n++;
	}
	j_free(root);
	return n;
}

static int streams(const char *json, AudioStream *out, int max, const char *deviceKey)
{
	JNode *root = j_parse(json);
	const JNode *d;
	int n = 0;

	if (root == NULL)
		return 0;
	for (d = root->type == J_ARR ? root->child : NULL; d && n < max; d = d->next) {
		const JNode *props = j_get(d, "properties");
		const char *app = j_str(props, "application.name", j_str(props, "application.process.binary", "?"));

		/* the level meters of mixers are not programs playing */
		if (strcmp(j_str(props, "media.name", ""), "Peak detect") == 0)
			continue;
		memset(&out[n], 0, sizeof(out[n]));
		out[n].index = (int)j_num(d, "index", -1);
		snprintf(out[n].app, sizeof(out[n].app), "%s", app);
		snprintf(out[n].media, sizeof(out[n].media), "%s", j_str(props, "media.name", ""));
		out[n].volume = volume_of(d);
		out[n].mute = j_bool(d, "mute");
		out[n].device = (int)j_num(d, deviceKey, -1);
		snprintf(out[n].icon, sizeof(out[n].icon), "%s", j_str(props, "application.icon_name", ""));
		snprintf(out[n].binary, sizeof(out[n].binary), "%s", j_str(props, "application.process.binary", ""));
		snprintf(out[n].role, sizeof(out[n].role), "%s", j_str(props, "media.role", ""));
		snprintf(out[n].file, sizeof(out[n].file), "%s", j_str(props, "media.filename", ""));
		snprintf(out[n].speaker, sizeof(out[n].speaker), "%s", j_str(props, "waymaker.speaker", ""));
		n++;
	}
	j_free(root);
	return n;
}

void audio_parse(AudioState *s, const char *info, const char *sinks, const char *sources, const char *playing,
		 const char *recording)
{
	JNode *i = j_parse(info);

	s->defSink[0] = s->defSource[0] = 0;
	if (i) {
		snprintf(s->defSink, sizeof(s->defSink), "%s", j_str(i, "default_sink_name", ""));
		snprintf(s->defSource, sizeof(s->defSource), "%s", j_str(i, "default_source_name", ""));
		j_free(i);
	}
	s->nsinks = devices(sinks, s->sinks, AUDIO_MAX_DEVICES, s->defSink, 0);
	s->nsources = devices(sources, s->sources, AUDIO_MAX_DEVICES, s->defSource, 1);
	s->nplays = streams(playing, s->plays, AUDIO_MAX_STREAMS, "sink");
	s->nrecs = streams(recording, s->recs, AUDIO_MAX_STREAMS, "source");
	s->ok = info != NULL;
}

void audio_parse_cards(AudioState *s, const char *json)
{
	JNode *root = j_parse(json);
	const JNode *c, *p;

	s->ncards = 0;
	if (root == NULL)
		return;
	for (c = root->type == J_ARR ? root->child : NULL; c && s->ncards < AUDIO_MAX_CARDS; c = c->next) {
		AudioCard *card = &s->cards[s->ncards];
		const JNode *props = j_get(c, "properties"), *profiles = j_get(c, "profiles");
		const char *name = j_str(c, "name", "");

		if (*name == 0)
			continue;
		memset(card, 0, sizeof(*card));
		card->id = (int)j_num(props, "object.id", j_num(c, "index", -1));
		snprintf(card->name, sizeof(card->name), "%s", name);
		snprintf(card->desc, sizeof(card->desc), "%s", j_str(props, "device.description", name));
		snprintf(card->active, sizeof(card->active), "%s", j_str(c, "active_profile", ""));
		for (p = profiles && profiles->type == J_OBJ ? profiles->child : NULL;
		     p && card->nprofiles < AUDIO_MAX_PROFILES; p = p->next) {
			AudioProfile *pr = &card->profiles[card->nprofiles];

			if (p->key == NULL || p->type != J_OBJ)
				continue;
			snprintf(pr->name, sizeof(pr->name), "%s", p->key);
			snprintf(pr->desc, sizeof(pr->desc), "%s", j_str(p, "description", p->key));
			pr->available = j_get(p, "available") ? j_bool(p, "available") : 1;
			pr->sinks = (int)j_num(p, "sinks", 0);
			pr->sources = (int)j_num(p, "sources", 0);
			card->nprofiles++;
		}
		s->ncards++;
	}
	j_free(root);
}

const AudioCard *audio_card_of(const AudioState *s, const AudioDevice *d)
{
	int i;

	for (i = 0; d && d->card >= 0 && i < s->ncards; i++)
		if (s->cards[i].id == d->card)
			return &s->cards[i];
	return NULL;
}

int audio_profile_index(const AudioCard *c, const char *name)
{
	int i;

	for (i = 0; c && name && i < c->nprofiles; i++)
		if (strcmp(c->profiles[i].name, name) == 0)
			return i;
	return -1;
}

/* a channel of the left (-1), of the right (1), of neither (0): "front-left", "rear-right", "aux0" */
static int side_of(const char *channel, size_t n)
{
	char c[48];

	snprintf(c, sizeof(c), "%.*s", (int)(n < sizeof(c) ? n : sizeof(c) - 1), channel);
	if (strstr(c, "left"))
		return -1;
	if (strstr(c, "right"))
		return 1;
	return 0;
}

int audio_channel_volumes(const char *channelMap, int percent, int balance, char out[][12], int max)
{
	const char *p = channelMap ? channelMap : "";
	int n = 0;

	if (balance < -100)
		balance = -100;
	if (balance > 100)
		balance = 100;
	if (percent < 0)
		percent = 0;
	while (*p && n < max) {
		size_t len = strcspn(p, ",");
		int side = side_of(p, len), v = percent;

		/* the other side of the balance lowered: right of a balance to the left */
		if ((side > 0 && balance < 0) || (side < 0 && balance > 0))
			v = percent * (100 - (balance < 0 ? -balance : balance)) / 100;
		snprintf(out[n++], 12, "%d%%", v);
		p += len;
		if (*p == ',')
			p++;
	}
	return n;
}

const AudioDevice *audio_default(const AudioState *s, AudioKind kind)
{
	const AudioDevice *d = kind == AUDIO_OUTPUT ? s->sinks : s->sources;
	int n = kind == AUDIO_OUTPUT ? s->nsinks : s->nsources, i;

	for (i = 0; i < n; i++)
		if (d[i].isDefault)
			return &d[i];
	return n ? &d[0] : NULL;
}

/* --- pactl ----------------------------------------------------------------- */

/* in the child: numbers with a decimal point, whatever the locale */
static void child_env(void)
{
	unsetenv("LC_ALL");
	setenv("LC_NUMERIC", "C", 1);
}

/* runs pactl with args, its output in a new string (NULL: it failed) */
static char *pactl_read(const char *const *args)
{
	char *argv[16], *buf = NULL;
	size_t len = 0, cap = 0;
	int fd[2], status, i;
	pid_t pid;

	argv[0] = "pactl";
	for (i = 0; args[i] && i < 14; i++)
		argv[i + 1] = (char *)args[i];
	argv[i + 1] = NULL;
	if (pipe(fd) != 0)
		return NULL;
	pid = fork();
	if (pid < 0) {
		close(fd[0]);
		close(fd[1]);
		return NULL;
	}
	if (pid == 0) {
		int null = open("/dev/null", O_WRONLY);

		dup2(fd[1], 1);
		if (null >= 0)
			dup2(null, 2);
		close(fd[0]);
		close(fd[1]);
		child_env();
		execvp("pactl", argv);
		_exit(127);
	}
	close(fd[1]);
	for (;;) {
		ssize_t r;

		if (len + 4096 + 1 > cap) {
			char *b = realloc(buf, cap = cap ? cap * 2 : 16384);

			if (b == NULL)
				break;
			buf = b;
		}
		r = read(fd[0], buf + len, cap - len - 1);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		len += (size_t)r;
	}
	close(fd[0]);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (buf == NULL || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		free(buf);
		return NULL;
	}
	buf[len] = 0;
	return buf;
}

static int pactl_run(const char *const *args)
{
	char *out = pactl_read(args);

	free(out);
	return out != NULL;
}

int audio_read(AudioState *s, int withStreams)
{
	static const char *const info[] = { "-f", "json", "info", NULL };
	static const char *const sinks[] = { "-f", "json", "list", "sinks", NULL };
	static const char *const sources[] = { "-f", "json", "list", "sources", NULL };
	static const char *const playing[] = { "-f", "json", "list", "sink-inputs", NULL };
	static const char *const recording[] = { "-f", "json", "list", "source-outputs", NULL };
	char *i = pactl_read(info), *a = NULL, *b = NULL, *c = NULL, *d = NULL;

	if (i) {
		a = pactl_read(sinks);
		b = pactl_read(sources);
		if (withStreams) {
			c = pactl_read(playing);
			d = pactl_read(recording);
		}
	}
	audio_parse(s, i, a, b, c, d);
	free(i);
	free(a);
	free(b);
	free(c);
	free(d);
	return s->ok;
}

int audio_read_cards(AudioState *s)
{
	static const char *const cards[] = { "-f", "json", "list", "cards", NULL };
	char *c = pactl_read(cards);

	audio_parse_cards(s, c);
	free(c);
	return c != NULL;
}

int audio_set_volume(AudioKind kind, const char *name, int percent)
{
	char v[16];
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-volume" : "set-source-volume", name, v, NULL };

	snprintf(v, sizeof(v), "%d%%", percent < 0 ? 0 : percent > 150 ? 150 : percent);
	return pactl_run(args);
}

int audio_set_mute(AudioKind kind, const char *name, int mute)
{
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-mute" : "set-source-mute", name, mute ? "1" : "0", NULL };

	return pactl_run(args);
}

int audio_set_profile(const char *card, const char *profile)
{
	const char *args[] = { "set-card-profile", card, profile, NULL };

	return pactl_run(args);
}

int audio_set_volume_balance(AudioKind kind, const AudioDevice *d, int percent, int balance)
{
	char volumes[12][12];
	const char *args[16];
	int n = audio_channel_volumes(d->channelMap, percent > 150 ? 150 : percent, balance, volumes, 12), i;

	if (n <= 1)
		return audio_set_volume(kind, d->name, percent);
	args[0] = kind == AUDIO_OUTPUT ? "set-sink-volume" : "set-source-volume";
	args[1] = d->name;
	for (i = 0; i < n; i++)
		args[2 + i] = volumes[i];
	args[2 + n] = NULL;
	return pactl_run(args);
}

int audio_toggle_mute(AudioKind kind, const char *name)
{
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-mute" : "set-source-mute", name, "toggle", NULL };

	return pactl_run(args);
}

int audio_set_default(AudioKind kind, const char *name)
{
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-default-sink" : "set-default-source", name, NULL };

	return pactl_run(args);
}

int audio_set_stream_volume(AudioKind kind, int index, int percent)
{
	char i[16], v[16];
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-input-volume" : "set-source-output-volume", i, v, NULL };

	snprintf(i, sizeof(i), "%d", index);
	snprintf(v, sizeof(v), "%d%%", percent < 0 ? 0 : percent > 150 ? 150 : percent);
	return pactl_run(args);
}

int audio_toggle_stream_mute(AudioKind kind, int index)
{
	char i[16];
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-input-mute" : "set-source-output-mute", i, "toggle",
		NULL };

	snprintf(i, sizeof(i), "%d", index);
	return pactl_run(args);
}

int audio_move_stream(AudioKind kind, int index, int deviceIndex)
{
	char i[16], d[16];
	const char *args[] = { kind == AUDIO_OUTPUT ? "move-sink-input" : "move-source-output", i, d, NULL };

	snprintf(i, sizeof(i), "%d", index);
	snprintf(d, sizeof(d), "%d", deviceIndex);
	return pactl_run(args);
}

/* --- pactl subscribe --------------------------------------------------------- */

static pid_t subscriber = -1;
static int subscriberFd = -1;
static char subscriberLine[256];	/* what came of the line being written */
static size_t subscriberLen;

/*
 * pactl subscribe writes on a terminal of its own (a pseudo-terminal): on a
 * pipe its lines would wait in its buffer, 4 KB of them, before coming
 */
int audio_subscribe(void)
{
	char *argv[] = { "pactl", "subscribe", NULL };
	const char *slave;
	int master;

	if (subscriber > 0)
		return subscriberFd;
	master = posix_openpt(O_RDWR | O_NOCTTY);
	if (master < 0)
		return -1;
	if (grantpt(master) != 0 || unlockpt(master) != 0 || (slave = ptsname(master)) == NULL) {
		close(master);
		return -1;
	}
	subscriber = fork();
	if (subscriber < 0) {
		close(master);
		return -1;
	}
	if (subscriber == 0) {
		int null = open("/dev/null", O_WRONLY), fd;
		struct termios t;

		setsid();
		fd = open(slave, O_RDWR);
		if (fd < 0)
			_exit(127);
		/* the lines as written: no carriage return added, nothing echoed */
		if (tcgetattr(fd, &t) == 0) {
			t.c_oflag &= ~(tcflag_t)OPOST;
			t.c_lflag &= ~(tcflag_t)(ECHO | ICANON);
			tcsetattr(fd, TCSANOW, &t);
		}
		dup2(fd, 1);
		if (null >= 0)
			dup2(null, 2);
		close(fd);
		close(master);
		child_env();
		execvp("pactl", argv);
		_exit(127);
	}
	fcntl(master, F_SETFL, fcntl(master, F_GETFL) | O_NONBLOCK);
	fcntl(master, F_SETFD, FD_CLOEXEC);
	subscriberFd = master;
	subscriberLen = 0;
	return subscriberFd;
}

int audio_event_shown(const char *line)
{
	static const char *const shown[] = { "sink", "source", "sink-input", "source-output", "card", "server" };
	const char *on = line ? strstr(line, " on ") : NULL;
	size_t i, n;

	if (on == NULL)
		return 0;
	on += 4;
	n = strcspn(on, " \r\n");
	for (i = 0; i < sizeof(shown) / sizeof(shown[0]); i++)
		if (strlen(shown[i]) == n && strncmp(on, shown[i], n) == 0)
			return 1;
	return 0;
}

int audio_subscribe_read(void)
{
	char buf[4096];
	ssize_t r, i;
	int shown = 0;

	if (subscriberFd < 0)
		return -1;
	while ((r = read(subscriberFd, buf, sizeof(buf))) > 0)
		for (i = 0; i < r; i++) {
			if (buf[i] != '\n') {
				if (subscriberLen < sizeof(subscriberLine) - 1)
					subscriberLine[subscriberLen++] = buf[i];
				continue;
			}
			subscriberLine[subscriberLen] = 0;
			shown |= audio_event_shown(subscriberLine);
			subscriberLen = 0;
		}
	/* the end of pactl: nothing more (a terminal says it with EIO) */
	if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
		return -1;
	return shown;
}

void audio_subscribe_stop(void)
{
	if (subscriber > 0) {
		kill(subscriber, SIGTERM);
		waitpid(subscriber, NULL, 0);
	}
	if (subscriberFd >= 0)
		close(subscriberFd);
	subscriber = -1;
	subscriberFd = -1;
	subscriberLen = 0;
}

/* --- the level of an input: parec ----------------------------------------------- */

static pid_t meter = -1;
static int meterFd = -1;

int audio_meter_start(const char *source)
{
	char device[200];
	char *argv[] = { "parec", "--raw", "--format=u8", "--channels=1", "--rate=8000", "--latency-msec=30",
			 "--stream-name=Peak detect", device, NULL };
	int fd[2];

	audio_meter_stop();
	if (source == NULL || *source == 0)
		return -1;
	snprintf(device, sizeof(device), "--device=%s", source);
	if (pipe(fd) != 0)
		return -1;
	meter = fork();
	if (meter < 0) {
		close(fd[0]);
		close(fd[1]);
		return -1;
	}
	if (meter == 0) {
		int null = open("/dev/null", O_WRONLY);

		dup2(fd[1], 1);
		if (null >= 0)
			dup2(null, 2);
		close(fd[0]);
		close(fd[1]);
		child_env();
		execvp("parec", argv);
		_exit(127);
	}
	close(fd[1]);
	fcntl(fd[0], F_SETFL, fcntl(fd[0], F_GETFL) | O_NONBLOCK);
	fcntl(fd[0], F_SETFD, FD_CLOEXEC);
	meterFd = fd[0];
	return meterFd;
}

/* unsigned 8 bit: silence is 128 */
int audio_meter_level(const unsigned char *samples, size_t n)
{
	int peak = 0;
	size_t i;

	for (i = 0; i < n; i++) {
		int v = samples[i] >= 128 ? samples[i] - 128 : 128 - samples[i];

		if (v > peak)
			peak = v;
	}
	return peak >= 128 ? 100 : peak * 100 / 128;
}

void audio_meter_stop(void)
{
	if (meter > 0) {
		kill(meter, SIGTERM);
		while (waitpid(meter, NULL, 0) < 0 && errno == EINTR)
			;
	}
	if (meterFd >= 0)
		close(meterFd);
	meter = -1;
	meterFd = -1;
}
