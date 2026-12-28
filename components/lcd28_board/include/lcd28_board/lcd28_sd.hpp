// SD card slot (full size) of the MSP2807 module on the ESP32-S3-LCD2.8 board: SPI3
// (SCK 4, MISO 5, MOSI 6, CS 7).
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

namespace lcd28 {

// Mount the card's FAT file system at `mount` ("/sd"); false (and the bus
// freed again) without a card.  Prints the card's name and size or why it
// failed.
bool mount_sd(const char *mount, int mhz = 20, int max_files = 4);

} // namespace lcd28
