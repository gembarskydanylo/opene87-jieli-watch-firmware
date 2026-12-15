#include "dw_games.h"
#include <string.h>

uint32_t dw_rand(uint32_t *seed)
{
    *seed = *seed * 1664525u + 1013904223u;
    return *seed >> 8;
}

/* ===================== Orbit (rules unchanged from Codex TEST-002.2) ===================== */
const uint16_t dw_orbit_masks[7] = {3, 19, 7, 626, 23, 51, 99};

static int orbit_width(unsigned m)
{
    for (int w = 3; w > 0; --w) {
        if (m & (0x111u << (w - 1))) {
            return w;
        }
    }
    return 0;
}

int dw_orbit_fits(const dw_orbit *g, int x, int y, unsigned m)
{
    for (int i = 0; i < 12; i++) {
        if (m & (1u << i)) {
            int a = x + i % 4, b = y + i / 4;
            if (a < 0 || a >= ORBIT_W || b < 0 || b >= ORBIT_H || g->cells[b][a]) {
                return 0;
            }
        }
    }
    return 1;
}

static void orbit_spawn(dw_orbit *g)
{
    g->color = g->next_color;
    g->next_color = (uint8_t)(1 + dw_rand(&g->rng) % 7);
    g->shape = dw_orbit_masks[g->color - 1];
    g->x = (int8_t)((ORBIT_W - orbit_width(g->shape)) / 2);
    g->y = 0;
    g->over = !dw_orbit_fits(g, g->x, 0, g->shape);
}

void dw_orbit_restart(dw_orbit *g, uint32_t seed)
{
    memset(g, 0, sizeof *g);
    g->rng = seed;
    g->next_color = (uint8_t)(1 + dw_rand(&g->rng) % 7);
    orbit_spawn(g);
}

unsigned dw_orbit_period_ms(const dw_orbit *g)
{
    return g->score >= 1710 ? 150 : 720 - g->score / 3;
}

static void orbit_rotate(dw_orbit *g)
{
    unsigned n = 0, h = g->shape > 255 ? 3 : g->shape > 15 ? 2 : 1;
    for (unsigned i = 0; i < 12; i++) {
        if (g->shape & (1u << i)) {
            n |= 1u << ((i % 4) * 4 + h - 1 - i / 4);
        }
    }
    static const int8_t kicks[] = {0, -1, 1, -2, 2};
    for (int i = 0; i < 5; i++) {
        if (dw_orbit_fits(g, g->x + kicks[i], g->y, n)) {
            g->x = (int8_t)(g->x + kicks[i]);
            g->shape = (uint16_t)n;
            return;
        }
    }
}

static void orbit_fall(dw_orbit *g)
{
    if (g->over || g->paused) {
        return;
    }
    if (dw_orbit_fits(g, g->x, g->y + 1, g->shape)) {
        g->y++;
        return;
    }
    for (int i = 0; i < 12; i++) {
        if (g->shape & (1u << i)) {
            g->cells[g->y + i / 4][g->x + i % 4] = g->color;
        }
    }
    unsigned lines = 0;
    for (int i = ORBIT_H - 1; i >= 0; i--) {
        if (!memchr(g->cells[i], 0, ORBIT_W)) {
            memmove(g->cells + 1, g->cells, (size_t)i * ORBIT_W);
            memset(g->cells[0], 0, ORBIT_W);
            lines++;
            i++;
        }
    }
    g->lines = (uint16_t)(g->lines + lines);
    g->score += 1 + 100 * lines * lines;
    orbit_spawn(g);
}

void dw_orbit_play(dw_orbit *g, enum dw_orbit_action a)
{
    if (a == ORBIT_RESET) {
        dw_orbit_restart(g, g->rng);
        return;
    }
    if (g->over) {
        return;
    }
    if (a == ORBIT_PAUSE) {
        g->paused = !g->paused;
        return;
    }
    if (g->paused) {
        return;
    }
    if (a == ORBIT_TURN) {
        orbit_rotate(g);
        return;
    }
    if (a == ORBIT_LEFT || a == ORBIT_RIGHT) {
        int dx = a == ORBIT_LEFT ? -1 : 1;
        if (dw_orbit_fits(g, g->x + dx, g->y, g->shape)) {
            g->x = (int8_t)(g->x + dx);
        }
        return;
    }
    if (a == ORBIT_DROP) {
        while (dw_orbit_fits(g, g->x, g->y + 1, g->shape)) {
            g->y++;
        }
    }
    orbit_fall(g);
}

int dw_orbit_ghost_y(const dw_orbit *g)
{
    int y = g->y;
    while (dw_orbit_fits(g, g->x, y + 1, g->shape)) {
        y++;
    }
    return y;
}

