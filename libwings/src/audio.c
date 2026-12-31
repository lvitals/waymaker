/*
 * audio.c -- the sound of the system through pactl (WAudio.h); on FreeBSD
 * without a sound server, OSS's mixers and virtual_oss
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700	/* posix_openpt, grantpt, unlockpt, ptsname: pactl subscribe on a terminal */
#ifdef __FreeBSD__
#undef _XOPEN_SOURCE	/* sysctl's and OSS's types are BSD's, hidden under POSIX alone */
#undef _POSIX_C_SOURCE
#define HAVE_OSS 1
#endif
#include "WINGs/WAudio.h"
#include "WINGs/WCmdRun.h"
#include "WINGs/WUtil.h"

#include <ctype.h>
#include <math.h>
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
#ifdef HAVE_OSS
#include <sys/ioctl.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/soundcard.h>
#include <paths.h>
#if defined(__has_include)
#if __has_include(<virtual_oss.h>)
#include <virtual_oss.h>	/* its control device: FreeBSD's base since 15, a port before */
#define HAVE_VIRTUAL_OSS 1
#endif
#endif

static int use_oss(void);
static void oss_choose(int serverAnswered);
static int oss_read(AudioState *s);
static void oss_streams(AudioState *s);
static int oss_stream_device(AudioKind kind, int pid, int percent, int toggleMute);
static int oss_set_volume(AudioKind kind, const char *name, int percent, int balance);
static int oss_set_mute(AudioKind kind, const char *name, int mute);
static int oss_set_default(AudioKind kind, const char *name);
static int oss_meter_start(const char *source, pid_t *child);
#endif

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
	char *i, *a = NULL, *b = NULL, *c = NULL, *d = NULL;

	i = pactl_read(info);
#ifdef HAVE_OSS
	/* a sound server that answers (PulseAudio, PipeWire's pulse), else OSS: chosen at each reading */
	oss_choose(i != NULL);
	if (use_oss()) {
		free(i);
		if (oss_read(s) && withStreams)
			oss_streams(s);
		return s->ok;
	}
#endif
	if (i != NULL) {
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
	char *c;

#ifdef HAVE_OSS
	if (use_oss()) {
		s->ncards = 0;	/* OSS has no profiles to choose */
		return 1;
	}
#endif
	c = pactl_read(cards);
	audio_parse_cards(s, c);
	free(c);
	return c != NULL;
}

int audio_set_volume(AudioKind kind, const char *name, int percent)
{
#ifdef HAVE_OSS
	if (use_oss())
		return oss_set_volume(kind, name, percent, 0);
#endif
	char v[16];
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-volume" : "set-source-volume", name, v, NULL };

	snprintf(v, sizeof(v), "%d%%", percent < 0 ? 0 : percent > 150 ? 150 : percent);
	return pactl_run(args);
}

int audio_set_mute(AudioKind kind, const char *name, int mute)
{
#ifdef HAVE_OSS
	if (use_oss())
		return oss_set_mute(kind, name, mute != 0);
#endif
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-mute" : "set-source-mute", name, mute ? "1" : "0", NULL };

	return pactl_run(args);
}

int audio_set_profile(const char *card, const char *profile)
{
#ifdef HAVE_OSS
	if (use_oss())
		return 0;	/* none */
#endif
	const char *args[] = { "set-card-profile", card, profile, NULL };

	return pactl_run(args);
}

int audio_set_volume_balance(AudioKind kind, const AudioDevice *d, int percent, int balance)
{
#ifdef HAVE_OSS
	if (use_oss())
		return oss_set_volume(kind, d->name, percent, balance);
#endif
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
#ifdef HAVE_OSS
	if (use_oss())
		return oss_set_mute(kind, name, -1);
#endif
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-mute" : "set-source-mute", name, "toggle", NULL };

	return pactl_run(args);
}

int audio_set_default(AudioKind kind, const char *name)
{
#ifdef HAVE_OSS
	if (use_oss())
		return oss_set_default(kind, name);
#endif
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-default-sink" : "set-default-source", name, NULL };

	return pactl_run(args);
}

int audio_set_stream_volume(AudioKind kind, int index, int percent)
{
#ifdef HAVE_OSS
	if (use_oss())
		return oss_stream_device(kind, index, percent, 0);	/* none of its own: its device's */
#endif
	char i[16], v[16];
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-input-volume" : "set-source-output-volume", i, v, NULL };

	snprintf(i, sizeof(i), "%d", index);
	snprintf(v, sizeof(v), "%d%%", percent < 0 ? 0 : percent > 150 ? 150 : percent);
	return pactl_run(args);
}

