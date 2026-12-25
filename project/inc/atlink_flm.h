/**
  **************************************************************************
  * @file     atlink_flm.h
  * @brief    cmsis flash algorithm (.FLM, elf32) parsing and loading
  **************************************************************************
  */

#ifndef __ATLINK_FLM_H
#define __ATLINK_FLM_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include "ff.h"

#define FLM_NO_FUNC                      0xFFFFFFFFUL
#define FLM_MAX_SECTOR_RUNS              16
#define FLM_MAX_LOAD_SECTIONS            4

typedef struct
{
  uint32_t size;                         /* sector size */
  uint32_t addr;                         /* offset from dev_addr where this size starts */
} flm_sector_run_type;

typedef struct
{
  /* function offsets inside the loaded image (thumb bit set), or FLM_NO_FUNC */
  uint32_t init;
  uint32_t uninit;
  uint32_t erase_chip;
  uint32_t erase_sector;
  uint32_t program_page;

  uint32_t image_size;                   /* PrgCode + PrgData(s), as laid out from offset 0 */
  uint32_t static_base;                  /* offset of the first PrgData (r9) */

  /* FlashDevice */
  char dev_name[32];
  uint32_t dev_addr;
  uint32_t dev_size;
  uint32_t page_size;
  uint32_t to_prog;                      /* ms */
  uint32_t to_erase;                     /* ms */
  uint8_t empty;
  uint32_t n_runs;
  flm_sector_run_type runs[FLM_MAX_SECTOR_RUNS];

  /* sections to copy into target ram */
  uint32_t n_load;
  struct
  {
    uint32_t addr;
    uint32_t offset;
    uint32_t size;
    uint32_t nobits;
  } load[FLM_MAX_LOAD_SECTIONS];
} flm_type;

/* device name of an .FLM (section DevDscr) without parsing the rest of it;
   size includes the nul */
int flm_read_name(FIL *f, char *name, uint32_t size);
/* 0 = ok, <0 = not a usable flash algorithm */
int flm_parse(FIL *f, flm_type *flm);
/* copy the algorithm image to target ram at base */
int flm_load(FIL *f, const flm_type *flm, uint32_t base);

/* sector containing addr (absolute); returns 0 and fills start/size, <0 if outside */
int flm_sector_of(const flm_type *flm, uint32_t addr, uint32_t *start, uint32_t *size);

#ifdef __cplusplus
}
#endif

#endif
