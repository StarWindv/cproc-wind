#ifndef CPROC_PPINT_H
#define CPROC_PPINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

struct macroparam {
	char *name;
	enum {
		PARAMTOK   = 1<<0,  /* the parameter is used normally */
		PARAMSTR   = 1<<1,  /* the parameter is used with the '#' operator */
		PARAMVAR   = 1<<2,  /* the parameter is __VA_ARGS__ */
		PARAMPASTE = 1<<3,  /* the parameter is next to '##' */
	} flags;
};

struct macroarg {
	struct token *raw;
	size_t nraw;
	struct token *exp;
	size_t nexp;
	struct token str;
};

enum macrokind {
	MACROOBJ,
	MACROFUNC,
	MACROSPECIAL,
};

struct macro {
	enum macrokind kind;
	char *name;
	bool hide;
	struct macroparam *param;
	size_t nparam;
	struct token *token;
	size_t ntoken;
};

struct frame {
	struct token *token;
	size_t ntoken;
	struct macro *macro;
	struct token *owned;
};

struct cond {
	int depth;
	bool parentactive;
	bool active;
	bool taken;
	bool seenelse;
	struct location loc;
};

struct incdirentry {
	char *path;
	enum incdir kind;
};

extern struct array ctx;
extern struct array macros;
extern struct array conds;
extern struct array incdirs;
extern struct array oncefiles;
extern bool atbol;
extern int lastdepth;
extern bool dirsbuilt;
extern char **flatdirs;
extern size_t nflatdirs;
extern size_t userstart;

char *xstrdup(const char *);
char *xstrndup(const char *, size_t);
bool tokenisword(const struct token *, const char *);
size_t macroparam(struct macro *, struct token *);
struct macro *macroget(enum tokenkind);
bool macrodefined(enum tokenkind);
void ctxpush(struct token *, size_t, struct macro *, struct token *);
struct token *ctxnext(void);
void ctxprune(void);
void stringize(struct array *, struct token *);
const char *tokenspell(const struct token *);
void expandtokens(struct token *, size_t, struct array *);
void installmacro(enum macrokind, enum tokenkind, char *, struct macroparam *, size_t, struct token *, size_t, struct location);
void define(void);
void undefine(void);
void nextraw(struct token *);

#endif
