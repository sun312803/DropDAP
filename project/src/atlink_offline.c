/**
  **************************************************************************
  * @file     atlink_offline.c
  * @brief    offline programming: KEY1 programs the image stored on the
  *           DropDAP drive into the target with the drive's .FLM algorithm.
  *
  *           drive contents: one *.HEX (preferred) or *.BIN, optional
  *           CONFIG.INI (see README.TXT on the drive), and the algorithm:
  *           an *.FLM in the root is used as is. without one the chip is
  *           identified (table chips[]) and its algorithm is taken from
  *           the hidden library, or else from the folder FLM. algorithms
  *           for those chips are copied from the drive to the library at
  *           the start of every run.
  *
  *           target ram layout while the algorithm runs:
  *             ram_start + 0x00   bkpt #0 ; b .     return address of every call
  *             ram_start + 0x20   PrgCode, PrgData  (static base = PrgData)
  *             after the image    page buffer
  *             ram top            stack (>= 1 KB)
  *
  *           one pass over the image: pages are assembled in order, a sector
  *           is erased the first time a page in it is written, and every page
  *           is read back and compared right after ProgramPage.
  *
  *           leds: LED4 connected, LED5 blinks while running, LED6
  *           blinks fast while running. afterwards LED5 on = ok; LED4+LED5
  *           flashing N times in a loop = failed with OFFLINE_ERR_x == N.
  **************************************************************************
  */

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "at32f403a_407.h"
#include "atlink_offline.h"
#include "atlink_storage.h"
#include "atlink_swd.h"
#include "atlink_flm.h"

void atlink_app_log(const char *s);

#define ALGO_HEADER                      0x20
#define STACK_MIN                        0x400
#define PROG_BUF_MAX                     4096
#define MAX_SECTORS                      2048
#define HEX_LINE_MAX                     600
#define RAM_SIZE_DEFAULT                 0x2000

#define KEY1_DOWN()                      ((GPIOB->idt & GPIO_PINS_0) != 0)
#define LED4_SET(on)                     ((on) ? (GPIOA->clr = GPIO_PINS_0) : (GPIOA->scr = GPIO_PINS_0))
#define LED5_SET(on)                     ((on) ? (GPIOA->clr = GPIO_PINS_1) : (GPIOA->scr = GPIO_PINS_1))
#define LED6_SET(on)                     ((on) ? (GPIOB->clr = GPIO_PINS_6) : (GPIOB->scr = GPIO_PINS_6))

typedef struct
{
  uint32_t ram_start;
  uint32_t ram_size;                     /* 0: not set in CONFIG.INI */
  uint32_t bin_base;                     /* 0: flash start from the FLM */
  uint32_t swd_clock;
  int erase_chip;
  int verify;
  int reset_run;
} cfg_type;

typedef struct
{
  FIL *f;
  int hex;
  uint32_t bin_base;
  uint32_t bin_pos;
  uint32_t ext;                          /* hex extended address */
  uint8_t rec[255];
  uint32_t rec_addr, rec_len, rec_pos;
  int eof;
  /* buffered line reader: f_gets() reads one byte per f_read() call */
  uint8_t rbuf[512];
  uint32_t rlen, rpos;
} img_type;

static cfg_type cfg;
static flm_type flm;
static FIL f_algo, f_img;
static img_type img;
static uint8_t prog_buf[PROG_BUF_MAX];
static uint8_t chunk[256];
static uint8_t vbuf[PROG_BUF_MAX];
static uint8_t sector_map[MAX_SECTORS / 8];
static char line[HEX_LINE_MAX];
static char msg[160];

/* target ram layout */
static uint32_t bkpt_addr, algo_base, buf_addr, stack_top, prog_unit;

/* led state */
static volatile int running;
static int result = -1;                  /* -1: nothing to show */
static uint32_t result_t0;
static uint32_t total_bytes;
static uint32_t t_xfer;                  /* ms spent loading page buffers over swd */
static uint32_t t_erase, t_algo, t_verify;
static uint32_t n_erased;

/* writing 1 here over swd acts like a KEY1 press (bench testing) */
volatile uint32_t atlink_offline_trigger;

/* --------------------------------------------------------------- leds --- */

/* called by swd_millis(), i.e. continuously from every wait loop */
void swd_idle_hook(uint32_t now)
{
  if(running)
  {
    LED6_SET((now / 50) & 1);            /* 10 hz */
    LED5_SET((now / 100) & 1);           /* 5 hz */
  }
}

static void show_result(void)
{
  uint32_t t, period, n;

  if(result < 0 || running)
  {
    return;
  }
  if(result == OFFLINE_OK)
  {
    LED4_SET(0);
    LED5_SET(1);
    return;
  }
  /* N flashes of 200 ms on / 200 ms off, then a 1 s pause */
  n = (uint32_t)result;
  period = n * 400 + 1000;
  t = (swd_millis() - result_t0) % period;
  if(t < n * 400 && (t % 400) < 200)
  {
    LED4_SET(1);
    LED5_SET(1);
  }
  else
  {
    LED4_SET(0);
    LED5_SET(0);
  }
}

