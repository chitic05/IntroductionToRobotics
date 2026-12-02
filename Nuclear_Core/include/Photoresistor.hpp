#pragma once

#include <cstdint>
#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"

class Photoresistor {
public:
    struct Config {
        adc_unit_t unit = ADC_UNIT_1;
        adc_channel_t channel;               // e.g., ADC_CHANNEL_6 (GPIO34 on ESP32)
        adc_atten_t atten = ADC_ATTEN_DB_12; // Full 0 - 3.3V range
    };

    explicit Photoresistor(const Config& cfg) : cfg_(cfg) {}

    esp_err_t init() {
        adc_handle_ = get_or_create_unit(cfg_.unit);
        if (adc_handle_ == nullptr) {
            return ESP_FAIL;
        }

        adc_oneshot_chan_cfg_t chan_cfg = {};
        chan_cfg.bitwidth = ADC_BITWIDTH_12; // 12-bit: 0 to 4095
        chan_cfg.atten = cfg_.atten;
        return adc_oneshot_config_channel(adc_handle_, cfg_.channel, &chan_cfg);
    }

    // Returns raw 12-bit ADC value (0 - 4095), or -1 on error
    int read_raw() const {
        if (adc_handle_ == nullptr) {
            return -1;
        }
        int raw = 0;
        if (adc_oneshot_read(adc_handle_, cfg_.channel, &raw) != ESP_OK) {
            return -1;
        }
        return raw;
    }

    // Returns brightness from 0.0% to 100.0%
    // Set invert = true if LDR is connected to GND instead of 3.3V
    float read_percent(bool invert = false) const {
        int raw = read_raw();
        if (raw < 0) {
            return -1.0f;
        }

        float pct = (static_cast<float>(raw) / 4095.0f) * 100.0f;
        return invert ? (100.0f - pct) : pct;
    }

private:
    Config cfg_;
    adc_oneshot_unit_handle_t adc_handle_ = nullptr;

    // Ensures each ADC unit (ADC_UNIT_1 / ADC_UNIT_2) is initialized only once
    adc_oneshot_unit_handle_t get_or_create_unit(adc_unit_t unit) {
        static adc_oneshot_unit_handle_t unit_handles[2] = {nullptr, nullptr};
        int idx = (unit == ADC_UNIT_1) ? 0 : 1;

        if (unit_handles[idx] == nullptr) {
            adc_oneshot_unit_init_cfg_t unit_cfg = {};
            unit_cfg.unit_id = unit;
            if (adc_oneshot_new_unit(&unit_cfg, &unit_handles[idx]) != ESP_OK) {
                return nullptr;
            }
        }
        return unit_handles[idx];
    }
};