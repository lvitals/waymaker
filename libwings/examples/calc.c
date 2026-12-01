/*
 * calc.c -- a calculator: basic, scientific and financial, in one window
 *
 * An example of a whole libwings application: a display (a sunken frame
 * with two labels), a tab view with three pages of buttons and fields,
 * keyboard input through the window, a modal alert for errors. The keys
 * share the room of the window and their fonts grow with it, maximized too.
 *
 *   Basic        the four operations, percent, sign, the keypad
 *   Scientific   the keypad and the functions: trigonometry (degrees or
 *                radians), logarithms, powers and roots, factorial,
 *                parentheses, pi and e
 *   Financial    the keypad and the keys of financial calculators: the
 *                registers of the time value of money (a number then N,
 *                I/Y, PV, PMT, FV or P/Y stores it; CPT then one of them
 *                computes it from the others; RCL types one), END or BGN,
 *                12x (years to months, in N), the change in percent (a
 *                Δ% b), the percent of a total (a %T b), memory (MC MR
 *                M+ M−); money received is positive, money paid negative
 *
 * What is typed is an expression, evaluated with the usual precedence
 * (^ before x and /, before + and -), shown as it is typed with its value
 * under it; Return or = keeps the value. Keys: digits, . + - * / ^ ( ) % !,
 * Return, BackSpace, Escape.
 *
 *   calc                  on Wayland
 *   calc -snapshot FILE   the three pages, rendered to a PNG
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_E
#define M_E 2.71828182845904523536
#endif

#define WIN_W 470
#define WIN_H 440
#define DISPLAY_H 74
#define MAX_EXPR 256

/* the signs as shown; the parser reads them and their ASCII forms */
#define S_MINUS "\xe2\x88\x92"	/* − */
#define S_TIMES "\xc3\x97"	/* × */
#define S_DIVIDE "\xc3\xb7"	/* ÷ */
#define S_ROOT "\xe2\x88\x9a"	/* √ */
#define S_PI "\xcf\x80"	/* π */

static WMScreen *scr;
static WMWindow *win;
static WMLabel *exprLabel, *valueLabel;
static WMTabView *tabs;
static WMButton *degButton;

static char expr[MAX_EXPR];
static Bool evaluated;	/* the expression is the value of the last =: a digit starts anew */
static Bool degrees = True;

/* --- the expression ----------------------------------------------------- */

typedef struct {
	const char *p;
	const char *error;
} Parser;

static double parseSum(Parser *ps);
static double parseTop(Parser *ps);

static void skipSpaces(Parser *ps)
{
	while (*ps->p == ' ')
		ps->p++;
}

/* the next token is s (and is eaten) */
static Bool accept(Parser *ps, const char *s)
{
	size_t n = strlen(s);

	skipSpaces(ps);
	if (strncmp(ps->p, s, n) == 0) {
		ps->p += n;
		return True;
	}
	return False;
}

static double angleIn(double x)
{
	return degrees ? x * M_PI / 180.0 : x;
}

static double angleOut(double x)
{
	return degrees ? x * 180.0 / M_PI : x;
}

static double factorial(Parser *ps, double x)
{
	double r = 1;
	int i;

	if (x < 0 || x != floor(x) || x > 170) {
		ps->error = "factorial of a whole number from 0 to 170";
		return NAN;
	}
	for (i = 2; i <= (int)x; i++)
		r *= i;
	return r;
}

static const struct {
	const char *name;
	int kind;	/* 0 plain, 1 angle in, 2 angle out */
	double (*fn)(double);
} functions[] = {
	{ "asin", 2, asin }, { "acos", 2, acos }, { "atan", 2, atan },
	{ "sin", 1, sin }, { "cos", 1, cos }, { "tan", 1, tan },
	{ "ln", 0, log }, { "log", 0, log10 }, { "exp", 0, exp }, { S_ROOT, 0, sqrt },
};