/* ===================== Snake ===================== */
static void bit_set(uint8_t *bits, unsigned i, int v)
{
    if (v) {
        bits[i / 8] |= (uint8_t)(1u << (i % 8));
    } else {
        bits[i / 8] &= (uint8_t)~(1u << (i % 8));
    }
}

int dw_snake_at(const dw_snake *g, uint8_t cell)
{
    return cell < SNAKE_MAX && (g->occupied[cell / 8] >> (cell % 8) & 1);
}

uint8_t dw_snake_head(const dw_snake *g)
{
    return g->body[(g->tail + g->len - 1) % SNAKE_MAX];
}

static void snake_place_food(dw_snake *g)
{
    unsigned free_cells = SNAKE_MAX - g->len;
    if (!free_cells) {
        g->won = 1;
        g->over = 1;
        g->food = 0xFF;
        return;
    }
    /* Pick the k-th free cell: uniform and always terminates. */
    unsigned k = dw_rand(&g->rng) % free_cells;
    for (unsigned c = 0; c < SNAKE_MAX; c++) {
        if (!dw_snake_at(g, (uint8_t)c) && k-- == 0) {
            g->food = (uint8_t)c;
            return;
        }
    }
}

void dw_snake_restart(dw_snake *g, uint32_t seed)
{
    memset(g, 0, sizeof *g);
    g->rng = seed;
    g->len = 3;
    unsigned y = SNAKE_N / 2;
    for (unsigned i = 0; i < 3; i++) {
        g->body[i] = (uint8_t)(y * SNAKE_N + 2 + i);
        bit_set(g->occupied, g->body[i], 1);
    }
    g->dir = g->pending_dir = DIR_RIGHT;
    snake_place_food(g);
}

void dw_snake_turn(dw_snake *g, uint8_t dir)
{
    if (dir > DIR_LEFT || g->over) {
        return;
    }
    /* Compare with the direction actually travelled, so two quick turns between
     * steps cannot reverse the snake into itself. */
    if ((dir + 2) % 4 != g->dir) {
        g->pending_dir = dir;
    }
}

void dw_snake_turn_relative(dw_snake *g, int right)
{
    dw_snake_turn(g, (uint8_t)((g->pending_dir + (right ? 1 : 3)) % 4));
}

unsigned dw_snake_period_ms(const dw_snake *g)
{
    unsigned p = 320 - 6 * (g->len - 3);
    return p < 110 ? 110 : p;
}

int dw_snake_step(dw_snake *g)
{
    if (g->over || g->paused) {
        return 0;
    }
    g->dir = g->pending_dir;
    uint8_t head = dw_snake_head(g);
    int x = head % SNAKE_N, y = head / SNAKE_N;
    static const int8_t dx[] = {0, 1, 0, -1}, dy[] = {-1, 0, 1, 0};
    x += dx[g->dir];
    y += dy[g->dir];
    if (x < 0 || x >= SNAKE_N || y < 0 || y >= SNAKE_N) {
        g->over = 1;
        return 1;
    }
    uint8_t next = (uint8_t)(y * SNAKE_N + x);
    int eat = next == g->food;
    uint8_t tail_cell = g->body[g->tail];
    /* Moving into the cell the tail is leaving this very step is legal. */
    if (dw_snake_at(g, next) && (eat || next != tail_cell)) {
        g->over = 1;
        return 1;
    }
    if (!eat) {
        bit_set(g->occupied, tail_cell, 0);
        g->tail = (uint16_t)((g->tail + 1) % SNAKE_MAX);
        g->len--;
    }
    g->body[(g->tail + g->len) % SNAKE_MAX] = next;
    g->len++;
    bit_set(g->occupied, next, 1);
    if (eat) {
        g->score += 10;
        snake_place_food(g);
    }
    return 1;
}

/* ===================== 2048 ===================== */
static void add_tile(dw_2048 *g)
{
    unsigned empty = 0;
    for (int i = 0; i < 16; i++) {
        empty += !g->t[i / 4][i % 4];
    }
    if (!empty) {
        return;
    }
    unsigned k = dw_rand(&g->rng) % empty;
    uint8_t v = dw_rand(&g->rng) % 10 == 0 ? 2 : 1; /* 10 % fours */
    for (int i = 0; i < 16; i++) {
        if (!g->t[i / 4][i % 4] && k-- == 0) {
            g->t[i / 4][i % 4] = v;
            return;
        }
    }
}

