/*
 * Frostbee - Zigbee Temperature & Humidity Sensor
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/dt-bindings/adc/nrf-saadc.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/dfu/mcuboot.h>

#ifdef CONFIG_RAM_POWER_DOWN_LIBRARY
#include <ram_pwrdn.h>
#endif

#if __has_include(<zephyr/app_version.h>)
#include <zephyr/app_version.h>
#define FROSTBEE_SW_VERSION APP_VERSION_STRING
#else
#define FROSTBEE_SW_VERSION "dev"
#endif

#include <zboss_api.h>
#include <zboss_api_addons.h>
#include <zigbee/zigbee_app_utils.h>
#include <zigbee/zigbee_error_handler.h>
#include <zigbee/zigbee_fota.h>
#include <zb_nrf_platform.h>

#if IS_ENABLED(CONFIG_ZIGBEE_FOTA)
/* The zigbee_fota library exposes its endpoint from the implementation. */
extern zb_af_endpoint_desc_t zigbee_fota_client_ep;

#if FROSTBEE_ENDPOINT == CONFIG_ZIGBEE_FOTA_ENDPOINT
#error "Frostbee endpoint and Zigbee OTA endpoint must be different."
#endif
#endif

#include "zb_frostbee.h"
#include "battery.h"
#ifdef FROSTBEE_DISPLAY
#include "weather_display.h"
#endif

LOG_MODULE_REGISTER(frostbee, LOG_LEVEL_INF);

BUILD_ASSERT(IS_ENABLED(CONFIG_BME280) != IS_ENABLED(CONFIG_SHT4X));
BUILD_ASSERT(CONFIG_ZIGBEE_FOTA_IMAGE_TYPE ==
	     (IS_ENABLED(CONFIG_DT_HAS_SOLOMON_SSD1683_BWR_ENABLED) ? 3 :
	      IS_ENABLED(CONFIG_BME280) ? 2 : 1));

#define SENSOR_READ_INTERVAL_S   600
#define BATTERY_READ_INTERVAL_S  64800
#define SED_LONG_POLL_MS       3000
#define OTA_LONG_POLL_MS         500

#define RECOVERY_QUEUE_RETRY_MS 30000
#define RECOVERY_BACKOFF_1_S    300
#define RECOVERY_BACKOFF_2_S    600
#define RECOVERY_BACKOFF_MAX_S  900

#define BUTTON_DEBOUNCE_MS         100
#define BUTTON_SHORT_PRESS_MAX_MS  1000
#define BUTTON_FACTORY_RESET_MS    5000

#define ADC_NODE        DT_NODELABEL(adc)
#define ADC_CHANNEL_ID  5
#define ADC_RESOLUTION  12
#define ADC_VREF_MV     600
#define ADC_GAIN_FACTOR 6
#define VDIV_FACTOR     2

#define FROSTBEE_TEMP_MIN_VALUE  (-4000)
#ifdef CONFIG_BME280
#define FROSTBEE_TEMP_MAX_VALUE  8500
#define FROSTBEE_PRESS_MIN_VALUE 300
#define FROSTBEE_PRESS_MAX_VALUE 1100
#else
#define FROSTBEE_TEMP_MAX_VALUE  12500
#endif
#define FROSTBEE_HUM_MIN_VALUE   0
#define FROSTBEE_HUM_MAX_VALUE   10000

#define RESET_BUTTON_NODE DT_ALIAS(sw0)

struct zb_device_ctx {
	zb_zcl_basic_attrs_ext_t basic_attr;
	zb_zcl_identify_attrs_t identify_attr;
	zb_uint8_t battery_voltage;
	zb_uint8_t battery_percentage;
	zb_int16_t temp_measure_value;
	zb_int16_t temp_min_value;
	zb_int16_t temp_max_value;
	zb_uint16_t temp_tolerance;
	zb_uint16_t hum_measure_value;
	zb_uint16_t hum_min_value;
	zb_uint16_t hum_max_value;
#ifdef CONFIG_BME280
	zb_int16_t pressure, pressure_min, pressure_max;
	zb_uint16_t pressure_tolerance;
#endif
};

static struct zb_device_ctx dev_ctx;

static const struct device *env_sensor = DEVICE_DT_GET(DT_NODELABEL(environment));
static const struct device *adc_dev = DEVICE_DT_GET(ADC_NODE);

#if DT_NODE_EXISTS(RESET_BUTTON_NODE)
static const struct gpio_dt_spec reset_button = GPIO_DT_SPEC_GET(RESET_BUTTON_NODE, gpios);
static struct gpio_callback button_cb_data;
static struct k_work_delayable debounce_work;
static struct k_work_delayable long_press_work;
static int64_t button_press_time;
static bool button_pressed_state;
static atomic_t long_press_handled;
#endif

static K_MUTEX_DEFINE(sensor_mutex);
static atomic_t zigbee_network_ready;
static bool ota_in_progress;
static atomic_t running_image_confirmed;
static struct k_work_delayable recovery_work;
static struct k_work_delayable periodic_rearm_work;
static atomic_t recovery_active;
static atomic_t recovery_callback_pending;
static atomic_t recovery_callback_running;
static atomic_t recovery_manual_kick;
static atomic_t recovery_epoch;
static atomic_t recovery_queued_epoch;
static atomic_t factory_reset_active;
static uint32_t recovery_attempt;
static uint32_t recovery_backoff_s = RECOVERY_BACKOFF_1_S;
static int64_t recovery_last_request_ms;
static uint32_t periodic_rearm_retries;

struct measurement_snapshot {
	zb_int16_t temperature;
	zb_uint16_t humidity;
#ifdef CONFIG_BME280
	zb_int16_t pressure;
#ifdef FROSTBEE_DISPLAY
	int16_t pressure_tenths;
#endif
#endif
	zb_uint8_t battery_voltage;
	zb_uint8_t battery_percentage;
};

enum button_report_frame {
	BUTTON_REPORT_FRAME_TEMPERATURE,
	BUTTON_REPORT_FRAME_HUMIDITY,
#ifdef CONFIG_BME280
	BUTTON_REPORT_FRAME_PRESSURE,
#endif
	BUTTON_REPORT_FRAME_POWER_CONFIG,
};

struct button_report_transaction {
	struct measurement_snapshot values;
	uint32_t sequence_id;
	uint32_t pending;
	uint32_t requested;
	uint32_t measurement_failed;
	uint32_t queued;
	uint32_t completed;
	uint32_t failed;
	uint32_t cancelled;
	uint32_t rerouted_to_recovery;
	enum button_report_frame frame;
	bool active;
};

static struct button_report_transaction button_report;

enum recovery_initial_trigger {
	RECOVERY_INITIAL_DEFAULT_HELPER,
	RECOVERY_INITIAL_PARENT_LOSS,
	RECOVERY_INITIAL_MANUAL,
};

static void recovery_manual_request(void);
static void recovery_end(const char *reason);
static void recovery_enter(const char *reason, enum recovery_initial_trigger initial);
static void short_button_action_cb(zb_uint8_t param);
static void periodic_rearm_retry(zb_bufid_t bufid);
static void periodic_rearm_work_handler(struct k_work *work);
static void button_report_start_next(void);
static void set_ota_poll_mode(bool enabled);

static struct adc_channel_cfg adc_cfg = {
	.gain = ADC_GAIN_1_6,
	.reference = ADC_REF_INTERNAL,
	.acquisition_time = ADC_ACQ_TIME_DEFAULT,
	.channel_id = ADC_CHANNEL_ID,
	.input_positive = NRF_SAADC_AIN5,
};

static int16_t adc_sample_buffer;
static struct adc_sequence adc_seq = {
	.channels = BIT(ADC_CHANNEL_ID),
	.buffer = &adc_sample_buffer,
	.buffer_size = sizeof(adc_sample_buffer),
	.resolution = ADC_RESOLUTION,
};

ZB_ZCL_DECLARE_BASIC_ATTRIB_LIST_EXT(
	basic_attr_list,
	&dev_ctx.basic_attr.zcl_version,
	&dev_ctx.basic_attr.app_version,
	&dev_ctx.basic_attr.stack_version,
	&dev_ctx.basic_attr.hw_version,
	dev_ctx.basic_attr.mf_name,
	dev_ctx.basic_attr.model_id,
	dev_ctx.basic_attr.date_code,
	&dev_ctx.basic_attr.power_source,
	dev_ctx.basic_attr.location_id,
	&dev_ctx.basic_attr.ph_env,
	dev_ctx.basic_attr.sw_ver);

ZB_ZCL_DECLARE_IDENTIFY_CLIENT_ATTRIB_LIST(identify_client_attr_list);
ZB_ZCL_DECLARE_IDENTIFY_SERVER_ATTRIB_LIST(identify_server_attr_list, &dev_ctx.identify_attr.identify_time);

