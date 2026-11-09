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
#include <string.h>
/* USER CODE END Includes */

/* USER CODE BEGIN PTD */
typedef enum
{
  P_IDLE = 0,
  P_TEXT,
  P_TEXT_OVERFLOW,
  P_BIN_LEN,
  P_BIN_BODY,
  P_BIN_HUNT
} ParserState;
/* USER CODE END PTD */

/* USER CODE BEGIN PD */
#define TEXT_MAX_LEN      32U

#define BIN_SOF_REQ       0xA5U
#define BIN_SOF_RSP       0x5AU
#define BIN_LEN_MIN       2U
#define BIN_LEN_MAX       10U

#define BIN_CMD_SET       0x10U
#define BIN_CMD_GET       0x11U
#define BIN_CMD_ECHO      0x13U

#define BIN_ST_OK         0x00U
#define BIN_ST_BAD_CMD    0x01U
#define BIN_ST_BAD_NDATA  0x02U
#define BIN_ST_BAD_CHK    0x03U
/* USER CODE END PD */

/* USER CODE BEGIN PM */

/* USER CODE END PM */

I2C_HandleTypeDef hi2c1;

SPI_HandleTypeDef hspi1;

/* USER CODE BEGIN PV */
static uint8_t v = 0x00;

static ParserState pstate = P_IDLE;
static uint8_t line[TEXT_MAX_LEN + 1U];
static uint8_t line_len = 0;
static uint8_t bin_len = 0;
static uint8_t bin_idx = 0;
static uint8_t bin_chk = 0;
static uint8_t bin_body[BIN_LEN_MAX + 1U];

static uint8_t  tx_buf[48];
static uint16_t tx_len = 0;
static uint8_t  tx_pending = 0;
/* USER CODE END PV */

void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_I2C1_Init(void);
static void MX_SPI1_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* USER CODE BEGIN 0 */

static void LED_Show(uint8_t value)
{
  GPIOE->BSRR = ((uint32_t)(uint8_t)~value << 24) | ((uint32_t)value << 8);
}

static void V_Set(uint8_t value)
{
  v = value;
  LED_Show(v);
}

static const char HEX_DIGITS[] = "0123456789ABCDEF";

static int Hex_Value(uint8_t c)
{
  if (c >= '0' && c <= '9') return (int)(c - '0');
  if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
  return -1;
}

static void Tx_Str(const char *s)
{
  while (*s != '\0' && tx_len < sizeof(tx_buf)) tx_buf[tx_len++] = (uint8_t)*s++;
}

static void Tx_Hex2(uint8_t x)
{
  tx_buf[tx_len++] = (uint8_t)HEX_DIGITS[x >> 4];
  tx_buf[tx_len++] = (uint8_t)HEX_DIGITS[x & 0x0FU];
}

static void Text_Begin(const char *s)
{
  tx_len = 0;
  Tx_Str(s);
}

static void Text_End(void)
{
  tx_buf[tx_len++] = '\r';
  tx_buf[tx_len++] = '\n';
  tx_pending = 1;
}

static void Text_Reply(const char *s)
{
  Text_Begin(s);
  Text_End();
}

static uint8_t Name_Is(uint8_t name_len, const char *name)
{
  return (uint8_t)(name_len == strlen(name) && memcmp(line, name, name_len) == 0);
}

