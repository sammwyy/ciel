#include <ciel/libc.h>

typedef unsigned (*next_fn)(void);
typedef unsigned *(*pointer_fn)(void);

int main(void)
{
    int gd = ciel_dlopen("libcielgd.so");
    int consumer = ciel_dlopen("libcielconsumer.so");
    next_fn gd_next = (next_fn)ciel_dlsym(gd, "ciel_gd_next");
    next_fn consumer_next = (next_fn)ciel_dlsym(
        consumer, "ciel_gd_consumer_next");
    pointer_fn consumer_pointer = (pointer_fn)ciel_dlsym(
        consumer, "ciel_gd_consumer_pointer");
    unsigned *counter = ciel_dlsym(gd, "ciel_gd_counter");
    if (gd < 1 || consumer < 1 || !gd_next || !consumer_next ||
        !consumer_pointer || !counter || *counter != 3 ||
        consumer_pointer() != counter || consumer_next() != 4 ||
        gd_next() != 5 || ciel_dlclose(gd) != 0 ||
        consumer_next() != 6 || *counter != 6 ||
        ciel_dlclose(consumer) != 0)
        return 1;
    gd = ciel_dlopen("libcielgd.so");
    counter = ciel_dlsym(gd, "ciel_gd_counter");
    if (gd < 1 || !counter || *counter != 3 ||
        ciel_dlclose(gd) != 0)
        return 2;
    const char message[] = "ring3: TLS imports use dependency state\n";
    ciel_write(1, message, sizeof(message) - 1);
    return 0;
}
