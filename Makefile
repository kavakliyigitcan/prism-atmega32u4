MCU    = atmega32u4
CFLAGS = -mmcu=$(MCU) -DF_CPU=16000000UL -Os -flto -ffunction-sections -fdata-sections -Wall -Wextra -MMD -MP
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti -fno-threadsafe-statics
LDFLAGS = -mmcu=$(MCU) -Os -flto -Wl,--gc-sections -Wl,--relax -Wl,-Map,build/prism_atmega32u4.map
HAL = runtime usb_cdc native_timer native_eeprom avr_metal native_adc_pwm
SRC = main nn_int4 micro_vm eeprom_ab
OBJS = $(addprefix build/,$(addsuffix .o,$(SRC))) $(addprefix build/,$(addsuffix .o,$(HAL)))
DEPS = $(OBJS:.o=.d)

all: build/prism_atmega32u4.hex size

-include $(DEPS)

build:
	mkdir -p build

build/%.o: hal/%.c | build
	avr-gcc $(CFLAGS) -mcall-prologues -fno-inline-small-functions -c $< -o $@

build/%.o: src/%.cpp | build
	avr-g++ $(CXXFLAGS) -c $< -o $@

build/prism_atmega32u4.elf: $(OBJS)
	avr-g++ $(LDFLAGS) -o $@ $(OBJS)

build/prism_atmega32u4.hex: build/prism_atmega32u4.elf
	avr-objcopy -O ihex -R .eeprom $< $@

size: build/prism_atmega32u4.elf
	avr-size -C --mcu=$(MCU) $<

clean:
	rm -rf build

.PHONY: all size clean
