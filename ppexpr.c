#include <ctype.h>
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "util.h"
#include "cc.h"

struct ppval {
	unsigned long long u;
	bool uns;
};

struct ppparser {
	const struct token *tok;
	size_t ntoken;
	size_t pos;
	struct location fallback;
};

static struct ppval
signedval(long long v)
{
	struct ppval r;

	r.u = (unsigned long long)v;
	r.uns = false;
	return r;
}

static struct ppval
unsignedval(unsigned long long u)
{
	struct ppval r;

	r.u = u;
	r.uns = true;
	return r;
}

static struct ppval
boolval(bool b)
{
	return signedval(b ? 1 : 0);
}

static struct ppval
zeroval(void)
{
	return signedval(0);
}

static const struct token *
curtok(struct ppparser *p)
{
	static const struct token eof = {.kind = TNONE};
	return p->pos < p->ntoken ? &p->tok[p->pos] : &eof;
}

static struct location
curloc(struct ppparser *p)
{
	if (p->pos < p->ntoken)
		return p->tok[p->pos].loc;
	return p->fallback;
}

static bool
accept(struct ppparser *p, enum tokenkind kind)
{
	if (curtok(p)->kind != kind)
		return false;
	++p->pos;
	return true;
}

static void
ppexpect(struct ppparser *p, enum tokenkind kind, const char *msg)
{
	if (curtok(p)->kind != kind) {
		struct location loc = curloc(p);
		error(&loc, "expected %s in #if expression", msg);
	}
	++p->pos;
}

static int
digitvalue(int c, int base)
{
	if (c >= '0' && c <= '9')
		c -= '0';
	else if (c >= 'a' && c <= 'f')
		c = c - 'a' + 10;
	else if (c >= 'A' && c <= 'F')
		c = c - 'A' + 10;
	else
		return -1;
	return c < base ? c : -1;
}

static struct ppval
parseinteger(struct ppparser *p, const struct token *t)
{
	const char *s, *q;
	unsigned long long v;
	bool uns;
	int base, d, digits;
	struct location loc;

	(void)p;
	loc = t->loc;
	s = t->lit;
	if (!s || !*s)
		error(&loc, "invalid integer constant in #if expression");
	q = s;
	base = 10;
	if (*q == '0') {
		if (q[1] == 'x' || q[1] == 'X') {
			base = 16;
			q += 2;
		} else if (q[1] == 'b' || q[1] == 'B') {
			base = 2;
			q += 2;
		} else if (isdigit((unsigned char)q[1])) {
			base = 8;
		}
	}
	v = 0;
	digits = 0;
	for (;;) {
		if (*q == '\'') {
			++q;
			continue;
		}
		d = digitvalue((unsigned char)*q, base);
		if (d < 0)
			break;
		v = v * (unsigned)base + (unsigned)d;
		++digits;
		++q;
	}
	if (!digits)
		error(&loc, "invalid integer constant '%s' in #if expression", s);
	uns = false;
	while (*q) {
		if (*q == 'u' || *q == 'U') {
			if (uns)
				error(&loc, "invalid suffix on integer constant '%s'", s);
			uns = true;
			++q;
		} else if (*q == 'l' || *q == 'L') {
			if (q[1] == *q)
				q += 2;
			else
				++q;
		} else {
			error(&loc, "invalid integer constant '%s' in #if expression", s);
		}
	}
	if (v > (unsigned long long)LLONG_MAX)
		uns = true;
	return uns ? unsignedval(v) : signedval((long long)v);
}

static int
escapechar(const char **pos)
{
	const char *s;
	int c, v, n;

	s = *pos;
	if (*s != '\\') {
		*pos = s + 1;
		return (unsigned char)*s;
	}
	++s;
	c = (unsigned char)*s++;
	switch (c) {
	case 'a': v = '\a'; break;
	case 'b': v = '\b'; break;
	case 'f': v = '\f'; break;
	case 'n': v = '\n'; break;
	case 'r': v = '\r'; break;
	case 't': v = '\t'; break;
	case 'v': v = '\v'; break;
	case '\\': v = '\\'; break;
	case '\'': v = '\''; break;
	case '"': v = '"'; break;
	case '?': v = '?'; break;
	case 'x':
		v = 0;
		for (n = 0; isxdigit((unsigned char)*s); ++s, ++n)
			v = v * 16 + digitvalue((unsigned char)*s, 16);
		if (!n)
			v = 0;
		break;
	default:
		if (c >= '0' && c <= '7') {
			v = c - '0';
			for (n = 1; n < 3 && *s >= '0' && *s <= '7'; ++s, ++n)
				v = v * 8 + (*s - '0');
		} else {
			v = c;
		}
		break;
	}
	*pos = s;
	return v;
}

