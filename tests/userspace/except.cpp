#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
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
    {
        std::weak_ptr<Item> weak;
        std::unordered_map<std::string, std::shared_ptr<Item>> refs;
        refs["key"] = std::make_shared<Item>(42);
        weak = refs["key"];
        auto copy = refs;
        refs.clear();
        auto held = weak.lock();
        if (!held || held->n != 42 || held.use_count() != 2 || copy.erase("key") != 1)
            return false;
        held.reset();
        if (!weak.expired() || weak.lock() || Item::live)
            return false;
        struct Collision { unsigned operator()(int) const { return 1; } };
        std::unordered_map<int, int, Collision> table;
        int *address = &table[0];
        for (int i = 1; i < 128; ++i)
            table.emplace(i, i);
        if (&table[0] != address || table.insert({1, 0}).second || !table.erase(32))
            return false;
        int sum = 0;
        for (const auto &kv : table)
            sum += kv.second;
        if (sum != 8128 - 32 || table.count(32))
            return false;
    }
    {
        std::map<int, std::unique_ptr<Item>> items;
        std::set<int> keys{3, 3, 7};
        for (int i = 0; i < 128; ++i) {
            keys.insert(i);
            items[i] = std::make_unique<Item>(i);
        }
        auto held = items.find(33);
        for (int i = 0; i < 128; i += 2)
            if (!keys.erase(i) || !items.erase(i) || items.erase(i))
                return false;
        auto copy = keys;
        keys.clear();
        auto a = std::make_unique<int[]>(64);
        unsigned n = 0;
        for (int key : copy) {
            if (key != int(2 * n + 1) || a[n] || items[key]->n != key)
                return false;
            a[n++] = key;
        }
        if (n != 64 || held->second->n != 33 || Item::live != 64 ||
            *copy.lower_bound(32) != 33 || *--copy.end() != 127)
            return false;
        for (int i = 0; i < 64; i++)
            if (!items.erase(2 * ((i * 37) % 64) + 1))
                return false;
        std::map<std::string, int> counts;
        counts.insert(std::make_pair(std::string("one"), 1));
        if (!items.empty() || Item::live || ++counts["one"] != 2)
            return false;
    }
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