int audio_toggle_stream_mute(AudioKind kind, int index)
{
#ifdef HAVE_OSS
	if (use_oss())
		return oss_stream_device(kind, index, -1, 1);
#endif
	char i[16];
	const char *args[] = { kind == AUDIO_OUTPUT ? "set-sink-input-mute" : "set-source-output-mute", i, "toggle",
		NULL };

	snprintf(i, sizeof(i), "%d", index);
	return pactl_run(args);
}

int audio_move_stream(AudioKind kind, int index, int deviceIndex)
{
#ifdef HAVE_OSS
	if (use_oss())
		return 0;
#endif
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
#ifdef HAVE_OSS
	if (use_oss())
		return -1;	/* nothing tells: read again now and then */
#endif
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

/* parec of a source, one channel: its output to read, -1 when it cannot start */
static int record(const char *source, const char *format, int rate)
{
	char device[240], rateArg[32];
	char *argv[] = { "parec", "--raw", (char *)format, "--channels=1", rateArg, "--latency-msec=30",
			 "--stream-name=Peak detect", device, NULL };
	int fd[2];

	snprintf(device, sizeof(device), "--device=%s", source);
	snprintf(rateArg, sizeof(rateArg), "--rate=%d", rate);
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

int audio_meter_start(const char *source)
{
	audio_meter_stop();
	if (source == NULL || *source == 0)
		return -1;
#ifdef HAVE_OSS
	if (use_oss())
		return meterFd = oss_meter_start(source, &meter);
#endif
	return record(source, "--format=u8", AUDIO_METER_RATE);
}

int audio_wave_start(const char *sink)
{
	char monitorName[200];

	audio_meter_stop();
	if (sink == NULL || *sink == 0)
		return -1;
#ifdef HAVE_OSS
	if (use_oss())
		return -1;	/* OSS has no monitor of an output */
#endif
	snprintf(monitorName, sizeof(monitorName), "%s.monitor", sink);
	return record(monitorName, "--format=s16ne", AUDIO_WAVE_RATE);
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

#define METER_BLOCK (AUDIO_METER_RATE / 100)	/* 10 ms */
#define METER_RISE 0.10		/* seconds: up quickly */
#define METER_FALL 0.60		/* down slowly */
#define METER_STILL 2		/* percent: less than that is no change */

int audio_meter_follow(AudioMeter *m, const unsigned char *samples, size_t n)
{
	int level = 0;

	while (n > 0) {
		size_t count = n < METER_BLOCK ? n : METER_BLOCK, i;
		double sum = 0, power, t;

		for (i = 0; i < count; i++) {
			double v = (samples[i] - 128) / 128.0;

			sum += v * v;
		}
		power = 2 * sum / (double)count;	/* a tone as loud as can be: 1 */
		t = power > m->power ? METER_RISE : METER_FALL;
		m->power += (power - m->power) * (1 - exp(-(double)count / AUDIO_METER_RATE / t));
		samples += count;
		n -= count;
	}
	if (m->power > 0)
		level = (int)((10 * log10(m->power) / AUDIO_METER_RANGE + 1) * 100 + 0.5);
	level = level < 0 ? 0 : level > 100 ? 100 : level;
	if (level == 0 || level == 100 || abs(level - m->shown) >= METER_STILL)
		m->shown = level;
	return m->shown;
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

/* --- FreeBSD without a sound server: OSS, its mixers and virtual_oss ------------ */

#ifdef HAVE_OSS
/*
 * Every pcm device of sndstat is an output (play) and an input (rec), as
 * it can; the volume, the balance and the mute are its mixer's (vol for
 * the output; rec, else igain or mic, for the input). The default is the
 * device virtual_oss(8) plays to and records from when it runs (programs
 * play to its dsp), asked of and changed through its control device; else
 * the system's, hw.snd.default_unit. No programs playing, no cards: OSS
 * has neither.
 */
#define OSS_SNDSTAT _PATH_DEV "sndstat"
#define OSS_DSP _PATH_DEV "dsp"
#define OSS_MIXER _PATH_DEV "mixer"
#define OSS_PCM "pcm"	/* sndstat's name of a device: pcm0 is dsp0 and mixer0 */

static int oss_active = -1;

/* the changes go where the last reading came from; before any, to OSS when no sound server answers */
static void oss_choose(int serverAnswered)
{
	oss_active = !serverAnswered && access(OSS_SNDSTAT, R_OK) == 0;
}

static int use_oss(void)
{
	if (oss_active < 0) {
		static const char *const info[] = { "info", NULL };
		char *answer = cmd_have("pactl") ? pactl_read(info) : NULL;

		oss_choose(answer != NULL);
		free(answer);
	}
	return oss_active;
}

/* the unit of "pcm3" or of its device ("/dev/dsp3"), -1 none */
static int oss_unit(const char *name)
{
	const char *p = name;

	if (strncmp(p, OSS_PCM, strlen(OSS_PCM)) == 0)
		p += strlen(OSS_PCM);
	else if (strncmp(p, OSS_DSP, strlen(OSS_DSP)) == 0)
		p += strlen(OSS_DSP);
	else
		return -1;
	return isdigit((unsigned char)*p) ? atoi(p) : -1;
}

/* virtual_oss running: its control device (open), its dsp, the units it plays to and records from */
typedef struct {
	int ctl;
	char dsp[64];
	int play, rec;
} VirtualOss;

static void voss_close(VirtualOss *v)
{
	if (v->ctl >= 0)
		close(v->ctl);
	v->ctl = -1;
}

#ifdef HAVE_VIRTUAL_OSS
/* the devices of an instance as it was started: -t its control device, -d its dsp, named under /dev */
static int voss_devices(pid_t pid, char *ctl, size_t ctlSize, char *dsp, size_t dspSize)
{
	int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ARGS, (int)pid };
	char args[1024], *a, *end;
	size_t len = sizeof(args) - 1;

	ctl[0] = dsp[0] = 0;
	if (sysctl(mib, 4, args, &len, NULL, 0) != 0)
		return 0;
	args[len] = 0;
	/* one after the other, each ended by a NUL */
	for (a = args, end = args + len; a < end; a += strlen(a) + 1) {
		const char *next = a + strlen(a) + 1;

		if (next >= end)
			break;
		if (strcmp(a, "-t") == 0 && ctl[0] == 0)
			snprintf(ctl, ctlSize, "%s%s", next[0] == '/' ? "" : _PATH_DEV, next);
		else if (strcmp(a, "-d") == 0 && dsp[0] == 0)
			snprintf(dsp, dspSize, "%s%s", next[0] == '/' ? "" : _PATH_DEV, next);
	}
	return ctl[0] != 0;
}

static int voss_find(VirtualOss *v)
{
	int mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC }, n, i;
	size_t len = 0;
	struct kinfo_proc *procs;

	v->ctl = v->play = v->rec = -1;
	v->dsp[0] = 0;
	if (sysctl(mib, 3, NULL, &len, NULL, 0) != 0 || (procs = malloc(len += len / 8)) == NULL)
		return 0;
	if (sysctl(mib, 3, procs, &len, NULL, 0) != 0)
		len = 0;
	n = (int)(len / sizeof(*procs));
	for (i = 0; i < n && v->ctl < 0; i++) {
		char ctl[64];
		struct virtual_oss_system_info info;
		int version = 0;

		if (strcmp(procs[i].ki_comm, "virtual_oss") != 0 ||
		    !voss_devices(procs[i].ki_pid, ctl, sizeof(ctl), v->dsp, sizeof(v->dsp)))
			continue;
		if ((v->ctl = open(ctl, O_RDWR | O_CLOEXEC)) < 0)
			continue;
		memset(&info, 0, sizeof(info));
		if (ioctl(v->ctl, VIRTUAL_OSS_GET_VERSION, &version) != 0 || version != VIRTUAL_OSS_VERSION ||
		    ioctl(v->ctl, VIRTUAL_OSS_GET_SYSTEM_INFO, &info) != 0) {
			voss_close(v);
			continue;
		}
		/* what it sends to (tx) and takes from (rx) */
		v->play = oss_unit(info.tx_device_name);
		v->rec = oss_unit(info.rx_device_name);
	}
	free(procs);
	return v->ctl >= 0;
}

/* the device it plays to (-P) or records from (-R), as virtual_oss_cmd tells it */
static int voss_use(VirtualOss *v, AudioKind kind, int unit)
{
	char options[VIRTUAL_OSS_OPTIONS_MAX];

	snprintf(options, sizeof(options), "%s %s%d", kind == AUDIO_OUTPUT ? "-P" : "-R", OSS_DSP, unit);
	return ioctl(v->ctl, VIRTUAL_OSS_ADD_OPTIONS, options) == 0;
}
#else
static int voss_find(VirtualOss *v)
{
	v->ctl = v->play = v->rec = -1;
	v->dsp[0] = 0;
	return 0;
}

static int voss_use(VirtualOss *v, AudioKind kind, int unit)
{
	(void)v;
	(void)kind;
	(void)unit;
	return 0;
}
#endif

/* the mixer's level of a channel: left and right in percent; 0 when it has none */
static int oss_level(int fd, int dev, int *left, int *right)
{
	int mask = 0, v = 0;

	if (ioctl(fd, SOUND_MIXER_READ_DEVMASK, &mask) != 0 || !(mask & (1 << dev)) ||
	    ioctl(fd, MIXER_READ(dev), &v) != 0)
		return 0;
	*left = v & 0x7f;
	*right = (v >> 8) & 0x7f;
	return 1;
}

/* the channel of a kind on that mixer: the output's volume, the input's recording level */
static int oss_channel(int fd, AudioKind kind)
{
	static const int out[] = { SOUND_MIXER_VOLUME, SOUND_MIXER_PCM, -1 };
	static const int in[] = { SOUND_MIXER_RECLEV, SOUND_MIXER_IGAIN, SOUND_MIXER_MIC, -1 };
	const int *c = kind == AUDIO_OUTPUT ? out : in;
	int mask = 0;

	if (ioctl(fd, SOUND_MIXER_READ_DEVMASK, &mask) != 0)
		return -1;
	for (; *c >= 0; c++)
		if (mask & (1 << *c))
			return *c;
	return -1;
}

static int oss_mixer(int unit)
{
	char path[32];

	snprintf(path, sizeof(path), "%s%d", OSS_MIXER, unit);
	return open(path, O_RDWR | O_CLOEXEC);
}

static void oss_device(AudioDevice *d, int unit, const char *desc, AudioKind kind, int isDefault)
{
	int fd = oss_mixer(unit), dev, l = 0, r = 0, muted = 0;

	memset(d, 0, sizeof(*d));
	d->index = unit;
	snprintf(d->name, sizeof(d->name), "%s%d", OSS_PCM, unit);
	snprintf(d->desc, sizeof(d->desc), "%s", desc);
	snprintf(d->channelMap, sizeof(d->channelMap), "front-left,front-right");	/* a mixer's left and right */
	d->card = -1;
	d->isDefault = isDefault;
	if (fd < 0)
		return;
	if ((dev = oss_channel(fd, kind)) >= 0 && oss_level(fd, dev, &l, &r)) {
		d->volume = l > r ? l : r;
		/* the quieter side lowered: as audio_channel_volumes makes it */
		d->balance = l == r || d->volume == 0 ? 0 : l < r ? 100 - l * 100 / r : -(100 - r * 100 / l);
		if (ioctl(fd, SOUND_MIXER_READ_MUTE, &muted) == 0)
			d->mute = (muted & (1 << dev)) != 0;
	}
	close(fd);
}

static int oss_read(AudioState *s)
{
	FILE *f = fopen(OSS_SNDSTAT, "r");
	char line[256];
	VirtualOss v;
	int defUnit = -1, play, rec, i;
	size_t len = sizeof(defUnit);

	memset(s, 0, sizeof(*s));
	if (f == NULL)
		return 0;
	if (sysctlbyname("hw.snd.default_unit", &defUnit, &len, NULL, 0) != 0)
		defUnit = -1;
	play = rec = defUnit;
	if (voss_find(&v)) {
		play = v.play;
		rec = v.rec;
		voss_close(&v);
	}
	while (fgets(line, sizeof(line), f)) {
		/* "pcm0: <Conexant CX20585 (Right Analog)> (play/rec) default"; virtual_oss's own are not pcm */
		char desc[160], *lt = strchr(line, '<'), *gt = strrchr(line, '>');
		int unit = oss_unit(line);

		if (unit < 0 || lt == NULL || gt == NULL || gt < lt)
			continue;
		snprintf(desc, sizeof(desc), "%.*s", (int)(gt - lt - 1), lt + 1);
		if (strstr(gt, "play") && s->nsinks < AUDIO_MAX_DEVICES)
			oss_device(&s->sinks[s->nsinks++], unit, desc, AUDIO_OUTPUT, unit == play);
		if (strstr(gt, "rec") && s->nsources < AUDIO_MAX_DEVICES)
			oss_device(&s->sources[s->nsources++], unit, desc, AUDIO_INPUT, unit == rec);
	}
	fclose(f);
	for (i = 0; i < s->nsinks; i++)
		if (s->sinks[i].isDefault)
			snprintf(s->defSink, sizeof(s->defSink), "%s", s->sinks[i].name);
	for (i = 0; i < s->nsources; i++)
		if (s->sources[i].isDefault)
			snprintf(s->defSource, sizeof(s->defSource), "%s", s->sources[i].name);
	s->ok = s->nsinks + s->nsources > 0;
	return s->ok;
}

/*
 * The programs playing and recording: your processes that have a sound
 * device open (virtual_oss's dsp, or a pcm's), writing (playing) or only
 * reading (recording). OSS gives none of them a volume of its own
 * (virtual_oss mixes them as one): the volume and mute of each are its
 * device's, and changed there (audio_set_stream_volume, _toggle_stream_mute).
 * WPrefs' own children (the level of the input) are not listed.
 */
#define OSS_MAX_FILES (1 << 20)	/* the descriptors of a process read at most */

static int oss_open_sound(pid_t pid, int *writing, int *unit)
{
	int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_FILEDESC, (int)pid }, found = 0;
	size_t len = 0;
	char *buf, *p;

	if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || len == 0 || len > OSS_MAX_FILES ||
	    (buf = malloc(len += len / 4)) == NULL)
		return 0;
	if (sysctl(mib, 4, buf, &len, NULL, 0) != 0)
		len = 0;
	for (p = buf; p + sizeof(int) <= buf + len;) {
		const struct kinfo_file *kf = (const struct kinfo_file *)(void *)p;
		const char *name = kf->kf_path;

		if (kf->kf_structsize <= 0)
			break;
		/* /dev/dsp, /dev/dsp3: not virtual_oss's loopback (dsp.loop) nor its control device */
		if (kf->kf_type == KF_TYPE_VNODE && strncmp(name, OSS_DSP, strlen(OSS_DSP)) == 0 &&
		    (name[strlen(OSS_DSP)] == 0 || isdigit((unsigned char)name[strlen(OSS_DSP)]))) {
			if (!found || (kf->kf_flags & KF_FLAG_WRITE))
				*writing = (kf->kf_flags & KF_FLAG_WRITE) != 0;
			*unit = oss_unit(name);
			found = 1;
		}
		p += kf->kf_structsize;
	}
	free(buf);
	return found;
}

