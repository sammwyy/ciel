unsigned version_one(void)
{
    return 101;
}

unsigned version_two(void)
{
    return 202;
}

__asm__(".symver version_one,ciel_versioned@CIEL_1");
__asm__(".symver version_two,ciel_versioned@@CIEL_2");
