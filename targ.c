#include <stdbool.h>
#include <string.h>
#include "util.h"
#include "cc.h"

const struct target *targ;
struct type *typeintptr, *typeuintptr;

static const struct target alltargs[] = {
	{
		.name = "x86_64-sysv",
		.typewchar = &typeint,
		.typeintptr = &typelong,
		.typeuintptr = &typeulong,
		.typevalist = &(struct type){
			.kind = TYPEARRAY,
			.align = 8, .size = 24,
			.base = &(struct type){
				.kind = TYPESTRUCT,
				.align = 8, .size = 24,
			},
		},
		.signedchar = 1,
		.longsize = 8,
	},
	{
		.name = "aarch64",
		.typeintptr = &typelong,
		.typeuintptr = &typeulong,
		.typevalist = &(struct type){
			.kind = TYPESTRUCT,
			.align = 8, .size = 32,
			.u.structunion.tag = "va_list",
		},
		.typewchar = &typeuint,
		.longsize = 8,
	},
	{
		.name = "riscv64",
		.typeintptr = &typelong,
		.typeuintptr = &typeulong,
		.typevalist = &(struct type){
			.kind = TYPEPOINTER, .prop = PROPSCALAR,
			.align = 8, .size = 8,
			.base = &typevoid,
		},
		.typewchar = &typeint,
		.longsize = 8,
	},
	{
		.name = "wind",
		.typeintptr = &typelong,
		.typeuintptr = &typeulong,
		.typevalist = &(struct type){
			.kind = TYPEPOINTER, .prop = PROPSCALAR,
			.align = 8, .size = 8,
			.base = &typevoid,
		},
		.typewchar = &typeint,
		.signedchar = 1,
		.longsize = 8,
	},
	{
		.name = "x86_64-win64",
		.typewchar = &typeushort,
		.typeintptr = &typellong,
		.typeuintptr = &typeullong,
		.typevalist = &(struct type){
			.kind = TYPEPOINTER, .prop = PROPSCALAR,
			.align = 8, .size = 8,
			.base = &typevoid,
		},
		.signedchar = 1,
		.longsize = 4,
	},
};

void
targinit(const char *name)
{
	size_t i;
	enum typequal qual;

	if (!name) {
#ifdef CPROC_DEFAULT_TARGET
		name = CPROC_DEFAULT_TARGET;
#else
		/* TODO: provide a way to set this default */
		targ = &alltargs[0];
#endif
	}
	for (i = 0; i < countof(alltargs) && !targ; ++i) {
		if (strcmp(alltargs[i].name, name) == 0)
			targ = &alltargs[i];
	}
	if (!targ)
		fatal("unknown target '%s'", name);
	if (targ->longsize == 4) {
		typelong.size = typelong.align = 4;
		typelong.u.arith.width = 32;
		typeulong.size = typeulong.align = 4;
		typeulong.u.arith.width = 32;
	} else if (targ->longsize != 8) {
		fatal("unsupported long size %d", targ->longsize);
	}
	typechar.u.arith.issigned = targ->signedchar;
	typeintptr = targ->typeintptr;
	typeuintptr = targ->typeuintptr;
	qual = QUALNONE;
	typeadjvalist = typeadjust(targ->typevalist, &qual);
}
