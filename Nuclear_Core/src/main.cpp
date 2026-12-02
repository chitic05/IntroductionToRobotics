#include <algorithm>
#include <cstdio>
#include <cstdint>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "nvs.h"

#include "Photoresistor.hpp"
#include "Ultrasonic.hpp"
#include "LCD.hpp"
#include "Accelerometer.hpp"

#define LCD_RS GPIO_NUM_33
#define LCD_E  GPIO_NUM_25
#define LCD_D4 GPIO_NUM_26
#define LCD_D5 GPIO_NUM_27
#define LCD_D6 GPIO_NUM_14
#define LCD_D7 GPIO_NUM_13

#define PR_CHANNEL ADC_CHANNEL_0

#define ULTRASONIC_TRIG GPIO_NUM_19
#define ULTRASONIC_ECHO GPIO_NUM_18

#define BUZZER_PIN GPIO_NUM_5

constexpr int PR_COVERED_THRESHOLD = 1200;
constexpr const char* NVS_NAMESPACE = "reactor";
constexpr const char* NVS_BEST_KEY  = "best_sec";

// --- ICONITE 8x5 (0 si 1) ---

// Slot 0: Ventilator - Frame 1 (Pale elicoidale + / -)
constexpr uint8_t VENT_FRAME_1[8][5] = {
    {0, 1, 1, 1, 0},
    {0, 0, 1, 0, 0},
    {1, 0, 1, 0, 1},
    {1, 1, 1, 1, 1},
    {1, 0, 1, 0, 1},
    {0, 0, 1, 0, 0},
    {0, 1, 1, 1, 0},
    {0, 0, 0, 0, 0}
};

// Slot 1: Ventilator - Frame 2 (Pale inclinate in rotatie)
constexpr uint8_t VENT_FRAME_2[8][5] = {
    {1, 1, 0, 0, 1},
    {1, 1, 0, 1, 1},
    {0, 1, 1, 1, 0},
    {0, 0, 1, 0, 0},
    {0, 1, 1, 1, 0},
    {1, 1, 0, 1, 1},
    {1, 0, 0, 1, 1},
    {0, 0, 0, 0, 0}
};

// Slot 2: Picatura de apa (Fisura)
constexpr uint8_t WATER_DROP[8][5] = {
    {0, 0, 1, 0, 0},
    {0, 0, 1, 0, 0},
    {0, 1, 1, 1, 0},
    {0, 1, 1, 1, 0},
    {1, 1, 1, 1, 1},
    {1, 1, 0, 1, 1},
    {0, 1, 1, 1, 0},
    {0, 0, 0, 0, 0}
};

enum Slot : uint8_t {
    SLOT_VENT_1 = 0,
    SLOT_VENT_2 = 1,
    SLOT_WATER  = 2
};

// --- BUZZER (LEDC PWM) ---

void init_buzzer() {
    ledc_timer_config_t timer_conf = {};
    timer_conf.speed_mode      = LEDC_LOW_SPEED_MODE;
    timer_conf.duty_resolution = LEDC_TIMER_10_BIT;
    timer_conf.timer_num       = LEDC_TIMER_0;
    timer_conf.freq_hz         = 1000;
    timer_conf.clk_cfg         = LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&timer_conf));

    ledc_channel_config_t ch_conf = {};
    ch_conf.gpio_num   = BUZZER_PIN;
    ch_conf.speed_mode = LEDC_LOW_SPEED_MODE;
    ch_conf.channel    = LEDC_CHANNEL_0;
    ch_conf.intr_type  = LEDC_INTR_DISABLE;
    ch_conf.timer_sel  = LEDC_TIMER_0;
    ch_conf.duty       = 0;
    ch_conf.hpoint     = 0;
    ESP_ERROR_CHECK(ledc_channel_config(&ch_conf));
}

