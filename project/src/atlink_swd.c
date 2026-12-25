/**
  **************************************************************************
  * @file     atlink_swd.c
  * @brief    target access for offline programming, built from cmsis-dap
  *           commands run through free-dap's dap_process_request()
  **************************************************************************
  */

#include <string.h>
#include "at32f403a_407.h"
#include "atlink_swd.h"
#include "dap.h"

/* cmsis-dap command ids */
#define ID_DAP_CONNECT                   0x02
#define ID_DAP_DISCONNECT                0x03
#define ID_DAP_TRANSFER_CONFIGURE        0x04
#define ID_DAP_TRANSFER                  0x05
#define ID_DAP_TRANSFER_BLOCK            0x06
#define ID_DAP_SWJ_PINS                  0x10
#define ID_DAP_SWJ_CLOCK                 0x11
#define ID_DAP_SWJ_SEQUENCE              0x12
#define ID_DAP_SWD_CONFIGURE             0x13

#define DAP_PORT_SWD                     1
#define DAP_PIN_NRESET                   (1 << 7)
#define DAP_TRANSFER_OK                  1
#define DAP_TRANSFER_WAIT                2
#define DAP_TRANSFER_FAULT               4

/* transfer request bits: APnDP | RnW | A[3:2] */
#define REQ_DP                           0x00
#define REQ_AP                           0x01
#define REQ_READ                         0x02
#define REQ_WRITE                        0x00
#define REQ_A(a)                         ((a) & 0x0C)

#define DP_ABORT                         0x00
#define DP_IDCODE                        0x00
#define DP_CTRL_STAT                     0x04
#define DP_SELECT                        0x08
#define AP_CSW                           0x00
#define AP_TAR                           0x04
#define AP_DRW                           0x0C

#define CTRL_CSYSPWRUPACK                (1UL << 31)
#define CTRL_CSYSPWRUPREQ                (1UL << 30)
#define CTRL_CDBGPWRUPACK                (1UL << 29)
#define CTRL_CDBGPWRUPREQ                (1UL << 28)
#define ABORT_CLEAR_ALL                  0x1E

/* 32-bit, single auto-increment, master debug, privileged data */
#define CSW_VALUE                        0x23000052

#define REG_DHCSR                            0xE000EDF0
#define REG_DCRSR                            0xE000EDF4
#define REG_DCRDR                            0xE000EDF8
#define REG_DEMCR                            0xE000EDFC
#define REG_AIRCR                            0xE000ED0C

#define DBGKEY                           0xA05F0000
#define C_DEBUGEN                        (1UL << 0)
#define C_HALT                           (1UL << 1)
#define C_MASKINTS                       (1UL << 3)
#define S_REGRDY                         (1UL << 16)
#define S_HALT                           (1UL << 17)
#define S_RESET_ST                       (1UL << 25)
#define DEMCR_VC_CORERESET               (1UL << 0)
#define AIRCR_SYSRESETREQ                (0x05FA0000 | (1UL << 2))
#define DCRSR_REGWNR                     (1UL << 16)

/* big buffers: one TransferBlock carries up to 256 words (the 1 kB tar wrap) */
#define BLOCK_WORDS                      256
static uint8_t req[8 + BLOCK_WORDS * 4];
static uint8_t resp[8 + BLOCK_WORDS * 4];

static uint32_t dpidr;
static uint32_t tar_cache;
static int tar_valid;
static int no_answer;                    /* see swd_link_lost() */

/* ---------------------------------------------------------------- time --- */

volatile uint32_t systick_wraps;

/* milliseconds since boot. systick is left free-running over its full 24-bit
   range by wk_timebase_init() (wk_delay_us() reads it); its interrupt only
   counts the wraps. unlike the dwt cycle counter this also runs when no
   debugger has ever been attached. */
uint32_t swd_millis(void)
{
  uint32_t wraps, val, ms;
  uint64_t ticks;

  if((SysTick->CTRL & SysTick_CTRL_TICKINT_Msk) == 0)
  {
    SysTick->CTRL |= SysTick_CTRL_TICKINT_Msk;
  }

  /* wrap counter and down-counter must belong together */
  do
  {
    wraps = systick_wraps;
    val = SysTick->VAL;
  } while(wraps != systick_wraps);
  /* a wrap that happened after VAL was read but whose isr has not run yet
     (e.g. called with interrupts masked) */
  if((SCB->ICSR & SCB_ICSR_PENDSTSET_Msk) && val > (SysTick->LOAD / 2))
  {
    wraps++;
  }

  ticks = (uint64_t)wraps * (SysTick->LOAD + 1) + (SysTick->LOAD - val);
  /* systick runs at ahb / 8 */
  ms = (uint32_t)(ticks / (system_core_clock / 8000U));
  swd_idle_hook(ms);
  return ms;
}