static struct ppval
parsechar(struct ppparser *p, const struct token *t)
{
	const char *s, *end;
	unsigned long long v;
	int c;

	(void)p;
	s = t->lit;
	if (!s)
		error(&t->loc, "invalid character constant in #if expression");
	s = strchr(s, '\'');
	if (!s)
		error(&t->loc, "invalid character constant in #if expression");
	++s;
	end = strrchr(s, '\'');
	if (!end || end < s)
		error(&t->loc, "invalid character constant in #if expression");
	v = 0;
	while (s < end) {
		c = escapechar(&s);
		v = v << 8 | ((unsigned)c & 0xff);
	}
	return signedval((long long)v);
}

static struct ppval parseexpr(struct ppparser *, bool);
static struct ppval parsecond(struct ppparser *, bool);

static struct ppval
parseprimary(struct ppparser *p, bool eval)
{
	const struct token *t;
	struct ppval v;

	t = curtok(p);
	switch (t->kind) {
	case TNUMBER:
		++p->pos;
		v = parseinteger(p, t);
		return eval ? v : zeroval();
	case TCHARCONST:
		++p->pos;
		v = parsechar(p, t);
		return eval ? v : zeroval();
	case TLPAREN:
		++p->pos;
		v = parseexpr(p, eval);
		ppexpect(p, TRPAREN, "')'");
		return v;
	case TTRUE:
		++p->pos;
		return eval ? boolval(true) : zeroval();
	case TFALSE:
		++p->pos;
		return eval ? boolval(false) : zeroval();
	default:
		if (t->kind >= TPPIDENT) {
			++p->pos;
			return zeroval();
		}
		{
			struct location loc = curloc(p);
			error(&loc, "invalid token in #if expression");
		}
	}
	return zeroval();
}

static struct ppval
parseunary(struct ppparser *p, bool eval)
{
	struct ppval v;

	if (accept(p, TADD))
		return parseunary(p, eval);
	if (accept(p, TSUB)) {
		v = parseunary(p, eval);
		if (!eval)
			return zeroval();
		v.u = -v.u;
		return v;
	}
	if (accept(p, TBNOT)) {
		v = parseunary(p, eval);
		if (!eval)
			return zeroval();
		v.u = ~v.u;
		return v;
	}
	if (accept(p, TLNOT)) {
		v = parseunary(p, eval);
		if (!eval)
			return zeroval();
		return boolval(v.u == 0);
	}
	return parseprimary(p, eval);
}

static struct ppval
binaryop(struct ppparser *p, int op, struct ppval l, struct ppval r, bool eval)
{
	bool uns;
	struct ppval res;
	struct location loc;

	loc = curloc(p);
	if (!eval)
		return zeroval();
	uns = l.uns || r.uns;
	switch (op) {
	case TADD:
		res.u = l.u + r.u;
		res.uns = uns;
		return res;
	case TSUB:
		res.u = l.u - r.u;
		res.uns = uns;
		return res;
	case TMUL:
		res.u = l.u * r.u;
		res.uns = uns;
		return res;
	case TDIV:
	case TMOD:
		if (r.u == 0) {
			error(&loc, "division by zero in #if expression");
		}
		if (uns) {
			res.u = op == TDIV ? l.u / r.u : l.u % r.u;
			res.uns = true;
		} else if ((long long)l.u == LLONG_MIN && (long long)r.u == -1) {
			res = signedval(op == TDIV ? LLONG_MIN : 0);
		} else {
			res.u = op == TDIV ?
				(unsigned long long)((long long)l.u / (long long)r.u) :
				(unsigned long long)((long long)l.u % (long long)r.u);
			res.uns = false;
		}
		return res;
	case TSHL:
	case TSHR:
		if (r.u >= 64) {
			error(&loc, "shift count out of range in #if expression");
		}
		res.uns = l.uns;
		if (op == TSHL) {
			res.u = l.u << r.u;
		} else if (l.uns) {
			res.u = l.u >> r.u;
		} else {
			res.u = (unsigned long long)((long long)l.u >> r.u);
		}
		return res;
	case TLESS:
	case TGREATER:
	case TLEQ:
	case TGEQ:
	case TEQL:
	case TNEQ:
		{
			bool cmp;
			if (uns) {
				switch (op) {
				case TLESS: cmp = l.u < r.u; break;
				case TGREATER: cmp = l.u > r.u; break;
				case TLEQ: cmp = l.u <= r.u; break;
				case TGEQ: cmp = l.u >= r.u; break;
				case TEQL: cmp = l.u == r.u; break;
				default: cmp = l.u != r.u; break;
				}
			} else {
				long long a = (long long)l.u, b = (long long)r.u;
				switch (op) {
				case TLESS: cmp = a < b; break;
				case TGREATER: cmp = a > b; break;
				case TLEQ: cmp = a <= b; break;
				case TGEQ: cmp = a >= b; break;
				case TEQL: cmp = a == b; break;
				default: cmp = a != b; break;
				}
			}
			return boolval(cmp);
		}
	case TBAND:
		res.u = l.u & r.u;
		res.uns = uns;
		return res;
	case TXOR:
		res.u = l.u ^ r.u;
		res.uns = uns;
		return res;
	case TBOR:
		res.u = l.u | r.u;
		res.uns = uns;
		return res;
	}
	return zeroval();
}

