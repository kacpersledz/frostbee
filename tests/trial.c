// SPDX-License-Identifier: MIT
#include <stddef.h>
#define DT_NODE_EXISTS(x) 1
#define IS_ENABLED(x) ENABLED_##x
#define ENABLED_CONFIG_ZIGBEE_FOTA 1
#define ENABLED_CONFIG_BME280 (CONFIG_ZIGBEE_FOTA_IMAGE_TYPE != 1)
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <setjmp.h>

typedef int16_t zb_int16_t;
typedef uint16_t zb_uint16_t;
typedef uint8_t zb_uint8_t, zb_bufid_t;
struct k_timer;
#define CONFIG_ZIGBEE_FOTA_MANUFACTURER_ID 0x1234
#define ZB_ZCL_OTA_UPGRADE_STATUS_START 3
#define ZB_ZCL_OTA_UPGRADE_STATUS_RECEIVE 4
#define ZB_ZCL_OTA_UPGRADE_STATUS_ABORT 5
typedef struct {
	int upgrade_status;
	struct {
		struct { unsigned manufacturer, image_type; } start;
		struct { unsigned file_offset, data_length; uint8_t block_data[14]; } receive;
	} upgrade;
} zb_zcl_ota_upgrade_value_param_t;
typedef struct {
	int device_cb_id, status;
	struct { zb_zcl_ota_upgrade_value_param_t ota_value_param; } cb_param;
} zb_zcl_device_callback_param_t;

static zb_zcl_device_callback_param_t mock_cb;
enum { ADC_READY = 1, ADC_SETUP, SENSOR_READY, BUTTON_INIT, FOTA_INIT, NO_FAILURE };
static int running_image_confirmed, resets, writes, accepted, now, init_step, fail;
static bool armed;
static int sensor_error, adc_error, write_error, readback;
static int temp, humidity, test_voltage = 32;
static jmp_buf done;
#define atomic_get(p) (*(p))
#define atomic_set(p,v) (*(p) = (v))
#define sys_reboot(...) (++resets)
#define k_timer_stop(...) do { assert(armed); armed = false; } while (0)
#define k_mutex_lock(...)
#define k_mutex_unlock(...)
#define k_uptime_get() now
#define boot_write_img_confirmed() (writes++, write_error)
#define boot_is_img_confirmed() readback
#define LOG_INF(...)
#define LOG_ERR(...)
#define ZB_BUF_GET_PARAM(...) (&mock_cb)
#define ZB_ZCL_OTA_UPGRADE_VALUE_CB_ID 1
#define ZB_ZCL_OTA_UPGRADE_STATUS_BUSY 2
#define RET_OK 0
#ifdef FROSTBEE_DISPLAY
#define ZB_ZCL_OTA_UPGRADE_STATUS_OK 0
#define ZB_ZCL_OTA_UPGRADE_STATUS_ERROR 6
static bool ota_in_progress;
static bool fail_transfer;
static int aborts;
#define zigbee_fota_abort() (++aborts)
#define set_ota_poll_mode(enabled) (ota_in_progress = (enabled))
#define dashboard_register()
#define display_startup()
#define display_run()
static void zigbee_fota_zcl_cb(zb_bufid_t buf)
{
	(void)buf;
	accepted++;
	mock_cb.cb_param.ota_value_param.upgrade_status =
		fail_transfer ? ZB_ZCL_OTA_UPGRADE_STATUS_ERROR : ZB_ZCL_OTA_UPGRADE_STATUS_OK;
}
#else
#define zigbee_fota_zcl_cb(...) (++accepted)
#endif
#define k_work_init_delayable(...)
#define device_is_ready(...) (++init_step != fail)
#define adc_channel_setup(...) (++init_step == fail ? -1 : 0)
#define button_init() (++init_step == fail ? -1 : 0)
#define zigbee_fota_init(...) (++init_step == fail ? -1 : 0)
#define clusters_attr_init()
#define zb_set_ed_timeout(...)
#define zigbee_configure_sleepy_behavior(...)
#define ZB_ZCL_REGISTER_DEVICE_CB(...)
#define ZB_AF_REGISTER_DEVICE_CTX(...)
#define zigbee_enable()
#define K_TIMEOUT_ABS_MS(ms) (ms)
#define K_FOREVER -1
#define K_NO_WAIT 0
#define k_timer_start(t,ms,p) do { assert(!armed && ms == 65000 && p == K_NO_WAIT); armed = true; } while (0)
#define k_sleep(duration) do { assert(duration == K_FOREVER); longjmp(done, 1); } while (0)

