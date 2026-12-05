import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor
from esphome.const import (
    DEVICE_CLASS_CONNECTIVITY,
    DEVICE_CLASS_MOVING,
    ENTITY_CATEGORY_DIAGNOSTIC,
)

from . import CONF_ERGOMOTION_BED_ID, ErgomotionBed

DEPENDENCIES = ["ergomotion_bed"]

CONF_PRESET_MOVING = "preset_moving"
CONF_CONNECTED = "connected"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ERGOMOTION_BED_ID): cv.use_id(ErgomotionBed),
        # Byte 11 bit 0x04: bed is moving on its own (Zero-G / Flat / preset).
        cv.Optional(CONF_PRESET_MOVING): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_MOVING
        ),
        # Valid status frames received from the bed within the last 2 seconds.
        cv.Optional(CONF_CONNECTED): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_CONNECTIVITY,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
    }
)


async def to_code(config):
    bed = await cg.get_variable(config[CONF_ERGOMOTION_BED_ID])
    for key in (CONF_PRESET_MOVING, CONF_CONNECTED):
        if key in config:
            sens = await binary_sensor.new_binary_sensor(config[key])
            cg.add(getattr(bed, f"set_{key}_binary_sensor")(sens))
