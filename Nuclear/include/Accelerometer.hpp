#pragma once

#include <cstdint>
#include "driver/i2c_master.h"
#include "esp_check.h"

class Accelerometer {
public:
    struct Config {
        i2c_port_num_t port = I2C_NUM_0;
        gpio_num_t sda = GPIO_NUM_21;
        gpio_num_t scl = GPIO_NUM_22;
        uint8_t address = 0x68;         // Adresa standard MPU6050 (0x69 dacă AD0 e la 3.3V)
        uint32_t clk_speed_hz = 400000; // 400 kHz (Fast Mode)
    };

    struct Data {
        float x; // Accelerația pe axa X în 'g' (1g ≈ 9.81 m/s²)
        float y;
        float z;
    };

    explicit Accelerometer(const Config& cfg) : cfg_(cfg) {}

    esp_err_t init() {
        // 1. Obține sau creează magistrala I2C pentru portul specificat
        bus_handle_ = get_or_create_bus(cfg_);
        if (bus_handle_ == nullptr) {
            return ESP_FAIL;
        }

        // 2. Adaugă senzorul pe bus-ul I2C
        i2c_device_config_t dev_cfg = {};
        dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        dev_cfg.device_address = cfg_.address;
        dev_cfg.scl_speed_hz = cfg_.clk_speed_hz;
        ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus_handle_, &dev_cfg, &dev_handle_), "Accel", "Add device failed");

        // 3. Trezește MPU6050 din sleep mode (scrie 0x00 în registrul PWR_MGMT_1 = 0x6B)
        return write_register(0x6B, 0x00);
    }

    esp_err_t read(Data& out) const {
        if (dev_handle_ == nullptr) {
            return ESP_ERR_INVALID_STATE;
        }

        // Citește 6 octeți consecutivi începând de la ACCEL_XOUT_H (0x3B)
        uint8_t raw[6] = {};
        ESP_RETURN_ON_ERROR(read_registers(0x3B, raw, sizeof(raw)), "Accel", "Read failed");

        // Fiecare axă are 16 biți (MSB urmat de LSB)
        int16_t raw_x = static_cast<int16_t>((raw[0] << 8) | raw[1]);
        int16_t raw_y = static_cast<int16_t>((raw[2] << 8) | raw[3]);
        int16_t raw_z = static_cast<int16_t>((raw[4] << 8) | raw[5]);

        // La scara implicită ±2g, sensibilitatea este 16384 LSB/g
        constexpr float scale = 16384.0f;
        out.x = static_cast<float>(raw_x) / scale;
        out.y = static_cast<float>(raw_y) / scale;
        out.z = static_cast<float>(raw_z) / scale;

        return ESP_OK;
    }

private:
    Config cfg_;
    i2c_master_bus_handle_t bus_handle_ = nullptr;
    i2c_master_dev_handle_t dev_handle_ = nullptr;

    // Se asigură că fiecare port I2C (I2C_NUM_0 / I2C_NUM_1) este inițializat o singură dată
    i2c_master_bus_handle_t get_or_create_bus(const Config& cfg) {
        static i2c_master_bus_handle_t bus_handles[2] = {nullptr, nullptr};
        int idx = (cfg.port == I2C_NUM_0) ? 0 : 1;

        if (bus_handles[idx] == nullptr) {
            i2c_master_bus_config_t bus_cfg = {};
            bus_cfg.i2c_port = cfg.port;
            bus_cfg.sda_io_num = cfg.sda;
            bus_cfg.scl_io_num = cfg.scl;
            bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
            bus_cfg.glitch_ignore_cnt = 7;
            bus_cfg.flags.enable_internal_pullup = true;

            if (i2c_new_master_bus(&bus_cfg, &bus_handles[idx]) != ESP_OK) {
                return nullptr;
            }
        }
        return bus_handles[idx];
    }

    esp_err_t write_register(uint8_t reg, uint8_t value) const {
        uint8_t payload[2] = {reg, value};
        return i2c_master_transmit(dev_handle_, payload, sizeof(payload), 100);
    }

    esp_err_t read_registers(uint8_t start_reg, uint8_t* buffer, size_t len) const {
        return i2c_master_transmit_receive(dev_handle_, &start_reg, 1, buffer, len, 100);
    }
};