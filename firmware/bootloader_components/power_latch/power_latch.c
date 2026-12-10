// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
// The watch, on battery: the PWR button powers the board only while it is pressed,
// until SYS_EN is driven HIGH. The app is about half a second away (the bootloader
// checks the whole image first), so a short press would turn the board on and let
// it die again. This runs at the very start of the bootloader and holds the power on.
// Boards without a power latch get nothing.
#include "sdkconfig.h"

#include "../../main/config.h"

void bootloader_hooks_include(void) {}

#ifdef PIN_SYS_EN
#include "hal/gpio_ll.h"
#include "soc/gpio_periph.h"

void bootloader_before_init(void) {
  gpio_ll_set_level(&GPIO, PIN_SYS_EN, 1);
  gpio_ll_func_sel(&GPIO, PIN_SYS_EN, PIN_FUNC_GPIO);  // the pin starts as JTAG (MTDI)
  gpio_ll_output_enable(&GPIO, PIN_SYS_EN);
}
#endif
