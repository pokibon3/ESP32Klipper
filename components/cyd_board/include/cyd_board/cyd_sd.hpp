// CYD microSD card slot: SPI3 (SCK 18, MISO 19, MOSI 23, CS 5) on the
// ESP32-2432S028R and the ESP32-2432S032C.
//
// This file may be distributed under the terms of the GNU GPLv3 license.
#pragma once

namespace cyd {

// Mount the card's FAT file system at `mount` ("/sd"); false (and the bus
// freed again) without a card.  Prints the card's name and size or why it
// failed.
bool mount_sd(const char *mount, int mhz, int max_files = 4);

} // namespace cyd
