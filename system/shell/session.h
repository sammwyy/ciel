#pragma once
#include <ciel/sh.h>
#include "../cli.h"

enum { LINE = 512, JOBS = 8, STAGES = 8 };
extern char home[CIEL_PATH_MAX];
extern bool interactive, leaving;
extern int last_status;
const char *command_name(unsigned i);
int help(const char *name);
int execute(const char *line);
int job_command(int argc, char **argv);
int builtin(int argc, char **argv);
bool internal(const char *name);
int readline(char *line);
void history(void);
void collect(void);
void variables(void);
void source_rc(void);
const char *lookup(const char *name, bool alias);