static void Text_Process(void)
{
  uint8_t name_len = 0;
  uint8_t no_args;

  if (line_len == 0U)
  {
    Text_Reply("ERR EMPTY");
    return;
  }

  while (name_len < line_len && line[name_len] != ' ') name_len++;
  no_args = (uint8_t)(name_len == line_len);

  if (Name_Is(name_len, "PING"))
  {
    if (!no_args) { Text_Reply("ERR ARG"); return; }
    Text_Reply("OK PONG");
  }
  else if (Name_Is(name_len, "SET"))
  {
    if (line_len != 6U || line[3] != ' ' || Hex_Value(line[4]) < 0 || Hex_Value(line[5]) < 0)
    {
      Text_Reply("ERR ARG");
      return;
    }
    V_Set((uint8_t)((Hex_Value(line[4]) << 4) | Hex_Value(line[5])));
    Text_Begin("OK SET ");
    Tx_Hex2(v);
    Text_End();
  }
  else if (Name_Is(name_len, "GET"))
  {
    if (!no_args) { Text_Reply("ERR ARG"); return; }
    Text_Begin("OK GET ");
    Tx_Hex2(v);
    Text_End();
  }
  else if (Name_Is(name_len, "BTN"))
  {
    if (!no_args) { Text_Reply("ERR ARG"); return; }
    Text_Reply((HAL_GPIO_ReadPin(B1_GPIO_Port, B1_Pin) == GPIO_PIN_SET) ? "OK BTN 1" : "OK BTN 0");
  }
  else if (Name_Is(name_len, "RESET"))
  {
    if (!no_args) { Text_Reply("ERR ARG"); return; }
    V_Set(0x00);
    Text_Reply("OK RESET 00");
  }
  else
  {
    Text_Reply("ERR CMD");
  }
}

static void Text_Byte(uint8_t b)
{
  if (b == '\n')
  {
    if (line_len > 0U && line[line_len - 1U] == '\r') line_len--;
    if (line_len > TEXT_MAX_LEN)
    {
      Text_Reply("ERR LEN");
    }
    else
    {
      Text_Process();
    }
    pstate = P_IDLE;
  }
  else if (line_len < sizeof(line))
  {
    line[line_len++] = b;
  }
  else
  {
    pstate = P_TEXT_OVERFLOW;
  }
}

static void Frame_Reply(uint8_t seq, uint8_t status, const uint8_t *data, uint8_t n)
{
  uint8_t chk = 0;
  tx_len = 0;
  tx_buf[tx_len++] = BIN_SOF_RSP;
  tx_buf[tx_len++] = (uint8_t)(n + 2U);
  tx_buf[tx_len++] = seq;
  tx_buf[tx_len++] = status;
  for (uint8_t i = 0; i < n; i++) tx_buf[tx_len++] = data[i];
  for (uint16_t i = 0; i < tx_len; i++) chk ^= tx_buf[i];
  tx_buf[tx_len++] = chk;
  tx_pending = 1;
}

static void Frame_Process(void)
{
  uint8_t seq     = bin_body[0];
  uint8_t cmd     = bin_body[1];
  uint8_t *data   = &bin_body[2];
  uint8_t n       = (uint8_t)(bin_len - 2U);
  uint8_t rx_chk  = bin_body[bin_len];
  uint8_t chk     = bin_chk;

  for (uint8_t i = 0; i < bin_len; i++) chk ^= bin_body[i];

  if (chk != rx_chk)
  {
    Frame_Reply(seq, BIN_ST_BAD_CHK, &v, 1);
    return;
  }
  if (cmd != BIN_CMD_SET && cmd != BIN_CMD_GET && cmd != BIN_CMD_ECHO)
  {
    Frame_Reply(seq, BIN_ST_BAD_CMD, &v, 1);
    return;
  }
  if ((cmd == BIN_CMD_SET && n != 1U) || (cmd == BIN_CMD_GET && n != 0U))
  {
    Frame_Reply(seq, BIN_ST_BAD_NDATA, &v, 1);
    return;
  }

  switch (cmd)
  {
    case BIN_CMD_SET:
      V_Set(data[0]);
      Frame_Reply(seq, BIN_ST_OK, &v, 1);
      break;
    case BIN_CMD_GET:
      Frame_Reply(seq, BIN_ST_OK, &v, 1);
      break;
    default:
      Frame_Reply(seq, BIN_ST_OK, data, n);
      break;
  }
}

static void Parser_Reset(void)
{
  pstate = P_IDLE;
  line_len = 0;
  bin_idx = 0;
}

