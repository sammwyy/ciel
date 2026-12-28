#include <math.h>
#include <stdlib.h>
#include <unistd.h>

static int stage;

static void advance(int expected)
{
    if (stage != expected)
        _Exit(100 + expected);
    stage++;
}

static void first_registered(void) { advance(4); }
static void last_registered(void) { advance(3); }

__attribute__((constructor(300))) static void second(void)
{
    if (sqrt(81) != 9 || atexit(first_registered))
        _Exit(90);
    advance(1);
}

__attribute__((constructor(200))) static void first(void) { advance(0); }
__attribute__((destructor(300))) static void next_to_last(void) { advance(5); }

__attribute__((destructor(200))) static void last(void)
{
    advance(6);
    write(STDOUT_FILENO, "finalized\n", 10);
}

int main(int argc, char **argv)
{
    advance(2);
    if (atexit(last_registered))
        return 91;
    if (argc > 1) {
        if (argv[1][0] == '_')
            _Exit(25);
        exit(24);
    }
    return 23;
}
