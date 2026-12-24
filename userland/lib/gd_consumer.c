extern __thread unsigned ciel_gd_counter;

unsigned ciel_gd_consumer_next(void)
{
    return ++ciel_gd_counter;
}

unsigned *ciel_gd_consumer_pointer(void)
{
    return &ciel_gd_counter;
}