/* a number, a constant, a function of a parenthesis, a parenthesis; then ! and % */
static double parseAtom(Parser *ps)
{
	double v = NAN;
	size_t i;

	skipSpaces(ps);
	if (accept(ps, "(")) {
		v = parseTop(ps);
		if (!accept(ps, ")") && ps->error == NULL && *ps->p != 0)
			ps->error = "a parenthesis is not closed";
		/* an open parenthesis at the end closes itself, as on calculators */
	} else if (isdigit((unsigned char)*ps->p) || *ps->p == '.') {
		char *end;

		v = strtod(ps->p, &end);
		if (end == ps->p) {
			ps->error = "not a number";
			return NAN;
		}
		ps->p = end;
	} else if (accept(ps, S_PI) || accept(ps, "pi")) {
		v = M_PI;
	} else if (accept(ps, "e") && !isalpha((unsigned char)*ps->p)) {
		v = M_E;
	} else {
		for (i = 0; i < sizeof(functions) / sizeof(functions[0]); i++)
			if (accept(ps, functions[i].name))
				break;
		if (i == sizeof(functions) / sizeof(functions[0])) {
			ps->error = *ps->p ? "unexpected sign" : "the expression is not complete";
			return NAN;
		}
		v = parseAtom(ps);
		if (functions[i].kind == 1)
			v = functions[i].fn(angleIn(v));
		else if (functions[i].kind == 2)
			v = angleOut(functions[i].fn(v));
		else
			v = functions[i].fn(v);
	}
	for (;;) {
		if (accept(ps, "!"))
			v = factorial(ps, v);
		else if (strncmp(ps->p, "%T", 2) != 0 && accept(ps, "%"))
			v /= 100.0;
		else
			break;
	}
	return v;
}

static Bool acceptMinus(Parser *ps)
{
	return accept(ps, S_MINUS) || accept(ps, "-");
}

/* unary signs, then powers (right associative, under the sign: -2^2 is -4) */
static double parseUnary(Parser *ps)
{
	double base;

	if (acceptMinus(ps))
		return -parseUnary(ps);
	if (accept(ps, "+"))
		return parseUnary(ps);
	base = parseAtom(ps);
	if (accept(ps, "^"))
		return pow(base, parseUnary(ps));
	return base;
}

static double parseProduct(Parser *ps)
{
	double v = parseUnary(ps);

	while (ps->error == NULL) {
		if (accept(ps, S_TIMES) || accept(ps, "*"))
			v *= parseUnary(ps);
		else if (accept(ps, S_DIVIDE) || accept(ps, "/")) {
			double d = parseUnary(ps);

			if (d == 0 && ps->error == NULL)
				ps->error = "division by zero";
			v /= d;
		} else
			break;
	}
	return v;
}

static double parseSum(Parser *ps)
{
	double v = parseProduct(ps);

	while (ps->error == NULL) {
		if (accept(ps, "+"))
			v += parseProduct(ps);
		else if (acceptMinus(ps))
			v -= parseProduct(ps);
		else
			break;
	}
	return v;
}

/* the financial percentages, under everything: a Δ% b, the change from a to b in percent;
 * a %T b, b as a percent of the total a */
static double parseTop(Parser *ps)
{
	double v = parseSum(ps);

	while (ps->error == NULL) {
		Bool change = accept(ps, "\xce\x94%");

		if (change || accept(ps, "%T")) {
			double b = parseSum(ps);

			if (v == 0 && ps->error == NULL)
				ps->error = "division by zero";
			v = change ? (b - v) / v * 100.0 : b / v * 100.0;
		} else
			break;
	}
	return v;
}

/* the value of text, or NAN with *error set */
static double evaluate(const char *text, const char **error)
{
	Parser ps = { text, NULL };
	double v = parseTop(&ps);

	skipSpaces(&ps);
	if (ps.error == NULL && *ps.p)
		ps.error = *ps.p == ')' ? "a parenthesis closes nothing" : "unexpected sign";
	if (ps.error == NULL && !isfinite(v))
		ps.error = "out of range";
	*error = ps.error;
	return ps.error ? NAN : v;
}

/* as calculators show numbers: 12 significant digits, no trailing zeros, - as − */
static void formatNumber(double v, char *buf, size_t size)
{
	char tmp[64];

	if (v == 0)
		v = 0;	/* no -0 */
	if (fabs(v) >= 1e15 || (fabs(v) < 1e-9 && v != 0))
		snprintf(tmp, sizeof(tmp), "%.10e", v);
	else
		snprintf(tmp, sizeof(tmp), "%.12g", v);
	if (strchr(tmp, 'e')) {
		/* 1.2340000000e+20 -> 1.234e+20 */
		char *e = strchr(tmp, 'e'), *z = e;

		while (z > tmp && z[-1] == '0')
			z--;
		if (z > tmp && z[-1] == '.')
			z--;
		memmove(z, e, strlen(e) + 1);
	}
	if (tmp[0] == '-')
		snprintf(buf, size, S_MINUS "%s", tmp + 1);
	else
		snprintf(buf, size, "%s", tmp);
}