static zb_zcl_attr_t power_config_attr_list[] = {
	{
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID,
		ZB_ZCL_ATTR_TYPE_U8,
		ZB_ZCL_ATTR_ACCESS_READ_ONLY | ZB_ZCL_ATTR_ACCESS_REPORTING,
		ZB_ZCL_NON_MANUFACTURER_SPECIFIC,
		(void *)&dev_ctx.battery_voltage
	},
	{
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID,
		ZB_ZCL_ATTR_TYPE_U8,
		ZB_ZCL_ATTR_ACCESS_READ_ONLY | ZB_ZCL_ATTR_ACCESS_REPORTING,
		ZB_ZCL_NON_MANUFACTURER_SPECIFIC,
		(void *)&dev_ctx.battery_percentage
	},
	{
		ZB_ZCL_NULL_ID,
		0,
		0,
		ZB_ZCL_NON_MANUFACTURER_SPECIFIC,
		NULL
	}
};

ZB_ZCL_DECLARE_TEMP_MEASUREMENT_ATTRIB_LIST(
	temp_measurement_attr_list,
	&dev_ctx.temp_measure_value,
	&dev_ctx.temp_min_value,
	&dev_ctx.temp_max_value,
	&dev_ctx.temp_tolerance);

ZB_ZCL_DECLARE_REL_HUMIDITY_MEASUREMENT_ATTRIB_LIST(
	humidity_attr_list,
	&dev_ctx.hum_measure_value,
	&dev_ctx.hum_min_value,
	&dev_ctx.hum_max_value);

#ifdef CONFIG_BME280
ZB_ZCL_DECLARE_PRESSURE_MEASUREMENT_ATTRIB_LIST(pressure_attr_list,
	&dev_ctx.pressure, &dev_ctx.pressure_min, &dev_ctx.pressure_max,
	&dev_ctx.pressure_tolerance);
#endif

ZB_DECLARE_FROSTBEE_CLUSTER_LIST(
	frostbee_clusters,
	basic_attr_list,
	identify_client_attr_list,
	identify_server_attr_list,
	power_config_attr_list,
	temp_measurement_attr_list,
	humidity_attr_list);

ZB_DECLARE_FROSTBEE_EP(
	frostbee_ep,
	FROSTBEE_ENDPOINT,
	frostbee_clusters);

#if IS_ENABLED(CONFIG_ZIGBEE_FOTA)
ZBOSS_DECLARE_DEVICE_CTX_2_EP(frostbee_ctx, zigbee_fota_client_ep, frostbee_ep);
#else
ZBOSS_DECLARE_DEVICE_CTX_1_EP(frostbee_ctx, frostbee_ep);
#endif

static void log_fixed2(const char *label, int32_t value)
{
	int32_t abs_value = value < 0 ? -value : value;
	LOG_INF("%s: %s%d.%02d", label, value < 0 ? "-" : "", abs_value / 100, abs_value % 100);
}

static void clusters_attr_init(void)
{
	dev_ctx.basic_attr.zcl_version = ZB_ZCL_VERSION;
	dev_ctx.basic_attr.app_version = 1;
	dev_ctx.basic_attr.stack_version = 1;
	dev_ctx.basic_attr.hw_version = 1;
	ZB_ZCL_SET_STRING_VAL(dev_ctx.basic_attr.mf_name, "Frostbee", 8);
	ZB_ZCL_SET_STRING_VAL(dev_ctx.basic_attr.model_id, FROSTBEE_MODEL, 8);
	ZB_ZCL_SET_STRING_VAL(dev_ctx.basic_attr.date_code, FROSTBEE_BUILD_DATE, 8);
	ZB_ZCL_SET_STRING_VAL(dev_ctx.basic_attr.sw_ver, FROSTBEE_SW_VERSION,
		ZB_ZCL_STRING_CONST_SIZE(FROSTBEE_SW_VERSION));
	ZB_ZCL_SET_STRING_VAL(dev_ctx.basic_attr.location_id, "", 0);
	dev_ctx.basic_attr.power_source = ZB_ZCL_BASIC_POWER_SOURCE_BATTERY;
	dev_ctx.basic_attr.ph_env = ZB_ZCL_BASIC_ENV_UNSPECIFIED;

	dev_ctx.identify_attr.identify_time = ZB_ZCL_IDENTIFY_IDENTIFY_TIME_DEFAULT_VALUE;

	dev_ctx.battery_voltage = 0xff;
	dev_ctx.battery_percentage = 0xff;
	dev_ctx.temp_measure_value = ZB_ZCL_ATTR_TEMP_MEASUREMENT_VALUE_UNKNOWN;
	dev_ctx.temp_min_value = FROSTBEE_TEMP_MIN_VALUE;
	dev_ctx.temp_max_value = FROSTBEE_TEMP_MAX_VALUE;
	dev_ctx.temp_tolerance = 20;
	dev_ctx.hum_measure_value = ZB_ZCL_ATTR_REL_HUMIDITY_MEASUREMENT_VALUE_UNKNOWN;
	dev_ctx.hum_min_value = FROSTBEE_HUM_MIN_VALUE;
	dev_ctx.hum_max_value = FROSTBEE_HUM_MAX_VALUE;
#ifdef CONFIG_BME280
	dev_ctx.pressure = ZB_ZCL_ATTR_PRESSURE_MEASUREMENT_VALUE_UNKNOWN;
	dev_ctx.pressure_min = FROSTBEE_PRESS_MIN_VALUE;
	dev_ctx.pressure_max = FROSTBEE_PRESS_MAX_VALUE;
	dev_ctx.pressure_tolerance = 1;
#endif
}

static int read_sensor_once(struct measurement_snapshot *sample)
{
	struct sensor_value temp;
	struct sensor_value hum;
	int ret;
	int64_t temp_micro;
	int64_t hum_micro;

	if (!device_is_ready(env_sensor)) {
		return -ENODEV;
	}

	ret = sensor_sample_fetch(env_sensor);
	if (ret < 0) {
		return ret;
	}

	ret = sensor_channel_get(env_sensor, SENSOR_CHAN_AMBIENT_TEMP, &temp);
	if (ret < 0) {
		return ret;
	}

	ret = sensor_channel_get(env_sensor, SENSOR_CHAN_HUMIDITY, &hum);
	if (ret < 0) {
		return ret;
	}

	temp_micro = (int64_t)temp.val1 * 1000000LL + temp.val2;
	hum_micro = (int64_t)hum.val1 * 1000000LL + hum.val2;
#ifdef CONFIG_BME280
	struct sensor_value pressure;

	ret = sensor_channel_get(env_sensor, SENSOR_CHAN_PRESS, &pressure);
	if (ret < 0) {
		return ret;
	}

	/* Zephyr uses kPa. One ZCL count is 0.1 kPa (1 hPa). */
	int64_t micro_kpa = (int64_t)pressure.val1 * 1000000LL + pressure.val2;

	if (micro_kpa < FROSTBEE_PRESS_MIN_VALUE * 100000LL ||
	    micro_kpa > FROSTBEE_PRESS_MAX_VALUE * 100000LL) {
		return -ERANGE;
	}
	sample->pressure = (micro_kpa + 50000) / 100000;
#ifdef FROSTBEE_DISPLAY
	sample->pressure_tenths = (micro_kpa + 5000) / 10000;
#endif
	LOG_INF("Pressure [hPa]: %d", sample->pressure);
#endif
	if ((IS_ENABLED(CONFIG_BME280) || !atomic_get(&running_image_confirmed)) &&
	    (temp_micro < -40000000LL || temp_micro > FROSTBEE_TEMP_MAX_VALUE * 10000LL ||
	     hum_micro < 0 || hum_micro > 100000000LL)) {
		return -ERANGE;
	}
	sample->temperature = (zb_int16_t)(temp_micro / 10000);
	sample->humidity = (zb_uint16_t)(hum_micro / 10000);

	log_fixed2("Temperature [C]", sample->temperature);
	log_fixed2("Humidity [%]", sample->humidity);
	return 0;
}

#ifdef FROSTBEE_DISPLAY
static bool adc_configured;
#endif

static int read_battery_once(zb_uint8_t *battery_zcl, zb_uint8_t *battery_pct_zcl)
{
	int ret;
	int16_t samples[5];
	int32_t adc_mv;
	int32_t battery_mv;

	if (!device_is_ready(adc_dev)) {
		return -ENODEV;
	}

#ifdef FROSTBEE_DISPLAY
	/* Retry setup on the normal battery schedule after a startup failure. */
	if (!adc_configured) {
		ret = adc_channel_setup(adc_dev, &adc_cfg);
		if (ret < 0) {
			return ret;
		}
		adc_configured = true;
	}
#endif
	for (int i = 0; i < 5; i++) {
		ret = adc_read(adc_dev, &adc_seq);
		if (ret < 0) {
			return ret;
		}

		samples[i] = adc_sample_buffer;
		if (i < 4) {
			k_usleep(500);
		}
	}

	adc_mv = filtered_adc(samples);
	adc_mv = (adc_mv * ADC_VREF_MV * ADC_GAIN_FACTOR) / 4095;
	battery_mv = adc_mv * VDIV_FACTOR;
	if (!atomic_get(&running_image_confirmed) && battery_mv <= 0) {
		return -ERANGE;
	}
	*battery_zcl = (zb_uint8_t)((battery_mv + 50) / 100);

	*battery_pct_zcl = calculate_pct_from_lookup(battery_mv);

	LOG_INF("Battery: %d mV (ZCL=%u), %u%% (ZCL=%u)",
		battery_mv, *battery_zcl, *battery_pct_zcl / 2, *battery_pct_zcl);

	return 0;
}

