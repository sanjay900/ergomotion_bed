import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import STATE_CLASS_MEASUREMENT

from . import CONF_ERGOMOTION_BED_ID, ErgomotionBed

DEPENDENCIES = ["ergomotion_bed"]

CONF_HEAD_POSITION = "head_position"
CONF_FOOT_POSITION = "foot_position"
CONF_HEAD_LOAD = "head_load"
CONF_FOOT_LOAD = "foot_load"

_POS = dict(
    accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT, icon="mdi:angle-acute"
)
_LOAD = dict(accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT, icon="mdi:weight")

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ERGOMOTION_BED_ID): cv.use_id(ErgomotionBed),
        cv.Optional(CONF_HEAD_POSITION): sensor.sensor_schema(**_POS),
        cv.Optional(CONF_FOOT_POSITION): sensor.sensor_schema(**_POS),
        cv.Optional(CONF_HEAD_LOAD): sensor.sensor_schema(**_LOAD),
        cv.Optional(CONF_FOOT_LOAD): sensor.sensor_schema(**_LOAD),
    }
)


async def to_code(config):
    bed = await cg.get_variable(config[CONF_ERGOMOTION_BED_ID])
    for key in (CONF_HEAD_POSITION, CONF_FOOT_POSITION, CONF_HEAD_LOAD, CONF_FOOT_LOAD):
        if key in config:
            sens = await sensor.new_sensor(config[key])
            cg.add(getattr(bed, f"set_{key}_sensor")(sens))
