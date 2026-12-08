#include "tetris.h"
#include "OLED.h"
#include "OLED_fonts.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// Set to 1 if your buzzer has an internal oscillator (beeps constantly on 3.3V)
// Set to 0 if it is a passive piezo buzzer (plays musical pitches)
#define IS_ACTIVE_BUZZER 0

// Musical Note Frequencies (Hz)
#define NOTE_REST 0
#define NOTE_A4   440
#define NOTE_B4   494
#define NOTE_C5   523
#define NOTE_D5   587
#define NOTE_E5   659
#define NOTE_F5   698
#define NOTE_G5   784
#define NOTE_A5   880

typedef struct {
    uint16_t freq;
    uint16_t dur_ms;
} Note_t;

// Classic Tetris Theme (Korobeiniki) - Main Loop
static const Note_t TETRIS_THEME[] = {
    {NOTE_E5, 320}, {NOTE_B4, 160}, {NOTE_C5, 160}, {NOTE_D5, 320}, {NOTE_C5, 160}, {NOTE_B4, 160},
    {NOTE_A4, 320}, {NOTE_A4, 160}, {NOTE_C5, 160}, {NOTE_E5, 320}, {NOTE_D5, 160}, {NOTE_C5, 160},
    {NOTE_B4, 480}, {NOTE_C5, 160}, {NOTE_D5, 320}, {NOTE_E5, 320},
    {NOTE_C5, 320}, {NOTE_A4, 320}, {NOTE_A4, 320}, {NOTE_REST, 160},

    {NOTE_D5, 480}, {NOTE_F5, 160}, {NOTE_A5, 320}, {NOTE_G5, 160}, {NOTE_F5, 160},
    {NOTE_E5, 480}, {NOTE_C5, 160}, {NOTE_E5, 320}, {NOTE_D5, 160}, {NOTE_C5, 160},
    {NOTE_B4, 320}, {NOTE_B4, 160}, {NOTE_C5, 160}, {NOTE_D5, 320}, {NOTE_E5, 320},
    {NOTE_C5, 320}, {NOTE_A4, 320}, {NOTE_A4, 320}, {NOTE_REST, 320}
};

#define THEME_LEN (sizeof(TETRIS_THEME) / sizeof(TETRIS_THEME[0]))

// Hardware handles
static ADC_HandleTypeDef *p_hadc;
static TIM_HandleTypeDef *p_htim_grav;
static TIM_HandleTypeDef *p_htim_pwm;

// Game state
static uint8_t board[BOARD_H][BOARD_W];
static int8_t cur_type, next_type;
static int8_t cur_rot;
static int8_t cur_x, cur_y;
static uint32_t score = 0;
static uint8_t level = 1;
static uint8_t lines_total = 0;

static volatile bool flag_gravity = false;
static volatile bool flag_rotate  = false;
static volatile bool flag_drop    = false;
static volatile bool paused       = false;
static bool game_over             = false;

// Buzzer sequencer state
static uint8_t  melody_idx       = 0;
static uint32_t melody_next_tick = 0;
static uint32_t sfx_end_tick     = 0;

// 7 Tetrominoes x 4 Rotations (4x4 bitmasks, MSB = top-left)
static const uint16_t SHAPES[7][4] = {
    {0x0F00, 0x2222, 0x00F0, 0x4444}, // I
    {0x8E00, 0x6440, 0x0E20, 0x44C0}, // J
    {0x2E00, 0x4460, 0x0E80, 0xC440}, // L
    {0x6600, 0x6600, 0x6600, 0x6600}, // O
    {0x6C00, 0x4620, 0x06C0, 0x8C40}, // S
    {0x4E00, 0x4640, 0x0E40, 0x4C40}, // T
    {0xC600, 0x2640, 0x0C60, 0x4C80}  // Z
};