static zb_zcl_status_t set_measurement_attribute(zb_uint16_t cluster_id,
						 zb_uint16_t attr_id, void *value)
{
	return zb_zcl_set_attr_val(FROSTBEE_ENDPOINT, cluster_id,
		ZB_ZCL_CLUSTER_SERVER_ROLE, attr_id, value, ZB_FALSE);
}

static bool measurement_attributes_present(void)
{
	return zb_zcl_get_attr_desc_a(FROSTBEE_ENDPOINT,
			ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT,
			ZB_ZCL_CLUSTER_SERVER_ROLE,
			ZB_ZCL_ATTR_TEMP_MEASUREMENT_VALUE_ID) != NULL &&
#ifdef CONFIG_BME280
		zb_zcl_get_attr_desc_a(FROSTBEE_ENDPOINT,
			ZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT,
			ZB_ZCL_CLUSTER_SERVER_ROLE,
			ZB_ZCL_ATTR_PRESSURE_MEASUREMENT_VALUE_ID) != NULL &&
#endif
		zb_zcl_get_attr_desc_a(FROSTBEE_ENDPOINT,
			ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT,
			ZB_ZCL_CLUSTER_SERVER_ROLE,
			ZB_ZCL_ATTR_REL_HUMIDITY_MEASUREMENT_VALUE_ID) != NULL &&
		zb_zcl_get_attr_desc_a(FROSTBEE_ENDPOINT,
			ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
			ZB_ZCL_CLUSTER_SERVER_ROLE,
			ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID) != NULL &&
		zb_zcl_get_attr_desc_a(FROSTBEE_ENDPOINT,
			ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
			ZB_ZCL_CLUSTER_SERVER_ROLE,
			ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID) != NULL;
}

static int commit_sensor_values(struct measurement_snapshot *sample)
{
	zb_int16_t temperature = sample->temperature;
	zb_uint16_t humidity = sample->humidity;
	zb_int16_t old_temperature = dev_ctx.temp_measure_value;
	zb_uint16_t old_humidity = dev_ctx.hum_measure_value;
	zb_zcl_status_t temp_status;
	zb_zcl_status_t humidity_status;
	zb_zcl_status_t rollback_status;

	temp_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT,
		ZB_ZCL_ATTR_TEMP_MEASUREMENT_VALUE_ID, &temperature);
	humidity_status = set_measurement_attribute(
		ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT,
		ZB_ZCL_ATTR_REL_HUMIDITY_MEASUREMENT_VALUE_ID, &humidity);
#ifdef CONFIG_BME280
	zb_int16_t old_pressure = dev_ctx.pressure;
	zb_zcl_status_t pressure_status = set_measurement_attribute(
		ZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT,
		ZB_ZCL_ATTR_PRESSURE_MEASUREMENT_VALUE_ID, &sample->pressure);
#endif
	if (temp_status == ZB_ZCL_STATUS_SUCCESS &&
#ifdef CONFIG_BME280
	    pressure_status == ZB_ZCL_STATUS_SUCCESS &&
#endif
	    humidity_status == ZB_ZCL_STATUS_SUCCESS) {
		return 0;
	}

	LOG_ERR("Sensor attribute commit failed: temperature=%u humidity=%u",
		temp_status, humidity_status);
	rollback_status = set_measurement_attribute(
		ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT,
		ZB_ZCL_ATTR_TEMP_MEASUREMENT_VALUE_ID, &old_temperature);
	LOG_WRN("Sensor rollback: temperature=%u", rollback_status);
	rollback_status = set_measurement_attribute(
		ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT,
		ZB_ZCL_ATTR_REL_HUMIDITY_MEASUREMENT_VALUE_ID, &old_humidity);
	LOG_WRN("Sensor rollback: humidity=%u", rollback_status);
#ifdef CONFIG_BME280
	rollback_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT,
		ZB_ZCL_ATTR_PRESSURE_MEASUREMENT_VALUE_ID, &old_pressure);
	LOG_WRN("Sensor rollback: pressure=%u", rollback_status);
#endif
	return -EIO;
}

static int commit_battery_values(zb_uint8_t voltage, zb_uint8_t percentage)
{
	zb_uint8_t old_voltage = dev_ctx.battery_voltage;
	zb_uint8_t old_percentage = dev_ctx.battery_percentage;
	zb_zcl_status_t voltage_status;
	zb_zcl_status_t percentage_status;
	zb_zcl_status_t rollback_status;

	voltage_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID, &voltage);
	percentage_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID, &percentage);
	if (voltage_status == ZB_ZCL_STATUS_SUCCESS &&
	    percentage_status == ZB_ZCL_STATUS_SUCCESS) {
		return 0;
	}

	LOG_ERR("Battery attribute commit failed: voltage=%u percentage=%u",
		voltage_status, percentage_status);
	rollback_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID, &old_voltage);
	LOG_WRN("Battery rollback: voltage=%u", rollback_status);
	rollback_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID, &old_percentage);
	LOG_WRN("Battery rollback: percentage=%u", rollback_status);
	return -EIO;
}

static int commit_measurement_snapshot(const struct measurement_snapshot *values)
{
	struct measurement_snapshot old = {
		.temperature = dev_ctx.temp_measure_value,
		.humidity = dev_ctx.hum_measure_value,
#ifdef CONFIG_BME280
		.pressure = dev_ctx.pressure,
#endif
		.battery_voltage = dev_ctx.battery_voltage,
		.battery_percentage = dev_ctx.battery_percentage,
	};
	zb_zcl_status_t status[4 + IS_ENABLED(CONFIG_BME280)];
	zb_zcl_status_t rollback_status;

	if (!measurement_attributes_present()) {
		LOG_ERR("Button report attribute descriptor validation failed");
		return -ENOENT;
	}

	status[0] = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT,
		ZB_ZCL_ATTR_TEMP_MEASUREMENT_VALUE_ID, (void *)&values->temperature);
	status[1] = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT,
		ZB_ZCL_ATTR_REL_HUMIDITY_MEASUREMENT_VALUE_ID, (void *)&values->humidity);
	status[2] = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID,
		(void *)&values->battery_voltage);
	status[3] = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID,
		(void *)&values->battery_percentage);

	LOG_INF("Button report %u attribute commits: temp=%u hum=%u voltage=%u percentage=%u",
		button_report.sequence_id, status[0], status[1], status[2], status[3]);
#ifdef CONFIG_BME280
	status[4] = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT,
		ZB_ZCL_ATTR_PRESSURE_MEASUREMENT_VALUE_ID, (void *)&values->pressure);
#endif
	if (status[0] == ZB_ZCL_STATUS_SUCCESS &&
	    status[1] == ZB_ZCL_STATUS_SUCCESS &&
	    status[2] == ZB_ZCL_STATUS_SUCCESS &&
#ifdef CONFIG_BME280
	    status[4] == ZB_ZCL_STATUS_SUCCESS &&
#endif
	    status[3] == ZB_ZCL_STATUS_SUCCESS) {
		return 0;
	}

#ifdef CONFIG_BME280
	rollback_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT,
		ZB_ZCL_ATTR_PRESSURE_MEASUREMENT_VALUE_ID, &old.pressure);
	LOG_WRN("Button rollback pressure=%u", rollback_status);
#endif
	rollback_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT,
		ZB_ZCL_ATTR_TEMP_MEASUREMENT_VALUE_ID, &old.temperature);
	LOG_WRN("Button report %u rollback temperature=%u",
		button_report.sequence_id, rollback_status);
	rollback_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT,
		ZB_ZCL_ATTR_REL_HUMIDITY_MEASUREMENT_VALUE_ID, &old.humidity);
	LOG_WRN("Button report %u rollback humidity=%u",
		button_report.sequence_id, rollback_status);
	rollback_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID, &old.battery_voltage);
	LOG_WRN("Button report %u rollback voltage=%u",
		button_report.sequence_id, rollback_status);
	rollback_status = set_measurement_attribute(ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID,
		&old.battery_percentage);
	LOG_WRN("Button report %u rollback percentage=%u",
		button_report.sequence_id, rollback_status);
	return -EIO;
}

#ifdef FROSTBEE_DISPLAY
/* After startup only Zigbee writes this snapshot. The display receives copies. */
static struct weather latest = { .battery = BATTERY_UNAVAILABLE };

/* ZBOSS owns this after display startup. Only regular reads advance due. */
static struct {
	int64_t due;
	uint8_t voltage, percentage;
	bool pending;
} pack;

static void remember_battery(uint8_t voltage, uint8_t percentage)
{
	pack.voltage = voltage;
	pack.percentage = percentage;
	pack.pending = true;
	weather_battery(&latest, percentage);
}

static void flush_battery(void)
{
	if (pack.pending && !ota_in_progress && atomic_get(&zigbee_network_ready) &&
	    !atomic_get(&recovery_active) && !atomic_get(&factory_reset_active) &&
	    !commit_battery_values(pack.voltage, pack.percentage))
		pack.pending = false;
}

