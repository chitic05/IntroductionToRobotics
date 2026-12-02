#pragma once

#include <atomic>
#include <cstdint>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

class Ultrasonic {
public:
    struct Pins {
        gpio_num_t trig;
        gpio_num_t echo;
    };

    explicit Ultrasonic(Pins pins) : pins_(pins) {}

    Ultrasonic(const Ultrasonic&) = delete;
    Ultrasonic& operator=(const Ultrasonic&) = delete;

    esp_err_t init(uint32_t sample_interval_ms = 60,
                   uint32_t timeout_ms = 30,
                   UBaseType_t task_priority = 5,
                   BaseType_t core_id = tskNO_AFFINITY) {
        if (task_handle_.load() != nullptr) {
            return ESP_ERR_INVALID_STATE;
        }

        sample_interval_ms_ = sample_interval_ms;
        timeout_ms_ = timeout_ms;

        gpio_config_t trig_cfg = {};
        trig_cfg.pin_bit_mask = (1ULL << pins_.trig);
        trig_cfg.mode = GPIO_MODE_OUTPUT;
        trig_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
        trig_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        trig_cfg.intr_type = GPIO_INTR_DISABLE;
        esp_err_t err = gpio_config(&trig_cfg);
        if (err != ESP_OK) return err;

        gpio_set_level(pins_.trig, 0);

        gpio_config_t echo_cfg = {};
        echo_cfg.pin_bit_mask = (1ULL << pins_.echo);
        echo_cfg.mode = GPIO_MODE_INPUT;
        echo_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
        echo_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        echo_cfg.intr_type = GPIO_INTR_ANYEDGE;
        err = gpio_config(&echo_cfg);
        if (err != ESP_OK) return err;

        TaskHandle_t created_handle = nullptr;
        BaseType_t created = xTaskCreatePinnedToCore(
            [](void* arg) { static_cast<Ultrasonic*>(arg)->task_loop(); },
            "ultrasonic_task",
            2048,
            this,
            task_priority,
            &created_handle,
            core_id
        );

        if (created != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
        task_handle_.store(created_handle);

        err = gpio_install_isr_service(0);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            vTaskDelete(created_handle);
            task_handle_.store(nullptr);
            return err;
        }

        err = gpio_isr_handler_add(pins_.echo, &Ultrasonic::echo_isr_handler, this);
        if (err != ESP_OK) {
            vTaskDelete(created_handle);
            task_handle_.store(nullptr);
            return err;
        }

        return ESP_OK;
    }

    // Non-blocking thread-safe read for the game loop (-1.0f if no valid echo)
    float get_distance_cm() const {
        return distance_cm_.load();
    }

    bool is_valid() const {
        return get_distance_cm() > 0.0f;
    }

private:
    void task_loop() {
        while (true) {
            float dist = measure_once(timeout_ms_);
            distance_cm_.store(dist);
            vTaskDelay(pdMS_TO_TICKS(sample_interval_ms_));
        }
    }

    float measure_once(uint32_t timeout_ms) {
        echo_start_us_.store(0);
        last_duration_us_.store(0);
        xTaskNotifyStateClear(nullptr);

        // Standard 10 us pulse on TRIG
        gpio_set_level(pins_.trig, 0);
        esp_rom_delay_us(2);
        gpio_set_level(pins_.trig, 1);
        esp_rom_delay_us(10);
        gpio_set_level(pins_.trig, 0);

        // Wait for ISR notification on ECHO falling edge
        uint32_t notified = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms));
        if (notified == 0) {
            echo_start_us_.store(0);
            return -1.0f;
        }

        int64_t duration = last_duration_us_.load();
        if (duration <= 0 || duration > static_cast<int64_t>(timeout_ms * 1000)) {
            return -1.0f;
        }

        // Clamp minimum physical range (~2 cm) for close objects
        float distance_cm = (static_cast<float>(duration) * 0.0343f) * 0.5f;
        return (distance_cm < 2.0f) ? 2.0f : distance_cm;
    }

    static void IRAM_ATTR echo_isr_handler(void* arg) {
        auto* self = static_cast<Ultrasonic*>(arg);
        int64_t now = esp_timer_get_time();

        int64_t start = self->echo_start_us_.load();
        if (start == 0) {
            if (gpio_get_level(self->pins_.echo) == 1) {
                self->echo_start_us_.store(now);
            }
        } else {
            self->last_duration_us_.store(now - start);
            self->echo_start_us_.store(0);

            BaseType_t higher_prio_woken = pdFALSE;
            TaskHandle_t handle = self->task_handle_.load();
            if (handle != nullptr) {
                vTaskNotifyGiveFromISR(handle, &higher_prio_woken);
                portYIELD_FROM_ISR(higher_prio_woken);
            }
        }
    }

    Pins pins_;
    std::atomic<TaskHandle_t> task_handle_{nullptr};
    std::atomic<float> distance_cm_{-1.0f};

    uint32_t sample_interval_ms_ = 60;
    uint32_t timeout_ms_ = 30;

    std::atomic<int64_t> echo_start_us_{0};
    std::atomic<int64_t> last_duration_us_{0};
};