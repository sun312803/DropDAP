/**
  **************************************************************************
  * @file     atlink_app.c
  * @brief    DropDAP application: cmsis-dap request loop and usart1 <-> usb cdc bridge
  *
  *           usart1 (PA9 tx / PA10 rx) is the target uart. both directions go
  *           through interrupt driven ring buffers so a slow baud rate never
  *           stalls the dap loop.
  **************************************************************************
  */

#include "at32f403a_407.h"
#include "atlink_app.h"
#include "atlink_class.h"
#include "dap.h"
#include "dap_config.h"
#include "atlink_offline.h"
#include "atlink_storage.h"
#include "atlink_swd.h"

void atlink_offline_clear_result(void);

#define UART_RING_SIZE                   1024 /* power of two */

typedef struct
{
  uint8_t buf[UART_RING_SIZE];
  volatile uint32_t head;                /* written by the producer */
  volatile uint32_t tail;                /* written by the consumer */
} ring_type;

static ring_type uart_rx_ring;           /* usart1 -> usb */
static ring_type uart_tx_ring;           /* usb -> usart1 */

static uint8_t dap_req_buf[DAP_CONFIG_PACKET_SIZE];
static uint8_t dap_resp_buf[DAP_CONFIG_PACKET_SIZE];
static uint8_t cdc_in_buf[ATLINK_CDC_MAXPACKET_SIZE];

static uint32_t ring_used(const ring_type *r)
{
  return r->head - r->tail;
}

static uint32_t ring_free(const ring_type *r)
{
  return UART_RING_SIZE - ring_used(r);
}

static void uart_apply_linecoding(const linecoding_type *lc)
{
  usart_parity_selection_type parity;
  usart_stop_bit_num_type stop;
  usart_data_bit_num_type data;

  switch(lc->parity)
  {
    case 1:  parity = USART_PARITY_ODD;  break;
    case 2:  parity = USART_PARITY_EVEN; break;
    default: parity = USART_PARITY_NONE; break;
  }
  switch(lc->format)
  {
    case 1:  stop = USART_STOP_1_5_BIT; break;
    case 2:  stop = USART_STOP_2_BIT;   break;
    default: stop = USART_STOP_1_BIT;   break;
  }
  /* the parity bit takes one of the word bits */
  data = (parity != USART_PARITY_NONE) ? USART_DATA_9BITS : USART_DATA_8BITS;

  if(lc->bitrate == 0)
  {
    return;
  }

  usart_enable(USART1, FALSE);
  usart_init(USART1, lc->bitrate, data, stop);
  usart_parity_selection_config(USART1, parity);
  usart_enable(USART1, TRUE);
}

/**
  * @brief  usart1 interrupt: rx into uart_rx_ring, tx from uart_tx_ring
  * @param  none
  * @retval none
  */
void USART1_IRQHandler(void)
{
  uint32_t sts = USART1->sts;

  /* reading dt after sts also clears an overrun */
  if(sts & (USART_RDBF_FLAG | USART_ROERR_FLAG))
  {
    uint8_t c = (uint8_t)USART1->dt;

    if(ring_free(&uart_rx_ring) != 0)
    {
      uart_rx_ring.buf[uart_rx_ring.head % UART_RING_SIZE] = c;
      uart_rx_ring.head++;
    }
  }

  if((sts & USART_TDBE_FLAG) && USART1->ctrl1_bit.tdbeien)
  {
    if(ring_used(&uart_tx_ring) != 0)
    {
      USART1->dt = uart_tx_ring.buf[uart_tx_ring.tail % UART_RING_SIZE];
      uart_tx_ring.tail++;
    }
    else
    {
      usart_interrupt_enable(USART1, USART_TDBE_INT, FALSE);
    }
  }
}

/* leds, active low (3v3 -> 2k -> led -> pin), named after the board designators:
     LED4 PA0  target connection   (free-dap / offline programming)
     LED5 PA1  running             (free-dap / offline programming)
     LED6 PB6  offline programming (atlink_offline.c) / online swd traffic
   LED1 (3v3 power) and LED2 / LED3 (usart1 tx / rx) are not driven by firmware */

/**
  * @brief  status line for the host: queued into the usart1 -> usb direction,
  *         so it shows up on the DropDAP com port
  * @param  s: text without line end
  * @retval none
  */
/* the last 1 kB of log text, readable over swd when the com port is busy */
char atlink_log_hist[1024];
uint32_t atlink_log_pos;

void atlink_app_log(const char *s)
{
  static const char prefix[] = "[DropDAP] ";
  const char *parts[3] = { prefix, s, "\r\n" };
  int i;

  /* the usart1 isr is the other producer of this ring */
  NVIC_DisableIRQ(USART1_IRQn);
  for(i = 0; i < 3; i++)
  {
    const char *p = parts[i];
    while(*p && ring_free(&uart_rx_ring) != 0)
    {
      uart_rx_ring.buf[uart_rx_ring.head % UART_RING_SIZE] = (uint8_t)*p;
      uart_rx_ring.head++;
      atlink_log_hist[atlink_log_pos++ % sizeof(atlink_log_hist)] = *p++;
    }
  }
  NVIC_EnableIRQ(USART1_IRQn);
}

static void leds_init(void)
{
  gpio_init_type gpio_init_struct;

  gpio_default_para_init(&gpio_init_struct);
  gpio_init_struct.gpio_drive_strength = GPIO_DRIVE_STRENGTH_MODERATE;
  gpio_init_struct.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
  gpio_init_struct.gpio_mode = GPIO_MODE_OUTPUT;
  gpio_init_struct.gpio_pull = GPIO_PULL_NONE;
  gpio_init_struct.gpio_pins = GPIO_PINS_0 | GPIO_PINS_1;
  gpio_init(GPIOA, &gpio_init_struct);

  gpio_bits_set(GPIOA, GPIO_PINS_0 | GPIO_PINS_1);
}

