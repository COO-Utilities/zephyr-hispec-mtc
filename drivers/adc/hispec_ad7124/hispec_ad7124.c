/*
 * AD7124-8 driver for ratiometric RTD readout, on the Zephyr ADC API.
 *
 * Every adc_read() converts each requested channel on its own: the channel's
 * setup is written to setup 0 and channel register 0, only that channel's
 * excitation current is switched on, one settled single conversion runs, and
 * the current is switched off again. RTDs sharing a reference resistor are
 * therefore never excited at the same time.
 *
 * Register layout adapted from the Zephyr v4.4.0 adi,ad7124-adc driver
 * (Copyright (c) 2025 Analog Devices, Inc., Apache-2.0).
 */

#define DT_DRV_COMPAT hispec_ad7124

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(hispec_ad7124, CONFIG_ADC_LOG_LEVEL);

#define AD7124_MAX_CHANNELS   16
#define AD7124_RESOLUTION     24
#define AD7124_INTERNAL_REF_MV 2500
#define AD7124_DEFAULT_SPS    30
#define AD7124_SINC4_SETTLE_CONVERSIONS 4
#define AD7124_MCLK_DIVIDER   32
#define AD7124_POLL_INTERVAL  K_MSEC(1)

/* Registers */
#define AD7124_STATUS       0x00
#define AD7124_ADC_CONTROL  0x01
#define AD7124_DATA         0x02
#define AD7124_IO_CONTROL_1 0x03
#define AD7124_ID           0x05
#define AD7124_CHANNEL(x)   (0x09 + (x))
#define AD7124_CONFIG(x)    (0x19 + (x))
#define AD7124_FILTER(x)    (0x21 + (x))

#define AD7124_COMM_READ BIT(6)

#define AD7124_STATUS_RDY_N BIT(7)
#define AD7124_STATUS_POR   BIT(4)

#define AD7124_CTRL_REF_EN     BIT(8)
#define AD7124_CTRL_POWER_MODE GENMASK(7, 6)
#define AD7124_CTRL_MODE       GENMASK(5, 2)
#define AD7124_MODE_SINGLE     1
#define AD7124_MODE_STANDBY    2

#define AD7124_IO_IOUT1_CURRENT GENMASK(13, 11)
#define AD7124_IO_IOUT0_CURRENT GENMASK(10, 8)
#define AD7124_IO_IOUT1_PIN     GENMASK(7, 4)
#define AD7124_IO_IOUT0_PIN     GENMASK(3, 0)
#define AD7124_IO_IOUT_MASK     GENMASK(13, 0)

/* zephyr,current-source-pin byte 0: IOUT index in bit 3, current code in bits 2:0 */
#define AD7124_SOURCE_IOUT    BIT(3)
#define AD7124_SOURCE_CURRENT GENMASK(2, 0)

#define AD7124_CFG_BIPOLAR BIT(11)
#define AD7124_CFG_REF_BUF GENMASK(8, 7)
#define AD7124_CFG_AIN_BUF GENMASK(6, 5)
#define AD7124_CFG_REF_SEL GENMASK(4, 3)
#define AD7124_CFG_PGA     GENMASK(2, 0)

#define AD7124_FILTER_FS     GENMASK(10, 0)
#define AD7124_FILTER_FS_MAX 2047

#define AD7124_CH_ENABLE BIT(15)
#define AD7124_CH_AINP   GENMASK(9, 5)
#define AD7124_CH_AINM   GENMASK(4, 0)

/* Device IDs of the AD7124-8 die revisions */
#define AD7124_8_STD_ID   0x14
#define AD7124_8_B_W_ID   0x16
#define AD7124_8_NEW_ID   0x17

#define AD7124_POR_POLL_COUNT 1000

enum ad7124_ref_sel {
	AD7124_REF_REFIN1 = 0,
	AD7124_REF_REFIN2 = 1,
	AD7124_REF_INTERNAL = 2,
	AD7124_REF_AVDD = 3,
};

static const uint32_t master_clock_hz[] = {76800, 153600, 614400};

struct ad7124_channel {
	uint16_t config;
	uint16_t filter_fs;
	uint16_t channel;
	bool has_excitation;
	uint32_t excitation;
};

struct ad7124_config {
	struct spi_dt_spec bus;
	uint8_t power_mode;
	uint32_t excitation_settle_us;
};

struct ad7124_data {
	struct k_mutex lock;
	struct ad7124_channel channels[AD7124_MAX_CHANNELS];
	uint16_t configured;
	uint32_t io_control_1;
};

