/**
  **************************************************************************
  * @file     dap_config.h
  * @brief    free-dap port for the DropDAP board (AT32F403A)
  *
  *           SWCLK  PB12   push-pull
  *           SWDIO  PB13   push-pull / floating input (direction switched)
  *           nRESET PB15   open-drain, released = input
  *           status LED4 (PA0) = connected, LED5 (PA1) = running, active low
  *
  *           pins are driven through the gpio registers directly: the swd
  *           bit-bang loop is the hot path of the whole adapter.
  **************************************************************************
  */

#ifndef _DAP_CONFIG_H_
#define _DAP_CONFIG_H_

#include "at32f403a_407.h"

/* the debug build is -O0; the swd bit-bang in dap.c is the adapter's hot path
   and gets several times faster optimised. applies to the rest of every file
   that includes this header (dap.c, atlink_app.c). */
#pragma GCC optimize ("O2")

/* swd only: the board has no tdi/tdo wiring */
#define DAP_CONFIG_DEFAULT_PORT        DAP_PORT_SWD
#define DAP_CONFIG_DEFAULT_CLOCK       1000000 /* Hz */

/* full speed bulk: 64-byte packets as the cmsis-dap spec asks for fs. the
   host may queue PACKET_COUNT requests: the next one is received over usb
   while the current one runs, which hides the usb round trip. */
#define DAP_CONFIG_PACKET_SIZE         64
#define DAP_CONFIG_PACKET_COUNT        4

#define DAP_CONFIG_VENDOR_STR          "DropDAP"
#define DAP_CONFIG_PRODUCT_STR         "DropDAP CMSIS-DAP"
#define DAP_CONFIG_SER_NUM_STR         atlink_serial_number
#define DAP_CONFIG_CMSIS_DAP_VER_STR   "2.0.0"
#define DAP_CONFIG_FW_VER_STR          "1.0.0"

#define DAP_CONFIG_PERFORMANCE_ATTR    __attribute__((section(".text.dap_fast")))

/* dap_clock_delay = DELAY_CONSTANT * 1000 / freq loops of DAP_CONFIG_DELAY
   per half swclk period. one loop is ~3 cycles at 240mhz, so
   240e6 / (2 * 3) / 1000 = 40000. free-dap drops the delay altogether above
   FAST_CLOCK, which runs swclk far beyond the requested rate and samples swdio
   before the target has driven it: never do that, and keep at least MIN_DELAY
   loops however high the requested clock is. */
#define DAP_CONFIG_DELAY_CONSTANT      40000
#define DAP_CONFIG_FAST_CLOCK          0xFFFFFFFFUL /* Hz, i.e. never */
#ifndef DAP_CONFIG_MIN_DELAY
#define DAP_CONFIG_MIN_DELAY           2 /* loops */
#endif

extern char atlink_serial_number[];

/* gpio register helpers ------------------------------------------------------*/
#define DAP_PIN_SWCLK                  12
#define DAP_PIN_SWDIO                  13
#define DAP_PIN_NRESET                 15

#define DAP_CFG_OUT_PP                 0x1 /* output push-pull, stronger drive */
#define DAP_CFG_OUT_OD                 0x5 /* output open-drain, stronger drive */
#define DAP_CFG_IN_FLOAT               0x4 /* floating input */
#define DAP_CFG_IN_PULL                0x8 /* input, pull set by odt */

static inline void dap_pin_cfg(int pin, uint32_t cfg)
{
  uint32_t shift = (uint32_t)(pin - 8) * 4;
  GPIOB->cfghr = (GPIOB->cfghr & ~(0xFUL << shift)) | (cfg << shift);
}

/* free-dap hooks -------------------------------------------------------------*/
static inline void DAP_CONFIG_SWCLK_TCK_write(int value)
{
  if(value)
    GPIOB->scr = 1UL << DAP_PIN_SWCLK;
  else
    GPIOB->clr = 1UL << DAP_PIN_SWCLK;
}

static inline void DAP_CONFIG_SWDIO_TMS_write(int value)
{
  if(value)
    GPIOB->scr = 1UL << DAP_PIN_SWDIO;
  else
    GPIOB->clr = 1UL << DAP_PIN_SWDIO;
}

static inline void DAP_CONFIG_TDI_write(int value)
{
  (void)value;
}

