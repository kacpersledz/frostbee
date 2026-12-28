// Run beside copies of both converter files with zigbee-herdsman-converters 26.90.0.
import assert from 'node:assert/strict';
import {prepareDefinition} from 'zigbee-herdsman-converters';
import commonJS from './frostbee.js';
import modules from './frostbee.mjs';

for (const definitions of [commonJS, modules]) {
    assert.deepEqual(definitions.map(d => d.model), ['FBE_TH_1', 'FBE_WD_1']);
    for (const definition of definitions) {
        const d = prepareDefinition(definition);
        const weather = d.model === 'FBE_WD_1';
        assert.deepEqual(d.zigbeeModel, [d.model]);
        assert.equal(d.ota, true);
        const expected = ['temperature', 'humidity', 'battery', 'voltage'];
        assert.deepEqual((definition.options ?? []).map(o => o.name), weather ?
            ['active_hours_start', 'active_hours_end', 'dark_mode', 'partial_refreshes_before_full',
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
