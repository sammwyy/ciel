#include <ciel/runner.h>
#include <fcntl.h>
#include "session.h"

char home[CIEL_PATH_MAX];
bool interactive, leaving;
int last_status;

typedef struct {
    int group, pid[STAGES], count, result;
    bool stopped;
    char name[64];
} job_t;
static job_t jobs[JOBS];

static int wait_job(job_t *job, bool block)
{
    int pending = 0;
    for (int i = 0; i < job->count; i++) {
        int status = 1;
        if (!job->pid[i])
            continue;
        int r = block ? ciel_wait(job->pid[i], &status) : ciel_wait_poll(job->pid[i], &status);
        if (r == CIEL_STOPPED) {
            job->stopped = true;
            return 148;
        }
        if (!r) {
            pending++;
            continue;
        }
        job->pid[i] = 0;
        if (i == job->count - 1)
            job->result = status;
    }
    if (!pending)
        job->group = 0;
    return job->result;
}

void collect(void)
{
    for (int i = 0; i < JOBS; i++)
        if (jobs[i].group)
            wait_job(jobs + i, false);
    /* Only collect children outside the job table here. A pipeline stage
     * may have exited since wait_job polled it, or be behind a stopped one. */
    ciel_process_info_t p;
    for (int i = 0; ciel_proclist(i, &p) == 1;) {
        bool tracked = false;
        if (p.state == CIEL_PROC_EXITED && p.parent_pid == (unsigned)getpid()) {
            for (int j = 0; j < JOBS; j++)
                for (int k = 0; jobs[j].group && k < jobs[j].count; k++)
                    tracked |= jobs[j].pid[k] == (int)p.pid;
        } else {
            i++;
            continue;
        }
        if (!tracked && ciel_wait_poll(p.pid, NULL) > 0)
            continue;
        i++;
    }
}

static int foreground(job_t *job)
{
    if (interactive && ciel_job(CIEL_JOB_FG, job->group))
        return error("fg", "job not available");
    job->stopped = false;
    int status = wait_job(job, true);
    if (interactive)
        ciel_job(CIEL_JOB_PROMPT, 0);
    if (job->stopped)
        out("Stopped\n");
    return status;
}

int job_command(int argc, char **argv)
{
    if (!interactive)
        return error(argv[0], "requires an interactive session");
    if (eq(argv[0], "kill")) {
        bool force = argc == 3 && (eq(argv[1], "-9") || eq(argv[1], "-KILL"));
        int id = force ? decimal(argv[2]) : (argc == 2 ? decimal(argv[1]) : 0);
        if (id <= 0)
            return error("kill", "no such session process");
        if (!force && !ciel_job(CIEL_JOB_KILL, id))
            return 0;
        if (id > 1 && !ciel_terminate(id))
            return 0;
        return error("kill", "no such session process");
    }
    int id = argc == 2 ? decimal(argv[1]) : 0;
    if (eq(argv[0], "reap")) {
        return id > 0 && !ciel_job(CIEL_JOB_REAP, id)
                   ? 0
                   : error("reap", "expected an exited orphan PID");
    }
    bool list = eq(argv[0], "jobs");
    job_t *job = NULL;
    for (unsigned i = 0; i < JOBS; i++) {
        job_t *j = jobs + i;
        if (!j->group || (id && j->group != id))
            continue;
        job = j;
        if (list) {
            number(j->group);
            out(j->stopped ? " stopped " : " running ");
            out(j->name);
            out("\n");
        }
    }
    if (list)
        return 0;
    if (!job)
        return error(argv[0], "no such job");
    if (eq(argv[0], "fg"))
        return foreground(job);
    job->stopped = false;
    return ciel_job(CIEL_JOB_BG, job->group) != 0;
}

/* Tokenization protects quoted and escaped dollars. Expand only when the
 * segment runs so that export and $? on this same line take effect. */
static bool expand(char **arg, char **next, char *end)
{
    if (!*arg)
        return true;
    char *s = *arg;
    *arg = *next;
    while (*s) {
        if (*next + 1 >= end)
            return false;
        if (*s != 1) {
            *(*next)++ = *s++;
            continue;
        }
        s++;
        bool braced = *s == '{';
        if (braced)
            s++;
        char key[64], status[11];
        const char *value;
        if (*s == '?') {
            s++;
            ciel_u32(status, last_status);
            value = status;
        } else {
            unsigned n = 0;
            while ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
                   (*s >= '0' && *s <= '9') || *s == '_') {
                if (n + 1 >= sizeof(key))
                    return false;
                key[n++] = *s++;
            }
            key[n] = 0;
            if (braced && !n)
                return false;
            value = n ? lookup(key, false) : "$";
        }
        if (braced && *s++ != '}')
            return false;
        if (value) {
            unsigned length = strlen(value);
            if (length >= (unsigned)(end - *next))
                return false;
            memcpy(*next, value, length);
            *next += length;
        }
    }
    if (*next == end)
        return false;
    *(*next)++ = 0;
    return true;
}

