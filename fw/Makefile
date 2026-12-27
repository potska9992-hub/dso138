CC=arm-none-eabi-gcc
F=-mcpu=cortex-m3 -mthumb -O2 -std=gnu11 -Wall -Wextra -ffunction-sections -fdata-sections -ffreestanding -fno-math-errno
all:dso138.bin dso138.hex
dso138.elf:main.c lcd.c lcd.h stm32.h font.h dso138.ld
	$(CC) $(F) main.c lcd.c -T dso138.ld -nostartfiles -Wl,--gc-sections -lm -o $@
	arm-none-eabi-size $@
%.bin:%.elf
	arm-none-eabi-objcopy -O binary $< $@
%.hex:%.elf
	arm-none-eabi-objcopy -O ihex $< $@
