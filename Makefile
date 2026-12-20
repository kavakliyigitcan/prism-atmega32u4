MCU    = atmega32u4
CONSOLE ?= text
ifeq ($(CONSOLE),text)
BUILD = build
else ifeq ($(CONSOLE),binary)
BUILD = build/binary
PROFILE = -DPRISM_BINARY_CONSOLE
else ifeq ($(CONSOLE),none)
BUILD = build/none
PROFILE = -DPRISM_NO_CONSOLE
else
$(error CONSOLE must be text, binary or none)
endif
CFLAGS = -mmcu=$(MCU) -DF_CPU=16000000UL -Os -flto -ffunction-sections -fdata-sections -Wall -Wextra -MMD -MP
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti -fno-threadsafe-statics
LDFLAGS = -mmcu=$(MCU) -Os -flto -Wl,--gc-sections -Wl,--relax -Wl,-Map,$(BUILD)/prism_atmega32u4.map
HAL = runtime usb_cdc native_timer native_eeprom avr_metal native_adc_pwm
SRC = main nn_int4 micro_vm eeprom_ab
OBJS = $(addprefix $(BUILD)/,$(addsuffix .o,$(SRC) $(HAL)))
DEPS = $(OBJS:.o=.d)
ELF = $(BUILD)/prism_atmega32u4.elf

all: $(BUILD)/prism_atmega32u4.hex size budget

-include $(DEPS)

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: hal/%.c | $(BUILD)
	avr-gcc $(CFLAGS) -mcall-prologues -fno-inline-small-functions -c $< -o $@

$(BUILD)/%.o: src/%.cpp | $(BUILD)
	avr-g++ $(CXXFLAGS) $(PROFILE) -c $< -o $@

$(ELF): $(OBJS)
	avr-g++ $(LDFLAGS) -o $@ $(OBJS)

$(BUILD)/prism_atmega32u4.hex: $(ELF)
	avr-objcopy -O ihex -R .eeprom $< $@

size: $(ELF)
	avr-size -C --mcu=$(MCU) $<

budget: $(ELF)
	avr-size -A $< | awk '$$1 ~ /^\.(text|data|rodata)$$/ { flash += $$2 } $$1 ~ /^\.(data|bss|noinit|rodata)$$/ { ram += $$2 } END { printf "Budget: %d/28672 B flash, %d/2048 B static SRAM\n", flash, ram; exit (flash == 0 || flash > 28672 || ram > 2048) }'

compare-console:
	$(MAKE) CONSOLE=text budget
	$(MAKE) CONSOLE=binary budget
	$(MAKE) CONSOLE=none budget
	avr-size build/prism_atmega32u4.elf build/binary/prism_atmega32u4.elf build/none/prism_atmega32u4.elf

clean:
	rm -rf build

.PHONY: all size budget compare-console clean
