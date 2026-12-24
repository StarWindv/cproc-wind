#include <assert.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "util.h"
#include "cc.h"
#include "ppint.h"

enum ppflags ppflags;

struct array ctx;
static unsigned long long counter;

char *
xstrdup(const char *s)
{
	size_t n;
	char *p;

	n = strlen(s);
	p = xmalloc(n + 1);
	memcpy(p, s, n + 1);
	return p;
}

char *
xstrndup(const char *s, size_t n)
{
	char *p;

	p = xmalloc(n + 1);
	memcpy(p, s, n);
	p[n] = '\0';
	return p;
}

bool
tokenisword(const struct token *t, const char *word)
{
	return t->kind >= TPPIDENT && strcmp(tokenstr(t->kind), word) == 0;
}

/* find the index of a macro parameter with the given name */
size_t
macroparam(struct macro *m, struct token *t)
{
	size_t i;

	if (t->kind >= TPPIDENT) {
		for (i = 0; i < m->nparam; ++i) {
			if (strcmp(m->param[i].name, tokenstr(t->kind)) == 0)
				return i;
		}
	}
	return (size_t)-1;
}

/* lookup a macro by name */
struct macro *
macroget(enum tokenkind ident)
{
	if (ident < TPPIDENT)
		return NULL;
	return arraygetptr(&macros, ident - TPPIDENT);
}

bool
macrodefined(enum tokenkind ident)
{
	return macroget(ident) != NULL;
}

static void
macrodone(struct macro *m)
{
	m->hide = false;
}

static struct token *
framenext(struct frame *f)
{
	return f->ntoken--, f->token++;
}

static void
framefree(struct frame *f)
{
	if (f->macro)
		macrodone(f->macro);
	free(f->owned);
}

void
ctxpush(struct token *t, size_t n, struct macro *m, struct token *owned)
{
	struct frame *f;

	f = arrayadd(&ctx, sizeof(*f));
	f->token = t;
	f->ntoken = n;
	f->macro = m;
	f->owned = owned;
}

void
ctxprune(void)
{
	struct frame *f;

	while (ctx.len) {
		f = arraylast(&ctx, sizeof(*f));
		if (f->ntoken)
			break;
		framefree(f);
		ctx.len -= sizeof(*f);
	}
}

/* get the next token from the context */
struct token *
ctxnext(void)
{
	struct frame *f;

	for (;;) {
		f = arraylast(&ctx, sizeof(*f));
		if (!f)
			return NULL;
		if (f->ntoken)
			return framenext(f);
		framefree(f);
		ctx.len -= sizeof(*f);
	}
}

void
stringize(struct array *buf, struct token *t)
{
	const char *lit;

	if ((t->space || t->kind == TNEWLINE) && buf->len > 1 && ((char *)buf->val)[buf->len - 1] != ' ')
		arrayaddbuf(buf, " ", 1);
	lit = t->lit ? t->lit : tokenstr(t->kind);
	if (t->kind == TSTRINGLIT || t->kind == TCHARCONST) {
		for (; *lit; ++lit) {
			if (*lit == '\\' || *lit == '"')
				arrayaddbuf(buf, "\\", 1);
			arrayaddbuf(buf, lit, 1);
		}
	} else if (lit) {
		arrayaddbuf(buf, lit, strlen(lit));
	}
}

const char *
tokenspell(const struct token *t)
{
	if (t->lit)
		return t->lit;
	return tokenstr(t->kind);
}

static bool
isppnumber(const char *s)
{
	return isdigit((unsigned char)s[0]) || (s[0] == '.' && isdigit((unsigned char)s[1]));
}

static struct token
pastetokens(struct token l, struct token r, struct location loc)
{
	const char *ls, *rs;
	char *s;
	size_t ll, rl, i, n;
	bool ident;
	int kind;
	struct token t;

	ls = tokenspell(&l);
	rs = tokenspell(&r);
	ll = strlen(ls);
	rl = strlen(rs);
	n = ll + rl;
	s = xmalloc(n + 1);
	memcpy(s, ls, ll);
	memcpy(s + ll, rs, rl);
	s[n] = '\0';
	memset(&t, 0, sizeof t);
	t.loc = loc;
	t.space = l.space;
	if (isppnumber(s)) {
		t.kind = TNUMBER;
		t.lit = s;
		return t;
	}
	if (n >= 2 && (s[n - 1] == '"' || s[n - 1] == '\'')) {
		char quote = s[n - 1];
		ident = true;
		for (i = 0; i + 1 < n - 1 && ident; ++i) {
			char c = s[i];
			if (!(isalnum((unsigned char)c) || c == '_'))
				ident = false;
		}
		if (ident) {
			t.kind = quote == '"' ? TSTRINGLIT : TCHARCONST;
			t.lit = s;
			return t;
		}
	}
	ident = true;
	for (i = 0; i < n; ++i) {
		char c = s[i];
		if (i == 0 ? !(isalpha((unsigned char)c) || c == '_') :
		    !(isalnum((unsigned char)c) || c == '_')) {
			ident = false;
			break;
		}
	}
	if (ident) {
		t.kind = tokenget(s, n);
		free(s);
		return t;
	}
	kind = tokenfind(s, n);
	if (kind < 0)
		error(&loc, "pasting '%s' and '%s' does not give a valid preprocessing token", ls, rs);
	t.kind = kind;
	free(s);
	return t;
}