static const uint8_t register_length[] = {
	[AD7124_STATUS] = 1, [AD7124_ADC_CONTROL] = 2, [AD7124_DATA] = 3,
	[AD7124_IO_CONTROL_1] = 3, [AD7124_ID] = 1,
};

static uint8_t reg_len(uint8_t reg)
{
	if (reg >= AD7124_FILTER(0)) {
		return 3;
	}
	if (reg >= AD7124_CHANNEL(0)) {
		return 2;
	}
	return register_length[reg];
}

static int ad7124_read(const struct device *dev, uint8_t reg, uint32_t *value)
{
	const struct ad7124_config *config = dev->config;
	const uint8_t len = reg_len(reg);
	uint8_t tx[4] = {AD7124_COMM_READ | reg};
	uint8_t rx[4];
	const struct spi_buf tx_buf = {.buf = tx, .len = len + 1};
	const struct spi_buf rx_buf = {.buf = rx, .len = len + 1};
	const struct spi_buf_set tx_set = {.buffers = &tx_buf, .count = 1};
	const struct spi_buf_set rx_set = {.buffers = &rx_buf, .count = 1};
	int ret = spi_transceive_dt(&config->bus, &tx_set, &rx_set);

	if (ret) {
		return ret;
	}

	*value = 0;
	for (uint8_t i = 1; i <= len; i++) {
		*value = (*value << 8) | rx[i];
	}
	return 0;
}

static int ad7124_write(const struct device *dev, uint8_t reg, uint32_t value)
{
	const struct ad7124_config *config = dev->config;
	const uint8_t len = reg_len(reg);
	uint8_t tx[4] = {reg};

	for (uint8_t i = len; i > 0; i--) {
		tx[i] = value & 0xFF;
		value >>= 8;
	}

	const struct spi_buf tx_buf = {.buf = tx, .len = len + 1};
	const struct spi_buf_set tx_set = {.buffers = &tx_buf, .count = 1};

	return spi_write_dt(&config->bus, &tx_set);
}

static int ad7124_set_excitation(const struct device *dev, uint32_t excitation)
{
	struct ad7124_data *data = dev->data;
	uint32_t io_control_1 = (data->io_control_1 & ~AD7124_IO_IOUT_MASK) | excitation;
	int ret = ad7124_write(dev, AD7124_IO_CONTROL_1, io_control_1);

	if (ret == 0) {
		data->io_control_1 = io_control_1;
	}
	return ret;
}

/* The internal reference stays on, so internal-reference channels need no warm-up */
static uint32_t ad7124_control(const struct ad7124_config *config, uint8_t mode)
{
	return AD7124_CTRL_REF_EN | FIELD_PREP(AD7124_CTRL_POWER_MODE, config->power_mode) |
	       FIELD_PREP(AD7124_CTRL_MODE, mode);
}

static int ad7124_ref_sel(enum adc_reference reference, enum ad7124_ref_sel *ref_sel)
{
	switch (reference) {
	case ADC_REF_EXTERNAL0:
		*ref_sel = AD7124_REF_REFIN1;
		return 0;
	case ADC_REF_EXTERNAL1:
		*ref_sel = AD7124_REF_REFIN2;
		return 0;
	case ADC_REF_INTERNAL:
		*ref_sel = AD7124_REF_INTERNAL;
		return 0;
	case ADC_REF_VDD_1:
		*ref_sel = AD7124_REF_AVDD;
		return 0;
	default:
		return -EINVAL;
	}
}

static int ad7124_pga(enum adc_gain gain, uint8_t *pga)
{
	static const enum adc_gain gains[] = {ADC_GAIN_1,  ADC_GAIN_2,  ADC_GAIN_4,
					      ADC_GAIN_8,  ADC_GAIN_16, ADC_GAIN_32,
					      ADC_GAIN_64, ADC_GAIN_128};

	for (uint8_t i = 0; i < ARRAY_SIZE(gains); i++) {
		if (gains[i] == gain) {
			*pga = i;
			return 0;
		}
	}
	return -EINVAL;
}

