F=-mcpu=cortex-m3 -mthumb -O2 -std=gnu11 -Wall -Wextra -ffunction-sections -fdata-sections -ffreestanding -fno-math-errno -fno-tree-loop-distribute-patterns
all:dso2.bin
dso2.elf:main.c rec.h ../fw/lcd.c ../fw/lcd.h ../fw/stm32.h ../fw/font.h ../fw_snake/font_ru.h ../esp/most.h dso138.ld
	arm-none-eabi-gcc $(F) main.c ../fw/lcd.c -T dso138.ld -nostartfiles -Wl,--gc-sections -lm -o $@
	arm-none-eabi-size $@
%.bin:%.elf
	arm-none-eabi-objcopy -O binary $< $@