static void
appendseq(struct array *out, struct token *seq, size_t n, bool space)
{
	struct token t;

	if (n == 0)
		return;
	t = seq[0];
	t.space = space;
	arrayaddbuf(out, &t, sizeof t);
	if (n > 1)
		arrayaddbuf(out, seq + 1, (n - 1) * sizeof *seq);
}

static bool expand(struct token *);

static struct token *
resolvebody(struct macro *m, struct macroarg *args, struct location callloc, bool callspace, size_t *nout)
{
	struct array out = {0};
	struct token *bt, *seq, t, hash;
	size_t idx, i, nseq;
	bool pendingpaste, rightpaste, usepaste, first;

	pendingpaste = false;
	for (i = 0; i < m->ntoken; ++i) {
		bt = &m->token[i];
		first = i == 0;
		if (bt->kind == THASHHASH) {
			pendingpaste = true;
			continue;
		}
		if (m->kind == MACROFUNC && bt->kind == THASH) {
			hash = *bt;
			if (++i >= m->ntoken)
				error(&bt->loc, "'#' is not followed by a macro parameter");
			bt = &m->token[i];
			idx = macroparam(m, bt);
			if (idx == (size_t)-1)
				error(&bt->loc, "'#' is not followed by a macro parameter");
			t = args[idx].str;
			t.loc = callloc;
			t.space = first ? callspace : hash.space;
			t.hide = false;
			if (pendingpaste && out.len > 0) {
				struct token *last = arraylast(&out, sizeof(*last));
				*last = pastetokens(*last, t, callloc);
			} else {
				arrayaddbuf(&out, &t, sizeof t);
			}
			pendingpaste = false;
			continue;
		}
		if (m->kind == MACROFUNC && bt->kind >= TPPIDENT && (idx = macroparam(m, bt)) != (size_t)-1) {
			rightpaste = i + 1 < m->ntoken && m->token[i + 1].kind == THASHHASH;
			usepaste = pendingpaste || rightpaste;
			if (usepaste) {
				seq = args[idx].raw;
				nseq = args[idx].nraw;
			} else {
				seq = args[idx].exp;
				nseq = args[idx].nexp;
			}
			if (pendingpaste) {
				pendingpaste = false;
				if ((m->param[idx].flags & PARAMVAR) && out.len > 0) {
					struct token *last = arraylast(&out, sizeof(*last));
					if (last->kind == TCOMMA) {
						if (nseq == 0) {
							out.len -= sizeof(*last);
						} else {
							arrayaddbuf(&out, seq, nseq * sizeof *seq);
						}
						continue;
					}
				}
				if (nseq > 0) {
					if (out.len > 0) {
						struct token *last = arraylast(&out, sizeof(*last));
						*last = pastetokens(*last, seq[0], callloc);
						if (nseq > 1)
							arrayaddbuf(&out, seq + 1, (nseq - 1) * sizeof *seq);
					} else {
						appendseq(&out, seq, nseq, first ? callspace : bt->space);
					}
				}
			} else {
				appendseq(&out, seq, nseq, first ? callspace : bt->space);
			}
			continue;
		}
		t = *bt;
		t.loc = callloc;
		t.hide = false;
		if (first)
			t.space = callspace;
		if (pendingpaste) {
			pendingpaste = false;
			if (out.len > 0) {
				struct token *last = arraylast(&out, sizeof(*last));
				*last = pastetokens(*last, t, callloc);
			} else {
				arrayaddbuf(&out, &t, sizeof t);
			}
		} else {
			arrayaddbuf(&out, &t, sizeof t);
		}
	}
	*nout = out.len / sizeof(struct token);
	return out.val;
}

static void
pushmacro(struct macro *m, struct token *out, size_t nout)
{
	ctxpush(out, nout, m, out);
	m->hide = true;
}

