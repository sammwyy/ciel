extern unsigned ciel_state_next(void);
extern unsigned ciel_state_shared_symbol;

static unsigned chain_initial_value;

__attribute__((constructor)) static void initialize_chain(void)
{
    chain_initial_value = ciel_state_next();
}

__attribute__((destructor)) static void finalize_chain(void)
{
    ciel_state_shared_symbol = 33;
}

unsigned ciel_chain_initial_value(void)
{
    return chain_initial_value;
}

unsigned ciel_chain_next(void)
{
    return ciel_state_next();
}

unsigned ciel_chain_object_next(void)
{
    return ++ciel_state_shared_symbol;
}