static void sample_battery(void)
{
	int64_t now = k_uptime_get();
	uint8_t voltage, percentage;

	if (now < pack.due)
		return;
	if (!pack.due)
		pack.due = now;
	do {
		pack.due += BATTERY_READ_INTERVAL_S * 1000;
	} while (pack.due <= now);
	if (!read_battery_once(&voltage, &percentage))
		remember_battery(voltage, percentage);
	else
		LOG_ERR("Battery measurement failed");
}

static void record_environment(int result, const struct measurement_snapshot *sample)
{
	if (result != 0) {
		if (latest.environment == ENV_VALID) {
			latest.environment = ENV_STALE;
		}
		return;
	}
	latest.temperature = sample->temperature;
	latest.humidity = sample->humidity;
	latest.pressure = sample->pressure;
	latest.pressure_tenths = sample->pressure_tenths;
	latest.environment = ENV_VALID;
}

static void display_startup(void)
{
	struct measurement_snapshot sample;

	k_mutex_lock(&sensor_mutex, K_FOREVER);
	record_environment(read_sensor_once(&sample), &sample);
	sample_battery();
	k_mutex_unlock(&sensor_mutex);
	dashboard_startup(&latest);
}
#endif

static int sensor_report(void)
{
	struct measurement_snapshot sample;
	int ret;

	k_mutex_lock(&sensor_mutex, K_FOREVER);
	ret = read_sensor_once(&sample);
#ifdef FROSTBEE_DISPLAY
	record_environment(ret, &sample);
	sample_battery();
	flush_battery();
#endif
	if (ret < 0) {
		LOG_ERR("Sensor read failed: %d", ret);
#ifdef FROSTBEE_DISPLAY
	} else if (!ota_in_progress && atomic_get(&zigbee_network_ready) && !atomic_get(&recovery_active)) {
#else
	} else {
#endif
		ret = commit_sensor_values(&sample);
	}
	k_mutex_unlock(&sensor_mutex);
	return ret;
}

#ifndef FROSTBEE_DISPLAY
static int battery_report(void)
{
	zb_uint8_t voltage;
	zb_uint8_t percentage;
	int ret;

	k_mutex_lock(&sensor_mutex, K_FOREVER);
	ret = read_battery_once(&voltage, &percentage);
	if (ret < 0) {
		LOG_ERR("Battery read failed: %d", ret);
	} else {
		ret = commit_battery_values(voltage, percentage);
	}
	k_mutex_unlock(&sensor_mutex);
	return ret;
}

static void measurement_update(void)
{
	(void)sensor_report();
	(void)battery_report();
}

#endif
static void button_report_log_counters(void)
{
	uint32_t accounted = button_report.completed +
		button_report.measurement_failed + button_report.failed +
		button_report.cancelled + button_report.rerouted_to_recovery +
		button_report.pending + (button_report.active ? 1U : 0U);

	LOG_INF("Button report counters: requested=%u measurement_failed=%u queued=%u completed=%u failed=%u cancelled=%u rerouted=%u pending=%u in_flight=%u",
		button_report.requested, button_report.measurement_failed,
		button_report.queued, button_report.completed, button_report.failed,
		button_report.cancelled, button_report.rerouted_to_recovery,
		button_report.pending, button_report.active ? 1U : 0U);
	if (accounted != button_report.requested) {
		LOG_ERR("Button report accounting mismatch: requested=%u accounted=%u",
			button_report.requested, accounted);
	}
}

static zb_ret_t button_report_submit_frame(enum button_report_frame frame);

static void button_report_send_cb(zb_uint8_t bufid)
{
	zb_zcl_command_send_status_t *send_status;
	zb_ret_t status;

	if (bufid == ZB_BUF_INVALID) {
		status = ZB_ZCL_STATUS_ABORT;
	} else {
		send_status = ZB_BUF_GET_PARAM(bufid, zb_zcl_command_send_status_t);
		status = send_status->status;
		zb_buf_free(bufid);
	}

	LOG_INF("Button report %u frame=%u callback status=%d",
		button_report.sequence_id, button_report.frame, status);
	if (!button_report.active) {
		LOG_WRN("Ignoring stale button report callback");
		return;
	}
	if (status != RET_OK) {
		LOG_ERR("Button report %u routing failed: frame=%u status=%d",
			button_report.sequence_id, button_report.frame, status);
		button_report.failed++;
		button_report.active = false;
		button_report_log_counters();
		button_report_start_next();
		return;
	}

	if (button_report.frame == BUTTON_REPORT_FRAME_POWER_CONFIG) {
		button_report.completed++;
		button_report.active = false;
		LOG_INF("Button report %u completed",
			button_report.sequence_id);
		button_report_log_counters();
		button_report_start_next();
		return;
	}

	button_report.frame++;
	status = button_report_submit_frame(button_report.frame);
	if (status != RET_OK) {
		button_report.failed++;
		button_report.active = false;
		button_report_log_counters();
		button_report_start_next();
	}
}

static zb_ret_t button_report_submit_frame(enum button_report_frame frame)
{
	zb_bufid_t bufid;
	zb_uint8_t *cmd_ptr;
	zb_uint16_t destination = 0;
	zb_uint16_t cluster_id;
	zb_ret_t ret;

	bufid = zb_buf_get_out();
	if (bufid == ZB_BUF_INVALID) {
		LOG_ERR("Button report %u frame=%u allocation failed",
			button_report.sequence_id, frame);
		return RET_NO_MEMORY;
	}

	cmd_ptr = ZB_ZCL_START_PACKET(bufid);
	ZB_ZCL_CONSTRUCT_GENERAL_COMMAND_REQ_FRAME_CONTROL_A(cmd_ptr,
		ZB_ZCL_FRAME_DIRECTION_TO_CLI,
		ZB_ZCL_NOT_MANUFACTURER_SPECIFIC,
		ZB_ZCL_ENABLE_DEFAULT_RESPONSE);
	ZB_ZCL_CONSTRUCT_COMMAND_HEADER(cmd_ptr, ZB_ZCL_GET_SEQ_NUM(),
		ZB_ZCL_CMD_REPORT_ATTRIB);

	switch (frame) {
	case BUTTON_REPORT_FRAME_TEMPERATURE:
		cluster_id = ZB_ZCL_CLUSTER_ID_TEMP_MEASUREMENT;
		ZB_ZCL_PACKET_PUT_DATA16_VAL(cmd_ptr,
			ZB_ZCL_ATTR_TEMP_MEASUREMENT_VALUE_ID);
		ZB_ZCL_PACKET_PUT_DATA8(cmd_ptr, ZB_ZCL_ATTR_TYPE_S16);
		ZB_ZCL_PACKET_PUT_DATA16_VAL(cmd_ptr,
			(zb_uint16_t)button_report.values.temperature);
		break;
	case BUTTON_REPORT_FRAME_HUMIDITY:
		cluster_id = ZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT;
		ZB_ZCL_PACKET_PUT_DATA16_VAL(cmd_ptr,
			ZB_ZCL_ATTR_REL_HUMIDITY_MEASUREMENT_VALUE_ID);
		ZB_ZCL_PACKET_PUT_DATA8(cmd_ptr, ZB_ZCL_ATTR_TYPE_U16);
		ZB_ZCL_PACKET_PUT_DATA16_VAL(cmd_ptr, button_report.values.humidity);
		break;
#ifdef CONFIG_BME280
	case BUTTON_REPORT_FRAME_PRESSURE:
		cluster_id = ZB_ZCL_CLUSTER_ID_PRESSURE_MEASUREMENT;
		ZB_ZCL_PACKET_PUT_DATA16_VAL(cmd_ptr, ZB_ZCL_ATTR_PRESSURE_MEASUREMENT_VALUE_ID);
		ZB_ZCL_PACKET_PUT_DATA8(cmd_ptr, ZB_ZCL_ATTR_TYPE_S16);
		ZB_ZCL_PACKET_PUT_DATA16_VAL(cmd_ptr, (zb_uint16_t)button_report.values.pressure);
		break;
#endif
	case BUTTON_REPORT_FRAME_POWER_CONFIG:
		cluster_id = ZB_ZCL_CLUSTER_ID_POWER_CONFIG;
		ZB_ZCL_PACKET_PUT_DATA16_VAL(cmd_ptr,
			ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID);
		ZB_ZCL_PACKET_PUT_DATA8(cmd_ptr, ZB_ZCL_ATTR_TYPE_U8);
		ZB_ZCL_PACKET_PUT_DATA8(cmd_ptr, button_report.values.battery_voltage);
		ZB_ZCL_PACKET_PUT_DATA16_VAL(cmd_ptr,
			ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID);
		ZB_ZCL_PACKET_PUT_DATA8(cmd_ptr, ZB_ZCL_ATTR_TYPE_U8);
		ZB_ZCL_PACKET_PUT_DATA8(cmd_ptr, button_report.values.battery_percentage);
		break;
	default:
		zb_buf_free(bufid);
		return RET_INVALID_PARAMETER;
	}

	button_report.frame = frame;
	ret = zb_zcl_finish_and_send_packet(bufid, cmd_ptr,
		(const zb_addr_u *)(const void *)&destination,
		ZB_APS_ADDR_MODE_DST_ADDR_ENDP_NOT_PRESENT, 0,
		FROSTBEE_ENDPOINT, ZB_AF_HA_PROFILE_ID, cluster_id,
		button_report_send_cb);
	LOG_INF("Button report %u frame=%u cluster=0x%04x submit=%d",
		button_report.sequence_id, frame, cluster_id, ret);
	if (ret != RET_OK) {
		/* Ownership transfers only when the stack accepts the send. */
		zb_buf_free(bufid);
		return ret;
	}
	if (frame == BUTTON_REPORT_FRAME_POWER_CONFIG) {
		button_report.queued++;
		LOG_INF("Button report %u queued",
			button_report.sequence_id);
	}
	return RET_OK;
}

