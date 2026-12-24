#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "util.h"
#include "cc.h"
#include "ppint.h"

struct array conds;
struct array incdirs;
struct array oncefiles;
bool atbol;
int lastdepth;
bool dirsbuilt;
char **flatdirs;
size_t nflatdirs;
size_t userstart;

void
ppaddincdir(const char *path, enum incdir kind)
{
	struct incdirentry *d;

	d = arrayadd(&incdirs, sizeof(*d));
	d->path = xstrdup(path);
	d->kind = kind;
	dirsbuilt = false;
}

static void
buildincdirs(void)
{
	size_t n, nq, nu, ns, na, i, k;
	struct incdirentry *d;

	if (dirsbuilt)
		return;
	free(flatdirs);
	n = incdirs.len / sizeof(struct incdirentry);
	flatdirs = xmalloc((n ? n : 1) * sizeof(*flatdirs));
	nq = nu = ns = na = 0;
	d = incdirs.val;
	for (i = 0; i < n; ++i) {
		switch (d[i].kind) {
		case INCQUOTE: ++nq; break;
		case INCUSER: ++nu; break;
		case INCSYSTEM: ++ns; break;
		case INCAFTER: ++na; break;
		}
	}
	userstart = nq;
	nflatdirs = 0;
	for (k = 0; k < 4; ++k) {
		for (i = 0; i < n; ++i) {
			enum incdir want = k == 0 ? INCQUOTE : k == 1 ? INCUSER :
				k == 2 ? INCSYSTEM : INCAFTER;
			if (d[i].kind == want)
				flatdirs[nflatdirs++] = d[i].path;
		}
	}
	(void)ns;
	(void)na;
	(void)nu;
	dirsbuilt = true;
}

static char *
joinpath(const char *dir, size_t dirlen, const char *name)
{
	bool slash;
	char *p;

	slash = dirlen && (dir[dirlen - 1] == '/' || dir[dirlen - 1] == '\\');
	p = xmalloc(dirlen + (slash ? 0 : 1) + strlen(name) + 1);
	memcpy(p, dir, dirlen);
	if (!slash && dirlen)
		p[dirlen++] = '/';
	strcpy(p + dirlen, name);
	return p;
}

static bool
inputdirpath(const char *name, char **pathout, int *idxout, FILE **fpout)
{
	const char *cur, *slash;
	char *cand;
	FILE *fp;

	cur = scanpath();
	if (!cur || cur[0] == '\0' || cur[0] == '<')
		return false;
	slash = strrchr(cur, '/');
	{
		const char *bs = strrchr(cur, '\\');
		if (bs && (!slash || bs > slash))
			slash = bs;
	}
	if (slash)
		cand = joinpath(cur, (size_t)(slash - cur), name);
	else
		cand = joinpath(".", 1, name);
	fp = fopen(cand, "r");
	if (!fp) {
		free(cand);
		return false;
	}
	*pathout = cand;
	*idxout = -1;
	*fpout = fp;
	return true;
}

static bool
openinclude(const char *name, bool quoted, bool next, char **pathout, int *idxout, FILE **fpout)
{
	FILE *fp;
	char *cand;
	const char *path;
	size_t i, start;

	if (name[0] == '/' || name[0] == '\\') {
		fp = fopen(name, "r");
		if (!fp)
			return false;
		*pathout = xstrdup(name);
		*idxout = -1;
		*fpout = fp;
		return true;
	}
	if (quoted && !next && inputdirpath(name, pathout, idxout, fpout))
		return true;
	buildincdirs();
	if (next) {
		int ci = scansearchidx();
		start = ci >= 0 ? (size_t)ci + 1 : 0;
	} else if (quoted) {
		start = 0;
	} else {
		start = userstart;
	}
	for (i = start; i < nflatdirs; ++i) {
		path = flatdirs[i];
		cand = joinpath(path, strlen(path), name);
		fp = fopen(cand, "r");
		if (fp) {
			*pathout = cand;
			*idxout = (int)i;
			*fpout = fp;
			return true;
		}
		free(cand);
	}
	return false;
}