// --- Clean PWM / Active Buzzer Driver ---
static void Buzzer_SetFreq(uint16_t freq_hz) {
    if (freq_hz == 0) {
        __HAL_TIM_SET_COMPARE(p_htim_pwm, TIM_CHANNEL_1, 0);
        return;
    }

#if IS_ACTIVE_BUZZER
    // Active buzzer: 100% duty cycle DC HIGH for clean beep
    uint32_t arr = __HAL_TIM_GET_AUTORELOAD(p_htim_pwm);
    if (arr == 0) arr = 1000;
    __HAL_TIM_SET_AUTORELOAD(p_htim_pwm, arr);
    __HAL_TIM_SET_COMPARE(p_htim_pwm, TIM_CHANNEL_1, arr + 1);
#else
    // Passive buzzer: exact square wave + counter reset to prevent glitches
    uint32_t arr = (1000000UL / freq_hz) - 1;
    __HAL_TIM_SET_AUTORELOAD(p_htim_pwm, arr);
    __HAL_TIM_SET_COMPARE(p_htim_pwm, TIM_CHANNEL_1, arr / 2);
    __HAL_TIM_SET_COUNTER(p_htim_pwm, 0);
#endif
}

static void Buzzer_PlaySFX(uint16_t freq_hz, uint16_t duration_ms) {
    Buzzer_SetFreq(freq_hz);
    sfx_end_tick = HAL_GetTick() + duration_ms;
}

static void Buzzer_Update(void) {
    uint32_t now = HAL_GetTick();

    // 1. Prioritize active sound effects (rotate, drop, line clear, game over)
    if (sfx_end_tick != 0) {
        if (now >= sfx_end_tick) {
            sfx_end_tick = 0;
            Buzzer_SetFreq(0);
        }
        return;
    }

    // 2. Mute music while paused or game over
    if (paused || game_over) {
        Buzzer_SetFreq(0);
        return;
    }

    // 3. Step through the Tetris theme song
    if (now >= melody_next_tick) {
        Note_t note = TETRIS_THEME[melody_idx];

        if (note.freq == NOTE_REST) {
            Buzzer_SetFreq(0);
        } else {
            Buzzer_SetFreq(note.freq);
        }

        melody_next_tick = now + note.dur_ms;
        melody_idx = (melody_idx + 1) % THEME_LEN;
    } else if (melody_next_tick - now <= 25) {
        // Short staccato gap between notes
        Buzzer_SetFreq(0);
    }
}

// --- Portrait Drawing Helper (Maps 64x128 Portrait onto 128x64 OLED) ---
static void Draw_PortraitRect(uint8_t px, uint8_t py, uint8_t pw, uint8_t ph, OLED_Color color) {
    if (px + pw > 64 || py + ph > 128) return;
    uint8_t lx = py;
    uint8_t ly = 64 - (px + pw);
    for (uint8_t x = lx; x < lx + ph; x++) {
        for (uint8_t y = ly; y < ly + pw; y++) {
            OLED_DrawPixel(x, y, color);
        }
    }
}

// --- Collision & Piece Logic ---
static bool Check_Collision(int8_t nx, int8_t ny, int8_t nrot) {
    uint16_t mask = SHAPES[cur_type][nrot];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (mask & (0x8000 >> (r * 4 + c))) {
                int8_t bx = nx + c;
                int8_t by = ny + r;
                if (bx < 0 || bx >= BOARD_W || by >= BOARD_H) return true;
                if (by >= 0 && board[by][bx]) return true;
            }
        }
    }
    return false;
}

static void Spawn_Piece(void) {
    cur_type = next_type;
    next_type = rand() % 7;
    cur_rot = 0;
    cur_x = 3;
    cur_y = 0;

    if (Check_Collision(cur_x, cur_y, cur_rot)) {
        game_over = true;
        Buzzer_PlaySFX(150, 600);
    }
}

static void Lock_Piece(void) {
    uint16_t mask = SHAPES[cur_type][cur_rot];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (mask & (0x8000 >> (r * 4 + c))) {
                int8_t bx = cur_x + c;
                int8_t by = cur_y + r;
                if (by >= 0 && by < BOARD_H && bx >= 0 && bx < BOARD_W) {
                    board[by][bx] = 1;
                }
            }
        }
    }
}