static void Parser_Feed(uint8_t b)
{
  switch (pstate)
  {
    case P_IDLE:
      if (b == BIN_SOF_REQ)
      {
        bin_chk = b;
        pstate = P_BIN_LEN;
      }
      else
      {
        line_len = 0;
        pstate = P_TEXT;
        Text_Byte(b);
      }
      break;

    case P_TEXT:
      Text_Byte(b);
      break;

    case P_TEXT_OVERFLOW:
      if (b == '\n')
      {
        Text_Reply("ERR LEN");
        pstate = P_IDLE;
      }
      break;

    case P_BIN_LEN:
      if (b >= BIN_LEN_MIN && b <= BIN_LEN_MAX)
      {
        bin_len = b;
        bin_chk ^= b;
        bin_idx = 0;
        pstate = P_BIN_BODY;
      }
      else
      {
        pstate = P_BIN_HUNT;
      }
      break;

    case P_BIN_BODY:
      bin_body[bin_idx++] = b;
      if (bin_idx == (uint8_t)(bin_len + 1U))
      {
        Frame_Process();
        pstate = P_IDLE;
      }
      break;

    case P_BIN_HUNT:
    default:
      if (b == BIN_SOF_REQ)
      {
        bin_chk = b;
        pstate = P_BIN_LEN;
      }
      break;
  }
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
  MX_SPI1_Init();
  MX_USB_DEVICE_Init();
  /* USER CODE BEGIN 2 */
  V_Set(0x00);
  Parser_Reset();
  /* USER CODE END 2 */

  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    if (CDC_TakeSessionReset())
    {
      Parser_Reset();
      tx_pending = 0;
    }

    if (tx_pending)
    {
      if (CDC_Transmit_FS(tx_buf, tx_len) == USBD_OK)
      {
        tx_pending = 0;
      }
    }
    else if (!CDC_TxBusy())
    {
      uint8_t b;
      while (!tx_pending && CDC_RxRead(&b))
      {
        Parser_Feed(b);
      }
    }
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

static void MX_SPI1_Init(void)
{
  /* USER CODE BEGIN SPI1_Init 0 */

  /* USER CODE END SPI1_Init 0 */

  /* USER CODE BEGIN SPI1_Init 1 */

  /* USER CODE END SPI1_Init 1 */
  hspi1.Instance = SPI1;
  hspi1.Init.Mode = SPI_MODE_MASTER;
  hspi1.Init.Direction = SPI_DIRECTION_2LINES;
  hspi1.Init.DataSize = SPI_DATASIZE_4BIT;
  hspi1.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi1.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi1.Init.NSS = SPI_NSS_SOFT;
  hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_4;
  hspi1.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi1.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi1.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi1.Init.CRCPolynomial = 7;
  hspi1.Init.CRCLength = SPI_CRC_LENGTH_DATASIZE;
  hspi1.Init.NSSPMode = SPI_NSS_PULSE_ENABLE;
  if (HAL_SPI_Init(&hspi1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN SPI1_Init 2 */

  /* USER CODE END SPI1_Init 2 */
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

  HAL_GPIO_WritePin(GPIOE, CS_I2C_SPI_Pin|LD4_Pin|LD3_Pin|LD5_Pin
                          |LD7_Pin|LD9_Pin|LD10_Pin|LD8_Pin
                          |LD6_Pin, GPIO_PIN_RESET);

  GPIO_InitStruct.Pin = DRDY_Pin|MEMS_INT3_Pin|MEMS_INT4_Pin|MEMS_INT1_Pin
                          |MEMS_INT2_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_EVT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = CS_I2C_SPI_Pin|LD4_Pin|LD3_Pin|LD5_Pin
                          |LD7_Pin|LD9_Pin|LD10_Pin|LD8_Pin
                          |LD6_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = B1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(B1_GPIO_Port, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  __disable_irq();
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
