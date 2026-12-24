#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "util.h"
#include "cc.h"

struct ppaction {
	char kind;
	char *arg;
};

static void
usage(void)
{
	fprintf(stderr, "usage: %s [-E] [-t target] [-o output] [-D name[=value]] [-U name] [-I dir] input...\n", argv0);
	exit(2);
}

static char *
takesarg(int argc, char **argv, int *i, const char *attached)
{
	if (*attached)
		return (char *)attached;
	if (*i + 1 >= argc)
		usage();
	return argv[++*i];
}

int
main(int argc, char *argv[])
{
	bool pponly, nostdinc;
	char *output = NULL, *target = NULL;
	struct array actions = {0}, inputs = {0}, preincludes = {0};
	struct ppaction *act;
	int i;
	bool endopts;

	argv0 = progname(argv[0], "cproc-qbe");
	pponly = false;
	nostdinc = false;
	endopts = false;
	for (i = 1; i < argc; ++i) {
		char *a = argv[i];
		if (endopts || a[0] != '-' || a[1] == '\0') {
			arrayaddptr(&inputs, a);
			continue;
		}
		if (strcmp(a, "--") == 0) {
			endopts = true;
		} else if (strcmp(a, "-E") == 0) {
			pponly = true;
		} else if (strcmp(a, "-P") == 0) {
			/* line markers are never emitted */
		} else if (strcmp(a, "-nostdinc") == 0) {
			nostdinc = true;
		} else if (strncmp(a, "-t", 2) == 0) {
			target = takesarg(argc, argv, &i, a + 2);
		} else if (strncmp(a, "-o", 2) == 0) {
			output = takesarg(argc, argv, &i, a + 2);
		} else if (strncmp(a, "-D", 2) == 0) {
			act = arrayadd(&actions, sizeof(*act));
			act->kind = 'D';
			act->arg = takesarg(argc, argv, &i, a + 2);
		} else if (strncmp(a, "-U", 2) == 0) {
			act = arrayadd(&actions, sizeof(*act));
			act->kind = 'U';
			act->arg = takesarg(argc, argv, &i, a + 2);
		} else if (strncmp(a, "-I", 2) == 0) {
			ppaddincdir(takesarg(argc, argv, &i, a + 2), INCUSER);
		} else if (strncmp(a, "-isystem", 8) == 0) {
			ppaddincdir(takesarg(argc, argv, &i, a + 8), INCSYSTEM);
		} else if (strncmp(a, "-iquote", 7) == 0) {
			ppaddincdir(takesarg(argc, argv, &i, a + 7), INCQUOTE);
		} else if (strncmp(a, "-idirafter", 10) == 0) {
			ppaddincdir(takesarg(argc, argv, &i, a + 10), INCAFTER);
		} else if (strncmp(a, "-include", 8) == 0) {
			arrayaddptr(&preincludes, takesarg(argc, argv, &i, a + 8));
		} else if (strncmp(a, "-std=", 5) == 0 ||
			   strncmp(a, "-O", 2) == 0 ||
			   strcmp(a, "-g") == 0 ||
			   strcmp(a, "-v") == 0) {
			/* accepted for compatibility */
		} else {
			usage();
		}
	}

	targinit(target);
	tokeninit();
	ppinitdefs();
	if (!nostdinc && strcmp(targ->name, "wind") == 0) {
		ppaddincdir("/picolibc/include", INCSYSTEM);
		ppaddincdir("/cproc/include", INCSYSTEM);
	}
	act = actions.val;
	for (i = 0; i < (int)(actions.len / sizeof(*act)); ++i) {
		if (act[i].kind == 'D')
			ppdefine(act[i].arg);
		else
			ppundefine(act[i].arg);
	}

	if (output && !freopen(output, "w", stdout))
		fatal("open %s:", output);

	if (inputs.len) {
		char **in = inputs.val;
		size_t n = inputs.len / sizeof(*in);
		size_t k;
		for (k = n; k-- > 0;) {
			if (strcmp(in[k], "-") == 0)
				scanfrom("<stdin>", stdin);
			else
				scanfrom(in[k], NULL);
		}
	} else {
		scanfrom("<stdin>", stdin);
	}
	if (preincludes.len) {
		char **pre = preincludes.val;
		size_t n = preincludes.len / sizeof(*pre);
		size_t k;
		for (k = n; k-- > 0;)
			scanfrom(pre[k], NULL);
	}
	scanopen();

	ppinit();
	if (pponly) {
		ppflags |= PPNEWLINE;
		while (tok.kind != TEOF) {
			tokenprint(&tok, stdout);
			next();
		}
	} else {
		scopeinit();
		while (tok.kind != TEOF) {
			if (!decl(&filescope, NULL)) {
				if (tok.kind == TSEMICOLON)
					error(&tok.loc, "unexpected ';' at top-level");
				error(&tok.loc, "expected declaration or function definition");
			}
		}
		emittentativedefns();
	}

	fflush(stdout);
	if (ferror(stdout))
		fatal("write failed");
	return 0;
}
