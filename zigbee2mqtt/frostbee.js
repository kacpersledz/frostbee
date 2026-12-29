const m = require('zigbee-herdsman-converters/lib/modernExtend');

const {Binary, Text, Numeric, access} = require("zigbee-herdsman-converters");
const {Zcl} = require("zigbee-herdsman");

// Optional trailing fields keep legacy dashboard requests and replies intact.
const optional = (name, type = Zcl.DataType.UINT8, size = 1) => ({name, type,
    conditions: [{type: Zcl.ParameterCondition.MINIMUM_REMAINING_BUFFER_BYTES, value: size}]});
const entity = optional("entity", Zcl.DataType.UINT32, 4);

const outside = {
    name: "espressbeeOutside",
    ID: 0xfc71,
    manufacturerCode: 0xfff1,
    attributes: {},
    commands: {
        requestForecast: {name: "requestForecast", ID: 2, parameters: [optional("sourceSupport")], response: 3},
        requestDashboard: {name: "requestDashboard", ID: 4, parameters: [optional("themeSupport"), optional("sourceSupport"), optional("clockSupport")], response: 5},
        requestOutside: {name: "requestOutside", ID: 0, parameters: [], response: 1},
    },
    commandsResponse: {
        forecast: {
            name: "forecast", ID: 3,
            parameters: [
                {name: "ttl", type: Zcl.DataType.UINT16},
                ...Array.from({length: 5}, (_, i) => [
                    {name: `minute${i}`, type: Zcl.DataType.UINT16},
                    {name: `condition${i}`, type: Zcl.DataType.UINT8},
                    {name: `temperature${i}`, type: Zcl.DataType.INT16},
                    {name: `rain${i}`, type: Zcl.DataType.UINT16},
                ]).flat(),
                entity, optional("expires", Zcl.DataType.UINT32, 4),
            ],
        },
        dashboard: {
            name: "dashboard", ID: 5,
            parameters: [
                {name: "available", type: Zcl.DataType.UINT8},
                {name: "temperature_outside", type: Zcl.DataType.INT16},
                {name: "humidity_outside", type: Zcl.DataType.UINT16},
                {name: "start", type: Zcl.DataType.UINT16},
                {name: "end", type: Zcl.DataType.UINT16},
                {name: "limit", type: Zcl.DataType.UINT16},
                {name: "source", type: Zcl.DataType.IEEE_ADDR},
                optional("darkMode"), entity, optional("clockEnabled"),
            ],
        },
        outside: {
            name: "outside", ID: 1,
            parameters: [
                {name: "available", type: Zcl.DataType.UINT8},
                {name: "temperature_outside", type: Zcl.DataType.INT16},
                {name: "humidity_outside", type: Zcl.DataType.UINT16},
            ],
        },
    },
};

function measurements(max = 3600) {
    return [
        m.battery({
            voltage: true,
            percentageReporting: true,
            voltageReporting: true,
            percentageReportingConfig: {min: 3600, max: 65000, change: 2},
            voltageReportingConfig: {min: 3600, max: 65000, change: 2},
        }),
        m.temperature({
            reporting: {min: 600, max, change: 10},
        }),
        m.humidity({
            reporting: {min: 600, max, change: 50},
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
    ...['FBE_WD_1', 'FBE_WD_2'].map(model => ({
        zigbeeModel: [model],
        model,
        vendor: 'Frostbee',
    options: [
        new Text("active_hours_start", access.SET)
            .withDescription("Local start inclusive, HH:MM (default 06:00). Equal times enable all-day operation."),
        new Text("active_hours_end", access.SET)
            .withDescription("Local end exclusive, HH:MM (default 22:00). May be earlier than start."),
        new Binary("clock_enabled", access.SET, true, false)
            .withDescription("Show HH:MM and refresh each minute during active hours (default false)."),
        new Binary("dark_mode", access.SET, true, false)
            .withDescription("White text on a black background (default false)."),
        ...(model === "FBE_WD_1" ? [new Numeric("partial_refreshes_before_full", access.SET)
            .withValueMin(0).withValueMax(65535).withValueStep(1)
            .withDescription("Successful partial updates before a full update (default 10, 0 disables periodic full updates).")] : []),
        new Text("weather_entity", access.SET)
            .withDescription("Home Assistant weather entity (weather.forecast_dom). Clear to disable."),
        new Text("external_sensor", access.SET)
            .withDescription("Outside sensor IEEE address (0x followed by 16 hex digits). Clear to disable."),
    ],
    // The extension handles this command without publishing a local measurement.
    fromZigbee: [{cluster: outside.name, type: ["commandRequestDashboard", "commandRequestOutside", "commandRequestForecast"], convert: () => {}}],

        description: `Weather Display ${model.slice(-1)} (BME280)`,
        ota: true,
        extend: [
            m.deviceAddCustomCluster(outside.name, outside),
            ...measurements(600),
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
                reporting: {min: 600, max: 600, change: 1},
            }),
        ],
    })),
];

module.exports = definitions;