struct sensor_value { int val1, val2; };
enum { SENSOR_CHAN_AMBIENT_TEMP, SENSOR_CHAN_HUMIDITY, SENSOR_CHAN_PRESS };
static int pressure = 101325000, pressure_error, fetches;
#define sensor_sample_fetch(...) (fetches++, sensor_error)
#define sensor_channel_get(dev, chan, value) channel_get(chan, value)
#define log_fixed2(...)

static int channel_get(int channel, struct sensor_value *v)
{
	int micro = channel == SENSOR_CHAN_PRESS ? pressure :
		(channel == SENSOR_CHAN_AMBIENT_TEMP ? temp : humidity) * 10000;
	v->val1 = micro / 1000000;
	v->val2 = micro % 1000000;
	return channel == SENSOR_CHAN_PRESS ? pressure_error : 0;
}

#ifdef FROSTBEE_DISPLAY
#define schedule_periodic_alarms() ((void)0)
struct test_pack { uint8_t voltage, percentage; };
#define pack ((struct test_pack){adc_error ? 0 : test_voltage, 100})
#else
static int read_battery_once(uint8_t *v, uint8_t *pct)
{
	*v = test_voltage;
	*pct = 100;
	return adc_error;
}
#endif

#define main startup
#include "startup.h"
#undef main

static void (*scheduled)(zb_uint8_t);

static void skip_startup(int status, int handler_result, int queue_result)
{
	int default_ret;
	bool handled = false;
#define ZB_ZDO_SIGNAL_SKIP_STARTUP 1
#define zigbee_default_signal_handler(id) (handled = true, handler_result)
#define ZB_SCHEDULE_APP_CALLBACK(fn, arg) (assert(handled), scheduled = (fn), queue_result)
#define ZB_ERROR_CHECK(ret) assert(ret == RET_OK)
	switch (ZB_ZDO_SIGNAL_SKIP_STARTUP) {
#include "skip.h"
	}
	assert(handled);
}

static void reject(int expected_writes)
{
	resets = writes = 0;
	check_trial(0);
	assert(resets == 1 && writes == expected_writes && !running_image_confirmed);
}

