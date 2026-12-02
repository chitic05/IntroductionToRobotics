#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

#include "driver/i2c_master.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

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
        float x = 0.0f; // Accelerația pe axa X în 'g' (1g ≈ 9.81 m/s²)
        float y = 0.0f;
        float z = 0.0f;
    };

    explicit Accelerometer(const Config& cfg) : cfg_(cfg) {}

    Accelerometer(const Accelerometer&) = delete;
    Accelerometer& operator=(const Accelerometer&) = delete;

    esp_err_t init(uint32_t sample_interval_ms = 20,
                   UBaseType_t task_priority = 5,
                   BaseType_t core_id = tskNO_AFFINITY) {
        if (task_handle_ != nullptr) {
            return ESP_ERR_INVALID_STATE;
        }

        sample_interval_ms_ = sample_interval_ms;

        // 1. Creează mutex-ul pentru protejarea structurii Data
        data_mutex_ = xSemaphoreCreateMutex();
        if (data_mutex_ == nullptr) {
            return ESP_ERR_NO_MEM;
        }

        // 2. Obține sau creează magistrala I2C pentru portul specificat
        bus_handle_ = get_or_create_bus(cfg_);
        if (bus_handle_ == nullptr) {
            vSemaphoreDelete(data_mutex_);
            data_mutex_ = nullptr;
            return ESP_FAIL;
        }

        // 3. Adaugă senzorul pe bus-ul I2C
        i2c_device_config_t dev_cfg = {};
        dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        dev_cfg.device_address = cfg_.address;
        dev_cfg.scl_speed_hz = cfg_.clk_speed_hz;
        esp_err_t err = i2c_master_bus_add_device(bus_handle_, &dev_cfg, &dev_handle_);
        if (err != ESP_OK) {
            vSemaphoreDelete(data_mutex_);
            data_mutex_ = nullptr;
            return err;
        }

        // 4. Trezește MPU6050 din sleep mode (PWR_MGMT_1 = 0x6B -> 0x00)
        err = write_register(0x6B, 0x00);
        if (err != ESP_OK) {
            vSemaphoreDelete(data_mutex_);
            data_mutex_ = nullptr;
            return err;
        }

        // 5. Pornește task-ul de citire periodică
        BaseType_t created = xTaskCreatePinnedToCore(
            [](void* arg) { static_cast<Accelerometer*>(arg)->task_loop(); },
            "accel_task",
            3072,
            this,
            task_priority,
            &task_handle_,
            core_id
        );

        if (created != pdPASS) {
            task_handle_ = nullptr;
            vSemaphoreDelete(data_mutex_);
            data_mutex_ = nullptr;
            return ESP_ERR_NO_MEM;
        }

        return ESP_OK;
    }

    // Citire non-blocking thread-safe pentru game loop
    Data get_data() const {
        Data copy{};
        if (data_mutex_ != nullptr && xSemaphoreTake(data_mutex_, portMAX_DELAY) == pdTRUE) {
            copy = latest_data_;
            xSemaphoreGive(data_mutex_);
        }
        return copy;
    }

    bool is_valid() const {
        return valid_.load();
    }

    // Returnează true dacă accelerația totală depășește pragul (în repaus magnitudinea este ~1.0g)
    bool is_shaken(float threshold_g = 1.8f) const {
        Data d = get_data();
        float mag = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        return std::fabs(mag - 1.0f) > (threshold_g - 1.0f);
    }

private:
    void task_loop() {
        while (true) {
            Data sample;
            if (read_once(sample) == ESP_OK) {
                if (xSemaphoreTake(data_mutex_, portMAX_DELAY) == pdTRUE) {
                    latest_data_ = sample;
                    xSemaphoreGive(data_mutex_);
                }
                valid_.store(true);
            } else {
                valid_.store(false);
            }

            vTaskDelay(pdMS_TO_TICKS(sample_interval_ms_));
        }
    }

    esp_err_t read_once(Data& out) const {
        if (dev_handle_ == nullptr) {
            return ESP_ERR_INVALID_STATE;
        }

        // Citește 6 octeți consecutivi începând de la ACCEL_XOUT_H (0x3B)
        uint8_t raw[6] = {};
        ESP_RETURN_ON_ERROR(read_registers(0x3B, raw, sizeof(raw)), "Accel", "Read failed");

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

    static i2c_master_bus_handle_t get_or_create_bus(const Config& cfg) {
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

    Config cfg_;
    i2c_master_bus_handle_t bus_handle_ = nullptr;
    i2c_master_dev_handle_t dev_handle_ = nullptr;

    TaskHandle_t task_handle_ = nullptr;
    uint32_t sample_interval_ms_ = 20;

    SemaphoreHandle_t data_mutex_ = nullptr;
    Data latest_data_{};
    std::atomic<bool> valid_{false};
};