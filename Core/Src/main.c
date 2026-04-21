/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "i2c_lcd.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define LCD_ADDR        0x4E
#define MAX_BOMBS       4
#define MAX_ACTIONS     16
#define DEBOUNCE_MS     50
#define MAX_BLINK       10
#define CHAR_CARRY    '^'
#define CHAR_PLAYER   'A'
#define CHAR_BOMB_ON  'O'
#define CHAR_BOMB_OFF '.'
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

typedef enum {
    ACT_LEFT,
    ACT_RIGHT
} action_t;

typedef enum {
    INIT,
    SPAWN,
    BLINK,
    GET_BOMB,
    LEVEL_UP,
    EXPLOSION,
    SHOW_SCORE
} STATE;

typedef struct {
    int score;
    int level;
    int position;     // 0..15
} player_t;

typedef struct {
    int blink;         // 0..5
    int position;      // 0..15
} bomb_t;

typedef struct {
    bomb_t buf[MAX_BOMBS];
    int head, tail, count;
} bomb_fifo_t;

typedef struct {
    action_t buf[MAX_ACTIONS];
    int head, tail, count;
} action_fifo_t;

typedef struct {
    uint8_t list_empty;
    uint8_t carry_pressed;
    uint8_t level_up;
    uint8_t blink_enough;
    uint8_t same_position;
} controller_t;


/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
I2C_HandleTypeDef hi2c1;

TIM_HandleTypeDef htim2;

/* USER CODE BEGIN PV */
volatile uint32_t tick_ms = 0;

/* debounce */
volatile uint32_t t_left, t_right, t_carry;
volatile uint8_t left_pressed, right_pressed, carry_pressed;

player_t person;
bomb_fifo_t bombs;
action_fifo_t actions;
controller_t ctrl;

STATE SYSTEM_STATE = INIT;

uint32_t last_blink_tick = 0;
uint32_t BLINK_TIME[5] = {600, 450, 300, 200, 120};

I2C_LCD_HandleTypeDef lcd;

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_TIM2_Init(void);
static void MX_I2C1_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
void bomb_fifo_init(bomb_fifo_t *f)
{
    f->head = f->tail = f->count = 0;
}

uint8_t bomb_fifo_empty(bomb_fifo_t *f)
{
    return (f->count == 0);
}

uint8_t bomb_fifo_full(bomb_fifo_t *f)
{
    return (f->count >= MAX_BOMBS);
}

void bomb_fifo_push(bomb_fifo_t *f, bomb_t b)
{
    if (bomb_fifo_full(f)) return;
    f->buf[f->tail] = b;
    f->tail = (f->tail + 1) % MAX_BOMBS;
    f->count++;
}

bomb_t bomb_fifo_pop(bomb_fifo_t *f)
{
    bomb_t b = {0};
    if (bomb_fifo_empty(f)) return b;
    b = f->buf[f->head];
    f->head = (f->head + 1) % MAX_BOMBS;
    f->count--;
    return b;
}

bomb_t* bomb_fifo_peek(bomb_fifo_t *f)
{
    if (bomb_fifo_empty(f)) return NULL;
    return &f->buf[f->head];
}

/* -------- action fifo -------- */

void action_fifo_init(action_fifo_t *f)
{
    f->head = f->tail = f->count = 0;
}

void action_fifo_push(action_fifo_t *f, action_t a)
{
    if (f->count >= MAX_ACTIONS) return;
    f->buf[f->tail] = a;
    f->tail = (f->tail + 1) % MAX_ACTIONS;
    f->count++;
}

uint8_t action_fifo_empty(action_fifo_t *f)
{
    return (f->count == 0);
}

action_t action_fifo_pop(action_fifo_t *f)
{
    action_t a = ACT_LEFT;
    if (action_fifo_empty(f)) return a;
    a = f->buf[f->head];
    f->head = (f->head + 1) % MAX_ACTIONS;
    f->count--;
    return a;
}

/* ================= DRIVER ================= */

void buzzer_on(void)  { HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, GPIO_PIN_SET); }
void buzzer_off(void) { HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, GPIO_PIN_RESET); }

