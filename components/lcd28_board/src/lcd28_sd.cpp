// ESP32-S3-LCD2.8 microSD card (see lcd28_sd.hpp).
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#include "lcd28_board/lcd28_sd.hpp"

#include <cstdio>

#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

namespace lcd28 {

bool
mount_sd(const char *mount, int mhz, int max_files)
{
    spi_bus_config_t bus = {};
    bus.mosi_io_num = 6;
    bus.miso_io_num = 5;
    bus.sclk_io_num = 4;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 4096;
    if (spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK)
        return false;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI3_HOST;
    host.max_freq_khz = mhz * 1000;
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.gpio_cs = GPIO_NUM_7;
    dev.host_id = SPI3_HOST;
    esp_vfs_fat_mount_config_t mc = {};
    mc.format_if_mount_failed = false;
    mc.max_files = max_files;
    mc.allocation_unit_size = 16 * 1024;
    sdmmc_card_t *card;
    esp_err_t e = esp_vfs_fat_sdspi_mount(mount, &host, &dev, &mc, &card);
    if (e != ESP_OK) {
        printf("microSD: none (%s)\n", esp_err_to_name(e));
        spi_bus_free(SPI3_HOST);
        return false;
    }
    printf("microSD: %s, %llu MB\n", card->cid.name,
           (unsigned long long)card->csd.capacity * card->csd.sector_size
               / (1024 * 1024));
    return true;
}

} // namespace lcd28
