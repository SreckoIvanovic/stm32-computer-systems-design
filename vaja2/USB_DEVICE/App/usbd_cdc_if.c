/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : usbd_cdc_if.c
  * @version        : v2.0_Cube
  * @brief          : Usb device for Virtual Com Port.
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

#include "usbd_cdc_if.h"

/* USER CODE BEGIN INCLUDE */

/* USER CODE END INCLUDE */

/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* USER CODE BEGIN PRIVATE_TYPES */

/* USER CODE END PRIVATE_TYPES */

/* USER CODE BEGIN PRIVATE_DEFINES */
/* USER CODE END PRIVATE_DEFINES */

/* USER CODE BEGIN PRIVATE_MACRO */

/* USER CODE END PRIVATE_MACRO */

uint8_t UserRxBufferFS[APP_RX_DATA_SIZE];

uint8_t UserTxBufferFS[APP_TX_DATA_SIZE];

/* USER CODE BEGIN PRIVATE_VARIABLES */
#define RX_RING_SIZE 256U
#define RX_RING_MASK (RX_RING_SIZE - 1U)
static uint8_t rx_ring[RX_RING_SIZE];
static volatile uint16_t rx_head = 0;
static volatile uint16_t rx_tail = 0;
static volatile uint8_t  rx_stalled = 0;
static volatile uint8_t  session_reset = 0;
static uint8_t  dtr_state = 0;

static uint8_t line_coding[7] = { 0x00, 0xC2, 0x01, 0x00, 0x00, 0x00, 0x08 };

static uint16_t rx_free(void)
{
  return (uint16_t)(RX_RING_SIZE - 1U - ((rx_head - rx_tail) & RX_RING_MASK));
}

/* USER CODE END PRIVATE_VARIABLES */

extern USBD_HandleTypeDef hUsbDeviceFS;

/* USER CODE BEGIN EXPORTED_VARIABLES */

/* USER CODE END EXPORTED_VARIABLES */

static int8_t CDC_Init_FS(void);
static int8_t CDC_DeInit_FS(void);
static int8_t CDC_Control_FS(uint8_t cmd, uint8_t* pbuf, uint16_t length);
static int8_t CDC_Receive_FS(uint8_t* pbuf, uint32_t *Len);

/* USER CODE BEGIN PRIVATE_FUNCTIONS_DECLARATION */

/* USER CODE END PRIVATE_FUNCTIONS_DECLARATION */

USBD_CDC_ItfTypeDef USBD_Interface_fops_FS =
{
  CDC_Init_FS,
  CDC_DeInit_FS,
  CDC_Control_FS,
  CDC_Receive_FS
};

static int8_t CDC_Init_FS(void)
{
  /* USER CODE BEGIN 3 */
  USBD_CDC_SetTxBuffer(&hUsbDeviceFS, UserTxBufferFS, 0);
  USBD_CDC_SetRxBuffer(&hUsbDeviceFS, UserRxBufferFS);
  rx_head = 0;
  rx_tail = 0;
  rx_stalled = 0;
  session_reset = 1;
  return (USBD_OK);
  /* USER CODE END 3 */
}

static int8_t CDC_DeInit_FS(void)
{
  /* USER CODE BEGIN 4 */
  return (USBD_OK);
  /* USER CODE END 4 */
}

static int8_t CDC_Control_FS(uint8_t cmd, uint8_t* pbuf, uint16_t length)
{
  /* USER CODE BEGIN 5 */
  switch(cmd)
  {
    case CDC_SEND_ENCAPSULATED_COMMAND:

    break;

    case CDC_GET_ENCAPSULATED_RESPONSE:

    break;

    case CDC_SET_COMM_FEATURE:

    break;

    case CDC_GET_COMM_FEATURE:

    break;

    case CDC_CLEAR_COMM_FEATURE:

    break;

    case CDC_SET_LINE_CODING:
      if (length >= 7U)
      {
        for (uint16_t i = 0; i < 7U; i++) line_coding[i] = pbuf[i];
      }
    break;

    case CDC_GET_LINE_CODING:
      for (uint16_t i = 0; i < 7U && i < length; i++) pbuf[i] = line_coding[i];
    break;

    case CDC_SET_CONTROL_LINE_STATE:
    {
      USBD_SetupReqTypedef *req = (USBD_SetupReqTypedef *)pbuf;
      uint8_t dtr = (uint8_t)(req->wValue & 0x0001U);
      if (dtr && !dtr_state)
      {
        session_reset = 1;
      }
      dtr_state = dtr;
    }
    break;

    case CDC_SEND_BREAK:

    break;

  default:
    break;
  }

  return (USBD_OK);
  /* USER CODE END 5 */
}

static int8_t CDC_Receive_FS(uint8_t* Buf, uint32_t *Len)
{
  /* USER CODE BEGIN 6 */
  uint32_t n = *Len;
  for (uint32_t i = 0; i < n; i++)
  {
    if (rx_free() == 0U) break;
    rx_ring[rx_head] = Buf[i];
    rx_head = (uint16_t)((rx_head + 1U) & RX_RING_MASK);
  }
  USBD_CDC_SetRxBuffer(&hUsbDeviceFS, &Buf[0]);
  if (rx_free() >= CDC_DATA_FS_MAX_PACKET_SIZE)
  {
    USBD_CDC_ReceivePacket(&hUsbDeviceFS);
  }
  else
  {
    rx_stalled = 1;
  }
  return (USBD_OK);
  /* USER CODE END 6 */
}

uint8_t CDC_Transmit_FS(uint8_t* Buf, uint16_t Len)
{
  uint8_t result = USBD_OK;
  /* USER CODE BEGIN 7 */
  USBD_CDC_HandleTypeDef *hcdc = (USBD_CDC_HandleTypeDef*)hUsbDeviceFS.pClassData;
  if (hcdc == NULL){
    return USBD_FAIL;
  }
  if (hcdc->TxState != 0){
    return USBD_BUSY;
  }
  USBD_CDC_SetTxBuffer(&hUsbDeviceFS, Buf, Len);
  result = USBD_CDC_TransmitPacket(&hUsbDeviceFS);
  /* USER CODE END 7 */
  return result;
}

/* USER CODE BEGIN PRIVATE_FUNCTIONS_IMPLEMENTATION */

int CDC_RxRead(uint8_t *b)
{
  if (rx_tail == rx_head)
  {
    return 0;
  }
  *b = rx_ring[rx_tail];
  rx_tail = (uint16_t)((rx_tail + 1U) & RX_RING_MASK);

  if (rx_stalled && rx_free() >= CDC_DATA_FS_MAX_PACKET_SIZE)
  {
    __disable_irq();
    rx_stalled = 0;
    USBD_CDC_ReceivePacket(&hUsbDeviceFS);
    __enable_irq();
  }
  return 1;
}

uint8_t CDC_TxBusy(void)
{
  USBD_CDC_HandleTypeDef *hcdc = (USBD_CDC_HandleTypeDef*)hUsbDeviceFS.pClassData;
  if (hcdc == NULL)
  {
    return 1;
  }
  return (hcdc->TxState != 0U) ? 1U : 0U;
}

uint8_t CDC_TakeSessionReset(void)
{
  if (session_reset)
  {
    session_reset = 0;
    return 1;
  }
  return 0;
}

/* USER CODE END PRIVATE_FUNCTIONS_IMPLEMENTATION */