static void oss_streams(AudioState *s)
{
	int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_UID, (int)getuid() }, n, i, k;
	size_t len = 0;
	struct kinfo_proc *procs;
	pid_t self = getpid();

	if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || (procs = malloc(len += len / 8)) == NULL)
		return;
	if (sysctl(mib, 4, procs, &len, NULL, 0) != 0)
		len = 0;
	n = (int)(len / sizeof(*procs));
	for (i = 0; i < n; i++) {
		int writing = 0, unit = -1, device = -1;
		AudioStream *st;

		if (procs[i].ki_pid == self || procs[i].ki_ppid == self ||
		    !oss_open_sound(procs[i].ki_pid, &writing, &unit))
			continue;
		if (writing ? s->nplays >= AUDIO_MAX_STREAMS : s->nrecs >= AUDIO_MAX_STREAMS)
			continue;
		st = writing ? &s->plays[s->nplays++] : &s->recs[s->nrecs++];
		memset(st, 0, sizeof(*st));
		st->index = (int)procs[i].ki_pid;
		snprintf(st->app, sizeof(st->app), "%s", procs[i].ki_comm);
		snprintf(st->binary, sizeof(st->binary), "%s", procs[i].ki_comm);
		/* virtual_oss's dsp: the device it plays to (records from); its volume and mute the program's */
		for (k = 0; k < (writing ? s->nsinks : s->nsources); k++) {
			const AudioDevice *d = writing ? &s->sinks[k] : &s->sources[k];

			if (unit >= 0 ? d->index == unit : d->isDefault) {
				device = d->index;
				st->volume = d->volume;
				st->mute = d->mute;
			}
		}
		st->device = device;
	}
	free(procs);
}

