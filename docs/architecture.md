# Thermal Controller Architecture

## System Overview

```mermaid
graph TB
    subgraph "Hardware"
        AD7124[AD7124-8 ADC<br/>SPI1]
        TPS[TPS55287-Q1<br/>I2C<br/>Not bound in app/]
        RTD[Penguin PT1000 RTDs]
    end

    subgraph "app/src"
        MAIN[main.c<br/>Initialization<br/>Supervisor loop]
        SENSOR_THREAD[Sensor thread<br/>500 ms sleep<br/>Priority 5]
        CONTROL_THREAD[Control thread<br/>500 ms sleep<br/>Priority 7]
        MQTT_IF[mqtt_interface.c<br/>Telemetry every 2 s]
        MQTT_THREAD[mqtt thread<br/>20 ms loop<br/>Priority 8]
        EXEC_THREAD[cmd_exec thread<br/>Priority 8]
    end

    subgraph "lib/config"
        CONFIG[config.c<br/>Hardcoded defaults]
        CONFIG_DATA[thermal_config_t<br/>Sensors, heaters, loops]
    end

    subgraph "lib/sensors"
        SENSOR_MGR[sensor_manager.c<br/>Multi-sensor management]
        SENSOR_CACHE[Sensor reading cache<br/>Mutex]
    end

    subgraph "lib/heaters"
        HEATER_MGR[heater_manager.c<br/>Power distribution]
        HEATER_STATE[Heater state cache<br/>Mutex]
    end

    subgraph "lib/control"
        CONTROL_LOOP[control_loop.c<br/>Loop state, control_mutex]
    end

    subgraph "lib/commands"
        THERMAL_CMDS[thermal_commands.c<br/>Command table]
    end

    subgraph "lib/coo_commons"
        PID[pid.c<br/>PID algorithm]
        DISPATCH[command_dispatch.c<br/>MQTT and serial commands]
        MQTT_CLIENT[mqtt_client.c<br/>MQTT 5 client]
    end

    subgraph "drivers/regulator"
        TPS_DRV[tps55287q1<br/>Regulator driver]
    end

    subgraph "Zephyr RTOS"
        ZEPHYR_ADC[ADC API<br/>adi,ad7124-adc driver]
        ZEPHYR_SPI[SPI Driver]
        ZEPHYR_REG[Regulator API]
        ZEPHYR_I2C[I2C Driver]
        ZEPHYR_NET[Networking, DHCPv4, MQTT]
        KERNEL[Kernel<br/>Threading, Mutex, Logging]
    end

    %% Main connections
    MAIN -->|load defaults, override sensors| CONFIG
    MAIN -->|initialize| SENSOR_MGR
    MAIN -->|initialize| HEATER_MGR
    MAIN -->|initialize| CONTROL_LOOP
    MAIN -->|creates| SENSOR_THREAD
    MAIN -->|creates| CONTROL_THREAD
    MAIN -->|mqtt_interface_start| MQTT_IF
    MQTT_IF -->|creates| MQTT_THREAD
    MQTT_IF -->|creates| EXEC_THREAD

    %% Configuration connections
    CONFIG -->|provides| CONFIG_DATA
    CONFIG_DATA -->|used by| SENSOR_MGR
    CONFIG_DATA -->|used by| HEATER_MGR
    CONFIG_DATA -->|used by| CONTROL_LOOP

    %% Sensor thread flow
    SENSOR_THREAD -->|sensor_manager_read_all| SENSOR_MGR
    SENSOR_MGR -->|adc_read_dt| ZEPHYR_ADC
    ZEPHYR_ADC -->|SPI transfers| ZEPHYR_SPI
    ZEPHYR_SPI -->|hardware| AD7124
    AD7124 -->|analog input| RTD
    SENSOR_MGR -->|stores| SENSOR_CACHE

    %% Control thread flow
    CONTROL_THREAD -->|control_loop_update_all| CONTROL_LOOP
    CONTROL_LOOP -->|average temperature| SENSOR_MGR
    SENSOR_MGR -->|retrieves from| SENSOR_CACHE
    CONTROL_LOOP -->|runs| PID
    CONTROL_LOOP -->|heater_manager_distribute_power| HEATER_MGR

    %% Heater control flow
    HEATER_MGR -->|updates| HEATER_STATE
    HEATER_MGR -.->|only with a regulator device| ZEPHYR_REG
    ZEPHYR_REG -.-> TPS_DRV
    TPS_DRV -.->|I2C commands| ZEPHYR_I2C
    ZEPHYR_I2C -.->|hardware| TPS

    %% Command and telemetry flow
    MQTT_THREAD -->|connect, poll, publish| MQTT_CLIENT
    MQTT_CLIENT --> ZEPHYR_NET
    MQTT_THREAD -->|serial poll, queue requests| DISPATCH
    EXEC_THREAD -->|run handlers| DISPATCH
    DISPATCH -->|command table| THERMAL_CMDS
    THERMAL_CMDS -->|get/set| CONTROL_LOOP
    MQTT_IF -->|telemetry reads| CONTROL_LOOP

    %% Kernel connections
    KERNEL -->|mutex protection| SENSOR_CACHE
    KERNEL -->|mutex protection| HEATER_STATE

    %% Styling
    classDef hardware fill:#ff9999
    classDef mainApp fill:#99ccff
    classDef config fill:#ffcc99
    classDef sensor fill:#99ff99
    classDef heater fill:#ff99ff
    classDef control fill:#ffff99
    classDef commands fill:#99ffff
    classDef zephyr fill:#cccccc
    classDef unbound fill:#ffffff,stroke-dasharray: 5 5

    class AD7124,RTD hardware
    class MAIN,SENSOR_THREAD,CONTROL_THREAD,MQTT_IF,MQTT_THREAD,EXEC_THREAD mainApp
    class CONFIG,CONFIG_DATA config
    class SENSOR_MGR,SENSOR_CACHE sensor
    class HEATER_MGR,HEATER_STATE heater
    class CONTROL_LOOP,PID control
    class THERMAL_CMDS,DISPATCH,MQTT_CLIENT commands
    class ZEPHYR_ADC,ZEPHYR_SPI,ZEPHYR_REG,ZEPHYR_I2C,ZEPHYR_NET,KERNEL zephyr
    class TPS,TPS_DRV unbound
```