void dw_2048_restart(dw_2048 *g, uint32_t seed)
{
    memset(g, 0, sizeof *g);
    g->rng = seed;
    add_tile(g);
    add_tile(g);
    for (int i = 0; i < 16; i++) {
        if (g->t[i / 4][i % 4] > g->best) {
            g->best = g->t[i / 4][i % 4];
        }
    }
}

/* Slides one line of 4 toward index 0; each tile merges at most once. */
static int slide(uint8_t *c[4], uint32_t *score, uint8_t *best)
{
    uint8_t out[4] = {0};
    int n = 0, merged = 0, moved = 0;
    for (int i = 0; i < 4; i++) {
        if (!*c[i]) {
            continue;
        }
        if (n && !merged && out[n - 1] == *c[i] && out[n - 1] < 17) {
            out[n - 1]++;
            *score += 1u << out[n - 1];
            if (out[n - 1] > *best) {
                *best = out[n - 1];
            }
            merged = 1;
        } else {
            out[n++] = *c[i];
            merged = 0;
        }
    }
    for (int i = 0; i < 4; i++) {
        if (*c[i] != out[i]) {
            moved = 1;
            *c[i] = out[i];
        }
    }
    return moved;
}

int dw_2048_move(dw_2048 *g, uint8_t dir)
{
    if (g->over || dir > DIR_LEFT) {
        return 0;
    }
    int moved = 0;
    for (int line = 0; line < 4; line++) {
        uint8_t *c[4];
        for (int i = 0; i < 4; i++) {
            switch (dir) {
            case DIR_LEFT: c[i] = &g->t[line][i]; break;
            case DIR_RIGHT: c[i] = &g->t[line][3 - i]; break;
            case DIR_UP: c[i] = &g->t[i][line]; break;
            default: c[i] = &g->t[3 - i][line]; break;
            }
        }
        moved |= slide(c, &g->score, &g->best);
    }
    if (moved) {
        add_tile(g);
        if (g->best >= 11) {
            g->won = 1;
        }
        g->over = !dw_2048_can_move(g);
    }
    return moved;
}

int dw_2048_can_move(const dw_2048 *g)
{
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            uint8_t v = g->t[y][x];
            if (!v || (x < 3 && g->t[y][x + 1] == v) || (y < 3 && g->t[y + 1][x] == v)) {
                return 1;
            }
        }
    }
    return 0;
}

/* ===================== Glide ===================== */
#define GLIDE_GRAVITY 2     /* 1/16 px per step^2 (2.2 kid-friendly: was 6) */
#define GLIDE_FLAP (-56)    /* 1/16 px per step (was -100) */
#define GLIDE_MAX_FALL 60   /* was 160 */
#define GLIDE_SPEED 1       /* px per step (was 2) */

static int16_t glide_gap(dw_glide *g)
{
    int lo = GLIDE_TOP + 20, hi = GLIDE_FLOOR - 20 - GLIDE_GAP;
    return (int16_t)(lo + (int)(dw_rand(&g->rng) % (uint32_t)(hi - lo + 1)));
}

void dw_glide_restart(dw_glide *g, uint32_t seed)
{
    memset(g, 0, sizeof *g);
    g->rng = seed ? seed : 1;
    g->y = 170 * 16;
    for (int i = 0; i < GLIDE_COLS; i++) {
        g->col_x[i] = (int16_t)(380 + i * GLIDE_SPACING);
        g->gap_y[i] = glide_gap(g);
    }
}

void dw_glide_flap(dw_glide *g)
{
    if (g->over) {
        return;
    }
    g->started = 1;
    g->paused = 0;
    g->vy = GLIDE_FLAP;
}

static int circle_rect(int cx, int cy, int r, int x0, int y0, int x1, int y1)
{
    int nx = cx < x0 ? x0 : cx > x1 ? x1 : cx;
    int ny = cy < y0 ? y0 : cy > y1 ? y1 : cy;
    int dx = cx - nx, dy = cy - ny;
    return dx * dx + dy * dy < r * r;
}

int dw_glide_hits(const dw_glide *g)
{
    int y = (int)(g->y / 16);
    for (int i = 0; i < GLIDE_COLS; i++) {
        int x0 = g->col_x[i], x1 = x0 + GLIDE_COL_W - 1;
        int top = g->gap_y[i], bot = top + GLIDE_GAP;
        if (circle_rect(GLIDE_BIRD_X, y, GLIDE_R, x0, 0, x1, top) ||
            circle_rect(GLIDE_BIRD_X, y, GLIDE_R, x0, bot, x1, 400)) {
            return 1;
        }
    }
    return 0;
}