static struct ppval
parsebinary(struct ppparser *p, bool eval, int minprec)
{
	static const struct {
		enum tokenkind kind;
		int prec;
	} ops[] = {
		{TMUL, 10}, {TDIV, 10}, {TMOD, 10},
		{TADD, 9}, {TSUB, 9},
		{TSHL, 8}, {TSHR, 8},
		{TLESS, 7}, {TGREATER, 7}, {TLEQ, 7}, {TGEQ, 7},
		{TEQL, 6}, {TNEQ, 6},
		{TBAND, 5},
		{TXOR, 4},
		{TBOR, 3},
	};
	struct ppval l, r;
	size_t i;
	int prec;

	l = parseunary(p, eval);
	for (;;) {
		prec = -1;
		for (i = 0; i < countof(ops); ++i) {
			if (curtok(p)->kind == ops[i].kind) {
				prec = ops[i].prec;
				break;
			}
		}
		if (prec < minprec || prec == -1)
			break;
		{
			enum tokenkind op = ops[i].kind;
			++p->pos;
			r = parsebinary(p, eval, prec + 1);
			l = binaryop(p, op, l, r, eval);
		}
	}
	return l;
}

static struct ppval
parseland(struct ppparser *p, bool eval)
{
	struct ppval l, r;

	l = parsebinary(p, eval, 3);
	while (accept(p, TLAND)) {
		r = parsebinary(p, eval && l.u != 0, 3);
		if (eval)
			l = boolval(l.u != 0 && r.u != 0);
		else
			l = zeroval();
	}
	return l;
}

static struct ppval
parselor(struct ppparser *p, bool eval)
{
	struct ppval l, r;

	l = parseland(p, eval);
	while (accept(p, TLOR)) {
		r = parseland(p, eval && l.u == 0);
		if (eval)
			l = boolval(l.u != 0 || r.u != 0);
		else
			l = zeroval();
	}
	return l;
}

static struct ppval
parsecond(struct ppparser *p, bool eval)
{
	struct ppval cond, t, f;

	cond = parselor(p, eval);
	if (!accept(p, TQUESTION))
		return cond;
	t = parseexpr(p, eval && cond.u != 0);
	ppexpect(p, TCOLON, "':' in conditional expression");
	f = parsecond(p, eval && cond.u == 0);
	if (!eval)
		return zeroval();
	return cond.u != 0 ? t : f;
}

static struct ppval
parseexpr(struct ppparser *p, bool eval)
{
	struct ppval v;

	v = parsecond(p, eval);
	while (accept(p, TCOMMA))
		v = parsecond(p, eval);
	return v;
}

unsigned long long
ppexpr(const struct token *tokens, size_t ntoken, const struct location *loc)
{
	struct ppparser p;
	struct ppval v;

	p.tok = tokens;
	p.ntoken = ntoken;
	p.pos = 0;
	p.fallback = *loc;
	if (ntoken == 0)
		error(loc, "#if with no expression");
	v = parseexpr(&p, true);
	if (p.pos != p.ntoken) {
		struct location loc = curloc(&p);
		error(&loc, "unexpected token in #if expression");
	}
	return v.u;
}
