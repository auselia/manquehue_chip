#!/bin/bash
# Build the coverage programs cov_periph and cov_traps (2 KB SRAM, as i2c_test)
# Author: Nicolás Villegas - Universidad de los Andes, Chile
# usage: ./build.sh      (inside manquehue_chip/sim/sw/cov_tests)
# out: bin/cov_periph.{elf,dump,hex}, bin/cov_traps.{elf,dump,hex}
set -e
cd "$(dirname "${BASH_SOURCE[0]}")"
. ../lib/firmware.sh
set_march rv32i_zicsr
compile "$LIB/crt0.S"
for p in cov_periph cov_traps cov_uartdbg cov_dbg cov_gpio cov_uartirq cov_pwm cov_pinmux; do
  compile $p.c
  link $p ../gls_mini/link.ld build/crt0.o build/$p.o -lgcc
  sram_image $p
  ${PFX}size bin/$p.elf
done