/**
  * @brief  init dap pins, status leds and the usart1 bridge interrupts.
  *         call after wk_usart1_init().
  * @param  none
  * @retval none
  */
void atlink_app_init(void)
{
  leds_init();
  dap_init();
  atlink_offline_init();

  usart_interrupt_enable(USART1, USART_RDBF_INT, TRUE);
  nvic_irq_enable(USART1_IRQn, 1, 0);
}

/* online activity: LED6 flashes while the host moves data over swd. an idle
   debugger still polls the target a few times per window, which must not
   count, so a minimum request rate is needed. */
#define DAP_LED_WINDOW_MS                100
#define DAP_LED_MIN_REQUESTS             8
#define DAP_LED_HOLD_MS                  150

#define LED6_ON()                        (GPIOB->clr = GPIO_PINS_6)
#define LED6_OFF()                       (GPIOB->scr = GPIO_PINS_6)

static uint32_t dap_led_requests;        /* transfer requests in this window */

static void dap_led_count(uint8_t cmd)
{
  /* DAP_Transfer, DAP_TransferBlock, DAP_QueueCommands, DAP_ExecuteCommands */
  if(cmd == 0x05 || cmd == 0x06 || cmd == 0x7E || cmd == 0x7F)
  {
    dap_led_requests++;
  }
}

static void dap_led_task(void)
{
  static uint32_t window_t0, active_t0;
  static int active;
  uint32_t now = swd_millis();

  if(dap_led_requests >= DAP_LED_MIN_REQUESTS)
  {
    active = 1;
    active_t0 = now;
    dap_led_requests = 0;
    window_t0 = now;
  }
  else if(now - window_t0 >= DAP_LED_WINDOW_MS)
  {
    dap_led_requests = 0;
    window_t0 = now;
  }

  if(!active)
  {
    return;                              /* LED6 belongs to atlink_offline.c */
  }
  if(now - active_t0 >= DAP_LED_HOLD_MS)
  {
    active = 0;
    LED6_OFF();
  }
  else if((now / 50) & 1)                /* 10 hz, as in offline programming */
  {
    LED6_ON();
  }
  else
  {
    LED6_OFF();
  }
}

static void dap_task(usbd_core_type *udev)
{
  uint16_t len;
  int resp_len;

  /* the response buffer must not be touched while the last one is in flight */
  if(atlink_dap_tx_idle(udev) == 0)
  {
    return;
  }

  len = atlink_dap_get_request(udev, dap_req_buf);
  if(len == 0)
  {
    return;
  }

  /* a debugger is driving the leds now */
  atlink_offline_clear_result();
  dap_led_count(dap_req_buf[0]);

  resp_len = dap_process_request(dap_req_buf, len, dap_resp_buf, sizeof(dap_resp_buf));
  atlink_dap_send_response(udev, dap_resp_buf, (uint16_t)resp_len);
}

static void uart_bridge_task(usbd_core_type *udev)
{
  linecoding_type lc;
  uint8_t pkt[ATLINK_CDC_MAXPACKET_SIZE];
  uint16_t len, i;
  uint32_t used;

  if(atlink_cdc_get_linecoding(udev, &lc))
  {
    uart_apply_linecoding(&lc);
  }

  /* usb -> usart1: only take a packet when it fits, the host backs off meanwhile */
  if(ring_free(&uart_tx_ring) >= ATLINK_CDC_MAXPACKET_SIZE)
  {
    len = atlink_cdc_get_rxdata(udev, pkt);
    if(len != 0)
    {
      for(i = 0; i < len; i++)
      {
        uart_tx_ring.buf[uart_tx_ring.head % UART_RING_SIZE] = pkt[i];
        uart_tx_ring.head++;
      }
      usart_interrupt_enable(USART1, USART_TDBE_INT, TRUE);
    }
  }

  /* usart1 -> usb: up to 63 bytes so every transfer ends with a short packet */
  used = ring_used(&uart_rx_ring);
  if(used != 0 && atlink_cdc_tx_idle(udev))
  {
    if(used > ATLINK_CDC_MAXPACKET_SIZE - 1)
    {
      used = ATLINK_CDC_MAXPACKET_SIZE - 1;
    }
    for(i = 0; i < used; i++)
    {
      cdc_in_buf[i] = uart_rx_ring.buf[uart_rx_ring.tail % UART_RING_SIZE];
      uart_rx_ring.tail++;
    }
    atlink_cdc_send_data(udev, cdc_in_buf, (uint16_t)used);
  }
}

/* writing 1 here over swd re-formats the drive (bench testing) */
volatile uint32_t atlink_format_request;

static void format_task(usbd_core_type *udev)
{
  uint32_t t;

  if(!atlink_format_request)
  {
    return;
  }
  atlink_format_request = 0;

  /* drop off the bus so the host unmounts the drive before it changes */
  usbd_disconnect(udev);
  for(t = swd_millis(); swd_millis() - t < 500;);
  atlink_storage_format();
  usbd_connect(udev);
}

/**
  * @brief  run from the main loop
  * @param  udev: usb device core
  * @retval none
  */
void atlink_app_task(usbd_core_type *udev)
{
  /* KEY1 works with or without a host */
  atlink_offline_task();
  format_task(udev);
  /* before the connection check, so the led goes out when the host is gone */
  dap_led_task();

  if(usbd_connect_state_get(udev) != USB_CONN_STATE_CONFIGURED)
  {
    return;
  }

  dap_task(udev);
  uart_bridge_task(udev);
}