static bool button_report_begin(void)
{
	int sensor_ret;
	int battery_ret;
	zb_ret_t send_ret;

	button_report.sequence_id++;
	button_report.active = true;
	k_mutex_lock(&sensor_mutex, K_FOREVER);
	sensor_ret = read_sensor_once(&button_report.values);
	battery_ret = read_battery_once(&button_report.values.battery_voltage,
		&button_report.values.battery_percentage);
#ifdef FROSTBEE_DISPLAY
	record_environment(sensor_ret, &button_report.values);
	if (!battery_ret) {
		remember_battery(button_report.values.battery_voltage, button_report.values.battery_percentage);
	}
	dashboard_cycle(&latest, true);
#endif
	if (sensor_ret < 0 || battery_ret < 0) {
		k_mutex_unlock(&sensor_mutex);
		button_report.measurement_failed++;
		button_report.active = false;
		LOG_ERR("Button report %u measurement failed: sensor=%d battery=%d",
			button_report.sequence_id, sensor_ret, battery_ret);
		button_report_log_counters();
		return false;
	}

	LOG_INF("Button report %u measurement ready: temp=%d humidity=%u voltage=%u percentage=%u",
		button_report.sequence_id, button_report.values.temperature,
		button_report.values.humidity, button_report.values.battery_voltage,
		button_report.values.battery_percentage);
	if (commit_measurement_snapshot(&button_report.values) < 0) {
		k_mutex_unlock(&sensor_mutex);
		button_report.failed++;
		button_report.active = false;
		button_report_log_counters();
		return false;
	}
#ifdef FROSTBEE_DISPLAY
	pack.pending = false;
#endif
	k_mutex_unlock(&sensor_mutex);

	send_ret = button_report_submit_frame(BUTTON_REPORT_FRAME_TEMPERATURE);
	if (send_ret != RET_OK) {
		button_report.failed++;
		button_report.active = false;
		button_report_log_counters();
		return false;
	}
	return true;
}

static void button_report_start_next(void)
{
	while (!button_report.active && button_report.pending > 0) {
		button_report.pending--;
		if (atomic_get(&factory_reset_active) || zb_bdb_is_factory_new() ||
		    ota_in_progress) {
			button_report.cancelled++;
			LOG_INF("Queued button report cancelled by OTA/factory reset state");
			button_report_log_counters();
			continue;
		}
		if (atomic_get(&recovery_active) ||
		    !atomic_get(&zigbee_network_ready) || !ZB_JOINED()) {
			button_report.rerouted_to_recovery++;
			LOG_INF("Queued button report rerouted to recovery");
			if (!atomic_get(&recovery_active)) {
				recovery_enter("queued button report while network unavailable",
					RECOVERY_INITIAL_MANUAL);
			} else {
				recovery_manual_request();
			}
			button_report_log_counters();
			continue;
		}
		if (button_report_begin()) {
			return;
		}
	}
}

static void sensor_periodic(zb_bufid_t bufid);

static zb_ret_t schedule_sensor(void)
{
#ifdef FROSTBEE_DISPLAY
	/* Anchor all local wakes to startup, including across alarm replacement. */
	int64_t now = k_uptime_get();
	int32_t delay = 1;
	if (pack.due > now)
		delay = (pack.due - now - 1) % (SENSOR_READ_INTERVAL_S * 1000) + 1;
	zb_ret_t ret = ZB_SCHEDULE_APP_ALARM(sensor_periodic, 0,
		ZB_MILLISECONDS_TO_BEACON_INTERVAL_CEIL(delay));
	if (ret == RET_OK)
		dashboard_sample_due(delay);
	else
		k_work_reschedule(&periodic_rearm_work, K_MSEC(RECOVERY_QUEUE_RETRY_MS));
#else
	zb_ret_t ret = ZB_SCHEDULE_APP_ALARM(sensor_periodic, 0,
		(zb_time_t)SENSOR_READ_INTERVAL_S * ZB_MILLISECONDS_TO_BEACON_INTERVAL(1000));
#endif
	return ret;
}

static void sensor_periodic(zb_bufid_t bufid)
{
	ARG_UNUSED(bufid);
	if (!atomic_get(&zigbee_network_ready) || atomic_get(&recovery_active)) {
#ifdef FROSTBEE_DISPLAY
		/* Keep sampling locally during a coordinator outage. */
		(void)sensor_report();
		schedule_sensor();
		dashboard_local(&latest);
#endif
		return;
	}
#ifdef FROSTBEE_DISPLAY
	(void)sensor_report();
	schedule_sensor();
	if (ota_in_progress)
		dashboard_local(&latest);
	else
		dashboard_cycle(&latest, false);
#else
	if (!ota_in_progress) {
		(void)sensor_report();
	}
	schedule_sensor();
#endif
}

#ifndef FROSTBEE_DISPLAY
static void battery_periodic(zb_bufid_t bufid)
{
	ARG_UNUSED(bufid);
	if (!atomic_get(&zigbee_network_ready) || atomic_get(&recovery_active)) {
		return;
	}
	if (!ota_in_progress) {
		(void)battery_report();
	}
	ZB_SCHEDULE_APP_ALARM(battery_periodic, 0,
			      (zb_time_t)BATTERY_READ_INTERVAL_S *
			      ZB_MILLISECONDS_TO_BEACON_INTERVAL(1000));
}

#endif

#if DT_NODE_EXISTS(RESET_BUTTON_NODE)
static void do_factory_reset(zb_uint8_t param)
{
	LOG_WRN("Factory reset requested, leaving network and erasing NVRAM");
	atomic_set(&factory_reset_active, 1);

#if IS_ENABLED(CONFIG_ZIGBEE_FOTA)
	if (ota_in_progress) {
		LOG_WRN("Aborting OTA because factory reset was requested");
		zigbee_fota_abort();
		set_ota_poll_mode(false);
	}
#endif

	recovery_end("factory reset");
	atomic_set(&zigbee_network_ready, 0);
#ifdef FROSTBEE_DISPLAY
	dashboard_cancel();
#endif
	(void)ZB_SCHEDULE_APP_ALARM_CANCEL(sensor_periodic, 0);
#ifndef FROSTBEE_DISPLAY
	(void)ZB_SCHEDULE_APP_ALARM_CANCEL(battery_periodic, 0);
#endif
	k_work_cancel_delayable(&periodic_rearm_work);
	zb_bdb_reset_via_local_action(param);
}

static void long_press_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	if (gpio_pin_get_dt(&reset_button) == 1) {
		atomic_set(&long_press_handled, 1);
		LOG_WRN("Button held >= 5s, scheduling factory reset");
		ZB_SCHEDULE_APP_CALLBACK(do_factory_reset, 0);
	}
}

static void debounce_handler(struct k_work *work)
{
	int pressed;

	ARG_UNUSED(work);
	pressed = gpio_pin_get_dt(&reset_button);

	if (pressed == button_pressed_state) {
		return;
	}
	button_pressed_state = pressed;

	if (pressed) {
		button_press_time = k_uptime_get();
		atomic_set(&long_press_handled, 0);
		k_work_schedule(&long_press_work, K_MSEC(BUTTON_FACTORY_RESET_MS));
		LOG_INF("Button pressed");
		return;
	}

	k_work_cancel_delayable(&long_press_work);

	if (atomic_get(&long_press_handled)) {
		atomic_set(&long_press_handled, 0);
		LOG_INF("Button released after long press");
		return;
	}

	if ((k_uptime_get() - button_press_time) < BUTTON_SHORT_PRESS_MAX_MS) {
		zb_ret_t ret = zigbee_schedule_callback(short_button_action_cb, 0);

		if (ret != RET_OK) {
			LOG_WRN("Short press callback queue failed: %d", ret);
		}
	} else {
		LOG_INF("Button released (no action)");
	}
}

static void button_callback(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);

	k_work_reschedule(&debounce_work, K_MSEC(BUTTON_DEBOUNCE_MS));
}

static int button_init(void)
{
	int ret;

	if (!gpio_is_ready_dt(&reset_button)) {
		return -ENODEV;
	}

	ret = gpio_pin_configure_dt(&reset_button, GPIO_INPUT);
	if (ret < 0) {
		return ret;
	}

	k_work_init_delayable(&debounce_work, debounce_handler);
	k_work_init_delayable(&long_press_work, long_press_handler);
	gpio_init_callback(&button_cb_data, button_callback, BIT(reset_button.pin));
	ret = gpio_add_callback(reset_button.port, &button_cb_data);
	if (ret < 0) {
		return ret;
	}
	ret = gpio_pin_get_dt(&reset_button);
	if (ret < 0) {
		return ret;
	}
	button_pressed_state = ret;
	ret = gpio_pin_interrupt_configure_dt(&reset_button, GPIO_INT_EDGE_BOTH);
	if (ret < 0) {
		return ret;
	}
	if (button_pressed_state) {
		atomic_set(&long_press_handled, 1);
		LOG_INF("Button held on boot, waiting for release");
	}
	return 0;
}
#endif

