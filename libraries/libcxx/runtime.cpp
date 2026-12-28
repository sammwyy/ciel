#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <ciel/tls.h>

namespace std {
class type_info {
public:
    virtual ~type_info();
    const char *name;
};
type_info::~type_info() = default;
[[noreturn]] void terminate() noexcept { abort(); }
struct bad_alloc {};
}

namespace __cxxabiv1 {
struct __class_type_info : std::type_info { ~__class_type_info() override; };
struct __si_class_type_info : __class_type_info {
    ~__si_class_type_info() override;
    const __class_type_info *base;
};
struct __fundamental_type_info : std::type_info { ~__fundamental_type_info() override; };
struct __pointer_type_info : std::type_info { ~__pointer_type_info() override; };
__pointer_type_info::~__pointer_type_info() = default;
__class_type_info::~__class_type_info() = default;
__si_class_type_info::~__si_class_type_info() = default;
__fundamental_type_info::~__fundamental_type_info() = default;
}

void *operator new(size_t n)
{
    if (void *p = malloc(n ? n : 1))
        return p;
    throw std::bad_alloc{};
}
void *operator new[](size_t n) { return ::operator new(n); }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
void operator delete[](void *p, size_t) noexcept { free(p); }

extern "C" int sched_yield();
extern "C" int __cxa_guard_acquire(unsigned *guard)
{
    for (;;) {
        unsigned expected = 0;
        if (__atomic_compare_exchange_n(guard, &expected, 256, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE))
            return 1;
        if (expected == 1)
            return 0;
        sched_yield();
    }
}
extern "C" void __cxa_guard_release(unsigned *guard) { __atomic_store_n(guard, 1, __ATOMIC_RELEASE); }
extern "C" void __cxa_guard_abort(unsigned *guard) { __atomic_store_n(guard, 0, __ATOMIC_RELEASE); }
extern "C" void __cxa_pure_virtual() { std::terminate(); }

// Clang i386 SjLj context, registered only by functions with landing pads.
struct Frame {
    Frame *prev;
    int site;
    uintptr_t data[4];
    void *personality;
    const unsigned char *table;
    uintptr_t bp, pc, sp;
};
struct alignas(16) Exception {
    const std::type_info *type;
    void (*destroy)(void *);
    Exception *outer;
    bool rethrow;
};
static_assert(offsetof(Frame, bp) == 32 && sizeof(Frame) == 44);

template<typename T, unsigned slot> static T *&local()
{
    uintptr_t *tcb;
    asm("movl %%gs:0, %0" : "=r"(tcb));
    return *reinterpret_cast<T **>(tcb + slot);
}
static Frame *&frames() { return local<Frame, CIEL_TLS_UNWIND_WORD>(); }
static Exception *&caught() { return local<Exception, CIEL_TLS_CATCH_WORD>(); }

extern "C" void __gxx_personality_sj0() {}
extern "C" void _Unwind_SjLj_Register(Frame *f)
{
    f->prev = frames();
    frames() = f;
}
extern "C" void _Unwind_SjLj_Unregister(Frame *f) { frames() = f->prev; }

static int leb(const unsigned char *&p, bool sign = false)
{
    unsigned value = 0, shift = 0, b;
    do {
        if (shift >= 32)
            std::terminate();
        b = *p++;
        value |= (b & 127) << shift;
        shift += 7;
    } while (b & 128);
    if (sign && (b & 64) && shift < 32)
        value |= ~0u << shift;
    return value;
}

extern "C" const void *si_table[] asm("_ZTVN10__cxxabiv120__si_class_type_infoE");
static bool matches(const std::type_info *actual, const std::type_info *wanted)
{
    while (wanted && actual != wanted) {
        if (*reinterpret_cast<const void *const *>(actual) != si_table + 2)
            return false;
        actual = static_cast<const __cxxabiv1::__si_class_type_info *>(actual)->base;
    }
    return true;
}

// SjLj uses one-based call-site numbers, paired ULEBs, and a backwards
// table of absolute type pointers. A zero action is a cleanup, not a catch.
static bool landing(Frame *f, Exception *e)
{
    const unsigned char *p = f->table;
    if (!p || f->site < 0)
        return false;
    if (!f->site || *p++ != 255)
        std::terminate();
    const unsigned char *types = nullptr;
    unsigned encoding = *p++;
    if (encoding == 0) {
        unsigned distance = leb(p);
        types = p + distance;
    } else if (encoding != 255)
        std::terminate();
    if (*p++ != 3)
        std::terminate();
    unsigned length = leb(p);
    const unsigned char *actions = p + length;
    int pad = 0, action = 0;
    for (int i = 0; i < f->site; i++) {
        if (p >= actions)
            std::terminate();
        pad = leb(p);
        action = leb(p);
    }
    int selector = 0;
    if (action) {
        bool cleanup = false;
        p = actions + action - 1;
        for (;;) {
            int filter = leb(p, true);
            if (!filter)
                cleanup = true;
            else if (filter < 0 || !types)
                std::terminate();
            else if (matches(e->type, reinterpret_cast<const std::type_info *const *>(types)[-filter])) {
                selector = filter;
                break;
            }
            const unsigned char *relative = p;
            int delta = leb(p, true);
            if (!delta)
                break;
            p = relative + delta;
        }
        if (!selector && !cleanup)
            return false;
    }
    f->data[0] = reinterpret_cast<uintptr_t>(e);
    f->data[1] = selector;
    f->site = pad;
    return true;
}

[[noreturn]] static void propagate(Exception *e)
{
    while (Frame *f = frames()) {
        if (landing(f, e)) {
            asm volatile("mov 32(%%eax), %%ebp; mov 40(%%eax), %%esp; jmp *36(%%eax)"
                         : : "a"(f) : "memory");
            __builtin_unreachable();
        }
        frames() = f->prev;
    }
    std::terminate();
}
extern "C" void *__cxa_allocate_exception(size_t n)
{
    if (n > SIZE_MAX - sizeof(Exception))
        std::terminate();
    auto *e = static_cast<Exception *>(calloc(1, sizeof(Exception) + n));
    if (!e)
        std::terminate();
    return e + 1;
}
extern "C" void __cxa_free_exception(void *obj) { free(static_cast<Exception *>(obj) - 1); }
extern "C" void __cxa_throw(void *obj, const std::type_info *type, void (*destroy)(void *))
{
    auto *e = static_cast<Exception *>(obj) - 1;
    e->type = type;
    e->destroy = destroy;
    propagate(e);
}
extern "C" void _Unwind_SjLj_Resume(Exception *e)
{
    frames() = frames()->prev;
    propagate(e);
}
extern "C" void *__cxa_get_exception_ptr(Exception *e) { return e + 1; }
extern "C" void *__cxa_begin_catch(Exception *e)
{
    e->outer = caught();
    caught() = e;
    return e + 1;
}
extern "C" void __cxa_end_catch()
{
    Exception *e = caught();
    caught() = e->outer;
    if (e->rethrow) {
        e->rethrow = false;
        return;
    }
    if (e->destroy)
        e->destroy(e + 1);
    free(e);
}
extern "C" void __cxa_rethrow()
{
    if (!caught())
        std::terminate();
    caught()->rethrow = true;
    propagate(caught());
}