static bool
peekparen(void)
{
	static struct array pending;
	struct token *t;
	struct frame *f;

	t = ctxnext();
	if (t) {
		if (t->kind == TLPAREN)
			return true;
		f = arraylast(&ctx, sizeof(*f));
		--f->token;
		++f->ntoken;
		return false;
	}
	pending.len = 0;
	do {
		t = arrayadd(&pending, sizeof(*t));
		nextraw(t);
	} while (t->kind == TNEWLINE && t->kind != TEOF);
	if (t->kind == TLPAREN)
		return true;
	t = pending.val;
	ctxpush(t, pending.len / sizeof(*t), NULL, NULL);
	return false;
}

static struct token *
rawnext(void)
{
	struct token *t;

	t = ctxnext();
	if (!t) {
		t = &tok;
		nextraw(t);
	}
	return t;
}

void
expandtokens(struct token *tokens, size_t ntoken, struct array *out)
{
	struct token *buf, *t;

	if (ntoken == 0)
		return;
	buf = xmalloc((ntoken + 1) * sizeof(*buf));
	memcpy(buf, tokens, ntoken * sizeof(*buf));
	memset(&buf[ntoken], 0, sizeof(buf[ntoken]));
	buf[ntoken].kind = TEOF;
	buf[ntoken].loc = tokens[0].loc;
	ctxpush(buf, ntoken + 1, NULL, buf);
	for (;;) {
		t = ctxnext();
		if (!t)
			break;
		if (t->kind == TEOF)
			break;
		if (expand(t))
			continue;
		arrayaddbuf(out, t, sizeof(*t));
	}
	ctxprune();
}

static void
expandfunc(struct macro *m, struct location callloc, bool callspace)
{
	struct macroarg *arg;
	struct array tok = {0}, e, str;
	struct token t, *rawbase, *out;
	struct macroparam *p;
	size_t *off, *cnt, i, nout, start, n;
	int paren;
	bool done;

	n = m->nparam ? m->nparam : 1;
	arg = xreallocarray(NULL, n, sizeof(*arg));
	memset(arg, 0, n * sizeof(*arg));
	off = xreallocarray(NULL, n, sizeof(*off));
	cnt = xreallocarray(NULL, n, sizeof(*cnt));
	memset(off, 0, n * sizeof(*off));
	memset(cnt, 0, n * sizeof(*cnt));
	done = false;
	t = *rawnext();
	if (m->nparam == 0) {
		while (t.kind == TNEWLINE)
			t = *rawnext();
		if (t.kind != TRPAREN)
			error(&t.loc, "too many arguments for macro '%s'", m->name);
		done = true;
	}
	for (i = 0; !done && i < m->nparam; ++i) {
		p = &m->param[i];
		start = tok.len / sizeof(struct token);
		paren = 0;
		for (;;) {
			if (t.kind == TEOF)
				error(&t.loc, "EOF when reading macro parameters");
			if (paren == 0 && t.kind == TRPAREN)
				break;
			if (paren == 0 && t.kind == TCOMMA && !(p->flags & PARAMVAR))
				break;
			if (t.kind == TLPAREN)
				++paren;
			else if (t.kind == TRPAREN)
				--paren;
			arrayaddbuf(&tok, &t, sizeof t);
			t = *rawnext();
		}
		off[i] = start;
		cnt[i] = tok.len / sizeof(struct token) - start;
		if (t.kind == TRPAREN) {
			if (i + 1 == m->nparam) {
				done = true;
			} else if (i + 2 == m->nparam && (m->param[i + 1].flags & PARAMVAR)) {
				off[i + 1] = tok.len / sizeof(struct token);
				cnt[i + 1] = 0;
				done = true;
			} else {
				error(&t.loc, "not enough arguments for macro '%s'", m->name);
			}
		} else if (t.kind == TCOMMA) {
			if (i + 1 == m->nparam)
				error(&t.loc, "too many arguments for macro '%s'", m->name);
			t = *rawnext();
		}
	}
	rawbase = tok.len ? xmalloc(tok.len) : NULL;
	if (rawbase)
		memcpy(rawbase, tok.val, tok.len);
	for (i = 0; i < m->nparam; ++i) {
		arg[i].raw = rawbase ? rawbase + off[i] : NULL;
		arg[i].nraw = cnt[i];
	}
	free(tok.val);

	for (i = 0; i < m->nparam; ++i) {
		p = &m->param[i];
		if (p->flags & PARAMSTR) {
			str = (struct array){0};
			arrayaddbuf(&str, "\"", 1);
			for (start = 0; start < arg[i].nraw; ++start)
				stringize(&str, &arg[i].raw[start]);
			arrayaddbuf(&str, "\"", 2);
			arg[i].str = (struct token){
				.kind = TSTRINGLIT,
				.lit = str.val,
			};
		}
		if (p->flags & PARAMTOK) {
			e = (struct array){0};
			expandtokens(arg[i].raw, arg[i].nraw, &e);
			arg[i].exp = e.val;
			arg[i].nexp = e.len / sizeof(struct token);
		}
	}
	out = resolvebody(m, arg, callloc, callspace, &nout);
	for (i = 0; i < m->nparam; ++i)
		free(arg[i].exp);
	free(rawbase);
	free(arg);
	free(off);
	free(cnt);
	pushmacro(m, out, nout);
}