#ifdef CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT
static void try_enable_usb_logs(void)
{
	const struct device *cdc_dev;
	uint32_t dtr = 0U;
	int tries = 0;

	cdc_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
	if (!device_is_ready(cdc_dev)) {
		return;
	}

	while (tries < 50 && dtr == 0U) {
		uart_line_ctrl_get(cdc_dev, UART_LINE_CTRL_DTR, &dtr);
		k_msleep(100);
		tries++;
	}

	if (dtr) {
		LOG_INF("USB terminal connected (DTR set)");
	}
}

#endif

static void trial_timeout(struct k_timer *timer)
{
	if (!atomic_get(&running_image_confirmed)) {
		sys_reboot(SYS_REBOOT_COLD);
	}
}

K_TIMER_DEFINE(trial_timer, trial_timeout, NULL);

/* Only queued after initialization and ZBOSS SKIP_STARTUP handling. */
static void check_trial(zb_uint8_t param)
{
	struct measurement_snapshot sample;
#ifdef FROSTBEE_DISPLAY
	uint8_t voltage = pack.voltage, percentage = pack.percentage;
#else
	zb_uint8_t voltage, percentage;
#endif

	if (atomic_get(&running_image_confirmed)) {
		return;
	}

	k_mutex_lock(&sensor_mutex, K_FOREVER);
	bool valid = read_sensor_once(&sample) == 0 &&
		     sample.temperature >= FROSTBEE_TEMP_MIN_VALUE &&
		     sample.temperature <= FROSTBEE_TEMP_MAX_VALUE &&
		     sample.humidity <= FROSTBEE_HUM_MAX_VALUE &&
#ifndef FROSTBEE_DISPLAY
		     read_battery_once(&voltage, &percentage) == 0 &&
#endif
		     voltage != 0 && percentage <= 200;
	k_mutex_unlock(&sensor_mutex);

	if (!valid || k_uptime_get() >= 60000 ||
	    boot_write_img_confirmed() != 0 || !boot_is_img_confirmed()) {
		LOG_ERR("Trial health check or confirmation failed");
		sys_reboot(SYS_REBOOT_COLD);
		return;
	}
	atomic_set(&running_image_confirmed, 1);
	k_timer_stop(&trial_timer);
	LOG_INF("Local trial checks passed, image confirmed");
}

static void ota_callback(zb_bufid_t bufid)
{
	zb_zcl_device_callback_param_t *cb =
		ZB_BUF_GET_PARAM(bufid, zb_zcl_device_callback_param_t);
	bool confirmed = atomic_get(&running_image_confirmed);

	if (cb->device_cb_id == ZB_ZCL_OTA_UPGRADE_VALUE_CB_ID) {
		zb_zcl_ota_upgrade_value_param_t *ota = &cb->cb_param.ota_value_param;

		cb->status = RET_OK;
		if (!confirmed) {
			ota->upgrade_status = ZB_ZCL_OTA_UPGRADE_STATUS_BUSY;
			return;
		}
		if (ota->upgrade_status == ZB_ZCL_OTA_UPGRADE_STATUS_START &&
		    (ota->upgrade.start.manufacturer != CONFIG_ZIGBEE_FOTA_MANUFACTURER_ID ||
		     ota->upgrade.start.image_type != CONFIG_ZIGBEE_FOTA_IMAGE_TYPE)) {
			ota->upgrade_status = ZB_ZCL_OTA_UPGRADE_STATUS_ABORT;
			return;
		}
		/* Check the little-endian IDs even across split header blocks. */
		if (ota->upgrade_status == ZB_ZCL_OTA_UPGRADE_STATUS_RECEIVE &&
		    ota->upgrade.receive.file_offset < 14) {
			const uint8_t ids[] = {
				CONFIG_ZIGBEE_FOTA_MANUFACTURER_ID & 0xff,
				CONFIG_ZIGBEE_FOTA_MANUFACTURER_ID >> 8,
				CONFIG_ZIGBEE_FOTA_IMAGE_TYPE & 0xff,
				CONFIG_ZIGBEE_FOTA_IMAGE_TYPE >> 8,
			};
			for (unsigned i = 0; i < ota->upgrade.receive.data_length; i++) {
				unsigned offset = ota->upgrade.receive.file_offset + i;

				if (offset >= 10 && offset < 14 &&
				    ota->upgrade.receive.block_data[i] != ids[offset - 10]) {
					ota->upgrade_status = ZB_ZCL_OTA_UPGRADE_STATUS_ABORT;
#ifdef FROSTBEE_DISPLAY
					if (ota_in_progress) {
						zigbee_fota_abort();
						set_ota_poll_mode(false);
					}
#endif
					return;
				}
			}
		}
	}
	if (confirmed) {
#ifdef FROSTBEE_DISPLAY
		bool start = cb->device_cb_id == ZB_ZCL_OTA_UPGRADE_VALUE_CB_ID &&
			     cb->cb_param.ota_value_param.upgrade_status == ZB_ZCL_OTA_UPGRADE_STATUS_START;
#endif
		zigbee_fota_zcl_cb(bufid);
#ifdef FROSTBEE_DISPLAY
		if (cb->device_cb_id == ZB_ZCL_OTA_UPGRADE_VALUE_CB_ID) {
			uint8_t status = cb->cb_param.ota_value_param.upgrade_status;
			if (start && status == ZB_ZCL_OTA_UPGRADE_STATUS_OK)
				set_ota_poll_mode(true);
			else if (ota_in_progress && status == ZB_ZCL_OTA_UPGRADE_STATUS_ERROR)
				set_ota_poll_mode(false);
		}
#endif
	}
}

static void set_ota_poll_mode(bool enabled)
{
	/* Runtime poll control is ZBOSS-owned; callers must run in ZBOSS context. */
	zb_time_t interval = enabled ? OTA_LONG_POLL_MS : SED_LONG_POLL_MS;

#ifdef FROSTBEE_DISPLAY
	if (enabled != ota_in_progress)
		dashboard_ota(enabled);
	bool completed = ota_in_progress && !enabled;
#endif
	ota_in_progress = enabled;
#ifdef FROSTBEE_DISPLAY
	if (completed)
		flush_battery();
#endif
	zb_zdo_pim_set_long_poll_interval(interval);
	LOG_INF("OTA poll mode: enabled=%d interval=%ums", enabled, interval);
}

static void cancel_periodic_alarms(void)
{
#ifdef FROSTBEE_DISPLAY
	dashboard_cancel();
#endif
	zb_ret_t ret;

	ret = ZB_SCHEDULE_APP_ALARM_CANCEL(sensor_periodic, 0);
	if (ret != RET_OK && ret != RET_NOT_FOUND) {
		LOG_WRN("Sensor alarm cancel failed: %d", ret);
	}
#ifndef FROSTBEE_DISPLAY
	ret = ZB_SCHEDULE_APP_ALARM_CANCEL(battery_periodic, 0);
	if (ret != RET_OK && ret != RET_NOT_FOUND) {
		LOG_WRN("Battery alarm cancel failed: %d", ret);
	}
#endif
	k_work_cancel_delayable(&periodic_rearm_work);
}

static void schedule_periodic_alarms(void);

static void periodic_rearm_retry(zb_bufid_t bufid)
{
	ARG_UNUSED(bufid);
	schedule_periodic_alarms();
}

static void schedule_periodic_alarms(void)
{
#ifdef FROSTBEE_DISPLAY
	if (atomic_get(&factory_reset_active))
		return;
	(void)ZB_SCHEDULE_APP_ALARM_CANCEL(sensor_periodic, 0);
	(void)schedule_sensor();
#else
	zb_ret_t sensor_ret;
	zb_ret_t battery_ret;

	if (!atomic_get(&zigbee_network_ready) || atomic_get(&recovery_active)) {
		return;
	}

	(void)ZB_SCHEDULE_APP_ALARM_CANCEL(sensor_periodic, 0);
	(void)ZB_SCHEDULE_APP_ALARM_CANCEL(battery_periodic, 0);
	sensor_ret = schedule_sensor();
	battery_ret = ZB_SCHEDULE_APP_ALARM(battery_periodic, 0,
		(zb_time_t)BATTERY_READ_INTERVAL_S * ZB_MILLISECONDS_TO_BEACON_INTERVAL(1000));
	if (sensor_ret == RET_OK && battery_ret == RET_OK) {
		periodic_rearm_retries = 0;
		k_work_cancel_delayable(&periodic_rearm_work);
		return;
	}

	/* Keep the pair all-or-nothing so a retry cannot duplicate one alarm. */
	(void)ZB_SCHEDULE_APP_ALARM_CANCEL(sensor_periodic, 0);
	(void)ZB_SCHEDULE_APP_ALARM_CANCEL(battery_periodic, 0);
	periodic_rearm_retries++;
	LOG_WRN("Periodic alarm rearm failed: sensor=%d battery=%d retry=%u; retrying in %dms",
		sensor_ret, battery_ret, periodic_rearm_retries,
		RECOVERY_QUEUE_RETRY_MS);
	k_work_reschedule(&periodic_rearm_work, K_MSEC(RECOVERY_QUEUE_RETRY_MS));
#endif
}

