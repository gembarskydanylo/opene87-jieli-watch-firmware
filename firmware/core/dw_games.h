/* Mini-games: Orbit (falling blocks, Codex TEST-002.2 rules), Snake, 2048.
 * Pure logic, fixed-size state, no allocation. */
#ifndef DW_GAMES_H
#define DW_GAMES_H
#include <stdint.h>

uint32_t dw_rand(uint32_t *seed); /* LCG, same constants as Codex */

/* ---------------- Orbit ---------------- */
#define ORBIT_W 8
#define ORBIT_H 13
enum dw_orbit_action { ORBIT_LEFT, ORBIT_RIGHT, ORBIT_TURN, ORBIT_STEP, ORBIT_DROP, ORBIT_PAUSE, ORBIT_RESET };

typedef struct {
    uint8_t cells[ORBIT_H][ORBIT_W];
    uint8_t color, next_color, over, paused;
    uint16_t shape;
    int8_t x, y;
    uint16_t lines;
    uint32_t score, rng;
} dw_orbit;

extern const uint16_t dw_orbit_masks[7];
void dw_orbit_restart(dw_orbit *g, uint32_t seed);
int dw_orbit_fits(const dw_orbit *g, int x, int y, unsigned mask);
void dw_orbit_play(dw_orbit *g, enum dw_orbit_action a);
unsigned dw_orbit_period_ms(const dw_orbit *g);
int dw_orbit_ghost_y(const dw_orbit *g);

/* ---------------- Snake ---------------- */
#define SNAKE_N 12
#define SNAKE_MAX (SNAKE_N * SNAKE_N)
enum { DIR_UP, DIR_RIGHT, DIR_DOWN, DIR_LEFT };

typedef struct {
    uint8_t body[SNAKE_MAX]; /* ring buffer of cell indexes y*N+x, head at (tail+len-1) */
    uint8_t occupied[SNAKE_MAX / 8];
    uint16_t tail, len;
    uint8_t dir, pending_dir, food, over, won, paused;
    uint32_t score, rng;
} dw_snake;

void dw_snake_restart(dw_snake *g, uint32_t seed);
void dw_snake_turn(dw_snake *g, uint8_t dir);       /* absolute direction, reverse ignored */
void dw_snake_turn_relative(dw_snake *g, int right); /* buttons: 1 = clockwise */
int dw_snake_step(dw_snake *g);                      /* 1 when the board changed */
int dw_snake_at(const dw_snake *g, uint8_t cell);
uint8_t dw_snake_head(const dw_snake *g);
unsigned dw_snake_period_ms(const dw_snake *g);

/* ---------------- 2048 ---------------- */
typedef struct {
    uint8_t t[4][4]; /* log2 of tile value, 0 = empty */
    uint8_t over, won, best;
    uint32_t score, rng;
} dw_2048;

void dw_2048_restart(dw_2048 *g, uint32_t seed);
/* dir: DIR_*; returns 1 if anything moved (a tile is then added). */
int dw_2048_move(dw_2048 *g, uint8_t dir);
int dw_2048_can_move(const dw_2048 *g);

/* ---------------- Glide (tap to flap between columns; OpenE87 original) ----------------
 * Positions in 1/16 px on the 360x360 screen, one step = GLIDE_STEP_MS. */
#define GLIDE_STEP_MS 20
#define GLIDE_COLS 3
#define GLIDE_BIRD_X 110
#define GLIDE_R 12        /* bird radius, px */
#define GLIDE_COL_W 50    /* column width, px */
#define GLIDE_GAP 150     /* opening height, px (2.2: was 118) */
#define GLIDE_SPACING 170 /* distance between columns, px */
#define GLIDE_TOP 24
#define GLIDE_FLOOR 336

typedef struct {
    int32_t y, vy;                 /* bird centre and speed, 1/16 px */
    int16_t col_x[GLIDE_COLS];     /* left edge, px */
    int16_t gap_y[GLIDE_COLS];     /* top of the opening, px */
    uint8_t passed[GLIDE_COLS];
    uint8_t over, started, paused;
    uint32_t score, rng, steps;
} dw_glide;

void dw_glide_restart(dw_glide *g, uint32_t seed);
void dw_glide_flap(dw_glide *g);   /* starts the run on the first flap */
int dw_glide_step(dw_glide *g);    /* 1 when anything moved */
int dw_glide_hits(const dw_glide *g);

/* ---------------- Noughts and crosses (player X vs watch O) ---------------- */
enum { XO_EMPTY, XO_X, XO_O };
enum { XO_PLAYING, XO_WIN_X, XO_WIN_O, XO_DRAW };

typedef struct {
    uint8_t cell[9];
    uint8_t state, last_o;          /* last_o: cell the watch played, 9 = none */
    uint8_t wins, losses, draws;
    uint32_t rng;
} dw_xo;

void dw_xo_restart(dw_xo *g, uint32_t seed); /* keeps the tally */
int dw_xo_state(const uint8_t cell[9]);
/* Player X takes `cell`, then the watch answers. Returns 0 if the move was not legal. */
int dw_xo_play(dw_xo *g, uint8_t cell);
uint8_t dw_xo_ai(dw_xo *g);                  /* the watch's choice for O, 9 if full */

#endif
