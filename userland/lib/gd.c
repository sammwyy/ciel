__thread unsigned ciel_gd_counter = 3;
__thread unsigned ciel_gd_zero;

unsigned ciel_gd_next(void)
{
    return ++ciel_gd_counter;
}

unsigned *ciel_gd_pointer(void)
{
    return &ciel_gd_counter;
}

unsigned ciel_gd_zero_next(void)
{
    return ++ciel_gd_zero;
}