int main(int argc, char **argv)
{
#ifdef FROSTBEE_DISPLAY
	const int first = SENSOR_READY;
#else
	const int first = ADC_READY;
#endif
	for (fail = first; fail <= FOTA_INIT; fail++) {
		init_step = first - 1;
		resets = 0;
		armed = false;
		assert(startup() < 0 && armed && resets == 1 && !writes);
	}
	readback = 1;
	for (fail = first; fail <= NO_FAILURE; fail++) {
		init_step = first - 1;
		resets = 0;
		armed = false;
		if (fail == BUTTON_INIT || fail == NO_FAILURE) {
			/* Button failure and healthy confirmed startup both reach sleep. */
			if (!setjmp(done)) {
				startup();
				assert(false);
			}
			assert(init_step == FOTA_INIT);
		} else {
			assert(startup() < 0);
		}
		skip_startup(0, 0, 0);
		trial_timeout(NULL);
		assert(!armed && !resets && !writes && !scheduled);
	}
	readback = fail = 0;
	armed = false;
	init_step = first - 1;
	resets = 0;
	if (!setjmp(done)) {
		startup();
		assert(false);
	}
	assert(armed && !resets && init_step == FOTA_INIT && !writes);
	mock_cb.device_cb_id = 1;
	ota_callback(0);
	assert(mock_cb.cb_param.ota_value_param.upgrade_status == 2 && !accepted);
	trial_timeout(NULL);
	assert(resets == 1);
	skip_startup(-1, 0, 0);
	assert(resets == 2 && !scheduled);
	skip_startup(0, 0, -1);
	assert(resets == 3 && !writes);
	scheduled = NULL;
	skip_startup(0, 0, 0);
	assert(scheduled == check_trial && !writes);

	readback = 1;
#ifdef CONFIG_BME280
	pressure_error = -EIO; reject(0); pressure_error = 0;
	pressure = 29999999; reject(0);
	pressure = 110000001; reject(0);
	pressure = 101325000;
	temp = 8501; reject(0); temp = 0;
#endif
	sensor_error = -1; reject(0); sensor_error = 0;
	adc_error = -1; reject(0); adc_error = 0;
	test_voltage = 0; reject(0); test_voltage = 32;
	humidity = 10001; reject(0); humidity = 10000;
	temp = INT16_MIN; reject(0); temp = -4000;
	now = 60000; reject(0); now = 59999;
	write_error = -1; reject(1); write_error = 0;
	readback = 0; reject(1); readback = 1;
	resets = writes = 0;
	scheduled(0);
	check_trial(0);
	trial_timeout(NULL);
	ota_callback(0);
	assert(!armed && !resets && writes == 1 && running_image_confirmed && accepted == 1);

	struct measurement_snapshot sample;
	fetches = 0;
	temp = -1234;
	humidity = 5678;
	assert(!read_sensor_once(&sample) && fetches == 1);
	assert(sample.temperature == -1234 && sample.humidity == 5678);
#ifdef CONFIG_BME280
	_Static_assert(_Generic(sample.pressure, int16_t: 1, default: 0), "ZCL signed 16");
	assert(sample.pressure == 1013);
	pressure = 101350000;
	assert(!read_sensor_once(&sample) && sample.pressure == 1014);
	pressure = 0;
	assert(read_sensor_once(&sample) == -ERANGE);
#endif
	zb_zcl_ota_upgrade_value_param_t *ota = &mock_cb.cb_param.ota_value_param;
	assert(argc == 2);
	unsigned other_type = argv[1][0] - '0';
	assert(other_type != CONFIG_ZIGBEE_FOTA_IMAGE_TYPE);
	ota->upgrade.start.manufacturer = 0x1234;
	ota->upgrade.start.image_type = other_type;
	ota->upgrade_status = ZB_ZCL_OTA_UPGRADE_STATUS_START;
	ota_callback(0);
	assert(ota->upgrade_status == ZB_ZCL_OTA_UPGRADE_STATUS_ABORT && accepted == 1);
	ota->upgrade.start.image_type = CONFIG_ZIGBEE_FOTA_IMAGE_TYPE;
	ota->upgrade_status = ZB_ZCL_OTA_UPGRADE_STATUS_START;
	ota_callback(0);
	assert(accepted == 2);
#ifdef FROSTBEE_DISPLAY
	assert(ota_in_progress);
#endif
	ota->upgrade_status = ZB_ZCL_OTA_UPGRADE_STATUS_RECEIVE;
	ota->upgrade.receive.file_offset = 12;
	ota->upgrade.receive.data_length = 1;
	ota->upgrade.receive.block_data[0] = other_type;
	ota_callback(0);
	assert(ota->upgrade_status == ZB_ZCL_OTA_UPGRADE_STATUS_ABORT && accepted == 2);
#ifdef FROSTBEE_DISPLAY
	assert(!ota_in_progress && aborts == 1);
#endif
	ota->upgrade_status = ZB_ZCL_OTA_UPGRADE_STATUS_RECEIVE;
	ota->upgrade.receive.block_data[0] = CONFIG_ZIGBEE_FOTA_IMAGE_TYPE;
	ota_callback(0);
	assert(accepted == 3);
#ifdef FROSTBEE_DISPLAY
	ota->upgrade_status = ZB_ZCL_OTA_UPGRADE_STATUS_START;
	ota_callback(0);
	assert(ota_in_progress);
	ota->upgrade_status = ZB_ZCL_OTA_UPGRADE_STATUS_RECEIVE;
	fail_transfer = true;
	ota_callback(0);
	assert(!ota_in_progress);
#endif
}
