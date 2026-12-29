// Optional broker test, Node >=22.6. From the repository root:
// d=$(mktemp -d)
// cp tests/mqtt.mjs zigbee2mqtt/frostbee-display-extension.mjs "$d/"
// npm install --prefix "$d" --ignore-scripts --no-audit --no-fund aedes@0.51.3 mqtt@5.15.2
// timeout 20 node "$d/mqtt.mjs"
import assert from 'node:assert/strict';
import {once} from 'node:events';
import {duplexPair} from 'node:stream';
import createBroker from 'aedes';
import {MqttClient} from 'mqtt';
import Extension from './frostbee-display-extension.mjs';

const broker = createBroker();
async function connect() {
    const client = new MqttClient(() => {
        const [device, server] = duplexPair();
        broker.handle(server);
        return device;
    }, {});
    await once(client, 'connect');
    return client;
}

const entity = 'weather.test';
const topic = 'frostbee/forecast/' + entity;
const publisher = await connect();
const published = Date.now();
await publisher.publishAsync(topic, JSON.stringify({
    published_at: new Date(published).toISOString(),
    forecast: [{datetime: new Date(published - published % 3600000 + 2 * 3600000).toISOString(), temperature: 21}],
}), {retain: true, qos: 1});
await publisher.endAsync(true);

// Each new client starts without a local cache. Use the same message shape
// as Zigbee2MQTT, which does not forward the MQTT packet's retain bit.
for (let i = 0; i < 2; i++) {
    const client = await connect();
    let listener;
    const bus = {
        onMQTTMessage(_, fn) {
            listener = (topic, bytes) => fn({topic, message: bytes.toString()});
            client.on('message', listener);
        },
        onDeviceMessage() {},
        removeListeners() { client.off('message', listener); },
    };
    const mqtt = {
        subscribe: filter => client.subscribeAsync(filter),
        unsubscribe: filter => client.unsubscribeAsync(filter),
    };
    const extension = new Extension({}, mqtt, {}, null, bus, null, null, null, null, console);
    async function replay() {
        const [received, , packet] = await once(client, 'message');
        assert.equal(received, topic);
        assert.equal(packet.retain, true);
        assert.equal(extension.forecasts.get(entity)?.published, published);
    }
    await Promise.all([replay(), extension.start()]);
    extension.forecasts.clear();
    const restored = replay();
    client.stream.destroy();
    await restored; // MQTT.js resubscribes without another extension start.
    await extension.stop();
    assert.equal(client.listenerCount('message'), 0);
    assert.equal(extension.forecasts.size, 0);
    await client.endAsync(true);
}
// A denied SUBACK removes the filter from MQTT.js automatic resubscription.
broker.authorizeSubscribe = (_client, _sub, done) => done(null, null);
const denied = await connect();
await assert.rejects(denied.subscribeAsync(topic), /Subscribe error/);
let retries = 0;
denied.on('packetsend', packet => {
    if (packet.cmd === 'subscribe') retries++;
});
const connected = once(denied, 'connect');
denied.stream.destroy();
await connected;
await denied.publishAsync('test/barrier', 'ok', {qos: 1});
assert.equal(retries, 0);
await denied.endAsync(true);
broker.close();
