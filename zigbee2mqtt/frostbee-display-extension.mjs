// Wire values are hundredths. The flags distinguish missing values from zero.
function encode({temperature, humidity}) {
    const hasT = Number.isFinite(temperature) && temperature >= -273.15 && temperature <= 327.67;
    const hasH = Number.isFinite(humidity) && humidity >= 0 && humidity <= 100;
    return {
        available: (hasT ? 1 : 0) | (hasH ? 2 : 0),
        temperature_outside: hasT ? Math.round(temperature * 100) : 0,
        humidity_outside: hasH ? Math.round(humidity * 100) : 0,
    };
}

function minutes(value, fallback) {
    return typeof value === "string" && /^(?:[01]\d|2[0-3]):[0-5]\d$/.test(value)
        ? Number(value.slice(0, 2)) * 60 + Number(value.slice(3)) : fallback;
}

function settings(options) {
    const limit = options.partial_refreshes_before_full;
    const id = options.external_sensor;
    return {
        start: minutes(options.active_hours_start, 360),
        end: minutes(options.active_hours_end, 1320),
        limit: Number.isInteger(limit) && limit >= 0 && limit <= 65535 ? limit : 10,
        source: typeof id === "string" && /^0x[0-9a-f]{16}$/i.test(id.trim())
            ? id.trim().toLowerCase() : "0x0000000000000000",
    };
}

// Temporary second subscription for existing forecast publishers.
const topicFilters = ["frostbee/forecast/+", "espressbee/forecast/+"];
const hour = 3600000;
const conditions = ["unknown", "sunny", "clear-night", "partlycloudy", "cloudy", "rainy", "pouring",
    "snowy", "snowy-rainy", "fog", "hail", "lightning", "lightning-rainy", "windy", "windy-variant", "exceptional"];

function timestamp(value) {
    // Reject implicit host time and dates JS would silently normalize (e.g. February 30).
    if (typeof value !== "string" ||
        !/^\d{4}-\d\d-\d\dT(?:[01]\d|2[0-3]):[0-5]\d:[0-5]\d(?:\.\d+)?(?:Z|[+-]\d\d:\d\d)$/.test(value)) return NaN;
    const day = value.slice(0, 10);
    const ms = Date.parse(value);
    return Number.isFinite(ms) && new Date(day).toISOString().startsWith(day) ? ms : NaN;
}

function cachePublication(cache, {topic, message}, logger) {
    const entity = /^(?:frostbee|espressbee)\/forecast\/(weather\.[a-z0-9_]+)$/.exec(topic)?.[1];
    if (!entity) return;
    const current = cache.get(entity);
    if (message.length === 0) {
        if (current?.topic === topic) cache.delete(entity);
        return;
    }
    let data;
    try {
        data = JSON.parse(message);
    } catch {
        return;
    }
    const published = timestamp(data?.published_at);
    const now = Date.now();
    if (!Number.isFinite(published) || published > now + 60000 || published + 2 * hour <= now ||
        published < current?.published || !Array.isArray(data.forecast)) return;

    // Prefer Frostbee on ties regardless of retained replay order.
    if (published === current?.published && current.topic.startsWith("frostbee/") && current.topic !== topic) return;
    const points = new Map();
    for (const point of data.forecast.slice(0, 24)) {
        const at = timestamp(point?.datetime);
        if (!(at > now && at <= published + 24 * hour) || at % 60000) continue;
        const {temperature, precipitation, condition} = point;
        const temp = Number.isFinite(temperature) && Math.abs(temperature) <= 127
            ? Math.sign(temperature) * Math.round(Math.abs(temperature) * 10) : -32768;
        const rain = Number.isFinite(precipitation) && precipitation >= 0 && precipitation <= 999.9
            ? Math.round(precipitation * 10) : 65535;
        const code = Math.max(0, conditions.indexOf(condition));
        if (temp !== -32768 || rain !== 65535 || typeof condition === "string") {
            points.set(at, {temp, rain, code});
        }
    }
    if (points.size) {
        cache.set(entity, {topic, published, points});
        logger.debug(`Frostbee cached ${entity} published ${data.published_at} (${points.size} points)`);
    }
}

// Short, stable identifier for the selected entity. Zero means disabled.
function sourceId(entity) {
    if (!entity) return 0;
    let hash = 2166136261;
    for (const byte of Buffer.from(entity)) hash = Math.imul(hash ^ byte, 16777619);
    return hash >>> 0 || 1;
}