static bool
inonce(const char *path)
{
	char **p;
	size_t i;

	p = oncefiles.val;
	for (i = 0; i < oncefiles.len / sizeof(*p); ++i) {
		if (strcmp(p[i], path) == 0)
			return true;
	}
	return false;
}

static void
markonce(const char *path)
{
	if (!path || inonce(path))
		return;
	arrayaddptr(&oncefiles, xstrdup(path));
}

static char *
unquoteliteral(const char *lit)
{
	const char *p, *end;
	char *out, *q;
	int c;

	p = strchr(lit, '"');
	if (!p)
		return xstrdup(lit);
	++p;
	end = strrchr(p, '"');
	if (!end)
		end = p + strlen(p);
	out = xmalloc(end - p + 1);
	q = out;
	while (p < end) {
		if (*p == '\\' && p + 1 < end) {
			++p;
			switch (*p) {
			case 'n': c = '\n'; break;
			case 't': c = '\t'; break;
			case 'r': c = '\r'; break;
			case '\\': c = '\\'; break;
			case '"': c = '"'; break;
			default: c = (unsigned char)*p; break;
			}
			*q++ = c;
			++p;
		} else {
			*q++ = *p++;
		}
	}
	*q = '\0';
	return out;
}

static bool
parseheadertokens(struct token *toks, size_t n, bool expand, char **nameout, bool *quotedout)
{
	struct array out;
	char *name;
	size_t i;
	bool quoted;

	if (n == 0)
		return false;
	if (toks[0].kind == TSTRINGLIT) {
		*nameout = unquoteliteral(toks[0].lit);
		*quotedout = true;
		return true;
	}
	if (toks[0].kind == TLESS) {
		struct array buf = {0};
		for (i = 1; i < n && toks[i].kind != TGREATER; ++i)
			arrayaddbuf(&buf, tokenspell(&toks[i]), strlen(tokenspell(&toks[i])));
		if (i >= n) {
			free(buf.val);
			return false;
		}
		arrayaddbuf(&buf, "", 1);
		*nameout = buf.val;
		*quotedout = false;
		return true;
	}
	if (!expand)
		return false;
	out = (struct array){0};
	expandtokens(toks, n, &out);
	name = NULL;
	quoted = false;
	i = parseheadertokens(out.val, out.len / sizeof(struct token), false, &name, &quoted) ? 1 : 0;
	free(out.val);
	if (!i)
		return false;
	*nameout = name;
	*quotedout = quoted;
	return true;
}

static void
readrest(struct array *line)
{
	for (;;) {
		scan(&tok);
		if (tok.kind == TNEWLINE || tok.kind == TEOF)
			break;
		if (line)
			arrayaddbuf(line, &tok, sizeof tok);
	}
}

static void
handleline(struct array *line, struct location dloc)
{
	struct location newloc;
	char *file;
	size_t i;

	if (line->len / sizeof(struct token) == 0 || ((struct token *)line->val)[0].kind != TNUMBER)
		error(&dloc, "expected line number");
	newloc.line = strtoull(((struct token *)line->val)[0].lit, NULL, 0);
	newloc.col = 1;
	newloc.file = dloc.file;
	if (line->len / sizeof(struct token) >= 2 &&
	    ((struct token *)line->val)[1].kind == TSTRINGLIT) {
		file = unquoteliteral(((struct token *)line->val)[1].lit);
		newloc.file = file;
	}
	(void)i;
	scansetloc(newloc);
}

static void
doinclude(bool next, struct location dloc)
{
	struct array line = {0};
	struct token *toks;
	char *name, *path;
	bool quoted;
	FILE *fp;
	int idx;

	readrest(&line);
	toks = line.val;
	if (!parseheadertokens(toks, line.len / sizeof(struct token), true, &name, &quoted))
		error(&dloc, "invalid #include directive");
	if (!openinclude(name, quoted, next, &path, &idx, &fp))
		error(&dloc, "cannot find include file '%s'", name);
	free(name);
	free(line.val);
	if (inonce(path)) {
		fclose(fp);
		free(path);
		return;
	}
	scanfrom(path, fp);
	scansetsearchidx(idx);
	lastdepth = (int)scandepth();
	atbol = true;
}