/* --- the display --------------------------------------------------------- */

static void showDisplay(void)
{
	const char *error;
	double v;
	char value[80];

	WMSetLabelText(exprLabel, expr[0] ? expr : "0");
	if (expr[0] == 0) {
		WMSetLabelText(valueLabel, "0");
		return;
	}
	v = evaluate(expr, &error);
	if (error)
		WMSetLabelText(valueLabel, evaluated ? error : "");
	else {
		formatNumber(v, value, sizeof(value));
		WMSetLabelText(valueLabel, value);
	}
}

static Bool endsWithValue(void)
{
	size_t n = strlen(expr);
	unsigned char c = n ? (unsigned char)expr[n - 1] : 0;

	return n && (isdigit(c) || c == ')' || c == '!' || c == '%' || c == '.' || strstr(expr + (n >= 2 ? n - 2 : 0), S_PI) ||
		     c == 'e');
}

static void append(const char *s)
{
	if (strlen(expr) + strlen(s) < sizeof(expr))
		strcat(expr, s);
}

/* what a key puts in the expression */
static void insert(const char *s)
{
	Bool startsValue = isdigit((unsigned char)s[0]) || s[0] == '.' || strncmp(s, S_PI, 2) == 0 ||
			   strcmp(s, "e") == 0 || isalpha((unsigned char)s[0]) || strncmp(s, S_ROOT, 3) == 0 ||
			   s[0] == '(';

	if (evaluated && startsValue)
		expr[0] = 0;	/* a new number after =: a new calculation */
	evaluated = False;
	append(s);
	showDisplay();
}

static void backspace(void)
{
	size_t n = strlen(expr);

	evaluated = False;
	if (n == 0)
		return;
	/* one UTF-8 character */
	do
		n--;
	while (n > 0 && ((unsigned char)expr[n] & 0xc0) == 0x80);
	expr[n] = 0;
	/* a function goes whole: "sin(" then "sin" */
	while (n > 0 && isalpha((unsigned char)expr[n - 1]) && strcmp(expr + n - 1, "e") != 0)
		expr[--n] = 0;
	showDisplay();
}

static void clearAll(void)
{
	expr[0] = 0;
	evaluated = False;
	showDisplay();
}

static void equals(void)
{
	const char *error;
	double v;

	if (expr[0] == 0)
		return;
	/* close what was left open */
	{
		int open = 0;
		const char *p;

		for (p = expr; *p; p++)
			open += *p == '(' ? 1 : *p == ')' ? -1 : 0;
		while (open-- > 0)
			append(")");
	}
	v = evaluate(expr, &error);
	evaluated = True;
	if (error) {
		showDisplay();
		return;
	}
	WMSetLabelText(exprLabel, expr);
	formatNumber(v, expr, sizeof(expr));
	WMSetLabelText(valueLabel, expr);
}

/* the whole expression under an operation: 1/x, sign */
static void wrap(const char *before, const char *after)
{
	char tmp[MAX_EXPR];

	if (expr[0] == 0)
		return;
	if (snprintf(tmp, sizeof(tmp), "%s(%s)%s", before, expr, after) < (int)sizeof(tmp))
		strcpy(expr, tmp);
	evaluated = False;
	showDisplay();
}

/* --- the keys ----------------------------------------------------------- */

typedef struct {
	const char *label;
	const char *insert;	/* what it types, or NULL for the actions below */
	int action;
} Key;

enum {
	A_NONE, A_CLEAR, A_BACK, A_EQUALS, A_SIGN, A_INVERSE, A_SQUARE, A_DEG,
	/* financial */
	A_CPT, A_RCL, A_BGN, A_CLRTVM, A_X12, A_MC, A_MR, A_MPLUS, A_MMINUS,
	A_REG	/* + the register: N, I/Y, PV, PMT, FV, P/Y */
};

/* --- financial: the time value of money ---------------------------------- */

