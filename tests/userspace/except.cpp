#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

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

struct Item {
    static int live;
    int n;
    Item(int n) : n(n) { live++; }
    Item(const Item &other) : n(other.n)
    {
        if (n == 2)
            throw 2;
        live++;
    }
    ~Item() { live--; }
};
int Item::live;

static bool containers()
{
    std::string text = "123456789";
    text += text;
    std::vector<std::string> names{"c", text, "a", "b"};
    names.push_back(names[1]);
    std::sort(names.begin(), names.end());
    if (names[0] != "123456789123456789" || names[1] != text || names.back() != "c")
        return false;
    auto copy = names;
    copy[0][0] = 'X';
    copy.erase(copy.begin() + 1);
    if (names.front()[0] != '1' || copy.size() != 4 || copy[1] != "a")
        return false;
    std::array<int, 6> a{10, 3, 4, 9, 3, 8};
    std::sort(a.begin(), a.end());
    if (std::lower_bound(a.begin(), a.end(), 4) != a.begin() + 2 || a.back() != 10)
        return false;
    std::vector<Item> v;
    v.reserve(2);
    v.emplace_back(1);
    v.emplace_back(2);
    try {
        v.emplace_back(3);
    } catch (int n) {
        return n == 2 && Item::live == 2 && v.size() == 2 && v[1].n == 2;
    }
    return false;
}

int main()
{
    if (!containers() || Item::live)
        return 2;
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
