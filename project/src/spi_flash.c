/**
  **************************************************************************
  * @file     spi_flash.c
  * @brief    w25q128 driver on spi1 (PA4 cs, PA5 sck, PA6 miso, PA7 mosi)
  **************************************************************************
  */

#include <string.h>
#include "at32f403a_407.h"
#include "spi_flash.h"

/* byte loops run for every msc block: keep them fast in the -O0 debug build */
#pragma GCC optimize ("O2")

#define CMD_WRITE_ENABLE                 0x06
#define CMD_READ_SR1                     0x05
#define CMD_PAGE_PROGRAM                 0x02
#define CMD_READ_DATA                    0x03
#define CMD_SECTOR_ERASE                 0x20
#define CMD_BLOCK_ERASE_64K              0xD8
#define CMD_JEDEC_ID                     0x9F
#define CMD_RELEASE_POWER_DOWN           0xAB

#define SR1_BUSY                         0x01

#define CS_LOW()                         (GPIOA->clr = GPIO_PINS_4)
/* the w25q128 needs cs high for at least 50 ns between commands. optimised
   code would pull it low again after ~10 ns: the flash then misses the end of
   the command and wait_busy() never returns. */
#define CS_HIGH()                        do { GPIOA->scr = GPIO_PINS_4; cs_high_delay(); } while(0)

static uint8_t sector_cache[SPI_FLASH_SECTOR_SIZE];
static uint32_t lock_nesting;

/* > 100 ns at 240 mhz, whatever the optimisation level */
static void cs_high_delay(void)
{
  for(volatile int i = 0; i < 8; i++);
}

static uint8_t spi_xfer(uint8_t out)
{
  while((SPI1->sts & SPI_I2S_TDBE_FLAG) == 0);
  SPI1->dt = out;
  while((SPI1->sts & SPI_I2S_RDBF_FLAG) == 0);
  return (uint8_t)SPI1->dt;
}

static void send_addr(uint8_t cmd, uint32_t addr)
{
  spi_xfer(cmd);
  spi_xfer((uint8_t)(addr >> 16));
  spi_xfer((uint8_t)(addr >> 8));
  spi_xfer((uint8_t)addr);
}

static void wait_busy(void)
{
  CS_LOW();
  spi_xfer(CMD_READ_SR1);
  while(spi_xfer(0xFF) & SR1_BUSY);
  CS_HIGH();
}

static void write_enable(void)
{
  CS_LOW();
  spi_xfer(CMD_WRITE_ENABLE);
  CS_HIGH();
}

static void erase_sector(uint32_t addr)
{
  write_enable();
  CS_LOW();
  send_addr(CMD_SECTOR_ERASE, addr);
  CS_HIGH();
  wait_busy();
}

/* program within one 256-byte page */
static void program_page(uint32_t addr, const uint8_t *buf, uint32_t len)
{
  write_enable();
  CS_LOW();
  send_addr(CMD_PAGE_PROGRAM, addr);
  while(len--)
  {
    spi_xfer(*buf++);
  }
  CS_HIGH();
  wait_busy();
}

uint32_t spi_flash_jedec_id(void)
{
  uint32_t id;

  CS_LOW();
  spi_xfer(CMD_JEDEC_ID);
  id = (uint32_t)spi_xfer(0xFF) << 16;
  id |= (uint32_t)spi_xfer(0xFF) << 8;
  id |= spi_xfer(0xFF);
  CS_HIGH();
  return id;
}

uint32_t spi_flash_init(void)
{
  gpio_init_type gpio_init_struct;
  spi_init_type spi_init_struct;

  crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);
  crm_periph_clock_enable(CRM_SPI1_PERIPH_CLOCK, TRUE);

  gpio_default_para_init(&gpio_init_struct);
  gpio_init_struct.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
  gpio_init_struct.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
  gpio_init_struct.gpio_pull = GPIO_PULL_NONE;

  /* cs: plain output, idle high */
  CS_HIGH();
  gpio_init_struct.gpio_mode = GPIO_MODE_OUTPUT;
  gpio_init_struct.gpio_pins = GPIO_PINS_4;
  gpio_init(GPIOA, &gpio_init_struct);

  gpio_init_struct.gpio_mode = GPIO_MODE_MUX;
  gpio_init_struct.gpio_pins = GPIO_PINS_5 | GPIO_PINS_7;
  gpio_init(GPIOA, &gpio_init_struct);

  gpio_init_struct.gpio_mode = GPIO_MODE_INPUT;
  gpio_init_struct.gpio_pull = GPIO_PULL_UP;
  gpio_init_struct.gpio_pins = GPIO_PINS_6;
  gpio_init(GPIOA, &gpio_init_struct);

  /* mode 0, apb2 120 mhz / 4 = 30 mhz (0x03 read is good to 50 mhz) */
  spi_default_para_init(&spi_init_struct);
  spi_init_struct.transmission_mode = SPI_TRANSMIT_FULL_DUPLEX;
  spi_init_struct.master_slave_mode = SPI_MODE_MASTER;
  spi_init_struct.mclk_freq_division = SPI_MCLK_DIV_4;
  spi_init_struct.first_bit_transmission = SPI_FIRST_BIT_MSB;
  spi_init_struct.frame_bit_num = SPI_FRAME_8BIT;
  spi_init_struct.clock_polarity = SPI_CLOCK_POLARITY_LOW;
  spi_init_struct.clock_phase = SPI_CLOCK_PHASE_1EDGE;
  spi_init_struct.cs_mode_selection = SPI_CS_SOFTWARE_MODE;
  spi_init(SPI1, &spi_init_struct);
  spi_enable(SPI1, TRUE);

  CS_LOW();
  spi_xfer(CMD_RELEASE_POWER_DOWN);
  CS_HIGH();
  for(volatile int i = 0; i < 2000; i++);

  return spi_flash_jedec_id();
}

