import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import pins
from esphome.components import climate, switch
from esphome.const import CONF_ID

DEPENDENCIES = []
AUTO_LOAD = ["climate", "switch"]

CONF_CIO_DATA_PIN = "cio_data_pin"
CONF_CIO_CLK_PIN = "cio_clk_pin"
CONF_CIO_CS_PIN = "cio_cs_pin"
CONF_DSP_DATA_PIN = "dsp_data_pin"
CONF_DSP_CLK_PIN = "dsp_clk_pin"
CONF_DSP_CS_PIN = "dsp_cs_pin"
CONF_CLIMATE = "climate"
CONF_POWER_SWITCH = "power_switch"
CONF_PUMP_SWITCH = "pump_switch"
CONF_BUBBLES_SWITCH = "bubbles_switch"
CONF_LOCK_SWITCH = "lock_switch"

bestway_spa_ns = cg.esphome_ns.namespace("bestway_spa")
BestwaySpaHub = bestway_spa_ns.class_("BestwaySpaHub", cg.PollingComponent)
BestwaySpaClimate = bestway_spa_ns.class_(
    "BestwaySpaClimate", climate.Climate, cg.Parented.template(BestwaySpaHub)
)
BestwaySpaSwitch = bestway_spa_ns.class_(
    "BestwaySpaSwitch", switch.Switch, cg.Parented.template(BestwaySpaHub)
)
SwitchType = bestway_spa_ns.enum("SwitchType")

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(BestwaySpaHub),
        cv.Required(CONF_CIO_DATA_PIN): pins.internal_gpio_input_pin_schema,
        cv.Required(CONF_CIO_CLK_PIN): pins.internal_gpio_input_pin_schema,
        cv.Required(CONF_CIO_CS_PIN): pins.internal_gpio_input_pin_schema,
        cv.Required(CONF_DSP_DATA_PIN): pins.internal_gpio_output_pin_schema,
        cv.Required(CONF_DSP_CLK_PIN): pins.internal_gpio_output_pin_schema,
        cv.Required(CONF_DSP_CS_PIN): pins.internal_gpio_output_pin_schema,
        cv.Optional(CONF_CLIMATE): climate.climate_schema(BestwaySpaClimate),
        cv.Optional(CONF_POWER_SWITCH): switch.switch_schema(BestwaySpaSwitch),
        cv.Optional(CONF_PUMP_SWITCH): switch.switch_schema(BestwaySpaSwitch),
        cv.Optional(CONF_BUBBLES_SWITCH): switch.switch_schema(BestwaySpaSwitch),
        cv.Optional(CONF_LOCK_SWITCH): switch.switch_schema(BestwaySpaSwitch),
    }
).extend(cv.polling_component_schema("2s"))


async def to_code(config):
    hub = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(hub, config)

    pin = await cg.gpio_pin_expression(config[CONF_CIO_DATA_PIN])
    cg.add(hub.set_cio_data_pin(pin))
    pin = await cg.gpio_pin_expression(config[CONF_CIO_CLK_PIN])
    cg.add(hub.set_cio_clk_pin(pin))
    pin = await cg.gpio_pin_expression(config[CONF_CIO_CS_PIN])
    cg.add(hub.set_cio_cs_pin(pin))
    pin = await cg.gpio_pin_expression(config[CONF_DSP_DATA_PIN])
    cg.add(hub.set_dsp_data_pin(pin))
    pin = await cg.gpio_pin_expression(config[CONF_DSP_CLK_PIN])
    cg.add(hub.set_dsp_clk_pin(pin))
    pin = await cg.gpio_pin_expression(config[CONF_DSP_CS_PIN])
    cg.add(hub.set_dsp_cs_pin(pin))

    if CONF_CLIMATE in config:
        clim = cg.new_Pvariable(config[CONF_CLIMATE][CONF_ID])
        await climate.register_climate(clim, config[CONF_CLIMATE])
        cg.add(clim.set_parent(hub))
        cg.add(hub.set_climate(clim))

    for key, sw_type in [
        (CONF_POWER_SWITCH, "SWITCH_POWER"),
        (CONF_PUMP_SWITCH, "SWITCH_PUMP"),
        (CONF_BUBBLES_SWITCH, "SWITCH_BUBBLES"),
        (CONF_LOCK_SWITCH, "SWITCH_LOCK"),
    ]:
        if key in config:
            sw = cg.new_Pvariable(config[key][CONF_ID])
            await switch.register_switch(sw, config[key])
            cg.add(sw.set_parent(hub))
            cg.add(sw.set_switch_type(SwitchType.enum(sw_type)))
            cg.add(hub.register_switch(sw))
