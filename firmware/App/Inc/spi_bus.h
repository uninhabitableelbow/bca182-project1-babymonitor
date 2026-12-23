/* spi_bus.h - mutual exclusion for SPI2, shared by the RW007 Wi-Fi module (CS PF10) and the W25Q flash (CS PB12). */
#ifndef SPI_BUS_H
#define SPI_BUS_H

void spi_bus_init(void);   /* before the scheduler */
void spi_bus_lock(void);   /* hold for one complete chip-select window */
void spi_bus_unlock(void);

#endif
