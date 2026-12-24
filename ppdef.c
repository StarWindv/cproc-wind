#include <assert.h>
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "util.h"
#include "cc.h"
#include "ppint.h"

struct array macros;

static void
macrodel(struct macro *m)
{
	free(m->param);
	free(m->token);
	free(m);
}

/* check if two macro definitions are equal, as in C11 6.10.3p2 */
static bool
macroequal(struct macro *m1, struct macro *m2)
{
	struct macroparam *p1, *p2;
	struct token *t1, *t2;

	if (m1->kind != m2->kind)
		return false;
	if (m1->kind == MACROFUNC) {
		if (m1->nparam != m2->nparam)
			return false;
		for (p1 = m1->param, p2 = m2->param; m1->nparam && p1 < m1->param + m1->nparam; ++p1, ++p2) {
			if (strcmp(p1->name, p2->name) != 0 || p1->flags != p2->flags)
				return false;
		}
	}
	if (m1->ntoken != m2->ntoken)
		return false;
	for (t1 = m1->token, t2 = m2->token; t1 < m1->token + m1->ntoken; ++t1, ++t2) {
		if (t1->kind != t2->kind)
			return false;
		if (t1->lit && strcmp(t1->lit, t2->lit) != 0)
			return false;
	}
	return true;
}

/* find the index of a macro parameter with the given name */
static bool
macrovarargs(struct macro *m)
{
	return m->kind == MACROFUNC && m->nparam > 0 && m->param[m->nparam - 1].flags & PARAMVAR;
}

void
installmacro(enum macrokind kind, enum tokenkind ident, char *name, struct macroparam *params, size_t nparam, struct token *body, size_t nbody, struct location loc)
{
	struct macro *m, *other;
	size_t i, j, idx;

	if (ident < TPPIDENT)
		error(&loc, "invalid macro name '%s'", name);
	m = xmalloc(sizeof(*m));
	memset(m, 0, sizeof(*m));
	m->kind = kind;
	m->name = name;
	m->param = params;
	m->nparam = nparam;
	m->token = body;
	m->ntoken = nbody;
	for (i = 0; i < nparam; ++i) {
		for (j = i + 1; j < nparam; ++j) {
			if (strcmp(params[i].name, params[j].name) == 0)
				error(&loc, "duplicate macro parameter '%s'", params[i].name);
		}
	}
	for (i = 0; i < nbody; ++i) {
		if (kind == MACROFUNC && body[i].kind == THASH) {
			if (i + 1 >= nbody)
				error(&body[i].loc, "'#' is not followed by a macro parameter");
			idx = macroparam(m, &body[i + 1]);
			if (idx == (size_t)-1)
				error(&body[i + 1].loc, "'#' is not followed by a macro parameter");
			params[idx].flags |= PARAMSTR;
			++i;
			continue;
		}
		if (body[i].kind == THASHHASH) {
			if (i == 0 || i + 1 == nbody)
				error(&body[i].loc, "'##' cannot appear at either end of macro expansion");
			continue;
		}
		if (kind == MACROFUNC && body[i].kind >= TPPIDENT) {
			idx = macroparam(m, &body[i]);
			if (idx != (size_t)-1) {
				if ((i > 0 && body[i - 1].kind == THASHHASH) ||
				    (i + 1 < nbody && body[i + 1].kind == THASHHASH))
					params[idx].flags |= PARAMPASTE;
				else if (!(i > 0 && body[i - 1].kind == THASH))
					params[idx].flags |= PARAMTOK;
			}
		}
		if (body[i].kind == T__VA_ARGS__ && !macrovarargs(m))
			error(&body[i].loc, "__VA_ARGS__ can only be used in variadic function-like macros");
	}
	i = ident - TPPIDENT;
	other = arraysetptr(&macros, i, m);
	if (other) {
		if (!macroequal(m, other))
			error(&loc, "redefinition of macro '%s'", name);
		macrodel(other);
	}
}

static void
removeident(enum tokenkind ident)
{
	struct macro *m;

	if (ident < TPPIDENT)
		return;
	m = macroget(ident);
	if (m) {
		macrodel(m);
		((void **)macros.val)[ident - TPPIDENT] = NULL;
	}
}

void
define(void)
{
	struct token cur;
	struct macroparam *p;
	struct array params = {0}, repl = {0};
	enum tokenkind ident;
	char *name;
	bool isfunc;

	ident = tok.kind;
	name = tokencheck(&tok, TPPIDENT, "after #define");
	scan(&cur);
	isfunc = false;
	if (cur.kind == TLPAREN && !cur.space) {
		isfunc = true;
		p = NULL;
		for (;;) {
			scan(&cur);
			if (cur.kind == TRPAREN)
				break;
			if (p) {
				if (p->flags & PARAMVAR)
					tokencheck(&cur, TRPAREN, "after '...'");
				tokencheck(&cur, TCOMMA, "or ')' after macro parameter");
				scan(&cur);
			}
			p = arrayadd(&params, sizeof(*p));
			p->flags = 0;
			if (cur.kind == TELLIPSIS) {
				p->name = "__VA_ARGS__";
				p->flags |= PARAMVAR;
			} else {
				p->name = tokencheck(&cur, TPPIDENT, "of macro parameter name or '...'");
			}
		}
		scan(&cur);
	}
	while (cur.kind != TNEWLINE && cur.kind != TEOF) {
		arrayaddbuf(&repl, &cur, sizeof cur);
		scan(&cur);
	}
	installmacro(
		isfunc ? MACROFUNC : MACROOBJ,
		ident, name, params.val, params.len / sizeof(struct macroparam),
		repl.val, repl.len / sizeof(struct token), tok.loc
	);
	tok = cur;
}

void
undefine(void)
{
	enum tokenkind ident;

	ident = tok.kind;
	tokencheck(&tok, TPPIDENT, "after #undef");
	removeident(ident);
	for (;;) {
		scan(&tok);
		if (tok.kind == TNEWLINE || tok.kind == TEOF)
			break;
	}
}

static struct token *
tokenizestring(const char *s, size_t *ntoken, struct location loc)
{
	struct array out = {0};
	const char *start, *p;
	struct token t;
	size_t len, pre;
	int kind;

	p = s;
	while (*p) {
		bool space = false;
		while (*p && isspace((unsigned char)*p)) {
			space = true;
			++p;
		}
		if (!*p)
			break;
		memset(&t, 0, sizeof t);
		t.loc = loc;
		t.space = space;
		if (isalpha((unsigned char)*p) || *p == '_') {
			start = p;
			if ((p[0] == 'u' && p[1] == '8' &&
			     (p[2] == '"' || p[2] == '\'')) ||
			    ((p[0] == 'L' || p[0] == 'u' || p[0] == 'U') &&
			     (p[1] == '"' || p[1] == '\''))) {
				pre = p[0] == 'u' && p[1] == '8' ? 2 : 1;
				p += pre;
				goto literal;
			}
			do {
				++p;
			} while (isalnum((unsigned char)*p) || *p == '_');
			t.kind = tokenget(start, p - start);
		} else if (isdigit((unsigned char)*p) || (*p == '.' && isdigit((unsigned char)p[1]))) {
			start = p;
			while (*p) {
				if (isalnum((unsigned char)*p) || *p == '_' || *p == '.' ||
				    *p == '\'') {
					++p;
				} else if ((*p == '+' || *p == '-') && p > start &&
					   strchr("eEpP", p[-1])) {
					++p;
				} else {
					break;
				}
			}
			t.kind = TNUMBER;
			t.lit = xstrndup(start, p - start);
		} else if (*p == '"' || *p == '\'') {
			pre = 0;
			start = p;
			goto literal;
		} else {
			bool found = false;
			start = p;
			for (len = 3; len > 0; --len) {
				if (strlen(p) < len)
					continue;
				kind = tokenfind(p, len);
				if (kind >= 0) {
					t.kind = kind;
					p += len;
					found = true;
					break;
				}
			}
			if (!found)
				error(&loc, "invalid character '%c' in macro definition", *p);
		}
		arrayaddbuf(&out, &t, sizeof t);
		continue;
	literal:
		{
			char quote = *p++;
			while (*p && *p != quote) {
				if (*p == '\\' && p[1])
					p += 2;
				else
					++p;
			}
			if (*p == quote)
				++p;
			t.kind = quote == '"' ? TSTRINGLIT : TCHARCONST;
			t.lit = xstrndup(start, p - start);
			arrayaddbuf(&out, &t, sizeof t);
		}
	}
	*ntoken = out.len / sizeof(struct token);
	return out.val;
}