/* a program's volume (percent >= 0) or mute (toggled): its device's, the only one OSS has; 0 when none */
static int oss_stream_device(AudioKind kind, int pid, int percent, int toggleMute)
{
	int writing = 0, unit = -1;
	char name[16];

	if (pid <= 0 || !oss_open_sound((pid_t)pid, &writing, &unit))
		return 0;
	if (unit < 0) {
		/* virtual_oss's dsp: the device it plays to or records from, else the system's */
		VirtualOss v;
		size_t len = sizeof(unit);

		if (voss_find(&v)) {
			unit = kind == AUDIO_OUTPUT ? v.play : v.rec;
			voss_close(&v);
		}
		if (unit < 0 && sysctlbyname("hw.snd.default_unit", &unit, &len, NULL, 0) != 0)
			return 0;
	}
	snprintf(name, sizeof(name), "%s%d", OSS_PCM, unit);
	if (toggleMute)
		return oss_set_mute(kind, name, -1);
	{
		AudioDevice d;

		oss_device(&d, unit, "", kind, 0);	/* its balance kept */
		return oss_set_volume(kind, name, percent > 100 ? 100 : percent, d.balance);
	}
}

/*
 * A test sound on one speaker of an output, played here (OSS has no player
 * of its own): the file as ffmpeg decodes it, a WAV of 16 bit samples read
 * here, else a tone of a second; on the speaker's side alone (front-left,
 * rear-left... the left one), both for any other. To virtual_oss's dsp when
 * it plays to that device, else to the device itself. 0: it could not.
 */
