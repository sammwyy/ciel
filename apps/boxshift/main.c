#include "table.h"

static boxes_t *const room = &pos.boxes;
static int stride;
static bool pushing;

/* # wall, . dock, $ crate, * delivered, @ player, + player on dock. */
static const char *rooms[][10] = {
    {"########","#      #","# @ $ .#","#      #","#   $ .#","#      #","########"},
    {"#########","#  .  . #","#  $    #","# ### $ #","#   @   #","#########"},
    {"#########","#   #   #","# . $ @ #","#   # $ #","#   # . #","#########"},
    {"##########","#   .    #","#   $    #","#  $@$   #","# .    . #","#        #","##########"},
    {"##########","#  #     #","#  # . . #","#   $$   #","#   @ $  #","#  #   . #","#  #     #","##########"},
    {"##########","# .    . #","#   ##   #","#  $  $  #","#  # @#  #","#   $$   #","# .    . #","##########"},
    {"###########","#   #     #","# . #  .  #","#  $   $  #","#   ###   #","#   $@$   #","# . #   . #","#   #     #","###########"},
    {"###########","#    .    #","#  #   #  #","# . $ $ . #","#   $@$   #","#  # $ #  #","# .     . #","#         #","###########"}
};
enum { ROOMS = sizeof(rooms)/sizeof(rooms[0]) };

static void boxes_init(void)
{
    memset(room->map, '~', sizeof(room->map));
    int h = 0;
    while (h < 10 && rooms[option][h])
        h++;
    for (int i = 0; i < h; i++) {
        const char *line = rooms[option][i];
        int n = strlen(line);
        memcpy(room->map+((10-h)/2+i)*12+(12-n)/2, line, n);
    }
    for (int i = 0; i < 120; i++)
        if (room->map[i] == '@')
            room->player = i;
}

static void walk(int step)
{
    char *a = room->map;
    int from = room->player, to = from+step, beyond = to+step;
    bool push = a[to] == '$' || a[to] == '*';
    if (a[to] == '#' || (push && a[beyond] != ' ' && a[beyond] != '.'))
        return;
    remember();
    if (push) {
        a[beyond] = a[beyond] == '.' ? '*' : '$';
        room->pushes++;
    }
    a[from] = a[from] == '+' ? '.' : ' ';
    a[to] = a[to] == '.' || a[to] == '*' ? '+' : '@';
    room->player = to;
    stride = step;
    pushing = push;
    if (!memchr(a, '$', sizeof(room->map)))
        pos.result = option == ROOMS-1 ? "All rooms complete!" : "Delivered!  Enter for the next room";
    feedback(pos.result ? WIN : !push ? STEP : a[beyond] == '*' ? DOCK : SHOVE, push ? 5 : 3);
}

static void floor_square(canvas_t *c, int x, int y, char ch)
{
    if (ch == '#') {
        for (int i = 0; i < 2; i++) {
            ciel_canvas_fill(c, x, y+16*i, 32, 16, 0x69758a);
            relief(c, x, y+16*i, 32, 16, 0x98a7c0, 0x303848);
            ciel_canvas_fill(c, x+(i ? 9 : 24), y+16*i, 2, 16, 0x42495f);
        }
        return;
    }
    ciel_canvas_fill(c, x, y, 32, 32, 0xb4a78a);
    relief(c, x, y, 32, 32, 0xc8bca2, 0x998b77);
    if (ch == '.' || ch == '+' || ch == '*') {
        dot(c, x+16, y+16, 12, 0x77481a);
        dot(c, x+16, y+16, 10, 0xffd644);
        dot(c, x+16, y+16, 6, 0x975d21);
    }
}

static void occupant(canvas_t *c, int x, int y, char ch)
{
    if (ch == '$' || ch == '*') {
        unsigned edge = ch == '*' ? 0x93dc69 : 0xe9a74e;
        ciel_canvas_fill(c, x+1, y+1, 30, 30, ch == '*' ? 0x32703b : 0x92501f);
        for (int i = 5; i < 26; i++) {
            ciel_canvas_fill(c, x+i, y+i-1, 2, 4, edge);
            ciel_canvas_fill(c, x+30-i, y+i-1, 2, 4, edge);
        }
        for (int i = 2; i <= 4; i++)
            ciel_canvas_frame(c, x+i, y+i, 32-i*2, 32-i*2, edge);
        relief(c, x+1, y+1, 30, 30, LINEN, 0x542f17);
    } else if (ch == '@' || ch == '+') {
        dot(c, x+16, y+21, 10, 0x173466);
        dot(c, x+16, y+20, 8, 0x3174c0);
        dot(c, x+16, y+13, 8, 0xffcd90);
        for (int i = 0; i < 2; i++) {
            ciel_canvas_fill(c, x+12+i*7, y+13, 2, 4, INK);
            ciel_canvas_fill(c, x+6+i*12, y+27, 8, 4, 0x442719);
        }
        dot(c, x+16, y+8, 7, 0xffb220);
        ciel_canvas_fill(c, x+5, y+8, 22, 4, 0xffdc39);
    }
}

static void boxes_key(unsigned k)
{
    if (k == CIEL_KEY_PAGEUP)
        start((option+ROOMS-1)%ROOMS);
    else if (k == CIEL_KEY_PAGEDOWN || (pos.result && k == CIEL_KEY_ENTER))
        start((option+1)%ROOMS);
    else if (!pos.result) {
        if (k == CIEL_KEY_LEFT || k == 'a') walk(-1);
        if (k == CIEL_KEY_RIGHT || k == 'd') walk(1);
        if (k == CIEL_KEY_UP || k == 'w') walk(-12);
        if (k == CIEL_KEY_DOWN || k == 's') walk(12);
    }
}

static void boxes_click(int x, int y, bool right)
{
    (void)right;
    if (inside(x, y, 112, 32, 384, 320) && !pos.result) {
        int d = (y-32)/32*12+(x-112)/32-room->player;
        if (magnitude(d) == 1 || magnitude(d) == 12)
            walk(d);
    }
}

static void boxes_draw(canvas_t *c)
{
    for (int i = 0; i < 120; i++) {
        int x = 112+i%12*32, y = 32+i/12*32;
        if (room->map[i] != '~' && visible(c, x, y, 32, 32))
            floor_square(c, x, y, room->map[i]);
    }
    for (int i = 0; i < 120; i++) {
        int x = 112+i%12*32, y = 32+i/12*32;
        if (frames_left && (i == room->player || (pushing && i == room->player+stride))) {
            x = slide(x-stride%12*32, x);
            y = slide(y-stride/12*32, y);
        }
        if (visible(c, x, y, 32, 32))
            occupant(c, x, y, room->map[i]);
    }
    label(c, 156, 359, "Room    / 8    Moves       Pushes", LINEN);
    number(c, 204, 359, option+1, LINEN);
    number(c, 327, 359, pos.moves, LINEN);
    number(c, 433, 359, room->pushes, LINEN);
}

const board_t board = {
    .name = "Boxshift", .kind = BOXES,
    .tip = "Arrows: walk or push   U: undo   Page Up/Down: change room",
    .rules = {"Push each crate onto a round brass dock.",
              "You can push one crate at a time, never pull.",
              "Enter advances after a win. F2 resets the room."},
    .key = boxes_key,
    .init = boxes_init, .draw = boxes_draw, .click = boxes_click
};