static inline void DAP_CONFIG_TDO_write(int value)
{
  (void)value;
}

static inline void DAP_CONFIG_nTRST_write(int value)
{
  (void)value;
}

static inline void DAP_CONFIG_nRESET_write(int value)
{
  /* open-drain: 1 releases the line to the target's own pull-up */
  if(value)
    GPIOB->scr = 1UL << DAP_PIN_NRESET;
  else
    GPIOB->clr = 1UL << DAP_PIN_NRESET;
}

static inline int DAP_CONFIG_SWCLK_TCK_read(void)
{
  return (GPIOB->idt >> DAP_PIN_SWCLK) & 1;
}

static inline int DAP_CONFIG_SWDIO_TMS_read(void)
{
  return (GPIOB->idt >> DAP_PIN_SWDIO) & 1;
}

static inline int DAP_CONFIG_TDO_read(void)
{
  return 0;
}

static inline int DAP_CONFIG_TDI_read(void)
{
  return 0;
}

static inline int DAP_CONFIG_nTRST_read(void)
{
  return 0;
}

static inline int DAP_CONFIG_nRESET_read(void)
{
  return (GPIOB->idt >> DAP_PIN_NRESET) & 1;
}

static inline void DAP_CONFIG_SWCLK_TCK_set(void)
{
  GPIOB->scr = 1UL << DAP_PIN_SWCLK;
}

static inline void DAP_CONFIG_SWCLK_TCK_clr(void)
{
  GPIOB->clr = 1UL << DAP_PIN_SWCLK;
}

static inline void DAP_CONFIG_SWDIO_TMS_in(void)
{
  dap_pin_cfg(DAP_PIN_SWDIO, DAP_CFG_IN_FLOAT);
}

static inline void DAP_CONFIG_SWDIO_TMS_out(void)
{
  dap_pin_cfg(DAP_PIN_SWDIO, DAP_CFG_OUT_PP);
}

static inline void DAP_CONFIG_SETUP(void)
{
  crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);

  dap_pin_cfg(DAP_PIN_SWCLK, DAP_CFG_IN_FLOAT);
  dap_pin_cfg(DAP_PIN_SWDIO, DAP_CFG_IN_FLOAT);
  dap_pin_cfg(DAP_PIN_NRESET, DAP_CFG_IN_FLOAT);
}

static inline void DAP_CONFIG_DISCONNECT(void)
{
  dap_pin_cfg(DAP_PIN_SWCLK, DAP_CFG_IN_FLOAT);
  dap_pin_cfg(DAP_PIN_SWDIO, DAP_CFG_IN_FLOAT);
  dap_pin_cfg(DAP_PIN_NRESET, DAP_CFG_IN_FLOAT);
}

static inline void DAP_CONFIG_CONNECT_SWD(void)
{
  GPIOB->scr = (1UL << DAP_PIN_SWDIO) | (1UL << DAP_PIN_SWCLK) | (1UL << DAP_PIN_NRESET);
  dap_pin_cfg(DAP_PIN_SWDIO, DAP_CFG_OUT_PP);
  dap_pin_cfg(DAP_PIN_SWCLK, DAP_CFG_OUT_PP);
  dap_pin_cfg(DAP_PIN_NRESET, DAP_CFG_OUT_OD);
}

static inline void DAP_CONFIG_CONNECT_JTAG(void)
{
  /* not wired on this board, DAP_CONFIG_ENABLE_JTAG stays undefined */
}

static inline void DAP_CONFIG_LED(int index, int state)
{
  /* 0: connected -> LED4 (PA0), 1: running -> LED5 (PA1); active low */
  uint32_t mask = (index == 0) ? GPIO_PINS_0 : GPIO_PINS_1;

  if(state)
    GPIOA->clr = mask;
  else
    GPIOA->scr = mask;
}

__attribute__((always_inline))
static inline void DAP_CONFIG_DELAY(uint32_t cycles)
{
  /* subs on 0 would wrap to 0xffffffff and spin for ~50 s */
  if(cycles == 0)
    return;

  __asm__ volatile (
    "1: subs %[cycles], %[cycles], #1 \n"
    "   bne 1b \n"
    : [cycles] "+l"(cycles)
  );
}

#endif /* _DAP_CONFIG_H_ */