#define TEST_RATE 48000
#define TEST_TONE_HZ 660
#define TEST_TONE_MS 220	/* three beeps this long, as long apart */

static int test_side(const char *speaker)
{
	if (speaker == NULL)
		return 0;
	if (strstr(speaker, "left"))
		return -1;
	if (strstr(speaker, "right"))
		return 1;
	return 0;
}

/* mono samples of the file through ffmpeg, as a pipe; -1: none */
static int test_decoder(const char *file, pid_t *child)
{
	int fd[2];

	if (file == NULL || *file == 0 || !cmd_have("ffmpeg") || pipe(fd) != 0)
		return -1;
	*child = fork();
	if (*child == 0) {
		int null = open("/dev/null", O_RDWR);

		dup2(fd[1], STDOUT_FILENO);
		if (null >= 0) {
			dup2(null, STDIN_FILENO);
			dup2(null, STDERR_FILENO);
		}
		close(fd[0]);
		close(fd[1]);
		execlp("ffmpeg", "ffmpeg", "-nostdin", "-loglevel", "quiet", "-i", file, "-f", "s16le", "-ac", "1", "-ar",
		       "48000", "-", (char *)NULL);
		_exit(127);
	}
	close(fd[1]);
	if (*child < 0) {
		close(fd[0]);
		return -1;
	}
	return fd[0];
}