static int ad7124_filter_fs(const struct device *dev, uint16_t acquisition_time, uint16_t *fs)
{
	const struct ad7124_config *config = dev->config;
	uint32_t sps = AD7124_DEFAULT_SPS;

	if (acquisition_time != ADC_ACQ_TIME_DEFAULT) {
		if (ADC_ACQ_TIME_UNIT(acquisition_time) != ADC_ACQ_TIME_TICKS) {
			return -EINVAL;
		}
		/* Ticks carry the output data rate in samples per second */
		sps = ADC_ACQ_TIME_VALUE(acquisition_time);
	}

	if (sps == 0) {
		return -EINVAL;
	}

	uint32_t value = DIV_ROUND_CLOSEST(master_clock_hz[config->power_mode],
					   AD7124_MCLK_DIVIDER * sps);

	if (value < 1 || value > AD7124_FILTER_FS_MAX) {
		return -EINVAL;
	}
	*fs = value;
	return 0;
}

static int ad7124_channel_setup(const struct device *dev, const struct adc_channel_cfg *cfg)
{
	struct ad7124_data *data = dev->data;
	struct ad7124_channel channel = {0};
	enum ad7124_ref_sel ref_sel;
	uint8_t pga;

	if (cfg->channel_id >= AD7124_MAX_CHANNELS || ad7124_ref_sel(cfg->reference, &ref_sel) || ad7124_pga(cfg->gain, &pga) ||
	    ad7124_filter_fs(dev, cfg->acquisition_time, &channel.filter_fs)) {
		LOG_ERR("invalid setup for channel %u", cfg->channel_id);
		return -EINVAL;
	}

	/* Buffers need inputs above AVSS, which external-reference RTD channels are */
	bool external = ref_sel == AD7124_REF_REFIN1 || ref_sel == AD7124_REF_REFIN2;

	channel.config = AD7124_CFG_BIPOLAR | FIELD_PREP(AD7124_CFG_REF_SEL, ref_sel) |
			 FIELD_PREP(AD7124_CFG_PGA, pga) |
			 (external ? AD7124_CFG_REF_BUF | AD7124_CFG_AIN_BUF : 0);
	channel.channel = AD7124_CH_ENABLE | FIELD_PREP(AD7124_CH_AINP, cfg->input_positive) |
			  FIELD_PREP(AD7124_CH_AINM, cfg->input_negative);

	if (cfg->current_source_pin_set) {
		uint8_t source = cfg->current_source_pin[0];
		uint8_t current = FIELD_GET(AD7124_SOURCE_CURRENT, source);
		uint8_t pin = cfg->current_source_pin[1];

		channel.has_excitation = true;
		channel.excitation = (source & AD7124_SOURCE_IOUT)
			? FIELD_PREP(AD7124_IO_IOUT1_CURRENT, current) |
			  FIELD_PREP(AD7124_IO_IOUT1_PIN, pin)
			: FIELD_PREP(AD7124_IO_IOUT0_CURRENT, current) |
			  FIELD_PREP(AD7124_IO_IOUT0_PIN, pin);
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	data->channels[cfg->channel_id] = channel;
	data->configured |= BIT(cfg->channel_id);
	k_mutex_unlock(&data->lock);
	return 0;
}

static int ad7124_wait_ready(const struct device *dev, uint32_t conversion_us)
{
	uint32_t status;
	int64_t deadline = k_uptime_get() + 2 * DIV_ROUND_UP(conversion_us, USEC_PER_MSEC) + 10;

	k_sleep(K_USEC(conversion_us));
	do {
		int ret = ad7124_read(dev, AD7124_STATUS, &status);

		if (ret) {
			return ret;
		}
		if ((status & AD7124_STATUS_RDY_N) == 0) {
			return 0;
		}
		k_sleep(AD7124_POLL_INTERVAL);
	} while (k_uptime_get() < deadline);

	return -ETIMEDOUT;
}

static int ad7124_convert(const struct device *dev, const struct ad7124_channel *channel,
			  uint32_t *code)
{
	const struct ad7124_config *config = dev->config;
	uint32_t conversion_us = (uint32_t)((uint64_t)AD7124_SINC4_SETTLE_CONVERSIONS *
					    AD7124_MCLK_DIVIDER * channel->filter_fs *
					    USEC_PER_SEC / master_clock_hz[config->power_mode]);
	int ret;

	ret = ad7124_write(dev, AD7124_CONFIG(0), channel->config);
	ret = ret ? ret : ad7124_write(dev, AD7124_FILTER(0),
				       FIELD_PREP(AD7124_FILTER_FS, channel->filter_fs));
	ret = ret ? ret : ad7124_write(dev, AD7124_CHANNEL(0), channel->channel);
	if (ret == 0 && channel->has_excitation) {
		ret = ad7124_set_excitation(dev, channel->excitation);
		k_sleep(K_USEC(config->excitation_settle_us));
	}
	ret = ret ? ret : ad7124_write(dev, AD7124_ADC_CONTROL,
				       ad7124_control(config, AD7124_MODE_SINGLE));
	ret = ret ? ret : ad7124_wait_ready(dev, conversion_us);
	ret = ret ? ret : ad7124_read(dev, AD7124_DATA, code);

	if (channel->has_excitation) {
		int off = ad7124_set_excitation(dev, 0);

		ret = ret ? ret : off;
	}
	return ret;
}

static int ad7124_adc_read(const struct device *dev, const struct adc_sequence *sequence)
{
	struct ad7124_data *data = dev->data;
	int32_t *buffer = sequence->buffer;
	int ret = 0;

	if (sequence->resolution != AD7124_RESOLUTION || sequence->oversampling ||
	    sequence->options != NULL || sequence->channels == 0 ||
	    (sequence->channels & ~data->configured) != 0 ||
	    sequence->buffer_size < POPCOUNT(sequence->channels) * sizeof(int32_t)) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	for (uint8_t id = 0; id < AD7124_MAX_CHANNELS && ret == 0; id++) {
		uint32_t code;

		if ((sequence->channels & BIT(id)) == 0) {
			continue;
		}
		ret = ad7124_convert(dev, &data->channels[id], &code);
		if (ret == 0) {
			*buffer++ = (int32_t)code;
		}
	}
	k_mutex_unlock(&data->lock);

	if (ret) {
		LOG_ERR("conversion failed: %d", ret);
	}
	return ret;
}

static int ad7124_init(const struct device *dev)
{
	const struct ad7124_config *config = dev->config;
	struct ad7124_data *data = dev->data;
	static const uint8_t reset[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
	const struct spi_buf reset_buf = {.buf = (void *)reset, .len = sizeof(reset)};
	const struct spi_buf_set reset_set = {.buffers = &reset_buf, .count = 1};
	uint32_t value = AD7124_STATUS_POR;
	int ret;

	k_mutex_init(&data->lock);

	if (!spi_is_ready_dt(&config->bus)) {
		return -ENODEV;
	}

	ret = spi_write_dt(&config->bus, &reset_set);
	for (int i = 0; ret == 0 && (value & AD7124_STATUS_POR) && i < AD7124_POR_POLL_COUNT; i++) {
		ret = ad7124_read(dev, AD7124_STATUS, &value);
	}
	if (ret == 0 && (value & AD7124_STATUS_POR)) {
		ret = -ETIMEDOUT;
	}
	ret = ret ? ret : ad7124_read(dev, AD7124_ID, &value);
	if (ret == 0 && value != AD7124_8_STD_ID && value != AD7124_8_B_W_ID &&
	    value != AD7124_8_NEW_ID) {
		LOG_ERR("unexpected device ID 0x%02x", value);
		ret = -ENODEV;
	}
	ret = ret ? ret : ad7124_read(dev, AD7124_IO_CONTROL_1, &data->io_control_1);
	ret = ret ? ret : ad7124_set_excitation(dev, 0);
	ret = ret ? ret : ad7124_write(dev, AD7124_ADC_CONTROL,
				       ad7124_control(config, AD7124_MODE_STANDBY));
	if (ret) {
		LOG_ERR("init failed: %d", ret);
	}
	return ret;
}

static DEVICE_API(adc, ad7124_api) = {
	.channel_setup = ad7124_channel_setup,
	.read = ad7124_adc_read,
	.ref_internal = AD7124_INTERNAL_REF_MV,
};

#define AD7124_DEFINE(inst)                                                                    \
	static const struct ad7124_config ad7124_config_##inst = {                             \
		.bus = SPI_DT_SPEC_INST_GET(inst, SPI_OP_MODE_MASTER | SPI_MODE_CPOL |         \
						  SPI_MODE_CPHA | SPI_WORD_SET(8)),            \
		.power_mode = DT_INST_PROP(inst, power_mode),                                 \
		.excitation_settle_us = DT_INST_PROP(inst, excitation_settle_us),             \
	};                                                                                     \
	static struct ad7124_data ad7124_data_##inst;                                          \
	DEVICE_DT_INST_DEFINE(inst, ad7124_init, NULL, &ad7124_data_##inst,                    \
			      &ad7124_config_##inst, POST_KERNEL, CONFIG_ADC_INIT_PRIORITY,    \
			      &ad7124_api);

DT_INST_FOREACH_STATUS_OKAY(AD7124_DEFINE)
