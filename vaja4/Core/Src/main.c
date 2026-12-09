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
#include "main.h"
#include "usb_device.h"

/* USER CODE BEGIN Includes */
#include "usbd_cdc_if.h"
#include <stdio.h>
#include <string.h>
/* USER CODE END Includes */

/* USER CODE BEGIN PTD */
typedef struct
{
  uint32_t n;
  uint32_t t_ms;
  int32_t  x_mg;
} Sample;
/* USER CODE END PTD */

/* USER CODE BEGIN PD */
#define ACC_ADDR          (0x19U << 1)
#define ACC_CTRL_REG1_A   0x20U
#define ACC_CTRL_REG2_A   0x21U
#define ACC_CTRL_REG3_A   0x22U
#define ACC_CTRL_REG4_A   0x23U
#define ACC_CTRL_REG5_A   0x24U
#define ACC_CTRL_REG6_A   0x25U
#define ACC_OUT_X_L_A     0x28U
#define ACC_AUTO_INC      0x80U

#define REG1_VAL  0x51U
#define REG2_VAL  0x00U
#define REG3_VAL  0x10U
#define REG4_VAL  0x88U
#define REG5_VAL  0x00U
#define REG6_VAL  0x00U

#define I2C_TIMEOUT_MS    10U
#define DRDY_RESCUE_MS    15U
#define DRDY_TIMEOUT_MS   100U

#define X_LIMIT_MG        700
#define PE15_EVERY        10U

#define Q_SIZE            64U
#define TX_BUF_SIZE       256U
/* USER CODE END PD */

/* USER CODE BEGIN PM */

/* USER CODE END PM */

I2C_HandleTypeDef hi2c1;

/* USER CODE BEGIN PV */
static volatile uint8_t drdy_flag = 0;

static uint32_t sample_no = 0;
static uint32_t t_first   = 0;
static uint32_t t_last    = 0;

static Sample   q[Q_SIZE];
static uint16_t q_head = 0, q_tail = 0, q_count = 0;

static uint8_t  tx_buf[TX_BUF_SIZE];
static uint16_t tx_len = 0;
/* USER CODE END PV */

void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_I2C1_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* USER CODE BEGIN 0 */

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == ACC_DRDY_Pin)
  {
    drdy_flag = 1;
  }
}

static void Acc_WriteCheck(uint8_t reg, uint8_t val)
{
  uint8_t back = 0;
  if (HAL_I2C_Mem_Write(&hi2c1, ACC_ADDR, reg, I2C_MEMADD_SIZE_8BIT, &val, 1, I2C_TIMEOUT_MS) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_I2C_Mem_Read(&hi2c1, ACC_ADDR, reg, I2C_MEMADD_SIZE_8BIT, &back, 1, I2C_TIMEOUT_MS) != HAL_OK)
  {
    Error_Handler();
  }
  if (back != val)
  {
    Error_Handler();
  }
}

static void Acc_Init(void)
{
  Acc_WriteCheck(ACC_CTRL_REG2_A, REG2_VAL);
  Acc_WriteCheck(ACC_CTRL_REG3_A, REG3_VAL);
  Acc_WriteCheck(ACC_CTRL_REG4_A, REG4_VAL);
  Acc_WriteCheck(ACC_CTRL_REG5_A, REG5_VAL);
  Acc_WriteCheck(ACC_CTRL_REG6_A, REG6_VAL);
  Acc_WriteCheck(ACC_CTRL_REG1_A, REG1_VAL);
}

static int32_t Acc_ReadX_mg(void)
{
  uint8_t raw[2];
  if (HAL_I2C_Mem_Read(&hi2c1, ACC_ADDR, ACC_OUT_X_L_A | ACC_AUTO_INC, I2C_MEMADD_SIZE_8BIT,
                       raw, 2, I2C_TIMEOUT_MS) != HAL_OK)
  {
    Error_Handler();
  }
  int16_t x = (int16_t)(((uint16_t)raw[1] << 8) | raw[0]);
  return (int32_t)(x >> 4);
}

static void LED_Show(int32_t x_mg)
{
  if (x_mg >= X_LIMIT_MG)
  {
    GPIOE->BSRR = GPIO_PIN_8 | ((uint32_t)GPIO_PIN_9 << 16);
  }
  else if (x_mg <= -X_LIMIT_MG)
  {
    GPIOE->BSRR = GPIO_PIN_9 | ((uint32_t)GPIO_PIN_8 << 16);
  }
  else
  {
    GPIOE->BSRR = (uint32_t)(GPIO_PIN_8 | GPIO_PIN_9) << 16;
  }
}

static void Q_Push(uint32_t n, uint32_t t_ms, int32_t x_mg)
{
  if (q_count >= Q_SIZE)
  {
    return;
  }
  q[q_head].n = n;
  q[q_head].t_ms = t_ms;
  q[q_head].x_mg = x_mg;
  q_head = (uint16_t)((q_head + 1U) % Q_SIZE);
  q_count++;
}

