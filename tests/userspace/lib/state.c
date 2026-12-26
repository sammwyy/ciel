static unsigned counter = 5;
static unsigned * volatile active_counter = &counter;
unsigned ciel_state_shared_symbol = 30;

__attribute__((constructor)) static void initialize_state(void)
{
    *active_counter = 7;
}

__attribute__((destructor)) static void finalize_state(void)
{
    ciel_state_shared_symbol = 77;
}

unsigned ciel_state_next(void)
{
    return ++*active_counter;
}

unsigned *ciel_state_pointer(void)
{
    return &counter;
}