/* ================= INTERRUPT ================= */

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM2)
        tick_ms++;
}

void EXTI15_10_IRQHandler(void)
{
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_12);   
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_13);   
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_15);   
}
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    uint32_t now = tick_ms;

    if (GPIO_Pin == GPIO_PIN_12 && now - t_left > DEBOUNCE_MS)
    {
        t_left = now;
        left_pressed = 1;
    }
    else if (GPIO_Pin == GPIO_PIN_13 && now - t_right > DEBOUNCE_MS)
    {
        t_right = now;
        right_pressed = 1;
    }
    else if (GPIO_Pin == GPIO_PIN_15 && now - t_carry > DEBOUNCE_MS)
    {
        t_carry = now;
        carry_pressed = 1;
    }
 }

/* ================= GAME ================= */

void draw_screen(uint8_t show_bomb, uint8_t carry)
{
    char lcd_buf[2][17];

    /* Clear buffer */
    for (int r = 0; r < 2; r++)
    {
        memset(lcd_buf[r], ' ', 16);
        lcd_buf[r][16] = 0;
    }

    /* ===== Draw bomb ===== */
    bomb_t *b = bomb_fifo_peek(&bombs);
    if (b && show_bomb)
    {
        char bomb_char = (b->blink % 2) ? CHAR_BOMB_ON : CHAR_BOMB_OFF;
        lcd_buf[0][b->position] = bomb_char;   // bomb always on row 0
    }

    /* ===== Draw player ===== */
    uint8_t player_row = 1;                   // player default at row 1
    if(carry)
    {
    	lcd_buf[player_row][person.position] = CHAR_CARRY;
    	HAL_Delay(30);
    }
    else
    	lcd_buf[player_row][person.position] = CHAR_PLAYER;

    /* ===== Flush to LCD ===== */
    lcd_gotoxy(&lcd, 0, 0);
    lcd_puts(&lcd, lcd_buf[0]);

    lcd_gotoxy(&lcd, 0, 1);
    lcd_puts(&lcd, lcd_buf[1]);
}

void exec_action(void)
{
    if (!action_fifo_empty(&actions))
    {
        action_t a = action_fifo_pop(&actions);

        if (a == ACT_LEFT)
        {
        	if(person.position > 0)
        		person.position--;
        	else
        		person.position = 15;
        }
        else if (a == ACT_RIGHT)
        {
        	if(person.position < 15)
				person.position++;
			else
				person.position = 0;
        }
    }
}



void get_input(void)
{
    ctrl.list_empty = bomb_fifo_empty(&bombs);
    ctrl.carry_pressed = carry_pressed;
    ctrl.level_up = (person.score > 0 && person.score % 5 == 0);
    ctrl.blink_enough = 0;
    ctrl.same_position = 0;

    bomb_t *b = bomb_fifo_peek(&bombs);
    if (b)
    {
        if (b->blink >= MAX_BLINK) ctrl.blink_enough = 1;
        if (b->position == person.position) ctrl.same_position = 1;
    }

    if (left_pressed)
    {
        left_pressed = 0;
        action_fifo_push(&actions, ACT_LEFT);
    }

    if (right_pressed)
    {
        right_pressed = 0;
        action_fifo_push(&actions, ACT_RIGHT);
    }

}

void state_change(void)
{
    switch (SYSTEM_STATE)
    {
        case INIT:        SYSTEM_STATE = SPAWN; break;

        case SPAWN:       SYSTEM_STATE = BLINK; break;

        case BLINK:
            if (ctrl.same_position && ctrl.carry_pressed)
                SYSTEM_STATE = GET_BOMB;
            else if (ctrl.blink_enough)
                SYSTEM_STATE = EXPLOSION;
            break;

        case GET_BOMB:
            if (ctrl.level_up) SYSTEM_STATE = LEVEL_UP;
            else SYSTEM_STATE = SPAWN;
            break;

        case LEVEL_UP:    SYSTEM_STATE = SPAWN; break;
        case EXPLOSION:   SYSTEM_STATE = SHOW_SCORE; break;
        case SHOW_SCORE:  SYSTEM_STATE = INIT; break;
    }
    carry_pressed = 0;
}