int audio_play_test(const char *device, const char *speaker, const char *file)
{
	VirtualOss v;
	char dev[64];
	int unit = oss_unit(device ? device : ""), out, fmt = AFMT_S16_LE, channels = 2, rate = TEST_RATE, side, in;
	pid_t decoder = -1;
	short mono[1024], stereo[2048];
	ssize_t n;
	int ok = 1, i;

	if (!use_oss() || unit < 0)
		return 0;
	snprintf(dev, sizeof(dev), "%s%d", OSS_DSP, unit);
	if (voss_find(&v)) {
		if (v.play == unit && v.dsp[0])
			snprintf(dev, sizeof(dev), "%s", v.dsp);	/* the device is virtual_oss's */
		voss_close(&v);
	}
	out = open(dev, O_WRONLY | O_CLOEXEC);
	if (out < 0)
		return 0;
	if (ioctl(out, SNDCTL_DSP_SETFMT, &fmt) < 0 || fmt != AFMT_S16_LE || ioctl(out, SNDCTL_DSP_CHANNELS, &channels) < 0 ||
	    channels != 2 || ioctl(out, SNDCTL_DSP_SPEED, &rate) < 0) {
		close(out);
		return 0;
	}
	side = test_side(speaker);
	in = test_decoder(file, &decoder);
	if (in >= 0) {
		while ((n = read(in, mono, sizeof(mono))) > 0) {
			int frames = (int)(n / (ssize_t)sizeof(short));

			for (i = 0; i < frames; i++) {
				stereo[2 * i] = side > 0 ? 0 : mono[i];
				stereo[2 * i + 1] = side < 0 ? 0 : mono[i];
			}
			if (write(out, stereo, (size_t)frames * 2 * sizeof(short)) < 0) {
				ok = 0;
				break;
			}
		}
		close(in);
		while (waitpid(decoder, &i, 0) < 0 && errno == EINTR)
			;
		if (!WIFEXITED(i) || WEXITSTATUS(i) != 0)
			in = -1;	/* not decoded: the tone */
	}
	if (in < 0) {
		long t, total = (long)TEST_RATE * TEST_TONE_MS * 6 / 1000, beep = (long)TEST_RATE * TEST_TONE_MS / 1000;
		long ramp = TEST_RATE / 200;	/* 5 ms in and out: no click */

		for (t = 0; t < total && ok;) {
			int frames = 0;

			for (; frames < 1024 && t < total; frames++, t++) {
				long at = t % (2 * beep);
				double a = 0;

				if (at < beep) {
					double env = at < ramp ? (double)at / ramp : at > beep - ramp ? (double)(beep - at) / ramp : 1;

					a = 0.3 * env * sin(2 * 3.14159265358979 * TEST_TONE_HZ * (double)t / TEST_RATE);
				}
				stereo[2 * frames] = side > 0 ? 0 : (short)(a * 32767);
				stereo[2 * frames + 1] = side < 0 ? 0 : (short)(a * 32767);
			}
			if (write(out, stereo, (size_t)frames * 2 * sizeof(short)) < 0)
				ok = 0;
		}
	}
	ioctl(out, SNDCTL_DSP_SYNC, NULL);	/* played to its end before the next speaker */
	close(out);
	return ok;
}

