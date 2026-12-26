#include "TPS546.h"
#include "INA260.h"

#include "global_state.h"
#include "device_config.h"
#include "power.h"
#include "esp_timer.h"
#include <pthread.h>
#include <math.h>

static pthread_mutex_t energy_sample_lock = PTHREAD_MUTEX_INITIALIZER;
static float energy_sample_watts;
static int64_t energy_sample_time_us;
static bool energy_sample_valid;

// Snapshot matched regulator measurements; never claim stale or
// substituted cache values are fresh board energy observations.
bool Power_get_board_energy_sample(float *watts)
{
    pthread_mutex_lock(&energy_sample_lock);
    const int64_t now = esp_timer_get_time();
    const bool valid = energy_sample_valid && now >= energy_sample_time_us &&
        now - energy_sample_time_us <= 1000000;
    if (valid) *watts = energy_sample_watts;
    pthread_mutex_unlock(&energy_sample_lock);
    return valid;
}

void Power_get_output(GlobalState * GLOBAL_STATE, float * power_out, float * current_out)
{
    float cur_val = 0.0f;
    float pow_val = 0.0f;
    bool measured = false;
    const int64_t begin_us = esp_timer_get_time();

    if (GLOBAL_STATE->DEVICE_CONFIG.TPS546) {
        float iout, vout;
        measured = TPS546_get_output_checked(&iout, &vout);
        cur_val = iout * 1000.0f;
        // The power reading from the TPS546 is only it's output power. So the rest of the Bitaxe power is not accounted for.
        pow_val   = vout * iout;
        pow_val  += GLOBAL_STATE->DEVICE_CONFIG.family.power_offset;  // Add offset for the rest of the Bitaxe power. TODO: this better.
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.INA260) {
        measured = false; // INA260 legacy getter has no validity contract.
        cur_val = INA260_read_current();
        pow_val = INA260_read_power() / 1000.0f;
    }

    *current_out = cur_val;
    *power_out   = pow_val;

    const int64_t end_us = esp_timer_get_time();
    pthread_mutex_lock(&energy_sample_lock);
    energy_sample_valid = measured && end_us >= begin_us &&
        end_us - begin_us <= 250000 && isfinite(pow_val) && pow_val > 0;
    energy_sample_watts = pow_val;
    energy_sample_time_us = end_us;
    pthread_mutex_unlock(&energy_sample_lock);
}

float Power_get_input_voltage(GlobalState * GLOBAL_STATE)
{
    if (GLOBAL_STATE->DEVICE_CONFIG.TPS546) {
        return TPS546_get_vin() * 1000.0;
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.INA260) {
        return INA260_read_voltage();
    }
    
    return 0.0;
}

float Power_get_vreg_temp(GlobalState * GLOBAL_STATE)
{
    if (GLOBAL_STATE->DEVICE_CONFIG.TPS546) {
        return TPS546_get_temperature();
    }

    return 0.0;
}