void play_tone(uint32_t freq_hz, uint32_t duration_ms) {
    if (freq_hz > 0) {
        ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, freq_hz);
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 512); // 50% duty cycle
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    }
    vTaskDelay(pdMS_TO_TICKS(duration_ms));
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void play_start_sound() {
    // Sunet ascendent de pornire reactor 
    play_tone(523, 90);
    vTaskDelay(pdMS_TO_TICKS(20));
    play_tone(659, 90);
    vTaskDelay(pdMS_TO_TICKS(20));
    play_tone(1047, 180);
}

void play_gameover_sound() {
    // Sunet descendent de alarma / oprire reactor 
    play_tone(440, 160);
    vTaskDelay(pdMS_TO_TICKS(30));
    play_tone(311, 180);
    vTaskDelay(pdMS_TO_TICKS(30));
    play_tone(165, 450);
}

// --- HELPERS ---

float rand_float(float min_val, float max_val) {
    uint32_t r = esp_random();
    float norm = static_cast<float>(r) / static_cast<float>(UINT32_MAX);
    return min_val + norm * (max_val - min_val);
}

void init_nvs() {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

uint32_t load_best_score() {
    nvs_handle_t handle;
    uint32_t best = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u32(handle, NVS_BEST_KEY, &best);
        nvs_close(handle);
    }
    return best;
}

void save_best_score(uint32_t new_best) {
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u32(handle, NVS_BEST_KEY, new_best);
        nvs_commit(handle);
        nvs_close(handle);
    }
}

struct GameContext {
    LCD* lcd = nullptr;
    Photoresistor* pr = nullptr;
    Ultrasonic* ultrasonic = nullptr;
    Accelerometer* mpu = nullptr;

    TaskHandle_t start_handle = nullptr;
    TaskHandle_t playing_handle = nullptr;
    TaskHandle_t gameover_handle = nullptr;

    uint32_t survival_sec = 0;
    uint32_t best_sec = 0;
    bool is_new_best = false;
    const char* fail_reason = "MELTDOWN";
};

// 1. TASK START: Afiseaza titlul, Best Score din NVS si asteapta shake
void start_task(void* arg) {
    auto* ctx = static_cast<GameContext*>(arg);

    // Ignora miscarea de la conectarea cablului USB o singura data la boot
    vTaskDelay(pdMS_TO_TICKS(600));

    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        ctx->lcd->clear();
        ctx->lcd->set_cursor(0, 0);
        ctx->lcd->print(" REACTOR  CORE  ");

        char line1[17];
        snprintf(line1, sizeof(line1), "Best:%3lus SHAKE!", static_cast<unsigned long>(ctx->best_sec));
        ctx->lcd->set_cursor(0, 1);
        ctx->lcd->print(line1);

        bool frame = false;
        while (true) {
            ctx->lcd->set_cursor(0, 0);
            ctx->lcd->write_char(frame ? SLOT_VENT_1 : SLOT_VENT_2);
            ctx->lcd->set_cursor(15, 0);
            ctx->lcd->write_char(frame ? SLOT_VENT_1 : SLOT_VENT_2);
            frame = !frame;

            if (ctx->mpu->is_valid() && ctx->mpu->is_shaken(1.2f)) {
                play_start_sound();
                xTaskNotifyGive(ctx->playing_handle);
                break;
            }

            vTaskDelay(pdMS_TO_TICKS(130));
        }
    }
}

