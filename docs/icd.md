# Interface Control Document: Temperature Controller MQTT API

| Field           | Value                              |
|-----------------|------------------------------------|
| Document ID     | ICD-TC-001                         |
| Version         | 3.1                                |
| Date            | 2026-12-03                         |
| System          | COO Thermal Controller (Zephyr)    |
| Interface       | MQTT over TCP                      |

---

## Implementation Status

This document specifies the target interface. The table shows which parts the
firmware in `app/` implements today. Requests for a planned key return
`{"error":"Unknown request"}`.

| Item | Kind | Status | Notes |
|------|------|--------|-------|
| `loop/{loop_id}/target` | Loop key | Implemented | Query returns `{"target":x}`, effect `{"status":"ok"}`; no range check; the PID keeps controlling to the boot-time target (Section 5.1) |
| `loop/{loop_id}/gains` | Loop key | Implemented | Query returns `{"kp","ki","kd"}`, effect `{"status":"ok"}` |
| `loop/{loop_id}/enable` | Loop key | Implemented | `value` is a JSON boolean; query returns `{"enabled":bool}` |
| `loop/{loop_id}/status` | Loop key | Implemented | Returns only `setpoint` and `status` |
| `loop/{loop_id}/ramp_rate` | Loop key | Planned | |
| `loop/{loop_id}/telemetry_rate` | Loop key | Planned | Telemetry period is fixed at 2000 ms |
| `loops` | System key | Implemented | List of id strings |
| `sensors` | System key | Implemented | List of id strings |
| `heaters` | System key | Implemented | List of id strings |
| `estop` | System key | Implemented | Returns `{"status":"ok"}`; publishes no warning; no resume command |
| `network` | System key | Planned | |
| `broker` | System key | Planned | Broker is set at build time |
| `help` | Built-in | Implemented | Lists only the enabled built-ins (`["help"]` in `app/`) |
| `reboot` | Built-in | Implemented | Needs `CONFIG_REBOOT`, off in `app/`, so the key is unknown there |
| `serialguard` | Built-in | Implemented | `CONFIG_COO_CMD_SERIAL_GUARD` is off by default and in `app/` |
| `cmd/hstempctrl/req/{key}` | Topic | Implemented | Subscribed with QoS 1 |
| `cmd/hstempctrl/resp/{key}` | Topic | Implemented | QoS 1 |
| `dt/hstempctrl/loop/{loop_id}/telemetry` | Topic | Implemented | QoS 0, every 2000 ms, best effort |
| `dt/hstempctrl/status` | Topic | Planned | |
| `dt/hstempctrl/warning` | Topic | Planned | The dispatcher publishes serial guard rejections here (QoS 0); nothing else does |
| Telemetry `loop_id` | Field | Implemented | |
| Telemetry `temperature` | Field | Implemented | Last valid average; `-273.15` before the first valid reading |
| Telemetry `setpoint` | Field | Implemented | The commanded target |
| Telemetry `enabled` | Field | Implemented | |
| Telemetry `status` | Field | Implemented | |
| Telemetry `target_setpoint` | Field | Planned | |
| Telemetry `ramp_active` | Field | Planned | |
| Telemetry `error` | Field | Planned | |
| Telemetry `power` | Field | Planned | |
| Telemetry `iteration` | Field | Planned | |
| Telemetry `sensors[]` | Field | Planned | |
| Telemetry `heaters[]` | Field | Planned | |

---

## 1. Overview

This document defines the MQTT interface for the COO Temperature Controller. The system manages multiple independent PID control loops, each driving one or more heaters from many sensor inputs. External clients interact with the controller via MQTT to command setpoints, tune PID gains, configure ramp rates, and receive per-loop telemetry. All resource limits are configurable at build time (see Section 1.2).

### 1.1 System Context

```
                           MQTT 5 / TCP
+-----------+       (broker set at build time)   +----------------------+
|  External |  <------------------------------->  |  Temperature         |
|  Client   |                                    |  Controller (Zephyr) |
+-----------+                                    +----------------------+
                                                   | Multiple PID loops
+-----------+                                      | Up to 16 sensors
|  Config   |  --- build time --->                 | Up to 16 heaters
|  Source   |      (Kconfig, config.c, main.c)     | Ethernet (DHCP)
+-----------+                                    +----------------------+
```

### 1.2 System Limits

Resource limits are set at build time via Kconfig; the values below are the defaults.

| Resource               | Kconfig Option                    | Default |
|------------------------|-----------------------------------|---------|
| Sensors                | `CONFIG_COO_MAX_SENSORS`          | 100     |
| Heaters                | `CONFIG_COO_MAX_HEATERS`          | 20      |
| Control loops          | `CONFIG_COO_MAX_CONTROL_LOOPS`    | 8       |
| Sensors per loop       | `CONFIG_COO_MAX_SENSORS_PER_LOOP` | 20      |
| Heaters per loop       | `CONFIG_COO_MAX_HEATERS_PER_LOOP` | 4       |
| MQTT subscriptions     | _(compile-time)_                  | 4       |
| MQTT RX/TX buffer size | `CONFIG_COO_MQTT_PAYLOAD_SIZE`    | 2048 B  |
| Command payload size   | `CONFIG_COO_CMD_PAYLOAD_SIZE`     | 512 B   |

The sensor and heater limits size the configuration arrays only: the sensor
and heater managers accept at most 16 of each (`MAX_MANAGED_SENSORS`,
`MAX_MANAGED_HEATERS`). Fixed limits on requests are in Section 3.5.

---

## 2. Network Configuration

