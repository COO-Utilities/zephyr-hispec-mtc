/**
 * @file sensor_manager.c
 * @brief Multi-sensor management implementation
 */

#include "sensor_manager.h"
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/drivers/adc.h>
#include <math.h>
#include <string.h>

LOG_MODULE_REGISTER(sensor_manager, LOG_LEVEL_INF);

/* Maximum number of sensors we can manage */
#define MAX_MANAGED_SENSORS 16

/* Sensor reading cache */
static struct {
    char id[MAX_ID_LENGTH];
    sensor_reading_t reading;
    bool valid;
} sensor_cache[MAX_MANAGED_SENSORS];

static int num_sensors = 0;
static const thermal_config_t *config_ptr = NULL;

/* Thread-safe mutex for sensor readings */
K_MUTEX_DEFINE(sensor_mutex);

int sensor_manager_init(const thermal_config_t *config)
{
    if (config == NULL) {
        LOG_ERR("Config is NULL");
        return -1;
    }

    config_ptr = config;
    num_sensors = config->number_of_sensors;

    if (num_sensors > MAX_MANAGED_SENSORS) {
        LOG_ERR("Too many sensors: %d (max %d)", num_sensors, MAX_MANAGED_SENSORS);
        return -2;
    }

    /* Initialize sensor cache */
    memset(sensor_cache, 0, sizeof(sensor_cache));
    for (int i = 0; i < num_sensors; i++) {
        strncpy(sensor_cache[i].id, config->sensors[i].id, MAX_ID_LENGTH - 1);
        sensor_cache[i].valid = false;
        
        /* Check if ADC device is ready if configured */
        /* Check if ADC device is ready if configured */
        const struct adc_dt_spec *adc = (const struct adc_dt_spec *)config->sensors[i].driver_data;
        if (adc != NULL) {
            if (!adc_is_ready_dt(adc)) {
                LOG_ERR("ADC device not ready for sensor %s", config->sensors[i].id);
                return -3;
            }

            int ret = adc_channel_setup_dt(adc);
            if (ret != 0) {
                LOG_ERR("Failed to setup ADC channel for sensor %s: %d", config->sensors[i].id, ret);
                return -4;
            }
        }
    }

    LOG_INF("Sensor manager initialized with %d sensors", num_sensors);
    return 0;
}

/* IEC 60751 Callendar-Van Dusen coefficients; the C term below 0 °C adds under 1 mK above -20 °C */
#define CVD_A 3.9083e-3f
#define CVD_B -5.775e-7f
#define AD7124_BIPOLAR_ZERO 8388608.0f  /* 2^23: offset-binary code of 0 V */

static float rtd_celsius(const sensor_config_t *sensor, int32_t code)
{
    float ratio = ((float)(uint32_t)code - AD7124_BIPOLAR_ZERO) / AD7124_BIPOLAR_ZERO;
    float r_rtd = ratio * sensor->reference_resistance / (float)sensor->adc_gain;
    float r_ratio = r_rtd / sensor->nominal_resistance;
    float cvd = (-CVD_A + sqrtf(CVD_A * CVD_A - 4.0f * CVD_B * (1.0f - r_ratio))) / (2.0f * CVD_B);

    LOG_DBG("Sensor %s: raw %d, %.3f Ohm, %.3f C", sensor->id, code, (double)r_rtd, (double)cvd);
    return cvd * (1.0f + sensor->gain_error) + sensor->offset_kelvin;
}

static float internal_temp_celsius(int32_t code)
{
    /* AD7124 on-chip sensor: 13584 codes per K above 0x800000, gain 1, internal reference */
    return ((float)((uint32_t)code & 0xFFFFFF) - AD7124_BIPOLAR_ZERO) / 13584.0f - 272.5f;
}