/* the left and right of a device's channel set; 0 when they could not be */
static int oss_write(AudioKind kind, const char *name, int left, int right)
{
	int fd = oss_mixer(oss_unit(name)), dev, v, ok;

	if (fd < 0)
		return 0;
	left = left < 0 ? 0 : left > 100 ? 100 : left;
	right = right < 0 ? 0 : right > 100 ? 100 : right;
	v = left | right << 8;
	ok = (dev = oss_channel(fd, kind)) >= 0 && ioctl(fd, MIXER_WRITE(dev), &v) == 0;
	close(fd);
	return ok;
}

static int oss_set_volume(AudioKind kind, const char *name, int percent, int balance)
{
	int l = percent, r = percent;

	if (balance > 0)
		l = percent * (100 - balance) / 100;
	else if (balance < 0)
		r = percent * (100 + balance) / 100;
	return oss_write(kind, name, l, r);
}

/* mute 1, unmute 0, toggle -1 */
static int oss_set_mute(AudioKind kind, const char *name, int mute)
{
	int fd = oss_mixer(oss_unit(name)), dev, mask = 0, ok = 0;

	if (fd < 0)
		return 0;
	if ((dev = oss_channel(fd, kind)) >= 0 && ioctl(fd, SOUND_MIXER_READ_MUTE, &mask) == 0) {
		if (mute < 0)
			mute = !(mask & (1 << dev));
		mask = mute ? mask | (1 << dev) : mask & ~(1 << dev);
		ok = ioctl(fd, SOUND_MIXER_WRITE_MUTE, &mask) == 0;
	}
	close(fd);
	return ok;
}

/* where programs play and record: virtual_oss's device, else the system's (root's to change) */
static int oss_use_default(AudioKind kind, const char *name)
{
	VirtualOss v;
	int unit = oss_unit(name), ok;

	if (unit < 0)
		return 0;
	if (voss_find(&v)) {
		ok = voss_use(&v, kind, unit);
		voss_close(&v);
		return ok;
	}
	return sysctlbyname("hw.snd.default_unit", NULL, NULL, &unit, sizeof(unit)) == 0;
}

/*
 * The user's choice of each kind, kept: virtual_oss starts again on the
 * system's device (hw.snd.default_unit) and forgets what it was told, a
 * sound server would remember it itself. A property list of the user's
 * state, each kind its device and the device's description, the unit
 * being another one's when a card comes or goes:
 *
 *   { Output = { Device = pcm1; Description = "Conexant CX20585 (Internal Analog)"; }; Input = ...; }
 */
#define OSS_CHOICE_FILE "libwings/sound-devices"
#define OSS_CHOICE_DEVICE "Device"
#define OSS_CHOICE_DESCRIPTION "Description"

static const char *oss_choice_key(AudioKind kind)
{
	return kind == AUDIO_OUTPUT ? "Output" : "Input";
}

static WMPropList *pl_get(WMPropList *dict, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v;

	v = dict && WMIsPLDictionary(dict) ? WMGetFromPLDictionary(dict, k) : NULL;
	WMReleasePropList(k);
	return v;
}

static const char *pl_string(WMPropList *dict, const char *key)
{
	WMPropList *v = pl_get(dict, key);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static void pl_put(WMPropList *dict, const char *key, WMPropList *value)
{
	WMPropList *k = WMCreatePLString(key);

	WMPutInPLDictionary(dict, k, value);
	WMReleasePropList(k);
	WMReleasePropList(value);
}

static void oss_remember(AudioKind kind, const AudioDevice *d)
{
	char *path = wxdguserdir(WXDGState, OSS_CHOICE_FILE), *slash = strrchr(path, '/');
	WMPropList *all = WMReadPropListFromFile(path), *choice;

	if (all == NULL || !WMIsPLDictionary(all)) {
		if (all)
			WMReleasePropList(all);
		all = WMCreatePLDictionary(NULL, NULL);
	}
	choice = WMCreatePLDictionary(NULL, NULL);
	pl_put(choice, OSS_CHOICE_DEVICE, WMCreatePLString(d->name));
	pl_put(choice, OSS_CHOICE_DESCRIPTION, WMCreatePLString(d->desc));
	pl_put(all, oss_choice_key(kind), choice);
	*slash = 0;
	wmkdirhier(path);
	*slash = '/';
	if (!WMWritePropListToFile(all, path))
		wwarning("sound: could not write %s", path);
	WMReleasePropList(all);
	wfree(path);
}

/* the device of the kind by its name, NULL: none */
static const AudioDevice *oss_device_named(const AudioState *s, AudioKind kind, const char *name)
{
	const AudioDevice *d = kind == AUDIO_OUTPUT ? s->sinks : s->sources;
	int i, n = kind == AUDIO_OUTPUT ? s->nsinks : s->nsources;

	for (i = 0; name && i < n; i++)
		if (strcmp(d[i].name, name) == 0)
			return &d[i];
	return NULL;
}

/* the device chosen: its unit while it is still the same card, else the first of that description */
static const AudioDevice *oss_device_chosen(const AudioState *s, AudioKind kind, WMPropList *choice)
{
	const char *name = pl_string(choice, OSS_CHOICE_DEVICE), *desc = pl_string(choice, OSS_CHOICE_DESCRIPTION);
	const AudioDevice *d = oss_device_named(s, kind, name), *all = kind == AUDIO_OUTPUT ? s->sinks : s->sources;
	int i, n = kind == AUDIO_OUTPUT ? s->nsinks : s->nsources;

	if (desc == NULL)
		return NULL;
	if (d && strcmp(d->desc, desc) == 0)
		return d;
	for (i = 0; i < n; i++)
		if (strcmp(all[i].desc, desc) == 0)
			return &all[i];
	return NULL;
}

static int oss_set_default(AudioKind kind, const char *name)
{
	static AudioState s;	/* large: not on the stack */
	const AudioDevice *d;

	if (!oss_use_default(kind, name))
		return 0;
	if (oss_read(&s) && (d = oss_device_named(&s, kind, name)) != NULL)
		oss_remember(kind, d);
	return 1;
}

static void oss_restore_defaults(void)
{
	static AudioState s;
	char *path = wxdguserdir(WXDGState, OSS_CHOICE_FILE);
	WMPropList *all = WMReadPropListFromFile(path);
	AudioKind kinds[] = { AUDIO_OUTPUT, AUDIO_INPUT };
	size_t i;

	wfree(path);
	if (all == NULL)
		return;
	if (oss_read(&s)) {
		for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
			const AudioDevice *d = oss_device_chosen(&s, kinds[i], pl_get(all, oss_choice_key(kinds[i])));

			if (d && !d->isDefault)
				oss_use_default(kinds[i], d->name);
		}
	}
	WMReleasePropList(all);
}

