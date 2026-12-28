#!/usr/bin/env python3
"""Exercise upstream SQLite's Unix VFS, rollback journal and process locks."""
from source_port import source_port


def compile_sqlite(root, tests, cc):
    probe = root / "probe.c"
    probe.write_text(r"""
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <spawn.h>
#include <unistd.h>
#include "sqlite3.h"

static sqlite3 *db;
static int run(const char *sql, int expected)
{
    int rc = sqlite3_exec(db, sql, NULL, NULL, NULL);
    if (rc == expected)
        return 0;
    fprintf(stderr, "%s: %d %s\n", sql, rc, sqlite3_errmsg(db));
    return 1;
}

int main(int argc, char **argv)
{
    const char *path = "/tmp/records.db";
    if (sqlite3_open(path, &db))
        return 1;
    if (argc > 1) {
        if (run("BEGIN IMMEDIATE", SQLITE_BUSY) || sqlite3_close(db))
            return 2;
        return 26;
    }
    if (run("PRAGMA synchronous=FULL; CREATE TABLE t(id INTEGER PRIMARY KEY, b BLOB);"
            "BEGIN; INSERT INTO t VALUES(1,zeroblob(9000)); COMMIT;"
            "BEGIN IMMEDIATE; DELETE FROM t", SQLITE_OK))
        return 3;
    pid_t pid;
    int status;
    char *args[] = {"/tests/sqlite.elf", "compete", NULL};
    if (posix_spawn(&pid, args[0], NULL, NULL, args, NULL) || waitpid(pid, &status, 0) != pid ||
        !WIFEXITED(status) || WEXITSTATUS(status) != 26)
        return 4;
    if (run("ROLLBACK", SQLITE_OK) || sqlite3_close(db) || sqlite3_open(path, &db))
        return 5;
    sqlite3_stmt *s;
    if (sqlite3_prepare_v2(db, "SELECT length(b) FROM t", -1, &s, NULL) ||
        sqlite3_step(s) != SQLITE_ROW || sqlite3_column_int(s, 0) != 9000 ||
        sqlite3_step(s) != SQLITE_DONE || sqlite3_finalize(s))
        return 6;
    if (sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &s, NULL) ||
        sqlite3_step(s) != SQLITE_ROW || strcmp((const char *)sqlite3_column_text(s, 0), "ok") ||
        sqlite3_finalize(s) || sqlite3_close(db))
        return 7;
    return unlink(path) != 0;
}
""")
    cc("-Os", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
       "-DSQLITE_OS_UNIX=1", "-DSQLITE_THREADSAFE=0", "-DSQLITE_OMIT_WAL",
       "-DSQLITE_MAX_MMAP_SIZE=0", "-DSQLITE_OMIT_LOAD_EXTENSION", "-DSQLITE_TEMP_STORE=3",
       "-DHAVE_PREAD", "-DHAVE_PWRITE", "-DHAVE_USLEEP", "-DSQLITE_DEFAULT_CACHE_SIZE=-64",
       "-DSQLITE_DEFAULT_MEMSTATUS=0", root / "sqlite3.c", probe, "-lm", "-o", tests / "sqlite.elf")


if __name__ == "__main__":
    digest = "1d3049dd0f830a025a53105fc79fd2ab9431aea99e137809d064d8ee8356b032"
    with source_port("sqlite-amalgamation-3500400", digest, compile_sqlite) as vm:
        start = len(vm.serial())
        vm.line("run /tests/sqlite.elf")
        assert vm.wait_for_serial("ring 3 exit status 0\n", 60, start), vm.serial()[start:]
        assert "ring 3 exit status 26\n" in vm.serial()[start:], vm.serial()[start:]
        print("SQLite 3.50.4: Unix VFS, contention, rollback, reopen and integrity: OK")
