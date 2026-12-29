// Run beside copies of both converter files with zigbee-herdsman-converters 26.90.0.
import assert from 'node:assert/strict';
import {prepareDefinition} from 'zigbee-herdsman-converters';
import commonJS from './frostbee.js';
import modules from './frostbee.mjs';

for (const definitions of [commonJS, modules]) {
    assert.deepEqual(definitions.map(d => d.model), ['FBE_TH_1', 'FBE_WD_1', 'FBE_WD_2']);
    for (const definition of definitions) {
        const d = prepareDefinition(definition);
        const weather = d.model !== 'FBE_TH_1';
        assert.deepEqual(d.zigbeeModel, [d.model]);
        assert.equal(d.ota, true);
        const expected = ['temperature', 'humidity', 'battery', 'voltage'];
        assert.deepEqual((definition.options ?? []).map(o => o.name), weather ?
            ['active_hours_start', 'active_hours_end', 'clock_enabled', 'dark_mode',
                ...(d.model === 'FBE_WD_1' ? ['partial_refreshes_before_full'] : []),
                'weather_entity', 'external_sensor'] : []);
        if (weather) expected.push('pressure');
        assert.deepEqual(d.exposes.map(e => e.name).sort(), expected.sort());
        const pressure = d.fromZigbee.find(c => c.cluster === 'msPressureMeasurement');
        assert.equal(Boolean(pressure), weather);
        if (weather) {
            assert.equal(d.exposes.find(e => e.name === 'pressure').unit, 'hPa');
            const msg = {data: {measuredValue: 1013}};
            assert.deepEqual(await pressure.convert(d, msg, () => {}, {}, {}), {pressure: 1013});
            msg.data.measuredValue = -32768;
            assert.equal(await pressure.convert(d, msg, () => {}, {}, {}), undefined);
        }
    }
}

// Exercise the actual herdsman request parser and sleepy endpoint response encoder.
import {Zcl} from 'zigbee-herdsman';
import endpointModule from 'zigbee-herdsman/dist/controller/model/endpoint.js';
import Extension from './frostbee-display-extension.mjs';

process.env.TZ = 'Europe/Warsaw';
const now = Date.parse('2026-03-28T21:30:00Z');
Date.now = () => now;
const customClusters = {};
const definition = prepareDefinition(commonJS.find(d => d.model === (process.argv[3] ?? "FBE_WD_1")));
const device = {
    definition, customClusters, options: {}, ieeeAddr: '0x0000000000000001',
    addCustomCluster: (name, cluster) => { customClusters[name] = cluster; },
    pendingRequestTimeout: 10000,
};
await definition.onEvent({type: 'start', data: {device}});
const Endpoint = endpointModule.default;
const endpoint = Object.create(Endpoint.prototype);
endpoint.ID = 1;
endpoint.getDevice = () => device;
endpoint.pendingRequests = {filter(request) { assert.equal(request.sendPolicy, 'immediate'); }};
let reply;
endpoint.sendRequest = (frame, opts) => Endpoint.prototype.sendRequest.call(endpoint, frame, opts, async () => {
    reply = frame.toBuffer();
});
let publish, receive;
const bus = {
    onMQTTMessage: (_, fn) => { assert.equal(publish, undefined); publish = fn; },
    onDeviceMessage: (_, fn) => { assert.equal(receive, undefined); receive = fn; },
    removeListeners() { publish = receive = undefined; },
};
const topic = 'frostbee/forecast/weather.forecast_dom';
const message = JSON.stringify({
    published_at: new Date(now).toISOString(),
    forecast: Array.from({length: 10}, (_, i) => ({
        datetime: new Date(now + (i + 0.5) * 3600000).toISOString(),
        condition: 'rainy', temperature: -3.2, precipitation: 0.1,
    })),
});
const filters = ['frostbee/forecast/+', 'espressbee/forecast/+'];
const subscriptions = new Set();
const mqtt = {
    async subscribe(filter) {
        assert.ok(filters.includes(filter));
        subscriptions.add(filter);
        publish({topic: filter.replace("+", "weather.forecast_dom"), message});
    },
    async unsubscribe(filter) {
        assert.ok(filters.includes(filter));
        subscriptions.delete(filter);
        assert.equal(publish, undefined);
        assert.equal(receive, undefined);
    },
};
const ext = new Extension({}, mqtt, {}, null, bus, null, null, null, null, console);
await ext.start();
assert.deepEqual(subscriptions, new Set(filters));