__attribute__((weak)) void swd_idle_hook(uint32_t now_ms)
{
  (void)now_ms;
}

static void delay_ms(uint32_t ms)
{
  uint32_t start = swd_millis();
  while(swd_millis() - start < ms);
}

/* ------------------------------------------------------------ dap glue --- */

static int dap(int req_len)
{
  return dap_process_request(req, req_len, resp, sizeof(resp));
}

static void put32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int swj_sequence(int bits, const uint8_t *data)
{
  int n = (bits + 7) / 8;

  req[0] = ID_DAP_SWJ_SEQUENCE;
  req[1] = (uint8_t)bits;
  memcpy(&req[2], data, n);
  dap(2 + n);
  return (resp[1] == 0) ? SWD_OK : SWD_ERR_DAP;
}

static void swj_pins(uint8_t value, uint8_t select)
{
  req[0] = ID_DAP_SWJ_PINS;
  req[1] = value;
  req[2] = select;
  put32(&req[3], 0);
  dap(7);
}

/* a connected target always acks with ok, wait or fault. anything else,
   parity errors included, is a problem on the wires */
static void check_ack(uint8_t ack)
{
  if(ack != DAP_TRANSFER_OK && ack != DAP_TRANSFER_WAIT && ack != DAP_TRANSFER_FAULT)
  {
    no_answer = 1;
  }
}

/* one register transfer */
static int transfer(uint8_t request, uint32_t *data)
{
  int n = 3;

  req[0] = ID_DAP_TRANSFER;
  req[1] = 0;                            /* dap index */
  req[2] = 1;                            /* count */
  req[n++] = request;
  if((request & REQ_READ) == 0)
  {
    put32(&req[n], *data);
    n += 4;
  }
  dap(n);
  check_ack(resp[2]);

  if(resp[1] != 1 || resp[2] != DAP_TRANSFER_OK)
  {
    tar_valid = 0;
    return SWD_ERR_ACK;
  }
  if(request & REQ_READ)
  {
    *data = get32(&resp[3]);
  }
  return SWD_OK;
}

static int dp_read(uint8_t reg, uint32_t *v)
{
  return transfer(REQ_DP | REQ_READ | REQ_A(reg), v);
}

static int dp_write(uint8_t reg, uint32_t v)
{
  return transfer(REQ_DP | REQ_WRITE | REQ_A(reg), &v);
}

static int ap_write(uint8_t reg, uint32_t v)
{
  return transfer(REQ_AP | REQ_WRITE | REQ_A(reg), &v);
}

static int ap_read(uint8_t reg, uint32_t *v)
{
  return transfer(REQ_AP | REQ_READ | REQ_A(reg), v);
}

static int set_tar(uint32_t addr)
{
  int ret;

  if(tar_valid && tar_cache == addr)
  {
    return SWD_OK;
  }
  ret = ap_write(AP_TAR, addr);
  if(ret == SWD_OK)
  {
    tar_cache = addr;
    tar_valid = 1;
  }
  return ret;
}

/* --------------------------------------------------------- connection --- */

static int line_reset_and_select_swd(void)
{
  static const uint8_t ones[7] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
  static const uint8_t jtag_to_swd[2] = { 0x9E, 0xE7 };
  static const uint8_t idle[1] = { 0x00 };

  swj_sequence(56, ones);
  swj_sequence(16, jtag_to_swd);
  swj_sequence(56, ones);
  return swj_sequence(8, idle);
}