static int redirect(sh_command_t *cmd, int fd[3], int opened[3])
{
    char *paths[] = {cmd->input_path, cmd->redirect_path, cmd->error_path};
    for (int i = 0; i < 3; i++) {
        if (!paths[i])
            continue;
        bool append = i == 1 ? cmd->redirect == SH_REDIR_APPEND : cmd->append_error;
        int flags = i ? O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC) : O_RDONLY;
        opened[i] = open(paths[i], flags, 0666);
        if (opened[i] < 0)
            return error("cannot redirect", paths[i]);
        fd[i] = opened[i];
    }
    return 0;
}

static int run_builtin(sh_command_t *cmd, int fd[3])
{
    int saved[3] = {-1, -1, -1}, result = 1;
    for (int i = 0; i < 3; i++) {
        if (fd[i] == i)
            continue;
        saved[i] = dup(i);
        if (saved[i] < 0 || dup2(fd[i], i) < 0)
            goto restore;
    }
    result = builtin(cmd->argc, cmd->argv);
restore:
    for (int i = 0; i < 3; i++)
        if (saved[i] >= 0) {
            dup2(saved[i], i);
            close(saved[i]);
        }
    return result;
}

static bool ends_with_sh(const char *path)
{
    size_t len = strlen(path);
    return len > 3 && path[len - 3] == '.' &&
           (path[len - 2] == 's' || path[len - 2] == 'S') &&
           (path[len - 1] == 'h' || path[len - 1] == 'H');
}

static int spawn_command(const sh_command_t *cmd, const ciel_spawn_io_t *io)
{
    const char *path = cmd->argv[0];
    ciel_runner_t runner;
    /* Only explicit paths opt into file recognition. Never search the
     * working directory for a bare command or rebuild a shell command line. */
    if (strchr(path, '/')) {
        if (ends_with_sh(path)) {
            const char *args[16] = {"/system/bin/shell.elf"};
            if (cmd->argc >= 16)
                return CIEL_APP_REFUSED;
            memcpy(args + 1, cmd->argv, cmd->argc * sizeof(*args));
            return ciel_spawn_io(args[0], cmd->argc + 1, args, io);
        }
        if (ciel_runner_find(path, &runner)) {
            const char *args[16] = {runner.command};
            if (cmd->argc >= 16)
                return CIEL_APP_REFUSED;
            memcpy(args + 1, cmd->argv, cmd->argc * sizeof(*args));
            return ciel_spawn_io(runner.command, cmd->argc + 1, args, io);
        }
    }
    return ciel_spawn_io(path, cmd->argc, (const char *const *)cmd->argv, io);
}

static int pipeline(sh_segment_t *segment)
{
    if (segment->nstages > STAGES || (segment->background && !interactive))
        return error("shell", "pipeline too long or noninteractive background job");
    char expanded[4096], *at = expanded, *end = expanded + sizeof(expanded);
    char *alias_argv[STAGES][32];
    bool local = false;
    for (int i = 0; i < segment->nstages; i++) {
        sh_command_t *c = segment->stages + i;
        for (int k = 0; k < c->argc; k++)
            if (!expand(c->argv + k, &at, end))
                return error("shell", "invalid or overlong argument expansion");
        if (!expand(&c->input_path, &at, end) || !expand(&c->redirect_path, &at, end) ||
            !expand(&c->error_path, &at, end))
            return error("shell", "path expansion too long");
        const char *alias = lookup(c->argv[0], true);
        if (alias) {
            int pcount = 0;
            const char *s = alias;
            while (*s && pcount < 31) {
                while (*s == ' ' || *s == '\t')
                    s++;
                if (!*s)
                    break;
                const char *start = s;
                while (*s && *s != ' ' && *s != '\t')
                    s++;
                unsigned len = (unsigned)(s - start);
                if (at + len + 1 >= end)
                    return error("shell", "alias expansion too long");
                memcpy(at, start, len);
                at[len] = '\0';
                alias_argv[i][pcount++] = at;
                at += len + 1;
            }
            if (pcount > 0) {
                if (pcount + (c->argc - 1) > 31)
                    return error(c->argv[0], "too many arguments after alias expansion");
                for (int k = 1; k < c->argc; k++)
                    alias_argv[i][pcount++] = c->argv[k];
                alias_argv[i][pcount] = NULL;
                c->argv = alias_argv[i];
                c->argc = pcount;
            }
        }
        if (eq(c->argv[0], "run") && !(c->argc == 2 && help_flag(c->argv[1]))) {
            c->argv++;
            if (!--c->argc)
                return error("usage", "run program [arguments]");
        } else if (internal(c->argv[0])) {
            if (segment->nstages != 1 || segment->background)
                return error(c->argv[0], "session command cannot run in a pipeline or background");
            local = true;
        }
        if (!local && c->argc > 16)
            return error(c->argv[0], "maximum 16 arguments including command");
    }
    job_t *job = NULL;
    for (int i = 0; i < JOBS; i++)
        if (!jobs[i].group) {
            job = jobs + i;
            break;
        }
    if (!job && !local)
        return error("shell", "job table full");
    if (!local) {
        *job = (job_t){0};
        strlcpy(job->name, segment->stages->argv[0], sizeof(job->name));
    }
    int previous = -1;
    for (int i = 0; i < segment->nstages; i++) {
        sh_command_t *c = segment->stages + i;
        int ends[2] = {-1, -1}, opened[3] = {-1, -1, -1};
        bool more = i + 1 < segment->nstages;
        int result = 1, pid = -1;
        bool failed = more && pipe(ends);
        ciel_spawn_io_t io = {{i ? previous : 0, more ? ends[1] : 1, 2},
                              interactive && !local ? job->group : -1};
        if (failed)
            error("pipe", "out of descriptors or memory");
        else if (!(failed = redirect(c, io.fd, opened))) {
            if (local)
                result = run_builtin(c, io.fd);
            else {
                pid = spawn_command(c, &io);
                if (pid < 0) {
                    char path[CIEL_PATH_MAX];
                    bool unknown =
                        pid == -1 && ciel_command_resolve(c->argv[0], path, sizeof(path));
                    error(c->argv[0], unknown     ? "command not found"
                                      : pid == -1 ? "cannot spawn: check resources and arguments"
                                                  : ciel_launch_message(pid));
                    result = unknown ? 127 : 126;
                    failed = true;
                } else if (!pid && segment->nstages > 1)
                    failed = error(c->argv[0], "reactivation cannot provide a stream");
            }
        }
        for (int k = 0; k < 3; k++)
            if (opened[k] >= 0)
                close(opened[k]);
        if (previous >= 0)
            close(previous);
        if (ends[1] >= 0)
            close(ends[1]);
        previous = ends[0];
        if (local)
            return result;
        if (failed) {
            if (previous >= 0)
                close(previous);
            for (int k = 0; k < job->count; k++) {
                ciel_kill(job->pid[k]);
                ciel_wait(job->pid[k], NULL);
            }
            job->group = 0;
            return result;
        }
        if (!pid)
            return 0;
        if (!i)
            job->group = pid;
        job->pid[job->count++] = pid;
    }
    if (!segment->background)
        return foreground(job);
    ciel_job(CIEL_JOB_BG, job->group);
    out("[");
    number(job->group);
    out("]\n");
    return 0;
}

int execute(const char *line)
{
    sh_line_t parsed;
    if (!sh_parse_home(line, home, &parsed)) {
        error("shell", parsed.error);
        return last_status = 2;
    }
    for (int i = 0; !leaving && i < parsed.nsegments; i++) {
        sh_segment_t *s = parsed.segments + i;
        if ((s->join == SH_JOIN_AND && last_status) || (s->join == SH_JOIN_OR && !last_status))
            continue;
        collect();
        last_status = pipeline(s);
    }
    return last_status;
}

int main(int argc, char **argv)
{
    if (argc == 2 && help_flag(argv[1]))
        return help("shell");
    if (ciel_path(CIEL_PATH_HOME, NULL, home, sizeof(home)))
        return 1;
    bool initial = argc == 3 && eq(argv[1], "-i");
    bool cmdline = argc == 3 && eq(argv[1], "-c");
    bool script = argc >= 2 && argv[1][0] != '-';
    if (argc != 1 && !initial && !cmdline && !script)
        return error("usage", "shell [-c line | -i initial-line | script.sh]");
    interactive = (argc == 1 || initial) && ciel_job(CIEL_JOB_SESSION, 0) == 0;
    variables();
    if (interactive) {
        history_init();
        source_rc();
    }
    if (script)
        return source_script(argv[1]);
    if (initial)
        execute(argv[2]);
    else if (cmdline)
        return execute(argv[2]);
    char line[LINE];
    while (!leaving) {
        collect();
        int n = readline(line);
        if (n < 0)
            break;
        if (n)
            execute(line);
    }
    return last_status;
}