/*
 * The registers of financial calculators. A number then N (I/Y, PV, PMT,
 * FV, P/Y) stores it; CPT then one of them computes it from the others;
 * RCL then one of them types its value. Money received is positive, money
 * paid negative. I/Y is the rate per year in percent, P/Y the payments in
 * a year, BGN payments at the beginning of the periods (END otherwise).
 */
enum { F_N, F_IY, F_PV, F_PMT, F_FV, F_PY, F_COUNT };

static const char *const regNames[F_COUNT] = { "N", "I/Y", "PV", "PMT", "FV", "P/Y" };
static double reg[F_COUNT] = { 0, 0, 0, 0, 0, 12 };
static Bool cptPending, rclPending;
static double memory;
static WMLabel *regLabel;
static WMButton *bgnButton;

static Bool beginMode(void)
{
	return bgnButton && WMGetButtonSelected(bgnButton);
}

static void showRegisters(void)
{
	char buf[400], v[F_COUNT][40], m[48];
	int r;

	for (r = 0; r < F_COUNT; r++) {
		/* short: 8 significant digits */
		snprintf(v[r], sizeof(v[r]), "%.8g", reg[r] == 0 ? 0 : reg[r]);
	}
	m[0] = 0;
	if (memory != 0) {
		char mv[40];

		formatNumber(memory, mv, sizeof(mv));
		snprintf(m, sizeof(m), "   M %s", mv);
	}
	snprintf(buf, sizeof(buf), "N %s  I/Y %s  PV %s  PMT %s  FV %s  P/Y %s  %s%s", v[F_N], v[F_IY],
		 v[F_PV], v[F_PMT], v[F_FV], v[F_PY], beginMode() ? "BGN" : "END", m);
	if (regLabel)
		WMSetLabelText(regLabel, buf);
}

/* the display as a result: "PMT =" over the value, which the next operation takes */
static void showResult(const char *name, double v)
{
	char label[48];

	formatNumber(v, expr, sizeof(expr));
	evaluated = True;
	snprintf(label, sizeof(label), "%s =", name);
	WMSetLabelText(exprLabel, label);
	WMSetLabelText(valueLabel, expr);
	showRegisters();
}

static void showMessage(const char *top, const char *message)
{
	WMSetLabelText(exprLabel, top);
	WMSetLabelText(valueLabel, message);
}

/* the value of what is typed; False when nothing (or nothing valid) is */
static Bool currentValue(double *v)
{
	const char *error;

	if (expr[0] == 0)
		return False;
	*v = evaluate(expr, &error);
	return error == NULL;
}

/*
 * PV (1+i)^n + PMT (1+i t) ((1+i)^n - 1) / i + FV = 0, i the rate of a
 * period, t 1 when payments are made at the beginning of the periods.
 */
static double tvm(double n, double i, double pv, double pmt, double fv, int t)
{
	double g;

	if (fabs(i) < 1e-12)
		return pv + pmt * n + fv;
	g = pow(1 + i, n);
	return pv * g + pmt * (1 + i * t) * (g - 1) / i + fv;
}

/* the rate that solves the equation: bisection inside the first sign change of a scan */
static Bool solveRate(double n, double pv, double pmt, double fv, int t, double *rate)
{
	double a = -0.99, fa = tvm(n, a, pv, pmt, fv, t);
	int k;

	for (k = 1; k <= 3000; k++) {
		double b = k <= 2000 ? -0.99 + k * 0.0005 : 0.01 + (k - 2000) * 0.01, fb = tvm(n, b, pv, pmt, fv, t);

		if (isfinite(fa) && isfinite(fb) && (fa == 0 || fa * fb < 0)) {
			int it;

			for (it = 0; it < 200 && fa != 0; it++) {
				double m = (a + b) / 2, fm = tvm(n, m, pv, pmt, fv, t);

				if (fa * fm <= 0)
					b = m;
				else
					a = m, fa = fm;
			}
			*rate = (a + b) / 2;
			return True;
		}
		a = b;
		fa = fb;
	}
	return False;
}