static void
handlepragma(struct array *line)
{
	struct token *toks;
	size_t n;

	n = line->len / sizeof(struct token);
	toks = line->val;
	if (n > 0 && tokenisword(&toks[0], "once"))
		markonce(scanpath());
}

static struct cond *
condtop(void)
{
	if (!conds.len)
		return NULL;
	return arraylast(&conds, sizeof(struct cond));
}

static bool
ppactive(void)
{
	struct cond *c = condtop();

	return !c || c->active;
}

static void
pushnumber(struct array *out, struct token *src, unsigned long long v)
{
	char buf[32];
	struct token t;

	snprintf(buf, sizeof buf, "%llu", v);
	memset(&t, 0, sizeof t);
	t.kind = TNUMBER;
	t.loc = src->loc;
	t.space = src->space;
	t.lit = xstrdup(buf);
	arrayaddbuf(out, &t, sizeof t);
}

static unsigned long long
ppif(struct token *raw, size_t n, struct location dloc)
{
	struct array trans = {0}, exp = {0};
	struct token *t, name;
	size_t i, j, depth, innerstart;
	bool val, quoted, isnext;
	char *namebuf;
	unsigned long long result;

	t = raw;
	for (i = 0; i < n;) {
		if (tokenisword(&t[i], "defined")) {
			j = i + 1;
			if (j < n && t[j].kind == TLPAREN) {
				++j;
				if (j >= n)
					error(&t[i].loc, "expected macro name after 'defined('");
				name = t[j++];
				if (j >= n || t[j].kind != TRPAREN)
					error(&t[i].loc, "expected ')' after 'defined'");
				++j;
			} else {
				if (j >= n)
					error(&t[i].loc, "expected macro name after 'defined'");
				name = t[j++];
			}
			if (name.kind < TPPIDENT)
				error(&name.loc, "expected macro name after 'defined'");
			pushnumber(&trans, &t[i], macrodefined(name.kind) ? 1 : 0);
			i = j;
			continue;
		}
		isnext = tokenisword(&t[i], "__has_include_next");
		if (isnext || tokenisword(&t[i], "__has_include")) {
			j = i + 1;
			if (j >= n || t[j].kind != TLPAREN)
				error(&t[i].loc, "expected '(' after __has_include");
			++j;
			innerstart = j;
			depth = 1;
			while (j < n) {
				if (t[j].kind == TLPAREN)
					++depth;
				else if (t[j].kind == TRPAREN) {
					if (--depth == 0)
						break;
				}
				++j;
			}
			if (j >= n || depth != 0)
				error(&t[i].loc, "expected ')' after __has_include");
			val = false;
			if (parseheadertokens(&t[innerstart], j - innerstart, true, &namebuf, &quoted)) {
				char *path;
				FILE *fp;
				int idx;
				if (openinclude(namebuf, quoted, isnext, &path, &idx, &fp)) {
					val = true;
					fclose(fp);
					free(path);
				}
				free(namebuf);
			}
			pushnumber(&trans, &t[i], val ? 1 : 0);
			i = j + 1;
			continue;
		}
		arrayaddbuf(&trans, &t[i], sizeof t[i]);
		++i;
	}
	expandtokens(trans.val, trans.len / sizeof(struct token), &exp);
	result = ppexpr(exp.val, exp.len / sizeof(struct token), &dloc);
	free(trans.val);
	free(exp.val);
	return result;
}

