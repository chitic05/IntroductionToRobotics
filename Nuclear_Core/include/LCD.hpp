#pragma once

#include <cstdint>
#include <string_view>
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

class LCD {
public:
    struct Pins {
        gpio_num_t rs;
        gpio_num_t en;
        gpio_num_t d4;
        gpio_num_t d5;
        gpio_num_t d6;
        gpio_num_t d7;
    };

    explicit LCD(const Pins& pins) : pins_(pins) {}

    void init() {
        uint64_t pin_mask = (1ULL << pins_.rs) | (1ULL << pins_.en) |
                            (1ULL << pins_.d4) | (1ULL << pins_.d5) |
                            (1ULL << pins_.d6) | (1ULL << pins_.d7);

        gpio_config_t io_conf = {};
        io_conf.pin_bit_mask = pin_mask;
        io_conf.mode = GPIO_MODE_OUTPUT;
        io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
        io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
        io_conf.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&io_conf);

        gpio_set_level(pins_.rs, 0);
        gpio_set_level(pins_.en, 0);

        // Non-blocking RTOS delay while 5V rail & HD44780 power-on reset settle
        vTaskDelay(pdMS_TO_TICKS(100));

        // HD44780 4-bit initialization sequence
        write_nibble(0x03);
        esp_rom_delay_us(4500);

        write_nibble(0x03);
        esp_rom_delay_us(4500);

        write_nibble(0x03);
        esp_rom_delay_us(150);

        write_nibble(0x02); // Switch to 4-bit interface
        esp_rom_delay_us(150);

        // Function Set: 4-bit mode, 2 lines, 5x8 font
        send_command(0x28);

        // Display Control: Display ON, Cursor OFF, Blink OFF
        send_command(0x0C);

        clear();

        // Entry Mode Set: Increment cursor, no display shift
        send_command(0x06);
    }

    void clear() {
        send_command(0x01);
        esp_rom_delay_us(2500); // > 1.52ms required by HD44780
    }

    void home() {
        send_command(0x02);
        esp_rom_delay_us(2500); // > 1.52ms required by HD44780
    }

    void set_cursor(uint8_t col, uint8_t row) {
        static constexpr uint8_t row_offsets[2] = {0x00, 0x40};
        if (col > 15) col = 15;
        if (row > 1)  row = 1;
        send_command(0x80 | (col + row_offsets[row]));
    }

    void print(std::string_view str) {
        for (char c : str) {
            write_char(c);
        }
    }

    void write_char(char c) {
        send_byte(static_cast<uint8_t>(c), true);
    }

    void create_char(uint8_t slot, const uint8_t (&bitmap)[8][5]) {
        slot &= 0x07;
        send_command(0x40 | (slot << 3));

        for (int r = 0; r < 8; ++r) {
            uint8_t row_byte = 0;
            for (int c = 0; c < 5; ++c) {
                if (bitmap[r][c]) {
                    row_byte |= (1U << (4 - c));
                }
            }
            send_byte(row_byte, true);
        }

        set_cursor(0, 0);
    }

    void display_on() {
        send_command(0x0C);
    }

    void display_off() {
        send_command(0x08);
    }

private:
    Pins pins_;

    void pulse_enable() {
        gpio_set_level(pins_.en, 0);
        esp_rom_delay_us(2);
        gpio_set_level(pins_.en, 1);
        esp_rom_delay_us(2);
        gpio_set_level(pins_.en, 0);
        esp_rom_delay_us(100); // Execution time for standard HD44780 instructions
    }

    void write_nibble(uint8_t nibble) {
        gpio_set_level(pins_.d4, (nibble >> 0) & 0x01);
        gpio_set_level(pins_.d5, (nibble >> 1) & 0x01);
        gpio_set_level(pins_.d6, (nibble >> 2) & 0x01);
        gpio_set_level(pins_.d7, (nibble >> 3) & 0x01);
        pulse_enable();
    }

    void send_byte(uint8_t value, bool is_data) {
        gpio_set_level(pins_.rs, is_data ? 1 : 0);
        write_nibble(value >> 4);
        write_nibble(value & 0x0F);
    }

    void send_command(uint8_t cmd) {
        send_byte(cmd, false);
    }
};