static void compute(int target)
{
	int t = beginMode() ? 1 : 0;
	double py = reg[F_PY] > 0 ? reg[F_PY] : 12, i = reg[F_IY] / 100.0 / py, r = NAN, rate;
	char top[48];

	switch (target) {
	case F_FV:
		r = -tvm(reg[F_N], i, reg[F_PV], reg[F_PMT], 0, t);
		break;
	case F_PV:
		r = -tvm(reg[F_N], i, 0, reg[F_PMT], reg[F_FV], t) / (fabs(i) < 1e-12 ? 1 : pow(1 + i, reg[F_N]));
		break;
	case F_PMT: {
		double per = tvm(reg[F_N], i, 0, 1, 0, t);	/* what payments of 1 come to */

		if (per != 0)
			r = -tvm(reg[F_N], i, reg[F_PV], 0, reg[F_FV], t) / per;
		break;
	}
	case F_N:
		if (fabs(i) < 1e-12) {
			if (reg[F_PMT] != 0)
				r = -(reg[F_PV] + reg[F_FV]) / reg[F_PMT];
		} else {
			double k = reg[F_PMT] * (1 + i * t) / i, q = (k - reg[F_FV]) / (k + reg[F_PV]);

			if (q > 0)
				r = log(q) / log(1 + i);
		}
		break;
	case F_IY:
		if (solveRate(reg[F_N], reg[F_PV], reg[F_PMT], reg[F_FV], t, &rate))
			r = rate * py * 100.0;
		break;
	}
	if (!isfinite(r)) {
		snprintf(top, sizeof(top), "CPT %s", regNames[target]);
		showMessage(top, "no solution (signs?)");
		expr[0] = 0;
		return;
	}
	reg[target] = r;
	showResult(regNames[target], r);
}

static void financialKey(int action)
{
	double v;

	if (action >= A_REG) {
		int r = action - A_REG;

		if (rclPending) {
			char buf[40];

			rclPending = False;
			formatNumber(reg[r], buf, sizeof(buf));
			insert(buf);
		} else if (cptPending && r != F_PY) {
			cptPending = False;
			compute(r);
		} else {
			cptPending = False;
			if (currentValue(&v))
				reg[r] = v;
			showResult(regNames[r], reg[r]);
		}
		return;
	}
	cptPending = rclPending = False;
	switch (action) {
	case A_CPT:
		cptPending = True;
		showMessage("CPT", "N, I/Y, PV, PMT or FV");
		break;
	case A_RCL:
		rclPending = True;
		showMessage("RCL", "which register?");
		break;
	case A_BGN:
		showRegisters();
		break;
	case A_CLRTVM:
		reg[F_N] = reg[F_IY] = reg[F_PV] = reg[F_PMT] = reg[F_FV] = 0;
		reg[F_PY] = 12;
		if (WMGetButtonSelected(bgnButton))
			WMSetButtonSelected(bgnButton, 0);
		expr[0] = 0;
		showMessage("TVM", "cleared");
		showRegisters();
		break;
	case A_X12:	/* years to monthly periods, stored in N */
		if (currentValue(&v)) {
			reg[F_N] = v * 12;
			showResult("N", reg[F_N]);
		}
		break;
	case A_MC:
		memory = 0;
		showRegisters();
		break;
	case A_MR: {
		char buf[40];

		formatNumber(memory, buf, sizeof(buf));
		insert(buf);
		break;
	}
	case A_MPLUS:
	case A_MMINUS:
		if (currentValue(&v)) {
			memory += action == A_MPLUS ? v : -v;
			showResult(action == A_MPLUS ? "M+" : S_MINUS "M", v);
		}
		break;
	}
}

static void keyPressed(WMWidget *w, void *data)
{
	const Key *k = data;

	(void)w;
	if (k->action >= A_CPT) {
		financialKey(k->action);
		return;
	}
	cptPending = rclPending = False;
	if (k->insert) {
		insert(k->insert);
		return;
	}
	switch (k->action) {
	case A_CLEAR:
		clearAll();
		break;
	case A_BACK:
		backspace();
		break;
	case A_EQUALS:
		equals();
		break;
	case A_SIGN:
		if (expr[0] == 0 || evaluated)
			wrap(S_MINUS, "");
		else
			insert(S_MINUS);
		break;
	case A_INVERSE:
		wrap("1" S_DIVIDE, "");
		break;
	case A_SQUARE:
		if (endsWithValue())
			insert("^2");
		break;
	case A_DEG:
		degrees = WMGetButtonSelected(degButton) == 0;
		showDisplay();
		break;
	}
}