/* ================= STATE ACTION ================= */

void state_init(void)
{
    person.score = 0;
    person.position = 7;
    person.level = 0;
    bomb_fifo_init(&bombs);
    action_fifo_init(&actions);
    lcd_clear(&lcd);
    left_pressed = right_pressed = carry_pressed = 0;
}

void state_spawn(void)
{
    if (bomb_fifo_full(&bombs)) return;

    bomb_t b;
    b.blink = 0;
    do {
        b.position = rand() % 16;
    } while (!bomb_fifo_empty(&bombs) &&
             bomb_fifo_peek(&bombs)->position == b.position);

    bomb_fifo_push(&bombs, b);
}

void state_blink(void)
{
    if (tick_ms - last_blink_tick >= BLINK_TIME[person.level])
    {
        last_blink_tick = tick_ms;

        bomb_t *b = bomb_fifo_peek(&bombs);
        if (b) b->blink++;
    }

    exec_action();        // xử lý di chuyển
    draw_screen(1, carry_pressed);       // vẽ MỖI vòng loop
}



void state_get_bomb(void)
{
    bomb_fifo_pop(&bombs);
    person.score++;
    carry_pressed = 0;          // ← chỉ clear ở đây là đủ và an toàn nhất
}


void state_level_up(void)
{
    if (person.level < 4) person.level++;
}

void state_explosion(void)
{
    buzzer_on();
    HAL_Delay(2000);
    buzzer_off();
}

void state_show_score(void)
{
    char buf[17];
    lcd_clear(&lcd);
    sprintf(buf, "SCORE: %d", person.score);
    lcd_gotoxy(&lcd, 0, 0);
    lcd_puts(&lcd, buf);
    HAL_Delay(1000);
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  HAL_NVIC_SetPriority(TIM2_IRQn, 1, 0);
  HAL_NVIC_EnableIRQ(TIM2_IRQn);
  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_TIM2_Init();
  MX_I2C1_Init();
  /* USER CODE BEGIN 2 */
  HAL_TIM_Base_Start_IT(&htim2);


  lcd.hi2c = &hi2c1;
  lcd.address = LCD_ADDR;
  lcd_init(&lcd);
  SYSTEM_STATE = INIT;

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
	if(left_pressed || right_pressed || carry_pressed)
	{
		buzzer_on();
		HAL_Delay(75);   // ngắn thôi
		buzzer_off();
	}
	get_input();
	state_change();

	switch (SYSTEM_STATE)
	{
		case INIT:        state_init(); break;
		case SPAWN:       state_spawn(); break;
		case BLINK:       state_blink(); break;
		case GET_BOMB:    state_get_bomb(); break;
		case LEVEL_UP:    state_level_up(); break;
		case EXPLOSION:   state_explosion(); break;
		case SHOW_SCORE:  state_show_score(); break;
	}

    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL9;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.ClockSpeed = 100000;
  hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief TIM2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM2_Init(void)
{

  /* USER CODE BEGIN TIM2_Init 0 */

  /* USER CODE END TIM2_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};

  /* USER CODE BEGIN TIM2_Init 1 */

  /* USER CODE END TIM2_Init 1 */
  htim2.Instance = TIM2;
  htim2.Init.Prescaler = 71;
  htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim2.Init.Period = 999;
  htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  if (HAL_TIM_Base_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim2, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim2, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM2_Init 2 */

  /* USER CODE END TIM2_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, GPIO_PIN_RESET);

  /*Configure GPIO pin : PC13 */
  GPIO_InitStruct.Pin = GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_MEDIUM;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pins : PA0 PA1 PA3 */
  GPIO_InitStruct.Pin = GPIO_PIN_0|GPIO_PIN_1|GPIO_PIN_3;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pins : PB12 PB13 PB15 */
  GPIO_InitStruct.Pin = GPIO_PIN_12|GPIO_PIN_13|GPIO_PIN_15;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_PULLDOWN;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */
  HAL_NVIC_SetPriority(EXTI15_10_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);
  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