/* ------------------------------------------------------------- config --- */

static void cfg_defaults(void)
{
  cfg.ram_start = 0x20000000;
  cfg.ram_size = 0;
  cfg.bin_base = 0;
  cfg.swd_clock = 20000000;
  cfg.erase_chip = 0;
  cfg.verify = 1;
  cfg.reset_run = 1;
}

static char *trim(char *s)
{
  char *e;

  while(*s == ' ' || *s == '\t')
  {
    s++;
  }
  e = s + strlen(s);
  while(e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
  {
    *--e = '\0';
  }
  return s;
}

static void cfg_load(void)
{
  FIL f;

  cfg_defaults();
  if(f_open(&f, "CONFIG.INI", FA_READ) != FR_OK)
  {
    return;
  }
  while(f_gets(line, sizeof(line), &f))
  {
    char *eq, *key, *val;

    key = trim(line);
    if(*key == '#' || *key == ';' || *key == '[' || (eq = strchr(key, '=')) == NULL)
    {
      continue;
    }
    *eq = '\0';
    key = trim(key);
    val = trim(eq + 1);

    if(strcmp(key, "ram_start") == 0)
      cfg.ram_start = strtoul(val, NULL, 0);
    else if(strcmp(key, "ram_size") == 0)
      cfg.ram_size = strtoul(val, NULL, 0);
    else if(strcmp(key, "bin_base") == 0)
      cfg.bin_base = strtoul(val, NULL, 0);
    else if(strcmp(key, "swd_clock") == 0)
      cfg.swd_clock = strtoul(val, NULL, 0);
    else if(strcmp(key, "erase") == 0)
      cfg.erase_chip = (strcmp(val, "chip") == 0);
    else if(strcmp(key, "verify") == 0)
      cfg.verify = atoi(val);
    else if(strcmp(key, "reset_run") == 0)
      cfg.reset_run = atoi(val);
  }
  f_close(&f);
}

/* first file matching the pattern (8.3 names) */
static int find_file(const char *pattern, char *name)
{
  DIR dir;
  FILINFO fno;

  if(f_findfirst(&dir, &fno, "", pattern) == FR_OK && fno.fname[0])
  {
    strcpy(name, fno.fname);
    f_closedir(&dir);
    return 0;
  }
  f_closedir(&dir);
  return -1;
}

/* -------------------------------------------------------------- image --- */

static int hexnib(char c)
{
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  if(c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

static void img_open(FIL *f, int hex, uint32_t bin_base)
{
  memset(&img, 0, sizeof(img));
  img.f = f;
  img.hex = hex;
  img.bin_base = bin_base;
  f_lseek(f, 0);
}

/* one text line into line[], without the line end; NULL at end of file */
static char *img_gets(void)
{
  uint32_t n = 0;

  for(;;)
  {
    if(img.rpos >= img.rlen)
    {
      UINT br;
      if(f_read(img.f, img.rbuf, sizeof(img.rbuf), &br) != FR_OK || br == 0)
      {
        break;
      }
      img.rlen = br;
      img.rpos = 0;
    }
    char c = (char)img.rbuf[img.rpos++];
    if(c == '\n')
    {
      line[n] = '\0';
      return line;
    }
    if(n < sizeof(line) - 1)
    {
      line[n++] = c;
    }
  }
  if(n == 0)
  {
    return NULL;
  }
  line[n] = '\0';
  return line;
}

/* next hex data record into img.rec; 0 = got one, 1 = end, <0 = bad file */
static int hex_next_record(void)
{
  uint8_t b[260];
  char *p;
  int n, i, hi, lo;
  uint8_t sum = 0;

  for(;;)
  {
    if(img.eof || img_gets() == NULL)
    {
      return 1;
    }
    p = trim(line);
    if(*p == '\0')
    {
      continue;
    }
    if(*p++ != ':')
    {
      return -1;
    }
    for(n = 0; p[0] && p[1]; n++, p += 2)
    {
      hi = hexnib(p[0]);
      lo = hexnib(p[1]);
      if(hi < 0 || lo < 0 || n >= (int)sizeof(b))
      {
        return -1;
      }
      b[n] = (uint8_t)(hi << 4 | lo);
      sum += b[n];
    }
    if(n < 5 || b[0] + 5 != n || sum != 0)
    {
      return -1;
    }

    switch(b[3])
    {
      case 0x00:
        img.rec_addr = img.ext + ((uint32_t)b[1] << 8 | b[2]);
        img.rec_len = b[0];
        img.rec_pos = 0;
        for(i = 0; i < b[0]; i++)
        {
          img.rec[i] = b[4 + i];
        }
        if(img.rec_len)
        {
          return 0;
        }
        break;
      case 0x01:
        img.eof = 1;
        return 1;
      case 0x02:
        img.ext = ((uint32_t)b[4] << 8 | b[5]) << 4;
        break;
      case 0x04:
        img.ext = ((uint32_t)b[4] << 8 | b[5]) << 16;
        break;
      case 0x03:
      case 0x05:
        break;                           /* start address: not needed */
      default:
        return -1;
    }
  }
}

/* next contiguous piece of the image; returns its length, 0 at the end, <0 on error */
static int img_next(uint32_t *addr, uint8_t *buf, uint32_t max)
{
  uint32_t n;

  if(!img.hex)
  {
    UINT br;
    if(f_read(img.f, buf, max, &br) != FR_OK)
    {
      return -1;
    }
    *addr = img.bin_base + img.bin_pos;
    img.bin_pos += br;
    return (int)br;
  }

  if(img.rec_pos >= img.rec_len)
  {
    int r = hex_next_record();
    if(r != 0)
    {
      return (r > 0) ? 0 : -1;
    }
  }
  n = img.rec_len - img.rec_pos;
  if(n > max)
  {
    n = max;
  }
  memcpy(buf, &img.rec[img.rec_pos], n);
  *addr = img.rec_addr + img.rec_pos;
  img.rec_pos += n;
  return (int)n;
}

/* ------------------------------------------------------------ sectors --- */

static int sector_index(uint32_t addr, uint32_t *start, uint32_t *size)
{
  uint32_t off = addr - flm.dev_addr, idx = 0, i, run_end;

  if(addr < flm.dev_addr || off >= flm.dev_size)
  {
    return -1;
  }
  for(i = 0; i < flm.n_runs; i++)
  {
    run_end = (i + 1 < flm.n_runs) ? flm.runs[i + 1].addr : flm.dev_size;
    if(off < run_end)
    {
      uint32_t k = (off - flm.runs[i].addr) / flm.runs[i].size;
      *start = flm.dev_addr + flm.runs[i].addr + k * flm.runs[i].size;
      *size = flm.runs[i].size;
      return (int)(idx + k);
    }
    idx += (run_end - flm.runs[i].addr) / flm.runs[i].size;
  }
  return -1;
}

static uint32_t sector_count(void)
{
  uint32_t i, n = 0, run_end;

  for(i = 0; i < flm.n_runs; i++)
  {
    run_end = (i + 1 < flm.n_runs) ? flm.runs[i + 1].addr : flm.dev_size;
    n += (run_end - flm.runs[i].addr) / flm.runs[i].size;
  }
  return n;
}

/* ---------------------------------------------------------- algorithm --- */

static int algo_call(uint32_t fn, uint32_t r0, uint32_t r1, uint32_t r2, uint32_t timeout, uint32_t *ret)
{
  if(fn == FLM_NO_FUNC)
  {
    *ret = 0;
    return 0;
  }
  return swd_call(algo_base + fn, algo_base + flm.static_base, stack_top, bkpt_addr,
                  r0, r1, r2, 0, timeout, ret);
}

static int setup_ram_layout(void)
{
  uint32_t avail;

  bkpt_addr = cfg.ram_start;
  algo_base = cfg.ram_start + ALGO_HEADER;
  buf_addr = (algo_base + flm.image_size + 7) & ~7UL;
  stack_top = (cfg.ram_start + cfg.ram_size) & ~7UL;

  if(stack_top < buf_addr + STACK_MIN + 256)
  {
    return -1;
  }
  avail = stack_top - STACK_MIN - buf_addr;

  prog_unit = flm.page_size;
  if(prog_unit > PROG_BUF_MAX)
  {
    prog_unit = PROG_BUF_MAX;
  }
  if(prog_unit > avail)
  {
    prog_unit = avail & ~0xFFUL;
  }
  return (prog_unit >= 4 && (prog_unit & 3) == 0) ? 0 : -1;
}

static int load_algorithm(void)
{
  /* bkpt #0 (0xbe00) followed by b . (0xe7fe) */
  if(swd_mem_write32(bkpt_addr, 0xE7FEBE00) != SWD_OK)
  {
    return -1;
  }
  return flm_load(&f_algo, &flm, algo_base);
}

/* --------------------------------------------------------------- steps --- */

static int op_init(uint32_t fnc)
{
  uint32_t ret;

  if(algo_call(flm.init, flm.dev_addr, 0, fnc, 1000, &ret) != 0 || ret != 0)
  {
    return OFFLINE_ERR_ALGO;
  }
  return OFFLINE_OK;
}

static void op_uninit(uint32_t fnc)
{
  uint32_t ret;

  algo_call(flm.uninit, fnc, 0, 0, 1000, &ret);
}

static int erase_all(void)
{
  uint32_t ret, t = swd_millis();
  int err;

  if(flm.erase_chip == FLM_NO_FUNC)
  {
    return OFFLINE_ERR_ERASE;
  }
  if((err = op_init(1)) != OFFLINE_OK)
  {
    return err;
  }
  if(algo_call(flm.erase_chip, 0, 0, 0, 120000, &ret) != 0 || ret != 0)
  {
    return OFFLINE_ERR_ERASE;
  }
  op_uninit(1);
  n_erased = sector_count();
  memset(sector_map, 0xFF, sizeof(sector_map));
  t_erase += swd_millis() - t;
  return OFFLINE_OK;
}

/* erase every not yet erased sector overlapping [addr, addr+len); the
   algorithm is in "program" mode (Init fnc 2) on entry and on exit */
static int ensure_erased(uint32_t addr, uint32_t len)
{
  uint32_t start, size, ret, end = addr + len, t = swd_millis();
  int idx, switched = 0, err = OFFLINE_OK;

  while(addr < end)
  {
    idx = sector_index(addr, &start, &size);
    if(idx < 0 || idx >= MAX_SECTORS)
    {
      return OFFLINE_ERR_IMAGE;
    }
    if(!(sector_map[idx / 8] & (1 << (idx % 8))))
    {
      if(!switched)
      {
        op_uninit(2);
        if((err = op_init(1)) != OFFLINE_OK)
        {
          return err;
        }
        switched = 1;
      }
      if(algo_call(flm.erase_sector, start, 0, 0, flm.to_erase * 2 + 2000, &ret) != 0 || ret != 0)
      {
        snprintf(msg, sizeof(msg), "erase 0x%08lX failed", (unsigned long)start);
        atlink_app_log(msg);
        return OFFLINE_ERR_ERASE;
      }
      sector_map[idx / 8] |= (uint8_t)(1 << (idx % 8));
      n_erased++;
    }
    addr = start + size;
  }
  if(switched)
  {
    op_uninit(1);
    err = op_init(2);
  }
  t_erase += swd_millis() - t;
  return err;
}

static int flush_page(uint32_t page)
{
  uint32_t ret, t;
  int err;

  if((err = ensure_erased(page, prog_unit)) != OFFLINE_OK)
  {
    return err;
  }

  t = swd_millis();
  if(swd_mem_write(buf_addr, prog_buf, prog_unit) != SWD_OK)
  {
    return OFFLINE_ERR_PROGRAM;
  }
  t_xfer += swd_millis() - t;

  t = swd_millis();
  if(algo_call(flm.program_page, page, prog_unit, buf_addr, flm.to_prog * 8 + 1000, &ret) != 0 || ret != 0)
  {
    snprintf(msg, sizeof(msg), "program 0x%08lX failed", (unsigned long)page);
    atlink_app_log(msg);
    return OFFLINE_ERR_PROGRAM;
  }
  t_algo += swd_millis() - t;
  total_bytes += prog_unit;

  if(cfg.verify)
  {
    /* the whole page, fill included, must read back as written */
    t = swd_millis();
    if(swd_mem_read(page, vbuf, prog_unit) != SWD_OK || memcmp(vbuf, prog_buf, prog_unit) != 0)
    {
      snprintf(msg, sizeof(msg), "verify 0x%08lX failed", (unsigned long)page);
      atlink_app_log(msg);
      return OFFLINE_ERR_VERIFY;
    }
    t_verify += swd_millis() - t;
  }
  return OFFLINE_OK;
}

static int step_program(void)
{
  uint32_t addr, page, cur = 0, off, k;
  int n, have = 0, err;
  uint8_t *p;

  n_erased = 0;
  memset(sector_map, 0, sizeof(sector_map));
  if(sector_count() > MAX_SECTORS || flm.erase_sector == FLM_NO_FUNC)
  {
    cfg.erase_chip = 1;
  }
  if(cfg.erase_chip && (err = erase_all()) != OFFLINE_OK)
  {
    return err;
  }
  if((err = op_init(2)) != OFFLINE_OK)
  {
    return err;
  }

  img_open(&f_img, img.hex, img.bin_base);
  while((n = img_next(&addr, chunk, sizeof(chunk))) > 0)
  {
    if(addr < flm.dev_addr || addr + (uint32_t)n - flm.dev_addr > flm.dev_size)
    {
      snprintf(msg, sizeof(msg), "data at 0x%08lX outside %s", (unsigned long)addr, flm.dev_name);
      atlink_app_log(msg);
      return OFFLINE_ERR_IMAGE;
    }
    p = chunk;
    while(n > 0)
    {
      page = flm.dev_addr + ((addr - flm.dev_addr) / prog_unit) * prog_unit;
      if(!have || page != cur)
      {
        if(have)
        {
          /* pages are written once: the image must be in ascending order */
          if(page < cur)
          {
            atlink_app_log("hex records not in ascending order");
            return OFFLINE_ERR_IMAGE;
          }
          if((err = flush_page(cur)) != OFFLINE_OK)
          {
            return err;
          }
        }
        cur = page;
        have = 1;
        memset(prog_buf, flm.empty, prog_unit);
      }
      off = addr - page;
      k = prog_unit - off;
      if(k > (uint32_t)n)
      {
        k = (uint32_t)n;
      }
      memcpy(prog_buf + off, p, k);
      addr += k;
      p += k;
      n -= (int)k;
    }
  }
  if(n < 0)
  {
    return OFFLINE_ERR_IMAGE;
  }
  if(have && (err = flush_page(cur)) != OFFLINE_OK)
  {
    return err;
  }
  op_uninit(2);
  return OFFLINE_OK;
}

static int connect_target(void)
{
  if(swd_connect(cfg.swd_clock, 0) == SWD_OK && swd_core_reset_halt() == SWD_OK)
  {
    return 0;
  }
  /* firmware may have disabled the swd pins: try again with nRESET held low */
  swd_disconnect();
  if(swd_connect(cfg.swd_clock, 1) != SWD_OK)
  {
    return -1;
  }
  swd_release_reset();
  return (swd_core_reset_halt() == SWD_OK) ? 0 : -1;
}

/* -------------------------------------------------------- chip detection --- */

#define REG_CPUID                        0xE000ED00
#define REG_DBGMCU_IDCODE                0xE0042000
#define REG_DBGMCU_IDCODE_H7             0x5C001000
#define CPU_CORTEX_M3                    0xC23
#define CPU_CORTEX_M4                    0xC24
#define CPU_CORTEX_M7                    0xC27

/* one line per chip id and flash size range. algo is the device name inside
   the .FLM, so the file may have any name. */
typedef struct
{
  uint16_t dev_id;                       /* DBGMCU_IDCODE[11:0] */
  uint16_t cpu;                          /* CPUID part number */
  uint32_t size_reg;                     /* 16-bit flash size in kB */
  uint16_t min_kb, max_kb;
  uint16_t ram_size;                     /* 0: RAM_SIZE_DEFAULT fits */
  const char *family;                    /* for the log */
  const char *dir;
  const char *algo;
  const char *file;                      /* usual file name, for the log */
} chip_type;

static const chip_type chips[] =
{
  /* low density parts have as little as 6 kB of ram */
  { 0x412, CPU_CORTEX_M3, 0x1FFFF7E0,  16,   32, 0x1800, "STM32F103 low density",
    "FLM/STM32F1", "STM32F10x Med-density Flash",  "STM32F10x_128.FLM" },
  { 0x410, CPU_CORTEX_M3, 0x1FFFF7E0,  64,  128, 0, "STM32F103 medium density",
    "FLM/STM32F1", "STM32F10x Med-density Flash",  "STM32F10x_128.FLM" },
  { 0x414, CPU_CORTEX_M3, 0x1FFFF7E0, 256,  512, 0, "STM32F103 high density",
    "FLM/STM32F1", "STM32F10x High-density Flash", "STM32F10x_512.FLM" },
  { 0x430, CPU_CORTEX_M3, 0x1FFFF7E0, 768, 1024, 0, "STM32F103 xl density",
    "FLM/STM32F1", "STM32F10x XL-density Flash",   "STM32F10x_1024.FLM" },
  { 0x413, CPU_CORTEX_M4, 0x1FFF7A22, 512,  512, 0, "STM32F405/407",
    "FLM/STM32F4", "STM32F4xx 512kB Flash",        "STM32F4xx_512.FLM" },
  { 0x413, CPU_CORTEX_M4, 0x1FFF7A22, 1024, 1024, 0, "STM32F405/407",
    "FLM/STM32F4", "STM32F4xx 1MB Flash",          "STM32F4xx_1024.FLM" },
  { 0x435, CPU_CORTEX_M4, 0x1FFF75E0, 128,  128, 0, "STM32L43x",
    "FLM/STM32L4", "STM32L4xx 128 KB Flash",       "STM32L4xx_128.FLM" },
  { 0x435, CPU_CORTEX_M4, 0x1FFF75E0, 256,  256, 0, "STM32L43x",
    "FLM/STM32L4", "STM32L4xx 256 KB Flash",       "STM32L4xx_256.FLM" },
  { 0x483, CPU_CORTEX_M7, 0x1FF1E880, 512, 1024, 0, "STM32H72x/73x",
    "FLM/STM32H7", "STM32H72x-73x_1024",           "STM32H72x-73x_1024.FLM" },
};

/* open the .FLM with this device name into f_algo */
static int open_algo_by_name(const char *dir_name, const char *dev_name)
{
  DIR dir;
  FILINFO fno;
  FRESULT res;
  char path[32], name[32];

  for(res = f_findfirst(&dir, &fno, dir_name, "*.FLM"); res == FR_OK && fno.fname[0];
      res = f_findnext(&dir, &fno))
  {
    snprintf(path, sizeof(path), "%s/%s", dir_name, fno.fname);
    if(f_open(&f_algo, path, FA_READ) != FR_OK)
    {
      continue;
    }
    if(flm_read_name(&f_algo, name, sizeof(name)) == 0 && strcmp(name, dev_name) == 0)
    {
      f_closedir(&dir);
      return 0;
    }
    f_close(&f_algo);
  }
  f_closedir(&dir);
  return -1;
}

/* ------------------------------------------------------ algorithm library --- */

/* the library is a flat directory of L000.FLM, L001.FLM ... on the hidden
   drive, one file per device name */
#define LIB_ALGO_MAX                     (128 * 1024)
#define LIB_FILES_MAX                    64

static FIL f_lib;
static uint8_t copy_buf[2][512];

/* only algorithms the chip table can select are worth hiding */
static int is_auto_algo(const char *dev_name)
{
  uint32_t i;

  for(i = 0; i < sizeof(chips) / sizeof(chips[0]); i++)
  {
    if(strcmp(chips[i].algo, dev_name) == 0)
    {
      return 1;
    }
  }
  return 0;
}

/* find the library file for this device name, or else a free file name.
   returns 1 found, 0 free name, -1 library full */
static int lib_lookup(const char *dev_name, char *path, uint32_t size)
{
  char name[32], free_path[16] = "";
  uint32_t i;

  for(i = 0; i < LIB_FILES_MAX; i++)
  {
    snprintf(path, size, ATLINK_LIB_DRIVE "L%03lu.FLM", (unsigned long)i);
    if(f_open(&f_lib, path, FA_READ) != FR_OK)
    {
      if(!free_path[0])
      {
        strcpy(free_path, path);
      }
      continue;
    }
    if(flm_read_name(&f_lib, name, sizeof(name)) == 0 && strcmp(name, dev_name) == 0)
    {
      f_close(&f_lib);
      return 1;
    }
    f_close(&f_lib);
  }
  strcpy(path, free_path);
  return free_path[0] ? 0 : -1;
}

/* 1 if the open file src has the same contents as path */
static int same_contents(FIL *src, const char *path)
{
  UINT n1 = 0, n2 = 0;
  int same;

  if(f_open(&f_lib, path, FA_READ) != FR_OK)
  {
    return 0;
  }
  same = (f_size(src) == f_size(&f_lib)) && f_lseek(src, 0) == FR_OK;
  while(same)
  {
    if(f_read(src, copy_buf[0], sizeof(copy_buf[0]), &n1) != FR_OK ||
       f_read(&f_lib, copy_buf[1], sizeof(copy_buf[1]), &n2) != FR_OK ||
       n1 != n2 || memcmp(copy_buf[0], copy_buf[1], n1) != 0)
    {
      same = 0;
    }
    if(n1 < sizeof(copy_buf[0]))
    {
      break;
    }
  }
  f_close(&f_lib);
  return same;
}

/* save one .FLM of the drive in the library */
static void lib_import_file(const char *path)
{
  static const char tmp[] = ATLINK_LIB_DRIVE "NEW.TMP";
  char dev_name[32], dst[16];
  UINT n, bw;
  int found, ok;

  if(f_open(&f_algo, path, FA_READ) != FR_OK)
  {
    return;
  }
  if(f_size(&f_algo) > LIB_ALGO_MAX ||
     flm_read_name(&f_algo, dev_name, sizeof(dev_name)) != 0 || !is_auto_algo(dev_name))
  {
    f_close(&f_algo);
    return;
  }
  found = lib_lookup(dev_name, dst, sizeof(dst));
  if(found == 1 && same_contents(&f_algo, dst))
  {
    f_close(&f_algo);
    return;
  }

  /* complete the copy under another name first: losing power must not leave
     half an algorithm behind */
  ok = 0;
  if(found >= 0 && f_lseek(&f_algo, 0) == FR_OK &&
     f_open(&f_lib, tmp, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK)
  {
    ok = 1;
    do
    {
      if(f_read(&f_algo, copy_buf[0], sizeof(copy_buf[0]), &n) != FR_OK ||
         f_write(&f_lib, copy_buf[0], n, &bw) != FR_OK || bw != n)
      {
        ok = 0;
      }
    } while(ok && n == sizeof(copy_buf[0]));
    ok = (f_close(&f_lib) == FR_OK) && ok && same_contents(&f_algo, tmp);
    if(ok)
    {
      if(found == 1)
      {
        f_unlink(dst);
      }
      ok = (f_rename(tmp, dst) == FR_OK);
    }
    else
    {
      f_unlink(tmp);
    }
  }
  f_close(&f_algo);

  snprintf(msg, sizeof(msg), ok ? "%s saved in the hidden library" :
           "%s NOT saved in the hidden library", dev_name);
  atlink_app_log(msg);
}

/* import every .FLM in one directory of the drive, "" is the root */
static void lib_import_dir(const char *dir_name)
{
  DIR dir;
  FILINFO fno;
  FRESULT res;
  char path[32];

  for(res = f_findfirst(&dir, &fno, dir_name, "*.FLM"); res == FR_OK && fno.fname[0];
      res = f_findnext(&dir, &fno))
  {
    snprintf(path, sizeof(path), "%s/%s", dir_name, fno.fname);
    lib_import_file(path);
  }
  f_closedir(&dir);
}

static void lib_import(void)
{
  uint32_t i;

  if(!atlink_storage_has_lib())
  {
    return;
  }
  lib_import_dir("");
  lib_import_dir("FLM");
  /* the folders the chip table knows, same ones are adjacent */
  for(i = 0; i < sizeof(chips) / sizeof(chips[0]); i++)
  {
    if(i == 0 || strcmp(chips[i].dir, chips[i - 1].dir) != 0)
    {
      lib_import_dir(chips[i].dir);
    }
  }
}

/* open the library's algorithm for this device name into f_algo */
static int lib_open(const char *dev_name)
{
  char path[16];

  if(!atlink_storage_has_lib() || lib_lookup(dev_name, path, sizeof(path)) != 1)
  {
    return -1;
  }
  return (f_open(&f_algo, path, FA_READ) == FR_OK) ? 0 : -1;
}

/* identify the halted target and load the matching .FLM description */
static int auto_select(void)
{
  uint32_t cpuid, idcode, val, dev_id, cpu, kb = 0, i;
  const chip_type *c = NULL;

  if(swd_mem_read32(REG_CPUID, &cpuid) != SWD_OK)
  {
    atlink_app_log("chip id not readable");
    return OFFLINE_ERR_DETECT;
  }
  cpu = (cpuid >> 4) & 0xFFF;
  if((cpu != CPU_CORTEX_M3 && cpu != CPU_CORTEX_M4 && cpu != CPU_CORTEX_M7) ||
     swd_mem_read32((cpu == CPU_CORTEX_M7) ? REG_DBGMCU_IDCODE_H7 : REG_DBGMCU_IDCODE, &idcode) != SWD_OK)
  {
    snprintf(msg, sizeof(msg), "unknown chip, cpuid 0x%08lX: put its .FLM in the root", (unsigned long)cpuid);
    atlink_app_log(msg);
    return OFFLINE_ERR_DETECT;
  }
  dev_id = idcode & 0xFFF;

  for(i = 0; i < sizeof(chips) / sizeof(chips[0]); i++)
  {
    if(chips[i].dev_id != dev_id || chips[i].cpu != cpu)
    {
      continue;
    }
    if(swd_mem_read32(chips[i].size_reg & ~3UL, &val) != SWD_OK)
    {
      break;
    }
    kb = (val >> ((chips[i].size_reg & 2) * 8)) & 0xFFFF;
    if(kb >= chips[i].min_kb && kb <= chips[i].max_kb)
    {
      c = &chips[i];
      break;
    }
  }
  if(c == NULL)
  {
    snprintf(msg, sizeof(msg), "unknown chip, cpuid 0x%08lX id 0x%08lX flash %lu KB: put its .FLM in the root",
             (unsigned long)cpuid, (unsigned long)idcode, (unsigned long)kb);
    atlink_app_log(msg);
    return OFFLINE_ERR_DETECT;
  }
  snprintf(msg, sizeof(msg), "detected %s, %lu KB flash", c->family, (unsigned long)kb);
  atlink_app_log(msg);

  if(lib_open(c->algo) != 0 && open_algo_by_name(c->dir, c->algo) != 0 && open_algo_by_name("FLM", c->algo) != 0)
  {
    snprintf(msg, sizeof(msg), "%s missing in %s", c->file, c->dir);
    atlink_app_log(msg);
    return OFFLINE_ERR_FILES;
  }
  if(flm_parse(&f_algo, &flm) != 0)
  {
    atlink_app_log("FLM parse failed");
    return OFFLINE_ERR_FLM;
  }

  /* the algorithm may cover more flash than this chip has */
  if(flm.dev_size > kb * 1024)
  {
    flm.dev_size = kb * 1024;
    while(flm.n_runs > 1 && flm.runs[flm.n_runs - 1].addr >= flm.dev_size)
    {
      flm.n_runs--;
    }
  }
  if(cfg.ram_size == 0)
  {
    cfg.ram_size = c->ram_size;
  }
  return OFFLINE_OK;
}

/* ---------------------------------------------------------------- run --- */

static int offline_run(void)
{
  char algo_name[13], img_name[13];
  uint32_t t0 = swd_millis(), t1;
  int err, hex = 1, automatic;

  total_bytes = 0;
  t_xfer = t_erase = t_algo = t_verify = 0;

  if(atlink_storage_mount() != FR_OK)
  {
    atlink_app_log("drive not mounted");
    return OFFLINE_ERR_FILES;
  }
  cfg_load();

  if(find_file("*.HEX", img_name) != 0)
  {
    hex = 0;
    if(find_file("*.BIN", img_name) != 0)
    {
      atlink_app_log("no .HEX / .BIN on the drive");
      return OFFLINE_ERR_FILES;
    }
  }
  if(f_open(&f_img, img_name, FA_READ) != FR_OK)
  {
    return OFFLINE_ERR_FILES;
  }

  lib_import();

  /* an .FLM in the root always wins, otherwise the chip selects one */
  automatic = (find_file("*.FLM", algo_name) != 0);
  if(!automatic && (f_open(&f_algo, algo_name, FA_READ) != FR_OK || flm_parse(&f_algo, &flm) != 0))
  {
    atlink_app_log("FLM parse failed");
    return OFFLINE_ERR_FLM;
  }

  if(connect_target() != 0)
  {
    atlink_app_log("target not responding on swd");
    return OFFLINE_ERR_CONNECT;
  }
  /* bad answers during the reset above are normal, from here on they are not */
  swd_link_check_start();
  snprintf(msg, sizeof(msg), "connected, dpidr 0x%08lX", (unsigned long)swd_dpidr());
  atlink_app_log(msg);

  if(automatic && (err = auto_select()) != OFFLINE_OK)
  {
    return err;
  }
  if(cfg.ram_size == 0)
  {
    cfg.ram_size = RAM_SIZE_DEFAULT;
  }
  img.hex = hex;
  img.bin_base = cfg.bin_base ? cfg.bin_base : flm.dev_addr;

  snprintf(msg, sizeof(msg), "%s -> %s (%s), ram 0x%08lX+0x%lX",
           img_name, flm.dev_name, automatic ? "auto" : algo_name,
           (unsigned long)cfg.ram_start, (unsigned long)cfg.ram_size);
  atlink_app_log(msg);

  if(setup_ram_layout() != 0)
  {
    atlink_app_log("target ram too small for the algorithm (ram_size)");
    return OFFLINE_ERR_ALGO;
  }

  if(load_algorithm() != 0)
  {
    return OFFLINE_ERR_ALGO;
  }
  t1 = swd_millis();
  if((err = step_program()) != OFFLINE_OK)
  {
    return err;
  }
  if(cfg.reset_run)
  {
    swd_core_reset_run();
  }

  snprintf(msg, sizeof(msg), "OK: %lu bytes, %lu sectors, %lu ms (setup %lu, erase %lu, xfer %lu, program %lu, verify %lu)",
           (unsigned long)total_bytes, (unsigned long)n_erased, (unsigned long)(swd_millis() - t0),
           (unsigned long)(t1 - t0), (unsigned long)t_erase, (unsigned long)t_xfer,
           (unsigned long)t_algo, (unsigned long)t_verify);
  atlink_app_log(msg);
  return OFFLINE_OK;
}

void atlink_offline_init(void)
{
  gpio_init_type gpio_init_struct;

  gpio_default_para_init(&gpio_init_struct);

  /* KEY1: PB0, active high, 10k pull-down on the board */
  gpio_init_struct.gpio_mode = GPIO_MODE_INPUT;
  gpio_init_struct.gpio_pull = GPIO_PULL_NONE;
  gpio_init_struct.gpio_pins = GPIO_PINS_0;
  gpio_init(GPIOB, &gpio_init_struct);

  /* LED6: PB6, active low */
  LED6_SET(0);
  gpio_init_struct.gpio_mode = GPIO_MODE_OUTPUT;
  gpio_init_struct.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
  gpio_init_struct.gpio_drive_strength = GPIO_DRIVE_STRENGTH_MODERATE;
  gpio_init_struct.gpio_pins = GPIO_PINS_6;
  gpio_init(GPIOB, &gpio_init_struct);
}

/* the usb dap interface took over the leds */
void atlink_offline_clear_result(void)
{
  result = -1;
}

void atlink_offline_task(void)
{
  static uint32_t down_since;
  static int armed = 1;
  uint32_t now = swd_millis();

  if(!KEY1_DOWN())
  {
    down_since = now;
    armed = 1;
  }
  else if(armed && now - down_since >= 30)
  {
    armed = 0;
    atlink_offline_trigger = 1;
  }

  if(atlink_offline_trigger)
  {
    atlink_offline_trigger = 0;

    atlink_app_log("---- offline programming ----");
    running = 1;
    LED4_SET(1);
    result = offline_run();
    if((result == OFFLINE_ERR_ALGO || result == OFFLINE_ERR_ERASE ||
        result == OFFLINE_ERR_PROGRAM || result == OFFLINE_ERR_VERIFY ||
        result == OFFLINE_ERR_DETECT) && swd_link_lost())
    {
      atlink_app_log("target connection lost: check SWDIO, SWCLK, GND and target power");
      result = OFFLINE_ERR_CONNECT;
    }
    running = 0;

    f_close(&f_algo);
    f_close(&f_img);
    atlink_storage_unmount();
    swd_disconnect();
    LED6_SET(0);
    result_t0 = swd_millis();

    if(result != OFFLINE_OK)
    {
      snprintf(msg, sizeof(msg), "FAILED, error %d", result);
      atlink_app_log(msg);
    }
  }

  show_result();
}
