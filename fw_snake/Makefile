F=-mcpu=cortex-m3 -mthumb -O2 -std=gnu11 -Wall -Wextra -ffunction-sections -fdata-sections -ffreestanding
snake.bin:main.c font_ru.h ../fw/lcd.c ../fw/lcd.h ../fw/stm32.h ../fw/font.h
	arm-none-eabi-gcc $(F) main.c ../fw/lcd.c -T ../fw/dso138.ld -nostartfiles -Wl,--gc-sections -lgcc -o snake.elf
	arm-none-eabi-size snake.elf
	arm-none-eabi-objcopy -O binary snake.elf $@
