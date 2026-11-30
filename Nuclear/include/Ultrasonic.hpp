#pragma once

#include <cstdint>
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

class Ultrasonic {
public:
    struct Pins {
        gpio_num_t trig;
        gpio_num_t echo;
    };

    explicit Ultrasonic(const Pins& pins) : pins_(pins) {}

    esp_err_t init() {
        // Configurează pinul TRIG ca ieșire (OUTPUT)
        gpio_config_t trig_conf = {};
        trig_conf.pin_bit_mask = (1ULL << pins_.trig);
        trig_conf.mode = GPIO_MODE_OUTPUT;
        trig_conf.pull_up_en = GPIO_PULLUP_DISABLE;
        trig_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
        trig_conf.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&trig_conf);
        gpio_set_level(pins_.trig, 0);

        // Configurează pinul ECHO ca intrare cu întrerupere pe ambele fronturi (LOW->HIGH și HIGH->LOW)
        gpio_config_t echo_conf = {};
        echo_conf.pin_bit_mask = (1ULL << pins_.echo);
        echo_conf.mode = GPIO_MODE_INPUT;
        echo_conf.pull_up_en = GPIO_PULLUP_DISABLE;
        echo_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
        echo_conf.intr_type = GPIO_INTR_ANYEDGE;
        gpio_config(&echo_conf);

        // Instalează serviciul global de întreruperi GPIO (o singură dată)
        install_isr_service_once();

        // Atașează funcția ISR pentru acest senzor (trimite 'this' ca argument)
        return gpio_isr_handler_add(pins_.echo, &Ultrasonic::echo_isr_handler, this);
    }

    // Pornește o măsurătoare (durează ~12us și nu blochează CPU-ul)
    void trigger() {
        ready_ = false;
        trigger_time_us_ = esp_timer_get_time();

        gpio_set_level(pins_.trig, 0);
        esp_rom_delay_us(2);
        gpio_set_level(pins_.trig, 1);
        esp_rom_delay_us(10);
        gpio_set_level(pins_.trig, 0);
    }

    // Returnează true dacă a sosit ecoul de la ultimul trigger()
    bool is_ready() const {
        return ready_;
    }

    // Returnează distanța în cm fără să blocheze, sau -1.0f dacă nu a primit răspuns / out of range
    float get_cm(uint32_t timeout_us = 30000) const {
        if (!ready_) {
            return -1.0f;
        }

        int64_t duration = last_duration_us_;
        if (duration <= 0 || duration > timeout_us) {
            return -1.0f;
        }

        return (static_cast<float>(duration) * 0.0343f) * 0.5f;
    }

private:
    Pins pins_;
    volatile int64_t trigger_time_us_ = 0;
    volatile int64_t echo_start_us_ = 0;
    volatile int64_t last_duration_us_ = -1;
    volatile bool ready_ = false;

    static void install_isr_service_once() {
        static bool installed = false;
        if (!installed) {
            esp_err_t err = gpio_install_isr_service(0);
            if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
                installed = true;
            }
        }
    }

    // Această funcție rulează direct în întrerupere hardware (IRAM_ATTR)
    static void IRAM_ATTR echo_isr_handler(void* arg) {
        auto* self = static_cast<Ultrasonic*>(arg);
        int64_t now = esp_timer_get_time();

        if (gpio_get_level(self->pins_.echo) == 1) {
            // Front crescător: unda a plecat, pornim cronometrul
            self->echo_start_us_ = now;
        } else {
            // Front descrescător: ecoul s-a întors, calculăm durata
            self->last_duration_us_ = now - self->echo_start_us_;
            self->ready_ = true;
        }
    }
};