#include "param.h"

typedef struct entry_t {
	int t;
	const char *name;
	void *addr;
	struct entry_t *next;
} entry;


entry *top, *bottom;
int argc;
char **argv;
extern char HelpString[];

char help = 0;

/* returns 1 if the parameter was found and changed, else zero. */
int change_param(const char *name, const char *value)
{
	entry *e;
	int changed = 0;

	for(e=bottom; e; e = e->next) if (!strcmp(name, e->name)) {
		switch (e->t) {
		case FLOAT:
			*((float *) e->addr) = atof(value); break;
		case INT: 
			*((int *) e->addr) = atoi(value); break;
		case BOOLEAN: 
			if (*value == '0')
				*((char *) e->addr) = 0;
			else
				*((char *) e->addr) = 1;
			break;
		case STRING: 
			/* every STRING_PARAM buffer is char[STRLEN]: a longer value is cut, and the copy ends
			   with a NUL (strncpy of STRLEN bytes left none, and the next read ran past the buffer) */
			strncpy((char *)e->addr, value, STRLEN - 1);
			((char *)e->addr)[STRLEN - 1] = '\0';
			break;
		}
		changed = 1;
		break;
	}
	return changed;
}

void init_params(int ac, char **av)
{
	argc = ac;
	argv = av;
}

void search_command_line(const char *name)
{
	int i;

	for(i=0; i<argc-1; i++)
		if (argv[i][0] == '-' && !strcmp(argv[i]+1, name))
			change_param(argv[i] + 1, argv[i+1]);
	if (argv[argc-1][0] == '-' && !strcmp(argv[argc-1]+1, name))
		change_param(argv[argc-1] + 1, "");
}

void add_param(int t, const char *name, void *addr)
{
	entry *e;
	if (top == NULL) {
		bottom = top = e = (entry *) malloc(sizeof(entry));
	} else {
		e = (entry *) malloc(sizeof(entry));
		top->next = e;
		top = e;
	}
	if (e == NULL) {printf("parameter manager out of memory!\n"); exit(1);}
	top->t = t;
	top->name = name;
	top->addr = addr;
	top->next = NULL;
	search_command_line(name);
}

/* The flags on the command line that no add_param() names: each is reported on fp ("warning:
   unknown flag -X ignored"); returns how many.  A flag's value is the next argument, so the
   argument after a known flag is skipped (it may be a negative number or a word); -help is known. */
int report_unknown_params(FILE *fp)
{
	int i, n = 0;
	entry *e;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (a[0] != '-' || !((a[1] >= 'A' && a[1] <= 'Z') || (a[1] >= 'a' && a[1] <= 'z')))
			continue;
		for (e = bottom; e; e = e->next) if (!strcmp(a + 1, e->name)) break;
		if (e) { i++; continue; }
		if (!strcmp(a + 1, "help")) continue;
		fprintf(fp, "warning: unknown flag %s ignored (a removed or misspelt parameter)\n", a);
		n++;
	}
	return n;
}

void print_params(FILE *fp)
{
	entry *e;

	add_param(BOOLEAN, "help", &help);
	if (help) {
		fprintf(fp, "%s", HelpString);
	}
	
	for(e=bottom; e; e = e->next) {
		fprintf(fp, "%s\t", e->name);
		switch (e->t) {
		case FLOAT:
			fprintf(fp, "%f\n", *(float *)(e->addr)); break;
		case INT:
			fprintf(fp, "%d\n", *(int *)(e->addr)); break;
		case BOOLEAN:
			fprintf(fp, "%d\n", *(char *)(e->addr)); break;
		case STRING:
			fprintf(fp, "%s\n", (char *)(e->addr)); break;
		}
	}
	if (help) exit(0);
}