### 2.1 IP Network

The controller uses Zephyr's network stack over Ethernet and takes its IPv4
address by DHCP only.

| Parameter                    | Kconfig Option                     | `app/` value     |
|------------------------------|------------------------------------|------------------|
| IPv4 support                 | `CONFIG_NET_IPV4`                  | `y`              |
| DHCP client                  | `CONFIG_NET_DHCPV4`                | `y`              |
| Ethernet driver              | `CONFIG_ETH_STM32_HAL`            | `y`              |

**Startup sequence:**
1. The mqtt thread waits for the Ethernet interface to come up
2. `net_dhcpv4_start()` requests a lease
3. Controller waits for IP assignment before connecting to broker

### 2.2 MQTT Broker Connection

The broker is fixed at build time. `app/` enables `CONFIG_DNS_RESOLVER`, so it
can be a hostname, resolved through the DNS server DHCP supplies.

| Parameter                    | Kconfig Option                      | Default                    | `app/prj.conf` |
|------------------------------|-------------------------------------|----------------------------|----------------|
| Broker hostname              | `CONFIG_COO_MQTT_BROKER_HOSTNAME`   | `"test.mosquitto.org"`     | `"hispec.caltech.edu"` |
| Broker port                  | `CONFIG_COO_MQTT_BROKER_PORT`       | `"1883"`                   | `"1883"`       |
| Payload buffer size          | `CONFIG_COO_MQTT_PAYLOAD_SIZE`      | `2048`                     | `2048`         |

| Runtime Parameter      | Value                        |
|------------------------|------------------------------|
| Transport              | TCP (non-TLS)                |
| Protocol               | MQTT 5.0, no username or password |
| Client ID              | `hstempctrl`                 |
| CONNACK wait           | Up to 3000 ms                |
| Retry after failed connect | Fixed 2000 ms sleep      |
| Socket poll timeout    | 100 ms, then a 20 ms sleep per loop pass |
| Subscription           | `cmd/hstempctrl/req/#`, QoS 1, renewed after each reconnect |

### 2.3 MQTT Network Configuration Commands

**Planned.** Clients can query and update broker settings at runtime. Changes take effect on the next reconnect.

#### 2.3.1 Get Network Status

**Topic:** `cmd/hstempctrl/req/network` — query only (empty payload)

**Response (Topic: `cmd/hstempctrl/resp/network`):**
```json
{
  "status": "ok",
  "ip": "192.168.1.42",
  "netmask": "255.255.255.0",
  "gateway": "192.168.1.1",
  "broker": "hispec.caltech.edu",
  "broker_port": 1883,
  "mqtt_connected": true
}
```

| Field            | Type    | Description                          |
|------------------|---------|--------------------------------------|
| `ip`             | string  | Current IPv4 address                 |
| `netmask`        | string  | Current subnet mask                  |
| `gateway`        | string  | Current default gateway              |
| `broker`         | string  | MQTT broker hostname                 |
| `broker_port`    | integer | MQTT broker port                     |
| `mqtt_connected` | boolean | `true` if MQTT session is active     |

#### 2.3.2 Get / Set Broker

**Topic:** `cmd/hstempctrl/req/broker`

**Query** — empty payload, returns the current broker.

**Effect request:**
```json
{"hostname": "10.0.0.5", "port": 1883}
```

| Field      | Type    | Required | Description                      |
|------------|---------|----------|----------------------------------|
| `hostname` | string  | Yes      | Broker hostname or IP            |
| `port`     | integer | No       | Broker port (default: 1883)      |

**Response (Topic: `cmd/hstempctrl/resp/broker`):**
```json
{"status": "ok", "broker": "10.0.0.5", "port": 1883}
```

---

## 3. MQTT Topic Map

Topics are role-first: `cmd/` carries the request/response traffic, `dt/` carries everything the
controller publishes on its own initiative. The second segment is the device name, so several
COO controllers can share one broker without colliding.

**Device name:** `hstempctrl`

The command name is part of the topic, not the payload. Loop-specific topics are parameterized
by `{loop_id}`.

### 3.1 System Topics

| Topic                             | Direction            | QoS | Description                       |
|-----------------------------------|----------------------|-----|-----------------------------------|
| `cmd/hstempctrl/req/{key}`        | Client -> Controller | 1   | System-level command              |
| `cmd/hstempctrl/resp/{key}`       | Controller -> Client | 1   | Its response                      |
| `dt/hstempctrl/status`            | Controller -> Client | 0   | System health / network heartbeat (planned) |
| `dt/hstempctrl/warning`           | Controller -> Client | 0   | Warnings: serial guard rejections; alarms and emergency stop notices (planned) |

A warning payload is
`{"severity":"warning","code":"<code>","msg":"<text>","context":"<text>","uptime_ms":<int>}`.

### 3.2 Per-Loop Topics

| Topic                                        | Direction            | QoS | Description             |
|----------------------------------------------|----------------------|-----|-------------------------|
| `cmd/hstempctrl/req/loop/{loop_id}/{key}`    | Client -> Controller | 1   | Loop command            |
| `cmd/hstempctrl/resp/loop/{loop_id}/{key}`   | Controller -> Client | 1   | Its response            |
| `dt/hstempctrl/loop/{loop_id}/telemetry`     | Controller -> Client | 0   | Periodic loop telemetry |

**Example for loop `loop-1`:**
- `cmd/hstempctrl/req/loop/loop-1/target`
- `cmd/hstempctrl/resp/loop/loop-1/target`
- `dt/hstempctrl/loop/loop-1/telemetry`