static const Key keypad[] = {
	{ "C", NULL, A_CLEAR }, { "\xe2\x8c\xab", NULL, A_BACK }, { "%", "%", 0 }, { S_DIVIDE, S_DIVIDE, 0 },
	{ "7", "7", 0 }, { "8", "8", 0 }, { "9", "9", 0 }, { S_TIMES, S_TIMES, 0 },
	{ "4", "4", 0 }, { "5", "5", 0 }, { "6", "6", 0 }, { S_MINUS, S_MINUS, 0 },
	{ "1", "1", 0 }, { "2", "2", 0 }, { "3", "3", 0 }, { "+", "+", 0 },
	{ "\xc2\xb1", NULL, A_SIGN }, { "0", "0", 0 }, { ".", ".", 0 }, { "=", NULL, A_EQUALS },
};

static const Key scientific[] = {
	{ "sin", "sin(", 0 }, { "cos", "cos(", 0 }, { "tan", "tan(", 0 }, { S_PI, S_PI, 0 },
	{ "asin", "asin(", 0 }, { "acos", "acos(", 0 }, { "atan", "atan(", 0 }, { "e", "e", 0 },
	{ "ln", "ln(", 0 }, { "log", "log(", 0 }, { "e\xcb\xa3", "exp(", 0 }, { "10\xcb\xa3", "10^(", 0 },
	{ "x\xc2\xb2", NULL, A_SQUARE }, { "x\xca\xb8", "^", 0 }, { S_ROOT, S_ROOT "(", 0 }, { "1/x", NULL, A_INVERSE },
	{ "(", "(", 0 }, { ")", ")", 0 }, { "n!", "!", 0 }, { "", NULL, A_DEG },
};

static const Key financial[] = {
	{ "N", NULL, A_REG + F_N }, { "I/Y", NULL, A_REG + F_IY }, { "PV", NULL, A_REG + F_PV }, { "PMT", NULL, A_REG + F_PMT },
	{ "FV", NULL, A_REG + F_FV }, { "P/Y", NULL, A_REG + F_PY }, { "CPT", NULL, A_CPT }, { "RCL", NULL, A_RCL },
	{ "", NULL, A_BGN }, { "CLR", NULL, A_CLRTVM }, { "12\xc3\x97", NULL, A_X12 }, { "\xce\x94%", "\xce\x94%", 0 },
	{ "%T", "%T", 0 }, { "MC", NULL, A_MC }, { "MR", NULL, A_MR }, { "M+", NULL, A_MPLUS },
	{ "M" S_MINUS, NULL, A_MMINUS }, { "(", "(", 0 }, { ")", ")", 0 }, { "x\xca\xb8", "^", 0 },
};

/* a grid of keys in a page, placed by layoutKeys() */
#define MAX_KEYS 20
typedef struct KeyGrid {
	WMButton *buttons[MAX_KEYS];
	int count, cols;
} KeyGrid;

static KeyGrid basicPad, sciKeys, sciPad, finKeys, finPad;

static void makeKeys(KeyGrid *grid, WMFrame *page, const Key *keys, int count, int cols)
{
	int i;

	grid->count = count < MAX_KEYS ? count : MAX_KEYS;
	grid->cols = cols;
	for (i = 0; i < grid->count; i++) {
		WMButton *b;

		if (keys[i].action == A_DEG || keys[i].action == A_BGN) {
			/* degrees or radians, end or beginning: a button that stays in */
			b = WMCreateButton(page, WBTPushOnPushOff);
			WMSetButtonText(b, keys[i].action == A_DEG ? "Deg" : "END");
			WMSetButtonAltText(b, keys[i].action == A_DEG ? "Rad" : "BGN");
			if (keys[i].action == A_DEG)
				degButton = b;
			else
				bgnButton = b;
		} else {
			b = WMCreateButton(page, WBTMomentaryPush);
			WMSetButtonText(b, keys[i].label);
		}
		WMSetButtonAction(b, keyPressed, (void *)&keys[i]);
		grid->buttons[i] = b;
	}
}

static void layoutKeys(KeyGrid *grid, int x, int y, int w, int h, WMFont *font)
{
	int rows = (grid->count + grid->cols - 1) / grid->cols, gap = 4, i;
	int kw = (w - gap * (grid->cols - 1)) / grid->cols, kh = (h - gap * (rows - 1)) / rows;

	for (i = 0; i < grid->count; i++) {
		WMSetButtonFont(grid->buttons[i], font);
		WMMoveWidget(grid->buttons[i], x + (i % grid->cols) * (kw + gap), y + (i / grid->cols) * (kh + gap));
		WMResizeWidget(grid->buttons[i], (unsigned)WMAX(1, kw), (unsigned)WMAX(1, kh));
	}
}

