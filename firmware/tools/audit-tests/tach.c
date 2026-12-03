#include <stdint.h>
#include <stdio.h>
#include <assert.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define EMC2101_TACH_LSB 0
#define EMC2101_TACH_MSB 1
static int emc2101_dev_handle,fail_read;static unsigned period;
static int i2c_bitaxe_register_read(int h,int reg,uint8_t*out,int n){(void)h;(void)n;if(fail_read==reg+1)return -1;*out=reg?period>>8:period&255;return 0;}
uint16_t EMC2101_get_fan_speed(void)
{
    uint8_t tach_lsb = 0, tach_msb = 0;
    uint16_t reading;
    uint16_t RPM;
    esp_err_t err;

    err = i2c_bitaxe_register_read(emc2101_dev_handle, EMC2101_TACH_LSB, &tach_lsb, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read fan speed LSB: %s", esp_err_to_name(err));
        return 0;
    }

    err = i2c_bitaxe_register_read(emc2101_dev_handle, EMC2101_TACH_MSB, &tach_msb, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read fan speed MSB: %s", esp_err_to_name(err));
        return 0;
    }

    // ESP_LOGI(TAG, "Raw Fan Speed = %02X %02X", tach_msb, tach_lsb);

    reading = tach_lsb | (tach_msb << 8);
    if (reading == 0) { ESP_LOGW(TAG, "Invalid zero tach period"); return 0; }
    RPM = 5400000 / reading;

    // ESP_LOGI(TAG, "Fan Speed = %d RPM", RPM);
    if (RPM == 82) {
        return 0;
    }
    return RPM;
}int main(void){for(period=0;period<65536;period++){unsigned expected=period?(uint16_t)(5400000/period):0;if(expected==82)expected=0;assert(EMC2101_get_fan_speed()==expected);}for(fail_read=1;fail_read<3;fail_read++)assert(!EMC2101_get_fan_speed());puts("PASS all 65536 tach periods and both read failures");}
