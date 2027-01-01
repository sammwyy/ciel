#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <gameng.h>
#include <gameng/cards.h>

static void test_gfx_primitives(void)
{
    uint32_t tile[64 * 64];
    memset(tile, 0, sizeof(tile));
    gameng_gfx_t g = {
        .canvas = {
            .tile = tile, .tx = 10, .ty = 20, .width = 64, .height = 64,
            .surface_width = 128, .surface_height = 128
        }
    };

    assert(gameng_visible(&g, 10, 20, 4, 4));
    assert(!gameng_visible(&g, 0, 0, 10, 20));
    assert(!gameng_visible(&g, 74, 20, 10, 10));

    /* Solid fill + tile clipping */
    gameng_fill(&g, 8, 18, 6, 6, 0x102030);
    assert(tile[0] == 0x102030);
    assert(tile[3 * 64 + 3] == 0x102030);
    assert(tile[4 * 64 + 4] == 0);

    /* Alpha blend over 0x102030 with 0xff0000 at alpha ~128 */
    gameng_fill_alpha(&g, 10, 20, 2, 2, 0xff0000, 128);
    uint32_t blended = tile[0];
    assert(((blended >> 16) & 0xff) > 0x70 && ((blended >> 16) & 0xff) < 0x98);
    assert(((blended >> 8) & 0xff) < 0x18);

    /* Disc */
    gameng_disc(&g, 30, 40, 4, 0x00ff00);
    assert(tile[(40 - 20) * 64 + (30 - 10)] == 0x00ff00);
    assert(tile[(40 - 20) * 64 + (35 - 10)] == 0);

    /* Line */
    gameng_line(&g, 40, 22, 46, 28, 0xabcdef);
    assert(tile[(22 - 20) * 64 + (40 - 10)] == 0xabcdef);
    assert(tile[(25 - 20) * 64 + (43 - 10)] == 0xabcdef);
    assert(tile[(28 - 20) * 64 + (46 - 10)] == 0xabcdef);

    /* Rounded rect with softened corners */
    gameng_fill(&g, 50, 20, 10, 10, 0x000000);
    gameng_round_rect(&g, 50, 20, 10, 10, 0xffffff);
    assert(tile[(20 - 20) * 64 + (51 - 10)] == 0xffffff);
    uint32_t corner = tile[(20 - 20) * 64 + (50 - 10)];
    assert(corner > 0 && corner < 0xffffff);

    /* Blit with color key and horizontal flip */
    const uint32_t img[4] = { 0xff112233u, 0x00445566u, 0xff778899u, 0xffaabbccu };
    gameng_fill(&g, 12, 50, 4, 4, 0x050505);
    gameng_blit(&g, 12, 50, 2, 2, img, 2, 2, GAMENG_BLIT_KEY | GAMENG_BLIT_FLIP_X);
    assert(tile[(50 - 20) * 64 + (12 - 10)] == 0x050505); /* transparent pixel skipped */
    assert(tile[(50 - 20) * 64 + (13 - 10)] == 0x112233); /* flipped left->right */
    assert(tile[(51 - 20) * 64 + (12 - 10)] == 0xaabbcc);

    /* Indexed sprite with rotation */
    const uint32_t pal[2] = { 0x123456, 0x654321 };
    const char spr[] = "0." "..";
    gameng_fill(&g, 20, 50, 4, 4, 0);
    gameng_sprite(&g, 20, 50, 2, spr, 2, pal, 2); /* 180 deg -> bottom-right */
    assert(tile[(50 - 20) * 64 + (20 - 10)] == 0);
    assert(tile[(51 - 20) * 64 + (21 - 10)] == 0x123456);

    /* Playing card renderer (face-up, face-down, empty) */
    gameng_card_draw(&g, 12, 22, 13, false); /* King of Spades */
    assert(tile[(23 - 20) * 64 + (13 - 10)] == 0xfffdf5);
}

static void test_rng_undo_anim(void)
{
    gameng_t eng;
    gameng_config_t cfg = { .title = "Test", .width = 320, .height = 200 };
    gameng_headless_init(&eng, &cfg, NULL, 42u);

    /* Deterministic shuffle */
    uint8_t a[16], b[16];
    for (int i = 0; i < 16; i++)
        a[i] = b[i] = (uint8_t)i;
    gameng_rng_seed(&eng.rng, 999u);
    gameng_shuffle(&eng, a, 16);
    gameng_rng_seed(&eng.rng, 999u);
    gameng_shuffle(&eng, b, 16);
    assert(memcmp(a, b, sizeof(a)) == 0);

    /* Generic undo ring buffer with wrap-around */
    int state = 0, slots[3];
    gameng_undo_attach(&eng, &state, sizeof(state), slots, 3);
    for (int v = 1; v <= 5; v++) {
        gameng_undo_push(&eng);
        state = v;
    }
    assert(gameng_undo_depth(&eng) == 3 && eng.moves == 5);
    assert(gameng_undo_pop(&eng) && state == 4);
    assert(gameng_undo_pop(&eng) && state == 3);
    assert(gameng_undo_pop(&eng) && state == 2);
    assert(!gameng_undo_pop(&eng) && state == 2);

    /* Quadratic slide & linear lerp easing */
    eng.animate_on = true;
    gameng_animate(&eng, 4);
    assert(gameng_anim_slide(&eng, 0, 100) == 0);
    assert(gameng_anim_lerp(&eng, 0, 100) == 0);
    eng.anim_frames = 2;
    assert(gameng_anim_lerp(&eng, 0, 100) == 50);
    assert(gameng_anim_slide(&eng, 0, 100) == 75);
    eng.anim_frames = 0;
    assert(gameng_anim_slide(&eng, 0, 100) == 100);
}

int main(void)
{
    test_gfx_primitives();
    test_rng_undo_anim();
    puts("libgameng (2D gfx, clipping, alpha, sprites, cards, RNG, undo, easing): OK");
    return 0;
}