static void periodic_rearm_work_handler(struct k_work *work)
{
	zb_ret_t ret;

	ARG_UNUSED(work);
#ifdef FROSTBEE_DISPLAY
	if (atomic_get(&factory_reset_active))
		return;
#else
	if (!atomic_get(&zigbee_network_ready) || atomic_get(&recovery_active)) {
		return;
	}
#endif

	ret = zigbee_schedule_callback(periodic_rearm_retry, 0);
	if (ret != RET_OK) {
		LOG_WRN("Periodic rearm callback queue failed: %d; retrying in %dms",
			ret, RECOVERY_QUEUE_RETRY_MS);
		k_work_reschedule(&periodic_rearm_work,
			K_MSEC(RECOVERY_QUEUE_RETRY_MS));
	}
}

static void recovery_schedule_next(uint32_t delay_s)
{
	if (atomic_get(&recovery_active)) {
		k_work_reschedule(&recovery_work, K_SECONDS(delay_s));
		LOG_INF("Recovery next burst in %us (epoch=%ld attempt=%u)", delay_s,
			(long)atomic_get(&recovery_epoch), recovery_attempt);
	}
}

static void recovery_note_trigger(const char *trigger)
{
	int64_t now = k_uptime_get();
	int64_t elapsed = recovery_last_request_ms ? now - recovery_last_request_ms : 0;

	recovery_attempt++;
	recovery_last_request_ms = now;
	LOG_WRN("Recovery trigger dispatched: %s epoch=%ld attempt=%u uptime_ms=%lld interval_ms=%lld",
		trigger, (long)atomic_get(&recovery_epoch), recovery_attempt, now, elapsed);
}

static void recovery_attempt_cb(zb_uint8_t param)
{
	atomic_val_t queued_epoch = atomic_get(&recovery_queued_epoch);
	bool manual;
	uint32_t next_delay = recovery_backoff_s;

	ARG_UNUSED(param);
	atomic_set(&recovery_callback_pending, 0);
	atomic_set(&recovery_callback_running, 1);

	if (!atomic_get(&recovery_active) || atomic_get(&factory_reset_active) ||
	    atomic_get(&zigbee_network_ready) || zb_bdb_is_factory_new() ||
	    queued_epoch != atomic_get(&recovery_epoch)) {
		LOG_INF("Ignoring stale recovery callback (queued=%ld current=%ld active=%ld ready=%d factory_new=%d reset=%ld)",
			(long)queued_epoch, (long)atomic_get(&recovery_epoch),
			(long)atomic_get(&recovery_active),
			(int)atomic_get(&zigbee_network_ready),
			zb_bdb_is_factory_new(), (long)atomic_get(&factory_reset_active));
		atomic_set(&recovery_callback_running, 0);
		return;
	}
	manual = atomic_set(&recovery_manual_kick, 0) != 0;

	if (ZB_JOINED()) {
		zb_bdb_initiate_tc_rejoin(ZB_UNDEFINED_BUFFER);
		recovery_note_trigger(manual ? "manual TC rejoin" : "TC rejoin");
	} else {
		user_input_indicate();
		recovery_note_trigger(manual ? "manual helper resume" : "helper resume");
	}

	if (!manual) {
		if (recovery_backoff_s == RECOVERY_BACKOFF_1_S) {
			recovery_backoff_s = RECOVERY_BACKOFF_2_S;
		} else {
			recovery_backoff_s = RECOVERY_BACKOFF_MAX_S;
		}
		next_delay = recovery_backoff_s;
	}

	atomic_set(&recovery_callback_running, 0);
	if (atomic_get(&recovery_manual_kick)) {
		/* A press raced with this callback after its atomic consume. */
		k_work_reschedule(&recovery_work, K_NO_WAIT);
	} else {
		recovery_schedule_next(next_delay);
	}
}

static void recovery_work_handler(struct k_work *work)
{
	zb_ret_t ret;
	atomic_val_t epoch;

	ARG_UNUSED(work);
	if (!atomic_get(&recovery_active) || atomic_get(&factory_reset_active) ||
	    atomic_get(&zigbee_network_ready)) {
		return;
	}
	if (atomic_get(&recovery_callback_running) ||
	    !atomic_cas(&recovery_callback_pending, 0, 1)) {
		k_work_reschedule(&recovery_work, K_MSEC(RECOVERY_QUEUE_RETRY_MS));
		return;
	}

	epoch = atomic_get(&recovery_epoch);
	atomic_set(&recovery_queued_epoch, epoch);
	ret = zigbee_schedule_callback(recovery_attempt_cb, 0);
	if (ret != RET_OK) {
		atomic_set(&recovery_callback_pending, 0);
		LOG_WRN("Recovery callback queue failed: %d; retrying in %dms", ret,
			RECOVERY_QUEUE_RETRY_MS);
		k_work_reschedule(&recovery_work, K_MSEC(RECOVERY_QUEUE_RETRY_MS));
		return;
	}
	LOG_INF("Recovery callback queued (epoch=%ld manual=%ld)", (long)epoch,
		(long)atomic_get(&recovery_manual_kick));
}

static void recovery_end(const char *reason)
{
	if (atomic_set(&recovery_active, 0)) {
		LOG_INF("Recovery ended: %s (epoch=%ld attempts=%u)", reason,
			(long)atomic_get(&recovery_epoch), recovery_attempt);
	}
	atomic_inc(&recovery_epoch);
	atomic_set(&recovery_manual_kick, 0);
	k_work_cancel_delayable(&recovery_work);
}

static void recovery_enter(const char *reason, enum recovery_initial_trigger initial)
{
	bool started;

	if (atomic_get(&factory_reset_active) || zb_bdb_is_factory_new()) {
		LOG_INF("Recovery suppressed: %s (factory-new/reset)", reason);
		return;
	}

	started = atomic_cas(&recovery_active, 0, 1);
	atomic_set(&zigbee_network_ready, 0);
	if (!started) {
		LOG_INF("Recovery already active: %s", reason);
		return;
	}

	atomic_inc(&recovery_epoch);
	atomic_set(&recovery_manual_kick, 0);
	recovery_attempt = 0;
	recovery_backoff_s = RECOVERY_BACKOFF_1_S;
	recovery_last_request_ms = 0;
	cancel_periodic_alarms();
#ifdef FROSTBEE_DISPLAY
	/* sensor_periodic continues locally and reschedules itself while the
	 * network is unavailable; rejoin replaces it via schedule_periodic_alarms. */
	(void)schedule_sensor();
#endif

#if IS_ENABLED(CONFIG_ZIGBEE_FOTA)
	if (ota_in_progress) {
		LOG_WRN("Aborting OTA because Zigbee parent was lost");
		zigbee_fota_abort();
		set_ota_poll_mode(false);
	}
#endif

	LOG_WRN("Recovery started: %s epoch=%ld joined=%d factory_new=%d", reason,
		(long)atomic_get(&recovery_epoch), ZB_JOINED(), zb_bdb_is_factory_new());

	if (initial == RECOVERY_INITIAL_DEFAULT_HELPER) {
		recovery_note_trigger("SDK helper burst");
	} else if (ZB_JOINED()) {
		zb_bdb_initiate_tc_rejoin(ZB_UNDEFINED_BUFFER);
		recovery_note_trigger(initial == RECOVERY_INITIAL_MANUAL ?
			"manual TC rejoin" : "TC rejoin bootstrap");
	} else if (bdb_start_top_level_commissioning(ZB_BDB_NETWORK_STEERING)) {
		recovery_note_trigger(initial == RECOVERY_INITIAL_MANUAL ?
			"manual steering bootstrap" : "steering bootstrap");
	} else {
		/* The SDK helper may already own the current burst. */
		recovery_note_trigger("existing SDK helper burst");
	}

	recovery_schedule_next(recovery_backoff_s);
}

static void recovery_manual_request(void)
{
	atomic_set(&recovery_manual_kick, 1);
	k_work_cancel_delayable(&recovery_work);
	if (!atomic_get(&recovery_callback_pending) &&
	    !atomic_get(&recovery_callback_running)) {
		k_work_reschedule(&recovery_work, K_NO_WAIT);
	}
}

static void short_button_action_cb(zb_uint8_t param)
{
	ARG_UNUSED(param);

	if (atomic_get(&factory_reset_active) || zb_bdb_is_factory_new()) {
		LOG_INF("Short press: ignored during factory-new/reset flow");
		return;
	}
	if (atomic_get(&recovery_active) || !atomic_get(&zigbee_network_ready) ||
	    !ZB_JOINED()) {
		if (!atomic_get(&recovery_active)) {
			recovery_enter("short press while network unavailable", RECOVERY_INITIAL_MANUAL);
		} else {
			LOG_INF("Short press: immediate recovery kick requested");
			recovery_manual_request();
		}
		return;
	}
	if (ota_in_progress) {
		LOG_INF("Short press: ignored during OTA transfer");
		return;
	}

	button_report.requested++;
	button_report.pending++;
	LOG_INF("Short press: button report requested=%u pending=%u",
		button_report.requested, button_report.pending);
	button_report_start_next();
}

