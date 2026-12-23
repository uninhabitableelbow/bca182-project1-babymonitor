/* w25q.h - Winbond W25Qxx SPI NOR flash on SPI2 (CS PB12). The BSP names a W25Q64, the README a W25Q128:
 * the size is read from the JEDEC ID instead of assumed. */
#ifndef W25Q_H
#define W25Q_H

#include <stddef.h>
#include <stdint.h>

#define W25Q_SECTOR 4096u
#define W25Q_PAGE   256u

int w25q_init(void);                 /* 1 if a JEDEC ID was read */
uint32_t w25q_jedec_id(void);        /* e.g. 0xEF4017 = W25Q64, 0xEF4018 = W25Q128 */
uint32_t w25q_size(void);            /* bytes, from the ID's capacity byte */
int w25q_read(uint32_t addr, void *buf, size_t len);
int w25q_write_page(uint32_t addr, const void *buf, size_t len);   /* must not cross a 256-byte page */
int w25q_erase_sector(uint32_t addr);                              /* 4 KB, waits (task delay) until done */

#endif