static void USB_Service(void)
{
  if (CDC_TakeNewSession())
  {
    q_head = q_tail = q_count = 0;
    tx_len = 0;
  }
  if (!CDC_IsOpen() || CDC_TxBusy())
  {
    return;
  }

  if (tx_len == 0U)
  {
    char line[40];
    while (q_count > 0U)
    {
      Sample *s = &q[q_tail];
      int len = snprintf(line, sizeof(line), "%lu;%lu;%ld\r\n",
                         (unsigned long)s->n, (unsigned long)s->t_ms, (long)s->x_mg);
      if (len <= 0 || (uint32_t)(tx_len + len) > TX_BUF_SIZE)
      {
        break;
      }
      memcpy(&tx_buf[tx_len], line, (size_t)len);
      tx_len = (uint16_t)(tx_len + len);
      q_tail = (uint16_t)((q_tail + 1U) % Q_SIZE);
      q_count--;
    }
  }

  if (tx_len > 0U)
  {
    if (CDC_Transmit_FS(tx_buf, tx_len) == USBD_OK)
    {
      tx_len = 0;
    }
  }
}

static void Sample_Process(void)
{
  uint32_t now = HAL_GetTick();
  int32_t x_mg = Acc_ReadX_mg();

  if (sample_no == 0U)
  {
    t_first = now;
  }
  t_last = now;

  LED_Show(x_mg);
  if (((sample_no + 1U) % PE15_EVERY) == 0U)
  {
    HAL_GPIO_TogglePin(GPIOE, GPIO_PIN_15);
  }

  Q_Push(sample_no, now - t_first, x_mg);
  sample_no++;
}

/* USER CODE END 0 */

int main(void)
{
  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  MX_GPIO_Init();
  MX_I2C1_Init();
  MX_USB_DEVICE_Init();
  /* USER CODE BEGIN 2 */
  HAL_NVIC_DisableIRQ(ACC_DRDY_EXTI_IRQn);

  Acc_Init();

  __HAL_GPIO_EXTI_CLEAR_IT(ACC_DRDY_Pin);
  (void)Acc_ReadX_mg();
  drdy_flag = 0;
  t_last = HAL_GetTick();

  HAL_NVIC_EnableIRQ(ACC_DRDY_EXTI_IRQn);
  /* USER CODE END 2 */

  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    if (drdy_flag)
    {
      drdy_flag = 0;
      Sample_Process();
    }
    else if (HAL_GPIO_ReadPin(ACC_DRDY_GPIO_Port, ACC_DRDY_Pin) == GPIO_PIN_SET &&
             (HAL_GetTick() - t_last) >= DRDY_RESCUE_MS)
    {
      Sample_Process();
    }
    else if ((HAL_GetTick() - t_last) >= DRDY_TIMEOUT_MS)
    {
      Error_Handler();
    }

    USB_Service();
  }
  /* USER CODE END 3 */
}

void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};
  RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};

  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI|RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_BYPASS;
  RCC_OscInitStruct.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL6;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_1) != HAL_OK)
  {
    Error_Handler();
  }
  PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_USB|RCC_PERIPHCLK_I2C1;
  PeriphClkInit.I2c1ClockSelection = RCC_I2C1CLKSOURCE_HSI;
  PeriphClkInit.USBClockSelection = RCC_USBCLKSOURCE_PLL;
  if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit) != HAL_OK)
  {
    Error_Handler();
  }
}

static void MX_I2C1_Init(void)
{
  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.Timing = 0x00201D2B;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }

  if (HAL_I2CEx_ConfigAnalogFilter(&hi2c1, I2C_ANALOGFILTER_ENABLE) != HAL_OK)
  {
    Error_Handler();
  }

  if (HAL_I2CEx_ConfigDigitalFilter(&hi2c1, 0) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */
}

static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  HAL_GPIO_WritePin(GPIOE, LD4_Pin|LD3_Pin|LD5_Pin|LD7_Pin
                          |LD9_Pin|LD10_Pin|LD8_Pin|LD6_Pin, GPIO_PIN_RESET);

  GPIO_InitStruct.Pin = ACC_DRDY_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(ACC_DRDY_GPIO_Port, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = B1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(B1_GPIO_Port, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = LD4_Pin|LD3_Pin|LD5_Pin|LD7_Pin
                          |LD9_Pin|LD10_Pin|LD8_Pin|LD6_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  HAL_NVIC_SetPriority(EXTI4_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI4_IRQn);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  __disable_irq();
  __HAL_RCC_GPIOE_CLK_ENABLE();
  GPIOE->MODER = (GPIOE->MODER & 0x0000FFFFU) | 0x55550000U;
  GPIOE->BSRR = ((uint32_t)(0xFF00U & ~GPIO_PIN_14) << 16) | GPIO_PIN_14;
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* USER CODE END 6 */
}
#endif