/*
 * The level of an input: a child records it (8 bit, one channel, 8000 a
 * second, as parec does) from the device, or from virtual_oss's dsp when
 * that records from it, and writes it on a pipe.
 */
#define METER_RATE 8000
#define METER_FRAGMENTS 4	/* of 2^METER_FRAGMENT_SHIFT bytes: a reading every 16 ms */
#define METER_FRAGMENT_SHIFT 7

static int oss_meter_start(const char *source, pid_t *child)
{
	VirtualOss v;
	int unit = oss_unit(source), fd[2];
	char dev[64];

	if (unit < 0 || pipe(fd) != 0)
		return -1;
	snprintf(dev, sizeof(dev), "%s%d", OSS_DSP, unit);
	if (voss_find(&v)) {
		if (v.rec == unit && v.dsp[0])
			snprintf(dev, sizeof(dev), "%s", v.dsp);	/* the device is virtual_oss's */
		voss_close(&v);
	}
	*child = fork();
	if (*child < 0) {
		close(fd[0]);
		close(fd[1]);
		return -1;
	}
	if (*child == 0) {
		int in = open(dev, O_RDONLY), fmt = AFMT_U8, channels = 1, rate = METER_RATE;
		int frag = METER_FRAGMENTS << 16 | METER_FRAGMENT_SHIFT;
		unsigned char buf[1 << METER_FRAGMENT_SHIFT];
		ssize_t n;

		close(fd[0]);
		if (in < 0 || ioctl(in, SNDCTL_DSP_SETFRAGMENT, &frag) < 0 || ioctl(in, SNDCTL_DSP_SETFMT, &fmt) < 0 ||
		    fmt != AFMT_U8 || ioctl(in, SNDCTL_DSP_CHANNELS, &channels) < 0 || ioctl(in, SNDCTL_DSP_SPEED, &rate) < 0)
			_exit(1);
		while ((n = read(in, buf, sizeof(buf))) > 0)
			if (write(fd[1], buf, (size_t)n) != n)
				break;
		_exit(0);
	}
	close(fd[1]);
	fcntl(fd[0], F_SETFL, fcntl(fd[0], F_GETFL) | O_NONBLOCK);
	fcntl(fd[0], F_SETFD, FD_CLOEXEC);
	return fd[0];
}
#endif

void audio_restore_defaults(void)
{
#ifdef HAVE_OSS
	if (use_oss())
		oss_restore_defaults();
#endif
}

/* where the sound goes: OSS itself (FreeBSD without a sound server), else a sound server through pactl */
int audio_uses_oss(void)
{
#ifdef HAVE_OSS
	return use_oss();
#else
	return 0;
#endif
}

#ifndef HAVE_OSS
int audio_play_test(const char *device, const char *speaker, const char *file)
{
	(void)device;
	(void)speaker;
	(void)file;
	return 0;	/* paplay and pw-play play through the server */
}
#endif
