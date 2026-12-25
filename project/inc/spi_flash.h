/**
  **************************************************************************
  * @file     spi_flash.h
  * @brief    w25q128 driver on spi1 (PA4 cs, PA5 sck, PA6 miso, PA7 mosi)
  *
  *           called from two contexts: the usb irq (msc disk) and the main
  *           loop (fatfs during offline programming). main loop callers must
  *           wrap accesses in spi_flash_lock() / spi_flash_unlock().
  **************************************************************************
  */

#ifndef __SPI_FLASH_H
#define __SPI_FLASH_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#define SPI_FLASH_SECTOR_SIZE            4096
#define SPI_FLASH_BLOCK_SIZE             65536
#define SPI_FLASH_PAGE_SIZE              256
#define SPI_FLASH_SIZE                   (16UL * 1024 * 1024)

/* the end of the chip holds the algorithm library, which the host never sees */
#define SPI_FLASH_LIB_SIZE               (1UL * 1024 * 1024)
#define SPI_FLASH_LIB_ADDR               (SPI_FLASH_SIZE - SPI_FLASH_LIB_SIZE)

/* returns the jedec id (0xEF4018 for a w25q128), 0 or 0xffffff if absent */
uint32_t spi_flash_init(void);
uint32_t spi_flash_jedec_id(void);

void spi_flash_read(uint32_t addr, uint8_t *buf, uint32_t len);
/* any length / alignment; read-modify-write per 4k sector, erases only if needed */
int spi_flash_write(uint32_t addr, const uint8_t *buf, uint32_t len);

/* raw primitives for callers that know the whole range gets rewritten:
   erase a 4 kB sector or a 64 kB block (size selects), then program into it */
void spi_flash_erase(uint32_t addr, uint32_t size);
void spi_flash_program(uint32_t addr, const uint8_t *buf, uint32_t len);

void spi_flash_lock(void);
void spi_flash_unlock(void);

#ifdef __cplusplus
}
#endif

#endif
