/**
  **************************************************************************
  * @file     atlink_swd.h
  * @brief    target access for offline programming: adiv5 dp/ap, memory and
  *           cortex-m core control, all built from cmsis-dap commands run
  *           through free-dap's dap_process_request() (the same swd engine
  *           the usb dap interface uses)
  **************************************************************************
  */

#ifndef __ATLINK_SWD_H
#define __ATLINK_SWD_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/* return codes: 0 = ok, negative = failure */
#define SWD_OK                           0
#define SWD_ERR_ACK                      (-1)   /* no / bad ack, target not answering */
#define SWD_ERR_TIMEOUT                  (-2)
#define SWD_ERR_DAP                      (-3)   /* dap command rejected */

/* cortex-m core register numbers for DCRSR */
#define CORE_REG_R0                      0
#define CORE_REG_R9                      9
#define CORE_REG_SP                      13
#define CORE_REG_LR                      14
#define CORE_REG_PC                      15
#define CORE_REG_XPSR                    16

/* connect, power up the debug domain and select the ahb-ap. with
   under_reset the target's nRESET is held low during the connection so
   firmware that repurposes the swd pins never gets to run. */
int swd_connect(uint32_t clock_hz, int under_reset);
/* let go of nRESET after swd_connect(..., 1) */
void swd_release_reset(void);
void swd_disconnect(void);
uint32_t swd_dpidr(void);
/* tell a broken connection from a target that reports an error: 1 if the
   target failed to answer since swd_link_check_start(), or does not now */
void swd_link_check_start(void);
int swd_link_lost(void);

int swd_mem_read32(uint32_t addr, uint32_t *value);
int swd_mem_write32(uint32_t addr, uint32_t value);
/* len and addr multiple of 4 */
int swd_mem_read(uint32_t addr, uint8_t *buf, uint32_t len);
int swd_mem_write(uint32_t addr, const uint8_t *buf, uint32_t len);

int swd_core_halt(void);
/* reset through AIRCR.SYSRESETREQ and stop at the reset vector */
int swd_core_reset_halt(void);
/* reset and let the target run its firmware, debug disabled */
int swd_core_reset_run(void);
int swd_core_read_reg(uint32_t reg, uint32_t *value);
int swd_core_write_reg(uint32_t reg, uint32_t value);

/* call a function in target ram: r0..r3 = args, returns when the core hits the
   bkpt at return_addr. *result = r0. */
int swd_call(uint32_t entry, uint32_t static_base, uint32_t stack_top, uint32_t return_addr,
             uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3,
             uint32_t timeout_ms, uint32_t *result);

/* free-running millisecond counter (dwt based), call often (< 17 s apart) */
uint32_t swd_millis(void);

/* weak, called from swd_millis() with the current time: lets the offline
   code blink leds from inside long waits */
void swd_idle_hook(uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif
