const m = require('zigbee-herdsman-converters/lib/modernExtend');

function measurements() {
    return [
        m.battery({
            voltage: true,
            percentageReporting: true,
            voltageReporting: true,
            percentageReportingConfig: {min: 3600, max: 65000, change: 2},
            voltageReportingConfig: {min: 3600, max: 65000, change: 2},
        }),
        m.temperature({
            reporting: {min: 600, max: 3600, change: 10},
        }),
        m.humidity({
            reporting: {min: 600, max: 3600, change: 50},
        }),
    ];
}

const definitions = [
    {
        zigbeeModel: ['FBE_TH_1'],
        model: 'FBE_TH_1',
        vendor: 'Frostbee',
        description: 'Temperature & humidity sensor (SHT40)',
        ota: true,
        extend: measurements(),
    },
    {
        zigbeeModel: ['FBE_WD_1'],
        model: 'FBE_WD_1',
        vendor: 'Frostbee',
        description: 'Weather Display 1 (BME280)',
        ota: true,
        extend: [
            ...measurements(),
            m.pressure({
                unit: 'hPa',
                scale: 1,
                fzConvert: (_model, msg) => {
                    const pressure = msg.data.measuredValue;
                    // Ignore the ZCL unknown sentinel and out-of-range readings.
                    if (Number.isInteger(pressure) && pressure >= 300 && pressure <= 1100) {
                        return {pressure};
                    }
                },
                reporting: {min: 600, max: 3600, change: 1},
            }),
        ],
    },
];

module.exports = definitions;