int dw_glide_step(dw_glide *g)
{
    if (g->over || g->paused || !g->started) {
        return 0;
    }
    g->steps++;
    g->vy += GLIDE_GRAVITY;
    if (g->vy > GLIDE_MAX_FALL) g->vy = GLIDE_MAX_FALL;
    g->y += g->vy;
    /* 2.2: the floor bounces the bird back up and the sky stops it: only columns end a run */
    if (g->y / 16 + GLIDE_R >= GLIDE_FLOOR) {
        g->y = (GLIDE_FLOOR - GLIDE_R - 1) * 16;
        g->vy = GLIDE_FLAP;
    } else if (g->y / 16 - GLIDE_R <= GLIDE_TOP) {
        g->y = (GLIDE_TOP + GLIDE_R + 1) * 16;
        g->vy = 0;
    }
    int far = 0;
    for (int i = 0; i < GLIDE_COLS; i++) {
        if (g->col_x[i] > g->col_x[far]) far = i;
    }
    for (int i = 0; i < GLIDE_COLS; i++) {
        g->col_x[i] = (int16_t)(g->col_x[i] - GLIDE_SPEED);
        if (!g->passed[i] && g->col_x[i] + GLIDE_COL_W < GLIDE_BIRD_X - GLIDE_R) {
            g->passed[i] = 1;
            g->score++;
        }
    }
    for (int i = 0; i < GLIDE_COLS; i++) {
        if (g->col_x[i] + GLIDE_COL_W < 0) {
            g->col_x[i] = (int16_t)(g->col_x[far] + GLIDE_SPACING);
            g->gap_y[i] = glide_gap(g);
            g->passed[i] = 0;
        }
    }
    if (dw_glide_hits(g)) {
        g->over = 1;
    }
    return 1;
}

/* ===================== Noughts and crosses ===================== */
static const uint8_t xo_lines[8][3] = {{0, 1, 2}, {3, 4, 5}, {6, 7, 8}, {0, 3, 6},
                                       {1, 4, 7}, {2, 5, 8}, {0, 4, 8}, {2, 4, 6}};

int dw_xo_state(const uint8_t cell[9])
{
    for (int i = 0; i < 8; i++) {
        uint8_t a = cell[xo_lines[i][0]];
        if (a && a == cell[xo_lines[i][1]] && a == cell[xo_lines[i][2]]) {
            return a == XO_X ? XO_WIN_X : XO_WIN_O;
        }
    }
    for (int i = 0; i < 9; i++) {
        if (!cell[i]) return XO_PLAYING;
    }
    return XO_DRAW;
}

void dw_xo_restart(dw_xo *g, uint32_t seed)
{
    memset(g->cell, 0, sizeof g->cell);
    g->state = XO_PLAYING;
    g->last_o = 9;
    g->rng = seed ? seed : 1;
}

static int xo_completes(const uint8_t cell[9], uint8_t who)
{
    for (int i = 0; i < 8; i++) {
        int n = 0, gap = -1;
        for (int k = 0; k < 3; k++) {
            uint8_t c = cell[xo_lines[i][k]];
            if (c == who) n++;
            else if (!c) gap = xo_lines[i][k];
        }
        if (n == 2 && gap >= 0) return gap;
    }
    return -1;
}

uint8_t dw_xo_ai(dw_xo *g)
{
    int m = xo_completes(g->cell, XO_O);          /* win */
    if (m < 0) m = xo_completes(g->cell, XO_X);   /* block */
    /* one time in four the watch plays casually, so a child can win */
    if (m < 0 && !g->cell[4] && dw_rand(&g->rng) % 4) m = 4;
    if (m < 0) {
        uint8_t open_[9], n = 0;
        for (uint8_t i = 0; i < 9; i++) {
            if (!g->cell[i]) open_[n++] = i;
        }
        if (!n) return 9;
        m = open_[dw_rand(&g->rng) % n];
    }
    return (uint8_t)m;
}

int dw_xo_play(dw_xo *g, uint8_t cell)
{
    if (g->state != XO_PLAYING || cell > 8 || g->cell[cell]) {
        return 0;
    }
    g->cell[cell] = XO_X;
    g->state = (uint8_t)dw_xo_state(g->cell);
    if (g->state == XO_PLAYING) {
        uint8_t o = dw_xo_ai(g);
        if (o < 9) {
            g->cell[o] = XO_O;
            g->last_o = o;
        }
        g->state = (uint8_t)dw_xo_state(g->cell);
    }
    if (g->state == XO_WIN_X) g->wins++;
    else if (g->state == XO_WIN_O) g->losses++;
    else if (g->state == XO_DRAW) g->draws++;
    return 1;
}