const parse = bytes => Zcl.Frame.fromBuffer(0xfc71, Zcl.Header.fromBuffer(bytes), bytes, customClusters);
async function request(command, ...support) {
    const frame = parse(Buffer.from([0x15, 0xf1, 0xff, 42, command, ...support]));
    assert.equal(frame.cluster.name, 'frostbeeOutside');
    reply = undefined;
    await receive({device, endpoint, cluster: frame.cluster.name, data: frame.payload,
        type: 'command' + frame.command.name.replace(/^./, c => c.toUpperCase()),
        meta: {zclTransactionSequenceNumber: frame.header.transactionSequenceNumber}});
    assert.ok(reply, 'expected an immediate response');
    assert.deepEqual([...reply.subarray(0, 5)], [0x1d, 0xf1, 0xff, 42, command + 1]);
    return parse(reply).payload;
}
assert.equal((await request(2)).ttl, 0);
assert.equal(reply.length, 42);
device.options.weather_entity = 'weather.forecast_dom';
const legacy = await request(2);
assert.equal(reply.length, 42);
assert.equal(legacy.ttl, 1800);
assert.equal(legacy.temperature0, -32);
assert.equal(legacy.rain0, 1);
assert.deepEqual([legacy.minute0, legacy.minute1, legacy.minute2], [1380, 60, 240]);
const row = await request(2, 1);
assert.equal(reply.length, 50);
assert.equal(row.expires, now / 1000 - 946684800 + 1800);
assert.ok(row.entity);
if (process.argv[2]) {
    const {writeFileSync} = await import('node:fs');
    writeFileSync(process.argv[2], reply.subarray(5));
}
const settings = await request(4, 1, 1);
assert.equal(settings.entity, row.entity);
assert.equal(settings.darkMode, 2);
assert.equal(reply.length, 29);
const defaults = await request(4, 1, 1, 1);
assert.equal(defaults.clockEnabled, 0);
assert.equal(defaults.limit, 10);
assert.equal(defaults.entity, row.entity);
assert.equal(reply.length, 30);
device.options.partial_refreshes_before_full = 0;
assert.deepEqual(await request(4, 1, 1, 1), {...defaults, limit: 0});
delete device.options.partial_refreshes_before_full;
device.options.clock_enabled = true;
assert.equal((await request(4, 1, 1, 1)).clockEnabled, 1);
assert.equal((await request(4, 1, 1)).clockEnabled, undefined);
device.options.clock_enabled = false;
assert.equal((await request(4, 1, 1, 1)).clockEnabled, 0);
device.options.dark_mode = true;
assert.equal((await request(4, 1, 1)).darkMode, 1);
assert.equal(reply.length, 29);
await request(4, 1);
assert.equal(reply.length, 25);
await request(4);
assert.equal(reply.length, 24);
device.options.weather_entity = 'weather.other';
assert.notEqual((await request(4, 1, 1)).entity, row.entity);
assert.equal((await request(2, 1)).ttl, 0);
device.options.weather_entity = '';
assert.equal((await request(4, 1, 1)).entity, 0);
device.options.weather_entity = 'weather.forecast_dom';
Date.now = () => now + 2 * 3600000;
assert.equal((await request(2, 1)).ttl, 0);
Date.now = () => now;
assert.equal((await request(2, 1)).ttl, 1800);
const legacyTopic = 'espressbee/forecast/weather.forecast_dom';
publish({topic: legacyTopic, message: ''});
assert.equal((await request(2, 1)).ttl, 1800);
publish({topic, message: ''});
assert.equal((await request(2, 1)).ttl, 0);
publish({topic: legacyTopic, message});
assert.equal((await request(2, 1)).ttl, 1800);
await ext.stop();
assert.equal(subscriptions.size, 0);

// A new process starts with an empty map. Race a device request against
// retained replay while the subscription is still in progress.
let subscribed;
const pending = new Promise(resolve => { subscribed = resolve; });
const sensor = {ieeeAddr: '0x00124b0012345678', isDevice: () => true};
device.options.external_sensor = sensor.ieeeAddr;
const restarted = new Extension({resolveEntity: () => sensor}, {...mqtt, subscribe: () => pending},
    {get: source => source === sensor ? {temperature: 0} : {}}, null, bus, null, null, null, null, console);
const starting = restarted.start();
assert.equal((await request(4, 1, 1)).available, 1);
const uncached = await request(2, 1);
assert.equal(uncached.ttl, 0);
assert.equal(uncached.expires, 0);
assert.equal(uncached.entity, row.entity);
publish({topic, message});
assert.equal((await request(2, 1)).ttl, 1800);
subscribed();
await starting;
await restarted.stop();

// SUBACK can also precede replay. Reject expired retained data even
// with future points, then accept the current publication without a restart.
await restarted.start();
const dated = age => JSON.stringify({...JSON.parse(message),
    published_at: new Date(now - age).toISOString()});
publish({topic, message: dated(7200000)});
assert.equal((await request(2, 1)).ttl, 0);
publish({topic, message});
publish({topic, message: dated(7100000)});
assert.equal((await request(2, 1)).ttl, 1800);
await restarted.stop();

// A stalled SUBACK must not collect stale requests or send them after stop.
const finishes = [];
const stalled = new Extension({}, {...mqtt, subscribe: () => new Promise(resolve => { finishes.push(resolve); })},
    {}, null, bus, null, null, null, null, console);
const startup = stalled.start();
for (let i = 0; i < 4; i++) {
    assert.deepEqual(await request(2, 1), uncached);
}
await stalled.stop();
reply = undefined;
finishes.forEach(resolve => resolve());
await startup;
assert.equal(reply, undefined);
assert.equal(receive, undefined);
assert.equal(publish, undefined);

// A rejected subscription leaves dashboard handling and the MQTT listener usable.
const warnings = [];
const rejected = new Extension({}, {...mqtt, async subscribe() { throw new Error('denied'); }},
    {}, null, bus, null, null, null, null, {warning: msg => warnings.push(msg), debug() {}});
device.options.external_sensor = '';
await rejected.start();
assert.deepEqual(warnings, filters.map(filter => `Forecast subscription failed for ${filter}: denied`));
assert.equal((await request(4, 1, 1)).available, 0);
assert.equal((await request(2, 1)).ttl, 0);
publish({topic, message});
assert.equal((await request(2, 1)).ttl, 1800);
await rejected.stop();
assert.equal(rejected.forecasts.size, 0);