static bool recovery_signal_success(zb_ret_t status)
{
	return status == RET_OK && ZB_JOINED() && !zb_bdb_is_factory_new();
}

static void network_ready_after_signal(zb_zdo_app_signal_type_t sig)
{
#ifndef FROSTBEE_DISPLAY
	bool recovery_was_active = atomic_get(&recovery_active);
#endif

	recovery_end("network ready");
	atomic_set(&factory_reset_active, 0);
	atomic_set(&zigbee_network_ready, 1);
	periodic_rearm_retries = 0;
	k_work_cancel_delayable(&periodic_rearm_work);
	set_ota_poll_mode(false);
	LOG_INF("Zigbee joined/rejoined (signal=%d), sensor=%us battery=%us", sig,
		SENSOR_READ_INTERVAL_S, BATTERY_READ_INTERVAL_S);
#ifdef FROSTBEE_DISPLAY
	(void)sensor_report();
	dashboard_cycle(&latest, false);
#else
	if (recovery_was_active) {
		(void)sensor_report();
		(void)battery_report();
	} else {
		measurement_update();
	}
#endif
	schedule_periodic_alarms();
}

#if IS_ENABLED(CONFIG_ZIGBEE_FOTA)
static void ota_evt_handler(const struct zigbee_fota_evt *evt)
{
	switch (evt->id) {
	case ZIGBEE_FOTA_EVT_PROGRESS:
		if (!ota_in_progress) {
			set_ota_poll_mode(true);
		}
		LOG_INF("OTA progress: %d%%", evt->dl.progress);
		break;

	case ZIGBEE_FOTA_EVT_FINISHED:
		LOG_INF("OTA image ready, rebooting into MCUboot");
		set_ota_poll_mode(false);
		sys_reboot(SYS_REBOOT_COLD);
		break;

	case ZIGBEE_FOTA_EVT_ERROR:
		LOG_ERR("OTA transfer failed");
		set_ota_poll_mode(false);
		break;

	default:
		break;
	}
}
#endif

void zboss_signal_handler(zb_bufid_t bufid)
{
	zb_zdo_app_signal_hdr_t *sig_hndler = NULL;
	zb_zdo_app_signal_type_t sig = zb_get_app_signal(bufid, &sig_hndler);
	zb_ret_t status = ZB_GET_APP_SIGNAL_STATUS(bufid);
	zb_ret_t default_ret;

#if IS_ENABLED(CONFIG_ZIGBEE_FOTA)
	zigbee_fota_signal_handler(bufid);
#endif

	switch (sig) {
	case ZB_ZDO_SIGNAL_SKIP_STARTUP:
#ifdef FROSTBEE_DISPLAY
		schedule_periodic_alarms();
#endif
		default_ret = zigbee_default_signal_handler(bufid);
		if (!atomic_get(&running_image_confirmed) &&
		    (status != RET_OK || default_ret != RET_OK ||
		     ZB_SCHEDULE_APP_CALLBACK(check_trial, 0) != RET_OK)) {
			sys_reboot(SYS_REBOOT_COLD);
		}
		ZB_ERROR_CHECK(default_ret);
		break;

	case ZB_BDB_SIGNAL_DEVICE_REBOOT:
	case ZB_BDB_SIGNAL_STEERING:
	case ZB_BDB_SIGNAL_TC_REJOIN_DONE:
		default_ret = zigbee_default_signal_handler(bufid);
		LOG_INF("Zigbee lifecycle signal=%d status=%d default_handler=%d joined=%d factory_new=%d",
			sig, status, default_ret, ZB_JOINED(), zb_bdb_is_factory_new());
		if (recovery_signal_success(status)) {
			network_ready_after_signal(sig);
		} else {
			LOG_WRN("Zigbee lifecycle failed: signal=%d status=%d helper=%d",
				sig, status, default_ret);
			recovery_enter("failed Zigbee lifecycle signal",
				RECOVERY_INITIAL_DEFAULT_HELPER);
		}
		break;

	case ZB_ZDO_SIGNAL_LEAVE:
		atomic_set(&zigbee_network_ready, 0);
		default_ret = zigbee_default_signal_handler(bufid);
		LOG_WRN("Zigbee leave signal status=%d default_handler=%d reset=%ld factory_new=%d",
			status, default_ret, (long)atomic_get(&factory_reset_active),
			zb_bdb_is_factory_new());
		if (!atomic_get(&factory_reset_active) && !zb_bdb_is_factory_new()) {
			recovery_enter("unexpected leave", RECOVERY_INITIAL_DEFAULT_HELPER);
		}
		break;

	case ZB_NWK_SIGNAL_NO_ACTIVE_LINKS_LEFT:
		default_ret = zigbee_default_signal_handler(bufid);
		LOG_WRN("No active parent links: status=%d default_handler=%d joined=%d",
			status, default_ret, ZB_JOINED());
		recovery_enter("no active parent links", RECOVERY_INITIAL_PARENT_LOSS);
		break;

	case ZB_NLME_STATUS_INDICATION: {
		zb_zdo_signal_nlme_status_indication_params_t *params =
			ZB_ZDO_SIGNAL_GET_PARAMS(sig_hndler,
				zb_zdo_signal_nlme_status_indication_params_t);

		default_ret = zigbee_default_signal_handler(bufid);
		LOG_WRN("NLME status=0x%02x address=0x%04x signal_status=%d default_handler=%d joined=%d",
			params->nlme_status.status, params->nlme_status.network_addr,
			status, default_ret, ZB_JOINED());
		if (params->nlme_status.status == ZB_NWK_COMMAND_STATUS_PARENT_LINK_FAILURE) {
			recovery_enter("NLME parent link failure", RECOVERY_INITIAL_PARENT_LOSS);
		} else {
			ZB_ERROR_CHECK(default_ret);
		}
		break;
	}

	default:
		default_ret = zigbee_default_signal_handler(bufid);
		ZB_ERROR_CHECK(default_ret);
		break;
	}

	if (bufid) {
		zb_buf_free(bufid);
	}
}

static int initialize(void)
{
	int ret;

	LOG_INF("Frostbee boot");
	k_work_init_delayable(&recovery_work, recovery_work_handler);
	k_work_init_delayable(&periodic_rearm_work, periodic_rearm_work_handler);

#ifdef CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT
	try_enable_usb_logs();
#endif

#ifndef FROSTBEE_DISPLAY
	if (!device_is_ready(adc_dev)) {
		LOG_ERR("ADC not ready");
		return -ENODEV;
	}

	ret = adc_channel_setup(adc_dev, &adc_cfg);
	if (ret < 0) {
		LOG_ERR("ADC channel setup failed: %d", ret);
		return ret;
	}

#endif
	if (!device_is_ready(env_sensor)) {
		LOG_ERR("Environmental sensor not ready");
		return -ENODEV;
	}

#if DT_NODE_EXISTS(RESET_BUTTON_NODE)
	ret = button_init();
	if (ret < 0) {
		LOG_ERR("Button init failed: %d", ret);
		if (!atomic_get(&running_image_confirmed)) {
			return ret;
		}
	}
#endif

	clusters_attr_init();

	zb_set_ed_timeout(ED_AGING_TIMEOUT_64MIN);
	zigbee_configure_sleepy_behavior(true);

#if IS_ENABLED(CONFIG_ZIGBEE_FOTA)
	ret = zigbee_fota_init(ota_evt_handler);
	if (ret < 0) {
		LOG_ERR("zigbee_fota_init failed: %d", ret);
		return ret;
	}
	ZB_ZCL_REGISTER_DEVICE_CB(ota_callback);
#endif

	ZB_AF_REGISTER_DEVICE_CTX(&frostbee_ctx);

#ifdef FROSTBEE_DISPLAY
	dashboard_register();
	display_startup();
#endif
	zigbee_enable();

	LOG_INF("Zigbee enabled (%s, sensor=%us battery=%us)",
		FROSTBEE_SW_VERSION, SENSOR_READ_INTERVAL_S, BATTERY_READ_INTERVAL_S);

	return 0;
}

int main(void)
{
#ifdef CONFIG_RAM_POWER_DOWN_LIBRARY
#ifdef FROSTBEE_DISPLAY
	/* Keep RAM8 section 5 powered across System ON sleep and reset. */
	extern char _image_ram_end[];
	power_down_ram((uintptr_t)_image_ram_end, 0x20038000);
#else
	power_down_unused_ram();
#endif
#endif
	atomic_set(&running_image_confirmed, boot_is_img_confirmed());
	if (!atomic_get(&running_image_confirmed)) {
		k_timer_start(&trial_timer, K_TIMEOUT_ABS_MS(65000), K_NO_WAIT);
	}
	int ret = initialize();

	if (ret != 0) {
		if (!atomic_get(&running_image_confirmed)) {
			sys_reboot(SYS_REBOOT_COLD);
		}
		return ret;
	}

#ifdef FROSTBEE_DISPLAY
	display_run();
#endif
	while (1) {
		k_sleep(K_FOREVER);
	}
}
