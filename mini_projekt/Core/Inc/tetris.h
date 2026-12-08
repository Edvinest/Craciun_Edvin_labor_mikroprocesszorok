#ifndef INC_TETRIS_H_
#define INC_TETRIS_H_

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

// Board dimensions (10 columns x 20 rows)
#define BOARD_W 10
#define BOARD_H 20

// Public API called from main.c and interrupts
void Tetris_Init(ADC_HandleTypeDef *hadc, TIM_HandleTypeDef *htim_grav, TIM_HandleTypeDef *htim_pwm);
void Tetris_Loop(void);
void Tetris_GravityTick(void);
void Tetris_ButtonCallback(uint16_t GPIO_Pin);

#endif /* INC_TETRIS_H_ */