/* --- the keyboard --------------------------------------------------------- */

static void keyHandler(WMEvent *ev, void *data)
{
	const char *t = ev->text;

	(void)data;
	if (ev->type != KeyPress)
		return;
	cptPending = rclPending = False;
	if (ev->keysym == WK_Return || ev->keysym == WK_KP_Enter || strcmp(t, "=") == 0)
		equals();
	else if (ev->keysym == WK_BackSpace)
		backspace();
	else if (ev->keysym == WK_Escape || ev->keysym == WK_Delete)
		clearAll();
	else if (strcmp(t, "*") == 0)
		insert(S_TIMES);
	else if (strcmp(t, "/") == 0)
		insert(S_DIVIDE);
	else if (strcmp(t, "-") == 0)
		insert(S_MINUS);
	else if (t[0] && t[1] == 0 && strchr("0123456789.+^()%!", t[0]))
		insert(t);
	else if (strcmp(t, ",") == 0)
		insert(".");
}

/* --- the window ----------------------------------------------------------- */

static void quit(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	exit(0);
}

static WMFrame *makePage(int id, const char *label)
{
	WMFrame *page = WMCreateFrame(win);

	WMSetFrameRelief(page, WRFlat);
	WMAddTabViewItemWithView(tabs, WMWidgetView(page), id, label);
	return page;
}

static void snapshot(const char *file)
{
	RImage *shots[3], *all;
	int i, x = 0;

	/* 12 x 3 = 36: something on the display */
	insert("12");
	insert(S_TIMES);
	insert("3");
	for (i = 0; i < 3; i++) {
		if (i == 2) {
			/* a loan: 30 years of monthly payments at 6% a year on 200000 */
			clearAll();
			insert("30");
			financialKey(A_X12);
			insert("6");
			financialKey(A_REG + F_IY);
			insert("200000");
			financialKey(A_REG + F_PV);
			insert("0");
			financialKey(A_REG + F_FV);
			financialKey(A_CPT);
			financialKey(A_REG + F_PMT);
		}
		WMSelectTabViewItemAtIndex(tabs, i);
		WMFlushScreen(scr);
		shots[i] = WMHeadlessSnapshotScreen(WMScreenBackend(scr));
	}
	all = RCreateImage(WIN_W * 3 + 20, WIN_H, False);
	if (all) {
		RColor bg = { 0x50, 0x50, 0x60, 255 };

		RClearImage(all, &bg);
		for (i = 0; i < 3; i++) {
			if (shots[i]) {
				RCombineArea(all, shots[i], 0, 0, WIN_W, WIN_H, x, 0);
				RReleaseImage(shots[i]);
			}
			x += WIN_W + 10;
		}
		RSaveImage(all, file, "PNG");
		RReleaseImage(all);
	}
}

/* the window follows its size: the keys share the room, the fonts grow with it */
static WMFrame *display;
static WMFont *keyFont, *bigFont, *exprFont;
static int fontScale;	/* in percent, of the fonts in use */

static void setFont(WMFont **font, Bool bold, int size)
{
	WMFont *f = bold ? WMBoldSystemFontOfSize(scr, size) : WMSystemFontOfSize(scr, size);

	if (*font)
		WMReleaseFont(*font);
	*font = f;
}