static void Clear_Lines(void) {
    uint8_t cleared = 0;
    for (int r = BOARD_H - 1; r >= 0; r--) {
        bool full = true;
        for (int c = 0; c < BOARD_W; c++) {
            if (!board[r][c]) {
                full = false;
                break;
            }
        }
        if (full) {
            cleared++;
            for (int rr = r; rr > 0; rr--) {
                memcpy(board[rr], board[rr - 1], BOARD_W);
            }
            memset(board[0], 0, BOARD_W);
            r++;
        }
    }

    if (cleared > 0) {
        const uint16_t pts[5] = {0, 100, 300, 500, 800};
        score += pts[cleared] * level;
        lines_total += cleared;
        level = 1 + (lines_total / 5);

        uint32_t new_arr = (5000 > (level - 1) * 450) ? (5000 - (level - 1) * 450) : 1000;
        __HAL_TIM_SET_AUTORELOAD(p_htim_grav, new_arr);
        Buzzer_PlaySFX(NOTE_A5, 140);
    } else {
        Buzzer_PlaySFX(220, 30);
    }
}

static void Reset_Game(void) {
    memset(board, 0, sizeof(board));
    score = 0;
    level = 1;
    lines_total = 0;
    game_over = false;
    paused = false;
    melody_idx = 0;
    melody_next_tick = HAL_GetTick();
    __HAL_TIM_SET_AUTORELOAD(p_htim_grav, 4999);
    srand(HAL_GetTick());
    next_type = rand() % 7;
    Spawn_Piece();
}

// --- Rendering ---
static void Tetris_Render(void) {
    OLED_Fill(BLACK);

    if (game_over) {
        OLED_SetCursor(25, 18);
        OLED_WriteString("GAME OVER", Font_7x10, WHITE);
        char buf[20];
        snprintf(buf, sizeof(buf), "SCORE: %lu", score);
        OLED_SetCursor(25, 36);
        OLED_WriteString(buf, Font_7x10, WHITE);
        OLED_UpdateScreen();
        return;
    }

    if (paused) {
        OLED_SetCursor(38, 26);
        OLED_WriteString("PAUSED", Font_7x10, WHITE);
        OLED_UpdateScreen();
        return;
    }

    // Playfield border (62x122 frame)
    const uint8_t ox = 2;
    const uint8_t oy = 6;
    Draw_PortraitRect(ox - 1, oy - 1, 62, 1, WHITE);
    Draw_PortraitRect(ox - 1, oy + 120, 62, 1, WHITE);
    Draw_PortraitRect(ox - 1, oy, 1, 120, WHITE);
    Draw_PortraitRect(ox + 60, oy, 1, 120, WHITE);

    // Draw locked blocks
    for (int r = 0; r < BOARD_H; r++) {
        for (int c = 0; c < BOARD_W; c++) {
            if (board[r][c]) {
                Draw_PortraitRect(ox + c * 6, oy + r * 6, 5, 5, WHITE);
            }
        }
    }

    // Draw active piece
    uint16_t mask = SHAPES[cur_type][cur_rot];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (mask & (0x8000 >> (r * 4 + c))) {
                int8_t bx = cur_x + c;
                int8_t by = cur_y + r;
                if (by >= 0) {
                    Draw_PortraitRect(ox + bx * 6, oy + by * 6, 5, 5, WHITE);
                }
            }
        }
    }

    // Score progress bar at top
    uint8_t bar_w = (score / 50) % 60;
    if (bar_w > 0) Draw_PortraitRect(2, 1, bar_w, 3, WHITE);

    OLED_UpdateScreen();
}

// --- Public Functions ---
void Tetris_Init(ADC_HandleTypeDef *hadc, TIM_HandleTypeDef *htim_grav, TIM_HandleTypeDef *htim_pwm) {
    p_hadc = hadc;
    p_htim_grav = htim_grav;
    p_htim_pwm = htim_pwm;

    OLED_Init();
    HAL_ADC_Start(p_hadc);
    HAL_TIM_Base_Start_IT(p_htim_grav);
    HAL_TIM_PWM_Start(p_htim_pwm, TIM_CHANNEL_1);

    Reset_Game();
}