static void
pushspecial(struct macro *m, struct token *t)
{
	struct token *out;
	char buf[128];
	const char *s;
	size_t i;

	out = xmalloc(sizeof(*out));
	*out = *t;
	out->hide = true;
	out->lit = NULL;
	if (strcmp(m->name, "__LINE__") == 0) {
		snprintf(buf, sizeof buf, "%zu", t->loc.line);
		out->kind = TNUMBER;
		out->lit = xstrdup(buf);
	} else if (strcmp(m->name, "__FILE__") == 0) {
		s = t->loc.file ? t->loc.file : "<unknown>";
		out->kind = TSTRINGLIT;
		out->lit = xmalloc(strlen(s) * 2 + 3);
		i = 0;
		out->lit[i++] = '"';
		for (; *s; ++s) {
			if (*s == '\\' || *s == '"')
				out->lit[i++] = '\\';
			out->lit[i++] = *s;
		}
		out->lit[i++] = '"';
		out->lit[i] = '\0';
	} else if (strcmp(m->name, "__COUNTER__") == 0) {
		snprintf(buf, sizeof buf, "%llu", counter++);
		out->kind = TNUMBER;
		out->lit = xstrdup(buf);
	} else {
		out->kind = TNUMBER;
		out->lit = xstrdup("0");
	}
	ctxpush(out, 1, NULL, out);
}

static bool
expand(struct token *t)
{
	struct macro *m;
	struct token *out;
	size_t nout;

	if (t->kind < TPPIDENT)
		return false;
	m = macroget(t->kind);
	if (!m || m->hide)
		t->hide = true;
	if (t->hide)
		return false;
	if (m->kind == MACROSPECIAL) {
		pushspecial(m, t);
		return true;
	}
	if (m->kind == MACROFUNC) {
		if (!peekparen())
			return false;
		expandfunc(m, t->loc, t->space);
	} else {
		out = resolvebody(m, NULL, t->loc, t->space, &nout);
		pushmacro(m, out, nout);
	}
	return true;
}

void
next(void)
{
	struct token *t;

	do {
		t = rawnext();
	} while (expand(t) || (t->kind == TNEWLINE && !(ppflags & PPNEWLINE)));
	tok = *t;

	/* keyword aliases */
	switch (tok.kind) {
	case ALIAS_ALIGNAS:       tok.kind = TALIGNAS;       break;
	case ALIAS_ALIGNOF:       tok.kind = TALIGNOF;       break;
	case ALIAS_BOOL:          tok.kind = TBOOL;          break;
	case ALIAS__INLINE:
	case ALIAS__INLINE__:     tok.kind = TINLINE;        break;
	case ALIAS__SIGNED:
	case ALIAS__SIGNED__:     tok.kind = TSIGNED;        break;
	case ALIAS_STATIC_ASSERT: tok.kind = TSTATIC_ASSERT; break;
	case ALIAS_THREAD_LOCAL:
	case ALIAS__THREAD:       tok.kind = TTHREAD_LOCAL;  break;
	case ALIAS__TYPEOF:
	case ALIAS__TYPEOF__:     tok.kind = TTYPEOF;        break;
	case ALIAS__VOLATILE__:   tok.kind = TVOLATILE;      break;
	case ALIAS__ASM:          tok.kind = T__ASM__;       break;
	}
}

bool
peek(enum tokenkind kind)
{
	static struct token pending;
	struct token old;

	old = tok;
	next();
	if (tok.kind == kind) {
		next();
		return true;
	}
	pending = tok;
	tok = old;
	ctxpush(&pending, 1, NULL, NULL);
	return false;
}

char *
expect(enum tokenkind kind, const char *msg)
{
	char *lit;

	lit = tokencheck(&tok, kind, msg);
	next();

	return lit;
}

bool
consume(enum tokenkind kind)
{
	if (tok.kind != kind)
		return false;
	next();
	return true;
}
