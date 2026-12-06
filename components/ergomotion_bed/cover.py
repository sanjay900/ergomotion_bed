import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import cover
from esphome.const import CONF_ICON

from . import CONF_ERGOMOTION_BED_ID, ErgomotionBed, ergomotion_bed_ns

DEPENDENCIES = ["ergomotion_bed"]

CONF_MOTOR = "motor"
CONF_MIN_POSITION = "min_position"
CONF_MAX_POSITION = "max_position"
CONF_TRAVEL_TIMEOUT = "travel_timeout"
CONF_STALL_TIMEOUT = "stall_timeout"

ErgomotionCover = ergomotion_bed_ns.class_(
    "ErgomotionCover", cover.Cover, cg.Parented.template(ErgomotionBed)
)
Motor = ergomotion_bed_ns.enum("Motor", is_class=True)
MOTORS = {"head": Motor.HEAD, "foot": Motor.FOOT}
# No cover device class fits a bed, so give each motor a default icon instead
# of Home Assistant's generic window shade.
MOTOR_ICONS = {"head": "mdi:bed-king", "foot": "mdi:foot-print"}


def _validate(config):
    config.setdefault(CONF_ICON, MOTOR_ICONS[config[CONF_MOTOR]])
    if CONF_MAX_POSITION in config and config[CONF_MAX_POSITION] <= config[CONF_MIN_POSITION]:
        raise cv.Invalid(f"{CONF_MAX_POSITION} must be greater than {CONF_MIN_POSITION}")
    return config


CONFIG_SCHEMA = cv.All(
    cover.cover_schema(ErgomotionCover).extend(
        {
            cv.GenerateID(CONF_ERGOMOTION_BED_ID): cv.use_id(ErgomotionBed),
            cv.Required(CONF_MOTOR): cv.enum(MOTORS, lower=True),
            # Raw position reported when fully down (at/below = "closed").
            cv.Optional(CONF_MIN_POSITION, default=0): cv.int_range(0, 65535),
            # Raw position reported when fully up. Setting this enables
            # percentage positioning (set_position) in Home Assistant.
            cv.Optional(CONF_MAX_POSITION): cv.int_range(1, 65535),
            # Hard limit on how long one move command is held.
            cv.Optional(
                CONF_TRAVEL_TIMEOUT, default="40s"
            ): cv.positive_time_period_milliseconds,
            # Stop if the reported position hasn't changed for this long
            # (end of travel reached).
            cv.Optional(
                CONF_STALL_TIMEOUT, default="1500ms"
            ): cv.positive_time_period_milliseconds,
        }
    ),
    _validate,
)


async def to_code(config):
    var = await cover.new_cover(config)
    await cg.register_parented(var, config[CONF_ERGOMOTION_BED_ID])
    cg.add(var.set_motor(config[CONF_MOTOR]))
    cg.add(var.set_min_position(config[CONF_MIN_POSITION]))
    if CONF_MAX_POSITION in config:
        cg.add(var.set_max_position(config[CONF_MAX_POSITION]))
    cg.add(var.set_travel_timeout(config[CONF_TRAVEL_TIMEOUT]))
    cg.add(var.set_stall_timeout(config[CONF_STALL_TIMEOUT]))
    bed = await cg.get_variable(config[CONF_ERGOMOTION_BED_ID])
    cg.add(bed.register_cover(var))