void Tetris_GravityTick(void) {
    if (!paused && !game_over) {
        flag_gravity = true;
    }
}

void Tetris_ButtonCallback(uint16_t GPIO_Pin) {
    static uint32_t last_btn_tick = 0;
    if (HAL_GetTick() - last_btn_tick < 160) return;
    last_btn_tick = HAL_GetTick();

    if (game_over) {
        Reset_Game();
        return;
    }

    if (GPIO_Pin == GPIO_PIN_2) {        // PE2: Rotate
        flag_rotate = true;
    } else if (GPIO_Pin == GPIO_PIN_4) { // PE4: Hard Drop
        flag_drop = true;
    } else if (GPIO_Pin == GPIO_PIN_5) { // PE5: Pause
        paused = !paused;
    }
}

void Tetris_Loop(void) {
    static uint32_t last_joy_tick = 0;
    static uint32_t last_render_tick = 0;
    static uint32_t last_btn_poll = 0;

    Buzzer_Update();

    // Direct polling for PE2 (Rotate), PE4 (Drop), PE5 (Pause)
    // Also lets Nucleo blue USER button (PC13) rotate/restart for quick testing
    if (HAL_GetTick() - last_btn_poll >= 170) {
        if (HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_2) == GPIO_PIN_RESET ||
            HAL_GPIO_ReadPin(GPIOC, GPIO_PIN_13) == GPIO_PIN_SET) {
            if (game_over) Reset_Game();
            else flag_rotate = true;
            last_btn_poll = HAL_GetTick();
        } else if (HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_4) == GPIO_PIN_RESET) {
            if (game_over) Reset_Game();
            else flag_drop = true;
            last_btn_poll = HAL_GetTick();
        } else if (HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_5) == GPIO_PIN_RESET) {
            if (game_over) Reset_Game();
            else paused = !paused;
            last_btn_poll = HAL_GetTick();
        }
    }

    if (paused || game_over) {
        if (HAL_GetTick() - last_render_tick > 100) {
            Tetris_Render();
            last_render_tick = HAL_GetTick();
        }
        return;
    }

    // 1. Trigger single-shot ADC1 conversion & read Joystick X-Axis on PA3
    if (HAL_GetTick() - last_joy_tick >= 110) {
        HAL_ADC_Start(p_hadc);
        if (HAL_ADC_PollForConversion(p_hadc, 5) == HAL_OK) {
            uint32_t adc_val = HAL_ADC_GetValue(p_hadc);
            if (adc_val < 1100) {
                if (!Check_Collision(cur_x - 1, cur_y, cur_rot)) {
                    cur_x--;
                }
            } else if (adc_val > 3000) {
                if (!Check_Collision(cur_x + 1, cur_y, cur_rot)) {
                    cur_x++;
                }
            }
        }
        last_joy_tick = HAL_GetTick();
    }

    // 2. Process Rotate
    if (flag_rotate) {
        flag_rotate = false;
        int8_t next_rot = (cur_rot + 1) & 0x03;
        if (!Check_Collision(cur_x, cur_y, next_rot)) {
            cur_rot = next_rot;
            Buzzer_PlaySFX(NOTE_D5, 30);
        }
    }

    // 3. Process Hard Drop
    if (flag_drop) {
        flag_drop = false;
        while (!Check_Collision(cur_x, cur_y + 1, cur_rot)) {
            cur_y++;
            score += 2;
        }
        Lock_Piece();
        Clear_Lines();
        Spawn_Piece();
    }

    // 4. Process TIM2 Gravity Tick
    if (flag_gravity) {
        flag_gravity = false;
        if (!Check_Collision(cur_x, cur_y + 1, cur_rot)) {
            cur_y++;
        } else {
            Lock_Piece();
            Clear_Lines();
            Spawn_Piece();
        }
    }

    // 5. Refresh OLED
    if (HAL_GetTick() - last_render_tick >= 40) {
        Tetris_Render();
        last_render_tick = HAL_GetTick();
    }
}