static void layout(void)
{
	WMSize size = WMGetViewSize(WMWidgetView(win));
	int w = (int)size.width, h = (int)size.height, dh, pw, ph, regH;
	double s = WMIN((double)w / WIN_W, (double)h / WIN_H);

	if (s < 1)
		s = 1;
	if ((int)(s * 100 + 0.5) != fontScale) {
		fontScale = (int)(s * 100 + 0.5);
		setFont(&keyFont, False, (int)(15 * s + 0.5));
		setFont(&bigFont, True, (int)(28 * s + 0.5));
		setFont(&exprFont, False, (int)(14 * s + 0.5));
		WMSetLabelFont(exprLabel, exprFont);
		WMSetLabelFont(valueLabel, bigFont);
		WMSetLabelFont(regLabel, exprFont);
	}
	dh = (int)(DISPLAY_H * s + 0.5);
	WMMoveWidget(display, 10, 10);
	WMResizeWidget(display, (unsigned)(w - 20), (unsigned)dh);
	WMMoveWidget(exprLabel, 4, 4);
	WMResizeWidget(exprLabel, (unsigned)(w - 28), (unsigned)(22 * s));
	WMMoveWidget(valueLabel, 4, 4 + (int)(24 * s));
	WMResizeWidget(valueLabel, (unsigned)(w - 28), (unsigned)(dh - 8 - (int)(24 * s)));

	WMMoveWidget(tabs, 10, dh + 20);
	WMResizeWidget(tabs, (unsigned)(w - 20), (unsigned)(h - dh - 30));
	pw = w - 20;
	ph = h - dh - 30 - 34;
	layoutKeys(&basicPad, 10, 10, pw - 20, ph - 20, bigFont);
	layoutKeys(&sciKeys, 8, 10, pw / 2 - 14, ph - 20, keyFont);
	layoutKeys(&sciPad, pw / 2 + 2, 10, pw / 2 - 12, ph - 20, keyFont);
	/* the registers over the financial keys and the keypad */
	regH = (int)(20 * s + 0.5);
	WMMoveWidget(regLabel, 8, 6);
	WMResizeWidget(regLabel, (unsigned)(pw - 16), (unsigned)regH);
	layoutKeys(&finKeys, 8, regH + 12, pw / 2 - 14, ph - regH - 22, keyFont);
	layoutKeys(&finPad, pw / 2 + 2, regH + 12, pw / 2 - 12, ph - regH - 22, keyFont);
}

static void resized(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	layout();
}

int main(int argc, char **argv)
{
	WMFrame *basic, *sci, *fin;
	WMColor *base;
	const char *snap = NULL;

	WMInitializeApplication("Calculator", &argc, argv);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0)
		snap = argv[2];
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(WIN_W, WIN_H)) : WMOpenScreen(NULL);
	if (scr == NULL)
		return 1;

	win = WMCreateWindow(scr, "calc");
	WMSetWindowTitle(win, "Calculator");
	WMSetWindowCloseAction(win, quit, NULL);
	WMResizeWidget(win, WIN_W, WIN_H);
	WMSetWindowMinSize(win, WIN_W, WIN_H);

	/* the display: the expression above its value, in the color of text fields */
	base = WMBaseColor(scr);
	display = WMCreateFrame(win);
	WMSetFrameRelief(display, WRSunken);
	WMSetWidgetBackgroundColor(display, base);
	exprLabel = WMCreateLabel(display);
	WMSetWidgetBackgroundColor(exprLabel, base);
	WMSetLabelTextAlignment(exprLabel, WARight);
	valueLabel = WMCreateLabel(display);
	WMSetWidgetBackgroundColor(valueLabel, base);
	WMSetLabelTextAlignment(valueLabel, WARight);
	WMReleaseColor(base);

	tabs = WMCreateTabView(win);
	basic = makePage(1, "Basic");
	sci = makePage(2, "Scientific");
	fin = makePage(3, "Financial");
	makeKeys(&basicPad, basic, keypad, (int)(sizeof(keypad) / sizeof(keypad[0])), 4);
	makeKeys(&sciKeys, sci, scientific, (int)(sizeof(scientific) / sizeof(scientific[0])), 4);
	makeKeys(&sciPad, sci, keypad, (int)(sizeof(keypad) / sizeof(keypad[0])), 4);
	regLabel = WMCreateLabel(fin);
	WMSetLabelTextAlignment(regLabel, WACenter);
	makeKeys(&finKeys, fin, financial, (int)(sizeof(financial) / sizeof(financial[0])), 4);
	makeKeys(&finPad, fin, keypad, (int)(sizeof(keypad) / sizeof(keypad[0])), 4);
	layout();
	showRegisters();
	WMSetViewNotifySizeChanges(WMWidgetView(win), True);
	WMAddNotificationObserver(resized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(win));
	WMAddNotificationObserver(resized, NULL, WMWindowZoomDidChangeNotification, win);

	WMCreateEventHandler(WMWidgetView(win), KeyPressMask, keyHandler, NULL);
	showDisplay();
	WMRealizeWidget(win);
	WMMapSubwidgets(display);
	WMMapSubwidgets(basic);
	WMMapSubwidgets(sci);
	WMMapSubwidgets(fin);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	if (snap) {
		snapshot(snap);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