static int power_up(void)
{
  uint32_t v, start;

  if(dp_write(DP_ABORT, ABORT_CLEAR_ALL) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  if(dp_write(DP_SELECT, 0) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  if(dp_write(DP_CTRL_STAT, CTRL_CSYSPWRUPREQ | CTRL_CDBGPWRUPREQ) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }

  start = swd_millis();
  do
  {
    if(dp_read(DP_CTRL_STAT, &v) != SWD_OK)
    {
      return SWD_ERR_ACK;
    }
    if((v & (CTRL_CSYSPWRUPACK | CTRL_CDBGPWRUPACK)) == (CTRL_CSYSPWRUPACK | CTRL_CDBGPWRUPACK))
    {
      break;
    }
  } while(swd_millis() - start < 100);

  if((v & (CTRL_CSYSPWRUPACK | CTRL_CDBGPWRUPACK)) != (CTRL_CSYSPWRUPACK | CTRL_CDBGPWRUPACK))
  {
    return SWD_ERR_TIMEOUT;
  }

  tar_valid = 0;
  return ap_write(AP_CSW, CSW_VALUE);
}

int swd_connect(uint32_t clock_hz, int under_reset)
{
  req[0] = ID_DAP_CONNECT;
  req[1] = DAP_PORT_SWD;
  dap(2);
  if(resp[1] != DAP_PORT_SWD)
  {
    return SWD_ERR_DAP;
  }

  req[0] = ID_DAP_SWJ_CLOCK;
  put32(&req[1], clock_hz);
  dap(5);

  req[0] = ID_DAP_TRANSFER_CONFIGURE;
  req[1] = 0;                            /* idle cycles */
  req[2] = 0xFF; req[3] = 0x00;          /* wait retries: 255 */
  req[4] = 0x00; req[5] = 0x00;          /* match retries */
  dap(6);

  req[0] = ID_DAP_SWD_CONFIGURE;
  req[1] = 0;                            /* 1 turnaround cycle, no data phase */
  dap(2);

  if(under_reset)
  {
    swj_pins(0, DAP_PIN_NRESET);
    delay_ms(20);
  }

  line_reset_and_select_swd();
  if(dp_read(DP_IDCODE, &dpidr) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  return power_up();
}

void swd_release_reset(void)
{
  swj_pins(DAP_PIN_NRESET, DAP_PIN_NRESET);
  delay_ms(5);
}

void swd_disconnect(void)
{
  /* release nRESET in case we connected under reset */
  swj_pins(DAP_PIN_NRESET, DAP_PIN_NRESET);
  req[0] = ID_DAP_DISCONNECT;
  dap(1);
  tar_valid = 0;
}

uint32_t swd_dpidr(void)
{
  return dpidr;
}

void swd_link_check_start(void)
{
  no_answer = 0;
}

int swd_link_lost(void)
{
  uint32_t v;

  /* DPIDR never waits or faults, so it reads back whenever the link works */
  return dp_read(DP_IDCODE, &v) != SWD_OK || v != dpidr || no_answer;
}

/* ------------------------------------------------------------- memory --- */

int swd_mem_write32(uint32_t addr, uint32_t value)
{
  if(set_tar(addr) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  tar_valid = 0;                         /* auto-increment moved it */
  return ap_write(AP_DRW, value);
}

int swd_mem_read32(uint32_t addr, uint32_t *value)
{
  uint8_t request = REQ_AP | REQ_READ | REQ_A(AP_DRW);

  if(set_tar(addr) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  tar_valid = 0;
  /* free-dap's DAP_Transfer handles the posted read (extra RDBUFF) itself */
  return transfer(request, value);
}

/* one block that does not cross a 1 kB boundary */
static int mem_block(uint32_t addr, uint8_t *buf, uint32_t words, int write)
{
  int n = 5;
  uint32_t i;

  if(set_tar(addr) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  tar_valid = 0;

  req[0] = ID_DAP_TRANSFER_BLOCK;
  req[1] = 0;
  req[2] = (uint8_t)words;
  req[3] = (uint8_t)(words >> 8);
  req[4] = write ? (REQ_AP | REQ_WRITE | REQ_A(AP_DRW)) : (REQ_AP | REQ_READ | REQ_A(AP_DRW));
  if(write)
  {
    memcpy(&req[n], buf, words * 4);
    n += words * 4;
  }
  dap(n);
  check_ack(resp[3]);

  if((resp[1] | (resp[2] << 8)) != words || resp[3] != DAP_TRANSFER_OK)
  {
    return SWD_ERR_ACK;
  }
  if(!write)
  {
    for(i = 0; i < words * 4; i++)
    {
      buf[i] = resp[4 + i];
    }
  }
  return SWD_OK;
}

static int mem_xfer(uint32_t addr, uint8_t *buf, uint32_t len, int write)
{
  while(len)
  {
    uint32_t chunk = 1024 - (addr & 0x3FF);

    if(chunk > len)
    {
      chunk = len;
    }
    if(mem_block(addr, buf, chunk / 4, write) != SWD_OK)
    {
      return SWD_ERR_ACK;
    }
    addr += chunk;
    buf += chunk;
    len -= chunk;
  }
  return SWD_OK;
}

int swd_mem_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
  return mem_xfer(addr, buf, len, 0);
}

int swd_mem_write(uint32_t addr, const uint8_t *buf, uint32_t len)
{
  return mem_xfer(addr, (uint8_t *)buf, len, 1);
}

/* --------------------------------------------------------------- core --- */

static int wait_halted(uint32_t timeout_ms)
{
  uint32_t v, start = swd_millis();

  do
  {
    if(swd_mem_read32(REG_DHCSR, &v) == SWD_OK && (v & S_HALT))
    {
      return SWD_OK;
    }
  } while(swd_millis() - start < timeout_ms);
  return SWD_ERR_TIMEOUT;
}

int swd_core_halt(void)
{
  if(swd_mem_write32(REG_DHCSR, DBGKEY | C_DEBUGEN | C_HALT) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  return wait_halted(100);
}

int swd_core_reset_halt(void)
{
  uint32_t demcr, v, start;

  if(swd_core_halt() != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  if(swd_mem_read32(REG_DEMCR, &demcr) != SWD_OK ||
     swd_mem_write32(REG_DEMCR, demcr | DEMCR_VC_CORERESET) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }

  /* the ap may nack while the system is in reset, errors are expected here */
  swd_mem_write32(REG_AIRCR, AIRCR_SYSRESETREQ);
  delay_ms(20);

  start = swd_millis();
  for(;;)
  {
    if(swd_mem_read32(REG_DHCSR, &v) == SWD_OK)
    {
      if((v & S_HALT) && !(v & S_RESET_ST))
      {
        break;
      }
    }
    else
    {
      /* sticky error after the reset: clear it and retry */
      dp_write(DP_ABORT, ABORT_CLEAR_ALL);
      power_up();
    }
    if(swd_millis() - start > 500)
    {
      return SWD_ERR_TIMEOUT;
    }
  }

  return swd_mem_write32(REG_DEMCR, demcr & ~DEMCR_VC_CORERESET);
}

int swd_core_reset_run(void)
{
  uint32_t demcr;

  if(swd_mem_read32(REG_DEMCR, &demcr) == SWD_OK)
  {
    swd_mem_write32(REG_DEMCR, demcr & ~DEMCR_VC_CORERESET);
  }
  /* drop debug control so the target runs freely after the reset */
  swd_mem_write32(REG_DHCSR, DBGKEY);
  swd_mem_write32(REG_AIRCR, AIRCR_SYSRESETREQ);
  delay_ms(10);
  return SWD_OK;
}

static int wait_regrdy(void)
{
  uint32_t v, start = swd_millis();

  do
  {
    if(swd_mem_read32(REG_DHCSR, &v) != SWD_OK)
    {
      return SWD_ERR_ACK;
    }
    if(v & S_REGRDY)
    {
      return SWD_OK;
    }
  } while(swd_millis() - start < 50);
  return SWD_ERR_TIMEOUT;
}

int swd_core_write_reg(uint32_t reg, uint32_t value)
{
  if(swd_mem_write32(REG_DCRDR, value) != SWD_OK ||
     swd_mem_write32(REG_DCRSR, DCRSR_REGWNR | reg) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  return wait_regrdy();
}

int swd_core_read_reg(uint32_t reg, uint32_t *value)
{
  if(swd_mem_write32(REG_DCRSR, reg) != SWD_OK || wait_regrdy() != SWD_OK)
  {
    return SWD_ERR_ACK;
  }
  return swd_mem_read32(REG_DCRDR, value);
}

int swd_call(uint32_t entry, uint32_t static_base, uint32_t stack_top, uint32_t return_addr,
             uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3,
             uint32_t timeout_ms, uint32_t *result)
{
  const uint32_t regs[][2] =
  {
    { CORE_REG_R0 + 0, r0 },
    { CORE_REG_R0 + 1, r1 },
    { CORE_REG_R0 + 2, r2 },
    { CORE_REG_R0 + 3, r3 },
    { CORE_REG_R9, static_base },
    { CORE_REG_SP, stack_top },
    { CORE_REG_LR, return_addr | 1 },    /* thumb */
    { CORE_REG_PC, entry & ~1UL },
    { CORE_REG_XPSR, 0x01000000 },       /* t bit */
  };
  uint32_t i;

  for(i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
  {
    if(swd_core_write_reg(regs[i][0], regs[i][1]) != SWD_OK)
    {
      return SWD_ERR_ACK;
    }
  }

  /* run with interrupts masked: the target's own vectors are not set up */
  if(swd_mem_write32(REG_DHCSR, DBGKEY | C_DEBUGEN | C_HALT | C_MASKINTS) != SWD_OK ||
     swd_mem_write32(REG_DHCSR, DBGKEY | C_DEBUGEN | C_MASKINTS) != SWD_OK)
  {
    return SWD_ERR_ACK;
  }

  if(wait_halted(timeout_ms) != SWD_OK)
  {
    swd_core_halt();
    return SWD_ERR_TIMEOUT;
  }
  return swd_core_read_reg(CORE_REG_R0, result);
}