void
ppdefine(const char *arg)
{
	struct location loc = {.file = "<command-line>", .line = 1, .col = 1};
	struct token *tv, *body;
	struct macroparam *p;
	struct token one;
	struct array params = {0}, repl = {0};
	size_t n, i, nparam;
	bool isfunc;
	enum tokenkind ident;
	char *name;

	tv = tokenizestring(arg, &n, loc);
	if (n == 0)
		error(&loc, "empty macro definition");
	if (tv[0].kind < TPPIDENT)
		error(&tv[0].loc, "invalid macro name in -D option");
	ident = tv[0].kind;
	name = tokenstr(ident);
	i = 1;
	isfunc = false;
	if (i < n && tv[i].kind == TLPAREN && !tv[i].space) {
		isfunc = true;
		++i;
		p = NULL;
		for (;;) {
			if (i >= n)
				error(&loc, "unterminated macro parameter list");
			if (tv[i].kind == TRPAREN) {
				++i;
				break;
			}
			if (p) {
				if (p->flags & PARAMVAR)
					error(&tv[i].loc, "expected ')' after '...'");
				if (tv[i].kind != TCOMMA)
					error(&tv[i].loc, "expected ',' or ')' in macro parameter list");
				++i;
				if (i >= n)
					error(&loc, "unterminated macro parameter list");
			}
			p = arrayadd(&params, sizeof(*p));
			p->flags = 0;
			if (tv[i].kind == TELLIPSIS) {
				p->name = "__VA_ARGS__";
				p->flags |= PARAMVAR;
				++i;
			} else if (tv[i].kind >= TPPIDENT) {
				p->name = tokenstr(tv[i].kind);
				++i;
			} else {
				error(&tv[i].loc, "expected macro parameter name");
			}
		}
	}
	if (i < n && tv[i].kind == TASSIGN) {
		++i;
		for (; i < n; ++i)
			arrayaddbuf(&repl, &tv[i], sizeof tv[i]);
	} else if (!isfunc && i == n) {
		memset(&one, 0, sizeof one);
		one.kind = TNUMBER;
		one.lit = "1";
		one.loc = loc;
		arrayaddbuf(&repl, &one, sizeof one);
	} else if (i != n) {
		error(&tv[i].loc, "expected '=' in macro definition");
	}
	body = repl.val;
	nparam = params.len / sizeof(struct macroparam);
	installmacro(isfunc ? MACROFUNC : MACROOBJ, ident, name,
		params.val, nparam, body, repl.len / sizeof(struct token), loc);
	free(tv);
}

static void
ppdefineobj(const char *name, const char *value)
{
	size_t n;
	char *s;

	n = strlen(name) + 1 + strlen(value) + 1;
	s = xmalloc(n);
	snprintf(s, n, "%s=%s", name, value);
	ppdefine(s);
	free(s);
}

static void
ppdefinefunc(const char *name, const char *param, const char *value)
{
	size_t n;
	char *s;

	n = strlen(name) + 1 + strlen(param) + 1 + 1 + strlen(value) + 1;
	s = xmalloc(n);
	snprintf(s, n, "%s(%s)=%s", name, param, value);
	ppdefine(s);
	free(s);
}

void
ppundefine(const char *name)
{
	int ident;

	ident = tokenget(name, strlen(name));
	if (ident >= 0)
		removeident(ident);
}

static void
addspecial(const char *name)
{
	struct macro *m;
	enum tokenkind ident;

	ident = tokenget(name, strlen(name));
	m = xmalloc(sizeof(*m));
	memset(m, 0, sizeof(*m));
	m->kind = MACROSPECIAL;
	m->name = tokenstr(ident);
	arraysetptr(&macros, ident - TPPIDENT, m);
}