// 2. TASK PLAYING: Gestioneaza temperatura, stage-urile si evenimentele random
void playing_task(void* arg) {
    auto* ctx = static_cast<GameContext*>(arg);

    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        ctx->lcd->clear();
        ctx->is_new_best = false;

        float temperature = 50.0f;
        bool leak_active = false;
        float leak_timer = 0.0f;

        bool vent_active = false;
        float vent_timer = 0.0f;

        float next_spawn_in = rand_float(2.0f, 4.5f);
        bool vent_anim = false;
        uint32_t loop_ticks = 0;

        int64_t start_us = esp_timer_get_time();
        int64_t last_us = start_us;

        while (true) {
            int64_t now_us = esp_timer_get_time();
            float dt = static_cast<float>(now_us - last_us) / 1000000.0f;
            last_us = now_us;

            uint32_t elapsed_sec = static_cast<uint32_t>((now_us - start_us) / 1000000LL);
            ctx->survival_sec = elapsed_sec;

            // --- STAGE-URI DE DIFICULTATE ---
            int stage = 1;
            float min_dur = 7.0f, max_dur = 9.0f;
            float min_cd  = 3.5f, max_cd  = 7.0f;

            if (elapsed_sec >= 45) {
                stage = 3;
                min_dur = 3.2f; max_dur = 4.5f;
                min_cd  = 1.2f; max_cd  = 3.2f;
            } else if (elapsed_sec >= 20) {
                stage = 2;
                min_dur = 5.0f; max_dur = 6.5f;
                min_cd  = 2.2f; max_cd  = 4.8f;
            }

            // --- 1. TEMPERATURA (ULTRASONIC) ---
            float dist = ctx->ultrasonic->get_distance_cm();
            if (dist > 0.0f && dist < 10.0f) {
                temperature += 14.0f * dt;
            } else if (dist < 0.0f || dist > 20.0f) {
                temperature -= 10.0f * dt;
            }

            if (temperature <= 0.0f) {
                ctx->fail_reason = "TEMP 0% (COLD)";
                xTaskNotifyGive(ctx->gameover_handle);
                break;
            }
            if (temperature >= 100.0f) {
                ctx->fail_reason = "MELTDOWN 100%!";
                xTaskNotifyGive(ctx->gameover_handle);
                break;
            }

            // --- 2. SPAWN EVENIMENTE RANDOM ---
            next_spawn_in -= dt;
            if (next_spawn_in <= 0.0f) {
                uint32_t roll = esp_random() % 100;

                if (!leak_active && !vent_active) {
                    if (roll < 45) {
                        leak_active = true;
                        leak_timer = rand_float(min_dur, max_dur);
                    } else if (roll < 90 || stage == 1) {
                        vent_active = true;
                        vent_timer = rand_float(min_dur, max_dur);
                    } else {
                        leak_active = true;
                        vent_active = true;
                        leak_timer = rand_float(min_dur, max_dur) + 1.0f;
                        vent_timer = rand_float(min_dur, max_dur) + 1.0f;
                    }
                } else if (!leak_active && stage >= 2 && roll < 65) {
                    leak_active = true;
                    leak_timer = rand_float(min_dur, max_dur);
                } else if (!vent_active && stage >= 2 && roll < 65) {
                    vent_active = true;
                    vent_timer = rand_float(min_dur, max_dur);
                }

                next_spawn_in = rand_float(min_cd, max_cd);
            }

            // --- 3. VERIFICARE & TIMER FISURA APA (FOTOREZISTOR) ---
            if (leak_active) {
                leak_timer -= dt;
                int light_val = ctx->pr->read_raw();
                if (light_val >= 0 && light_val < PR_COVERED_THRESHOLD) {
                    leak_active = false;
                } else if (leak_timer <= 0.0f) {
                    ctx->fail_reason = "FLOODED (LEAK)";
                    xTaskNotifyGive(ctx->gameover_handle);
                    break;
                }
            }

            // --- 4. VERIFICARE & TIMER VENT BLOCAT (ACCELEROMETRU) ---
            if (vent_active) {
                vent_timer -= dt;
                if (ctx->mpu->is_valid() && ctx->mpu->is_shaken(1.2f)) {
                    vent_active = false;
                } else if (vent_timer <= 0.0f) {
                    ctx->fail_reason = "VENT JAMMED!";
                    xTaskNotifyGive(ctx->gameover_handle);
                    break;
                }
            }

            // --- 5. RANDARE LCD (16x2) ---
            char line0[17];
            snprintf(line0, sizeof(line0), "S%d T:%3d%% %4lus",
                     stage,
                     static_cast<int>(temperature),
                     static_cast<unsigned long>(elapsed_sec));
            ctx->lcd->set_cursor(0, 0);
            ctx->lcd->print(line0);

            ctx->lcd->set_cursor(0, 1);
            if (!leak_active && !vent_active) {
                ctx->lcd->print("STATUS: NORMAL  ");
            } else {
                if (leak_active) {
                    ctx->lcd->write_char(SLOT_WATER);
                    char b1[8];
                    snprintf(b1, sizeof(b1), ":%2.1fs  ", leak_timer);
                    ctx->lcd->print(b1);
                } else {
                    ctx->lcd->print("        ");
                }

                if (vent_active) {
                    ctx->lcd->write_char(vent_anim ? static_cast<char>(SLOT_VENT_1)
                                                   : static_cast<char>(SLOT_VENT_2));
                    char b2[8];
                    snprintf(b2, sizeof(b2), ":%2.1fs  ", vent_timer);
                    ctx->lcd->print(b2);
                } else {
                    ctx->lcd->print("        ");
                }
            }

            if (++loop_ticks % 2 == 0) {
                vent_anim = !vent_anim;
            }

            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

// 3. TASK GAME OVER: Actualizeaza NVS daca e record, reda sunetul si afiseaza scorul
void gameover_task(void* arg) {
    auto* ctx = static_cast<GameContext*>(arg);

    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        if (ctx->survival_sec > ctx->best_sec) {
            ctx->best_sec = ctx->survival_sec;
            ctx->is_new_best = true;
            save_best_score(ctx->best_sec);
        }

        ctx->lcd->clear();
        ctx->lcd->set_cursor(0, 0);
        ctx->lcd->print(ctx->fail_reason);

        char line1[17];
        if (ctx->is_new_best) {
            snprintf(line1, sizeof(line1), "NEW BEST: %4lus!", static_cast<unsigned long>(ctx->best_sec));
        } else {
            snprintf(line1, sizeof(line1), "Score:%lus B:%lus",
                     static_cast<unsigned long>(ctx->survival_sec),
                     static_cast<unsigned long>(ctx->best_sec));
        }
        ctx->lcd->set_cursor(0, 1);
        ctx->lcd->print(line1);

        play_gameover_sound();

        vTaskDelay(pdMS_TO_TICKS(600));

        while (true) {
            if (ctx->mpu->is_valid() && ctx->mpu->is_shaken(1.2f)) {
                vTaskDelay(pdMS_TO_TICKS(300));
                xTaskNotifyGive(ctx->start_handle);
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

extern "C" void app_main() {
    init_nvs();
    init_buzzer();

    static LCD lcd({LCD_RS, LCD_E, LCD_D4, LCD_D5, LCD_D6, LCD_D7});
    lcd.init();

    lcd.create_char(SLOT_VENT_1, VENT_FRAME_1);
    lcd.create_char(SLOT_VENT_2, VENT_FRAME_2);
    lcd.create_char(SLOT_WATER,  WATER_DROP);

    static Photoresistor pr(Photoresistor::Config{.channel = PR_CHANNEL});
    ESP_ERROR_CHECK(pr.init());

    static Ultrasonic ultrasonic({ULTRASONIC_TRIG, ULTRASONIC_ECHO});
    ESP_ERROR_CHECK(ultrasonic.init());

    static Accelerometer mpu({});
    ESP_ERROR_CHECK(mpu.init());

    static GameContext ctx{
        .lcd = &lcd,
        .pr = &pr,
        .ultrasonic = &ultrasonic,
        .mpu = &mpu,
        .best_sec = load_best_score()
    };

    xTaskCreate(start_task,    "state_start",    3072, &ctx, 4, &ctx.start_handle);
    xTaskCreate(playing_task,  "state_playing",  4096, &ctx, 4, &ctx.playing_handle);
    xTaskCreate(gameover_task, "state_gameover", 3072, &ctx, 4, &ctx.gameover_handle);

    xTaskNotifyGive(ctx.start_handle);
}