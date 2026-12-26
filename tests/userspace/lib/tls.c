__thread unsigned ciel_tls_counter = 5;
static __thread unsigned zero;

unsigned ciel_tls_next(void)
{
    return ++ciel_tls_counter;
}

unsigned *ciel_tls_pointer(void)
{
    return &ciel_tls_counter;
}

unsigned ciel_tls_zero_next(void)
{
    return ++zero;
}
