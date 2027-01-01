#ifndef GAMENG_DECK_H
#define GAMENG_DECK_H

#include <stdint.h>

/* Seven-pixel slab numerals and letters, including a narrow pair for 10. */
static const uint8_t gameng_ranks[14][10] = {
    {0x1c,0x36,0x63,0x63,0x63,0x63,0x63,0x63,0x36,0x1c},
    {0x08,0x1c,0x1c,0x36,0x36,0x36,0x7f,0x63,0x63,0x77},
    {0x3e,0x63,0x63,0x03,0x06,0x0c,0x18,0x31,0x63,0x7f},
    {0x3e,0x63,0x03,0x06,0x1c,0x06,0x03,0x03,0x63,0x3e},
    {0x06,0x0e,0x1e,0x36,0x66,0x66,0x7f,0x06,0x06,0x0f},
    {0x7f,0x60,0x60,0x7e,0x03,0x03,0x03,0x63,0x63,0x3e},
    {0x1e,0x30,0x60,0x60,0x7e,0x63,0x63,0x63,0x63,0x3e},
    {0x7f,0x63,0x43,0x06,0x06,0x0c,0x0c,0x18,0x18,0x18},
    {0x3e,0x63,0x63,0x63,0x3e,0x63,0x63,0x63,0x63,0x3e},
    {0x3e,0x63,0x63,0x63,0x63,0x3f,0x03,0x03,0x06,0x3c},
    {0x08,0x18,0x38,0x18,0x18,0x18,0x18,0x18,0x18,0x3c},
    {0x1f,0x06,0x06,0x06,0x06,0x06,0x06,0x66,0x66,0x3c},
    {0x3e,0x63,0x63,0x63,0x63,0x63,0x6b,0x67,0x3e,0x03},
    {0x77,0x66,0x6c,0x78,0x78,0x6c,0x66,0x66,0x63,0x77}
};

/* One end of each court. The lower end is printed upside down. */
static const char gameng_courts[3][21][37] = {
    {
        "..........KKKKKKK...................",
        "....KK..KKRRRRRRRKK.....KKKKKK......",
        "....KYKKRRRRRRRRRRRK..KKWWWWWK......",
        ".....KYYRRRRRRRRRRRRKKWWSWKKK.......",
        "......KKYYYYYYYYYYYYKWWKKK..........",
        "....KKRRRRRRRRRRRRRRYKK.............",
        "...KYYYYYYYYYYYYYYYYYRK.............",
        "....KKKKKKKKKKKKKKKKKK..............",
        "........KFFFFFFKKYKYKK..............",
        "........KKKFFFFFKKYKYK..............",
        ".......KFWWKFFFKFKKYKK..............",
        "......KFFFFFSSFKFKYKYK..............",
        ".....KFFFFSFFFFKKKYKYK..............",
        "......KKFFFFFSSFKKYKKK..............",
        ".......KRRRFFFFKFKYKYK..............",
        "........KFFFFFKFFKKKKWKKK...........",
        "........KFFFFKFFKKWWWKBBRKK.........",
        ".........KKKKFFKWWWKKBBYRRRKK.......",
        ".......KKWWWWKKWWKKBBYYYRRYRRKK.....",
        ".....KKBBKKWWWWKKRRYKKYRRYYYRRRKK...",
        "...KKRBYBBBKKKKRRYRRYKKRRYRYRRRYYKK."
    }, {
        "............KK......................",
        "......KK...KYYK...KK................",
        "......KYK.KYRYK.KYK.................",
        "......KYYKYYYYYKYYK.................",
        "......KRRYYBBYYRRK..................",
        ".....KKYYYYYYYYYYKK.................",
        "....KYYKKKKKKKKKKYYK................",
        "....KYKYKFFFFFFKYYYK................",
        "...KYYKKFFKKFFKKFKYK................",
        "...KYKYKFFWKFFWKFKYYK...............",
        "...KYYKKFFFFFFFSFKYKK.......RR......",
        "...KYKKKFFSSFKFSFKYYK.....RRRRRR....",
        "..KYYKSKFFFFFFFFFKKYK.....RRYYRR....",
        "..KYKYKKKFFFRRRFKKYYK.......RR......",
        "..KYYKYKKFFFFFFFKKYKYK......G.......",
        "..KYKYKYYKKFFFKKYYYKYK....GGG.......",
        ".KKYYKYYKFFKKKFFKYYKYKK....GG.GG....",
        ".KKYKYYKWWFFFFFFWWKYYKRRKK..GGG.....",
        "KKKYYKKRRYWWFFWWYRRKKYYRYK..G.......",
        "KBBKKRRYRRYYWWYYRRYRRKKBBKKKFFFFK...",
        "KBYBBRYRYBBYKKYBBYRYRRYBBKYKFFFK...."
    }, {
        "............KK......................",
        ".....KK....KYYK....KK........K......",
        ".....KYK..KYRYK..KYK........KWK.....",
        ".....KYYKKYYYYYKKYYK........KWK.....",
        ".....KYRRYYBBYYRRYK........KWWBK....",
        ".....KYYYYYYYYYYYYK........KWWBK....",
        ".....KKKKKKKKKKKKKK........KWWBK....",
        "....KWWKFFFFFFFFKWWK.......KWWBK....",
        "....KWKKKKFFFFKKKKWK.......KWWBK....",
        "....KWWKFWKFFFKWFKWWK......KWWBK....",
        "...KKWKKFFFFKSFFFKKWK......KWWBK....",
        "...KWWKKFFSSFSFSFKWWK......KWWBK....",
        "...KWKWKKKKFFFKKKKKWK......KWWBK....",
        "..KKWWKWWWWKKKWWWWKWWK.....KWWBK....",
        "..KWWKKWWKKRRRKKWWKKWK.....KWWBK....",
        "..KKWKWWWWWWWWWWWWWKWK...KKKYYKKKK..",
        "..KRRKKWWKWWKWWKWWKKRRK..KYYRRYYYK..",
        ".KRYRRKKWWKWKWKWWKKRRYRK.KKKYYKKKK..",
        "KRYBYRRKKWWWWWWWKKRRYBYRK..KFFFK....",
        "KRYBYRRYYKKWWKKYYRRYBYRRKKKFFFFK....",
        "KRRYYRRYBBYKKYBBYRRRYYRRRYKKFFFK...."
    }
};

#endif
