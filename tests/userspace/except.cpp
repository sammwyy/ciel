#include <stdio.h>

extern "C" {
#include <pthread.h>
}

static int initialized;
struct Counter {
    int *value;
    ~Counter() { ++*value; }
};
struct Error { int value; };
struct Details : Error {};

static int once()
{
    static int value = ++initialized;
    return value;
}

__attribute__((noinline)) static void leaf(int *count)
{
    Counter guard{count};
    throw Details{{17}};
}

__attribute__((noinline)) static void relay(int *count)
{
    try {
        leaf(count);
    } catch (const Error &e) {
        if (e.value == 17)
            throw;
    }
}

static void *worker(void *arg)
{
    int count = 0;
    try {
        relay(&count);
    } catch (int) {
        return nullptr;
    } catch (const Details &e) {
        if (e.value == 17 && count == 1 && once() == 1) {
            try {
                throw 42;
            } catch (int n) {
                return n == 42 && e.value == 17 ? arg : nullptr;
            }
        }
    }
    return nullptr;
}

int main()
{
    auto *numbers = new int[4]{1, 2, 3, 4};
    pthread_t thread;
    void *result;
    if (pthread_create(&thread, nullptr, worker, numbers) || worker(numbers) != numbers ||
        pthread_join(thread, &result) || result != numbers || numbers[3] != 4 || initialized != 1)
        return 1;
    delete[] numbers;
    puts("C++ exceptions, cleanup and worker isolation");
    return 0;
}
