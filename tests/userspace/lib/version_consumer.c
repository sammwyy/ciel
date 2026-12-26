extern unsigned version_one(void);
__asm__(".symver version_one,ciel_versioned@CIEL_1");

unsigned ciel_version_consume(void)
{
    return version_one();
}