### 3.3 Query and Effect

A single key serves both reads and writes. The controller distinguishes them by payload:

| Request | Class  | Meaning                                    |
|---------|--------|--------------------------------------------|
| Empty payload (or `{}`) | Query  | Return the current value; change nothing |
| Payload with fields     | Effect | Apply the change, then confirm it        |

So `cmd/hstempctrl/req/loop/loop-1/gains` with no payload reads the gains, and the same topic
with `{"kp": 8.0, "ki": 0.2, "kd": 1.5}` sets them. Keys documented below as **query only**
accept no fields and answer any field with an unknown argument error. The effect-only key
`estop` takes an empty payload.

Payloads are JSON objects. Each key accepts only its own top-level fields (all `loop/...` keys
share `value`, `kp`, `ki`, `kd`); any other field is rejected with
`{"error":"unknown argument","arg":"<field>"}`.

### 3.4 Wildcard Subscriptions

- `cmd/hstempctrl/req/#` — every inbound command (this is what the controller subscribes to)
- `dt/hstempctrl/#` — everything this controller publishes
- `dt/hstempctrl/loop/+/telemetry` — telemetry from all loops on this controller
- `dt/#` — telemetry and warnings from every device on the broker

### 3.5 Request Handling

- The controller is an MQTT 5.0 client with client ID `hstempctrl`.
- A request's `response_topic` property, if present and shorter than 96 bytes, replaces
  `cmd/hstempctrl/resp/{key}` as the response topic.
- `correlation_data` of up to 16 bytes is echoed on the response; longer data is not echoed.
- Retained requests are not executed; they are answered with
  `{"error":"retained MQTT command ignored"}`. Responses are not retained.
- Requests run in arrival order on the `cmd_exec` thread, up to 8 queued; beyond that the
  response is `{"error":"busy"}`.
- Temperatures on the wire are in Celsius.

| Limit | Value | When exceeded |
|-------|-------|---------------|
| Request topic | Under 96 bytes | Ignored, no response |
| Key (topic after `cmd/hstempctrl/req/`) | Under 48 bytes | Ignored, no response |
| Request payload | Under 512 bytes | `{"error":"Invalid or unrecognized command"}` |
| Response payload | Under 512 bytes | `{"error":"response too large"}` |
| Payload field name | Under 64 bytes | `{"error":"argument name too long"}` |

### 3.6 Serial Console