function forecast(entry, extended) {
    const now = Date.now();
    // Advance on the timeline so both occurrences of a repeated local hour are distinct.
    let first = now - now % 60000;
    do {
        first += (60 - new Date(first).getMinutes()) * 60000;
    } while (new Date(first).getMinutes() !== 0); // Some DST shifts are half an hour.
    const expires = Math.min(first, (entry?.published ?? 0) + 2 * hour);
    const ttl = entry && entry.published <= now + 60000 ? Math.max(0, Math.ceil((expires - now) / 1000)) : 0;
    const reply = {ttl: 0};
    for (let i = 0; i < 5; i++) {
        const at = first + i * 2 * hour;
        const point = ttl ? entry.points.get(at) : undefined;
        const local = new Date(at);
        if (point) reply.ttl = ttl;
        reply[`minute${i}`] = point ? local.getHours() * 60 + local.getMinutes() : 65535;
        reply[`condition${i}`] = point?.code ?? 0;
        reply[`temperature${i}`] = point?.temp ?? -32768;
        reply[`rain${i}`] = point?.rain ?? 65535;
    }
    if (extended) {
        // Zigbee UTC seconds since 2000-01-01. A retry must keep the original deadline.
        reply.expires = reply.ttl ? Math.ceil(expires / 1000) - 946684800 : 0;
    }
    return reply;
}

export default class FrostbeeDisplay {
    constructor(zigbee, mqtt, state, publishEntityState, eventBus, enableDisableExtension,
                restartCallback, addExtension, settings, logger) {
        this.zigbee = zigbee;
        this.mqtt = mqtt;
        this.forecasts = new Map();
        this.state = state;
        this.eventBus = eventBus;
        this.logger = logger;
    }

    readings(display) {
        const id = display.options.external_sensor;
        if (typeof id !== "string" || !/^0x[0-9a-f]{16}$/i.test(id.trim())) return {};
        const source = this.zigbee.resolveEntity(id.trim().toLowerCase());
        if (!source?.isDevice() || source.ieeeAddr === display.ieeeAddr) return {};
        return this.state.get(source);
    }

    async start() {
        this.eventBus.onMQTTMessage(this, message => cachePublication(this.forecasts, message, this.logger));
        this.eventBus.onDeviceMessage(this, async ({device, cluster, type, endpoint, meta, data}) => {
            if (cluster !== "frostbeeOutside" ||
                !["FBE_WD_1", "FBE_WD_2"].includes(device.definition?.model) || endpoint.ID !== 1) return;
            const weather = type === "commandRequestForecast";
            const dashboard = type === "commandRequestDashboard";
            if (!weather && !dashboard && type !== "commandRequestOutside") return;
            try {
                const entity = device.options.weather_entity?.trim();
                const extended = data?.sourceSupport === 1;
                const payload = weather ? forecast(this.forecasts.get(entity), extended)
                    : encode(this.readings(device));
                if (dashboard) {
                    Object.assign(payload, settings(device.options));
                    if (extended && data?.clockSupport === 1) {
                        payload.clockEnabled = Number(device.options.clock_enabled === true);
                    }
                    if (data?.themeSupport === 1 && typeof device.options.dark_mode === "boolean") {
                        payload.darkMode = Number(device.options.dark_mode);
                    } else if (extended) {
                        // Keep the entity aligned even when there is no theme override.
                        payload.darkMode = 2;
                    }
                }
                if (extended && (dashboard || weather)) payload.entity = sourceId(entity);
                await endpoint.commandResponse(cluster, weather ? "forecast" : dashboard ? "dashboard" : "outside", payload,
                    {sendPolicy: "immediate", srcEndpoint: 1}, meta.zclTransactionSequenceNumber);
            } catch (error) {
                this.logger.warning(`Frostbee response to ${device.ieeeAddr} failed: ${error.message}`);
            }
        });
        await Promise.all(topicFilters.map(async filter => {
            try {
                await this.mqtt.subscribe(filter);
            } catch (error) {
                this.logger.warning(`Forecast subscription failed for ${filter}: ${error.message}`);
            }
        }));
    }

    async stop() {
        this.eventBus.removeListeners(this);
        this.forecasts.clear();
        await Promise.all(topicFilters.map(filter => this.mqtt.unsubscribe(filter)));
    }
}
