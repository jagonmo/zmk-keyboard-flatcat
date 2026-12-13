/*
 * Battery level with a charging estimate (zmk,battery-charge-estimate).
 *
 * ZMK derives the level from the cell voltage. While a TP4056 is charging,
 * that voltage sits near 4.2 V whatever the real charge, so the level reads
 * close to 100 % from the moment USB is plugged in. The charger's CHRG/STDBY
 * pins are not wired to the MCU on the FlatCat, so this driver estimates
 * instead:
 *
 *   off USB : the wrapped sensor's level, unchanged
 *   on USB  : last level read off USB, rising at the charger's rate, never
 *             above the (inflated) voltage reading, never below the start
 *
 * Charge model: constant current I = 1200 V / RPROG up to 80 %, about 90 %
 * of it stored; the constant-voltage phase tapers the current, modelled as
 * half the rate for the last 20 %. The keyboard's own draw (LEDs) while
 * charging is not subtracted.
 *
 * ZMK samples every CONFIG_ZMK_BATTERY_REPORT_INTERVAL seconds, so plugging
 * in is noticed at the next sample; the last off-USB sample is the start.
 * Booting on USB has no such sample, so the inflated reading is the start.
 */

#define DT_DRV_COMPAT zmk_battery_charge_estimate

#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/usb.h>

LOG_MODULE_REGISTER(battery_charge_estimate, CONFIG_SENSOR_LOG_LEVEL);

#define CC_LIMIT_PCT 80

struct bce_config {
    const struct device *battery;
    uint32_t capacity_mah;
    uint32_t rprog_ohms;
};

struct bce_data {
    struct sensor_value voltage; /* passed through */
    uint8_t reading;             /* wrapped sensor's level */
    uint8_t level;               /* what we report */
    bool on_usb;
    uint8_t last_off_usb;        /* 0 = none yet */
    uint8_t base;
    int64_t plugged_ms;
};

/* ms to gain 1 % of C mAh at ~90 % of I mA: C * 36000 / (0.9 * I). */
static int64_t ms_per_pct(const struct bce_config *cfg) {
    uint32_t ma = 1200000U / cfg->rprog_ohms;
    if (ma == 0) ma = 1;
    return (int64_t)cfg->capacity_mah * 36000 * 10 / ((int64_t)ma * 9);
}

static int gained_pct(const struct bce_config *cfg, int from, int64_t elapsed_ms) {
    const int64_t step = ms_per_pct(cfg);
    int gained = 0;
    if (from < CC_LIMIT_PCT) {
        int64_t cc_ms = (int64_t)(CC_LIMIT_PCT - from) * step;
        if (elapsed_ms < cc_ms) return (int)(elapsed_ms / step);
        gained = CC_LIMIT_PCT - from;
        elapsed_ms -= cc_ms;
    }
    return gained + (int)(elapsed_ms / (2 * step));
}

static int bce_sample_fetch(const struct device *dev, enum sensor_channel chan) {
    const struct bce_config *cfg = dev->config;
    struct bce_data *data = dev->data;

    if (chan != SENSOR_CHAN_ALL && chan != SENSOR_CHAN_GAUGE_STATE_OF_CHARGE &&
        chan != SENSOR_CHAN_GAUGE_VOLTAGE) {
        return -ENOTSUP;
    }
    if (!device_is_ready(cfg->battery)) {
        return -ENODEV;
    }

    int rc = sensor_sample_fetch(cfg->battery);
    if (rc) return rc;

    struct sensor_value soc;
    rc = sensor_channel_get(cfg->battery, SENSOR_CHAN_GAUGE_STATE_OF_CHARGE, &soc);
    if (rc) return rc;
    data->reading = CLAMP(soc.val1, 0, 100);

    if (sensor_channel_get(cfg->battery, SENSOR_CHAN_GAUGE_VOLTAGE, &data->voltage)) {
        data->voltage = (struct sensor_value){0};
    }

    if (!zmk_usb_is_powered()) {
        data->on_usb = false;
        if (data->reading) data->last_off_usb = data->reading;
        data->level = data->reading;
        return 0;
    }

    if (!data->on_usb) {
        data->on_usb = true;
        data->base = data->last_off_usb ? data->last_off_usb : data->reading;
        data->plugged_ms = k_uptime_get();
        LOG_DBG("on USB, estimating from %d%%", data->base);
    }

    int64_t est = data->base + gained_pct(cfg, data->base, k_uptime_get() - data->plugged_ms);
    if (est > data->reading) est = data->reading; /* the voltage is an upper bound */
    if (est < data->base) est = data->base;
    data->level = (uint8_t)CLAMP(est, 0, 100);
    LOG_DBG("charging: reading %d%%, estimate %d%%", data->reading, data->level);
    return 0;
}

static int bce_channel_get(const struct device *dev, enum sensor_channel chan,
                           struct sensor_value *val) {
    struct bce_data *data = dev->data;

    switch (chan) {
    case SENSOR_CHAN_GAUGE_STATE_OF_CHARGE:
        val->val1 = data->level;
        val->val2 = 0;
        return 0;
    case SENSOR_CHAN_GAUGE_VOLTAGE:
        *val = data->voltage;
        return 0;
    default:
        return -ENOTSUP;
    }
}

static const struct sensor_driver_api bce_api = {
    .sample_fetch = bce_sample_fetch,
    .channel_get = bce_channel_get,
};

static int bce_init(const struct device *dev) { return 0; }

#define BCE_DEFINE(n)                                                                              \
    static struct bce_data bce_data_##n;                                                           \
    static const struct bce_config bce_config_##n = {                                              \
        .battery = DEVICE_DT_GET(DT_INST_PHANDLE(n, battery)),                                     \
        .capacity_mah = DT_INST_PROP(n, capacity_mah),                                             \
        .rprog_ohms = DT_INST_PROP(n, rprog_ohms),                                                 \
    };                                                                                             \
    BUILD_ASSERT(DT_INST_PROP(n, rprog_ohms) > 0 && DT_INST_PROP(n, rprog_ohms) <= 1200000,        \
                 "rprog-ohms out of range");                                                       \
    DEVICE_DT_INST_DEFINE(n, bce_init, NULL, &bce_data_##n, &bce_config_##n, POST_KERNEL,          \
                          CONFIG_SENSOR_INIT_PRIORITY, &bce_api);

DT_INST_FOREACH_STATUS_OKAY(BCE_DEFINE)