The commands are also available on the serial console (see
[Hardware](hardware.md#serial-console)), one per line:

```
<key> [payload]
```

`<key>` is the topic suffix used over MQTT (`loops`, `loop/loop-2/target`). The payload is
optional (none means query) and takes one of three forms:

| Form | Example | Request payload |
|------|---------|-----------------|
| Raw JSON | `loop/loop-2/gains {"kp":2,"ki":0.5,"kd":0.1}` | As typed |
| `key=value` pairs | `loop/loop-2/gains kp=2 ki=0.5 kd=0.1` | `{"kp":2,"ki":0.5,"kd":0.1}` |
| Single token | `loop/loop-2/enable on` | `{"value":true}` |

Tokens become JSON numbers, booleans (`true`/`false`, `on`/`off`, `yes`/`no`), `null`, or
strings. Responses are printed on the console as the response topic followed by the JSON
payload; `help` prints the command help directly. Lines are limited to 127 characters.

The console is polled from the mqtt thread once the network is up (Section 2.1). Responses
are printed when that thread drains its outbound queue, which it does while connected to
the broker.

---

## 4. Per-Loop Telemetry

**Topic:** `dt/hstempctrl/loop/{loop_id}/telemetry`
**Direction:** Controller -> Client
**Rate:** Every 2000 ms (configurable rate planned, Section 5.6)
**QoS:** 0, best effort: dropped while disconnected or if the publish fails

Implemented payload:

```json
{"loop_id": "loop-2", "temperature": 39.87, "setpoint": 40.00, "enabled": true, "status": 0}
```

Planned full payload:

```json
{
  "loop_id": "loop-1",
  "temperature": 28.50,
  "setpoint": 35.00,
  "target_setpoint": 40.00,
  "ramp_active": true,
  "error": 6.50,
  "power": 42.3,
  "iteration": 100,
  "enabled": true,
  "status": 0,
  "sensors": [
    {"id": "sensor-1", "temperature": 28.45, "status": 0},
    {"id": "sensor-2", "temperature": 28.55, "status": 0}
  ],
  "heaters": [
    {"id": "heater-1", "power": 30.2},
    {"id": "heater-2", "power": 12.1}
  ]
}
```

| Field              | Type    | Unit | Description                                           |
|--------------------|---------|------|-------------------------------------------------------|
| `loop_id`          | string  | -    | Control loop identifier                               |
| `temperature`      | float   | C    | Averaged temperature across loop sensors; last valid value, `-273.15` before the first |
| `setpoint`         | float   | C    | Current effective setpoint (may be mid-ramp); the commanded target until ramping is built |
| `target_setpoint`  | float   | C    | Final target setpoint (equals `setpoint` when stable) |
| `ramp_active`      | boolean | -    | `true` if setpoint is currently ramping               |
| `error`            | float   | C    | Setpoint minus averaged measured temperature          |
| `power`            | float   | %    | Total heater power output for this loop               |
| `iteration`        | integer | -    | Control loop iteration counter                        |
| `enabled`          | boolean | -    | Loop enable flag (Section 5.5)                        |
| `status`           | integer | -    | Loop status code (see Section 9)                      |
| `sensors[]`        | array   | -    | Per-sensor readings (see below)                       |
| `heaters[]`        | array   | -    | Per-heater power levels (see below)                   |

Telemetry is published for every loop, enabled or not; the sensors of a disabled loop are
still read.

**Sensor element:**

| Field         | Type    | Unit | Description                  |
|---------------|---------|------|------------------------------|
| `id`          | string  | -    | Sensor identifier            |
| `temperature` | float   | C    | Individual sensor reading    |
| `status`      | integer | -    | Sensor status (0 = OK)       |

**Heater element:**

| Field   | Type   | Unit | Description                         |
|---------|--------|------|-------------------------------------|
| `id`    | string | -    | Heater identifier                   |
| `power` | float  | %    | Power output for this heater        |

---

## 5. Per-Loop Commands

All per-loop commands are sent to `cmd/hstempctrl/req/loop/{loop_id}/{key}` and responses arrive
on `cmd/hstempctrl/resp/loop/{loop_id}/{key}`. Per Section 3.3, an empty payload queries and a
populated payload applies a change. An unknown `{loop_id}` returns `{"error":"unknown loop"}`.

### 5.1 `target` — Target Temperature

**Query** — empty payload.

**Effect request:**
```json
{"value": 35.0}
```

| Field   | Type  | Unit | Range               | Required | Description                |
|---------|-------|------|---------------------|----------|----------------------------|
| `value` | float | C    | `valid_setpoint_range` (not enforced) | Yes   | Desired target temperature |

When a ramp rate is configured (planned), the setpoint transitions gradually toward the target. The telemetry `setpoint` field reflects the current ramped value, while `target_setpoint` shows the final target.

The firmware stores the new target and reports it in queries, `status` and telemetry. The
PID runs against the loop's current setpoint, which is initialized from the default target
at boot and is not updated by this command.

**Response (effect):**
```json
{"status": "ok"}
```

**Response (query):**
```json
{"target": 35.00}
```

| Field       | Type   | Unit   | Description                                    |
|-------------|--------|--------|------------------------------------------------|
| `target`    | float  | C      | Current target temperature                     |
| `ramp_rate` | float  | C/min  | Active ramp rate (`0` = instant step change); planned |

A missing `value` returns `{"error":"value required"}`.

---

### 5.2 `ramp_rate` — Setpoint Ramp Rate

**Planned.** Controls how fast the setpoint moves toward a new target. A value of `0` disables ramping (instantaneous step change).

**Query** — empty payload.

**Effect request:**
```json
{"value": 2.0}
```

| Field   | Type   | Unit  | Range    | Required | Description                                  |
|---------|--------|-------|----------|----------|----------------------------------------------|
| `value` | float  | C/min | >= 0     | Yes      | Setpoint change rate limit. `0` = no ramp.   |

**Response:**
```json
{"status": "ok", "ramp_rate": 2.00}
```

---

### 5.3 `status` — Loop Status

**Query only** — empty payload.

**Response (implemented):**
```json
{"setpoint": 40.00, "status": 0}
```

`setpoint` is the commanded target in C and `status` the loop status code (Section 9.1).

**Planned full response:**
```json
{
  "status": "ok",
  "loop_id": "loop-1",
  "temperature": 28.50,
  "setpoint": 30.00,
  "target_setpoint": 35.00,
  "ramp_active": true,
  "ramp_rate": 2.00,
  "error": 1.50,
  "power": 42.3,
  "enabled": true,
  "sensors": [
    {"id": "sensor-1", "temperature": 28.45, "status": 0},
    {"id": "sensor-2", "temperature": 28.55, "status": 0}
  ],
  "heaters": [
    {"id": "heater-1", "power": 30.2, "max_power_w": 40.0},
    {"id": "heater-2", "power": 12.1, "max_power_w": 50.0}
  ]
}
```

---

### 5.4 `gains` — PID Gains

**Query** — empty payload.

**Effect request:**
```json
{"kp": 8.0, "ki": 0.2, "kd": 1.5}
```

| Field | Type   | Default | Required | Description         |
|-------|--------|---------|----------|---------------------|
| `kp`  | float  | 2.0     | Yes      | Proportional gain   |
| `ki`  | float  | 0.5     | Yes      | Integral gain       |
| `kd`  | float  | 0.1     | Yes      | Derivative gain     |

A request missing any of them returns `{"error":"kp, ki, kd required"}`.

**Response (effect):**
```json
{"status": "ok"}
```

**Response (query):**
```json
{"kp": 8.000, "ki": 0.200, "kd": 1.500}
```

---

### 5.5 `enable` — Enable / Disable Control Loop

**Query** — empty payload, returns the current state.

**Effect request:**
```json
{"value": true}
```

| Field   | Type    | Range           | Required | Description                         |
|---------|---------|-----------------|----------|-------------------------------------|
| `value` | boolean | `true`, `false` | Yes      | `true` = enable, `false` = disable  |

Disabling only stops the loop's PID updates; its heaters keep their last power. Enabling
resets the PID integrator and previous error. `enable` does not clear the suspension left
by `estop`. A missing or non-boolean `value` returns `{"error":"value required"}`.

By default `loop-1` is disabled and `loop-2` enabled.

**Response (effect):**
```json
{"status": "ok"}
```

**Response (query):**
```json
{"enabled": true}
```

---

### 5.6 `telemetry_rate` — Telemetry Publish Interval

**Planned.** Controls how often telemetry is published for this loop.

**Query** — empty payload.

**Effect request:**
```json
{"value": 5000}
```

| Field   | Type    | Unit | Range         | Required | Description                |
|---------|---------|------|---------------|----------|----------------------------|
| `value` | integer | ms   | 500 - 60000   | Yes      | Telemetry publish interval |

**Response:**
```json
{"status": "ok", "telemetry_rate_ms": 5000}
```

---

## 6. System Commands

System commands are sent to `cmd/hstempctrl/req/{key}` with responses on
`cmd/hstempctrl/resp/{key}`. They carry no `loop/{loop_id}` segment.

### 6.1 `loops` — List Loops

**Query only** — empty payload.

**Response (implemented):**
```json
{"loops": ["loop-1", "loop-2"]}
```

**Planned response:**
```json
{
  "status": "ok",
  "loops": [
    {"id": "loop-1", "enabled": false, "status": 0},
    {"id": "loop-2", "enabled": true, "status": 0}
  ]
}
```

### 6.2 `sensors` — List Sensors

**Query only** — empty payload.

**Response (implemented):**
```json
{"sensors": ["sensor-1", "sensor-2"]}
```

**Planned response:**
```json
{
  "status": "ok",
  "sensors": [
    {"id": "sensor-1", "type": "rtd", "location": "zone-a", "temperature": 28.5, "status": 0},
    {"id": "sensor-2", "type": "rtd", "location": "zone-b", "temperature": 29.1, "status": 0}
  ]
}
```

### 6.3 `heaters` — List Heaters

**Query only** — empty payload.

**Response (implemented):**
```json
{"heaters": ["heater-1", "heater-2"]}
```

**Planned response:**
```json
{
  "status": "ok",
  "heaters": [
    {"id": "heater-1", "type": "buck_boost", "location": "inlet", "power": 30.2, "max_power_w": 40.0, "enabled": true},
    {"id": "heater-2", "type": "low_power", "location": "outlet", "power": 12.1, "max_power_w": 50.0, "enabled": true}
  ]
}
```

### 6.4 `estop`: Emergency Stop

Sets every heater's power to 0 in the heater manager and suspends all control loops: they
keep reading sensors and publishing telemetry but stop running the PID. There is no resume
command; the loops stay suspended until the controller restarts. Publishing a warning on
`dt/hstempctrl/warning` is planned.

**Effect only** — send an empty payload to trigger.

**Response:**
```json
{"status": "ok"}
```

### 6.5 `network` / `broker`: Network Configuration (planned, see Section 2.3)

### 6.6 `help`: Command Endpoints

Built into the command dispatcher. Over MQTT it returns the topic prefixes and the
command keys that carry help text; the thermal commands carry none, so `app/` lists only
the enabled built-ins:

```json
{"device": "hstempctrl", "request_prefix": "cmd/hstempctrl/req/", "response_prefix": "cmd/hstempctrl/resp/", "commands": ["help"]}
```

On the serial console `help` prints the help text instead.

### 6.7 `reboot`: Reboot

Built-in, available only with `CONFIG_REBOOT` (not set in `app/`). Effect only; an optional
`{"value":"erase_non_ip_settings"}` (or `{"erase_non_ip_settings":true}`) erases persisted
non-IP settings first. The response is `{"status":"ok","rebooting_in_ms":<n>}`; until the
reboot, every other request returns `{"error":"reboot pending"}`.

### 6.8 `serialguard`: Serial Guard

Built-in, available only with `CONFIG_COO_CMD_SERIAL_GUARD` (default `n`). While the guard
is active, after serial console activity, MQTT requests other than `help` and
`serialguard` are rejected with `{"error":"try later. local serial commands active"}` and a
`serial_guard_active` warning is published.

| Request | Payload | Response |
|---------|---------|----------|
| Query | empty | `{"serialguard_s":<n>,"active":<bool>,"remaining_s":<n>}` |
| Effect | `{"seconds":<n>}`; `0` disables | `{"status":"ok"}` |

---

## 7. Command Summary

### 7.1 Per-Loop Keys (`cmd/hstempctrl/req/loop/{loop_id}/{key}`)

| Key              | Class       | Effect Request Fields | Key Response Fields                                   |
|------------------|-------------|-----------------------|-------------------------------------------------------|
| `target`         | query/effect| `value` (C)           | `target`, `ramp_rate`                                 |
| `status`         | query only  | _(n/a)_               | `temperature`, `setpoint`, `target_setpoint`, `ramp_active`, `ramp_rate`, `error`, `power`, `sensors[]`, `heaters[]` |
| `gains`          | query/effect| `kp`, `ki`, `kd`      | `kp`, `ki`, `kd`                                      |
| `enable`         | query/effect| `value` (boolean)     | `enabled`                                             |
| `ramp_rate`      | query/effect| `value` (C/min)       | `ramp_rate`                                           |
| `telemetry_rate` | query/effect| `value` (ms)          | `telemetry_rate_ms`                                   |

### 7.2 System Keys (`cmd/hstempctrl/req/{key}`)

| Key              | Class        | Effect Request Fields | Key Response Fields                              |
|------------------|--------------|-----------------------|--------------------------------------------------|
| `loops`          | query only   | _(n/a)_               | `loops[]`                                        |
| `sensors`        | query only   | _(n/a)_               | `sensors[]`                                      |
| `heaters`        | query only   | _(n/a)_               | `heaters[]`                                      |
| `estop`          | effect only  | _(empty)_             | `status`                                         |
| `network`        | query only   | _(n/a)_               | `ip`, `netmask`, `gateway`, `broker`, `broker_port`, `mqtt_connected` |
| `broker`         | query/effect | `hostname`, `port`    | `broker`, `port`                                 |
| `help`           | query        | _(n/a)_               | `device`, `request_prefix`, `response_prefix`, `commands[]` |
| `reboot`         | effect only  | `value` or `erase_non_ip_settings` (optional) | `status`, `rebooting_in_ms`  |
| `serialguard`    | query/effect | `seconds`             | `serialguard_s`, `active`, `remaining_s`         |

[Implementation Status](#implementation-status) lists which keys and fields are built.

---

## 8. PID Controller Details

### 8.1 Algorithm

Discrete PID executed every 500 ms (the control thread sleeps 500 ms after each pass; `dt` is fixed at 0.5 s):

```
error     = setpoint - measured
P_term    = Kp * error
integral += error * dt
I_term    = Ki * clamp(integral, integral_min, integral_max)
D_term    = Kd * (error - prev_error) / dt
output    = clamp(P_term + I_term + D_term, output_min, output_max)
```

### 8.2 Setpoint Ramping

**Planned.** When a ramp rate `R` (C/min) is configured and a new target `T_target` is set:

```
Each control iteration (dt = 0.5s):
  step      = R * (dt / 60)          // max change per iteration
  if |T_target - setpoint| <= step:
      setpoint = T_target            // arrived
  else:
      setpoint += sign(T_target - setpoint) * step
```

The PID always controls against the current `setpoint` (the ramped value), not the final target. This prevents thermal shock and allows smooth transitions. Setting `R = 0` bypasses ramping entirely.

### 8.3 Multi-Sensor Averaging

When a loop has multiple sensors, the measured temperature is the **arithmetic mean** of all valid readings:

```
temperature = sum(valid_sensor_temps) / count(valid_sensors)
```

- Invalid or disabled sensors are excluded from the average
- If all sensors are invalid, the loop enters `SENSOR_ERROR` status and skips the PID for that pass; its heaters keep their last power and telemetry keeps the last valid temperature

### 8.4 Multi-Heater Power Distribution

The PID output is a total power demand in watts, clamped to the loop's power limits (0 to 50 W by default) and then to the sum of its heaters' maximum power. This is distributed **proportionally** across heaters based on their maximum rated power:

```
For each heater h in the loop:
  heater_power_w  = total_power * (h.max_power_w / sum_all_max_power_w)
  heater_percent  = (heater_power_w / h.max_power_w) * 100%
```

This ensures each heater operates at the same percentage of its capacity, preventing under- or over-driving mismatched heaters.

The heater manager stores the percentage. A high-power heater with a bound TPS55287-Q1 is
driven at `V = sqrt(P * R)`; `app/` binds none, so no heater output reaches hardware (see
[Hardware](hardware.md#heaters)).

### 8.5 Default Parameters

| Parameter                       | Value     | Unit  |
|---------------------------------|-----------|-------|
| Default target temperature      | 35.0 (`loop-1`), 40.0 (`loop-2`) | C |
| Kp (proportional gain)          | 2.0       | -     |
| Ki (integral gain)              | 0.5       | -     |
| Kd (derivative gain)            | 0.1       | -     |
| Output minimum                  | 0         | W     |
| Output maximum                  | 50        | W     |
| Heater maximum power            | 40 (`heater-1`), 50 (`heater-2`) | W |
| Setpoint ramp rate              | 1.0 (configured; ramping planned) | C/min |
| Valid setpoint range            | 20 to 30 (configured, not enforced) | C |
| Alarm minimum temperature       | 0         | C     |
| Alarm maximum temperature       | 80        | C     |
| Control loop period             | 500       | ms    |
| Default telemetry interval      | 2000      | ms    |

### 8.6 Anti-Windup

The integral accumulator is clamped to `[integral_min, integral_max]` to prevent windup during output saturation. The final output is also clamped to `[output_min, output_max]`.

---

## 9. Status and Error Codes

### 9.1 Loop Status Codes

| Code | Name                     | Description                                     |
|------|--------------------------|-------------------------------------------------|
| 0    | `LOOP_STATUS_OK`         | Operating normally; also reported by disabled loops |
| -1   | `LOOP_STATUS_DISABLED`   | Defined but not assigned                        |
| -2   | `LOOP_STATUS_SENSOR_ERROR` | No valid sensor reading; PID skipped, heaters keep last power |
| -3   | `LOOP_STATUS_ALARM`      | Temperature outside alarm thresholds; replaced by `OK` within the same control pass, so not reported |
| -4   | `LOOP_STATUS_NOT_INITIALIZED` | Loop not yet initialized                   |

### 9.2 Sensor Status Codes

Sensor status is internal; it appears over MQTT only with the planned `sensors[]` telemetry.

| Code | Name                          | Description          |
|------|-------------------------------|----------------------|
| 0    | `SENSOR_STATUS_OK`            | Valid reading        |
| -1   | `SENSOR_STATUS_NOT_READY`     | Not ready (not assigned) |
| -2   | `SENSOR_STATUS_READ_ERROR`    | Read error           |
| -3   | `SENSOR_STATUS_OUT_OF_RANGE`  | Out of range (not assigned) |
| -4   | `SENSOR_STATUS_DISCONNECTED`  | Disconnected (not assigned) |

### 9.3 Error Responses

A successful effect returns `{"status":"ok"}`; a successful query returns the requested
fields. Every error is a JSON object with an `error` string:

```json
{"error": "<msg>"}
```

| `error` | Cause |
|---------|-------|
| `Unknown request` | Unknown key, including planned keys |
| `Invalid or unrecognized command` | Malformed loop key, or request payload of 512 bytes or more |
| `Unsupported operation` | Key has no handler for this class |
| `unknown loop` | No loop with that `{loop_id}` |
| `value required` | `target` or `enable` without a valid `value` |
| `kp, ki, kd required` | `gains` missing a gain |
| `unknown argument` | Field not accepted by the key; adds `"arg":"<field>"` |
| `argument name too long` | Field name of 64 bytes or more |
| `invalid payload` | Payload is not a JSON object |
| `response too large` | Response would exceed 511 bytes |
| `busy` | Command queue full |
| `retained MQTT command ignored` | Request was published retained |
| `missing command key`, `invalid command key`, `invalid serial payload`, `help takes no arguments`, `serial line too long` | Serial console only |

---

## 10. Build-Time Configuration

### 10.1 Kconfig Options

| Option                              | Type   | Default                  | `app/` | Description                    |
|-------------------------------------|--------|--------------------------|--------|--------------------------------|
| `CONFIG_COO_COMMONS`                | bool   | `y`                      | `y`    | Enable common libraries        |
| `CONFIG_COO_NETWORK`                | bool   | `n`                      | `y` (selected by `COO_MQTT`) | Network helper; not called by `app/` |
| `CONFIG_COO_JSON`                   | bool   | `n`                      | `y`    | JSON helpers                   |
| `CONFIG_COO_MQTT`                   | bool   | `n`                      | `y`    | Enable MQTT wrapper and command dispatcher |
| `CONFIG_COO_MQTT_BROKER_HOSTNAME`   | string | `"test.mosquitto.org"`   | `"hispec.caltech.edu"` | Broker address          |
| `CONFIG_COO_MQTT_BROKER_PORT`       | string | `"1883"`                 | `"1883"` | Broker port                  |
| `CONFIG_COO_MQTT_PAYLOAD_SIZE`      | int    | `2048`                   | `2048` | RX/TX buffer size (bytes)      |
| `CONFIG_COO_CMD_PAYLOAD_SIZE`       | int    | `512`                    | `512`  | Request/response payload size (bytes) |
| `CONFIG_COO_CMD_REBOOT`             | bool   | `y`                      | `n` (needs `CONFIG_REBOOT`) | `reboot` built-in |
| `CONFIG_COO_CMD_SERIAL_GUARD`       | bool   | `n`                      | `n`    | `serialguard` built-in         |
| `CONFIG_COO_CMD_SERIAL_GUARD_DEFAULT_SECONDS` | int | `30`            | n/a    | Initial guard duration         |
| `CONFIG_COO_CONFIG_LIB`            | bool   | `y`                      | `y`    | Configuration library          |
| `CONFIG_COO_MAX_SENSORS`            | int    | `100`                    | `100`  | Max sensors system-wide        |
| `CONFIG_COO_MAX_HEATERS`            | int    | `20`                     | `20`   | Max heaters system-wide        |
| `CONFIG_COO_MAX_CONTROL_LOOPS`      | int    | `8`                      | `8`    | Max control loops              |
| `CONFIG_COO_MAX_SENSORS_PER_LOOP`   | int    | `20`                     | `20`   | Max sensors per loop           |
| `CONFIG_COO_MAX_HEATERS_PER_LOOP`   | int    | `4`                      | `4`    | Max heaters per loop           |
| `CONFIG_COO_SENSORS_LIB`           | bool   | `y`                      | `y`    | Sensor manager library         |
| `CONFIG_COO_ADC_TEMP_SENSOR`        | bool   | `n`                      | `n`    | AD7124 internal temperature driver |
| `CONFIG_COO_HEATERS_LIB`           | bool   | `y`                      | `y`    | Heater manager library         |
| `CONFIG_COO_CONTROL_LIB`           | bool   | `y`                      | `y`    | Control loop library           |
| `CONFIG_COO_COMMANDS_LIB`           | bool   | `n`                      | `y`    | Thermal command table; starts the MQTT interface |
| `CONFIG_REGULATOR_TPS55287Q1`       | bool   | `n`                      | `y` in `prj.conf`, unmet (no node) | TPS55287-Q1 driver; needs a `ti,tps55287q1` devicetree node |
| `CONFIG_MQTT_VERSION_5_0`           | bool   | `n`                      | `y`    | MQTT 5 support in Zephyr       |
| `CONFIG_NET_DHCPV4`                 | bool   | `n`                      | `y`    | Enable DHCP                    |

### 10.2 Configuration File (Future)

The `thermal_config_t` struct supports a full declarative configuration. Currently defaults are hardcoded in `config.c`, and `app/src/main.c` replaces the sensor list with the two Penguin RTDs. A future JSON or YAML configuration file will allow build-time customization of:

- Number and IDs of sensors, heaters, and control loops
- Sensor-to-loop and heater-to-loop assignments
- PID gains, power limits, alarm thresholds, ramp rates per loop
- Setpoint range validation per loop

---

## 11. Hardware Interface

Wiring, excitation and ADC settings are in [Hardware](hardware.md).

### 11.1 Sensors

| Parameter        | Sensor 1           | Sensor 2           |
|------------------|--------------------|--------------------|
| Sensor ID        | `sensor-1`         | `sensor-2`         |
| Sensor           | Penguin PT1000, 4-wire, ratiometric | Penguin PT1000, 4-wire, ratiometric |
| Device           | AD7124 ADC         | AD7124 ADC         |
| Interface        | SPI1 @ 1 MHz       | SPI1 @ 1 MHz       |
| Resolution       | 24-bit             | 24-bit             |
| Gain             | 1                  | 1                  |
| Reference        | External REFIN1, 10.2 kΩ in firmware | External REFIN1, 10.2 kΩ in firmware |
| RTD input pins   | AIN10 / AIN9       | AIN5 / AIN6        |
| Read rate        | One pass, then 500 ms sleep | One pass, then 500 ms sleep |

### 11.2 Heaters

| Parameter        | Heater 1                        | Heater 2                        |
|------------------|---------------------------------|---------------------------------|
| Heater ID        | `heater-1`                      | `heater-2`                      |
| Type             | High power, TPS55287-Q1 buck-boost | Low power                    |
| Max power        | 40 W (30 Ω)                     | 50 W (10 Ω)                     |
| Loop output      | 0 to 50 W                       | 0 to 50 W                       |
| Driven by `app/` | No (no TPS55287-Q1 in the overlay; status `ERROR`) | No (no output driver) |

### 11.3 Target Board

| Parameter        | Value                               |
|------------------|-------------------------------------|
| Board            | NUCLEO-H563ZI                       |
| MCU              | STM32H563ZI                         |
| Networking       | Ethernet (STM32 HAL), IPv4, DHCP    |

---

## 12. Threading Model

| Thread         | Priority | Period  | Role                                                     |
|----------------|----------|---------|----------------------------------------------------------|
| Sensor         | 5        | 500 ms sleep | Read all sensors, update cache                      |
| Control        | 7        | 500 ms sleep | Run all PID loops, distribute heater power          |
| mqtt           | 8        | 20 ms loop | Serial polling, broker connection, telemetry publish, response publishing, queueing requests |
| cmd_exec       | 8        | event   | Run command handlers from the request queue              |
| Main           | 0        | 100 ms  | System health monitoring, alarm checking                 |

All control loop and sensor/heater state is protected by mutexes. Command handlers run on `cmd_exec` and take `control_mutex` through the `control_loop_*` calls, so loop parameters change between control passes; the mqtt thread only parses and queues requests.

---

## 13. Sequence Diagrams

### 13.1 Set Target

```
Client                    Broker                  Controller
  |                         |                         |
  |-- PUBLISH ------------->|                         |
  |   topic:                |-- DELIVER ------------->|
  |   cmd/hstempctrl/req/   |                   [mqtt: queue request]
  |     loop/loop-2/target  |                   [cmd_exec: mutex lock]
  |   {"value":38.0}        |                   [set target = 38.0]
  |                         |                   [mutex unlock]
  |                         |<-- PUBLISH -------------|
  |<-- DELIVER -------------|   topic:                |
  |                         |   cmd/hstempctrl/resp/  |
  |                         |     loop/loop-2/target  |
  |                         |   {"status":"ok"}       |
  |                         |                         |
  :   (telemetry every 2 s)                           :
  |                         |<-- PUBLISH -------------|
  |<-- DELIVER -------------|   topic:                |
  |                         |   dt/hstempctrl/        |
  |                         |     loop/loop-2/telemetry
  |   {"loop_id":"loop-2",  |                         |
  |    "temperature":39.9,  |                         |
  |    "setpoint":38.0,     |                         |
  |    "enabled":true,      |                         |
  |    "status":0}          |                         |
```

### 13.2 Multi-Sensor Averaging

Illustrative: the default loops each have one sensor and one heater.

```
Control Thread (every 500ms per loop)
  |
  |-- sensor_manager_get_average(["sensor-1","sensor-2"])
  |     |-- get_reading("sensor-1") -> 28.45 C [OK]
  |     |-- get_reading("sensor-2") -> 28.55 C [OK]
  |     |-- average = (28.45 + 28.55) / 2 = 28.50 C
  |     '-- return 28.50 C
  |
  |-- pid_update(setpoint=35.0, measured=28.50, dt=0.5)
  |     '-- return power = 42.3 W
  |
  |-- heater_manager_distribute_power(["heater-1","heater-2"], 42.3W)
  |     |-- heater-1: max=40W -> 40/90 * 42.3 = 18.8W -> 47.0%
  |     |-- heater-2: max=50W -> 50/90 * 42.3 = 23.5W -> 47.0%
  |     '-- (both run at same % of capacity)
  |
  '-- done
```

### 13.3 Sensor Failure Handling

```
Control Thread
  |
  |-- sensor_manager_get_average(["sensor-1","sensor-2"])
  |     |-- get_reading("sensor-1") -> 28.45 C [OK]
  |     |-- get_reading("sensor-2") -> ERROR [status=-2]
  |     |-- average = 28.45 / 1 = 28.45 C  (skip invalid)
  |     '-- return 28.45 C
  |
  |-- PID continues with single sensor
  |
  === If ALL sensors fail: ===
  |
  |-- sensor_manager_get_average(...) -> ERROR
  |-- loop status = LOOP_STATUS_SENSOR_ERROR (-2)
  |-- PID skipped; heaters keep their last power
  '-- telemetry reports status: -2 and the last valid temperature
```

---

## Revision History

| Version | Date       | Author | Description                                                    |
|---------|------------|--------|----------------------------------------------------------------|
| 1.0     | 2026-03-11 | -      | Initial release (single loop)                                  |
| 2.0     | 2026-03-11 | -      | Multi-loop/sensor/heater support, ramp rate, network config, system commands |
| 3.0     | 2026-07-20 | -      | Role-first device-scoped topics (`cmd/hstempctrl/…`, `dt/hstempctrl/…`); command name moved from payload into the topic key; get/set pairs collapsed into single keys disambiguated by payload presence |
| 3.1     | 2026-12-03 | -      | Implementation status table; corrections to match the firmware |