`config.c` supplies the loops and heaters; `main.c` replaces its sensor list
with the two Penguins and the AD7124's on-chip sensor (`configure_sensors()`).
The sensors are read through the Zephyr ADC API on the devicetree
`adi,ad7124-adc` node. `lib/sensors/adc_temp_sensor.c` is a separate raw-SPI
driver for the on-chip sensor, built only with `CONFIG_COO_ADC_TEMP_SENSOR`
(default `n`), and `app/` does not use it.

`heater_manager` drives a high-power heater only when its config has a
regulator device; `app/` binds none, so `heater-1` reports
`HEATER_STATUS_ERROR` at boot and keeps only a cached power value.
Low-power heaters (`heater-2`) have no output driver. See
[Hardware](hardware.md#heaters).

## Thread Architecture

```mermaid
sequenceDiagram
    participant Main as Main Thread<br/>(Supervisor)
    participant Sensor as Sensor Thread<br/>(Priority 5)
    participant Control as Control Thread<br/>(Priority 7)
    participant Mqtt as mqtt Thread<br/>(Priority 8)
    participant Exec as cmd_exec Thread<br/>(Priority 8)
    participant SensorMgr as Sensor Manager
    participant HeaterMgr as Heater Manager
    participant ControlLoop as Control Loop

    Main->>Main: Load and validate configuration
    Main->>SensorMgr: sensor_manager_init()
    Main->>HeaterMgr: heater_manager_init()
    Main->>ControlLoop: control_loop_init()
    Main->>Sensor: Create thread
    Main->>Control: Create thread
    Main->>Exec: mqtt_interface_start()
    Main->>Mqtt: mqtt_interface_start()

    loop Pass, then sleep 500 ms
        Sensor->>SensorMgr: sensor_manager_read_all()
        SensorMgr->>SensorMgr: adc_read_dt() per sensor
        SensorMgr->>SensorMgr: Update sensor cache (mutex)
    end

    loop Pass, then sleep 500 ms
        Control->>ControlLoop: control_loop_update_all(0.5)
        ControlLoop->>SensorMgr: sensor_manager_get_average()
        SensorMgr->>SensorMgr: Read from cache (mutex)
        SensorMgr-->>ControlLoop: temperature value
        ControlLoop->>ControlLoop: Run PID (enabled, unsuspended loops)
        ControlLoop->>HeaterMgr: heater_manager_distribute_power()
        HeaterMgr->>HeaterMgr: Update cached power (mutex)
    end

    loop Every 20 ms
        Mqtt->>Mqtt: Poll serial console
        Mqtt->>Mqtt: Connect or reconnect to broker
        Mqtt->>ControlLoop: Read loop state for telemetry (every 2 s)
        Mqtt->>Mqtt: Publish queued responses and telemetry
        Mqtt->>Exec: Queue incoming requests
    end

    loop Per request
        Exec->>ControlLoop: Command handler (control_mutex)
        Exec->>Mqtt: Queue response
    end

    loop Every 100 ms
        Main->>Main: monitor_system_health()
    end
```

The mqtt thread first waits for the Ethernet interface and a DHCPv4 lease, so
serial commands are read only once the network is up. Responses, including
those to serial commands, are delivered when the mqtt thread drains its
outbound queue, which it does while connected to the broker.

`monitor_system_health()` looks for an enabled loop in `LOOP_STATUS_ALARM` and,
for `ERROR_CONDITION_STOP`, calls `heater_manager_emergency_stop()` and
`control_loop_suspend_all()`. `control_loop_update_all()` sets the alarm status
and then `LOOP_STATUS_OK` in the same locked pass, so the supervisor does not
observe it.

## Data Flow: Temperature Control

```mermaid
flowchart TD
    START([System Start]) --> INIT[Load defaults<br/>Override sensors<br/>Validate]
    INIT --> INIT_HW[sensor_manager_init<br/>heater_manager_init<br/>control_loop_init]
    INIT_HW --> CREATE_THREADS[Create sensor and control threads<br/>Start MQTT interface]
    CREATE_THREADS --> RUNNING{Threads run<br/>forever}

    RUNNING --> SENSOR_READ[Sensor Thread:<br/>Read AD7124 channels]
    SENSOR_READ --> STORE_TEMP[Store Temperature<br/>in Cache]
    STORE_TEMP --> WAIT_SENSOR[Wait 500ms]
    WAIT_SENSOR --> SENSOR_READ

    RUNNING --> GET_TEMP[Control Thread:<br/>Average valid sensors<br/>from Cache]
    GET_TEMP --> VALID{Any valid<br/>reading?}
    VALID -->|No| SENSOR_ERR[Status SENSOR_ERROR<br/>Skip loop this pass]
    VALID -->|Yes| ENABLED{Enabled and<br/>not suspended?}
    ENABLED -->|No| WAIT_CONTROL
    ENABLED -->|Yes| RUN_PID[Run PID Algorithm<br/>P + I + D terms]
    RUN_PID --> CLAMP[Clamp output to loop<br/>power limits, 0 to 50 W]
    CLAMP --> SET_HEATER[Distribute watts across<br/>the loop's heaters]
    SET_HEATER --> LOG_STATUS[Log SP, PV, output]
    LOG_STATUS --> WAIT_CONTROL[Wait 500ms]
    SENSOR_ERR --> WAIT_CONTROL
    WAIT_CONTROL --> GET_TEMP

    RUNNING --> HEALTH[Supervisor:<br/>Monitor Health]
    HEALTH --> CHECK_ALARM{Loop in<br/>ALARM?}
    CHECK_ALARM -->|Yes| ESTOP[Emergency Stop<br/>Zero cached heater power<br/>Suspend loops]
    CHECK_ALARM -->|No| WAIT_SUPER[Wait 100ms]
    ESTOP --> WAIT_SUPER
    WAIT_SUPER --> HEALTH
```

The PID runs against each loop's current setpoint, initialized from the
default target. The `target` command updates the commanded target that
queries and telemetry report. `estop` (MQTT or serial) takes the same
emergency-stop path as the supervisor; loops stay suspended until restart.

## Configuration Structure

```mermaid
classDiagram
    class thermal_config_t {
        +char id
        +controller_mode_t mode
        +temp_unit_t units
        +int number_of_sensors
        +int number_of_heaters
        +int number_of_control_loops
        +uint32_t timeout_seconds
        +error_condition_t timeout_error_condition
        +sensor_config_t sensors[]
        +heater_config_t heaters[]
        +control_loop_config_t control_loops[]
    }

    class sensor_config_t {
        +char id
        +sensor_type_t type
        +char location
        +float default_value
        +float temperature_at_default
        +float temperature_coefficient
        +float reference_resistance
        +float nominal_resistance
        +float offset_kelvin
        +float gain_error
        +int adc_gain
        +int adc_resolution
        +char calibration_file
        +extrap_method_t extrapolate_method
        +const void* driver_data
        +bool enabled
    }

    class heater_config_t {
        +char id
        +heater_type_t type
        +char location
        +float max_power_w
        +float resistance_ohms
        +const device* regulator_dev
        +bool enabled
    }

    class control_loop_config_t {
        +char id
        +char sensor_ids[]
        +int num_sensors
        +char heater_ids[]
        +int num_heaters
        +float default_target_temperature
        +bool default_state_on
        +control_algo_t control_algorithm
        +float p_gain, i_gain, d_gain
        +error_condition_t error_condition
        +float threshold_for_invalid_sensors
        +float alarm_min_temp, alarm_max_temp
        +float valid_setpoint_range_min/max
        +float setpoint_change_rate_limit
        +float heater_power_limit_min/max
        +char follows_loop_id
        +float follows_loop_scalar
        +bool enabled
    }

    thermal_config_t "1" *-- "0..16" sensor_config_t
    thermal_config_t "1" *-- "0..16" heater_config_t
    thermal_config_t "1" *-- "0..8" control_loop_config_t
```

The config arrays hold `CONFIG_COO_MAX_SENSORS` (100) sensors and
`CONFIG_COO_MAX_HEATERS` (20) heaters, but `sensor_manager` and
`heater_manager` accept at most 16 of each. Temperatures in the config are in
Kelvin and power limits in watts. `valid_setpoint_range_*`,
`setpoint_change_rate_limit`, `threshold_for_invalid_sensors`, `mode`,
`units` and the timeout fields are stored but not used.

## Hardware Connections

```mermaid
graph LR
    subgraph "NUCLEO-H563ZI Board"
        MCU[STM32H563ZI MCU]
    end

    subgraph "SPI1 Bus, 1 MHz"
        SPI_SCK[PA5 SPI1_SCK]
        SPI_MISO[PG9 SPI1_MISO]
        SPI_MOSI[PB5 SPI1_MOSI]
        SPI_CS[PD14 SPI1_CS]
    end

    subgraph "I2C1 Bus (demo overlays only)"
        I2C_SCL[PB8 I2C1_SCL]
        I2C_SDA[PB9 I2C1_SDA]
    end

    MCU --> SPI_SCK
    MCU --> SPI_MISO
    MCU --> SPI_MOSI
    MCU --> SPI_CS
    MCU -.-> I2C_SCL
    MCU -.-> I2C_SDA

    SPI_SCK --> AD7124_CHIP[AD7124-8 ADC]
    SPI_MISO --> AD7124_CHIP
    SPI_MOSI --> AD7124_CHIP
    SPI_CS --> AD7124_CHIP

    AD7124_CHIP -->|AIN10/AIN9| RTD1[sensor-1<br/>Penguin PT1000]
    AD7124_CHIP -->|AIN5/AIN6| RTD2[sensor-2<br/>Penguin PT1000]
    AD7124_CHIP -->|on-chip| CHIPT[adc-chip<br/>temperature sensor]

    I2C_SCL -.-> TPS_CHIP[TPS55287-Q1 @ 0x74<br/>Buck-Boost Converter]
    I2C_SDA -.-> TPS_CHIP
    TPS_CHIP -.-> HEATER[High Power Heater Element]
```

The `app/` overlay enables SPI1 and the AD7124 only; the TPS55287-Q1 on I2C1
is described in the demo overlays (e.g. `demo/pid_loop`). Pin, excitation and
ADC details are in [Hardware](hardware.md).

## Key Design Decisions

**Thread Separation**: Sensor reading and control logic in separate threads for better real-time performance
**Thread-Safe Caching**: Mutex-protected sensor and heater state caches for safe cross-thread access
**Modular Design**: Clear separation between config, sensors, heaters, and control logic
**Command Execution Thread**: The mqtt thread only parses and queues requests; `cmd_exec` runs the handlers, so a handler waiting on `control_mutex` does not stall network I/O
**500 ms Update Rate**: The sensor and control threads each sleep 500 ms after a pass; they run independently, not in lockstep