static void
handlecond(enum tokenkind kind, struct location dloc)
{
	struct array line = {0};
	struct cond *c;
	struct token *t;
	size_t n;
	bool parent, val;

	readrest(&line);
	t = line.val;
	n = line.len / sizeof(struct token);
	if (kind == TIF || kind == TIFDEF || kind == TIFNDEF) {
		parent = ppactive();
		val = false;
		if (parent) {
			if (kind == TIF) {
				val = ppif(t, n, dloc) != 0;
			} else {
				if (n < 1)
					error(&dloc, "expected macro name after #ifdef");
				if (t[0].kind < TPPIDENT)
					error(&t[0].loc, "expected macro name after #ifdef");
				val = macrodefined(t[0].kind);
				if (kind == TIFNDEF)
					val = !val;
			}
		}
		c = arrayadd(&conds, sizeof(*c));
		c->depth = (int)scandepth();
		c->parentactive = parent;
		c->active = parent && val;
		c->taken = parent && val;
		c->seenelse = false;
		c->loc = dloc;
	} else if (kind == TELIF) {
		c = condtop();
		if (!c || c->depth != (int)scandepth())
			error(&dloc, "#elif without #if");
		if (c->seenelse)
			error(&dloc, "#elif after #else");
		val = false;
		if (c->parentactive && !c->taken)
			val = ppif(t, n, dloc) != 0;
		c->active = c->parentactive && !c->taken && val;
		if (c->active)
			c->taken = true;
	} else if (kind == TELSE) {
		c = condtop();
		if (!c || c->depth != (int)scandepth())
			error(&dloc, "#else without #if");
		if (c->seenelse)
			error(&dloc, "#else after #else");
		c->active = c->parentactive && !c->taken;
		if (c->active)
			c->taken = true;
		c->seenelse = true;
	} else if (kind == TENDIF) {
		c = condtop();
		if (!c || c->depth != (int)scandepth())
			error(&dloc, "#endif without #if");
		conds.len -= sizeof(*c);
	}
	free(line.val);
}

static void
directive(void)
{
	struct location dloc;
	enum tokenkind kind;
	struct array line = {0};
	struct token *t;
	size_t i;

	scan(&tok);
	if (tok.kind == TNEWLINE || tok.kind == TEOF)
		return;
	dloc = tok.loc;
	kind = tok.kind;
	if (kind == TIF || kind == TIFDEF || kind == TIFNDEF ||
	    kind == TELIF || kind == TELSE || kind == TENDIF) {
		handlecond(kind, dloc);
		return;
	}
	if (!ppactive()) {
		readrest(NULL);
		return;
	}
	switch (kind) {
	case TNUMBER:
		arrayaddbuf(&line, &tok, sizeof tok);
		readrest(&line);
		handleline(&line, dloc);
		break;
	case TDEFINE:
		scan(&tok);
		define();
		break;
	case TUNDEF:
		scan(&tok);
		undefine();
		break;
	case TINCLUDE:
	case TINCLUDE_NEXT:
		doinclude(kind == TINCLUDE_NEXT, dloc);
		break;
	case TLINE:
		readrest(&line);
		handleline(&line, dloc);
		break;
	case TERROR:
	case TWARNING:
		readrest(&line);
		diagloc(&dloc);
		fprintf(stderr, "%s directive:", kind == TERROR ? "#error" : "#warning");
		t = line.val;
		for (i = 0; i < line.len / sizeof(*t); ++i)
			tokenprint(&t[i], stderr);
		fputc('\n', stderr);
		if (kind == TERROR)
			exit(1);
		break;
	case TPRAGMA:
		readrest(&line);
		handlepragma(&line);
		break;
	default:
		error(&dloc, "invalid preprocessor directive #%s", tokenstr(kind));
	}
	free(line.val);
}

static void
syncdepth(void)
{
	struct cond *c;
	int d, closed;
	bool changed;

	d = (int)scandepth();
	changed = false;
	while (d < lastdepth) {
		closed = lastdepth;
		c = condtop();
		if (c && c->depth == closed)
			error(&c->loc, "unterminated #if");
		--lastdepth;
		changed = true;
	}
	if (d > lastdepth) {
		lastdepth = d;
		changed = true;
	}
	if (changed)
		atbol = true;
}

/* get the next raw token from the input files, processing directives */
void
nextraw(struct token *t)
{
	struct cond *c;

	for (;;) {
		syncdepth();
		scan(t);
		syncdepth();
		if (atbol && t->kind == THASH) {
			directive();
			atbol = true;
			lastdepth = (int)scandepth();
			continue;
		}
		if (t->kind == TNEWLINE)
			atbol = true;
		else
			atbol = false;
		if (t->kind == TEOF) {
			c = condtop();
			if (c)
				error(&c->loc, "unterminated #if");
			return;
		}
		if (!ppactive())
			continue;
		return;
	}
}

void
ppinit(void)
{
	buildincdirs();
	lastdepth = (int)scandepth();
	atbol = true;
	next();
}
