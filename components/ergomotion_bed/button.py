import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import button
from esphome.const import CONF_ICON, CONF_TYPE

from . import CONF_ERGOMOTION_BED_ID, ErgomotionBed, ergomotion_bed_ns

DEPENDENCIES = ["ergomotion_bed"]

ErgomotionButton = ergomotion_bed_ns.class_(
    "ErgomotionButton", button.Button, cg.Parented.template(ErgomotionBed)
)
ButtonType = ergomotion_bed_ns.enum("ButtonType", is_class=True)
BUTTON_TYPES = {
    "zero_g": ButtonType.ZERO_G,
    "flat": ButtonType.FLAT,
    "stop": ButtonType.STOP,
}

BUTTON_ICONS = {
    "zero_g": "mdi:seat-recline-extra",
    "flat": "mdi:bed",
    "stop": "mdi:stop",
}


def _default_icon(config):
    config.setdefault(CONF_ICON, BUTTON_ICONS[config[CONF_TYPE]])
    return config


CONFIG_SCHEMA = cv.All(
    button.button_schema(ErgomotionButton).extend(
        {
            cv.GenerateID(CONF_ERGOMOTION_BED_ID): cv.use_id(ErgomotionBed),
            cv.Required(CONF_TYPE): cv.enum(BUTTON_TYPES, lower=True),
        }
    ),
    _default_icon,
)


async def to_code(config):
    var = await button.new_button(config)
    await cg.register_parented(var, config[CONF_ERGOMOTION_BED_ID])
    cg.add(var.set_type(config[CONF_TYPE]))