void spi_flash_erase(uint32_t addr, uint32_t size)
{
  write_enable();
  CS_LOW();
  send_addr(size >= SPI_FLASH_BLOCK_SIZE ? CMD_BLOCK_ERASE_64K : CMD_SECTOR_ERASE, addr);
  CS_HIGH();
  wait_busy();
}

void spi_flash_program(uint32_t addr, const uint8_t *buf, uint32_t len)
{
  while(len)
  {
    uint32_t n = SPI_FLASH_PAGE_SIZE - (addr & (SPI_FLASH_PAGE_SIZE - 1));

    if(n > len)
    {
      n = len;
    }
    program_page(addr, buf, n);
    addr += n;
    buf += n;
    len -= n;
  }
}

void spi_flash_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
  CS_LOW();
  send_addr(CMD_READ_DATA, addr);
  while(len--)
  {
    *buf++ = spi_xfer(0xFF);
  }
  CS_HIGH();
}

/* write the part [off, off+len) of one sector through the cache */
static void write_in_sector(uint32_t sector, uint32_t off, const uint8_t *buf, uint32_t len)
{
  uint32_t i, page;
  int need_erase = 0, changed = 0;

  spi_flash_read(sector, sector_cache, SPI_FLASH_SECTOR_SIZE);

  for(i = 0; i < len; i++)
  {
    uint8_t old = sector_cache[off + i];
    if(old != buf[i])
    {
      changed = 1;
      /* nor flash can only clear bits without an erase */
      if((old & buf[i]) != buf[i])
      {
        need_erase = 1;
      }
    }
  }
  if(!changed)
  {
    return;
  }

  memcpy(&sector_cache[off], buf, len);

  if(need_erase)
  {
    erase_sector(sector);
    for(page = 0; page < SPI_FLASH_SECTOR_SIZE; page += SPI_FLASH_PAGE_SIZE)
    {
      /* an erased page is already all 0xff */
      for(i = 0; i < SPI_FLASH_PAGE_SIZE; i++)
      {
        if(sector_cache[page + i] != 0xFF)
        {
          program_page(sector + page, &sector_cache[page], SPI_FLASH_PAGE_SIZE);
          break;
        }
      }
    }
  }
  else
  {
    /* only the pages overlapping the written range */
    uint32_t first = off & ~(SPI_FLASH_PAGE_SIZE - 1);
    for(page = first; page < off + len; page += SPI_FLASH_PAGE_SIZE)
    {
      program_page(sector + page, &sector_cache[page], SPI_FLASH_PAGE_SIZE);
    }
  }
}

int spi_flash_write(uint32_t addr, const uint8_t *buf, uint32_t len)
{
  if(addr + len > SPI_FLASH_SIZE)
  {
    return -1;
  }

  while(len)
  {
    uint32_t sector = addr & ~(SPI_FLASH_SECTOR_SIZE - 1);
    uint32_t off = addr - sector;
    uint32_t n = SPI_FLASH_SECTOR_SIZE - off;

    if(n > len)
    {
      n = len;
    }
    write_in_sector(sector, off, buf, n);
    addr += n;
    buf += n;
    len -= n;
  }
  return 0;
}

/* the msc disk runs in the usb irq; keep it out while the main loop talks to the chip */
void spi_flash_lock(void)
{
  NVIC_DisableIRQ(USBFS_MAPL_IRQn);
  lock_nesting++;
}

void spi_flash_unlock(void)
{
  if(lock_nesting && --lock_nesting == 0)
  {
    NVIC_EnableIRQ(USBFS_MAPL_IRQn);
  }
}
