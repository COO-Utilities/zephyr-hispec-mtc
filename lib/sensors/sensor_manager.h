/**
 * @file sensor_manager.h
 * @brief Multi-sensor management and coordination
 */

#ifndef SENSOR_MANAGER_H
#define SENSOR_MANAGER_H

#include "../config/config.h"
#include <stdint.h>
#include <zephyr/device.h>

/**
 * Sensor reading status
 */
typedef enum {
    SENSOR_STATUS_OK = 0,
    SENSOR_STATUS_NOT_READY = -1,
    SENSOR_STATUS_READ_ERROR = -2,
    SENSOR_STATUS_OUT_OF_RANGE = -3,
    SENSOR_STATUS_DISCONNECTED = -4
} sensor_status_t;

/**
 * Sensor reading structure
 */
typedef struct {
    float temperature_kelvin;
    int64_t timestamp_ms;
    sensor_status_t status;
} sensor_reading_t;

/**
 * Initialize sensor manager
 * @param config Pointer to thermal configuration
 * @return 0 on success, negative error code on failure
 */
int sensor_manager_init(const thermal_config_t *config);

/**
 * Read all enabled sensors
 * Called periodically by sensor thread
 * @return 0 on success, negative if any sensor failed
 */
int sensor_manager_read_all(void);

/**
 * Read the enabled sensors on one ADC
 * Called periodically by that ADC's sensor thread
 * @param adc_dev ADC device, or NULL for every sensor
 * @return 0 on success, negative if any sensor failed
 */
int sensor_manager_read_device(const struct device *adc_dev);

/**
 * Get latest reading for a specific sensor
 * @param sensor_id Sensor ID string
 * @param reading Pointer to store reading
 * @return 0 on success, negative error code on failure
 */
int sensor_manager_get_reading(const char *sensor_id, sensor_reading_t *reading);

/**
 * Get average temperature from multiple sensors
 * @param sensor_ids Array of sensor ID strings
 * @param num_sensors Number of sensors to average
 * @param avg_temp Pointer to store average temperature
 * @return 0 on success, negative error code on failure
 */
int sensor_manager_get_average(const char *sensor_ids[], int num_sensors, float *avg_temp);

/**
 * Check if a sensor reading is valid
 * @param sensor_id Sensor ID string
 * @return true if valid, false otherwise
 */
bool sensor_manager_is_valid(const char *sensor_id);

/**
 * Get the number of configured sensors
 * @return sensor count
 */
int sensor_manager_get_count(void);

/**
 * Get the ID of the sensor at an index, for enumeration
 * @param index Sensor index in [0, sensor_manager_get_count())
 * @return ID string, or NULL if index is out of range
 */
const char *sensor_manager_get_id_at(int index);

#endif /* SENSOR_MANAGER_H */
