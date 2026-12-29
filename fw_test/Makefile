F=-mcpu=cortex-m3 -mthumb -std=gnu11 -Wall -Wextra -ffunction-sections -fdata-sections -ffreestanding -fno-tree-loop-distribute-patterns
S=main.c ../fw/lcd.c
D=main.c ../esp/most.h ../fw/lcd.c ../fw/lcd.h ../fw/stm32.h ../fw/font.h ../fw_snake/font_ru.h
all:test.bin ../esp/most_bin.h
test.bin:$(D) flash.ld
	arm-none-eabi-gcc $(F) -O2 $(S) -T flash.ld -nostartfiles -Wl,--gc-sections -lgcc -o test.elf
	arm-none-eabi-size test.elf
	arm-none-eabi-objcopy -O binary test.elf $@
ram.bin:$(D) ram.ld
	arm-none-eabi-gcc $(F) -Os -DRAMFW $(S) -T ram.ld -nostartfiles -Wl,--gc-sections -lgcc -o ram.elf
	arm-none-eabi-size ram.elf
	arm-none-eabi-objcopy -O binary -j .text ram.elf $@
../esp/most_bin.h:ram.bin
	python3 -c "b=open('ram.bin','rb').read();b+=b'\0'*(-len(b)%4);import struct;w=struct.unpack('<%dI'%(len(b)//4),b);open('$@','w').write('/* мост для оперативной памяти DSO, собран из fw_test. Руками не править */\nstatic const uint32_t most_bin[] = {\n'+''.join('  '+', '.join('0x%08X'%x for x in w[i:i+8])+',\n' for i in range(0,len(w),8))+'};\n')"