void
ppinitdefs(void)
{
	static const struct {
		const char *name;
		const char *value;
	} winddefs[] = {
		{"__wind__", "1"},
		{"__WIND__", "1"},
		{"__STDC__", "1"},
		{"__STDC_VERSION__", "201112L"},
		{"__STDC_HOSTED__", "1"},
		{"__STDC_NO_ATOMICS__", "1"},
		{"__STDC_NO_COMPLEX__", "1"},
		{"__STDC_NO_THREADS__", "1"},
		{"__GCC_IEC_559", "1"},
		{"__STDC_ENDIAN_LITTLE__", "1234"},
		{"__STDC_ENDIAN_BIG__", "4321"},
		{"__STDC_ENDIAN_NATIVE__", "__STDC_ENDIAN_LITTLE__"},
		{"__ORDER_LITTLE_ENDIAN__", "1234"},
		{"__ORDER_BIG_ENDIAN__", "4321"},
		{"__ORDER_PDP_ENDIAN__", "3412"},
		{"__BYTE_ORDER__", "__ORDER_LITTLE_ENDIAN__"},
		{"__FLOAT_WORD_ORDER__", "__ORDER_LITTLE_ENDIAN__"},
		{"__LP64__", "1"},
		{"__SIZEOF_SHORT__", "2"},
		{"__SIZEOF_INT__", "4"},
		{"__SIZEOF_LONG__", "8"},
		{"__SIZEOF_LONG_LONG__", "8"},
		{"__SIZEOF_POINTER__", "8"},
		{"__SIZEOF_SIZE_T__", "8"},
		{"__SIZEOF_PTRDIFF_T__", "8"},
		{"__SIZEOF_WCHAR_T__", "4"},
		{"__SIZEOF_WINT_T__", "4"},
		{"__SIZEOF_FLOAT__", "4"},
		{"__SIZEOF_DOUBLE__", "8"},
		{"__CHAR_BIT__", "8"},
		{"__SCHAR_WIDTH__", "8"},
		{"__SHRT_WIDTH__", "16"},
		{"__INT_WIDTH__", "32"},
		{"__LONG_WIDTH__", "64"},
		{"__LONG_LONG_WIDTH__", "64"},
		{"__PTRDIFF_WIDTH__", "64"},
		{"__SIZE_WIDTH__", "64"},
		{"__WCHAR_WIDTH__", "32"},
		{"__WINT_WIDTH__", "32"},
		{"__INTPTR_WIDTH__", "64"},
		{"__UINTPTR_WIDTH__", "64"},
		{"__INTMAX_WIDTH__", "64"},
		{"__SCHAR_MAX__", "0x7f"},
		{"__SHRT_MAX__", "0x7fff"},
		{"__INT_MAX__", "0x7fffffff"},
		{"__LONG_MAX__", "0x7fffffffffffffffL"},
		{"__LONG_LONG_MAX__", "0x7fffffffffffffffLL"},
		{"__WCHAR_MAX__", "0x7fffffff"},
		{"__WCHAR_MIN__", "(-__WCHAR_MAX__ - 1)"},
		{"__WINT_MAX__", "0xffffffffU"},
		{"__WINT_MIN__", "0U"},
		{"__SIZE_MAX__", "0xffffffffffffffffUL"},
		{"__PTRDIFF_MAX__", "0x7fffffffffffffffL"},
		{"__PTRDIFF_MIN__", "(-__PTRDIFF_MAX__ - 1)"},
		{"__INTPTR_MAX__", "0x7fffffffffffffffL"},
		{"__UINTPTR_MAX__", "0xffffffffffffffffUL"},
		{"__INTMAX_MAX__", "0x7fffffffffffffffL"},
		{"__UINTMAX_MAX__", "0xffffffffffffffffUL"},
		{"__INT8_MAX__", "0x7f"},
		{"__INT16_MAX__", "0x7fff"},
		{"__INT32_MAX__", "0x7fffffff"},
		{"__INT64_MAX__", "0x7fffffffffffffffL"},
		{"__UINT8_MAX__", "0xff"},
		{"__UINT16_MAX__", "0xffff"},
		{"__UINT32_MAX__", "0xffffffffU"},
		{"__UINT64_MAX__", "0xffffffffffffffffUL"},
		{"__SIZE_TYPE__", "unsigned long"},
		{"__PTRDIFF_TYPE__", "long"},
		{"__WCHAR_TYPE__", "int"},
		{"__WINT_TYPE__", "unsigned int"},
		{"__INTPTR_TYPE__", "long"},
		{"__UINTPTR_TYPE__", "unsigned long"},
		{"__INTMAX_TYPE__", "long"},
		{"__UINTMAX_TYPE__", "unsigned long"},
		{"__INT8_TYPE__", "signed char"},
		{"__UINT8_TYPE__", "unsigned char"},
		{"__INT16_TYPE__", "short"},
		{"__UINT16_TYPE__", "unsigned short"},
		{"__INT32_TYPE__", "int"},
		{"__UINT32_TYPE__", "unsigned int"},
		{"__INT64_TYPE__", "long"},
		{"__UINT64_TYPE__", "unsigned long"},
		{"__INT_LEAST8_TYPE__", "signed char"},
		{"__UINT_LEAST8_TYPE__", "unsigned char"},
		{"__INT_LEAST16_TYPE__", "short"},
		{"__UINT_LEAST16_TYPE__", "unsigned short"},
		{"__INT_LEAST32_TYPE__", "int"},
		{"__UINT_LEAST32_TYPE__", "unsigned int"},
		{"__INT_LEAST64_TYPE__", "long"},
		{"__UINT_LEAST64_TYPE__", "unsigned long"},
		{"__INT_FAST8_TYPE__", "int"},
		{"__UINT_FAST8_TYPE__", "unsigned int"},
		{"__INT_FAST16_TYPE__", "int"},
		{"__UINT_FAST16_TYPE__", "unsigned int"},
		{"__INT_FAST32_TYPE__", "int"},
		{"__UINT_FAST32_TYPE__", "unsigned int"},
		{"__INT_FAST64_TYPE__", "long"},
		{"__UINT_FAST64_TYPE__", "unsigned long"},
		{"__FLT_EVAL_METHOD__", "0"},
		{"__FLT_MANT_DIG__", "24"},
		{"__FLT_DIG__", "6"},
		{"__FLT_MIN_EXP__", "(-125)"},
		{"__FLT_MAX_EXP__", "128"},
		{"__FLT_MIN_10_EXP__", "(-37)"},
		{"__FLT_MAX_10_EXP__", "38"},
		{"__FLT_MAX__", "3.40282346638528859812e+38F"},
		{"__FLT_MIN__", "1.17549435082228750797e-38F"},
		{"__FLT_EPSILON__", "1.19209289550781250000e-7F"},
		{"__FLT_DENORM_MIN__", "1.40129846432481707092e-45F"},
		{"__FLT_HAS_DENORM__", "1"},
		{"__FLT_HAS_INFINITY__", "1"},
		{"__FLT_HAS_QUIET_NAN__", "1"},
		{"__DBL_MANT_DIG__", "53"},
		{"__DBL_DIG__", "15"},
		{"__DBL_MIN_EXP__", "(-1021)"},
		{"__DBL_MAX_EXP__", "1024"},
		{"__DBL_MIN_10_EXP__", "(-307)"},
		{"__DBL_MAX_10_EXP__", "308"},
		{"__DBL_MAX__", "1.79769313486231570815e+308"},
		{"__DBL_MIN__", "2.22507385850720138309e-308"},
		{"__DBL_EPSILON__", "2.22044604925031308085e-16"},
		{"__DBL_DENORM_MIN__", "4.94065645841246544177e-324"},
		{"__DBL_HAS_DENORM__", "1"},
		{"__DBL_HAS_INFINITY__", "1"},
		{"__DBL_HAS_QUIET_NAN__", "1"},
	};
	size_t i;
	char buf[64];

	addspecial("__FILE__");
	addspecial("__LINE__");
	addspecial("__COUNTER__");
	if (!targ || strcmp(targ->name, "wind") != 0)
		return;
	for (i = 0; i < countof(winddefs); ++i)
		ppdefineobj(winddefs[i].name, winddefs[i].value);
	ppdefinefunc("__has_attribute", "x", "0");
	ppdefinefunc("__has_builtin", "x", "0");
	ppdefinefunc("__has_feature", "x", "0");
	ppdefinefunc("__has_extension", "x", "0");
	ppdefinefunc("__has_c_attribute", "x", "0");
	ppdefinefunc("__has_include", "x", "0");
	ppdefinefunc("__has_include_next", "x", "0");
	ppdefineobj("__extension__", "");
	snprintf(buf, sizeof buf, "\"%s\"", __DATE__);
	ppdefineobj("__DATE__", buf);
	snprintf(buf, sizeof buf, "\"%s\"", __TIME__);
	ppdefineobj("__TIME__", buf);
}