/* Convert one sensor outside the cache lock, so sensors on other ADCs read in parallel */
static int read_sensor(int i)
{
    const sensor_config_t *sensor = &config_ptr->sensors[i];
    const struct adc_dt_spec *adc = (const struct adc_dt_spec *)sensor->driver_data;
    float temp_c = 0.0f;
    int ret = -1;

    if (adc != NULL) {
        int32_t buf;
        struct adc_sequence sequence = {
            .buffer = &buf,
            .buffer_size = sizeof(buf),
        };

        adc_sequence_init_dt(adc, &sequence);
        ret = adc_read_dt(adc, &sequence);
        if (ret == 0 && sensor->type == SENSOR_TYPE_INTERNAL_TEMP) {
            temp_c = internal_temp_celsius(buf);
        } else if (ret == 0 && sensor->type == SENSOR_TYPE_P_RTD) {
            temp_c = rtd_celsius(sensor, buf);
        }
    }

    k_mutex_lock(&sensor_mutex, K_FOREVER);
    if (ret == 0) {
        sensor_cache[i].reading.temperature_kelvin = temp_c + 273.15f;
        sensor_cache[i].reading.timestamp_ms = k_uptime_get();
        sensor_cache[i].reading.status = SENSOR_STATUS_OK;
        sensor_cache[i].valid = true;
    } else {
        sensor_cache[i].reading.status = SENSOR_STATUS_READ_ERROR;
        sensor_cache[i].valid = false;
    }
    k_mutex_unlock(&sensor_mutex);

    if (ret != 0) {
        LOG_WRN("Failed to read sensor %s: %d", sensor->id, ret);
    }
    return ret;
}

int sensor_manager_read_all(void)
{
    return sensor_manager_read_device(NULL);
}

int sensor_manager_read_device(const struct device *adc_dev)
{
    int errors = 0;

    for (int i = 0; i < num_sensors; i++) {
        const struct adc_dt_spec *adc =
            (const struct adc_dt_spec *)config_ptr->sensors[i].driver_data;

        if (!config_ptr->sensors[i].enabled ||
            (adc_dev != NULL && (adc == NULL || adc->dev != adc_dev))) {
            continue;
        }
        if (read_sensor(i) != 0) {
            errors++;
        }
    }

    return (errors > 0) ? -errors : 0;
}

int sensor_manager_get_reading(const char *sensor_id, sensor_reading_t *reading)
{
    if (sensor_id == NULL || reading == NULL) {
        return -1;
    }

    k_mutex_lock(&sensor_mutex, K_FOREVER);

    /* Find sensor in cache */
    int idx = -1;
    for (int i = 0; i < num_sensors; i++) {
        if (strcmp(sensor_cache[i].id, sensor_id) == 0) {
            idx = i;
            break;
        }
    }

    if (idx < 0) {
        k_mutex_unlock(&sensor_mutex);
        LOG_ERR("Sensor %s not found", sensor_id);
        return -2;
    }

    if (!sensor_cache[idx].valid) {
        k_mutex_unlock(&sensor_mutex);
        return -3;
    }

    /* Copy reading */
    memcpy(reading, &sensor_cache[idx].reading, sizeof(sensor_reading_t));

    k_mutex_unlock(&sensor_mutex);
    return 0;
}

int sensor_manager_get_average(const char *sensor_ids[], int num_sensors_to_avg, float *avg_temp)
{
    if (sensor_ids == NULL || avg_temp == NULL || num_sensors_to_avg <= 0) {
        return -1;
    }

    float sum = 0.0f;
    int valid_count = 0;

    k_mutex_lock(&sensor_mutex, K_FOREVER);

    for (int i = 0; i < num_sensors_to_avg; i++) {
        /* Find sensor in cache */
        int idx = -1;
        for (int j = 0; j < num_sensors; j++) {
            if (strcmp(sensor_cache[j].id, sensor_ids[i]) == 0) {
                idx = j;
                break;
            }
        }

        if (idx >= 0 && sensor_cache[idx].valid) {
            sum += sensor_cache[idx].reading.temperature_kelvin;
            valid_count++;
        }
    }

    k_mutex_unlock(&sensor_mutex);

    if (valid_count == 0) {
        LOG_WRN("No valid sensors for averaging");
        return -2;
    }

    *avg_temp = sum / (float)valid_count;
    return 0;
}

bool sensor_manager_is_valid(const char *sensor_id)
{
    if (sensor_id == NULL) {
        return false;
    }

    k_mutex_lock(&sensor_mutex, K_FOREVER);

    bool valid = false;
    for (int i = 0; i < num_sensors; i++) {
        if (strcmp(sensor_cache[i].id, sensor_id) == 0) {
            valid = sensor_cache[i].valid;
            break;
        }
    }

    k_mutex_unlock(&sensor_mutex);
    return valid;
}

int sensor_manager_get_count(void)
{
    return num_sensors;
}

/* IDs are set once at init and never mutated, so no lock is needed here */
const char *sensor_manager_get_id_at(int index)
{
    if (index < 0 || index >= num_sensors) {
        return NULL;
    }
    return sensor_cache[index].id;
}
