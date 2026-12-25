/**
  **************************************************************************
  * @file     atlink_storage.c
  * @brief    offline image storage: fat volume on the w25q128, shared with the
  *           host through the msc interface
  **************************************************************************
  */

#include <string.h>
#include "atlink_storage.h"
#include "at32f403a_407.h"
#include "spi_flash.h"

#define VOLUME_LABEL                     "DROPDAP"

static FATFS fs, lib_fs;
static uint32_t flash_id;
static uint32_t disk_size = SPI_FLASH_LIB_ADDR;
static int lib_ok;
/* only needed while formatting */
static uint8_t mkfs_work[FF_MAX_SS * 8];


/* utf-8 with bom so notepad shows the chinese text */
static const char readme_text[] =
  "\xEF\xBB\xBF"
  "DropDAP \xE7\xA6\xBB\xE7\xBA\xBF\xE7\x83\xA7\xE5\xBD\x95 / DropDAP offline programming\r\n"
  "\r\n"
  "Copy these files to this drive, then press SW3 (KEY1):\r\n"
  "  *.HEX or *.BIN   firmware image (one of them)\r\n"
  "  *.FLM            flash algorithm from the chip's Keil pack\r\n"
  "                   SW3 also saves it inside DropDAP, hidden from the PC\r\n"
  "                   (STM32F103 / F407 / L431 / H723: once saved, it can be\r\n"
  "                   deleted from this drive and is selected automatically)\r\n"
  "  CONFIG.INI       optional, see below\r\n"
  "\r\n"
  "LED5 + LED6 blinking = programming, LED5 on = OK.\r\n"
  "LED4 + LED5 flashing together = failed, number of flashes = error code:\r\n"
  "  1 files missing   2 bad .FLM   3 no target   4 algorithm init\r\n"
  "                                (3 also: connection lost, check the wires)\r\n"
  "  5 erase           6 program    7 verify      8 bad image\r\n"
  "  9 unknown chip, put its .FLM in the root of this drive\r\n"
  "\r\n"
  "CONFIG.INI keys (all optional, hex or decimal):\r\n"
  "  ram_start = 0x20000000   target ram used to run the flash algorithm\r\n"
  "  ram_size  = 0x2000       at least algorithm + one page + 1 KB stack\r\n"
  "  bin_base  = 0x08000000   load address of a .bin (default: flash start)\r\n"
  "  swd_clock = 20000000     Hz, lower it if the target is unreliable\r\n"
  "  erase     = sector       sector | chip\r\n"
  "  verify    = 1            read back and compare\r\n"
  "  reset_run = 1            reset the target when done\r\n";

static void write_readme(void)
{
  FIL f;
  UINT bw;

  if(f_open(&f, "README.TXT", FA_CREATE_ALWAYS | FA_WRITE) == FR_OK)
  {
    f_write(&f, readme_text, sizeof(readme_text) - 1, &bw);
    f_close(&f);
  }
}

/* KEY1 (PB0, active high) held at power-up */
static int key1_held(void)
{
  uint32_t i, n = 0;

  crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);
  for(i = 0; i < 100; i++)
  {
    n += (GPIOB->idt & GPIO_PINS_0) ? 1 : 0;
  }
  return n > 90;
}

/* mount the library, format it if it is blank or force is set */
static FRESULT mount_lib(int force)
{
  MKFS_PARM opt =
  {
    .fmt = FM_FAT | FM_SFD,
    .n_fat = 2,
    .align = SPI_FLASH_SECTOR_SIZE / FF_MAX_SS,
    .n_root = 0,
    .au_size = SPI_FLASH_SECTOR_SIZE,
  };
  FRESULT res = FR_NO_FILESYSTEM;

  lib_ok = 0;
  if(disk_size > SPI_FLASH_LIB_ADDR)
  {
    return FR_NOT_ENABLED;
  }
  if(!force)
  {
    res = f_mount(&lib_fs, ATLINK_LIB_DRIVE, 1);
  }
  if(res == FR_NO_FILESYSTEM)
  {
    res = f_mkfs(ATLINK_LIB_DRIVE, &opt, mkfs_work, sizeof(mkfs_work));
    if(res == FR_OK)
    {
      res = f_mount(&lib_fs, ATLINK_LIB_DRIVE, 1);
    }
  }
  lib_ok = (res == FR_OK);
  return res;
}

static void unmount_all(void)
{
  f_mount(NULL, "", 0);
  f_mount(NULL, ATLINK_LIB_DRIVE, 0);
  lib_ok = 0;
}

static FRESULT format_volume(void)
{
  MKFS_PARM opt =
  {
    .fmt = FM_FAT,                       /* fat12/16 inside an mbr partition */
    .n_fat = 2,
    /* data area on a 64 kB boundary, so large files can hit whole flash blocks */
    .align = SPI_FLASH_BLOCK_SIZE / FF_MAX_SS,
    .n_root = 0,
    /* 8 kB = two whole flash sectors per cluster. with 4 kB clusters f_mkfs
       estimates 4096 clusters (> fat12's 4085, so it picks fat16), ends up
       with ~4083 after the fat/root overhead (< fat16's 4086) and aborts. */
    .au_size = 2 * SPI_FLASH_SECTOR_SIZE,
  };
  FRESULT res;
  int was_full = (disk_size > SPI_FLASH_LIB_ADDR);

  /* f_mkfs asks for the size, so an old full-chip drive shrinks here. its
     data is what the library area still holds */
  disk_size = SPI_FLASH_LIB_ADDR;
  res = f_mkfs("", &opt, mkfs_work, sizeof(mkfs_work));
  if(res != FR_OK)
  {
    return res;
  }
  res = f_mount(&fs, "", 1);
  if(res != FR_OK)
  {
    return res;
  }
  f_setlabel(VOLUME_LABEL);
  write_readme();
  mount_lib(was_full);
  return FR_OK;
}

void atlink_storage_init(void)
{
  FRESULT res;

  flash_id = spi_flash_init();
  if(flash_id == 0 || flash_id == 0xFFFFFF)
  {
    flash_id = 0;
    return;
  }

  res = f_mount(&fs, "", 1);
  if(res == FR_OK &&
     fs.database + (fs.n_fatent - 2) * fs.csize > SPI_FLASH_LIB_ADDR / FF_MAX_SS)
  {
    disk_size = SPI_FLASH_SIZE;
  }
  if(res == FR_NO_FILESYSTEM || key1_held())
  {
    res = format_volume();
  }
  else
  {
    mount_lib(0);
  }
  unmount_all();
}

uint32_t atlink_storage_disk_size(void)
{
  return disk_size;
}

int atlink_storage_has_lib(void)
{
  return lib_ok;
}

int atlink_storage_format(void)
{
  FRESULT res;

  if(flash_id == 0)
  {
    return -1;
  }
  unmount_all();
  res = format_volume();
  unmount_all();
  return (res == FR_OK) ? 0 : -1;
}

uint32_t atlink_storage_flash_id(void)
{
  return flash_id;
}

FRESULT atlink_storage_mount(void)
{
  if(flash_id == 0)
  {
    return FR_NOT_READY;
  }
  unmount_all();
  /* offline programming still works from the drive without the library */
  mount_lib(0);
  return f_mount(&fs, "", 1);
}

void atlink_storage_unmount(void)
{
  unmount_all();
}
